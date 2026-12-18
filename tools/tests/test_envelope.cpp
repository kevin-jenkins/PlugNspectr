// Attack/release envelope: drive a one-pole compressor (T=-20, 2:1, attack 10 ms,
// release 100 ms) with the level step and assert the measured GR-vs-time curve.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"

#include <cmath>
#include <vector>

using P = PostProcessor;

TEST_CASE ("Envelope: attack 10 ms / release 100 ms GR-vs-time")
{
    constexpr int blk = scopetest::kBlk;
    const double  PI  = 3.14159265358979323846;
    const double  T = -20.0, R = 2.0;
    const double  atkCoef = 1.0 - std::exp (-1.0 / (0.010 * scopetest::kSR));
    const double  relCoef = 1.0 - std::exp (-1.0 / (0.100 * scopetest::kSR));
    const uint32_t period = (uint32_t) scopetest::kSR, half = period / 2;

    P proc;
    proc.prepareToPlay (scopetest::kSR, blk);
    proc.resetEnvelope();

    std::vector<float> pre ((size_t) blk), post ((size_t) blk);
    double phase = 0.0, gr = 0.0;
    const double pinc = 2.0 * PI * 1000.0 / scopetest::kSR;
    uint32_t pos = 0;

    for (int b = 0; b < 240; ++b)                       // ~20 cycles
    {
        const uint32_t blockStart = pos;
        for (int i = 0; i < blk; ++i)
        {
            const double levelDb = (pos < half) ? -10.0 : -40.0;
            const double amp     = std::pow (10.0, levelDb / 20.0) * std::sqrt (2.0);
            const double target  = (levelDb > T) ? (levelDb - T) * (1.0 - 1.0 / R) : 0.0;
            gr += (target - gr) * (target > gr ? atkCoef : relCoef);
            phase += pinc; if (phase > 2.0 * PI) phase -= 2.0 * PI;
            const float s = (float) (amp * std::sin (phase));
            pre[(size_t) i]  = s;
            post[(size_t) i] = (float) (s * std::pow (10.0, -gr / 20.0));
            if (++pos >= period) pos = 0;
        }
        proc.injectEnvelopeBlock (pre.data(), post.data(), blk, blockStart);
    }

    P::EnvResult e;
    proc.getEnvelope (e);
    auto at = [&] (double ms)
    {
        const int b = juce::jlimit (0, P::kEnvBins - 1, (int) (ms / 1000.0 * P::kEnvBins));
        REQUIRE (e.valid[(size_t) b]);
        return e.grDb[(size_t) b];
    };

    INFO ("GR@400=" << at (400) << " GR@900=" << at (900)
                    << " GR@10=" << at (10) << " GR@600=" << at (600));
    // Steady-state high level: GR = (-10 - -20)*(1 - 1/2) = 5 dB.
    CHECK (std::abs (at (400) - 5.0f) < 0.6f);
    // Fully released in the low half.
    CHECK (at (900) < 0.8f);
    // One attack time-constant in (~63% of 5 = 3.16) — fast attacks read a touch
    // low through the 4 ms bins, so allow a wide band.
    CHECK (at (10) > 2.2f);
    CHECK (at (10) < 4.2f);
    // One release time-constant past the step down (~37% of 5 = 1.84).
    CHECK (at (600) > 1.0f);
    CHECK (at (600) < 2.8f);
    // Attack must be faster than release: more GR at +10 ms than at +100 ms into release.
    CHECK (at (10) > at (600));
}

