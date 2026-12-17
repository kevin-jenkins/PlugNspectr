/*
  ==============================================================================
    PnsImd.h - intermodulation distortion (kevin-jenkins/biltroy-bench-backlog#65):
    the two twin-tone test signals and how their products are read.

    SMPTE: 60 Hz and 7 kHz at 4:1. A nonlinearity modulates the 7 kHz tone
    with the 60 Hz one, so sidebands appear at 7 kHz ± k·60 Hz. IMD is the
    modulation that puts there (IEC 60268-3's modulation method): each pair of
    sidebands summed, the pairs' root sum of squares, over the 7 kHz tone.

    CCIF: 19 kHz and 20 kHz, equal. Products land at the difference, 1 kHz
    (second order), and at 18 and 21 kHz (third order): IEC 60268-3's
    difference-frequency distortion. IMD is the root sum of squares of d2 and
    d3, each over the sum of the two tones.

    Both tones are snapped to odd bins of the Harmonics FFT
    (harmonicsFftSize at the high tone), so the twin tone repeats once per
    frame and Post's coherent average (PnsHarmonics.h) keeps it, as it keeps
    the single tone. Pre plays what twinTone() gives at its sample rate; Post
    reads what it averaged with the same plan, so nothing but the shape
    crosses the IPC.

    Free functions over plain arrays, so the unit tests call them directly.
    Pre includes this file by path: one plan for both.
  ==============================================================================
*/

#pragma once

#include "PnsAnalysis.h"
#include "SharedMemoryBlock.h"   // ToneShape, the command's toneShape values

#include <array>
#include <cmath>
#include <vector>

namespace pns::imd
{
    // A twin-tone standard: its two tones and the low tone's share of the peak.
    enum class Method { Modulation, Difference };   // SMPTE's sidebands, CCIF's difference products

    struct Standard
    {
        Method      method;
        const char* name;    // "SMPTE", "CCIF"
        const char* signal;  // what plays, for the dock: "60 Hz + 7 kHz"
        double lowHz, highHz;
        double lowShare;     // low tone's amplitude over the peak (the high tone's is the rest)
    };

    inline constexpr Standard kSmpte { Method::Modulation, "SMPTE", "60 Hz + 7 kHz", 60.0, 7000.0, 0.8 };    // 4:1
    inline constexpr Standard kCcif  { Method::Difference, "CCIF",  "19 + 20 kHz",   19000.0, 20000.0, 0.5 };  // 1:1

    // The standard a command's toneShape asks for; nullptr: the plain sine.
    inline const Standard* standardFor (uint32_t toneShape)
    {
        switch (toneShape)
        {
            case ToneSmpte: return &kSmpte;
            case ToneCcif:  return &kCcif;
            default:        return nullptr;
        }
    }

    inline constexpr int kLobe = 7;           // 7-term Blackman-Harris main lobe, ±bins
    inline constexpr int kSmpteOrders = 4;    // sideband pairs read: 7 kHz ± 60, 120, 180, 240 Hz
    inline constexpr int kMaxProducts = 2 * kSmpteOrders;
    inline constexpr double kProductClear = 3.1623;   // a product 10 dB over the floor counts
    inline constexpr double kToneClearDb  = 20.0;     // a tone this far over the floor can be measured against
    // Float samples round the tones, which leaves products even with nothing
    // in between: near -165 dB from Pre alone, and a float plugin rounds every
    // sample again, which puts spurs on other bins and moves them with its
    // gain. They are deterministic, so averaging doesn't clear them. Below
    // this (-140 dB of the tones) a reading is float rounding, not IMD.
    inline constexpr double kFloatRoundingRatio = 1.0e-7;

    // The twin tone at a sample rate: both tones on odd bins of an
    // fftSize-point frame, amplitudes as shares of the peak (they sum to 1).
    // Not valid when its highest product would not fit below Nyquist (CCIF
    // under 44.1 kHz): Pre then plays silence and Post says why.
    struct TwinTone
    {
        bool   valid = false;
        double lowHz = 0.0, highHz = 0.0;
        double lowAmp = 0.0, highAmp = 0.0;
        int    fftSize = 0;
    };

    // The highest frequency a standard's reading needs.
    inline double topProductHz (const Standard& s, double lowHz, double highHz)
    {
        return s.method == Method::Difference ? 2.0 * highHz - lowHz : highHz + kSmpteOrders * lowHz;
    }

