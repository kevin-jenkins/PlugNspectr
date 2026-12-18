// Pre-side stimulus generators. Drives the Pre processor through the
// setTestCommand() seam (no shared memory) and asserts the generated
// output buffer for each stimulus mode.
#include "doctest.h"
#include "helpers.h"
#include "Pre/PreProcessor.h"   // Pre, by path: the Scope tests build Pre and Post together
#include "Engines/SweepPlan.h"
#include "Pre/LevelRamp.h"

#include <cmath>
#include <functional>
#include <utility>

using Pre = PreProcessor;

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
    pre.setRateAndBufferSizeDetails (scopetest::kSR, scopetest::kBlk);
    pre.prepareToPlay (scopetest::kSR, scopetest::kBlk);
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
    scope::CmdBlock cmd {};
    cmd.testToneActive = 1; cmd.testToneFrequency = 1000.0; cmd.testToneLevelDb = -6.0;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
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
    scope::CmdBlock cmd {};
    cmd.testToneActive = 1; cmd.testToneFrequency = 1000.0; cmd.testToneLevelDb = 0.0;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    pump (pre, buf);
    INFO ("peak=" << peakAbs (buf));
    CHECK (std::abs (peakAbs (buf) - 1.0f) < 0.02f);
}

TEST_CASE ("Pre: twin tones for IMD - the standard's two tones at the command's peak level")
{
    // One whole Harmonics frame (the tones repeat once per frame), read with
    // the 7-term window: each tone at its share of the peak.
    for (uint32_t shape : { (uint32_t) scope::ToneSmpte, (uint32_t) scope::ToneCcif })
    {
        CAPTURE (shape);
        const auto& s = *scope::imd::standardFor (shape);
        const auto  t = scope::imd::twinTone (s, scopetest::kSR);
        Pre pre;
        pre.setRateAndBufferSizeDetails (scopetest::kSR, t.fftSize);
        pre.prepareToPlay (scopetest::kSR, t.fftSize);
        scope::CmdBlock cmd {};
        cmd.testToneActive = 1; cmd.testToneFrequency = 1000.0; cmd.testToneLevelDb = -6.0;
        cmd.toneShape = shape;
        pre.setTestCommand (cmd);
        juce::AudioBuffer<float> buf (1, t.fftSize);
        pump (pre, buf);

        const double amp = std::pow (10.0, -6.0 / 20.0);
        CHECK (peakAbs (buf) <= amp * 1.0001);
        CHECK (peakAbs (buf) > amp * 0.98);   // the tones line up within one frame
        std::vector<double> x ((size_t) t.fftSize), spec;
        for (int i = 0; i < t.fftSize; ++i) x[(size_t) i] = buf.getSample (0, i);
        scope::analysis::amplitudeSpectrum (x.data(), t.fftSize, spec);
        const double binW = scopetest::kSR / t.fftSize;
        CHECK (spec[(size_t) std::lround (t.lowHz  / binW)] == doctest::Approx (amp * t.lowAmp).epsilon (0.001));
        CHECK (spec[(size_t) std::lround (t.highHz / binW)] == doctest::Approx (amp * t.highAmp).epsilon (0.001));
        const auto r = scope::imd::measure (spec, t.fftSize, scopetest::kSR, s, t);
        // Float samples round the tones: what that leaves at the products is
        // under -140 dB, far below anything a plugin is measured at.
        CHECK (r.valid);
        CHECK (r.db() < -140.0);
    }
}

TEST_CASE ("Pre: CCIF at 32 kHz is silence (21 kHz can't play), and the sine stays the default")
{
    Pre pre;
    pre.setRateAndBufferSizeDetails (32000.0, scopetest::kBlk);
    pre.prepareToPlay (32000.0, scopetest::kBlk);
    scope::CmdBlock cmd {};
    cmd.testToneActive = 1; cmd.testToneFrequency = 1000.0; cmd.testToneLevelDb = -6.0;
    cmd.toneShape = scope::ToneCcif;
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    pump (pre, buf);
    CHECK (peakAbs (buf) == 0.0f);

    cmd.toneShape = 42u;   // not a shape: the sine
    pre.setTestCommand (cmd);
    pump (pre, buf);
    CHECK (peakAbs (buf) > 0.45f);
    CHECK (scope::CmdBlock {}.toneShape == scope::ToneSine);
}

