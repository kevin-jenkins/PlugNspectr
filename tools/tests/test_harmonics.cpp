// Harmonics measurement: deep noise floor and known harmonic levels.
//
// The tone is made the way Pre makes it (double phase accumulator,
// float samples), run through a known "plugin" (pure gain, polynomial, hard
// clipper) and fed to Post's Harmonics engine. Reference levels come from
// closed forms or from a direct, rectangular-window DFT of the same samples.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"

#include <complex>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

using P = PostProcessor;
namespace an = scope::analysis;

namespace
{
// A harmonic's level, measured against the one generated, dB.
constexpr double kToneLevelTolDb = 0.01;

const double kPi = 3.14159265358979323846;

double db (double a) { return 20.0 * std::log10 (std::max (a, 1.0e-15)); }

// Runs `frames` averaged frames (plus the dropped warm-up) of a tone at the
// snapped frequency through `plugin`, and returns the processor's result.
struct Run
{
    P::HarmResult r;
    std::vector<float> post;   // the last frame of Post, for reference DFTs
};

Run runTone (double sr, double requestedHz, double levelDb, int frames,
             const std::function<float (float)>& plugin,
             const std::function<float()>& noise = {})
{
    P proc;
    proc.prepareToPlay (sr, 4800);
    const double hz = proc.setHarmonicsTone (requestedHz, levelDb, true);
    CHECK (hz == proc.harmonicsToneHz (requestedHz));

    const int    N   = an::harmonicsFftSize (sr, requestedHz);
    const float  amp = (float) std::pow (10.0, levelDb / 20.0);
    const double inc = 2.0 * kPi * hz / sr;
    double phase = 0.0;

    std::vector<float> pre (4800), post (4800);
    Run out;
    out.post.resize ((size_t) N);
    const long total = (long) N * (frames + P::kHarmWarmup);
    for (long done = 0; done < total; )
    {
        const int n = (int) std::min<long> (4800, total - done);
        for (int i = 0; i < n; ++i)
        {
            phase += inc;                                    // as Pre does
            if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
            pre [(size_t) i] = amp * (float) std::sin (phase);
            post[(size_t) i] = plugin (pre[(size_t) i]) + (noise ? noise() : 0.0f);
            out.post[(size_t) ((done + i) % N)] = post[(size_t) i];
        }
        proc.injectHarmonicsBlock (pre.data(), post.data(), n);
        done += n;
    }
    proc.getHarmonics (out.r);
    CHECK (out.r.fftSize == N);
    return out;
}

// Amplitude of harmonic h by direct DFT over one whole frame (rectangular
// window: exact, because the snapped tone repeats exactly once per frame).
double dftAmp (const std::vector<float>& x, double sr, double f0, int h)
{
    const int N = (int) x.size();
    const double k = h * f0 * N / sr;
    std::complex<double> acc { 0.0, 0.0 };
    for (int i = 0; i < N; ++i)
        acc += (double) x[(size_t) i] * std::polar (1.0, -2.0 * kPi * k * i / N);
    return 2.0 * std::abs (acc) / N;
}
} // namespace

TEST_CASE ("Harmonics: tone snaps to an odd bin of the measurement FFT")
{
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        CHECK (sr / an::harmonicsFftSize (sr) < 1.5);        // bins of 1.5 Hz or finer
        for (double f : { 20.0, 100.0, 997.0, 1000.0, 20000.0 })
        {
            const int n = an::harmonicsFftSize (sr, f);
            CHECK (f * n / sr >= 24.0);                       // harmonics 24+ bins apart
            const double s = an::coherentToneHz (f, sr, n);
            const double k = s * n / sr;
            CHECK (std::abs (k - std::round (k)) < 1.0e-9);
            CHECK (((long) std::lround (k) & 1) == 1);
            CHECK (std::abs (s - f) <= 2.0 * sr / n);         // one bin, two at the band edges
            // Pre clamps its tone to 20 Hz..20 kHz: the snapped tone must be
            // one it will play, or the coherent average cancels it.
            CHECK (s >= 20.0);
            CHECK (s <= 20000.0);
        }
    }
}

TEST_CASE ("Harmonics: a sample-rate change re-snaps the tone and says so")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (44100.0, 512);
    const double at441 = proc->setHarmonicsTone (1000.0, -6.0, true);
    const auto rev = proc->harmonicsToneRevision();

    proc->prepareToPlay (scopetest::kSR, 512);
    const double at48 = proc->harmonicsToneHz (1000.0);
    CHECK (at48 != at441);                                   // the 44.1k bin is off-grid at 48k
    CHECK (proc->harmonicsToneRevision() != rev);            // the editor resends the tone
    P::HarmResult r;
    proc->getHarmonics (r);
    CHECK (r.toneHz == at48);
    const double k = at48 * r.fftSize / scopetest::kSR;
    CHECK (std::abs (k - std::round (k)) < 1.0e-9);
}

