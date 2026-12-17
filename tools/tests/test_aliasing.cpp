// Aliasing in the Harmonics reading (kevin-jenkins/biltroy-bench-backlog#66).
//
// A tone through a known "plugin", one coherent frame, read the way the
// Harmonics engine reads its averaged frame (amplitudeSpectrum, then
// measureHarmonics). A naive hard clipper folds its harmonics above Nyquist
// back into the band; the same clipper run at 8x and filtered back down
// folds next to nothing. The last case runs the processor itself.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"

#include <cmath>
#include <functional>
#include <random>
#include <vector>

using P = PlugNspectrPostProcessor;
namespace an = pns::analysis;

namespace
{
const double kPi = 3.14159265358979323846;

// One steady frame of n samples of a coherent tone (amplitude a) at sr,
// through `plugin`, which gets the whole signal: `lead` samples first, so a
// plugin with latency is past its start-up by the frame.
an::Harmonics read (double sr, double requestedHz, double a,
                    const std::function<std::vector<double> (const std::vector<double>&)>& plugin,
                    double* toneHz = nullptr, double noise = 0.0)
{
    const int n = an::harmonicsFftSize (sr, requestedHz);
    const double f0 = an::coherentToneHz (requestedHz, sr, n);
    if (toneHz != nullptr) *toneHz = f0;
    const int lead = 4096;
    std::vector<double> x ((size_t) (n + lead));
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = (double) (float) (a * std::sin (2.0 * kPi * f0 * (double) i / sr));   // float samples, as Pre's
    auto y = plugin (x);
    std::mt19937 rng (7);
    std::normal_distribution<double> g (0.0, noise);
    std::vector<double> frame ((size_t) n);
    for (int i = 0; i < n; ++i) frame[(size_t) i] = y[(size_t) (lead + i)] + (noise > 0.0 ? g (rng) : 0.0);
    std::vector<double> spec;
    an::amplitudeSpectrum (frame.data(), n, spec);
    return an::measureHarmonics (spec, n, sr, f0);
}

std::vector<double> naiveClip (const std::vector<double>& x, double c)
{
    std::vector<double> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = std::max (-c, std::min (c, x[i]));
    return y;
}

// A windowed-sinc low-pass: cutoff fc as a fraction of the rate, Blackman
// window, odd length.
std::vector<double> lowpass (double fc, int taps)
{
    std::vector<double> h ((size_t) taps);
    const int m = taps / 2;
    double sum = 0.0;
    for (int i = 0; i < taps; ++i)
    {
        const double t = i - m;
        const double sinc = t == 0.0 ? 2.0 * fc : std::sin (2.0 * kPi * fc * t) / (kPi * t);
        const double w = 0.42 - 0.5 * std::cos (2.0 * kPi * i / (taps - 1)) + 0.08 * std::cos (4.0 * kPi * i / (taps - 1));
        h[(size_t) i] = sinc * w;
        sum += h[(size_t) i];
    }
    for (auto& v : h) v /= sum;
    return h;
}

// The clipper at os times the rate: zero-stuff, filter, clip, filter, keep
// every os-th sample. The filters stop above 20 kHz at the base rate.
std::vector<double> oversampledClip (const std::vector<double>& x, double c, int os, double sr)
{
    const auto h = lowpass (20000.0 / (sr * os), 1023);
    const int m = (int) h.size() / 2;
    const size_t big = x.size() * (size_t) os;
    std::vector<double> up (big, 0.0);
    for (size_t i = 0; i < x.size(); ++i) up[i * (size_t) os] = x[i] * os;
    auto filt = [&] (const std::vector<double>& in, size_t stride, std::vector<double>& out, size_t count)
    {
        out.assign (count, 0.0);
        for (size_t o = 0; o < count; ++o)
        {
            const long at = (long) (o * stride);
            double acc = 0.0;
            for (int j = 0; j < (int) h.size(); ++j)
            {
                const long s = at - j + m;
                if (s >= 0 && s < (long) in.size()) acc += h[(size_t) j] * in[(size_t) s];
            }
            out[o] = acc;
        }
    };
    std::vector<double> smooth;
    filt (up, 1, smooth, big);
    for (auto& v : smooth) v = std::max (-c, std::min (c, v));
    std::vector<double> y;
    filt (smooth, (size_t) os, y, x.size());
    return y;
}

bool nearHarmonic (double hz, double f0, double sr, int n)
{
    const double binW = sr / n, h = std::round (hz / f0);
    return h >= 1.0 && h * f0 < 0.5 * sr && std::abs (hz - h * f0) <= 9.0 * binW;
}
} // namespace