TEST_CASE ("Pre: white-noise stimulus — level and bound")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.measureActive = 1;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    pump (pre, buf);

    // Amplitude 0.25 uniform → RMS = 0.25/sqrt(3) ≈ 0.144; peak strictly < 0.25.
    INFO ("rms=" << rms (buf) << " peak=" << peakAbs (buf));
    CHECK (std::abs (rms (buf) - 0.144f) < 0.02f);
    CHECK (peakAbs (buf) <= 0.25f);
    CHECK (peakAbs (buf) > 0.15f);
}

// The EQ Curve's noise level: the command's level, kept to -48..0 dBFS;
// anything else plays today's level. Pre reports the level it plays, so Post
// can tell blocks at an old level.
TEST_CASE ("Pre: the noise plays at the command's level, -48 to 0 dBFS")
{
    // Peak amplitude of uniform noise is sqrt(3) x its RMS.
    auto play = [] (double levelDb, double& published)
    {
        Pre pre;
        preparePre (pre);
        scope::CmdBlock cmd {};
        cmd.measureActive = 1;
        cmd.noiseLevelDb  = levelDb;
        pre.setTestCommand (cmd);
        juce::AudioBuffer<float> buf (1, 8 * scopetest::kBlk);
        pump (pre, buf);
        published = pre.publishedNoiseLevelForTest();
        return std::pair<float, float> { rms (buf) * std::sqrt (3.0f), peakAbs (buf) };
    };
    struct Case { double asked, plays; };
    for (const Case c : { Case { -30.0, -30.0 }, Case { -48.0, -48.0 }, Case { 0.0, 0.0 },
                          Case { -100.0, -48.0 }, Case { 6.0, 0.0 } })
    {
        double published = 0.0;
        const auto [peakFromRms, peak] = play (c.asked, published);
        const float amp = (float) std::pow (10.0, c.plays / 20.0);
        INFO ("asked " << c.asked << " dBFS: peak from rms " << peakFromRms << ", peak " << peak);
        CHECK (peakFromRms == doctest::Approx (amp).epsilon (0.05));
        CHECK (peak <= amp);
        CHECK (published == c.plays);
    }
}

TEST_CASE ("Pre: the default noise level is today's, and a bad one falls back to it")
{
    for (const double asked : { scope::CmdBlock {}.noiseLevelDb, std::nan (""), HUGE_VAL })
    {
        Pre pre;
        preparePre (pre);
        scope::CmdBlock cmd {};
        cmd.measureActive = 1;
        cmd.noiseLevelDb  = asked;
        pre.setTestCommand (cmd);
        juce::AudioBuffer<float> buf (1, 8 * scopetest::kBlk);
        pump (pre, buf);
        INFO ("asked " << asked << ": rms " << rms (buf) << ", peak " << peakAbs (buf));
        CHECK (rms (buf) * std::sqrt (3.0f) == doctest::Approx (0.25f).epsilon (0.05));
        CHECK (peakAbs (buf) <= 0.25f);
        CHECK (pre.publishedNoiseLevelForTest() == scope::kNoiseLevelDefaultDb);
    }
    CHECK ((float) std::pow (10.0, scope::kNoiseLevelDefaultDb / 20.0) == 0.25f);
}

TEST_CASE ("Pre: no noise playing reports no noise level")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.measureActive  = 1;
    cmd.testToneActive = 1;   // the tone wins over the noise
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    pump (pre, buf);
    CHECK (pre.publishedNoiseLevelForTest() == scope::kNoNoiseDb);

    cmd = {};
    pre.setTestCommand (cmd);
    pump (pre, buf);
    CHECK (pre.publishedNoiseLevelForTest() == scope::kNoNoiseDb);
}

