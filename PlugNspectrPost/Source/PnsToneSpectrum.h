/*
  ==============================================================================
    PnsToneSpectrum.h  —  the Tone tab's spectra: Pre, Post and, while the
    analysis channel isn't L+R, Pre's L+R spectrum as the reference that tells
    "Pre had nothing in this channel" from a real change (#29).

    The audio thread fills 2048-sample Hann frames and publishes each frame's
    magnitudes under a lock it only ever tries (#139); the editor copies all
    three from one moment.

    One block's cost (#163): a frame's FFT is taken in steps over the blocks
    after it fills (PnsPairFft.h), so the three sources' frames, which fill
    together, don't all land in one block. They stay the same stretch of
    audio while Pre arrives with Post, so Pre and Post build up together. A frame is published when its
    last step runs.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PnsInvalidOutput.h"
#include "PnsPairFft.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace pns
{
    class ToneSpectrum
    {
    public:
        static constexpr int kOrder = 11;
        static constexpr int kSize  = 1 << kOrder;    // 2048
        static constexpr int kBins  = kSize / 2 + 1;  // 1025
        using Spectrum = std::array<float, kBins>;

        enum Source { Post = 0, Pre = 1, PreRef = 2 };

        // lrMode: the channel mode that is L+R, the one with no reference
        // spectrum; the spectra start out in it.
        explicit ToneSpectrum (int lrMode) : m_lrMode (lrMode), m_mode (lrMode)
        {
            juce::dsp::WindowingFunction<float>::fillWindowingTables (m_win.data(), (size_t) kSize,
                                                                      juce::dsp::WindowingFunction<float>::hann, true);
            restartFrames();
        }

        // Audio thread: append count samples of one source. hold = the
        // plugin's output is invalid (or in its hold after): no frame is
        // published, Pre's included, so the views' averages and peaks hold
        // together, never NaN for good or pinned by a blow-up, and never live
        // Pre against held Post (#138).
        void push (Source s, const float* src, int count, bool hold)
        {
            auto& accum = m_accum[s];
            int& pos = m_pos[s];
            for (int i = 0; i < count; ++i)
            {
                accum[pos++] = src[i];
                if (pos >= kSize)
                {
                    pos = 0;
                    advance (s, kSteps, hold);   // a block longer than a frame: finish the last one first
                    Cf* z = fftOf (s).input();
                    for (int j = 0; j < kSize; ++j) z[j] = Cf (accum[(size_t) j] * m_win[(size_t) j], 0.0f);
                    fftOf (s).start();
                    m_pending[s] = true;
                    m_held[s] = hold;
                }
            }
            advance (s, stepsFor (count), hold);   // after: a frame this block filled starts now
        }

        // Audio thread, every block: the analysis channel now. A new channel
        // is a new signal: drop the spectra and part-filled frames of the old
        // one, so the Tone view's averages restart from this channel only (#29).
        void setChannel (int mode)
        {
            if (mode == m_mode)
            {
                // Switched back before a pending change landed: the partial frames
                // hold the other channel.
                if (m_changePending) restartFrames();
                m_changePending = false;
                return;
            }
            // The partial frames are the audio thread's own: restart them now, so no
            // frame mixes two channels. If the editor holds the lock, the change lands
            // on a later block and nothing is published until it does, rather than
            // wait for the lock on the audio thread (#139).
            restartFrames();
            const juce::ScopedTryLock sl (m_lock);
            m_changePending = ! sl.isLocked() || m_busyForTest;
            if (m_changePending) return;
            m_mode = mode;   // the audio thread is the only writer, so reading it unlocked above is safe
            for (auto& s : m_spectra) s.fill (0.0f);
        }

        // Any thread: Pre, Post and, off L+R, the reference, all from one
        // moment; returns the channel they were made in (outPreRef is left
        // untouched on L+R).
        int read (Spectrum& outPre, Spectrum& outPost, Spectrum& outPreRef) const
        {
            juce::ScopedLock sl (m_lock);
            outPre  = m_spectra[Pre];
            outPost = m_spectra[Post];
            if (m_mode != m_lrMode) outPreRef = m_spectra[PreRef];
            return m_mode;
        }

        // The lock, so a test can hold it as the editor does (#139).
        const juce::CriticalSection& lockForTest() const { return m_lock; }
        // Test seam: a channel change finds the lock busy, as if the editor
        // held it, while frames still publish (#139).
        void setBusyForTest (bool b) { m_busyForTest = b; }
        // Points transformed so far, all three sources.
        long long transformPointsForTest() const
        {
            return m_fft0.pointsForTest() + m_fft1.pointsForTest() + m_fft2.pointsForTest();
        }

    private:
        // Steps a frame takes: the transform's, then publishing it.
        static constexpr int kSteps = StagedPairFft::kStages + 1;
        // Steps for a block of n samples: enough that a frame is done before
        // the next one fills, at least one.
        static int stepsFor (int n) { return juce::jmax (1, (kSteps * n + kSize - 1) / kSize); }

        StagedPairFft& fftOf (Source s) { return s == Post ? m_fft0 : s == Pre ? m_fft1 : m_fft2; }

        // Every source's frame, filling or in its transform, starts over.
        void restartFrames()
        {
            for (int s = 0; s < 3; ++s)
            {
                m_pos[(size_t) s] = 0;
                m_pending[(size_t) s] = false;
                fftOf ((Source) s).cancel();
            }
        }

        void advance (Source s, int steps, bool hold)
        {
            auto& fft = fftOf (s);
            for (; steps > 0 && m_pending[s]; --steps)
            {
                if (fft.stagesLeft() > 0) { fft.step(); continue; }
                m_pending[s] = false;
                publish (s, fft.result(), hold || m_held[s]);
            }
        }

        void publish (Source s, const Cf* spec, bool hold)
        {
            // A channel change still waiting to land, or the editor copying
            // the spectra: skip publishing this frame rather than label it
            // wrong or wait for the lock on the audio thread (#139).
            if (m_changePending || hold) return;
            // A NaN or Inf from the plugin, or a level so huge the FFT
            // overflows, would leave a view's average NaN for good.
            for (int k = 0; k < kBins; ++k)
                if (! std::isfinite (spec[k].real()) || ! std::isfinite (spec[k].imag())) return;
            const juce::ScopedTryLock sl (m_lock);
            if (! sl.isLocked()) return;
            auto& out = m_spectra[s];
            for (int k = 0; k < kBins; ++k)
            {
                // In double: a loud enough frame's re * re overflows a float.
                const double re = spec[k].real();
                const double im = spec[k].imag();
                out[k] = (float) (std::sqrt (re * re + im * im) / (kSize / 2));
            }
        }

        const int m_lrMode;

        std::array<float, kSize>            m_win {};   // Hann, normalised

        // Audio thread only.
        std::array<std::array<float, kSize>, 3> m_accum {};
        std::array<int, 3>                      m_pos {};
        std::array<bool, 3>                     m_pending {};   // a frame in the source's transform
        std::array<bool, 3>                     m_held {};      // ... filled while the output was held
        StagedPairFft                           m_fft0 { kOrder }, m_fft1 { kOrder }, m_fft2 { kOrder };
        bool                                    m_changePending = false;   // a channel change waits for the lock
        bool                                    m_busyForTest = false;

        // Under m_lock.
        std::array<Spectrum, 3>             m_spectra {};
        int                                 m_mode;   // channel the spectra hold
        mutable juce::CriticalSection       m_lock;
    };
}