// The step is editable: levels, lengths and tone, two levels or three. Post
// times each level change.
namespace
{
// A compressor (T=-20, 2:1) whose gain reduction moves in dB, one pole each
// way: `attack` to 90% of a rise, `release` to 10% of a fall (seconds).
struct TestComp
{
    double atk, rel, gr = 0.0;
    double makeupDb = 0.0;   // gain after the reduction
    double noiseDb  = 0.0;   // +- this much (uniform) on each sample's gain
    uint32_t seed   = 1;
    TestComp (double attack, double release)
        : atk (1.0 - std::exp (-std::log (10.0) / (attack  * scopetest::kSR))),
          rel (1.0 - std::exp (-std::log (10.0) / (release * scopetest::kSR))) {}
    float operator() (double levelDb, float s)
    {
        const double target = levelDb > -20.0 ? (levelDb + 20.0) * 0.5 : 0.0;
        gr += (target - gr) * (target > gr ? atk : rel);
        double wobble = 0.0;
        if (noiseDb > 0.0) { seed = seed * 1664525u + 1013904223u; wobble = noiseDb * ((seed >> 8) / 8388608.0 - 1.0); }
        return (float) (s * std::pow (10.0, (makeupDb - gr - wobble) / 20.0));
    }
};

// A fast attack reads to within the level follower's window.
const double kWinMs = scope::EnvelopeEngine::windowFor (1000.0, scopetest::kSR) / scopetest::kSR * 1000.0;

// `cycles` cycles of the step `c` asks for, through `comp`, into Post
// (which is told the step with postCommand, as the editor will).
template <typename Plugin>
void playStep (P& proc, const scope::CmdBlock& c, Plugin& comp, int cycles)
{
    proc.postCommand (c);
    const auto shape = scope::StepShape::of (c.stepLevelDb, c.stepSeconds, c.stepToneHz, scopetest::kSR);
    const double end0 = shape.seconds[0] * scopetest::kSR, end1 = end0 + shape.seconds[1] * scopetest::kSR;
    const uint32_t period = (uint32_t) std::ceil (end1 + shape.seconds[2] * scopetest::kSR);
    const double PI = 3.14159265358979323846;
    double amp[3];
    for (int i = 0; i < 3; ++i) amp[i] = std::pow (10.0, shape.levelDb[i] / 20.0) * std::sqrt (2.0);   // levels as RMS, as the first test
    std::vector<float> pre ((size_t) scopetest::kBlk), post ((size_t) scopetest::kBlk);
    double phase = 0.0;
    uint32_t pos = 0;
    for (int64_t i = 0; i < (int64_t) period * cycles; i += scopetest::kBlk)
    {
        const uint32_t start = pos;
        for (int k = 0; k < scopetest::kBlk; ++k)
        {
            const int seg = pos < end0 ? 0 : pos < end1 ? 1 : 2;
            phase += 2.0 * PI * shape.toneHz / scopetest::kSR;
            if (phase > 2.0 * PI) phase -= 2.0 * PI;
            const float s = (float) (amp[seg] * std::sin (phase));
            pre [(size_t) k] = s;
            post[(size_t) k] = comp (shape.levelDb[seg], s);
            if (++pos >= period) pos = 0;
        }
        proc.injectEnvelopeBlock (pre.data(), post.data(), scopetest::kBlk, start, period);
    }
}
} // namespace

TEST_CASE ("Envelope: release up to 5 s is timed within 5%")
{
    for (const double release : { 0.05, 0.065, 0.08, 0.2, 0.5, 2.0, 5.0 })
    {
        P proc;
        proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
        scope::CmdBlock c {};
        c.dynMeasureMode = scope::StimLevelStep;
        c.stepSeconds[0] = 1.0;
        c.stepSeconds[1] = release * 1.4 + 0.3;
        TestComp comp (0.010, release);
        playStep (proc, c, comp, 3);

        const auto fit = proc.getEnvelopeFit();
        INFO ("release " << release << " s: attack " << fit.step[0].ms << " ms, release " << fit.step[1].ms << " ms");
        REQUIRE (fit.steps == 2);
        CHECK (fit.step[0].up);
        CHECK (! fit.step[1].up);
        CHECK (fit.step[1].ms == doctest::Approx (release * 1000.0).epsilon (0.05));
        CHECK (std::abs (fit.step[0].ms - 10.0) <= kWinMs);
    }
}

TEST_CASE ("Envelope: three levels time each change")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    scope::CmdBlock c {};
    c.dynMeasureMode = scope::StimLevelStep;
    const double levels[3] = { -40.0, -10.0, -16.0 }, secs[3] = { 1.2, 1.0, 1.5 };
    for (int i = 0; i < 3; ++i) { c.stepLevelDb[i] = levels[i]; c.stepSeconds[i] = secs[i]; }
    TestComp comp (0.010, 0.5);
    playStep (proc, c, comp, 20);   // the first cycle (from no gain reduction) averaged out

    const auto fit = proc.getEnvelopeFit();
    INFO (fit.step[0].ms << " / " << fit.step[1].ms << " / " << fit.step[2].ms << " ms");
    REQUIRE (fit.steps == 3);
    CHECK (! fit.step[0].up);                                                   // -16 -> -40: all the way back
    CHECK (fit.step[0].ms == doctest::Approx (500.0).epsilon (0.05));
    CHECK (fit.step[1].up);                                                     // -40 -> -10
    CHECK (std::abs (fit.step[1].ms - 10.0) <= kWinMs);
    CHECK (! fit.step[2].up);                                                   // -10 -> -16: part of the way back
    CHECK (fit.step[2].ms == doctest::Approx (500.0).epsilon (0.05));
}

