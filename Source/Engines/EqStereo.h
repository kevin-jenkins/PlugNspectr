/*
  ==============================================================================
    EqStereo.h  —  the EQ Curve's two-curve measurement: the plugin's full
    2x2 response. Pre sends independent noise to L and R (scope::StimStereo);
    per bin we average the input and output cross-spectral matrices and solve
    H = Syx · Sxx⁻¹, which gives L→L, R→R and both crosstalk paths at once.
    The same H in the Mid/Side basis is T·H·T⁻¹ (T = ½[[1,1],[1,-1]]), so one
    measurement serves both views.

    Framed and handed to the EQ worker like the one-curve engine
    (EqMono.h); the averages are published under lock().
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "EqFrame.h"
#include "EqWorker.h"
#include "Dsp/InvalidOutput.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace scope
{
    class EqStereo
    {
    public:
        struct Result
        {
            // Curve 0 = L (or Mid), curve 1 = R (or Side): the response of each
            // output to its own input.
            std::vector<float> magDb[2], phase[2], coh[2];   // fftSize/2+1 bins each
            // Crosstalk: [0] = input 0 into output 1 (L→R, Mid→Side),
            //            [1] = input 1 into output 0 (R→L, Side→Mid). dB re input.
            std::vector<float> xtalkDb[2];
            int    fftSize        = 0;
            int    frames         = 0;
            int    latencySamples = 0;
            int    alignSamples   = 0;
            double sampleRate     = 0.0;
        };

        EqStereo (EqFrame& frame, EqWorker& worker) : m_frame (frame), m_worker (worker) {}

        // Message thread, holding every EQ lock (lock() included), after the
        // frame has been resized to n.
        void resize (int n)
        {
            const int bins = n / 2 + 1;
            for (auto& v : m_job) v.assign ((size_t) n, 0.0f);
            m_jobReady.store (false);
            ++m_gen;
            for (int c = 0; c < 4; ++c)
            {
                m_acc[c].assign ((size_t) n, 0.0f);
                m_fft[c].assign ((size_t) (2 * n), 0.0f);
            }
            m_mimo = Accum (bins);
            m_latRe.assign ((size_t) bins, 0.0);
            m_latIm.assign ((size_t) bins, 0.0);
            m_pos = 0; m_frames = 0; m_latency = 0;
        }

        // Audio thread (or a test seam), holding the frame's resize lock:
        // time-aligned raw Pre/Post L and R into the frame being filled. gen
        // and inlineFft as EqMono::push.
        void push (const float* preL, const float* preR, const float* postL, const float* postR, int n,
                   bool inlineFft, uint32_t gen)
        {
            if (preL == nullptr || preR == nullptr || postL == nullptr || postR == nullptr) return;
            const float* src[4] = { preL, preR, postL, postR };
            const int N = m_frame.size();

            // A reset from the UI (`gen`, as in EqMono::push): the frame
            // being filled is ours, restart it here.
            if (gen != m_seenGen) { m_seenGen = gen; m_pos = 0; }

            for (int i = 0; i < n; ++i)
            {
                for (int c = 0; c < 4; ++c) m_acc[c][(size_t) m_pos] = src[c][i];
                if (++m_pos < N) continue;

                if (inlineFft)
                {
                    const juce::ScopedLock work (m_worker.workLock());
                    const float* f[4] = { m_acc[0].data(), m_acc[1].data(), m_acc[2].data(), m_acc[3].data() };
                    processFrame (f, gen);
                }
                else if (! m_jobReady.load (std::memory_order_acquire))
                {
                    for (int c = 0; c < 4; ++c) std::copy (m_acc[c].begin(), m_acc[c].end(), m_job[c].begin());
                    m_jobGen = gen;
                    m_jobReady.store (true, std::memory_order_release);
                    m_worker.wake();   // never blocks
                }
                for (int c = 0; c < 4; ++c)                          // 50 % overlap, as the mono engine
                    std::copy (m_acc[c].begin() + N / 2, m_acc[c].end(), m_acc[c].begin());
                m_pos = N / 2;
            }
        }

        // The worker, under its work lock: the frame handed over, if any.
        void runJob()
        {
            if (m_jobReady.load (std::memory_order_acquire))
            {
                const float* f[4] = { m_job[0].data(), m_job[1].data(), m_job[2].data(), m_job[3].data() };
                processFrame (f, m_jobGen);
                m_jobReady.store (false, std::memory_order_release);
            }
        }
        // A frame is waiting for the worker.
        bool jobPending() const { return m_jobReady.load(); }

        // Message thread: the curves, in L/R or Mid/Side. Leaves alignSamples
        // and sampleRate.
        void read (Result& out, bool midSide) const
        {
            {
                juce::ScopedLock sl (m_lock);
                m_snap             = m_mimo;
                out.frames         = m_frames;
                out.latencySamples = m_latency;
            }
            const int bins   = (int) m_snap.sxx[0][0].size();
            out.fftSize      = (bins - 1) * 2;
            for (int i = 0; i < 2; ++i)
                for (auto* v : { &out.magDb[i], &out.phase[i], &out.coh[i], &out.xtalkDb[i] })
                    v->resize ((size_t) bins);

            for (int k = 0; k < bins; ++k)
            {
                Spectra s = spectraAt (m_snap, k);
                if (midSide)
                {
                    toMidSide (s.sxx); toMidSide (s.syx); toMidSide (s.syy);
                }
                C H[2][2] {};
                const bool ok = solve (s, H);
                writeBin (s, ok, H, k, out);
            }
        }

        // Any thread but the audio thread: start the average over. The audio
        // thread restarts its frame; frames in flight are dropped.
        void reset()
        {
            for (;;)
            {
                const int bins = m_frame.bins();
                Accum fresh (bins);               // allocate outside the lock the worker takes
                if (m_resetPauseForTest) m_resetPauseForTest();
                const juce::ScopedLock sl (m_lock);
                if (bins != m_frame.bins()) continue;   // resized since (a resize holds this lock): size it again
                std::swap (m_mimo, fresh);
                m_frames  = 0;
                m_latency = 0;
                ++m_gen;
                return;
            }                                     // (the lock is let go before the old vectors are freed)
        }

        // Moved by a reset or resize, as EqMono::generation.
        uint32_t generation() const { return m_gen.load(); }

        // The lock the worker and readers take; the audio thread never does.
        juce::CriticalSection& lock() const { return m_lock; }

        // Test seams: a hook reset() runs between sizing its new accumulator
        // and swapping it in; the accumulator's bins.
        void setResetPauseForTest (std::function<void()> f) { m_resetPauseForTest = std::move (f); }
        int  binsForTest() const { const juce::ScopedLock sl (m_lock); return (int) m_mimo.sxx[0][0].size(); }

    private:
        // Averaged spectral matrices, per bin (double, exponential like EqMono's):
        //   sxx[i][j] = E[X_i·conj(X_j)]  inputs;  syx[i][j] = E[Y_i·conj(X_j)];
        //   syy[i][j] = E[Y_i·conj(Y_j)]  outputs (for coherence).
        struct Accum
        {
            std::vector<std::complex<double>> sxx[2][2], syx[2][2], syy[2][2];
            Accum (int bins = 0)
            {
                for (int i = 0; i < 2; ++i)
                    for (int j = 0; j < 2; ++j)
                    {
                        sxx[i][j].assign ((size_t) bins, {});
                        syx[i][j].assign ((size_t) bins, {});
                        syy[i][j].assign ((size_t) bins, {});
                    }
            }
        };

        using C = std::complex<double>;

        // One bin's spectral matrices, as read() works on them.
        struct Spectra { C sxx[2][2], syx[2][2], syy[2][2]; };

        static Spectra spectraAt (const Accum& a, int k)
        {
            Spectra s;
            for (int i = 0; i < 2; ++i)
                for (int j = 0; j < 2; ++j)
                {
                    s.sxx[i][j] = a.sxx[i][j][(size_t) k];
                    s.syx[i][j] = a.syx[i][j][(size_t) k];
                    s.syy[i][j] = a.syy[i][j][(size_t) k];
                }
            return s;
        }

        // Mid/Side basis: every spectral matrix becomes T·S·T (T real, symmetric).
        static void toMidSide (C s[2][2])
        {
            const C a = s[0][0], b = s[0][1], c = s[1][0], d = s[1][1];
            s[0][0] = 0.25 * (a + b + c + d);  s[0][1] = 0.25 * (a - b + c - d);
            s[1][0] = 0.25 * (a + b - c - d);  s[1][1] = 0.25 * (a - b - c + d);
        }

        // H = Syx · Sxx⁻¹ (Sxx is Hermitian, so its determinant is real). False,
        // and H left alone, unless both inputs are driven, independently.
        static bool solve (const Spectra& s, C H[2][2])
        {
            const double det = (s.sxx[0][0] * s.sxx[1][1] - s.sxx[0][1] * s.sxx[1][0]).real();
            const double scale = s.sxx[0][0].real() * s.sxx[1][1].real();
            if (! (scale > 1.0e-30 && det > 1.0e-9 * scale)) return false;
            for (int i = 0; i < 2; ++i)
            {
                H[i][0] = ( s.syx[i][0] * s.sxx[1][1] - s.syx[i][1] * s.sxx[1][0]) / det;
                H[i][1] = (-s.syx[i][0] * s.sxx[0][1] + s.syx[i][1] * s.sxx[0][0]) / det;
            }
            return true;
        }

        static float dbOf (C h) { return (float) (20.0 * std::log10 (juce::jmax (std::abs (h), 1.0e-9))); }

        // Bin k of the curves from its response H (ok: H was solved).
        static void writeBin (const Spectra& s, bool ok, const C H[2][2], int k, Result& out)
        {
            for (int i = 0; i < 2; ++i)
            {
                out.magDb[i][(size_t) k] = ok ? dbOf (H[i][i]) : -120.0f;
                out.phase[i][(size_t) k] = ok ? (float) std::arg (H[i][i]) : 0.0f;
                // Multiple coherence of output i: the share of its power the two
                // inputs explain, h·Sxx·hᴴ / Syy = Re Σ_j Syx[i][j]·conj(H[i][j]) / Syy.
                const double yy = s.syy[i][i].real();
                const double ex = (s.syx[i][0] * std::conj (H[i][0]) + s.syx[i][1] * std::conj (H[i][1])).real();
                out.coh[i][(size_t) k] = (ok && yy > 1.0e-30) ? (float) juce::jlimit (0.0, 1.0, ex / yy) : 0.0f;
            }
            out.xtalkDb[0][(size_t) k] = ok ? dbOf (H[1][0]) : -120.0f;
            out.xtalkDb[1][(size_t) k] = ok ? dbOf (H[0][1]) : -120.0f;
        }

        // One frame of Pre L/R and Post L/R into the spectral matrices: EQ worker
        // (or a test seam's caller), under the work lock.
        void processFrame (const float* const* frame, uint32_t gen)
        {
            if (gen != m_gen.load()) return;   // reset or resized since: stale
            for (int c = 0; c < 4; ++c)
                if (! allValid (frame[c], (size_t) m_frame.size())) return;
            m_worker.countFrame();
            constexpr double kDecay = 0.9;         // as EqMono
            const int N = m_frame.size(), bins = m_frame.bins();
            {
                for (int c = 0; c < 4; ++c)
                {
                    std::copy (frame[c], frame[c] + N, m_fft[c].begin());
                    std::fill (m_fft[c].begin() + N, m_fft[c].end(), 0.0f);
                    m_frame.window().multiplyWithWindowingTable (m_fft[c].data(), (size_t) N);
                    m_frame.fft().performRealOnlyForwardTransform (m_fft[c].data(), true);
                    if (! allFinite (m_fft[c].data(), (size_t) (2 * N))) return;
                }
                juce::ScopedLock sl (m_lock);
                if (gen != m_gen.load()) return;   // reset during the FFTs: this frame is from before it
                for (int k = 0; k < bins; ++k)
                {
                    using C = std::complex<double>;
                    const C x[2] = { { m_fft[0][(size_t) (2 * k)], m_fft[0][(size_t) (2 * k + 1)] },
                                     { m_fft[1][(size_t) (2 * k)], m_fft[1][(size_t) (2 * k + 1)] } };
                    const C y[2] = { { m_fft[2][(size_t) (2 * k)], m_fft[2][(size_t) (2 * k + 1)] },
                                     { m_fft[3][(size_t) (2 * k)], m_fft[3][(size_t) (2 * k + 1)] } };
                    for (int a = 0; a < 2; ++a)
                        for (int b = 0; b < 2; ++b)
                        {
                            auto upd = [&] (std::vector<C>& v, C s) { v[(size_t) k] = v[(size_t) k] * kDecay + s * (1.0 - kDecay); };
                            upd (m_mimo.sxx[a][b], x[a] * std::conj (x[b]));
                            upd (m_mimo.syx[a][b], y[a] * std::conj (x[b]));
                            upd (m_mimo.syy[a][b], y[a] * std::conj (y[b]));
                        }
                }
                m_frames = juce::jmin (m_frames + 1, 1 << 20);

                // Bulk latency (PHAT, as EqMono), from whichever of the four
                // paths correlates best: summing the direct paths cancels on a plugin
                // that flips one channel, encodes M/S or swaps L and R. Every frame
                // until the first estimate, then every eighth.
                // conj: phatLatency takes conj(Pre)·Post, the mono engine's convention.
                if (m_frames <= 8 || m_frames % 8 == 0)
                {
                    float bestPeak = -1.0f;
                    for (int path = 0; path < 4; ++path)
                    {
                        const auto& s = m_mimo.syx[path / 2][path % 2];
                        for (int k = 0; k < bins; ++k)
                        {
                            m_latRe[(size_t) k] = s[(size_t) k].real();
                            m_latIm[(size_t) k] = s[(size_t) k].imag();
                        }
                        float pk = 0.0f;
                        const int lat = m_frame.phatLatency (m_latRe.data(), m_latIm.data(), &pk);
                        if (pk > bestPeak) { bestPeak = pk; m_latency = lat; }
                    }
                }
            }
        }


        EqFrame&  m_frame;
        EqWorker& m_worker;

        // Audio thread.
        std::vector<float>    m_acc[4];   // pre L, pre R, post L, post R (size())
        int                   m_pos = 0;
        uint32_t              m_seenGen = 0;

        // The slot handed to the worker.
        std::vector<float>    m_job[4];   // size() each
        std::atomic<bool>     m_jobReady { false };
        uint32_t              m_jobGen = 0;

        // The worker's (under its work lock).
        std::vector<float>    m_fft[4];   // their FFT work buffers (2·size())
        std::vector<double>   m_latRe, m_latIm;   // latency scratch (bins)

        // Under m_lock.
        Accum                 m_mimo;
        int                   m_frames = 0;
        int                   m_latency = 0;
        mutable Accum         m_snap;   // read() scratch (message thread)

        mutable juce::CriticalSection m_lock;
        std::atomic<uint32_t>         m_gen { 0 };
        std::function<void()>         m_resetPauseForTest;
    };
}