TEST_CASE ("Pre: level ramp — sweeps quiet to loud over the cycle")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = 1;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    float first = 0.0f, mid = 0.0f, last = 0.0f;
    const int hold = (int) (scope::LevelRamp::kSettleSeconds * 10.0);
    for (int b = 0; b < hold; ++b) pump (pre, buf);   // it starts in its hold at the bottom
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

// The Compression ramp's settings.
namespace
{
// Level (dBFS RMS) of a sine over buf[from, from + n).
double sineLevelDb (const juce::AudioBuffer<float>& b, int from, int n)
{
    double s = 0.0;
    for (int i = from; i < from + n; ++i) { const double x = b.getSample (0, i); s += x * x; }
    return 20.0 * std::log10 (std::sqrt (s / n) * std::sqrt (2.0));
}

juce::AudioBuffer<float> playRamp (Pre& pre, double seconds)
{
    const int n = (int) (seconds * scopetest::kSR);
    juce::AudioBuffer<float> all (1, n), buf (1, scopetest::kBlk);
    for (int at = 0; at < n; at += scopetest::kBlk)
    {
        pump (pre, buf);
        all.copyFrom (0, at, buf, 0, 0, juce::jmin (scopetest::kBlk, n - at));
    }
    return all;
}
} // namespace

TEST_CASE ("Pre: the default ramp, sample for sample: up, then a hold at the bottom")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimLevelRamp;
    pre.setTestCommand (cmd);
    const auto got = playRamp (pre, 17.0);

    // 1 kHz, -60 dBFS for the settle time, then -60 -> 0 dBFS over
    // 6 s, then the hold again, and so on. It starts in the hold.
    const double twoPi = 2.0 * juce::MathConstants<double>::pi;
    const double inc = twoPi * 1000.0 / scopetest::kSR, len = 6.0 * scopetest::kSR;
    const double cycle = len + scope::LevelRamp::kSettleSeconds * scopetest::kSR;
    double phase = 0.0, pos = len;
    int differ = 0;
    for (int i = 0; i < got.getNumSamples(); ++i)
    {
        phase += inc; if (phase > twoPi) phase -= twoPi;
        const double tt = pos < len ? pos / len : 0.0;
        const float want = (float) (std::pow (10.0, (-60.0 + 60.0 * tt) / 20.0) * std::sin (phase));
        if (got.getSample (0, i) != want) ++differ;
        pos += 1.0; if (pos >= cycle) pos = 0.0;
    }
    CHECK (differ == 0);
}

// The hold is the start level, for kSettleSeconds, before every rise of a
// ramp that jumps back, the first too; one that comes back down has none.
TEST_CASE ("Pre: a ramp that jumps back holds at its start level before it rises again")
{
    CHECK (scope::LevelRamp::kSettleSeconds == 2.0);
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimLevelRamp;
    cmd.rampStartDb = -50.0; cmd.rampEndDb = -10.0; cmd.rampSeconds = 1.0;
    pre.setTestCommand (cmd);
    const auto got = playRamp (pre, 7.0);

    const int w = (int) (0.02 * scopetest::kSR);
    auto at = [&] (double t) { return sineLevelDb (got, (int) (t * scopetest::kSR) - w / 2, w); };
    struct Point { double t, db; };
    // 2 s at -50, up over 1 s, 2 s at -50, up again from 5 s, and so on.
    for (const Point p : { Point { 0.1, -50.0 }, Point { 1.9, -50.0 }, Point { 2.5, -30.0 }, Point { 3.1, -50.0 },
                           Point { 4.9, -50.0 }, Point { 5.5, -30.0 }, Point { 6.5, -50.0 } })
    {
        INFO ("t " << p.t << " s");
        CHECK (at (p.t) == doctest::Approx (p.db).epsilon (0.01));
    }
    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    pump (pre, buf);
    CHECK (pre.publishedRampRiseForTest()  == (uint32_t) scopetest::kSR);
    CHECK (pre.publishedRampCycleForTest() == (uint32_t) (3.0 * scopetest::kSR));
}