    inline TwinTone twinTone (const Standard& s, double sampleRate)
    {
        TwinTone t;
        if (sampleRate <= 0.0) return t;
        const int n = analysis::harmonicsFftSize (sampleRate, s.highHz);
        t.fftSize = n;
        t.highHz  = analysis::coherentToneHz (s.highHz, sampleRate, n);
        t.lowHz   = analysis::coherentToneHz (s.lowHz,  sampleRate, n);
        t.lowAmp  = s.lowShare;
        t.highAmp = 1.0 - s.lowShare;
        const double binW = sampleRate / n;
        t.valid = t.lowHz < t.highHz
               && topProductHz (s, t.lowHz, t.highHz) < 0.5 * sampleRate - (kLobe + 2) * binW;
        return t;
    }

    // One intermodulation product: where it is, its order, its peak amplitude
    // (0: not 10 dB clear of the floor).
    struct Product
    {
        double hz = 0.0;
        int    order = 0;
        double amp = 0.0;
    };

    // What one side (Pre or Post) of a twin-tone measurement reads.
    struct Reading
    {
        bool   valid = false;           // both tones stand kToneClearDb over the floor
        double lowAmp = 0.0, highAmp = 0.0;
        std::array<Product, kMaxProducts> products {};
        int    numProducts = 0;
        double ratio = 0.0;             // IMD as a fraction (0.01 = 1 %); 0 when no product is read
        double floorRatio = 0.0;        // what IMD would read with every product at the floor
        double floorDb = -300.0;        // median bin level around the products, dBFS
        bool   noProducts() const { return valid && ratio <= 0.0; }   // none stood over the floor
        double pct() const { return 100.0 * ratio; }
        double db()  const { return 20.0 * std::log10 (std::max (ratio, 1.0e-15)); }
    };

    namespace detail
    {
        inline int binOf (double hz, double binW) { return (int) std::lround (hz / binW); }

        // Peak amplitude of the tone at hz: its main lobe's power, less the
        // noise expected there, as measureHarmonics reads a harmonic.
        inline double lobeAmp (const std::vector<double>& amp, double hz, double binW, double floorAmp)
        {
            const int bins = (int) amp.size(), c = binOf (hz, binW);
            double p = 0.0;
            int m = 0;
            for (int k = std::max (1, c - kLobe); k <= std::min (bins - 1, c + kLobe); ++k, ++m)
                p += amp[(size_t) k] * amp[(size_t) k];
            p = std::max (0.0, p - m * floorAmp * floorAmp / 0.693147);   // Rayleigh: mean power = median² / ln 2
            return std::sqrt (p / analysis::blackmanHarris7Enbw());
        }

        // The products a standard reads, in its formula's order (SMPTE: the
        // pairs below and above, order by order; CCIF: d2, then d3's two).
        inline int productsOf (const Standard& s, double f1, double f2, std::array<Product, kMaxProducts>& out)
        {
            if (s.method == Method::Difference)
            {
                out[0] = { f2 - f1, 2 };
                out[1] = { 2.0 * f1 - f2, 3 };
                out[2] = { 2.0 * f2 - f1, 3 };
                return 3;
            }
            for (int k = 1; k <= kSmpteOrders; ++k)
            {
                out[(size_t) (2 * k - 2)] = { f2 - k * f1, k + 1 };
                out[(size_t) (2 * k - 1)] = { f2 + k * f1, k + 1 };
            }
            return kMaxProducts;
        }

        // The band the floor is read in: around the high tone's sidebands
        // (SMPTE), or from below d2 to past d3 (CCIF).
        inline void floorBand (const Standard& s, double f1, double f2, double& lo, double& hi)
        {
            if (s.method == Method::Difference) { lo = 0.5 * (f2 - f1); hi = 2.0 * f2 - f1 + 0.5 * (f2 - f1); }
            else              { lo = f2 - (kSmpteOrders + 2) * f1; hi = f2 + (kSmpteOrders + 2) * f1; }
        }

        // Median bin level in the band, clear of every tone's and product's lobe.
        inline double floorAmp (const std::vector<double>& amp, double binW, double lo, double hi,
                                const std::vector<double>& avoidHz)
        {
            std::vector<double> bins;
            const int kLo = std::max (1, (int) (lo / binW));
            const int kHi = std::min ((int) amp.size() - 2, (int) (hi / binW));
            for (int k = kLo; k <= kHi; ++k)
            {
                bool clear = true;
                for (double f : avoidHz)
                    if (std::abs (k - f / binW) <= kLobe + 2) { clear = false; break; }
                if (clear) bins.push_back (amp[(size_t) k]);
            }
            if (bins.empty()) return 0.0;
            auto mid = bins.begin() + (long) (bins.size() / 2);
            std::nth_element (bins.begin(), mid, bins.end());
            return *mid;
        }

