/*
  ==============================================================================
    PnsToneSpectrum.h  —  the Tone tab's spectra: Pre, Post and, while the
    analysis channel isn't L+R, Pre's L+R spectrum as the reference that tells
    "Pre had nothing in this channel" from a real change (#29).

    The audio thread fills 2048-sample Hann frames and publishes each frame's
    magnitudes under a lock it only ever tries (#139); the editor copies all
    three from one moment.

    One block's cost (#163): Pre's and the reference's frames run a third
    and two thirds of a frame behind Post's, so the three don't fill, and
    take their FFTs, in the same block. A source's first frame after a
    restart is partly old samples and is left out.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PnsInvalidOutput.h"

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
        explicit ToneSpectrum (int lrMode) : m_lrMode (lrMode), m_mode (lrMode) { restartFrames(); }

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
                    if (m_skip[s]) { m_skip[s] = false; continue; }   // filled before this source's offset

                    std::copy (accum.begin(), accum.end(), m_work.begin());
                    std::fill (m_work.begin() + kSize, m_work.end(), 0.0f);

                    m_window.multiplyWithWindowingTable (m_work.data(), kSize);
                    m_fft.performRealOnlyForwardTransform (m_work.data(), true);
                    ++m_ffts;

                    // A channel change still waiting to land, or the editor copying
                    // the spectra: skip publishing this frame rather than label it
                    // wrong or wait for the lock on the audio thread (#139).
                    if (m_changePending) continue;
                    // A NaN or Inf from the plugin, or a level so huge the FFT
                    // overflows, would leave a view's average NaN for good.
                    if (hold || ! allFinite (m_work.data(), (size_t) (2 * kBins))) continue;
                    const juce::ScopedTryLock sl (m_lock);
                    if (! sl.isLocked()) continue;
                    auto& out = m_spectra[s];
                    for (int k = 0; k < kBins; ++k)
                    {
                        // In double: a loud enough frame's re * re overflows a float.
                        const double re = m_work[k * 2];
                        const double im = m_work[k * 2 + 1];
                        out[k] = (float) (std::sqrt (re * re + im * im) / (kSize / 2));
                    }
                }
            }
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
        // FFTs run so far.
        int fftsForTest() const { return m_ffts; }

    private:
        // Every source's frame starts over, each at its offset.
        void restartFrames()
        {
            for (int s = 0; s < 3; ++s)
            {
                m_pos[(size_t) s]  = kOffset[s];
                m_skip[(size_t) s] = kOffset[s] != 0;
            }
        }

        static constexpr int kOffset[3] = { 0, kSize / 3, 2 * kSize / 3 };   // Post, Pre, PreRef

        const int m_lrMode;

        juce::dsp::FFT                      m_fft    { kOrder };
        juce::dsp::WindowingFunction<float> m_window { (size_t) kSize,
                                                       juce::dsp::WindowingFunction<float>::hann };

        // Audio thread only.
        std::array<std::array<float, kSize>, 3> m_accum {};
        std::array<int, 3>                      m_pos {};
        std::array<bool, 3>                     m_skip {};
        int                                     m_ffts = 0;
        std::array<float, 2 * kSize>            m_work {};
        bool                                    m_changePending = false;   // a channel change waits for the lock
        bool                                    m_busyForTest = false;

        // Under m_lock.
        std::array<Spectrum, 3>             m_spectra {};
        int                                 m_mode;   // channel the spectra hold
        mutable juce::CriticalSection       m_lock;
    };
}