TEST_CASE ("Aliasing (#66): a naive clipper at 5 kHz, 48 kHz shows its folded harmonics as alias peaks")
{
    const double sr = 48000.0;
    double f0 = 0.0;
    const auto r = read (sr, 5000.0, 0.9, [] (const auto& x) { return naiveClip (x, 0.5); }, &f0);
    const int n = an::harmonicsFftSize (sr, 5000.0);
    REQUIRE (r.amp[0] > 0.0);
    CHECK (r.aliasRead);
    REQUIRE (r.numAlias >= 4);
    // Each one sits off every harmonic below Nyquist, and is named after the
    // harmonic that folds onto it: odd ones, a symmetric clipper's.
    for (int i = 0; i < r.numAlias; ++i)
    {
        CAPTURE (r.alias[i].hz);
        CHECK_FALSE (nearHarmonic (r.alias[i].hz, f0, sr, n));
        CHECK (r.alias[i].from * f0 > 0.5 * sr);
        CHECK (std::abs (an::foldedHz (r.alias[i].from * f0, sr) - r.alias[i].hz) < 0.5 * sr / n);   // on its bin
        if (i > 0) CHECK (r.alias[i].amp <= r.alias[i - 1].amp);
    }
    // H5 (25 kHz) folds to 23 kHz and H7 (35 kHz) to 13 kHz: both are there.
    auto found = [&] (int h) { for (int i = 0; i < r.numAlias; ++i) if (r.alias[i].from == h) return true; return false; };
    CHECK (found (5));
    CHECK (found (7));
    CHECK_FALSE (r.aliasBlind);
    // A hard clip of 0.9 at 0.5 folds a lot: louder than -40 dB in all.
    CHECK (r.aliasDb() > -40.0);
    CHECK (r.aliasDb() < 0.0);
}

TEST_CASE ("Aliasing (#66): the same clipper run at 8x reads far less aliasing than the naive one")
{
    const double sr = 48000.0;
    const auto naive = read (sr, 5000.0, 0.9, [] (const auto& x) { return naiveClip (x, 0.5); });
    const auto over  = read (sr, 5000.0, 0.9, [sr] (const auto& x) { return oversampledClip (x, 0.5, 8, sr); });
    REQUIRE (over.amp[0] > 0.0);
    CHECK (over.aliasRead);
    CHECK (over.aliasDb() < naive.aliasDb() - 20.0);
    // Its harmonics are still there: oversampling clips just as hard.
    CHECK (over.amp[2] > 0.0);
}

