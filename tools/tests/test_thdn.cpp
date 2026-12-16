// THD+N with a floor readout (kevin-jenkins/biltroy-bench-backlog#64).
//
// THD+N is everything in the band except the fundamental, over the
// fundamental, read from one frame (the coherent average cancels noise).
// References come from closed forms: a sine of amplitude A plus white noise
// of deviation s reads s * sqrt(band / Nyquist) / (A / sqrt 2).
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"

#include <random>
#include <vector>

using P = PlugNspectrPostProcessor;
namespace an = pns::analysis;

namespace
{
const double kPi = 3.14159265358979323846;
double db (double a) { return 20.0 * std::log10 (std::max (a, 1.0e-15)); }

// Runs a snapped tone through `plugin` (plus `noise`) into the processor.
P::HarmResult runThdn (double sr, double amp, int frames, double noiseSd, double h2 = 0.0, int band = 0,
                       double preNoise = 0.0)   // Pre's noise, as a fraction of Post's
{
    P proc;
    proc.prepareToPlay (sr, 4800);
    proc.setThdnBand (band);
    const double hz = proc.setHarmonicsTone (1000.0, 20.0 * std::log10 (amp), true);
    const int N = an::harmonicsFftSize (sr, 1000.0);
    std::mt19937 rng (77);
    std::normal_distribution<double> g (0.0, 1.0);
    double phase = 0.0;
    const double inc = 2.0 * kPi * hz / sr;
    std::vector<float> pre (4800), post (4800);
    const long total = (long) N * (frames + P::kHarmWarmup);
    for (long done = 0; done < total; )
    {
        const int n = (int) std::min<long> (4800, total - done);
        for (int i = 0; i < n; ++i)
        {
            phase += inc;
            if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
            const double x = amp * std::sin (phase);
            const double nz = noiseSd * g (rng);
            pre [(size_t) i] = (float) (x + preNoise * nz);
            post[(size_t) i] = (float) (x + h2 * amp * std::sin (2.0 * phase) + nz);
        }
        proc.injectHarmonicsBlock (pre.data(), post.data(), n);
        done += n;
    }
    P::HarmResult r;
    proc.getHarmonics (r);
    return r;
}

std::vector<double> spectrumOf (const std::vector<double>& x)
{
    std::vector<double> amp;
    an::amplitudeSpectrum (x.data(), (int) x.size(), amp);
    return amp;
}
} // namespace

TEST_CASE ("THD+N: a sine plus known noise reads within 0.5 dB")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (double target : { -40.0, -60.0, -90.0 })
        {
            CAPTURE (sr); CAPTURE (target);
            const double amp  = 0.5;
            const auto&  band = an::kThdnBands[0];
            const double frac = (std::min (band.hiHz, sr / 2) - band.loHz) / (sr / 2);
            const double sd   = std::pow (10.0, target / 20.0) * (amp / std::sqrt (2.0)) / std::sqrt (frac);
            // Many frames: the coherent average would have cancelled the noise
            // by now; THD+N must still see all of it.
            const auto r = runThdn (sr, amp, 12, sd);
            REQUIRE (r.thdnPost.valid);
            CHECK (std::abs (r.thdnPost.db - target) < 0.5);
            CHECK (r.thdnPost.hiHz == doctest::Approx (std::min (band.hiHz, sr / 2)));
            CHECK_FALSE (r.nearFloor);
            CHECK (r.thdnPre.db < target - 40.0);   // Pre: the clean tone, the floor
        }
}

TEST_CASE ("THD+N: with no noise it is the THD")
{
    const auto r = runThdn (48000.0, 0.5, 3, 0.0, 0.001);   // H2 at -60 dB
    REQUIRE (r.thdnPost.valid);
    CHECK (r.thdnPost.db == doctest::Approx (-60.0).epsilon (0.005));
    CHECK (db (r.post.thdPct / 100.0) == doctest::Approx (r.thdnPost.db).epsilon (0.005));
}