TEST_CASE ("Pre: the ramp plays the command's range, tone and length, down to -100 dBFS and back")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimLevelRamp;
    cmd.rampStartDb = -100.0; cmd.rampEndDb = -20.0;
    cmd.rampToneHz  = 500.0;  cmd.rampSeconds = 2.0;  cmd.rampBack = 1;
    pre.setTestCommand (cmd);
    const auto got = playRamp (pre, 5.0);

    const int w = (int) (0.02 * scopetest::kSR);   // 10 cycles of 500 Hz
    auto at = [&] (double t) { return sineLevelDb (got, (int) (t * scopetest::kSR) - w / 2, w); };
    // Up from -100 to -20 over 2 s, back down over the next 2, then again.
    struct Point { double t, db; };
    for (const Point p : { Point { 0.25, -90.0 }, Point { 0.5, -80.0 }, Point { 1.5, -40.0 },
                           Point { 2.5, -40.0 }, Point { 3.5, -80.0 }, Point { 4.5, -80.0 } })
    {
        INFO ("t " << p.t << " s");
        CHECK (at (p.t) == doctest::Approx (p.db).epsilon (0.01));
    }
    juce::AudioBuffer<float> second (1, (int) scopetest::kSR);
    second.copyFrom (0, 0, got, 0, (int) scopetest::kSR, (int) scopetest::kSR);
    CHECK (std::abs (zeroCrossings (second) - 1000) <= 2);   // 500 Hz
}

TEST_CASE ("Pre: ramp settings out of range are kept in range, and a bad range plays the default")
{
    using R = scope::LevelRamp;
    const double sr = scopetest::kSR;
    auto s = R::sanitize ({ -150.0, 5.0, 30000.0, 100.0, true }, sr);
    CHECK (s.startDb == -100.0);
    CHECK (s.endDb   == 0.0);
    CHECK (s.toneHz  == 10000.0);
    CHECK (s.seconds == 60.0);
    CHECK (s.back);
    s = R::sanitize ({ -40.0, -20.0, 5.0, 0.1, false }, sr);
    CHECK (s.toneHz  == 100.0);
    CHECK (s.seconds == 1.0);
    s = R::sanitize ({ -40.0, -20.0, 15000.0, 6.0, false }, 22050.0);
    CHECK (s.toneHz  < 22050.0 * 0.5);              // below Nyquist at the host's rate
    for (const R::Settings bad : { R::Settings { -20.0, -40.0, 1000.0, 6.0, false },   // end below start
                                   R::Settings { -30.0, -29.5, 1000.0, 6.0, false },   // under 1 dB
                                   R::Settings { std::nan (""), 0.0, 1000.0, 6.0, false } })
    {
        s = R::sanitize (bad, sr);
        CHECK (s.startDb == -60.0);
        CHECK (s.endDb   == 0.0);
    }
    s = R::sanitize ({ -60.0, 0.0, std::nan (""), HUGE_VAL, false }, sr);
    CHECK (s.toneHz  == 1000.0);
    CHECK (s.seconds == 6.0);
}

TEST_CASE ("Pre: a new ramp setting starts the ramp again from its start")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimLevelRamp;
    pre.setTestCommand (cmd);
    playRamp (pre, scope::LevelRamp::kSettleSeconds + 3.0);   // half way up: -30 dBFS
    cmd.rampStartDb = -90.0;
    pre.setTestCommand (cmd);
    const auto got = playRamp (pre, 0.1);
    CHECK (sineLevelDb (got, 0, 960) < -85.0);    // back at the (new) start
}

TEST_CASE ("Pre: level step — high then low across the 1 s cycle")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = 2;
    pre.setTestCommand (cmd);

    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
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

