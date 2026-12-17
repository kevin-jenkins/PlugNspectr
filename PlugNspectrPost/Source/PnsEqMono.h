/*
  ==============================================================================
    PnsEqMono.h  —  the EQ Curve's one-curve measurement: the transfer
    function of the plugin under analysis on the analysis channel, estimated
    as H1 = Sxy / Sxx (cross-spectrum of Pre→Post), with coherence and the
    bulk Pre→Post latency. Drives the magnitude / phase / group-delay display.

    Frames overlap by half, so a 16k frame (0.34 s at 48 kHz) updates every
    0.17 s. The audio thread gathers samples and hands each frame to the EQ
    worker, which does the FFTs; the averages are published under lock().
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PnsEqFrame.h"
#include "PnsEqWorker.h"
#include "PnsInvalidOutput.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pns
{
    class EqMono
    {
    public:
        struct Result
        {
            std::vector<float> magDb;                // 20·log10|H|, fftSize/2+1 bins
            std::vector<float> phase;                // arg(H), wrapped radians
            std::vector<float> coh;                  // coherence 0..1 (estimate trust)
            int    fftSize        = 0;
            int    frames         = 0;               // averaged frames (0 = no data yet)
            int    latencySamples = 0;               // measured bulk Pre→Post delay, after alignment
            int    alignSamples   = 0;               // delay already removed by alignment (setAlignLag)
            double sampleRate     = 0.0;
        };

        EqMono (EqFrame& frame, EqWorker& worker) : m_frame (frame), m_worker (worker) {}

        // Message thread, holding every EQ lock (lock() included), after the
        // frame has been resized to n.
        void resize (int n)
        {
            const int bins = n / 2 + 1;
            for (auto& v : m_job) v.assign ((size_t) n, 0.0f);
            m_jobReady.store (false);
            ++m_gen;
            m_preAccum .assign ((size_t) n, 0.0f);
            m_postAccum.assign ((size_t) n, 0.0f);
            m_preFft   .assign ((size_t) (2 * n), 0.0f);
            m_postFft  .assign ((size_t) (2 * n), 0.0f);
            for (auto* v : { &m_Sxx, &m_Syy, &m_SxyRe, &m_SxyIm }) v->assign ((size_t) bins, 0.0);
            m_pos = 0; m_frames = 0; m_latency = 0;
        }

        // Audio thread (or a test seam), holding the frame's resize lock: a
        // block of time-aligned Pre/Post samples into the frame being filled.
        // gen: generation() as the caller read it before deciding to push.
        // inlineFft: do the FFTs here (test seams) instead of on the worker.
        void push (const float* pre, const float* post, int n, bool inlineFft, uint32_t gen)
        {
            if (pre == nullptr || post == nullptr) return;
            const int N = m_frame.size();

            // A reset from the UI (`gen`, read by the caller before it decided to
            // push this block): the frame being filled is ours, restart it here.
            if (gen != m_seenGen) { m_seenGen = gen; m_pos = 0; }

            for (int i = 0; i < n; ++i)
            {
                m_preAccum [(size_t) m_pos] = pre [i];
                m_postAccum[(size_t) m_pos] = post[i];
                if (++m_pos < N) continue;

                if (inlineFft)
                {
                    const juce::ScopedLock work (m_worker.workLock());
                    processFrame (m_preAccum.data(), m_postAccum.data(), gen);
                }
                else if (! m_jobReady.load (std::memory_order_acquire))
                {
                    // Hand the frame to the worker; if it is still busy with the last
                    // one, this one is dropped (the average just takes a frame longer).
                    std::copy (m_preAccum .begin(), m_preAccum .end(), m_job[0].begin());
                    std::copy (m_postAccum.begin(), m_postAccum.end(), m_job[1].begin());
                    m_jobGen = gen;
                    m_jobReady.store (true, std::memory_order_release);
                    m_worker.wake();   // never blocks
                }
                // Keep the newer half as the start of the next frame (50 % overlap).
                std::copy (m_preAccum.begin()  + N / 2, m_preAccum.end(),  m_preAccum.begin());
                std::copy (m_postAccum.begin() + N / 2, m_postAccum.end(), m_postAccum.begin());
                m_pos = N / 2;
            }
        }

        // The worker, under its work lock: the frame handed over, if any.
        void runJob()
        {
            if (m_jobReady.load (std::memory_order_acquire))
            {
                processFrame (m_job[0].data(), m_job[1].data(), m_jobGen);
                m_jobReady.store (false, std::memory_order_release);
            }
        }
        // A frame is waiting for the worker.
        bool jobPending() const { return m_jobReady.load(); }

        // Any thread but the audio thread. Leaves alignSamples and sampleRate.
        void read (Result& out) const
        {
            // Snapshot under the lock, then do the ~8k sqrt/log/atan2 outside it: the
            // EQ worker takes this lock to publish every measurement frame.
            {
                juce::ScopedLock sl (m_lock);
                out.frames         = m_frames;
                out.latencySamples = m_latency;
                out.fftSize        = m_frame.size();
                m_snapSxx  .assign (m_Sxx  .begin(), m_Sxx  .end());
                m_snapSyy  .assign (m_Syy  .begin(), m_Syy  .end());
                m_snapSxyRe.assign (m_SxyRe.begin(), m_SxyRe.end());
                m_snapSxyIm.assign (m_SxyIm.begin(), m_SxyIm.end());
            }
            const auto& Sxx = m_snapSxx;  const auto& Syy = m_snapSyy;
            const auto& SxyRe = m_snapSxyRe; const auto& SxyIm = m_snapSxyIm;

            const int bins = (int) Sxx.size();
            out.magDb.resize ((size_t) bins);
            out.phase.resize ((size_t) bins);
            out.coh  .resize ((size_t) bins);
            for (size_t k = 0; k < (size_t) bins; ++k)
            {
                const double sxx = Sxx[k];
                if (sxx > 1.0e-20)
                {
                    const double hre = SxyRe[k] / sxx;          // H = Sxy / Sxx
                    const double him = SxyIm[k] / sxx;
                    const double mag = std::sqrt (hre * hre + him * him);
                    out.magDb[k] = 20.0f * std::log10 ((float) juce::jmax (mag, 1.0e-9));
                    out.phase[k] = std::atan2 ((float) him, (float) hre);

                    const double sxy2 = SxyRe[k] * SxyRe[k] + SxyIm[k] * SxyIm[k];
                    const double den  = sxx * Syy[k];
                    out.coh[k] = (den > 1.0e-20) ? (float) juce::jlimit (0.0, 1.0, sxy2 / den) : 0.0f;
                }
                else
                {
                    out.magDb[k] = -120.0f;
                    out.phase[k] = 0.0f;
                    out.coh  [k] = 0.0f;
                }
            }
        }

        // Any thread: start the average over. The audio thread restarts its
        // frame; frames in flight are dropped.
        void reset()
        {
            juce::ScopedLock sl (m_lock);
            for (auto* v : { &m_Sxx, &m_Syy, &m_SxyRe, &m_SxyIm }) std::fill (v->begin(), v->end(), 0.0);
            m_frames  = 0;
            m_latency = 0;
            ++m_gen;
        }

        // Moved by a reset or resize: the audio thread restarts its frame and
        // the worker drops frames gathered before it.
        uint32_t generation() const { return m_gen.load(); }

        // The lock the worker and readers take; the audio thread never does.
        juce::CriticalSection& lock() const { return m_lock; }

    private:
        // One N-point frame of Pre / Post into the averaged spectra. Runs on the EQ
        // worker (or the caller of a test seam) under the work lock, never on the
        // audio thread: at 64k it takes several milliseconds.
        void processFrame (const float* pre, const float* post, uint32_t gen)
        {
            if (gen != m_gen.load()) return;   // reset or resized since: stale
            const int N = m_frame.size(), bins = m_frame.bins();
            if (! allValid (pre, (size_t) N) || ! allValid (post, (size_t) N)) return;   // #138
            m_worker.countFrame();
            // Exponential forgetting — converges in a few seconds while still
            // tracking parameter changes on the plugin under analysis.
            constexpr double kDecay = 0.9;

            std::copy (pre,  pre  + N, m_preFft.begin());
            std::copy (post, post + N, m_postFft.begin());
            std::fill (m_preFft.begin()  + N, m_preFft.end(),  0.0f);
            std::fill (m_postFft.begin() + N, m_postFft.end(), 0.0f);
            m_frame.window().multiplyWithWindowingTable (m_preFft.data(),  (size_t) N);
            m_frame.window().multiplyWithWindowingTable (m_postFft.data(), (size_t) N);
            m_frame.fft().performRealOnlyForwardTransform (m_preFft.data(),  true);
            m_frame.fft().performRealOnlyForwardTransform (m_postFft.data(), true);
            if (! allFinite (m_preFft.data(), (size_t) (2 * N)) || ! allFinite (m_postFft.data(), (size_t) (2 * N)))
                return;

            juce::ScopedLock sl (m_lock);
            if (gen != m_gen.load()) return;   // reset during the FFTs: this frame is from before it
            for (int k = 0; k < bins; ++k)
            {
                const double pr = m_preFft [(size_t) (k * 2)], pi = m_preFft [(size_t) (k * 2 + 1)];
                const double qr = m_postFft[(size_t) (k * 2)], qi = m_postFft[(size_t) (k * 2 + 1)];

                const double sxx = pr * pr + pi * pi;
                const double syy = qr * qr + qi * qi;
                const double sxyRe = pr * qr + pi * qi;   // Re{conj(P)·Q}
                const double sxyIm = pr * qi - pi * qr;   // Im{conj(P)·Q}

                const auto K = (size_t) k;
                m_Sxx  [K] = m_Sxx  [K] * kDecay + sxx   * (1.0 - kDecay);
                m_Syy  [K] = m_Syy  [K] * kDecay + syy   * (1.0 - kDecay);
                m_SxyRe[K] = m_SxyRe[K] * kDecay + sxyRe * (1.0 - kDecay);
                m_SxyIm[K] = m_SxyIm[K] * kDecay + sxyIm * (1.0 - kDecay);
            }
            m_frames = juce::jmin (m_frames + 1, 1 << 20);

            // Bulk latency: every frame until the eighth (a large frame takes a
            // while to arrive), then every eighth. PHAT-weighted cross-spectrum →
            // impulse response; its peak is the bulk delay.
            if (m_frames <= 8 || m_frames % 8 == 0)
                m_latency = m_frame.phatLatency (m_SxyRe.data(), m_SxyIm.data());
        }

        static bool allFinite (const float* v, size_t n)
        {
            return std::all_of (v, v + n, [] (float x) { return std::isfinite (x); });
        }

        EqFrame&  m_frame;
        EqWorker& m_worker;

        // Audio thread.
        std::vector<float>    m_preAccum, m_postAccum;   // size()
        int                   m_pos = 0;
        uint32_t              m_seenGen = 0;

        // The slot handed to the worker.
        std::vector<float>    m_job[2];   // size() each
        std::atomic<bool>     m_jobReady { false };
        uint32_t              m_jobGen = 0;

        // The worker's (under its work lock).
        std::vector<float>    m_preFft, m_postFft;   // 2·size()

        // Exponentially-averaged cross/auto spectra (double for numeric
        // headroom), under m_lock.
        std::vector<double>   m_Sxx;     // |Pre|²             (bins)
        std::vector<double>   m_Syy;     // |Post|²
        std::vector<double>   m_SxyRe;   // Re{conj(Pre)·Post}
        std::vector<double>   m_SxyIm;   // Im{conj(Pre)·Post}
        int                   m_frames = 0;
        // Bulk Pre→Post latency (samples), estimated from the cross-spectrum so the
        // Linear view can de-rotate the pure-delay phase ramp.
        int                   m_latency = 0;
        // read()'s snapshot (message thread only), so the maths runs outside
        // m_lock instead of making the worker wait for it.
        mutable std::vector<double> m_snapSxx, m_snapSyy, m_snapSxyRe, m_snapSxyIm;

        mutable juce::CriticalSection m_lock;
        std::atomic<uint32_t>         m_gen { 0 };
    };
}