// With today's step, the fit gives the Attack/Release tab's own readings
// (EnvelopeView::summary: attack to 90% of the most, release to 10%), to
// within a bin and half a window: the fit times between bins, at the
// middle of their windows.
TEST_CASE ("Envelope: the default step reads as it always has")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    TestComp comp (0.010, 0.1);
    playStep (proc, scope::CmdBlock {}, comp, 20);

    P::EnvResult e;
    proc.getEnvelope (e);
    const int half = P::kEnvBins / 2;
    float peak = 0.0f;
    for (int b = 0; b < half; ++b) if (e.valid[(size_t) b]) peak = juce::jmax (peak, e.grDb[(size_t) b]);
    int att = 0;
    for (int b = 0; b < half; ++b) if (e.valid[(size_t) b] && e.grDb[(size_t) b] >= 0.9f * peak) { att = b; break; }
    const float startGr = e.valid[(size_t) half] ? e.grDb[(size_t) half] : peak;
    int rel = -1;
    for (int b = half; b < P::kEnvBins; ++b) if (e.valid[(size_t) b] && e.grDb[(size_t) b] <= 0.1f * startGr) { rel = b; break; }
    REQUIRE (rel > 0);

    const auto fit = proc.getEnvelopeFit();
    REQUIRE (fit.steps == 2);
    const double within = 4.0 + 0.5 * 128.0 / scopetest::kSR * 1000.0;
    INFO ("fit " << fit.step[0].ms << " / " << fit.step[1].ms << " ms, view " << att * 4 << " / " << (rel - half) * 4 << " ms");
    CHECK (std::abs (fit.step[0].ms - att * 4.0) <= within);
    CHECK (std::abs (fit.step[1].ms - (rel - half) * 4.0) <= within);
}

// A part too short is not reached, equal neighbours are one part, and no
// reaction reads as none.
TEST_CASE ("Envelope: a part too short for the release is not reached")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    scope::CmdBlock c {};
    c.dynMeasureMode = scope::StimLevelStep;
    const double levels[3] = { -40.0, -10.0, -16.0 }, secs[3] = { 0.5, 0.5, 0.5 };
    for (int i = 0; i < 3; ++i) { c.stepLevelDb[i] = levels[i]; c.stepSeconds[i] = secs[i]; }
    TestComp comp (0.010, 2.0);
    playStep (proc, c, comp, 20);
    const auto fit = proc.getEnvelopeFit();
    INFO (fit.step[0].ms << " / " << fit.step[1].ms << " / " << fit.step[2].ms << " ms");
    REQUIRE (fit.steps == 3);
    CHECK (fit.step[0].reading == scope::EnvelopeStep::TooShort);     // -16 -> -40 in 0.5 s: no
    CHECK (std::abs (fit.step[1].ms - 10.0) <= kWinMs); // the attack is
    CHECK (fit.step[2].reading == scope::EnvelopeStep::TooShort);     // -10 -> -16 in 0.5 s: no
}

TEST_CASE ("Envelope: two parts at one level are one long part")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    scope::CmdBlock c {};
    c.dynMeasureMode = scope::StimLevelStep;
    const double levels[3] = { -10.0, -40.0, -40.0 }, secs[3] = { 0.5, 0.5, 4.5 };
    for (int i = 0; i < 3; ++i) { c.stepLevelDb[i] = levels[i]; c.stepSeconds[i] = secs[i]; }
    TestComp comp (0.010, 2.0);
    playStep (proc, c, comp, 3);
    const auto fit = proc.getEnvelopeFit();
    INFO (fit.step[0].ms << " / " << fit.step[1].ms << " ms");
    REQUIRE (fit.steps == 2);
    CHECK (fit.step[1].ms == doctest::Approx (2000.0).epsilon (0.05));
}