TEST_CASE ("Harmonics: a missed Pre block keeps the Pre frames in phase")
{
    // Pre's samples for a stretch never arrive (IPC miss); time goes on. The
    // frames the gap touches are dropped and the rest still average the tone
    // coherently, so H1 reads its true level.
    constexpr double sr = scopetest::kSR;
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (sr, 4800);
    const double hz = proc->setHarmonicsTone (1000.0, -6.0, true);
    const int    N  = an::harmonicsFftSize (sr, 1000.0);
    const float  amp = (float) std::pow (10.0, -6.0 / 20.0);
    double phase = 0.0;
    std::vector<float> x (4800);
    auto play = [&] (int n, bool deliver)
    {
        for (int i = 0; i < n; ++i)
        {
            phase += 2.0 * kPi * hz / sr;
            if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
            x[(size_t) i] = amp * (float) std::sin (phase);
        }
        if (deliver) proc->injectHarmonicsBlock (x.data(), x.data(), n);
        else
        {
            proc->injectHarmonicsBlock (nullptr, x.data(), n);
            proc->injectHarmonicsPreGap (n);
        }
    };
    long done = 0;
    const long total = (long) N * 12;
    for (int b = 0; done < total; ++b)
    {
        const int n = (int) std::min<long> (1000 + 37 * (b % 7), total - done);   // odd sizes
        play (n, b != 3 && b != 70);                         // two blocks lost
        done += n;
    }
    P::HarmResult r;
    proc->getHarmonics (r);
    REQUIRE (r.preFrames > 0);
    CHECK (r.preFrames < r.frames);                          // gap frames were dropped
    INFO ("Pre H1 " << db (r.pre.amp[0]) << " dB");
    CHECK (std::abs (db (r.pre.amp[0]) - db (amp)) < 0.05);
    CHECK (r.pre.floorDb < -140.0);
}

TEST_CASE ("Harmonics: 7-term Blackman-Harris leaks below -160 dB")
{
    // A tone half-way between bins is the window's worst case. Beyond its main
    // lobe every bin must sit at least 160 dB under the tone.
    const int n = 1 << 15;
    std::vector<double> x ((size_t) n);
    const double k0 = 1000.5;
    for (int i = 0; i < n; ++i) x[(size_t) i] = 0.5 * std::sin (2.0 * kPi * k0 * i / n);
    std::vector<double> a;
    an::amplitudeSpectrum (x.data(), n, a);
    double worst = 0.0;
    for (int k = 1; k < n / 2; ++k)
        if (std::abs (k - k0) > 12.0) worst = std::max (worst, a[(size_t) k]);
    INFO ("worst leakage " << db (worst) << " dBFS");
    CHECK (db (worst) - db (0.5) < -160.0);
}

TEST_CASE ("Harmonics: pure gain reads a floor at -140 dB or lower and no audible harmonics")
{
    for (double sr : { 48000.0, 96000.0 })
    {
        const auto run = runTone (sr, 1000.0, -6.0, 4, [] (float x) { return 0.5f * x; });
        const auto& h = run.r.post;
        INFO ("sr " << sr << "  floor " << h.floorDb << " dBFS  H1 " << db (h.amp[0])
                    << "  THD " << h.thdPct << " %");
        REQUIRE (run.r.frames == 4);
        CHECK (h.floorDb <= -140.0);
        CHECK (std::abs (db (h.amp[0]) - (-6.0 + db (0.5))) < kToneLevelTolDb);   // -6 dBFS tone, gain 0.5
        // What is left is the float rounding of the generator itself, far down.
        for (int k = 1; k < an::Harmonics::kNum; ++k)
            CHECK (db (h.amp[k]) < -160.0);
        CHECK (h.thdPct < 1.0e-5);
        // Pre (the generator itself) is as clean.
        CHECK (run.r.pre.floorDb <= -140.0);
    }
}

