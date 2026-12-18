// Post's intermodulation measurement.
//
// The twin tone is made by Pre's own generator (TwinTone.h), run through a
// known "plugin" (a polynomial, a hard clip, silence) and fed to Post's
// Harmonics averager, then read by scope::imd. The expected IMD of a polynomial
// comes from its closed form: for x = A1·sin(w1 t) + A2·sin(w2 t),
//   a·x²  puts a·A1·A2 at f2 ± f1,
//   b·x³  puts ¾·b·A1²·A2 at f2 ± 2f1 and at 2f1 - f2, ¾·b·A1·A2² at 2f2 - f1,
//         and lifts each tone: A1 + b·(¾A1³ + 3/2·A1·A2²), likewise A2.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "Pre/TwinTone.h"

#include <functional>
#include <memory>
#include <vector>

using P = PostProcessor;
namespace imd = scope::imd;
namespace an  = scope::analysis;

namespace
{
// An intermodulation product's level, measured against theory, dB.
constexpr double kProductTolDb = 0.5;

double dbOf (double r) { return 20.0 * std::log10 (std::max (r, 1.0e-15)); }

struct ImdRun
{
    double sr = scopetest::kSR;
    uint32_t shape = scope::ToneSmpte;
    double levelDb = -6.0;
    int frames = 3;
    int block = 4800;
    std::function<float (float)> plugin = [] (float x) { return x; };
};

// Plays `frames` averaged frames (and the dropped warm-up) of the twin tone
// through the plugin into the processor, and reads IMD.
P::ImdResult run (const ImdRun& r)
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (r.sr, r.block);
    proc->setHarmonicsTone (1000.0, r.levelDb, true, r.shape);
    const auto* s = imd::standardFor (r.shape);
    REQUIRE (s != nullptr);
    const int N = imd::twinTone (*s, r.sr).fftSize;
    scope::TwinToneGenerator gen;
    const double amp = std::pow (10.0, r.levelDb / 20.0);
    std::vector<float> pre ((size_t) r.block), post ((size_t) r.block);
    const long total = (long) N * (r.frames + P::kHarmWarmup);
    for (long done = 0; done < total; )
    {
        const int n = (int) std::min<long> (r.block, total - done);
        gen.render (pre.data(), n, *s, r.sr, amp);
        for (int i = 0; i < n; ++i) post[(size_t) i] = r.plugin (pre[(size_t) i]);
        proc->injectHarmonicsBlock (pre.data(), post.data(), n);
        done += n;
    }
    P::ImdResult out;
    proc->getImd (out);
    CHECK (out.standard == s);
    CHECK (out.frames == r.frames);
    return out;
}

double levelAmp (double db) { return std::pow (10.0, db / 20.0); }
} // namespace