TEST_CASE ("Pre: the reserved stepped-sweep mode plays nothing")
{
    // 1.3.0's stepped THD sweep (StimThdSweep) is gone: the Distortion tab
    // plays the exponential sweep. A command still asking for it (an
    // old Post) must not make Pre play anything.
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimThdSweep;
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    for (int b = 0; b < 4; ++b)
    {
        pump (pre, buf);                 // silence in: silence out, as with no stimulus
        CHECK (buf.getMagnitude (0, 0, scopetest::kBlk) == 0.0f);
    }
}

//==============================================================================
// The exponential sine sweep.
namespace
{
scope::CmdBlock sweepCommand (uint32_t lengthIndex, double levelDb)
{
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode  = scope::StimSweep;
    cmd.sweepLength     = lengthIndex;
    cmd.testToneLevelDb = levelDb;
    return cmd;
}

// Plays `blocks` blocks of `blk`, checking every sample against the plan's
// sweep from cycle position `pos` (moved on) and each block's published
// position. Returns the samples that differed.
int playAndCompare (Pre& pre, const scope::sweep::Plan& plan, double amp, int& pos, int blocks, int blk)
{
    juce::AudioBuffer<float> buf (2, blk);
    int wrong = 0;
    for (int b = 0; b < blocks; ++b)
    {
        pump (pre, buf);
        if (pre.publishedPositionForTest() != (uint32_t) pos) ++wrong;
        for (int i = 0; i < blk; ++i, pos = (pos + 1) % plan.cycleSamples)
        {
            const float want = (float) (amp * scope::sweep::sample (plan, pos));
            wrong += (buf.getSample (0, i) != want) + (buf.getSample (1, i) != want);
        }
    }
    return wrong;
}
} // namespace

TEST_CASE ("Pre: the exponential sweep is the plan's sweep at the command's level, cycle after cycle")
{
    for (uint32_t len = 0; len < (uint32_t) scope::sweep::kNumLengths; ++len)
    {
        CAPTURE (len);
        Pre pre;
        preparePre (pre);
        pre.setTestCommand (sweepCommand (len, -12.0));
        const auto plan = scope::sweep::planFor (scopetest::kSR, scope::sweep::kLengths[len].seconds);
        constexpr int blk = 512;
        const int blocks = (int) (2.2 * plan.cycleSamples / blk);   // past two cycle ends
        int pos = 0;
        CHECK (playAndCompare (pre, plan, std::pow (10.0, -12.0 / 20.0), pos, blocks, blk) == 0);
    }
}

TEST_CASE ("Pre: a new sweep length starts a new cycle, and a stop parks it at the start")
{
    Pre pre;
    preparePre (pre);
    const double amp = std::pow (10.0, -6.0 / 20.0);
    const auto plan0 = scope::sweep::planFor (scopetest::kSR, scope::sweep::kLengths[0].seconds);
    const auto plan2 = scope::sweep::planFor (scopetest::kSR, scope::sweep::kLengths[2].seconds);
    juce::AudioBuffer<float> buf (2, 512);

    pre.setTestCommand (sweepCommand (0, -6.0));
    for (int b = 0; b < 30; ++b) pump (pre, buf);
    CHECK (pre.publishedPositionForTest() > 0u);

    // A new length: from the start of its own cycle.
    pre.setTestCommand (sweepCommand (2, -6.0));
    int pos = 0;
    CHECK (playAndCompare (pre, plan2, amp, pos, 10, 512) == 0);

    // Stopped for a block, then armed again at the same length: from the start.
    scope::CmdBlock stop {};
    pre.setTestCommand (stop);
    pump (pre, buf);
    pre.setTestCommand (sweepCommand (2, -6.0));
    pos = 0;
    CHECK (playAndCompare (pre, plan2, amp, pos, 10, 512) == 0);

    // A length change on its own starts over as well.
    pre.setTestCommand (sweepCommand (0, -6.0));
    pos = 0;
    CHECK (playAndCompare (pre, plan0, amp, pos, 10, 512) == 0);

    // A new level starts over too: one capture is one level.
    pre.setTestCommand (sweepCommand (0, -20.0));
    pos = 0;
    CHECK (playAndCompare (pre, plan0, std::pow (10.0, -20.0 / 20.0), pos, 10, 512) == 0);

    // A length index out of range plays the longest, and says so.
    Pre pre2;
    preparePre (pre2);
    pre2.setTestCommand (sweepCommand (99, -6.0));
    pos = 0;
    CHECK (playAndCompare (pre2, plan2, amp, pos, 4, 512) == 0);
    CHECK (pre2.publishedSweepLengthForTest() == (uint32_t) (scope::sweep::kNumLengths - 1));
}