TEST_CASE ("Envelope: no reaction reads as none, and makeup gain doesn't hide one")
{
    {
        P proc;
        proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
        scope::CmdBlock c {};
        c.dynMeasureMode = scope::StimLevelStep;
        c.stepLevelDb[0] = -30.0;                                   // both under the threshold
        TestComp comp (0.010, 0.1);
        playStep (proc, c, comp, 5);
        const auto fit = proc.getEnvelopeFit();
        CHECK (! fit.reacted);
        CHECK (fit.steps == 0);
    }
    {
        P proc;
        proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
        TestComp comp (0.010, 0.1);
        comp.makeupDb = 6.0;                                        // the reduction reads -6 .. -1 dB
        playStep (proc, scope::CmdBlock {}, comp, 20);
        const auto fit = proc.getEnvelopeFit();
        INFO (fit.step[0].ms << " / " << fit.step[1].ms << " ms");
        REQUIRE (fit.reacted);
        REQUIRE (fit.steps == 2);
        CHECK (std::abs (fit.step[0].ms - 10.0) <= kWinMs);
        CHECK (fit.step[1].ms == doctest::Approx (100.0).epsilon (0.05));
    }
}

// Settings that play the same as Post's (a NaN takes the default) are no
// change: the curve stays.
TEST_CASE ("Envelope: settings that play the same don't restart it")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    scope::CmdBlock c {};
    c.dynMeasureMode = scope::StimLevelStep;
    c.stepSeconds[0] = std::nan ("");
    TestComp comp (0.010, 0.1);
    playStep (proc, c, comp, 2);
    proc.postCommand (c);
    proc.postCommand (c);
    P::EnvelopeCurve curve;   // large, but a test
    proc.getEnvelopeCurve (curve);
    int n = 0;
    for (int b = 0; b < curve.bins; ++b) n += curve.valid[(size_t) b] ? 1 : 0;
    CHECK (n == curve.bins);
}

// New step settings empty the curve; blocks Pre still plays with the old
// ones (its echoed stimulus id) are not averaged.
TEST_CASE ("Envelope: new step settings restart it, without the old step")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    proc.setTestPreActive (true);
    proc.setAlignLag (0);
    auto play = [&] (uint32_t id, int blocks)
    {
        juce::AudioBuffer<float> pre (1, scopetest::kBlk), post (1, scopetest::kBlk);
        P::PreStimulus stim;
        stim.mode = scope::StimLevelStep;
        stim.cycleLength = (uint32_t) scopetest::kSR;
        stim.stimulusId = id;
        for (int b = 0; b < blocks; ++b)
        {
            stim.position = (uint32_t) ((b * scopetest::kBlk) % (int) scopetest::kSR);
            for (int k = 0; k < scopetest::kBlk; ++k)
            {
                const float s = 0.3f * (float) std::sin (0.13 * (b * scopetest::kBlk + k));
                pre.setSample (0, k, s); post.setSample (0, k, s * 0.5f);
            }
            proc.injectProgramBlock (pre, post, stim);
        }
    };
    auto validBins = [&]
    {
        P::EnvelopeCurve c;   // large, but a test
        proc.getEnvelopeCurve (c);
        int n = 0;
        for (int b = 0; b < c.bins; ++b) n += c.valid[(size_t) b] ? 1 : 0;
        return n;
    };
    play (0, 20);                    // two cycles: the first isn't averaged
    REQUIRE (validBins() > 0);

    scope::CmdBlock c {};
    c.dynMeasureMode = scope::StimLevelStep;
    c.stepLevelDb[1] = -30.0;
    proc.postCommand (c);
    CHECK (validBins() == 0);
    play (0, 20);                    // Pre hasn't taken it yet
    CHECK (validBins() == 0);
    play (1, 20);                    // now it has
    CHECK (validBins() > 0);
}

