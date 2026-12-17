/*
  ==============================================================================
    PnsAnalysis.h  —  signal measurements behind the editor's plain-language
    readouts, as free functions over plain sample arrays.

    Kept out of the views (and free of JUCE) so the unit tests in tools/tests
    can check them directly: delay-aligned gain reduction and what a plugin
    did to the shape of a waveform. The delay between Pre and Post is in
    PnsLag.h, the FFT in PnsFft.h.
  ==============================================================================
*/

#pragma once

#include "PnsFft.h"
#include "PnsLag.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace pns::analysis
{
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

    // The window for an n-point frame, kept by whoever analyses frames of
    // one size again and again: it costs 7n cosines to make.
    struct Bh7Window
    {
        std::vector<double> w;
        const std::vector<double>& of (int n)
        {
            if ((int) w.size() != n) blackmanHarris7 (w, n);
            return w;
        }
    };

    // Amplitude spectrum (peak-scaled: a bin-centred sine of amplitude A reads
    // A at its bin) of one n-point frame, n = 2^m, through the 7-term window.
    // `out` gets n/2 + 1 bins; `powerOut`, if given, the raw |X|² per bin.
    inline void amplitudeSpectrum (const double* x, int n, Bh7Window& window, std::vector<double>& out,
                                   std::vector<double>* powerOut = nullptr)
    {
        const auto& w = window.of (n);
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

    // One frame on its own, its window made for it.
    inline void amplitudeSpectrum (const double* x, int n, std::vector<double>& out,
                                   std::vector<double>* powerOut = nullptr)
    {
        Bh7Window window;
        amplitudeSpectrum (x, n, window, out, powerOut);
    }

    // A tone's main lobe in the 7-term window: ±kBh7Lobe bins.
    inline constexpr int kBh7Lobe = 7;
    // A tone or product 10 dB over the noise floor counts.
    inline constexpr double kClearOfFloor = 3.1623;

    // The peak amplitude of a tone centred on bin `c` of a peak-scaled
    // spectrum: the power summed over its main lobe, less the noise expected
    // in those bins, so a tone a little off its bin still reads its full
    // level. For a peak-scaled spectrum the sum of squares over a tone's
    // whole lobe is A²·ENBW (in bins).
    inline double lobePeakAmp (const std::vector<double>& ampSpec, int c, double floorAmp)
    {
        const int bins = (int) ampSpec.size();
        double p = 0.0;
        int    m = 0;
        for (int k = std::max (1, c - kBh7Lobe); k <= std::min (bins - 1, c + kBh7Lobe); ++k, ++m)
            p += ampSpec[(size_t) k] * ampSpec[(size_t) k];
        // Noise bins have a Rayleigh amplitude: mean power = median² / ln 2.
        p = std::max (0.0, p - m * floorAmp * floorAmp / 0.693147);
        return std::sqrt (p / blackmanHarris7Enbw());
    }

    struct Harmonics
    {
        static constexpr int kNum = 8;            // H1..H8
        double amp[kNum] {};                      // linear peak amplitude, 0 = not measurable
        bool   inBand[kNum] {};                   // below Nyquist
        double thdPct  = 0.0;                     // sqrt(H2²+..+H8²)/H1, %
        double floorDb = -300.0;                  // median per-bin level around the harmonics, dBFS
    };

    // The median bin level from half the fundamental to past H8, clear of
    // every harmonic's lobe: the noise floor the harmonics are read against.
    inline double harmonicFloorAmp (const std::vector<double>& ampSpec, double binW, double f0)
    {
        const int bins = (int) ampSpec.size();
        std::vector<double> floorBins;
        const int lo = std::max (1, (int) (0.5 * f0 / binW));
        const int hi = std::min (bins - 2, (int) (8.5 * f0 / binW));
        for (int k = lo; k <= hi; ++k)
        {
            const double h = k * binW / f0;                 // position in harmonic units
            const double nearest = std::max (1.0, std::round (h));
            if (std::abs (k - nearest * f0 / binW) <= kBh7Lobe + 2) continue;
            floorBins.push_back (ampSpec[(size_t) k]);
        }
        if (floorBins.empty()) return 0.0;
        auto mid = floorBins.begin() + (long) (floorBins.size() / 2);
        std::nth_element (floorBins.begin(), mid, floorBins.end());
        return *mid;
    }

    // sqrt(H2²+..+H8²)/H1, %; 0 with no fundamental.
    inline double thdPctOf (const Harmonics& r)
    {
        if (r.amp[0] <= 0.0) return 0.0;
        double sumSq = 0.0;
        for (int h = 1; h < Harmonics::kNum; ++h) sumSq += r.amp[h] * r.amp[h];
        return 100.0 * std::sqrt (sumSq) / r.amp[0];
    }

    // Reads H1..H8 of fundamental f0 from an amplitude spectrum made by
    // amplitudeSpectrum (n-point frame). Each harmonic is its lobe's peak
    // amplitude (lobePeakAmp). The floor is the median bin level between the
    // harmonics; a harmonic less than 10 dB above it reads as not measurable
    // (amp 0) and leaves THD alone.
    inline Harmonics measureHarmonics (const std::vector<double>& ampSpec, int n,
                                       double sampleRate, double f0)
    {
        Harmonics r;
        if (n <= 0 || sampleRate <= 0.0 || f0 <= 0.0 || (int) ampSpec.size() < n / 2 + 1) return r;
        const double binW = sampleRate / n;
        const double floorAmp = harmonicFloorAmp (ampSpec, binW, f0);
        r.floorDb = 20.0 * std::log10 (std::max (floorAmp, 1.0e-15));
        for (int h = 0; h < Harmonics::kNum; ++h)
        {
            const double fh = f0 * (h + 1);
            if (fh >= 0.5 * sampleRate - (kBh7Lobe + 1) * binW) break;
            r.inBand[h] = true;
            const double a = lobePeakAmp (ampSpec, (int) std::lround (fh / binW), floorAmp);
            r.amp[h] = (h == 0 || a > floorAmp * kClearOfFloor) ? a : 0.0;
        }
        r.thdPct = thdPctOf (r);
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