TEST_CASE ("THD+N: readings within 6 dB of the floor are marked")
{
    // Post no worse than Pre (the same noise on both): at the floor.
    const double sd = 1.0e-4;
    const auto same = runThdn (48000.0, 0.5, 3, sd, 0.0, 0, 1.0);
    REQUIRE (same.thdnPre.valid);
    REQUIRE (same.thdnPost.valid);
    CHECK (std::abs (same.thdnPost.db - same.thdnPre.db) < 1.0);
    CHECK (same.nearFloor);
    // 4 dB over the floor: still marked. 8 dB: not.
    const auto four  = runThdn (48000.0, 0.5, 3, sd, 0.0, 0, std::pow (10.0, -4.0 / 20.0));
    CHECK (four.thdnPost.db - four.thdnPre.db == doctest::Approx (4.0).epsilon (0.05));
    CHECK (four.nearFloor);
    const auto eight = runThdn (48000.0, 0.5, 3, sd, 0.0, 0, std::pow (10.0, -8.0 / 20.0));
    CHECK (eight.thdnPost.db - eight.thdnPre.db == doctest::Approx (8.0).epsilon (0.05));
    CHECK_FALSE (eight.nearFloor);
    // Post far over a clean Pre: not.
    const auto clear = runThdn (48000.0, 0.5, 3, sd);
    CHECK_FALSE (clear.nearFloor);
}

TEST_CASE ("THD+N: the band is selectable")
{
    // A tone at 1 kHz with a spur at 21 kHz (48 kHz): outside 20 Hz-20 kHz,
    // inside 22 kHz and Nyquist.
    const double sr = 48000.0;
    const int n = an::harmonicsFftSize (sr, 1000.0);
    const double f0 = an::coherentToneHz (1000.0, sr, n);
    const double fs = 21000.0;
    std::vector<double> x ((size_t) n);
    for (int i = 0; i < n; ++i)
        x[(size_t) i] = 0.5 * std::sin (2.0 * kPi * f0 * i / sr) + 0.0005 * std::sin (2.0 * kPi * fs * i / sr);
    const auto amp = spectrumOf (x);
    const auto in20  = an::measureThdn (amp, n, sr, f0, an::kThdnBands[0].loHz, an::kThdnBands[0].hiHz);
    const auto in22  = an::measureThdn (amp, n, sr, f0, an::kThdnBands[1].loHz, an::kThdnBands[1].hiHz);
    const auto inNyq = an::measureThdn (amp, n, sr, f0, an::kThdnBands[2].loHz, an::kThdnBands[2].hiHz);
    REQUIRE (in20.valid); REQUIRE (in22.valid); REQUIRE (inNyq.valid);
    CHECK (in20.db < -120.0);
    CHECK (in22.db  == doctest::Approx (-60.0).epsilon (0.005));
    CHECK (inNyq.db == doctest::Approx (-60.0).epsilon (0.005));
    CHECK (inNyq.hiHz == sr / 2);

    // And through the processor: the band set is the band read.
    for (int b = 0; b < an::kNumThdnBands; ++b)
    {
        const auto r = runThdn (sr, 0.5, 2, 1.0e-4, 0.0, b);
        CHECK (r.thdnPost.loHz == an::kThdnBands[b].loHz);
        CHECK (r.thdnPost.hiHz == std::min (an::kThdnBands[b].hiHz, sr / 2));
    }
}

TEST_CASE ("THD+N: nothing measured, nothing read")
{
    P proc;
    proc.prepareToPlay (48000.0, 512);
    P::HarmResult r;
    proc.getHarmonics (r);
    CHECK_FALSE (r.thdnPre.valid);
    CHECK_FALSE (r.thdnPost.valid);
    CHECK_FALSE (r.nearFloor);
    // An empty band, or a tone past Nyquist.
    std::vector<double> amp (4097, 1.0e-3);
    CHECK_FALSE (an::measureThdn (amp, 8192, 48000.0, 1000.0, 5000.0, 4000.0).valid);
    CHECK_FALSE (an::measureThdn (amp, 8192, 48000.0, 30000.0, 20.0, 20000.0).valid);
}

TEST_CASE ("THD+N: the noise under the fundamental's notch is counted")
{
    // In a narrow band the notch (15 bins) is a large part of it: leaving
    // its noise out would read low.
    const double sr = 48000.0;
    const int n = an::harmonicsFftSize (sr, 1000.0);
    const double f0 = an::coherentToneHz (1000.0, sr, n);
    std::mt19937 rng (5);
    std::normal_distribution<double> g (0.0, 1.0);
    const double sd = 1.0e-3;
    std::vector<double> x ((size_t) n);
    for (int i = 0; i < n; ++i) x[(size_t) i] = 0.5 * std::sin (2.0 * kPi * f0 * i / sr) + sd * g (rng);
    const auto amp = spectrumOf (x);
    const double lo = 950.0, hi = 1050.0;
    const auto t = an::measureThdn (amp, n, sr, f0, lo, hi);
    REQUIRE (t.valid);
    const double expect = db (sd * std::sqrt ((hi - lo) / (sr / 2)) / (0.5 / std::sqrt (2.0)));
    CHECK (std::abs (t.db - expect) < 0.5);
}