// The default step's 0.5 s parts time releases and attacks the curve
// settles from inside them, as the view does.
TEST_CASE ("Envelope: the default step times what settles in its parts")
{
    struct Case { double attack, release; };
    for (const Case k : { Case { 0.010, 0.25 }, Case { 0.010, 0.3 }, Case { 0.010, 0.4 }, Case { 0.3, 0.1 } })
    {
        P proc;
        proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
        TestComp comp (k.attack, k.release);
        playStep (proc, scope::CmdBlock {}, comp, 6);
        const auto fit = proc.getEnvelopeFit();
        INFO ("attack " << k.attack << " release " << k.release << ": " << fit.step[0].ms << " / " << fit.step[1].ms << " ms");
        REQUIRE (fit.steps == 2);
        REQUIRE (fit.step[0].reading == scope::EnvelopeStep::Timed);
        REQUIRE (fit.step[1].reading == scope::EnvelopeStep::Timed);
        CHECK (std::abs (fit.step[0].ms - k.attack * 1000.0) <= juce::jmax (kWinMs, k.attack * 50.0));
        CHECK (fit.step[1].ms == doctest::Approx (k.release * 1000.0).epsilon (0.05));
    }
}

// Part lengths off the 4 ms bins, and the release first in the cycle (its
// first cycle comes from no gain reduction), in a few cycles.
TEST_CASE ("Envelope: lengths off the bins, release first, a few cycles")
{
    struct Case { double lv[3], secs[3], release; };
    for (const Case k : { Case { { -40.0, -10.0, -40.0 }, { 0.333, 0.5, 0.0 }, 0.1 },
                          Case { { -40.0, -10.0, -40.0 }, { 0.333, 0.517, 0.271 }, 0.2 },
                          Case { { -40.0, -10.0, -40.0 }, { 0.5, 0.5, 0.0 }, 0.1 } })
    {
        P proc;
        proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
        scope::CmdBlock c {};
        c.dynMeasureMode = scope::StimLevelStep;
        for (int i = 0; i < 3; ++i) { c.stepLevelDb[i] = k.lv[i]; c.stepSeconds[i] = k.secs[i]; }
        TestComp comp (0.010, k.release);
        playStep (proc, c, comp, 3);
        const auto fit = proc.getEnvelopeFit();
        INFO (k.secs[0] << "/" << k.secs[1] << "/" << k.secs[2] << " s, release " << k.release << ": "
                        << fit.step[0].ms << " / " << fit.step[1].ms << " ms");
        REQUIRE (fit.steps == 2);
        const auto& rel = fit.step[0].up ? fit.step[1] : fit.step[0];
        REQUIRE (rel.reading == scope::EnvelopeStep::Timed);
        CHECK (rel.ms == doctest::Approx (k.release * 1000.0).epsilon (0.05));
    }
}

// A plugin that only shifts the tone's phase (here 15 samples late: 11
// degrees at a 100 Hz tone) reduces no gain: nothing to time.
TEST_CASE ("Envelope: a phase shift at a low tone is no reaction")
{
    struct Late
    {
        std::vector<float> line = std::vector<float> (15, 0.0f);
        size_t at = 0;
        float operator() (double, float x) { const float y = line[at]; line[at] = x; at = (at + 1) % line.size(); return y; }
    };
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    scope::CmdBlock c {};
    c.dynMeasureMode = scope::StimLevelStep;
    c.stepToneHz = 100.0;
    Late late;
    playStep (proc, c, late, 4);
    const auto fit = proc.getEnvelopeFit();
    INFO (fit.steps << " steps: " << fit.step[0].ms << " / " << fit.step[1].ms << " ms");
    CHECK (! fit.reacted);
}