TEST_CASE ("Pre: the test tone wins over the sweep")
{
    Pre pre;
    preparePre (pre);
    auto cmd = sweepCommand (0, -6.0);
    cmd.testToneActive = 1; cmd.testToneFrequency = 1000.0;
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    pump (pre, buf);
    // A 1 kHz tone: 200 crossings in 0.1 s; the sweep's first 0.1 s is near 10 Hz.
    CHECK (std::abs (zeroCrossings (buf) - 200) <= 2);
}

//==============================================================================
// Stereo routing of the stimuli.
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
                           { "step", 0, 0, 2 }, { "ess", 0, 0, scope::StimSweep } };
    for (const auto& m : modes)
    {
        Pre pre;
        preparePre (pre);
        scope::CmdBlock cmd {};
        cmd.testToneActive = m.tone; cmd.measureActive = m.measure; cmd.dynMeasureMode = m.dyn;
        cmd.stimRouting = routing;
        pre.setTestCommand (cmd);
        juce::AudioBuffer<float> buf (2, scopetest::kBlk);
        for (int i = 0; i < 6; ++i) pump (pre, buf);   // past the ramp's quiet start
        check (m.name, buf);
    }
}
} // namespace

TEST_CASE ("Pre: routing sends every stimulus in phase, to L, to R, or anti-phase")
{
    forEachStimulus (scope::StimInPhase, [] (const char* name, const juce::AudioBuffer<float>& b)
    {
        const auto s = stats (b);
        INFO (name);
        REQUIRE (s.ll > 0.0);
        CHECK (s.rr == doctest::Approx (s.ll));
        CHECK (s.lr == doctest::Approx (s.ll));          // L == R
    });
    forEachStimulus (scope::StimLeft, [] (const char* name, const juce::AudioBuffer<float>& b)
    {
        const auto s = stats (b);
        INFO (name);
        CHECK (s.ll > 0.0);
        CHECK (s.rr == 0.0);
    });
    forEachStimulus (scope::StimRight, [] (const char* name, const juce::AudioBuffer<float>& b)
    {
        const auto s = stats (b);
        INFO (name);
        CHECK (s.ll == 0.0);
        CHECK (s.rr > 0.0);
    });
    forEachStimulus (scope::StimSide, [] (const char* name, const juce::AudioBuffer<float>& b)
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
    forEachStimulus (scope::StimStereo, [] (const char* name, const juce::AudioBuffer<float>& b)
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
        scope::CmdBlock cmd {};
        cmd.testToneActive = 1; cmd.stimRouting = routing;
        pre.setTestCommand (cmd);
        juce::AudioBuffer<float> buf (1, scopetest::kBlk);
        pump (pre, buf);
        CHECK (peakAbs (buf) > 0.4f);
    }
}

// Post files each window by which way the level went, from where Pre says
// the ramp is: its position at the block's start, the cycle and the rise.
TEST_CASE ("Pre: the ramp publishes where it is")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimLevelRamp;
    cmd.rampSeconds = 2.0;
    cmd.rampBack = 1;
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    for (int b = 0; b < 25; ++b) pump (pre, buf);
    const uint32_t rise = (uint32_t) (2.0 * scopetest::kSR);
    CHECK (pre.publishedRampRiseForTest()  == rise);
    CHECK (pre.publishedRampCycleForTest() == 2 * rise);
    CHECK (pre.publishedPositionForTest()  == (uint32_t) (24 * scopetest::kBlk) % (2 * rise));

    cmd.dynMeasureMode = scope::StimOff;                 // not playing: nothing published
    pre.setTestCommand (cmd);
    pump (pre, buf);
    CHECK (pre.publishedRampCycleForTest() == 0u);
    CHECK (pre.publishedRampRiseForTest()  == 0u);
}

