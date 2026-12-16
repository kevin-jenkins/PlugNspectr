// Pre-side stimulus generators. Drives the Pre processor through the
// setTestCommand() seam (no shared memory) and asserts the generated
// output buffer for each stimulus mode.
#include "doctest.h"
#include "helpers.h"
#include "../../PlugNspectrPre/Source/PluginProcessor.h"   // PlugNspectrPre, by path: the Scope tests build Pre and Post together

#include <cmath>
#include <functional>

using Pre = PlugNspectrPreProcessor;

namespace
{
float peakAbs (const juce::AudioBuffer<float>& b)
{
    float p = 0.0f;
    for (int i = 0; i < b.getNumSamples(); ++i) p = juce::jmax (p, std::abs (b.getSample (0, i)));
    return p;
}
float rms (const juce::AudioBuffer<float>& b)
{
    double s = 0.0;
    for (int i = 0; i < b.getNumSamples(); ++i) { const float x = b.getSample (0, i); s += (double) x * x; }
    return (float) std::sqrt (s / juce::jmax (1, b.getNumSamples()));
}
int zeroCrossings (const juce::AudioBuffer<float>& b)
{
    int c = 0;
    for (int i = 1; i < b.getNumSamples(); ++i)
        if ((b.getSample (0, i - 1) < 0.0f) != (b.getSample (0, i) < 0.0f)) ++c;
    return c;
}

// getSampleRate() is only valid after the rate details are set (the host does
// this before prepareToPlay); replicate that here so the generators see 48 kHz.
void preparePre (Pre& pre)
{
    pre.setRateAndBufferSizeDetails (pnst::kSR, pnst::kBlk);
    pre.prepareToPlay (pnst::kSR, pnst::kBlk);
}

// One processBlock pass into a fresh 1-channel buffer.
void pump (Pre& pre, juce::AudioBuffer<float>& buf)
{
    juce::MidiBuffer midi;
    buf.clear();
    pre.processBlock (buf, midi);
}
} // namespace

TEST_CASE ("Pre: sine test tone — level and frequency")
{
    Pre pre;
    preparePre (pre);
    pns::PNS_CmdBlock cmd {};
    cmd.testToneActive = 1; cmd.testToneFrequency = 1000.0; cmd.testToneLevelDb = -6.0;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, pnst::kBlk);
    pump (pre, buf);

    const float expAmp = std::pow (10.0f, -6.0f / 20.0f);   // 0.5012 peak
    INFO ("peak=" << peakAbs (buf) << " zc=" << zeroCrossings (buf));
    CHECK (std::abs (peakAbs (buf) - expAmp) < 0.02f);
    // 1 kHz over 0.1 s = 100 cycles → ~200 zero crossings.
    CHECK (zeroCrossings (buf) >= 196);
    CHECK (zeroCrossings (buf) <= 204);
}

TEST_CASE ("Pre: test tone at 0 dBFS plays at 0 dBFS, not the -6 dB default")
{
    Pre pre;
    preparePre (pre);
    pns::PNS_CmdBlock cmd {};
    cmd.testToneActive = 1; cmd.testToneFrequency = 1000.0; cmd.testToneLevelDb = 0.0;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, pnst::kBlk);
    pump (pre, buf);
    INFO ("peak=" << peakAbs (buf));
    CHECK (std::abs (peakAbs (buf) - 1.0f) < 0.02f);
}

TEST_CASE ("Pre: white-noise stimulus — level and bound")
{
    Pre pre;
    preparePre (pre);
    pns::PNS_CmdBlock cmd {};
    cmd.measureActive = 1;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, pnst::kBlk);
    pump (pre, buf);

    // Amplitude 0.25 uniform → RMS = 0.25/sqrt(3) ≈ 0.144; peak strictly < 0.25.
    INFO ("rms=" << rms (buf) << " peak=" << peakAbs (buf));
    CHECK (std::abs (rms (buf) - 0.144f) < 0.02f);
    CHECK (peakAbs (buf) <= 0.25f);
    CHECK (peakAbs (buf) > 0.15f);
}