// The first cycle after a restart comes from a cold plugin and isn't
// averaged: also when the aligned stream reaches the cycle's start soon
// after the restart (a plugin with latency), or Pre plays older settings
// through a wrap first.
TEST_CASE ("Envelope: a cold first cycle isn't averaged, whatever comes before it")
{
    const double levels[2] = { -40.0, -10.0 };
    const uint32_t period = (uint32_t) scopetest::kSR, half = period / 2;
    struct Lead { uint32_t silence, unusable; };
    for (const Lead lead : { Lead { 6000, 0 }, Lead { 0, 60000 } })
    {
        scope::EnvelopeEngine e;
        const int win = scope::EnvelopeEngine::windowFor (1000.0, scopetest::kSR);
        std::vector<float> pre ((size_t) scopetest::kBlk), post ((size_t) scopetest::kBlk);
        e.reset();
        // Older settings, not usable, through a wrap (new settings reset
        // first; Pre takes them a little later).
        for (uint32_t t = 0; t < lead.unusable; t += (uint32_t) scopetest::kBlk)
        {
            for (auto& x : pre) x = 0.1f;
            e.push (pre.data(), pre.data(), scopetest::kBlk, (t + 30000) % period, period, scopetest::kSR, false, win);
        }
        TestComp comp (0.010, 0.1);
        double phase = 0.0;
        int64_t t = -(int64_t) lead.silence;   // the step's position; before 0: silence
        for (int b = 0; b < 3 * (int) period / scopetest::kBlk + 2; ++b)
        {
            const uint32_t at = (uint32_t) (((t % period) + period) % period);
            for (int k = 0; k < scopetest::kBlk; ++k, ++t)
            {
                float x = 0.0f, y = 0.0f;
                if (t >= 0)
                {
                    const double lv = levels[(t % period) < half ? 0 : 1];
                    phase += 2.0 * 3.14159265358979323846 * 1000.0 / scopetest::kSR;
                    x = (float) (std::pow (10.0, lv / 20.0) * std::sqrt (2.0) * std::sin (phase));
                    y = comp (lv, x);
                }
                pre[(size_t) k] = x; post[(size_t) k] = y;
            }
            e.push (pre.data(), post.data(), scopetest::kBlk, at, period, scopetest::kSR, true, win);
        }
        auto curve = std::make_unique<scope::EnvelopeEngine::Curve>();
        e.read (*curve);
        scope::StepShape shape;
        shape.levelDb[0] = -40.0; shape.levelDb[1] = -10.0;
        const auto fit = scope::fitEnvelope (*curve, shape, scopetest::kSR);
        INFO ("silence " << lead.silence << ", unusable " << lead.unusable << ": " << fit.step[0].ms << " / " << fit.step[1].ms << " ms");
        REQUIRE (fit.steps == 2);
        REQUIRE (fit.step[0].reading == scope::EnvelopeStep::Timed);
        CHECK (fit.step[0].ms == doctest::Approx (100.0).epsilon (0.05));   // the release
    }
}

// A plugin that never lets go in the cycle holds its reduction: that is
// not "no reaction".
TEST_CASE ("Envelope: a reduction held all through is held, not none")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    TestComp comp (0.010, 20.0);
    playStep (proc, scope::CmdBlock {}, comp, 6);
    const auto fit = proc.getEnvelopeFit();
    INFO ("held " << fit.heldDb << " dB");
    CHECK (! fit.reacted);
    CHECK (fit.held);
    CHECK (fit.heldDb > 4.0);
    REQUIRE (fit.steps == 2);
    CHECK (fit.step[0].reading == scope::EnvelopeStep::Held);
    CHECK (fit.step[1].reading == scope::EnvelopeStep::Held);
}

// Noise on the gain reduction doesn't flip a reading well inside its part
// to too short, and moves it within 10% (6% the most seen here).
TEST_CASE ("Envelope: a noisy reduction still times its release")
{
    for (const uint32_t seed : { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u })
        for (const double release : { 0.2, 0.3 })
        {
            P proc;
            proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
            TestComp comp (0.010, release);
            comp.noiseDb = 0.35;   // about 0.2 dB rms a sample
            comp.seed = seed;
            playStep (proc, scope::CmdBlock {}, comp, 6);
            const auto fit = proc.getEnvelopeFit();
            INFO ("seed " << seed << ", release " << release << ": " << fit.step[1].ms << " ms");
            REQUIRE (fit.steps == 2);
            REQUIRE (fit.step[1].reading == scope::EnvelopeStep::Timed);
            CHECK (fit.step[1].ms == doctest::Approx (release * 1000.0).epsilon (0.1));
        }
}