// The step is editable; its default is the step Pre has always played, sample
// for sample.
TEST_CASE ("Pre: the default step is today's, sample for sample")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimLevelStep;
    pre.setTestCommand (cmd);

    // Today's playLevelStep, as it was.
    const double sr = scopetest::kSR, phaseInc = (2.0 * juce::MathConstants<double>::pi * 1000.0) / sr;
    const double period = 1.0 * sr, half = period * 0.5;
    double phase = 0.0, pos = 0.0;
    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    int wrong = 0;
    for (int b = 0; b < 25; ++b)
    {
        pump (pre, buf);
        for (int i = 0; i < scopetest::kBlk; ++i)
        {
            phase += phaseInc;
            if (phase > juce::MathConstants<double>::twoPi) phase -= juce::MathConstants<double>::twoPi;
            const double levelDb = (pos < half) ? -10.0 : -40.0;
            const float  want = (float) (std::pow (10.0, levelDb / 20.0) * std::sin (phase));
            pos += 1.0;
            if (pos >= period) pos = 0.0;
            wrong += buf.getSample (0, i) != want ? 1 : 0;
        }
    }
    CHECK (wrong == 0);
    CHECK (pre.publishedStepCycleForTest() == (uint32_t) scopetest::kSR);
}

TEST_CASE ("Pre: a three-level step plays its levels, lengths and tone")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimLevelStep;
    cmd.stepLevelDb[0] = -50.0; cmd.stepSeconds[0] = 0.3;
    cmd.stepLevelDb[1] =  -6.0; cmd.stepSeconds[1] = 0.2;
    cmd.stepLevelDb[2] = -20.0; cmd.stepSeconds[2] = 0.5;
    cmd.stepToneHz = 500.0;
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> all (1, (int) scopetest::kSR), buf (1, scopetest::kBlk);
    for (int at = 0; at < (int) scopetest::kSR; at += scopetest::kBlk)
    {
        pump (pre, buf);
        all.copyFrom (0, at, buf, 0, 0, scopetest::kBlk);
    }
    const int ms = (int) (scopetest::kSR / 1000.0);
    CHECK (sineLevelDb (all,  50 * ms, 200 * ms) == doctest::Approx (-50.0).epsilon (0.01));
    CHECK (sineLevelDb (all, 320 * ms, 160 * ms) == doctest::Approx  (-6.0).epsilon (0.01));
    CHECK (sineLevelDb (all, 550 * ms, 400 * ms) == doctest::Approx (-20.0).epsilon (0.01));
    int crossings = 0;                                   // 500 Hz: 500 upward zero crossings in the second
    for (int i = 1; i < all.getNumSamples(); ++i) crossings += (all.getSample (0, i - 1) < 0.0f && all.getSample (0, i) >= 0.0f) ? 1 : 0;
    CHECK (std::abs (crossings - 500) <= 2);
    CHECK (pre.publishedStepCycleForTest() == (uint32_t) scopetest::kSR);
}

