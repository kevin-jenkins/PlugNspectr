/*
  ==============================================================================
    PnsLag.h  —  the delay of Post behind Pre: one estimate from a stretch of
    audio, and the lag held from those estimates over time. Free of JUCE so
    the unit tests can check them directly.
  ==============================================================================
*/

#pragma once

#include "PnsFft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace pns::analysis
{
    //==========================================================================
    // Latency of Post behind Pre — everything between the two plugins, which a
    // host keeps even when those plugins are bypassed.
    //
    // pre and post hold the same stretch of time (n samples each, newest last).
    // Coarse pass: 1 ms peak envelopes, Post's last 1.5 s slid against Pre over
    // 0..250 ms, best Pearson match accepted if r > 0.7. Envelopes, so it works
    // on any programme material and survives EQ / saturation changing the
    // waveform. A low-frequency phase shift can move the envelope a bin.
    // Fine pass: cross-correlation of Post's last kFineMs with Pre, within
    // kFineSpanBins envelope bins of the coarse answer, by magnitude so a
    // polarity-inverting plugin still lines up. Only the band from kFineLowHz
    // up counts: there an EQ's group delay is a small fraction of a sample,
    // while below it a low cut or a low bell shifts a mix's waveform by
    // milliseconds and the raw correlation peak with it. If that band holds
    // nothing that matches (a mix with nothing up there, or Post's own noise),
    // the whole band decides, as before.
    //
    // Returns the lag in samples, or -1 when the audio gives no confident
    // answer (too short, too steady, or no convincing match).
    //==========================================================================
    static constexpr int kLagWindowMs = 1500, kMaxLagMs = 250;
    static constexpr int kLagEstimateIntervalMs = 500;   // how often LagTracker re-estimates

    namespace lag
    {
        static constexpr int    kFineMs        = 500;     // fine-pass length: long, to average the mix
        static constexpr int    kFineSpanBins  = 2;       // ± envelope bins around the coarse answer
        static constexpr double kFineLowHz     = 1000.0;  // the fine pass's band starts here
        static constexpr double kFineMinMatch  = 0.5;     // in-band normalised peak needed to trust the band

        // Post's last W samples against Pre at each lag in [lo, hi], through
        // the spectrum: c[k] = sum_i pre[n - W - hi + i + k] · post[n - W + i]
        // is the correlation at lag hi - k. Bins below lowHz are left out.
        // Returns the lag with the largest |c|, and that peak normalised by
        // the two segments' in-band energies in `match` (1 for a pure delay).
        inline int bandCorrelationPeak (const float* pre, const float* post, int n, int W,
                                        int lo, int hi, double sampleRate, double lowHz, double& match)
        {
            const int span = hi - lo;
            int N = 1;
            while (N < W + span) N <<= 1;
            std::vector<double> pr ((size_t) N, 0.0), pi ((size_t) N, 0.0), qr ((size_t) N, 0.0), qi ((size_t) N, 0.0);
            for (int i = 0; i < W + span; ++i) pr[(size_t) i] = pre[n - W - hi + i];
            for (int i = 0; i < W; ++i)        qr[(size_t) i] = post[n - W + i];
            fftInPlace (pr, pi);
            fftInPlace (qr, qi);

            // conj(P)·Q, whose forward FFT is N·c (c is real).
            const int kLow = (int) std::ceil (lowHz * N / sampleRate);
            std::vector<double> xr ((size_t) N, 0.0), xi ((size_t) N, 0.0);
            double ePre = 0.0, ePost = 0.0;
            for (int k = 0; k < N; ++k)
            {
                if (std::min (k, N - k) < kLow) continue;
                const size_t b = (size_t) k;
                xr[b] = pr[b] * qr[b] + pi[b] * qi[b];
                xi[b] = pr[b] * qi[b] - pi[b] * qr[b];
                ePre  += pr[b] * pr[b] + pi[b] * pi[b];
                ePost += qr[b] * qr[b] + qi[b] * qi[b];
            }
            fftInPlace (xr, xi);

            double peak = -1.0;
            int best = lo;
            for (int k = 0; k <= span; ++k)
                if (std::abs (xr[(size_t) k]) > peak) { peak = std::abs (xr[(size_t) k]); best = hi - k; }
            // Parseval: sum x² = sum |X|² / N for each segment; c is N times too big.
            match = ePre > 0.0 && ePost > 0.0 ? peak / std::sqrt (ePre * ePost) : 0.0;
            return best;
        }

        // The fine pass around a coarse answer of `coarse` samples (B a bin).
        inline int fineLag (const float* pre, const float* post, int n, double sampleRate, int coarse, int B)
        {
            const int W  = (int) std::lround (kFineMs * 1.0e-3 * sampleRate);
            const int lo = std::max (0, coarse - kFineSpanBins * B);
            const int hi = std::min (coarse + kFineSpanBins * B, n - W);
            double match = 0.0;
            const int inBand = bandCorrelationPeak (pre, post, n, W, lo, hi, sampleRate, kFineLowHz, match);
            if (match >= kFineMinMatch) return inBand;
            return bandCorrelationPeak (pre, post, n, W, lo, hi, sampleRate, 0.0, match);
        }
    }

    inline int requiredLagSamples (double sampleRate)
    {
        const int B = std::max (1, (int) std::lround (sampleRate / 1000.0));
        return (kLagWindowMs + kMaxLagMs + 1) * B;
    }

    inline int estimateLag (const float* pre, const float* post, int n, double sampleRate)
    {
        if (sampleRate <= 0.0 || n < requiredLagSamples (sampleRate)) return -1;
        const int B = std::max (1, (int) std::lround (sampleRate / 1000.0));
        constexpr int N = kLagWindowMs, L = kMaxLagMs;

        // Envelopes over the newest (N + L) bins of Pre and N bins of Post.
        auto envelope = [B] (const float* x, int bins, std::vector<float>& out)
        {
            out.assign ((size_t) bins, 0.0f);
            for (int b = 0; b < bins; ++b)
            {
                float pk = 0.0f;
                for (int i = 0; i < B; ++i) pk = std::max (pk, std::abs (x[b * B + i]));
                out[(size_t) b] = pk;
            }
        };
        std::vector<float> ePre, ePost;
        envelope (pre  + (n - (N + L) * B), N + L, ePre);
        envelope (post + (n -  N      * B), N,     ePost);

        auto meanSd = [] (const float* x, int m, float& mean, float& sd)
        {
            double s = 0.0, s2 = 0.0;
            for (int i = 0; i < m; ++i) { s += x[i]; s2 += (double) x[i] * x[i]; }
            mean = (float) (s / m);
            sd   = (float) std::sqrt (std::max (0.0, s2 / m - (s / m) * (s / m)));
        };
        float pm, ps;
        meanSd (ePost.data(), N, pm, ps);
        if (ps < 1.0e-4f) return -1;   // too steady or quiet to locate anything

        float bestR = 0.0f; int bestBins = -1;
        for (int lag = 0; lag <= L; ++lag)
        {
            const float* x = ePre.data() + (L - lag);   // Pre, `lag` ms earlier than Post
            float xm, xs;
            meanSd (x, N, xm, xs);
            if (xs < 1.0e-4f) continue;
            double c = 0.0;
            for (int i = 0; i < N; ++i) c += (double) (x[i] - xm) * (ePost[(size_t) i] - pm);
            const float r = (float) (c / N) / (xs * ps);
            if (r > bestR) { bestR = r; bestBins = lag; }
        }
        if (bestBins < 0 || bestR <= 0.7f) return -1;

        return lag::fineLag (pre, post, n, sampleRate, bestBins * B, B);
    }

    //==========================================================================
    // Which lag to line Pre up with, given estimateLag's answers over time.
    //
    // On a plugin that shifts phase (an EQ) the estimates scatter around the
    // true delay, mostly to one side of it (a filter's group delay adds
    // delay), while the true delay stays the most common answer. Every view
    // that compares Pre with Post, the null above all (it restarts its
    // average on any change), needs one steady lag there. So the held lag is
    // the most common of the last kWindowEstimates estimates, and it moves only:
    //   - on a jump: kConfirmEstimates estimates in a row more than kJumpMs
    //     from the held lag, and within kJumpMs of each other. A stray
    //     estimate or two, e.g. from a window straddling a plugin swap, is
    //     not enough. It moves to their median and the window restarts from
    //     them, so a plugin swapped, or its latency changed, is followed in
    //     under two seconds.
    //   - to a new most common value: one seen at least kModeMinCount times
    //     in the window and kModeMargin times more often than the held lag.
    //     Within kNearMs of the held lag, only once the held lag itself has
    //     become rare (seen at most kNearHeldMax times in the window): a
    //     filter that scatters the estimates evenly over a fraction of a
    //     millisecond (a high-pass) mustn't move it from one common value to
    //     the next, but a held lag the estimates no longer give (a first
    //     estimate, or a jump's median, that landed off the true delay) must
    //     move. Off-centre locks correct within seconds, a small real change
    //     within about eight.
    // The first estimate is held as it is until the window says otherwise.
    // The bands are times, not counts of samples: a filter's phase spreads
    // the estimates over the same fraction of a millisecond at any rate.
    //==========================================================================
    class LagHold
    {
    public:
        static constexpr double kJumpMs           = 1.0;   // 48 samples at 48 kHz; wider than an EQ's scatter
        static constexpr int    kConfirmEstimates = 3;     // a jump in ~1.5 s (kLagEstimateIntervalMs each)
        static constexpr int    kWindowEstimates  = 16;    // ~8 s
        static constexpr int    kModeMinCount     = 4;
        static constexpr int    kModeMargin       = 3;
        static constexpr double kNearMs           = 0.3;   // 14 samples at 48 kHz; a high-pass scatters about this far
        static constexpr int    kNearHeldMax      = 1;

        explicit LagHold (double sampleRate)
            : m_jump (toSamples (kJumpMs, sampleRate)), m_near (toSamples (kNearMs, sampleRate)) {}

        int jumpSamples() const { return m_jump; }
        int nearSamples() const { return m_near; }

        // Feed one estimate (>= 0); returns the held lag.
        int offer (int estimate)
        {
            if (m_held < 0) m_held = estimate;
            if (confirmsJump (estimate))
            {
                m_count = 0;
                for (int i = 0; i < m_runLen; ++i) remember (m_run[(size_t) i]);
                auto run = m_run;
                std::nth_element (run.begin(), run.begin() + m_runLen / 2, run.begin() + m_runLen);
                m_held   = run[(size_t) m_runLen / 2];
                m_runLen = 0;
                return m_held;
            }
            remember (estimate);
            followMode();
            return m_held;
        }

    private:
        static int toSamples (double ms, double sampleRate)
        {
            return std::max (1, (int) std::lround (ms * 1.0e-3 * sampleRate));
        }

        // Tracks the run of estimates outside the jump band; true once it confirms.
        bool confirmsJump (int estimate)
        {
            if (std::abs (estimate - m_held) <= m_jump) { m_runLen = 0; return false; }
            if (m_runLen > 0 && std::abs (estimate - m_run[(size_t) m_runLen - 1]) > m_jump) m_runLen = 0;
            m_run[(size_t) m_runLen++] = estimate;
            return m_runLen >= kConfirmEstimates;
        }

        void remember (int estimate)
        {
            if (m_count == kWindowEstimates) std::copy (m_window.begin() + 1, m_window.end(), m_window.begin());
            else ++m_count;
            m_window[(size_t) m_count - 1] = estimate;
        }

        int occurrences (int value) const
        {
            return (int) std::count (m_window.begin(), m_window.begin() + m_count, value);
        }

        void followMode()
        {
            int best = m_held, bestCount = occurrences (m_held);
            const int heldCount = bestCount;
            for (int i = m_count - 1; i >= 0; --i)   // newest first: a tie goes to the newer value
            {
                const int c = occurrences (m_window[(size_t) i]);
                if (c > bestCount) { best = m_window[(size_t) i]; bestCount = c; }
            }
            const bool smallMove = std::abs (best - m_held) <= m_near;
            if (bestCount >= kModeMinCount && bestCount >= heldCount + kModeMargin
                && (! smallMove || heldCount <= kNearHeldMax))
                m_held = best;
        }

        int m_jump, m_near;
        int m_held = -1;
        std::array<int, kWindowEstimates>  m_window {};
        int m_count = 0;
        std::array<int, kConfirmEstimates> m_run {};
        int m_runLen = 0;
    };
}
