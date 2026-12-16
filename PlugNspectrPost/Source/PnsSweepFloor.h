/*
  ==============================================================================
    PnsSweepFloor.h - the noise floor of one analysed sweep
    (kevin-jenkins/biltroy-bench-backlog#86): how large a response read from
    the deconvolved sweep would be if Post held only noise, so the
    Distortion tab can tell a harmonic from the noise around it, and a
    response from no response at all (Post not hearing Pre).

    Noise at Post, deconvolved by the sweep, is spread in time: its part at
    frequency f lands where the sweep played f, shifted back. Over the
    cycle's samples u in [0, cycle) it covers [u - tau(f)], where
    tau(f) = L ln (f / f1) is when the sweep plays f; so at f the response
    holds noise from -tau(f) to cycle - tau(f), at one level throughout.
    Two stretches of that hold no response:
    - after the linear response's tail (from the gap's end on), and
    - before where the kQuietHarmonic-th harmonic would land (higher
      harmonics, if a device makes them, count as noise there).

    The floor's spectrum is measured there, an octave band at a time, each
    band only from the part of the stretches every frequency in it covers,
    in Hann pieces at least as long as a harmonic's window (so they resolve
    what it does) and with a few steps across the band. It is kept as a
    smooth part and tones:
    - smooth: per band, the median of the pieces' mean density over the
      half of them that come longest after a linear response (this
      cycle's, or the last one's for the stretch before), so a tail that
      outlasts the gap (a reverb's) weighs little; between band centres it
      runs straight in log density against log frequency (deconvolved
      noise rises about 3 dB an octave);
    - tones: the bins well over it in the median piece (hum), kept as
      they are.
    A response cut with a window w reads noise of power
        smooth (f) sum w² + sum over tone bins of p |W (f - f_k)|²,
    W being w's spectrum: the noise spectrum seen through the window.

    Limits: a device's own harmonics past H(kQuietHarmonic) count as noise
    (a hard clipper's raise the floor a little); a tail longer than the gap
    raises the floor where it reaches most of a band's pieces; with pieces
    shorter than a window (a 1 s sweep's) a tone under the tone test is
    only smooth floor. Plain C++, no JUCE.
  ==============================================================================
*/

#pragma once