TEST_CASE ("Pre: the step is kept to what Pre can play")
{
    const double lv[3] = { 20.0, -300.0, std::nan ("") }, secs[3] = { 0.001, 99.0, -1.0 };
    const auto s = scope::StepShape::of (lv, secs, 30000.0, scopetest::kSR);
    CHECK (s.levelDb[0] == 0.0);
    CHECK (s.levelDb[1] == -100.0);
    CHECK (s.levelDb[2] == scope::StepShape {}.levelDb[2]);
    CHECK (s.seconds[0] == 0.05);
    CHECK (s.seconds[1] == 10.0);
    CHECK (s.seconds[2] == 0.0);
    CHECK (s.segments() == 2);
    CHECK (s.toneHz == 10000.0);
    const double secs3[3] = { 0.5, 0.5, 0.01 };
    CHECK (scope::StepShape::of (lv, secs3, 1000.0, scopetest::kSR).seconds[2] == 0.05);   // a third level, at least 50 ms
    const double nan3[3] = { std::nan (""), 0.5, 0.0 };
    CHECK (scope::StepShape::of (lv, nan3, std::nan (""), scopetest::kSR).seconds[0] == 0.5);
    CHECK (scope::StepShape::of (lv, nan3, std::nan (""), scopetest::kSR).toneHz == 1000.0);
    scope::StepShape two, hidden;                                   // a two-level step's third level isn't played
    hidden.levelDb[2] = 0.0;
    CHECK (two == hidden);
    hidden.seconds[2] = 0.5;
    CHECK (two != hidden);
}

TEST_CASE ("Pre: a new step starts its cycle again")
{
    Pre pre;
    preparePre (pre);
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimLevelStep;
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    for (int b = 0; b < 7; ++b) pump (pre, buf);          // 0.7 s: in the low part
    cmd.stepLevelDb[0] = -20.0;
    pre.setTestCommand (cmd);
    pump (pre, buf);
    CHECK (pre.publishedPositionForTest() == 0u);
    CHECK (sineLevelDb (buf, 0, scopetest::kBlk) == doctest::Approx (-20.0).epsilon (0.01));   // the new first level
}

// A lower sample rate shortens the cycle in samples: where Pre was may be
// past its end, so it starts the cycle again (not a sample of the unused
// third level, nor a position past the cycle).
// A higher rate would leave the ramp part way up a longer rise, with the
// plugin still releasing from where it was: it starts again in its hold.
TEST_CASE ("Pre: the ramp starts again in its hold when the rate rises")
{
    Pre pre;
    preparePre (pre);                                     // 48 kHz
    scope::CmdBlock cmd {};
    cmd.dynMeasureMode = scope::StimLevelRamp;
    pre.setTestCommand (cmd);
    playRamp (pre, scope::LevelRamp::kSettleSeconds + 5.7);   // near the top
    pre.setRateAndBufferSizeDetails (96000.0, scopetest::kBlk);
    pre.prepareToPlay (96000.0, scopetest::kBlk);
    juce::AudioBuffer<float> buf (1, scopetest::kBlk);
    pump (pre, buf);
    CHECK (pre.publishedPositionForTest() == (uint32_t) (6.0 * 96000.0));   // the hold's first sample
    CHECK (sineLevelDb (buf, 0, scopetest::kBlk) == doctest::Approx (-60.0).epsilon (0.01));
}

TEST_CASE ("Pre: the step and the ramp start again when the rate drops")
{
    for (const auto mode : { scope::StimLevelStep, scope::StimLevelRamp })
    {
        Pre pre;
        pre.setRateAndBufferSizeDetails (96000.0, scopetest::kBlk);
        pre.prepareToPlay (96000.0, scopetest::kBlk);
        scope::CmdBlock cmd {};
        cmd.dynMeasureMode = (uint32_t) mode;
        cmd.stepLevelDb[2] = 0.0;                         // unused (two levels)
        cmd.rampSeconds = 1.0;
        pre.setTestCommand (cmd);
        juce::AudioBuffer<float> buf (1, scopetest::kBlk);
        // Past the cycle at 48 kHz: 1 s for the step, the 1 s rise and the
        // hold for the ramp.
        const int past = (int) ((mode == scope::StimLevelRamp ? 1.0 + scope::LevelRamp::kSettleSeconds : 1.0) * 48000.0) + 4800;
        for (int b = 0; b * scopetest::kBlk < past; ++b) pump (pre, buf);
        preparePre (pre);                                 // 48 kHz
        pump (pre, buf);
        CAPTURE ((int) mode);
        // The step's start, or the ramp's: its hold, past the 1 s rise.
        CHECK (pre.publishedPositionForTest() == (mode == scope::StimLevelRamp ? 48000u : 0u));
    }
}