TEST_CASE ("Pre: level ramp — sweeps quiet to loud over the cycle")
{
    Pre pre;
    preparePre (pre);
    pns::PNS_CmdBlock cmd {};
    cmd.dynMeasureMode = 1;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, pnst::kBlk);
    float first = 0.0f, mid = 0.0f, last = 0.0f;
    for (int b = 0; b < 60; ++b)                 // 60 * 0.1 s = 6 s = one full ramp
    {
        pump (pre, buf);
        const float pk = peakAbs (buf);
        if (b == 0)  first = pk;
        if (b == 30) mid   = pk;
        if (b == 59) last  = pk;
    }
    INFO ("first=" << first << " mid=" << mid << " last=" << last);
    CHECK (first < 0.02f);    // starts near -60 dBFS
    CHECK (last  > 0.5f);     // ends near 0 dBFS
    CHECK (mid   > first);
    CHECK (last  > mid);
}

TEST_CASE ("Pre: level step — high then low across the 1 s cycle")
{
    Pre pre;
    preparePre (pre);
    pns::PNS_CmdBlock cmd {};
    cmd.dynMeasureMode = 2;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, pnst::kBlk);
    float highPk = 0.0f, lowPk = 0.0f;
    for (int b = 0; b < 10; ++b)                 // 10 * 0.1 s = one 1 s cycle
    {
        pump (pre, buf);
        if (b == 2) highPk = peakAbs (buf);      // first half → -10 dBFS
        if (b == 7) lowPk  = peakAbs (buf);      // second half → -40 dBFS
    }
    INFO ("high=" << highPk << " low=" << lowPk);
    CHECK (std::abs (highPk - std::pow (10.0f, -10.0f / 20.0f)) < 0.03f);   // 0.316
    CHECK (std::abs (lowPk  - std::pow (10.0f, -40.0f / 20.0f)) < 0.01f);   // 0.010
    CHECK (highPk > lowPk * 10.0f);
}

TEST_CASE ("Pre: THD log sweep — frequency ascends across steps")
{
    Pre pre;
    preparePre (pre);
    pns::PNS_CmdBlock cmd {};
    cmd.dynMeasureMode = 3;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, pnst::kBlk);
    pump (pre, buf);
    const int zcStart = zeroCrossings (buf);     // step 0 → ~50 Hz (low)

    for (int b = 0; b < 120; ++b) pump (pre, buf);
    const int zcLater = zeroCrossings (buf);     // a much higher step

    INFO ("zcStart=" << zcStart << " zcLater=" << zcLater);
    CHECK (zcStart < 20);                        // ~50 Hz → ~10 crossings in 0.1 s
    CHECK (zcLater > zcStart * 5);               // ascended to a far higher frequency
}

TEST_CASE ("Pre: THD sweep restarts from the beginning after a stop")
{
    Pre pre;
    preparePre (pre);
    juce::AudioBuffer<float> buf (1, pnst::kBlk);

    pns::PNS_CmdBlock run {};  run.dynMeasureMode = 3;
    pns::PNS_CmdBlock stop {}; stop.dynMeasureMode = 0;

    // Advance the sweep well up the spectrum...
    pre.setTestCommand (run);
    for (int b = 0; b < 60; ++b) pump (pre, buf);
    const int zcMid = zeroCrossings (buf);       // a high step, far above 50 Hz
    CHECK (zcMid > 50);

    // ...stop the measurement for a block...
    pre.setTestCommand (stop);
    pump (pre, buf);

    // ...and re-arm: the sweep must restart at ~50 Hz, not resume mid-spectrum.
    pre.setTestCommand (run);
    pump (pre, buf);
    const int zcRestart = zeroCrossings (buf);
    INFO ("zcMid=" << zcMid << " zcRestart=" << zcRestart);
    CHECK (zcRestart < 20);                       // back to ~50 Hz
}