TEST_CASE ("Aliasing (#66): harmonics are never called aliases, and noise alone isn't either")
{
    const double sr = 48000.0;
    // A soft clipper at 1 kHz: every harmonic it makes sits below Nyquist up
    // to far past H8 (tanh's series drops fast), and none of it is aliasing.
    for (double hz : { 1000.0, 997.0, 100.0 })
    {
        CAPTURE (hz);
        double f0 = 0.0;
        const auto r = read (sr, hz, 0.9, [] (const auto& x)
        {
            std::vector<double> y (x.size());
            for (size_t i = 0; i < x.size(); ++i) y[i] = std::tanh (1.5 * x[i]);
            return y;
        }, &f0, 1.0e-6);
        CHECK (r.amp[1] + r.amp[2] > 0.0);   // it distorts
        CHECK (r.numAlias == 0);
        CHECK (r.aliasDb() == -300.0);
    }
    // At 3 kHz its harmonics past H7 do fold (H9, 27 kHz, to 21 kHz): those
    // are aliasing, each named, and none of them sits on a harmonic.
    {
        double f0 = 0.0;
        const int n = an::harmonicsFftSize (sr, 3000.0);
        const auto r = read (sr, 3000.0, 0.9, [] (const auto& x)
        {
            std::vector<double> y (x.size());
            for (size_t i = 0; i < x.size(); ++i) y[i] = std::tanh (1.5 * x[i]);
            return y;
        }, &f0, 1.0e-6);
        CHECK (r.numAlias > 0);
        for (int i = 0; i < r.numAlias; ++i)
        {
            CHECK (r.alias[i].from > 7);
            CHECK_FALSE (nearHarmonic (r.alias[i].hz, f0, sr, n));
        }
    }
    // A clean tone in noise: no alias peaks.
    const auto clean = read (sr, 1000.0, 0.5, [] (const auto& x) { return x; }, nullptr, 1.0e-4);
    CHECK (clean.aliasRead);
    CHECK (clean.numAlias == 0);
    // Even a clipper's harmonics at many orders: the naive clipper's own
    // harmonics (5, 10, 15, 20 kHz) are never among its aliases.
    double f0 = 0.0;
    const int n = an::harmonicsFftSize (sr, 5000.0);
    const auto c = read (sr, 5000.0, 0.9, [] (const auto& x) { return naiveClip (x, 0.5); }, &f0);
    for (int i = 0; i < c.numAlias; ++i) CHECK_FALSE (nearHarmonic (c.alias[i].hz, f0, sr, n));
}

TEST_CASE ("Aliasing (#66): the processor's Harmonics result carries the aliasing reading")
{
    P proc;
    const double sr = 48000.0;
    proc.prepareToPlay (sr, 4800);
    const double hz = proc.setHarmonicsTone (5000.0, -1.0, true);
    const int N = an::harmonicsFftSize (sr, 5000.0);
    const float amp = (float) std::pow (10.0, -1.0 / 20.0);
    double phase = 0.0;
    const double inc = 2.0 * kPi * hz / sr;
    std::vector<float> pre (4800), post (4800);
    const long total = (long) N * (2 + P::kHarmWarmup);
    for (long done = 0; done < total; )
    {
        const int n = (int) std::min<long> (4800, total - done);
        for (int i = 0; i < n; ++i)
        {
            phase += inc;
            if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
            pre [(size_t) i] = amp * (float) std::sin (phase);
            post[(size_t) i] = std::max (-0.5f, std::min (0.5f, pre[(size_t) i]));
        }
        proc.injectHarmonicsBlock (pre.data(), post.data(), n);
        done += n;
    }
    P::HarmResult r;
    proc.getHarmonics (r);
    REQUIRE (r.frames > 0);
    CHECK (r.post.numAlias > 0);
    CHECK (r.post.aliasDb() > -40.0);
    // The tone alone, Pre, folds nothing.
    CHECK (r.pre.numAlias == 0);
}

namespace
{
// Noise rising with frequency, as shaped dither and analog models make: white
// noise through three first differences (+18 dB an octave), at `level`
// (its RMS at the top of the band, roughly).
std::vector<double> withRisingNoise (const std::vector<double>& x, double level)
{
    std::mt19937 rng (11);
    std::normal_distribution<double> g (0.0, 1.0);
    std::vector<double> w (x.size() + 3), y (x.size());
    for (auto& v : w) v = g (rng);
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double d3 = w[i + 3] - 3.0 * w[i + 2] + 3.0 * w[i + 1] - w[i];
        y[i] = x[i] + level * d3 / 8.0;
    }
    return y;
}
} // namespace

