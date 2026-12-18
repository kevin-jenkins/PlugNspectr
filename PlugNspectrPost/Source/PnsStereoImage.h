/*
  ==============================================================================
    PnsStereoImage.h  —  what the plugin does to the stereo field: per-bin
    width and correlation, and broadband width, correlation and mono loss,
    for Pre and Post.

    Per bin we FFT L and R (not Mid/Side) and average three Welch-style terms:
        Sll = E|L|²,  Srr = E|R|²,  SlrRe = Re{L·conj(R)}
    Both displayed curves fall out of those exactly, with no assumption that
    L and R are level-matched:
        correlation = SlrRe / sqrt(Sll·Srr)              (bounded -1..+1)
        |M|² = (Sll + Srr + 2·SlrRe)/4                   (mid power)
        |S|² = (Sll + Srr - 2·SlrRe)/4                   (side power)
        width(dB) = 10·log10(|S|²/|M|²)                  (floored for display)
    Width says how much side energy there is; correlation says whether it is
    genuine decorrelation or a phase trick that will collapse in mono. A plain
    side-level boost moves width but not correlation.

    Same 2048-point frame as the Tone spectrum, so the Stereo tab's X axis
    and update rate match it. The audio thread accumulates and publishes
    under a lock it only ever tries (#139); readers take it.

    One block's cost (#163): L and R share one complex FFT (PnsPairFft.h),
    taken in steps over the blocks after a frame fills, so the two sides'
    frames, which fill together, don't both land in one block. They are
    still the same stretch of audio on both sides, as long as Pre arrives
    with Post: a plugin that leaves the image alone reads the same before
    and after. A frame is published when
    its last step runs, with the broadband sums from when it filled.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PnsInvalidOutput.h"
#include "PnsPairFft.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>

namespace pns
{
    class StereoImage
    {
    public:
        static constexpr int   kOrder   = 11;
        static constexpr int   kSize    = 1 << kOrder;    // 2048
        static constexpr int   kBins    = kSize / 2 + 1;  // 1025
        static constexpr float kFloorDb = -40.0f;         // display floor for width

        struct Result
        {
            std::array<float, kBins> widthPre {}, widthPost {};   // dB, floored
            std::array<float, kBins> corrPre  {}, corrPost  {};   // -1..+1
            std::array<bool,  kBins> valid    {};                 // enough energy to trust
            float bbWidthPre = kFloorDb, bbWidthPost = kFloorDb;  // broadband dB
            float bbCorrPre  = 1.0f,     bbCorrPost  = 1.0f;
            float monoLossPre = 0.0f,    monoLossPost = 0.0f;     // dB lost summing to mono
            bool  stereoSource = false;  // false => mono track, curves meaningless
        };

        enum Side { Pre = 0, Post = 1 };

        StereoImage()
        {
            juce::dsp::WindowingFunction<float>::fillWindowingTables (m_win.data(), (size_t) kSize,
                                                                      juce::dsp::WindowingFunction<float>::hann, true);
            restartFrames();
        }

        // Audio thread: n samples of one side's L and R.
        void push (Side s, const float* l, const float* r, int n)
        {
            if (l == nullptr || r == nullptr) return;
            restartIfReset();
            auto& ch = m_ch[s];

            // Broadband sums, decayed per block, for the correlation / mono-loss readouts.
            // Accumulated privately here; published under the lock on frame completion.
            constexpr double kBbDecay = 0.95;
            Broadband& bb = ch.bbLive;
            double ll = 0.0, rr = 0.0, lr = 0.0;
            for (int i = 0; i < n; ++i)
            {
                ll += (double) l[i] * l[i];
                rr += (double) r[i] * r[i];
                lr += (double) l[i] * r[i];
            }
            const double inv = 1.0 / juce::jmax (1, n);
            if (allValid (l, (size_t) n) && allValid (r, (size_t) n))   // NaN, Inf or a runaway level: skip the block (#138)
            {
                bb.ll = bb.ll * kBbDecay + (ll * inv) * (1.0 - kBbDecay);
                bb.rr = bb.rr * kBbDecay + (rr * inv) * (1.0 - kBbDecay);
                bb.lr = bb.lr * kBbDecay + (lr * inv) * (1.0 - kBbDecay);
            }

            for (int i = 0; i < n; ++i)
            {
                ch.l[(size_t) ch.pos] = l[i];
                ch.r[(size_t) ch.pos] = r[i];
                if (++ch.pos >= kSize)
                {
                    ch.pos = 0;
                    advance (s, kSteps);   // a block longer than a frame: finish the last one first
                    captureFrame (s);
                }
            }
            advance (s, stepsFor (n));   // after: a frame this block filled starts now
        }

        // Off the audio thread (prepare): the frames under way, filling or
        // in their transform, start over.
        void restartFrames()
        {
            for (int s : { Pre, Post })
            {
                m_ch[(size_t) s].pos = 0;
                m_ch[(size_t) s].pending = false;
                fftOf ((Side) s).cancel();
            }
        }

        // Any thread: start the averages over. The live sums belong to the
        // audio thread (updated without the lock), so it is asked to clear
        // them rather than racing its read-modify-write; until it does,
        // nothing it publishes is kept.
        void reset()
        {
            juce::ScopedLock sl (m_lock);
            for (auto& ch : m_ch) { ch.accPub = Accum {}; ch.bbPub = Broadband {}; }
            m_gen.fetch_add (1, std::memory_order_release);
        }

        // Any thread. Leaves out.stereoSource alone.
        void read (Result& out) const
        {
            // Snapshot under the lock, then do the logs/sqrts outside it. The audio
            // thread needs this same lock to publish frames, so holding it across ~4k
            // transcendental ops would make the audio thread wait on UI-thread maths.
            Accum     preAcc, postAcc;
            Broadband bbPre, bbPost;
            {
                juce::ScopedLock sl (m_lock);
                preAcc  = m_ch[Pre].accPub;
                postAcc = m_ch[Post].accPub;
                bbPre   = m_ch[Pre].bbPub;
                bbPost  = m_ch[Post].bbPub;
            }

            // A bin is only trustworthy once there is real energy in it; below that the
            // width ratio is noise divided by noise.
            auto fill = [] (const Accum& acc,
                            std::array<float, kBins>& width,
                            std::array<float, kBins>& corr,
                            std::array<bool,  kBins>* valid)
            {
                double peak = 0.0;
                for (int k = 0; k < kBins; ++k)
                    peak = juce::jmax (peak, acc.sll[k] + acc.srr[k]);
                const double gate = peak * 1.0e-6;   // -60 dB below the loudest bin

                for (int k = 0; k < kBins; ++k)
                {
                    const double sll = acc.sll[k], srr = acc.srr[k], slr = acc.slrRe[k];
                    const double mid  = juce::jmax (0.0, (sll + srr + 2.0 * slr) * 0.25);
                    const double side = juce::jmax (0.0, (sll + srr - 2.0 * slr) * 0.25);

                    width[k] = (mid > 0.0 && side > 0.0)
                             ? (float) juce::jmax ((double) kFloorDb, 10.0 * std::log10 (side / mid))
                             : kFloorDb;

                    const double den = std::sqrt (sll * srr);
                    corr[k] = (den > 0.0) ? (float) juce::jlimit (-1.0, 1.0, slr / den) : 1.0f;

                    if (valid != nullptr)
                        (*valid)[k] = (sll + srr) > gate;
                }
            };

            fill (preAcc,  out.widthPre,  out.corrPre,  &out.valid);
            // Post shares the Pre validity mask: a bin is comparable only where both have
            // energy, and Pre is the reference.
            std::array<bool, kBins> postValid {};
            fill (postAcc, out.widthPost, out.corrPost, &postValid);
            for (int k = 0; k < kBins; ++k)
                out.valid[k] = out.valid[k] && postValid[k];

            // ── Broadband readouts ────────────────────────────────────────────────────
            auto broadband = [] (const Broadband& bb, float& widthDb, float& corr, float& monoLoss)
            {
                const double den = std::sqrt (bb.ll * bb.rr);
                corr = (den > 0.0) ? (float) juce::jlimit (-1.0, 1.0, bb.lr / den) : 1.0f;

                const double mid  = juce::jmax (0.0, (bb.ll + bb.rr + 2.0 * bb.lr) * 0.25);
                const double side = juce::jmax (0.0, (bb.ll + bb.rr - 2.0 * bb.lr) * 0.25);
                widthDb = (mid > 0.0 && side > 0.0)
                        ? (float) juce::jmax ((double) kFloorDb, 10.0 * std::log10 (side / mid))
                        : kFloorDb;

                // Level lost when summed to mono: mid RMS against the stereo RMS.
                const double stereoPow = (bb.ll + bb.rr) * 0.5;
                monoLoss = (stereoPow > 0.0 && mid > 0.0)
                         ? (float) juce::jmax (-40.0, 10.0 * std::log10 (mid / stereoPow))
                         : (stereoPow > 0.0 ? -40.0f : 0.0f);
            };

            broadband (bbPre,  out.bbWidthPre,  out.bbCorrPre,  out.monoLossPre);
            broadband (bbPost, out.bbWidthPost, out.bbCorrPost, out.monoLossPost);
        }

        // Test seams: the lock a reader takes; a hook the audio thread runs just
        // before it publishes a frame (set it only while no audio runs); the
        // frames published so far.
        const juce::CriticalSection& lockForTest() const { return m_lock; }
        void setBeforePublishForTest (std::function<void()> f) { m_beforePublishForTest = std::move (f); }
        int  framesPublishedForTest() const { const juce::ScopedLock sl (m_lock); return m_ch[Post].accPub.frames; }
        // Points transformed so far, both sides.
        long long transformPointsForTest() const { return m_fftPre.pointsForTest() + m_fftPost.pointsForTest(); }

    private:
        // Steps a frame takes: the transform's, then the one into the average.
        static constexpr int kSteps = StagedPairFft::kStages + 1;
        // Steps for a block of n samples: enough that a frame is done before
        // the next one fills, at least one.
        static int stepsFor (int n) { return juce::jmax (1, (kSteps * n + kSize - 1) / kSize); }

        struct Accum
        {
            std::array<double, kBins> sll {}, srr {}, slrRe {};
            int frames = 0;
        };
        // Broadband (time-domain) sums for the correlation / mono-loss readouts.
        struct Broadband { double ll = 0.0, rr = 0.0, lr = 0.0; };

        // Pre and Post arrive in separate blocks of differing length, so each
        // has its own frame position.
        struct Channel
        {
            std::array<float, kSize> l {}, r {};
            int       pos = 0;
            bool      pending = false;     // a frame in this side's transform, or waiting for the average
            Accum     acc;      // audio thread only
            Accum     accPub;   // m_lock: as last published
            // Accumulated on the audio thread (private), then published as a
            // consistent triple under m_lock when a frame completes.
            // Correlation needs all three to come from the same moment, so they
            // cannot be separate atomics.
            Broadband bbLive;   // audio thread only
            Broadband bbFrame;  // audio thread only: bbLive when the pending frame filled
            Broadband bbPub;    // m_lock
        };

        StagedPairFft& fftOf (Side s) { return s == Pre ? m_fftPre : m_fftPost; }

        // A side's frame has just filled: check it and hand it to its transform.
        void captureFrame (Side s)
        {
            auto& ch = m_ch[s];
            if (! allValid (ch.l.data(), ch.l.size()) || ! allValid (ch.r.data(), ch.r.size())) return;   // #138
            Cf* z = fftOf (s).input();
            for (int i = 0; i < kSize; ++i)
                z[i] = Cf (ch.l[(size_t) i] * m_win[(size_t) i], ch.r[(size_t) i] * m_win[(size_t) i]);
            ch.bbFrame = ch.bbLive;
            fftOf (s).start();
            ch.pending = true;
        }

        void advance (Side s, int steps)
        {
            auto& ch = m_ch[s];
            auto& fft = fftOf (s);
            for (; steps > 0 && ch.pending; --steps)
            {
                if (fft.stagesLeft() > 0) { fft.step(); continue; }
                ch.pending = false;
                accumulateFrame (ch, fft.result());
            }
        }

        // One transformed L/R pair into the accumulator: |L|², |R|² and
        // Re{L·conj(R)} per bin.
        void accumulateFrame (Channel& ch, const Cf* spec)
        {
            for (int i = 0; i < kSize; ++i)
                if (! std::isfinite (spec[i].real()) || ! std::isfinite (spec[i].imag())) return;

            // Exponential forgetting so the display tracks the material instead of
            // averaging the whole session. ~2 s at 2048-sample frames.
            constexpr double kDecay = 0.90;

            auto& acc = ch.acc;
            for (int k = 0; k < kBins; ++k)
            {
                double lr_, li, rr_, ri;
                unpackPair (spec, kSize, k, lr_, li, rr_, ri);

                const double sll   = lr_ * lr_ + li * li;
                const double srr   = rr_ * rr_ + ri * ri;
                const double slrRe = lr_ * rr_ + li * ri;      // Re{L·conj(R)}

                acc.sll  [k] = acc.sll  [k] * kDecay + sll   * (1.0 - kDecay);
                acc.srr  [k] = acc.srr  [k] * kDecay + srr   * (1.0 - kDecay);
                acc.slrRe[k] = acc.slrRe[k] * kDecay + slrRe * (1.0 - kDecay);
            }
            ++acc.frames;
            // Publish, if no reader holds the lock (the next frame does otherwise),
            // with the broadband triple from when the frame filled: correlation is
            // meaningless if ll/rr/lr are mixed, and Pre's must be from the moment
            // Post's are. Sums begun before a reset aren't.
            if (m_beforePublishForTest) m_beforePublishForTest();
            const juce::ScopedTryLock sl (m_lock);
            if (! sl.isLocked() || m_gen.load (std::memory_order_relaxed) != m_genSeen) return;
            ch.accPub = acc;
            ch.bbPub = ch.bbFrame;
        }

        void restartIfReset()
        {
            const uint32_t gen = m_gen.load (std::memory_order_acquire);
            if (gen == m_genSeen) return;
            m_genSeen = gen;
            for (auto& ch : m_ch)
            {
                ch.acc = Accum {};
                ch.bbLive = Broadband {};
            }
            restartFrames();   // the frames under way began before the reset
        }


        std::array<float, kSize>            m_win {};    // Hann, normalised
        // Each side's L and R, packed and transformed together. Audio thread only.
        StagedPairFft                       m_fftPre { kOrder }, m_fftPost { kOrder };
        std::array<Channel, 2>              m_ch {};

        // The audio thread only try-locks it to publish (#139): a frame finished
        // while a reader holds it is published with the next one instead.
        mutable juce::CriticalSection       m_lock;
        // Moved by reset (under the lock). The audio thread clears what it
        // has accumulated when it sees a new one, and never publishes sums begun
        // before the generation now current.
        std::atomic<uint32_t>               m_gen { 0 };
        uint32_t                            m_genSeen = 0;   // audio thread only
        std::function<void()>               m_beforePublishForTest;
    };
}