//==============================================================================
// Stereo routing of the stimuli (kevin-jenkins/biltroy-bench-backlog#11).
namespace
{
struct LR { double ll = 0, rr = 0, lr = 0; };
LR stats (const juce::AudioBuffer<float>& b)
{
    LR s;
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const double l = b.getSample (0, i), r = b.getSample (1, i);
        s.ll += l * l; s.rr += r * r; s.lr += l * r;
    }
    return s;
}

// Every generator, each with the given routing, into a stereo buffer.
void forEachStimulus (uint32_t routing, const std::function<void (const char*, const juce::AudioBuffer<float>&)>& check)
{
    struct Mode { const char* name; uint32_t tone, measure, dyn; };
    const Mode modes[] = { { "tone", 1, 0, 0 }, { "noise", 0, 1, 0 }, { "ramp", 0, 0, 1 },
                           { "step", 0, 0, 2 }, { "sweep", 0, 0, 3 } };
    for (const auto& m : modes)
    {
        Pre pre;
        preparePre (pre);
        pns::PNS_CmdBlock cmd {};
        cmd.testToneActive = m.tone; cmd.measureActive = m.measure; cmd.dynMeasureMode = m.dyn;
        cmd.stimRouting = routing;
        pre.setTestCommand (cmd);
        juce::AudioBuffer<float> buf (2, pnst::kBlk);
        for (int i = 0; i < 6; ++i) pump (pre, buf);   // past the ramp's quiet start
        check (m.name, buf);
    }
}
} // namespace

TEST_CASE ("Pre: routing sends every stimulus in phase, to L, to R, or anti-phase")
{
    forEachStimulus (pns::StimInPhase, [] (const char* name, const juce::AudioBuffer<float>& b)
    {
        const auto s = stats (b);
        INFO (name);
        REQUIRE (s.ll > 0.0);
        CHECK (s.rr == doctest::Approx (s.ll));
        CHECK (s.lr == doctest::Approx (s.ll));          // L == R
    });
    forEachStimulus (pns::StimLeft, [] (const char* name, const juce::AudioBuffer<float>& b)
    {
        const auto s = stats (b);
        INFO (name);
        CHECK (s.ll > 0.0);
        CHECK (s.rr == 0.0);
    });
    forEachStimulus (pns::StimRight, [] (const char* name, const juce::AudioBuffer<float>& b)
    {
        const auto s = stats (b);
        INFO (name);
        CHECK (s.ll == 0.0);
        CHECK (s.rr > 0.0);
    });
    forEachStimulus (pns::StimSide, [] (const char* name, const juce::AudioBuffer<float>& b)
    {
        const auto s = stats (b);
        INFO (name);
        REQUIRE (s.ll > 0.0);
        CHECK (s.rr == doctest::Approx (s.ll));
        CHECK (s.lr == doctest::Approx (-s.ll));         // R == -L: all side, no mid
    });
}

TEST_CASE ("Pre: stereo routing sends independent noise to L and R")
{
    forEachStimulus (pns::StimStereo, [] (const char* name, const juce::AudioBuffer<float>& b)
    {
        const auto s = stats (b);
        INFO (name << "  corr " << s.lr / std::sqrt (s.ll * s.rr));
        REQUIRE (s.ll > 0.0);
        if (juce::String (name) == "noise")
        {
            CHECK (std::abs (s.lr / std::sqrt (s.ll * s.rr)) < 0.05);   // uncorrelated
            CHECK (s.rr == doctest::Approx (s.ll).epsilon (0.05));      // same level
        }
        else
            CHECK (s.lr == doctest::Approx (s.ll));                     // the rest in phase
    });
}

TEST_CASE ("Pre: a mono bus gets the stimulus whatever the routing")
{
    for (uint32_t routing : { 0u, 1u, 2u, 3u, 4u })
    {
        Pre pre;
        preparePre (pre);
        pns::PNS_CmdBlock cmd {};
        cmd.testToneActive = 1; cmd.stimRouting = routing;
        pre.setTestCommand (cmd);
        juce::AudioBuffer<float> buf (1, pnst::kBlk);
        pump (pre, buf);
        CHECK (peakAbs (buf) > 0.4f);
    }
}