TEST_CASE ("Aliasing (#66): noise that rises with frequency, and a tone's own modulation, aren't aliasing")
{
    const double sr = 48000.0;
    // Shaped noise far over the floor up high: no fold stands over its own floor.
    for (double level : { 1.0e-6, 1.0e-5, 1.0e-4 })
    {
        CAPTURE (level);
        const auto r = read (sr, 1000.0, 0.5, [level] (const auto& x) { return withRisingNoise (x, level); });
        CHECK (r.aliasRead);
        CHECK (r.numAlias == 0);
    }
    // Flutter: the tone phase-modulated at 37 Hz; its sidebands aren't folds.
    for (double hz : { 1000.0, 997.0, 2500.0 })
    {
        CAPTURE (hz);
        double f0 = 0.0;
        const auto r = read (sr, hz, 0.5, [] (const auto& x) { return x; }, &f0);
        (void) r;
        const int n = an::harmonicsFftSize (sr, hz);
        std::vector<double> y ((size_t) n);
        for (int i = 0; i < n; ++i)
            y[(size_t) i] = 0.5 * std::sin (2.0 * kPi * f0 * i / sr + 0.01 * std::sin (2.0 * kPi * 37.0 * i / sr));
        std::vector<double> spec;
        an::amplitudeSpectrum (y.data(), n, spec);
        const auto m = an::measureHarmonics (spec, n, sr, f0);
        CHECK (m.numAlias == 0);
    }
}

TEST_CASE ("Aliasing (#66): at a tone whose folds land on its harmonics, the reading says it can't tell")
{
    const double sr = 48000.0;
    // 4 kHz at 48 kHz: 12 tone periods to the sample rate, nearly; every
    // fold sits a few bins off a harmonic.
    const auto r = read (sr, 4000.0, 0.9, [] (const auto& x) { return naiveClip (x, 0.5); });
    CHECK (r.aliasRead);
    CHECK (r.aliasBlind);
    // A few percent away, nothing hides and the clipper's folds read.
    const auto s = read (sr, 4130.0, 0.9, [] (const auto& x) { return naiveClip (x, 0.5); });
    CHECK_FALSE (s.aliasBlind);
    CHECK (s.aliasDb() > -40.0);
}

TEST_CASE ("Aliasing (#66): a high tone's folds below half of it are read")
{
    const double sr = 48000.0;
    // 15 kHz clipped: H3 (45 kHz) folds to 3 kHz, H5 (75 kHz) to 21 kHz.
    double f0 = 0.0;
    const auto r = read (sr, 15001.0, 0.9, [] (const auto& x) { return naiveClip (x, 0.5); }, &f0);
    REQUIRE (r.numAlias > 0);
    auto found = [&] (int h) { for (int i = 0; i < r.numAlias; ++i) if (r.alias[i].from == h) return true; return false; };
    CHECK (found (3));
    CHECK (r.aliasDb() > -20.0);   // H3 of a hard clip: about -10 dB
}

TEST_CASE ("Aliasing (#66): a fold beside the tone, a harmonic or DC isn't read as its neighbour's lobe")
{
    const double sr = 48000.0;
    auto tanhCurve = [] (const auto& x)
    {
        std::vector<double> y (x.size());
        for (size_t i = 0; i < x.size(); ++i) y[i] = std::tanh (1.5 * x[i]);
        return y;
    };
    // tanh's folds here sit 10 bins from its harmonics; truly about -106 and -72 dB.
    for (double hz : { 2181.15, 2667.48 })
    {
        CAPTURE (hz);
        const auto r = read (sr, hz, 0.9, tanhCurve);
        CHECK ((r.numAlias == 0 || r.aliasDb() < -65.0));
    }
    // A hard clipper at a tone whose folds sit 10 bins from the tone: truly
    // -49.7 dB, read as that, not as the tone's lobe.
    {
        const auto r = read (sr, 944.82, 0.9, [] (const auto& x) { return naiveClip (x, 0.5); });
        CHECK_FALSE (r.aliasBlind);
        CHECK (r.aliasDb() == doctest::Approx (-49.7).epsilon (0.06));
    }
    // At 238.77 Hz (truly -66.9 dB) it is blind or below the truth, never over.
    {
        const auto r = read (sr, 238.77, 0.9, [] (const auto& x) { return naiveClip (x, 0.5); });
        CHECK ((r.aliasBlind || r.aliasDb() < -66.9 + 6.0));
    }
    // An asymmetric clip makes DC; a fold near it isn't DC's lobe. Truly -67 dB.
    {
        const auto r = read (sr, 285.64, 0.9, [] (const auto& x)
        {
            std::vector<double> y (x.size());
            for (size_t i = 0; i < x.size(); ++i) y[i] = std::max (-0.3, std::min (0.6, x[i]));
            return y;
        });
        CHECK ((r.aliasBlind || r.aliasDb() < -67.4 + 6.0));
    }
}