TEST_CASE ("IMD: both twin tones sit on odd bins of the Harmonics frame, at their standard's ratio")
{
    for (double sr : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
        for (const auto* s : { &imd::kSmpte, &imd::kCcif })
        {
            CAPTURE (sr);
            CAPTURE (s->name);
            const auto t = imd::twinTone (*s, sr);
            REQUIRE (t.valid);
            CHECK (t.fftSize == an::harmonicsFftSize (sr, s->highHz));
            for (double f : { t.lowHz, t.highHz })
            {
                const double k = f * t.fftSize / sr;
                CHECK (std::abs (k - std::round (k)) < 1.0e-9);
                CHECK (((long) std::lround (k) & 1) == 1);
            }
            CHECK (std::abs (t.lowHz  - s->lowHz)  <= 2.0 * sr / t.fftSize);
            CHECK (std::abs (t.highHz - s->highHz) <= 2.0 * sr / t.fftSize);
            CHECK (t.lowAmp + t.highAmp == doctest::Approx (1.0));
            CHECK (t.lowAmp / t.highAmp == doctest::Approx (s == &imd::kSmpte ? 4.0 : 1.0));
            // The engine snaps the high tone the same way, so Pre and Post agree.
            CHECK (scope::HarmonicsEngine::toneHz (s->highHz, sr) == t.highHz);
        }
}

TEST_CASE ("IMD: CCIF can't play below 44.1 kHz (21 kHz is past Nyquist); SMPTE can")
{
    CHECK_FALSE (imd::twinTone (imd::kCcif, 32000.0).valid);
    CHECK (imd::twinTone (imd::kSmpte, 32000.0).valid);
    CHECK_FALSE (imd::twinTone (imd::kSmpte, 0.0).valid);
    CHECK (imd::standardFor (scope::ToneSine) == nullptr);
    CHECK (imd::standardFor (99u) == nullptr);
}

TEST_CASE ("IMD: SMPTE of a second-order nonlinearity is 2·a·A1, within 0.5 dB")
{
    for (double a : { 0.001, 0.01, 0.1 })
        for (double levelDb : { -20.0, -6.0 })
        {
            CAPTURE (a);
            CAPTURE (levelDb);
            ImdRun r;
            r.levelDb = levelDb;
            r.plugin = [a] (float x) { return (float) (x + a * x * x); };
            const auto out = run (r);
            REQUIRE (out.post.valid);
            const double a1 = 0.8 * levelAmp (levelDb);
            CHECK (std::abs (out.post.db() - dbOf (2.0 * a * a1)) < kProductTolDb);
        }
}

TEST_CASE ("IMD: SMPTE of a third-order nonlinearity counts the second sideband pair")
{
    const double b = 0.05, levelDb = -6.0;
    ImdRun r;
    r.levelDb = levelDb;
    r.plugin = [b] (float x) { return (float) (x + b * x * x * x); };
    const auto out = run (r);
    REQUIRE (out.post.valid);
    const double a1 = 0.8 * levelAmp (levelDb), a2 = 0.2 * levelAmp (levelDb);
    const double carrier = a2 + b * (0.75 * a2 * a2 * a2 + 1.5 * a1 * a1 * a2);
    const double expected = 2.0 * 0.75 * b * a1 * a1 * a2 / carrier;
    CHECK (std::abs (out.post.db() - dbOf (expected)) < kProductTolDb);
    CHECK (dbOf (out.post.products[0].amp / a2) < -140.0);   // no f2 - f1 from an odd nonlinearity: float rounding at most
    CHECK (out.post.products[2].amp > 0.0);    // f2 - 2f1
}

TEST_CASE ("IMD: CCIF d2 of a second-order nonlinearity is a·A/2, within 0.5 dB")
{
    for (double a : { 0.001, 0.01, 0.1 })
    {
        CAPTURE (a);
        ImdRun r;
        r.shape = scope::ToneCcif;
        r.plugin = [a] (float x) { return (float) (x + a * x * x); };
        const auto out = run (r);
        REQUIRE (out.post.valid);
        const double A = 0.5 * levelAmp (r.levelDb);
        CHECK (std::abs (out.post.db() - dbOf (a * A / 2.0)) < kProductTolDb);
        CHECK (out.post.products[0].hz == doctest::Approx (out.tone.highHz - out.tone.lowHz));
    }
}

TEST_CASE ("IMD: CCIF d3 of a third-order nonlinearity, within 0.5 dB")
{
    const double b = 0.05;
    ImdRun r;
    r.shape = scope::ToneCcif;
    r.plugin = [b] (float x) { return (float) (x + b * x * x * x); };
    const auto out = run (r);
    REQUIRE (out.post.valid);
    const double A = 0.5 * levelAmp (r.levelDb);
    const double tone = A + b * 2.25 * A * A * A;        // ¾A³ + 3/2·A·A²
    const double expected = 2.0 * 0.75 * b * A * A * A / (2.0 * tone);
    CHECK (std::abs (out.post.db() - dbOf (expected)) < kProductTolDb);
    CHECK (dbOf (out.post.products[0].amp / A) < -140.0);   // no d2 from an odd nonlinearity: float rounding at most
}

TEST_CASE ("IMD: a clean plugin reads at the floor, as the twin tone alone does")
{
    for (uint32_t shape : { (uint32_t) scope::ToneSmpte, (uint32_t) scope::ToneCcif })
    {
        CAPTURE (shape);
        ImdRun r;
        r.shape = shape;
        const auto out = run (r);
        REQUIRE (out.post.valid);
        REQUIRE (out.pre.valid);
        CHECK (out.postAtFloor());
        CHECK (out.pre.db() < -140.0);                 // float rounding of the tones: all there is
        CHECK (out.floorRatio() > 0.0);
        CHECK (dbOf (out.floorRatio()) < -120.0);      // a deep floor: coherent averaging
    }
}

TEST_CASE ("IMD: a clean gain reads at the floor, though it rounds the samples anew")
{
    // A gain re-rounds every float sample, which puts its own spurs on other
    // bins than the tones alone have: no intermodulation, but over Pre's.
    for (uint32_t shape : { (uint32_t) scope::ToneSmpte, (uint32_t) scope::ToneCcif })
        for (double gainDb : { -1.0, -3.0, 0.5, 2.0, 4.5, -9.7 })
        {
            CAPTURE (shape);
            CAPTURE (gainDb);
            ImdRun r;
            r.shape = shape;
            const auto g = (float) levelAmp (gainDb);
            r.plugin = [g] (float x) { return x * g; };
            const auto out = run (r);
            REQUIRE (out.post.valid);
            CAPTURE (out.post.db());
            CAPTURE (dbOf (out.floorRatio()));
            CHECK (out.postAtFloor());
        }
}

TEST_CASE ("IMD: a plugin over the tones alone is not at the floor, however small its IMD")
{
    ImdRun r;
    r.plugin = [] (float x) { return (float) (x + 1.0e-6 * x * x); };   // about -125 dB SMPTE
    const auto out = run (r);
    REQUIRE (out.post.valid);
    CHECK (std::abs (out.post.db() - dbOf (2.0e-6 * 0.8 * levelAmp (r.levelDb))) < kProductTolDb);
    CHECK_FALSE (out.postAtFloor());
}

TEST_CASE ("IMD: the same reading at every sample rate and block size")
{
    const double a = 0.01;
    const double expected = dbOf (2.0 * a * 0.8 * levelAmp (-6.0));
    for (double sr : { 44100.0, 96000.0 })
        for (int block : { 64, 997, 4096 })
        {
            CAPTURE (sr);
            CAPTURE (block);
            ImdRun r;
            r.sr = sr;
            r.block = block;
            r.frames = 2;
            r.plugin = [a] (float x) { return (float) (x + a * x * x); };
            const auto out = run (r);
            REQUIRE (out.post.valid);
            CHECK (std::abs (out.post.db() - expected) < kProductTolDb);
        }
}

TEST_CASE ("IMD: a plugin that mutes the twin tone has nothing to measure")
{
    ImdRun r;
    r.plugin = [] (float) { return 0.0f; };
    const auto out = run (r);
    CHECK_FALSE (out.post.valid);
    CHECK (out.post.ratio == 0.0);
    CHECK_FALSE (out.postAtFloor());
    CHECK (out.pre.valid);   // the tone alone is still there
}

TEST_CASE ("IMD: a hard clip reads a large, finite IMD")
{
    for (uint32_t shape : { (uint32_t) scope::ToneSmpte, (uint32_t) scope::ToneCcif })
    {
        CAPTURE (shape);
        ImdRun r;
        r.shape = shape;
        r.levelDb = 0.0;
        r.plugin = [] (float x) { return juce::jlimit (-0.5f, 0.5f, x); };
        const auto out = run (r);
        REQUIRE (out.post.valid);
        CHECK (std::isfinite (out.post.ratio));
        CHECK (out.post.pct() > 1.0);
    }
}

TEST_CASE ("IMD: a new shape restarts the average, and the sine gives no IMD")
{
    ImdRun r;
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (r.sr, r.block);
    proc->setHarmonicsTone (1000.0, -6.0, true, scope::ToneSmpte);
    const int N = imd::twinTone (imd::kSmpte, r.sr).fftSize;
    std::vector<float> x ((size_t) N * (P::kHarmWarmup + 1), 0.25f);
    proc->injectHarmonicsBlock (x.data(), x.data(), (int) x.size());
    P::ImdResult out;
    proc->getImd (out);
    CHECK (out.frames == 1);

    // Same level, same measuring: only the shape changes.
    proc->setHarmonicsTone (1000.0, -6.0, true, scope::ToneCcif);
    proc->getImd (out);
    CHECK (out.standard == &imd::kCcif);
    CHECK (out.frames == 0);
    CHECK (proc->harmonicsShape() == scope::ToneCcif);

    proc->setHarmonicsTone (1000.0, -6.0, true, scope::ToneSine);
    proc->getImd (out);
    CHECK (out.standard == nullptr);
    CHECK_FALSE (out.post.valid);

    // A shape it doesn't know is the sine, and asking for it again restarts nothing.
    proc->setHarmonicsTone (1000.0, -6.0, true, 7u);
    CHECK (proc->harmonicsShape() == scope::ToneSine);
}

TEST_CASE ("IMD: with a twin tone the averager runs at the standard's high tone")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (scopetest::kSR, 512);
    const double hz = proc->setHarmonicsTone (1000.0, -6.0, true, scope::ToneSmpte);
    CHECK (hz == imd::twinTone (imd::kSmpte, scopetest::kSR).highHz);
    CHECK (proc->setHarmonicsTone (1000.0, -6.0, true, scope::ToneSine) == proc->harmonicsToneHz (1000.0));
}