// One NaN or Inf from the plugin: the frame holding it is dropped, and the
// average reads as a clean run with one frame fewer. (In the warm-up, the skip
// takes the bad frame and the next one drops too.)
TEST_CASE ("Harmonics: one non-finite Post sample drops its frame, not the average")
{
    const double sr = scopetest::kSR;
    const int N = an::harmonicsFftSize (sr, 1000.0);
    // A sample in the second averaged frame (after the warm-up).
    const long badAt = (long) N * (P::kHarmWarmup + 1) + N / 3;
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 1.0e20f })   // and a runaway level
    {
        INFO ("bad sample " << bad);
        long i = 0;
        const auto run = runTone (sr, 1000.0, -6.0, 5, [&] (float x) { return i++ == badAt ? bad : 0.5f * x; });
        const auto& h = run.r.post;
        CHECK (run.r.frames == 4);
        REQUIRE (std::isfinite (h.amp[0]));
        CHECK (std::abs (db (h.amp[0]) - (-6.0 + db (0.5))) < kToneLevelTolDb);
        CHECK (h.floorDb <= -140.0);
        CHECK (std::isfinite (h.thdPct));
    }
}

TEST_CASE ("Harmonics: polynomial reads its closed-form harmonics")
{
    // y = x + 0.1·x² + 0.2·x³, x = A·sin:
    //   H1 = A + 3·0.2·A³/4,  H2 = 0.1·A²/2,  H3 = 0.2·A³/4, nothing above.
    const double A = 0.5;
    for (double f : { 20.0, 1000.0, 5000.0 })
    {
        const auto run = runTone (scopetest::kSR, f, db (A), 2,
                                  [] (float x) { return x + 0.1f * x * x + 0.2f * x * x * x; });
        const auto& h = run.r.post;
        const double h1 = A + 0.15 * A * A * A, h2 = 0.05 * A * A, h3 = 0.05 * A * A * A;
        INFO ("f " << f << "  H1 " << db (h.amp[0]) << "  H2 " << db (h.amp[1])
                   << "  H3 " << db (h.amp[2]) << "  floor " << h.floorDb);
        CHECK (std::abs (db (h.amp[0]) - db (h1)) < kToneLevelTolDb);
        CHECK (std::abs (db (h.amp[1]) - db (h2)) < kToneLevelTolDb);
        CHECK (std::abs (db (h.amp[2]) - db (h3)) < kToneLevelTolDb);
        CHECK (h.floorDb <= -140.0);
        for (int k = 3; k < an::Harmonics::kNum; ++k)
            if (h.inBand[k]) CHECK (db (h.amp[k]) < -130.0);   // float rounding only
        const double thd = 100.0 * std::hypot (h2, h3) / h1;
        CHECK (std::abs (h.thdPct - thd) / thd < 0.002);
    }
}

TEST_CASE ("Harmonics: hard clipper matches a direct DFT, H2 to H8")
{
    const double sr = scopetest::kSR;
    const auto run = runTone (sr, 1000.0, -6.0, 2,
                              [] (float x) { return juce::jlimit (-0.3f, 0.3f, x); });
    const auto& h = run.r.post;
    for (int k = 0; k < an::Harmonics::kNum; ++k)
    {
        const double ref = dftAmp (run.post, sr, run.r.toneHz, k + 1);
        INFO ("H" << (k + 1) << "  measured " << db (h.amp[k]) << "  reference " << db (ref));
        if ((k + 1) % 2 == 1)
            CHECK (std::abs (db (h.amp[k]) - db (ref)) < 0.05);   // odd: real harmonics
        else
            // A symmetric clip has no even harmonics. What reads here is its
            // very-high-order aliases: a coherent tone's clip puts something in
            // every bin, a few around each even harmonic at about -140 dBFS.
            CHECK (db (h.amp[k]) < -120.0);
    }
}

TEST_CASE ("Harmonics: coherent averaging lowers the noise floor")
{
    // Noise at about -90 dBFS added after the plugin. Sixteen averaged frames
    // should sit about 12 dB lower than one; the tone and its level don't move.
    juce::Random rng (42);
    auto noise = [&rng] { return 3.0e-5f * (rng.nextFloat() * 2.0f - 1.0f); };
    const auto one     = runTone (scopetest::kSR, 1000.0, -6.0, 1,  [] (float x) { return x; }, noise);
    const auto sixteen = runTone (scopetest::kSR, 1000.0, -6.0, 16, [] (float x) { return x; }, noise);
    INFO ("floor 1 frame " << one.r.post.floorDb << "  16 frames " << sixteen.r.post.floorDb);
    CHECK (one.r.post.floorDb - sixteen.r.post.floorDb > 9.0);
    CHECK (std::abs (db (sixteen.r.post.amp[0]) - (-6.0)) < kToneLevelTolDb);
}