TEST_CASE ("Aliasing (#66): the loudest fold is read even beside an empty slot; a partly hidden reading says so")
{
    const double sr = 48000.0;
    auto clipper = [] (const auto& x) { return naiveClip (x, 0.5); };
    // At 17.6 kHz the clipper's H3 folds to 4.9 kHz at about -14 dB (truly
    // -13.7 dB in all), beside H2's empty slot: it is read.
    const auto r = read (sr, 17642.42, 0.9, clipper);
    CHECK_FALSE (r.aliasBlind);
    CHECK (r.aliasDb() == doctest::Approx (-13.7).epsilon (0.05));
    bool h3 = false;
    for (int i = 0; i < r.numAlias; ++i) h3 = h3 || r.alias[i].from == 3;
    CHECK (h3);
    // At 11.7 kHz H3 folds to 12.86 kHz at -14 dB. The weak folds 8 bins
    // either side (H165, H171: truly about -99 dB) aren't read as copies of
    // its lobe: no two kept folds are within two lobes, and the total is
    // right (truly -13.7 dB).
    {
        const auto t = read (sr, 11714.36, 0.9, clipper);
        CHECK_FALSE (t.aliasBlind);
        CHECK (t.aliasDb() == doctest::Approx (-13.7).epsilon (0.05));
        const double binW = sr / an::harmonicsFftSize (sr, 11714.36);
        for (int i = 0; i < t.numAlias; ++i)
            for (int j = i + 1; j < t.numAlias; ++j)
                CHECK (std::abs (t.alias[i].hz - t.alias[j].hz) > 14.0 * binW);
    }
    // At 19.2 kHz H4's fold lands beside the tone: blind, or right.
    const auto s = read (sr, 19202.64, 0.9, clipper);
    CHECK ((s.aliasBlind || s.aliasDb() > -20.0));
    // At 8, 12 and 16 kHz, and either side of 12 and 16 (where H3 and H5
    // fold beside the tone), folds land on harmonics. Blind, whatever it found.
    for (double hz : { 12001.46, 7999.51, 16000.49, 12004.39, 11995.61, 15994.63, 16006.35 })
    {
        CAPTURE (hz);
        CHECK (read (sr, hz, 0.9, clipper).aliasBlind);
    }
}

TEST_CASE ("Aliasing (#66): a low tone at a high rate still reads its folds")
{
    // Nyquist over 500 times the tone: the first fold is past H500.
    // Truly -90.9, -88.7 and -92.7 dB.
    struct Case { double sr, hz, truth; };
    for (auto c : { Case { 192000.0, 150.88, -90.9 }, Case { 96000.0, 89.36, -88.7 }, Case { 44100.0, 30.28, -92.7 } })
    {
        CAPTURE (c.sr);
        CAPTURE (c.hz);
        const auto r = read (c.sr, c.hz, 0.9, [] (const auto& x) { return naiveClip (x, 0.5); });
        CHECK_FALSE (r.aliasBlind);
        CHECK (r.aliasDb() == doctest::Approx (c.truth).epsilon (0.03));
    }
}
