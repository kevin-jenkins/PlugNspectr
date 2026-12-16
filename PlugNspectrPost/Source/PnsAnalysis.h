/*
  ==============================================================================
    PnsAnalysis.h  —  signal measurements behind the editor's plain-language
    readouts, as free functions over plain sample arrays.

    Kept out of the views (and free of JUCE) so the unit tests in tools/tests
    can check them directly: latency between Pre and Post, delay-aligned gain
    reduction, and what a plugin did to the shape of a waveform.
  ==============================================================================
*/

#pragma once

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
    // waveform. Fine pass: raw cross-correlation within one envelope bin of the
    // coarse answer, by magnitude so a polarity-inverting plugin still lines up.
    //
    // Returns the lag in samples, or -1 when the audio gives no confident
    // answer (too short, too steady, or no convincing match).
    //==========================================================================
    static constexpr int kLagWindowMs = 1500, kMaxLagMs = 250;
    static constexpr int kLagEstimateIntervalMs = 500;   // how often LagTracker re-estimates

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

        constexpr int kFine = 4096;
        const int coarse = bestBins * B;
        double bestC = -1.0; int best = coarse;
        for (int lag = std::max (0, coarse - B); lag <= coarse + B; ++lag)
        {
            if (kFine + lag > n) break;
            const float* q = post + (n - kFine);
            const float* p = pre  + (n - kFine - lag);
            double c = 0.0;
            for (int i = 0; i < kFine; ++i) c += (double) p[i] * q[i];
            if (std::abs (c) > bestC) { bestC = std::abs (c); best = lag; }
        }
        return best;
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

    //==========================================================================
    // Gain reduction of an already delay-aligned Pre / Post stretch, measured as
    // RMS over consecutive windows (so a sub-millisecond residual skew can't
    // turn a transient into a fake dip) that cover the whole stretch.
    //
    // Per window: Pre below -60 dBFS is "not audible" and skipped; otherwise
    // min (0, post - pre) dB with a 0.2 dB dead band so float noise on identical
    // signals reads as 0. The result carries the mean over audible windows (for
    // averages) and the deepest one (for peaks), so a limiter grabbing for a few
    // milliseconds anywhere in the stretch is seen.
    //==========================================================================
    struct GainReduction
    {
        bool  audible = false;
        float meanDb  = 0.0f;   // ≤ 0
        float minDb   = 0.0f;   // ≤ 0, the deepest window
    };

    inline GainReduction gainReduction (const float* pre, const float* post, int n, int window)
    {
        GainReduction out;
        if (n <= 0) return out;
        window = std::max (1, std::min (window, n));
        double sum = 0.0; int count = 0;
        // Windows step back from the newest sample; if they don't divide n, one
        // last window is pinned to the oldest sample (overlapping its neighbour)
        // so every sample is looked at.
        for (int end = n; ; )
        {
            const int start = std::max (0, end - window), stop = start + window;
            double ep = 0.0, eq = 0.0;
            for (int i = start; i < stop; ++i)
            {
                ep += (double) pre[i]  * pre[i];
                eq += (double) post[i] * post[i];
            }
            const double preRms = std::sqrt (ep / window), postRms = std::sqrt (eq / window);
            if (preRms >= 1.0e-3)
            {
                float gr = (float) (20.0 * std::log10 (std::max (postRms, 1.0e-6) / preRms));
                gr = gr > -0.2f ? 0.0f : gr;
                sum += gr; ++count;
                out.minDb = std::min (out.minDb, gr);
            }
            if (start == 0) break;
            end = start;
        }
        if (count > 0) { out.audible = true; out.meanDb = (float) (sum / count); }
        return out;
    }

    //==========================================================================
    // Waveform shape. Crest = peak / RMS in dB: lower means rounder, flatter
    // peaks. "Flat" = share of samples within 0.1% of the peak: ~0 for a sine
    // or soft saturation, 20%+ once a hard clip holds the wave at the ceiling.
    //==========================================================================
    struct Shape
    {
        float peak = 0.0f, rms = 0.0f, crestDb = 0.0f, flat = 0.0f;
    };

    inline Shape measureShape (const float* x, int n)
    {
        Shape s;
        if (n < 2) return s;
        double e = 0.0;
        for (int i = 0; i < n; ++i) { e += (double) x[i] * x[i]; s.peak = std::max (s.peak, std::abs (x[i])); }
        s.rms = (float) std::sqrt (e / n);
        int atPeak = 0;
        for (int i = 0; i < n; ++i) if (std::abs (x[i]) >= 0.999f * s.peak) ++atPeak;
        s.flat    = (float) atPeak / (float) n;
        s.crestDb = s.rms > 1.0e-6f ? 20.0f * std::log10 (s.peak / s.rms) : 0.0f;
        return s;
    }

    enum class ShapeChange { Unchanged, HardClip, Rounded, Sharper };

    // Thresholds tuned on a sine: a hard clip of even 1 dB holds 20%+ of the
    // cycle at the peak, tanh saturation ~3% at moderate drive; tanh rounds the
    // crest by ~0.4 dB already at light drive.
    inline ShapeChange classifyShape (const Shape& pre, const Shape& post)
    {
        const float crestDelta = post.crestDb - pre.crestDb;
        if (post.flat - pre.flat > 0.15f) return ShapeChange::HardClip;
        if (crestDelta < -0.4f)          return ShapeChange::Rounded;
        if (crestDelta >  1.0f)          return ShapeChange::Sharper;
        return ShapeChange::Unchanged;
    }

    //==========================================================================
    // Crosstalk readout of a two-curve EQ measurement: the median, 100 Hz to
    // 10 kHz (to Nyquist where lower), of a per-bin crosstalk curve in dB from
    // an n-point FFT. Single bins scatter by the estimator's variance; the
    // median is what the plugin does.
    inline float medianCrosstalkDb (const float* xtalkDb, int n, double sampleRate)
    {
        if (n <= 0 || sampleRate <= 0.0) return -120.0f;
        const int lo = std::max (1, (int) std::lround (100.0 * n / sampleRate));
        const int hi = std::min (n / 2, (int) std::lround (std::min (10000.0, 0.45 * sampleRate) * n / sampleRate));
        if (hi < lo) return -120.0f;
        std::vector<float> v (xtalkDb + lo, xtalkDb + hi + 1);
        std::nth_element (v.begin(), v.begin() + (long) (v.size() / 2), v.end());
        return v[v.size() / 2];
    }

    //==========================================================================
    // Harmonics measurement (measurement-grade, deep floor).
    //
    // Method: Pre plays a tone snapped to an odd bin of an N-point frame
    // (coherentToneHz), so the tone, and every harmonic of it, repeats exactly
    // once per frame. Post averages successive frames in the time domain
    // (coherent averaging: the tone adds up, uncorrelated noise does not), then
    // one double-precision FFT with a 7-term Blackman-Harris window (sidelobes
    // about -180 dB) turns the averaged frame into a spectrum. An odd bin keeps
    // float rounding of the sine from repeating at a shorter period, which
    // would gather it into spurs instead of spreading it below the floor.
    //==========================================================================

    // Frame length for the Harmonics FFT: bins of 1.5 Hz or finer at any rate,
    // doubled for a tone under 24 bins (below ~35 Hz) so its harmonics stay
    // clear of each other's main lobes (±7 bins) with room between them to
    // read the floor. harmonicsMaxFftSize is the most it can ask for.
    // The test tone before anyone has asked for one.
    inline constexpr double kDefaultToneHz = 1000.0;

    inline int harmonicsFftSize (double sampleRate, double toneHz = kDefaultToneHz)
    {
        int n = sampleRate <= 50000.0  ? 1 << 15     // 32768: 1.46 Hz at 48 kHz
              : sampleRate <= 100000.0 ? 1 << 16     // 65536: 1.46 Hz at 96 kHz
                                       : 1 << 17;    // 131072: 1.46 Hz at 192 kHz
        if (sampleRate > 0.0 && toneHz * n / sampleRate < 24.0) n <<= 1;
        return n;
    }
    inline int harmonicsMaxFftSize (double sampleRate) { return 2 * harmonicsFftSize (sampleRate); }

    // Nearest odd-bin frequency to `hz` for an n-point frame at `sampleRate`,
    // kept inside [loHz, hiHz]: Pre clamps its tone to 20 Hz..20 kHz, and a
    // tone it plays off the snapped bin no longer repeats once per frame, so
    // the coherent average would cancel it.
    inline double coherentToneHz (double hz, double sampleRate, int n,
                                  double loHz = 20.0, double hiHz = 20000.0)
    {
        if (sampleRate <= 0.0 || n <= 0) return hz;
        const double binW = sampleRate / n;
        long k = std::lround (hz / binW);
        if ((k & 1) == 0) k += (hz / binW >= (double) k) ? 1 : -1;
        long kLo = std::max (1L, (long) std::ceil (loHz / binW - 1.0e-9));
        long kHi = std::min ((long) (n / 2 - 1), (long) std::floor (hiHz / binW + 1.0e-9));
        if ((kLo & 1) == 0) ++kLo;                                 // lowest odd bin >= loHz
        if ((kHi & 1) == 0) --kHi;                                 // highest odd bin <= hiHz
        if (kLo <= kHi) k = std::max (kLo, std::min (k, kHi));
        else            k = std::max (1L, std::min (k, (long) (n / 2 - 1)));   // n/2 - 1 is odd
        return (double) k * binW;
    }

    // 7-term Blackman-Harris (periodic form, for FFT analysis).
    inline constexpr double kBh7[7] = { 0.27105140069342, 0.43329793923448, 0.21812299954311,
                                        0.06592544638803, 0.01081174209837, 0.00077658482522,
                                        0.00001388721735 };

    // Its equivalent noise bandwidth in bins: for a cosine sum,
    // sum(w) = n·a0 and sum(w²) = n·(a0² + ½·Σ a_t²).
    inline double blackmanHarris7Enbw()
    {
        double s = kBh7[0] * kBh7[0];
        for (int t = 1; t < 7; ++t) s += 0.5 * kBh7[t] * kBh7[t];
        return s / (kBh7[0] * kBh7[0]);
    }

    inline void blackmanHarris7 (std::vector<double>& w, int n)
    {
        const double* a = kBh7;
        constexpr double twoPi = 6.283185307179586476925;
        w.assign ((size_t) n, 0.0);
        for (int i = 0; i < n; ++i)
        {
            double v = 0.0, sign = 1.0;
            for (int t = 0; t < 7; ++t, sign = -sign)
                v += sign * a[t] * std::cos (twoPi * t * i / n);
            w[(size_t) i] = v;
        }
    }

    // In-place iterative radix-2 complex FFT, double precision. n = 2^m.
    inline void fftInPlace (std::vector<double>& re, std::vector<double>& im)
    {
        const size_t n = re.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) { std::swap (re[i], re[j]); std::swap (im[i], im[j]); }
        }
        constexpr double pi = 3.14159265358979323846;
        for (size_t len = 2; len <= n; len <<= 1)
        {
            const double ang = -2.0 * pi / (double) len;
            const size_t half = len >> 1;
            for (size_t k = 0; k < half; ++k)
            {
                // Twiddles from cos/sin directly (not by recurrence) so the
                // rounding error stays at double epsilon for any N.
                const double wr = std::cos (ang * (double) k), wi = std::sin (ang * (double) k);
                for (size_t s = 0; s < n; s += len)
                {
                    const size_t a = s + k, b = a + half;
                    const double xr = re[b] * wr - im[b] * wi;
                    const double xi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - xr;  im[b] = im[a] - xi;
                    re[a] += xr;         im[a] += xi;
                }
            }
        }
    }

    // Amplitude spectrum (peak-scaled: a bin-centred sine of amplitude A reads
    // A at its bin) of one n-point frame, n = 2^m, through the 7-term window.
    // `out` gets n/2 + 1 bins; `powerOut`, if given, the raw |X|² per bin.
    inline void amplitudeSpectrum (const double* x, int n, std::vector<double>& out,
                                   std::vector<double>* powerOut = nullptr)
    {
        // The window costs 7n cosines; keep the last one (one size in use at a time).
        static thread_local std::vector<double> w;
        if ((int) w.size() != n) blackmanHarris7 (w, n);
        std::vector<double> re ((size_t) n), im ((size_t) n, 0.0);
        double sumW = 0.0;
        for (int i = 0; i < n; ++i) { re[(size_t) i] = x[i] * w[(size_t) i]; sumW += w[(size_t) i]; }
        fftInPlace (re, im);
        const int bins = n / 2 + 1;
        out.assign ((size_t) bins, 0.0);
        if (powerOut != nullptr) powerOut->assign ((size_t) bins, 0.0);
        const double scale = 2.0 / sumW;
        for (int k = 0; k < bins; ++k)
        {
            const double p = re[(size_t) k] * re[(size_t) k] + im[(size_t) k] * im[(size_t) k];
            out[(size_t) k] = std::sqrt (p) * scale;
            if (powerOut != nullptr) (*powerOut)[(size_t) k] = p;
        }
    }

    struct Harmonics
    {
        static constexpr int kNum = 8;            // H1..H8
        double amp[kNum] {};                      // linear peak amplitude, 0 = not measurable
        bool   inBand[kNum] {};                   // below Nyquist
        double thdPct  = 0.0;                     // sqrt(H2²+..+H8²)/H1, %
        double floorDb = -300.0;                  // median per-bin level around the harmonics, dBFS
    };

    // Reads H1..H8 of fundamental f0 from an amplitude spectrum made by
    // amplitudeSpectrum (n-point frame). Each harmonic is the power summed over
    // its window main lobe (±kLobe bins), less the noise expected in those
    // bins, so a tone a little off its bin still reads its full level. The
    // floor is the median bin level between the harmonics; a harmonic less
    // than 10 dB above it reads as not measurable (amp 0) and leaves THD alone.
    inline Harmonics measureHarmonics (const std::vector<double>& ampSpec, int n,
                                       double sampleRate, double f0)
    {
        Harmonics r;
        const int bins = (int) ampSpec.size();
        if (n <= 0 || sampleRate <= 0.0 || f0 <= 0.0 || bins < n / 2 + 1) return r;
        constexpr int kLobe = 7;
        const double binW = sampleRate / n;

        // Floor: bins from half the fundamental to past H8, clear of every lobe.
        std::vector<double> floorBins;
        const int lo = std::max (1, (int) (0.5 * f0 / binW));
        const int hi = std::min (bins - 2, (int) (8.5 * f0 / binW));
        for (int k = lo; k <= hi; ++k)
        {
            const double h = k * binW / f0;                 // position in harmonic units
            const double nearest = std::max (1.0, std::round (h));
            if (std::abs (k - nearest * f0 / binW) <= kLobe + 2) continue;
            floorBins.push_back (ampSpec[(size_t) k]);
        }
        double floorAmp = 0.0;
        if (! floorBins.empty())
        {
            auto mid = floorBins.begin() + (long) (floorBins.size() / 2);
            std::nth_element (floorBins.begin(), mid, floorBins.end());
            floorAmp = *mid;
        }
        r.floorDb = 20.0 * std::log10 (std::max (floorAmp, 1.0e-15));

        // Power over a lobe, converted back to a peak amplitude. For a peak-
        // scaled spectrum the sum of squares over a tone's whole lobe is A²·ENBW
        // (in bins).
        const double enbw = blackmanHarris7Enbw();

        for (int h = 0; h < Harmonics::kNum; ++h)
        {
            const double fh = f0 * (h + 1);
            if (fh >= 0.5 * sampleRate - (kLobe + 1) * binW) break;
            r.inBand[h] = true;
            const int c = (int) std::lround (fh / binW);
            double p = 0.0;
            int    m = 0;
            for (int k = std::max (1, c - kLobe); k <= std::min (bins - 1, c + kLobe); ++k, ++m)
                p += ampSpec[(size_t) k] * ampSpec[(size_t) k];
            // Noise bins have a Rayleigh amplitude: mean power = median² / ln 2.
            p = std::max (0.0, p - m * floorAmp * floorAmp / 0.693147);
            const double a = std::sqrt (p / enbw);
            r.amp[h] = (h == 0 || a > floorAmp * 3.1623) ? a : 0.0;   // 10 dB over the floor
        }
        if (r.amp[0] > 0.0)
        {
            double sumSq = 0.0;
            for (int h = 1; h < Harmonics::kNum; ++h) sumSq += r.amp[h] * r.amp[h];
            r.thdPct = 100.0 * std::sqrt (sumSq) / r.amp[0];
        }
        return r;
    }

    //==========================================================================
    // Tone headline bands: how much the plugin changed Lows / Mids / Highs,
    // from long-term Pre and Post magnitude spectra (linear, bin k at k * binW).
    //
    // A band whose Pre has almost nothing to compare against would otherwise
    // read as an enormous "change": a pan or widener turning a near-mono
    // source into Side content, for example. When `preRef` is given (Pre's
    // L+R, while the analysis channel is Side, L or R), a band where Pre's
    // channel sits more than kContentAddedMarginDb below Pre's L+R is not
    // given a dB figure: it is content added if Post rose to within that
    // margin, too quiet to compare if Post did not rise, and left out if it
    // rose but stayed faint (kevin-jenkins/biltroy-bench-backlog#29).
    //
    // Both 30 dB edges have hysteresis when the caller keeps a ToneEdgeState
    // (cleared whenever the averages restart), so a band near one doesn't
    // flip as the long average drifts (backlog #52):
    // - Pre empty: entered below kContentAddedMarginDb, left only once Pre is
    //   back within kContentAddedLeaveDb (a dB figure vs "added").
    // - Post risen enough to name: entered within kContentAddedMarginDb, left
    //   only once Post falls kContentAddedMarginDb + 6 dB under ("added" vs
    //   left out).
    // Without a state both edges are the hard 30 dB ones.
    //==========================================================================
    static constexpr float kContentAddedMarginDb = 30.0f;   // Pre this far under its L+R: empty
    static constexpr float kContentAddedLeaveDb  = 24.0f;   // ...until it comes back within this
    static constexpr float kEdgeHysteresisDb     = kContentAddedMarginDb - kContentAddedLeaveDb;

    struct ToneEdgeState
    {
        std::array<bool, 3> preEmpty {};   // per band: Pre's channel counts as empty
        std::array<bool, 3> added    {};   // per band: reported as content added
        bool operator== (const ToneEdgeState& o) const { return preEmpty == o.preEmpty && added == o.added; }
    };

    struct ToneBand
    {
        const char* name = "";
        double lo = 0.0, hi = 0.0;
        bool   valid        = false;   // both sides have energy: changeDb means something
        bool   contentAdded = false;   // Pre had next to nothing here and Post rose
        bool   tooQuiet     = false;   // Pre had next to nothing here and Post did not rise
        float  changeDb     = 0.0f;    // Post over Pre, energy in the band
    };

    inline std::array<ToneBand, 3> toneBands (const float* pre, const float* post, const float* preRef,
                                              int numBins, double binW, ToneEdgeState* edge = nullptr)
    {
        std::array<ToneBand, 3> bands {{ { "Lows",    20.0,   250.0 },
                                          { "Mids",   250.0,  4000.0 },
                                          { "Highs", 4000.0, 20000.0 } }};
        const double margin = std::pow (10.0, -kContentAddedMarginDb / 10.0);
        const double leave  = std::pow (10.0, -kContentAddedLeaveDb  / 10.0);
        const double fade   = std::pow (10.0, -(kContentAddedMarginDb + kEdgeHysteresisDb) / 10.0);
        for (size_t i = 0; i < bands.size(); ++i)
        {
            auto& b = bands[i];
            double ePre = 0.0, ePost = 0.0, eRef = 0.0;
            for (int k = 1; k < numBins; ++k)
            {
                const double f = k * binW;
                if (f < b.lo || f >= b.hi) continue;
                ePre  += (double) pre [k] * pre [k];
                ePost += (double) post[k] * post[k];
                if (preRef != nullptr) eRef += (double) preRef[k] * preRef[k];
            }
            if (ePost < 1.0e-12) continue;
            // "Pre had nothing in this channel" needs Pre's L+R to show Pre is
            // there at all; with no reference (L+R) or no Pre (no energy in it
            // either), an empty Pre means there is nothing to compare.
            const bool preThere = preRef != nullptr && eRef > 1.0e-12;
            bool preEmpty = preThere && ePre < eRef * margin;
            if (edge != nullptr)
            {
                bool& low = edge->preEmpty[i];
                low = preThere && ePre < eRef * (low ? leave : margin);
                preEmpty = low;
                if (! low) edge->added[i] = false;
            }
            if (! preThere && ePre < 1.0e-12) continue;
            if (preEmpty)
            {
                // Content the plugin added: Post rose out of the negligible
                // zone (a faint spill, like a shelf's tail on one side, is
                // not worth naming). Not rising at all: too little to put a
                // number on. Rising but still faint: neither.
                const bool rose = ePre < 1.0e-12 || 10.0 * std::log10 (ePost / ePre) >= 1.0;
                const bool wasAdded = edge != nullptr && edge->added[i];
                b.contentAdded = rose && ePost >= eRef * (wasAdded ? fade : margin);
                if (edge != nullptr) edge->added[i] = b.contentAdded;
                b.tooQuiet     = ! rose;
                continue;
            }
            b.valid    = true;
            b.changeDb = (float) (10.0 * std::log10 (ePost / ePre));
        }
        return bands;
    }
}