        // The standard's formula over product amplitudes `a` (in productsOf's order).
        inline double ratioOf (const Standard& s, const double* a, double lowAmp, double highAmp)
        {
            if (s.method == Method::Difference)
            {
                const double sum = lowAmp + highAmp;
                if (sum <= 0.0) return 0.0;
                const double d2 = a[0] / sum, d3 = (a[1] + a[2]) / sum;
                return std::sqrt (d2 * d2 + d3 * d3);
            }
            if (highAmp <= 0.0) return 0.0;
            double sumSq = 0.0;
            for (int k = 0; k < kSmpteOrders; ++k)
            {
                const double pair = a[2 * k] + a[2 * k + 1];
                sumSq += pair * pair;
            }
            return std::sqrt (sumSq) / highAmp;
        }
    }

    // Reads a twin-tone measurement from an amplitude spectrum made by
    // analysis::amplitudeSpectrum (n-point frame at sampleRate).
    inline Reading measure (const std::vector<double>& amp, int n, double sampleRate,
                            const Standard& s, const TwinTone& t)
    {
        Reading r;
        if (! t.valid || n <= 0 || sampleRate <= 0.0 || (int) amp.size() < n / 2 + 1) return r;
        const double binW = sampleRate / n, f1 = t.lowHz, f2 = t.highHz;
        r.numProducts = detail::productsOf (s, f1, f2, r.products);

        std::vector<double> avoid { f1, f2 };
        for (int i = 0; i < r.numProducts; ++i) avoid.push_back (r.products[(size_t) i].hz);
        double lo = 0.0, hi = 0.0;
        detail::floorBand (s, f1, f2, lo, hi);
        const double fl = detail::floorAmp (amp, binW, lo, hi, avoid);
        r.floorDb = 20.0 * std::log10 (std::max (fl, 1.0e-15));

        r.lowAmp  = detail::lobeAmp (amp, f1, binW, fl);
        r.highAmp = detail::lobeAmp (amp, f2, binW, fl);
        const double clear = std::pow (10.0, kToneClearDb / 20.0) * fl;
        r.valid = r.lowAmp > clear && r.highAmp > clear;
        if (! r.valid) return r;

        std::array<double, kMaxProducts> a {}, atFloor {};
        for (int i = 0; i < r.numProducts; ++i)
        {
            auto& p = r.products[(size_t) i];
            const double v = detail::lobeAmp (amp, p.hz, binW, fl);
            p.amp = v > fl * kProductClear ? v : 0.0;
            a[(size_t) i] = p.amp;
            atFloor[(size_t) i] = fl;
        }
        r.ratio      = detail::ratioOf (s, a.data(), r.lowAmp, r.highAmp);
        r.floorRatio = detail::ratioOf (s, atFloor.data(), r.lowAmp, r.highAmp);
        return r;
    }

    // A twin-tone result as the editor reads it: both sides from the
    // Harmonics engine's coherent averages (spectra in dBFS, peak-scaled).
    struct Result
    {
        const Standard* standard = nullptr;   // nullptr: no twin tone asked for
        TwinTone tone;
        Reading  pre, post;
        std::vector<float> specPreDb, specPostDb;
        double sampleRate = 0.0;
        int    fftSize = 0;
        int    frames = 0, preFrames = 0;     // Post's and Pre's frames in the averages

        // The IMD Post can't be told apart from: its own noise floor, or
        // float rounding, whichever is higher.
        double floorRatio() const { return std::max (post.floorRatio, kFloatRoundingRatio); }
        bool postAtFloor() const { return post.valid && post.ratio <= floorRatio(); }
    };

    // One side's reading from its averaged spectrum in dB.
    inline Reading measureDb (const std::vector<float>& db, int n, double sampleRate,
                              const Standard& s, const TwinTone& t)
    {
        std::vector<double> amp (db.size());
        for (size_t k = 0; k < db.size(); ++k) amp[k] = std::pow (10.0, db[k] / 20.0);
        return measure (amp, n, sampleRate, s, t);
    }

    // Both sides from the averages: nothing without a standard, and nothing
    // measured from averages of another frame (a shape just changed).
    inline void readAverages (Result& out, const Standard* s, double sampleRate, int n,
                              const std::vector<float>& preDb, int preFrames,
                              const std::vector<float>& postDb, int postFrames)
    {
        out = {};
        out.standard = s;
        if (s == nullptr) return;
        out.tone       = twinTone (*s, sampleRate);
        out.sampleRate = sampleRate;
        out.fftSize    = n;
        out.specPreDb  = preDb;
        out.specPostDb = postDb;
        if (n != out.tone.fftSize) return;
        out.preFrames = preFrames;
        out.frames    = postFrames;
        if (preFrames > 0)  out.pre  = measureDb (preDb,  n, sampleRate, *s, out.tone);
        if (postFrames > 0) out.post = measureDb (postDb, n, sampleRate, *s, out.tone);
    }
}