#include "PnsAnalysis.h"
#include "PnsSweepPlan.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace pns
{
namespace sweepfloor
{
    constexpr int    kQuietHarmonic   = 50;     // the stretch before the response stops where H50 would land
    constexpr double kGuardSeconds    = 0.05;   // kept clear of a response's ends (its tail, the window's taper)
    constexpr double kMaxPieceSeconds = 0.25;   // a piece's longest (to 2^n samples)
    constexpr int    kMinPiece        = 256;    // and its shortest
    constexpr int    kStepsPerBand    = 8;      // frequency steps a piece puts across its band, at least
    constexpr double kOldShare        = 0.5;    // the share of a band's pieces, longest after a response, that measure it
    constexpr double kToneOverFloor   = 30.0;   // a bin this far (15 dB) over the smooth floor in most pieces is a tone
    constexpr double kBandLoHz        = sweep::kGridLoHz;

    // One window a response is cut with: `len` samples, tapered (half-
    // cosine) over fadeIn at the start and fadeOut at the end, as
    // SweepEngine cuts them; its energy, and |W|² sampled every fs / m.
    struct Window
    {
        int len = 0;
        double energy = 0.0;                // sum w²
        double sampleRate = 0.0;
        int m = 0;
        std::vector<double> power;          // |W (j fs / m)|², j = 0 .. m / 2

        static double taper (double fromEdge, double fade)
        {
            if (fromEdge >= fade) return 1.0;
            if (fromEdge <= 0.0) return 0.0;
            return 0.5 * (1.0 - std::cos (3.14159265358979323846 * fromEdge / fade));
        }
        static double at (int len, double fadeIn, double fadeOut, int j)
        {
            return taper (j + 0.5, fadeIn) * taper (len - j - 0.5, fadeOut);
        }
        static Window make (int len, double fadeIn, double fadeOut, double sampleRate)
        {
            Window w;
            w.len = std::max (1, len);
            w.sampleRate = sampleRate;
            w.m = sweep::nextPow2 (2 * w.len);
            std::vector<double> re ((size_t) w.m, 0.0), im ((size_t) w.m, 0.0);
            for (int j = 0; j < w.len; ++j)
            {
                re[(size_t) j] = at (w.len, fadeIn, fadeOut, j);
                w.energy += re[(size_t) j] * re[(size_t) j];
            }
            analysis::fftInPlace (re, im);
            w.power.resize ((size_t) (w.m / 2 + 1));
            for (int j = 0; j <= w.m / 2; ++j)
                w.power[(size_t) j] = re[(size_t) j] * re[(size_t) j] + im[(size_t) j] * im[(size_t) j];
            return w;
        }
        // |W (df)|², linearly between samples; 0 past fs / 2.
        double powerAt (double df) const
        {
            const double b = std::abs (df) * m / sampleRate;
            const int k = (int) std::floor (b);
            if (k + 1 >= (int) power.size()) return 0.0;
            const double a = b - k;
            return power[(size_t) k] * (1.0 - a) + power[(size_t) k + 1] * a;
        }
    };

    // Octave bands from kBandLoHz to the top a harmonic is read at.
    struct Band { double loHz = 0.0, hiHz = 0.0, psd = -1.0; };   // psd < 0: not measured
    // One bin of a tone: its frequency and its power over the smooth floor
    // (per sample: |W|² times it is what a window reads of it).
    struct ToneBin { double hz = 0.0, power = 0.0; };

    struct NoiseFloor
    {
        std::vector<Band> bands;
        std::vector<ToneBin> tones;

        bool known() const
        {
            return std::any_of (bands.begin(), bands.end(), [] (const Band& b) { return b.psd >= 0.0; });
        }
        static double centre (const Band& b) { return std::sqrt (b.loHz * b.hiHz); }

        // The smooth density at f: between the measured bands' centres,
        // straight in log density against log frequency; the nearest one's
        // past them. < 0 if no band is measured.
        double psdAt (double f) const
        {
            const Band* below = nullptr;
            const Band* above = nullptr;
            for (const auto& b : bands)
            {
                if (b.psd <= 0.0) continue;
                if (centre (b) <= f) below = &b;
                else if (above == nullptr) above = &b;
            }
            if (below == nullptr && above == nullptr) return known() ? 0.0 : -1.0;
            if (below == nullptr) return above->psd;
            if (above == nullptr) return below->psd;
            const double t = std::log (f / centre (*below)) / std::log (centre (*above) / centre (*below));
            return std::exp ((1.0 - t) * std::log (below->psd) + t * std::log (above->psd));
        }

        // The noise power a response cut with `w` reads at f; < 0 if not
        // measured.
        double powerAt (double f, const Window& w) const
        {
            const double smooth = psdAt (f);
            if (smooth < 0.0) return -1.0;
            double p = smooth * w.energy;
            for (const auto& t : tones) p += t.power * w.powerAt (f - t.hz);
            return p;
        }
    };

    // Samples after the sweep's start that it plays f.
    inline double tauSamples (const sweep::Plan& p, double f)
    {
        return p.L * std::log (std::max (f, p.f1) / p.f1) * p.sampleRate;
    }

    // The stretches (circular, from..to) holding only noise for every
    // frequency in [loHz, hiHz], with the linear response at `delay`.
    struct Stretch { double from, to; };
    inline std::vector<Stretch> quietStretches (const sweep::Plan& p, double loHz, double hiHz, int delay)
    {
        const double guard = kGuardSeconds * p.sampleRate;
        const Stretch after  { delay + p.gapSamples + guard, p.cycleSamples - tauSamples (p, hiHz) };
        const Stretch before { -tauSamples (p, loHz),
                               delay + sweep::harmonicDelaySamples (p, kQuietHarmonic) - guard };
        std::vector<Stretch> out;
        for (const auto& s : { after, before })
            if (s.to > s.from) out.push_back (s);
        return out;
    }

    // One Hann piece of `h` (circular) from `start`: |FFT|² / sum w² over
    // bins k0..k1 (white noise of variance s² reads s² in each). A device
    // blowing up makes them NaN, and every floor with them: no point of
    // such a capture is heard.
    inline std::vector<double> pieceBins (const std::vector<double>& h, int start, int n, int k0, int k1)
    {
        const int M = (int) h.size();
        std::vector<double> re ((size_t) n), im ((size_t) n, 0.0);
        double wSum = 0.0;
        for (int j = 0; j < n; ++j)
        {
            const double w = 0.5 * (1.0 - std::cos (2.0 * 3.14159265358979323846 * (j + 0.5) / n));
            re[(size_t) j] = w * h[(size_t) (((start + j) % M + M) % M)];
            wSum += w * w;
        }
        analysis::fftInPlace (re, im);
        std::vector<double> out;
        for (int k = k0; k <= k1; ++k)
            out.push_back ((re[(size_t) k] * re[(size_t) k] + im[(size_t) k] * im[(size_t) k]) / wSum);
        return out;
    }

    // A band's piece length: at least `minLen` and kStepsPerBand steps
    // across it, within kMinPiece..kMaxPieceSeconds. A band no stretch
    // holds one of has no pieces, and isn't measured.
    inline int pieceLength (const sweep::Plan& p, double loHz, double hiHz, int minLen)
    {
        const int longest = sweep::nextPow2 ((int) std::lround (kMaxPieceSeconds * p.sampleRate));
        const int want = std::max (minLen, (int) std::ceil (kStepsPerBand * p.sampleRate / (hiHz - loHz)));
        return std::clamp (sweep::nextPow2 (want), kMinPiece, longest);
    }

    // The median of v (reordered); of an even count the upper middle one
    // (of two pieces, the larger: the floor errs high, toward "<fl").
    inline double median (std::vector<double>& v)
    {
        const auto mid = v.begin() + (long) (v.size() / 2);
        std::nth_element (v.begin(), mid, v.end());
        return *mid;
    }

    // Bins over kToneOverFloor times `typical`. A tone's skirt under that
    // stays in the smooth floor (it reads 1-2 dB high next to strong hum).
    inline std::vector<uint8_t> toneBins (const std::vector<double>& spectrum, double typical)
    {
        std::vector<uint8_t> tone (spectrum.size(), 0);
        for (size_t k = 0; k < spectrum.size(); ++k) tone[k] = spectrum[k] > kToneOverFloor * typical ? 1 : 0;
        return tone;
    }

    // How long after a linear response (the cycle repeats: the last one's
    // is a cycle earlier) sample `at` of the deconvolved sweep comes.
    inline double age (const sweep::Plan& p, double at, int delay)
    {
        const double c = p.cycleSamples;
        return std::fmod (std::fmod (at - delay, c) + c, c);
    }

    // One band's pieces: half-overlapping, back from each quiet stretch's
    // far end; the kOldShare (at least one) whose start comes longest
    // after a response; bins k0..k1.
    inline std::vector<std::vector<double>> bandPieces (const sweep::Plan& p, const std::vector<double>& h, int delay,
                                                        const Band& b, int n, int k0, int k1)
    {
        std::vector<double> starts;
        for (const auto& s : quietStretches (p, b.loHz, b.hiHz, delay))
            for (double at = s.to - n; at >= s.from; at -= 0.5 * n) starts.push_back (std::floor (at));
        std::sort (starts.begin(), starts.end(), [&] (double x, double y) { return age (p, x, delay) > age (p, y, delay); });
        starts.resize ((size_t) std::ceil (kOldShare * (double) starts.size()));
        std::vector<std::vector<double>> out;
        for (double at : starts) out.push_back (pieceBins (h, (int) at, n, k0, k1));
        return out;
    }

    // One band: its smooth density (the median of its pieces' mean over
    // bins that are not tones) and its tone bins (the median piece's over
    // kToneOverFloor times the band's), with their power over it.
    inline void measureBand (const sweep::Plan& p, const std::vector<double>& h, int delay, int minLen,
                             Band& b, std::vector<ToneBin>& tones)
    {
        const int n = pieceLength (p, b.loHz, b.hiHz, minLen);
        const int k0 = std::max (1, (int) std::ceil (b.loHz * n / p.sampleRate));
        const int k1 = std::min (n / 2 - 1, (int) std::ceil (b.hiHz * n / p.sampleRate) - 1);
        if (k1 < k0) return;
        const auto pieces = bandPieces (p, h, delay, b, n, k0, k1);
        if (pieces.empty()) return;

        const size_t bins = (size_t) (k1 - k0 + 1);
        std::vector<double> spectrum (bins), across;
        for (size_t k = 0; k < bins; ++k)
        {
            across.clear();
            for (const auto& pc : pieces) across.push_back (pc[k]);
            spectrum[k] = median (across);
        }
        std::vector<double> sorted = spectrum;
        const auto tone = toneBins (spectrum, median (sorted));

        std::vector<double> means;
        for (const auto& pc : pieces)
        {
            double sum = 0.0;
            int used = 0;
            for (size_t k = 0; k < bins; ++k)
                if (! tone[k]) { sum += pc[k]; ++used; }
            if (used > 0) means.push_back (sum / used);
        }
        if (means.empty()) return;
        b.psd = median (means);
        for (size_t k = 0; k < bins; ++k)
            if (tone[k])
                tones.push_back ({ (k0 + (double) k) * p.sampleRate / n, std::max (0.0, spectrum[k] - b.psd) / n });
    }

    // The floor of `h` (the deconvolved sweep, plan.fftSize samples), its
    // pieces at least `minLen` long where they fit.
    inline NoiseFloor estimate (const sweep::Plan& p, const std::vector<double>& h, int delay, int minLen)
    {
        NoiseFloor nf;
        if (! p.valid || h.empty()) return nf;
        const double top = sweep::harmonicTopHz (p);
        for (double lo = kBandLoHz; lo < top; lo *= 2.0)
        {
            Band b { lo, std::min (2.0 * lo, top) };
            measureBand (p, h, delay, minLen, b, nf.tones);
            nf.bands.push_back (b);
        }
        return nf;
    }
}
} // namespace pns