// A stale block drops its own windows but doesn't start the first cycle
// over: blocks stale now and then still let a cycle be averaged.
TEST_CASE ("Envelope: stale blocks now and then don't hold the first cycle off")
{
    scope::EnvelopeEngine e;
    const uint32_t period = (uint32_t) scopetest::kSR;
    const int win = scope::EnvelopeEngine::windowFor (1000.0, scopetest::kSR);
    std::vector<float> pre ((size_t) scopetest::kBlk), post ((size_t) scopetest::kBlk);
    for (int k = 0; k < scopetest::kBlk; ++k) { pre[(size_t) k] = 0.3f * (float) std::sin (0.13 * k); post[(size_t) k] = 0.5f * pre[(size_t) k]; }
    for (int b = 0; b < 40; ++b)   // 4 cycles, every fifth block stale
        e.push (pre.data(), post.data(), scopetest::kBlk, (uint32_t) ((b * scopetest::kBlk) % period), period, scopetest::kSR,
                b % 5 != 4, win);
    auto curve = std::make_unique<scope::EnvelopeEngine::Curve>();
    e.read (*curve);
    int nv = 0;
    for (int b = 0; b < curve->bins; ++b) nv += curve->valid[(size_t) b] ? 1 : 0;
    CHECK (nv > curve->bins / 2);
}

// The step stopping and starting again (a tab away and back) comes from
// a plugin in whatever state: that first cycle isn't averaged either.
TEST_CASE ("Envelope: the step starting again skips its first cycle")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    proc.setTestPreActive (true);
    proc.setAlignLag (0);
    auto play = [&] (uint32_t mode, int blocks, float gain, int startBlock)
    {
        juce::AudioBuffer<float> pre (1, scopetest::kBlk), post (1, scopetest::kBlk);
        P::PreStimulus stim;
        stim.mode = mode;
        stim.cycleLength = mode == scope::StimLevelStep ? (uint32_t) scopetest::kSR : 0u;
        stim.stimulusId = 0;
        for (int b = 0; b < blocks; ++b)
        {
            stim.position = (uint32_t) ((b * scopetest::kBlk) % (int) scopetest::kSR);
            for (int k = 0; k < scopetest::kBlk; ++k)
            {
                const float s = 0.3f * (float) std::sin (0.13 * ((startBlock + b) * scopetest::kBlk + k));
                pre.setSample (0, k, s); post.setSample (0, k, s * gain);
            }
            proc.injectProgramBlock (pre, post, stim);
        }
    };
    play (scope::StimLevelStep, 30, 0.5f, 0);       // 6 dB, settled
    play (scope::StimOff, 10, 0.5f, 30);            // the step stops
    play (scope::StimLevelStep, 8, 1.0f, 40);       // and starts again, 0 dB, under a cycle
    P::EnvResult r;
    proc.getEnvelope (r);
    REQUIRE (r.valid[100]);
    CHECK (r.grDb[100] == doctest::Approx (6.02).epsilon (0.02));   // 0.4 s: still the kept curve
}

// A runaway level from the plugin, finite but far past any real gain: its
// windows are left out, never a gain reduction of -400 dB.
TEST_CASE ("Envelope: windows holding a runaway level are left out")
{
    // 1e6 in one sample leaves the window's level under +100 dBFS: the
    // sample, not the level, decides.
    for (float spike : { 1.0e20f, 1.0e6f })
    {
        CAPTURE (spike);
        scope::EnvelopeEngine e;
        const uint32_t period = (uint32_t) scopetest::kSR;
        const int win = scope::EnvelopeEngine::windowFor (1000.0, scopetest::kSR);
        std::vector<float> pre ((size_t) scopetest::kBlk), post ((size_t) scopetest::kBlk);
        for (int b = 0; b < 40; ++b)   // 4 cycles, a runaway sample in every fifth block
        {
            for (int k = 0; k < scopetest::kBlk; ++k) { pre[(size_t) k] = 0.3f * (float) std::sin (0.13 * k); post[(size_t) k] = 0.5f * pre[(size_t) k]; }
            if (b % 5 == 4) post[7] = spike;
            e.push (pre.data(), post.data(), scopetest::kBlk, (uint32_t) ((b * scopetest::kBlk) % period), period, scopetest::kSR, true, win);
        }
        auto curve = std::make_unique<scope::EnvelopeEngine::Curve>();
        e.read (*curve);
        int nv = 0, bad = 0;
        for (int b = 0; b < curve->bins; ++b)
            if (curve->valid[(size_t) b])
            {
                ++nv;
                if (std::abs (curve->grDb[(size_t) b] - 6.02f) > 0.1f) ++bad;
            }
        CHECK (nv > curve->bins / 2);
        CHECK (bad == 0);
    }
}
