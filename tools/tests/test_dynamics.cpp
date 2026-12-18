// Dynamics transfer curve: feed a known static compressor (threshold -20, 2:1)
// at swept input levels and assert the measured output level per input bin.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "Pre/LevelRamp.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

using P = PostProcessor;

TEST_CASE ("Dynamics: 2:1 compressor (T=-20) transfer points")
{
    constexpr int blk = scopetest::kBlk;
    const double  PI  = 3.14159265358979323846;
    auto compOut = [] (double L) { return L <= -20.0 ? L : -20.0 + (L + 20.0) / 2.0; };

    P proc;
    proc.prepareToPlay (scopetest::kSR, blk);
    proc.resetDynamics();

    std::vector<float> pre ((size_t) blk), post ((size_t) blk);
    double phase = 0.0;
    const double pinc = 2.0 * PI * 1000.0 / scopetest::kSR;

    for (int step = 0; step < 2400; ++step)
    {
        const double L = -55.0 + (step % 520) * 0.1;     // sweep -55..-3 dB, repeating
        if (L > -2.0) continue;
        const double amp  = std::pow (10.0, L / 20.0) * std::sqrt (2.0);  // sine peak for RMS=L
        const double gain = std::pow (10.0, (compOut (L) - L) / 20.0);
        for (int i = 0; i < blk; ++i)
        {
            phase += pinc; if (phase > 2.0 * PI) phase -= 2.0 * PI;
            const float s = (float) (amp * std::sin (phase));
            pre[(size_t) i]  = s;
            post[(size_t) i] = (float) (s * gain);
        }
        proc.injectDynamicsBlock (pre.data(), post.data(), blk);
    }

    P::DynResult d;
    proc.getDynamics (d);
    auto at = [&] (double L)
    {
        const int b = (int) std::lround ((L - P::kDynMinDb) / P::kDynBinW);
        REQUIRE (b >= 0);
        REQUIRE (b < P::kDynBins);
        REQUIRE (d.valid[(size_t) b]);
        return d.outDb[(size_t) b];
    };

    INFO ("out@-40=" << at (-40) << " out@-20=" << at (-20)
                     << " out@-10=" << at (-10) << " out@-4=" << at (-4));
    CHECK (std::abs (at (-40) - (-40.0f)) < 0.7f);   // below knee → 1:1
    CHECK (std::abs (at (-20) - (-20.0f)) < 0.7f);   // at knee
    CHECK (std::abs (at (-10) - (-15.0f)) < 0.7f);   // 10 dB over → 5 dB out → -15
    CHECK (std::abs (at (-4)  - (-12.0f)) < 0.7f);   // 16 dB over → 8 dB out → -12
}

// The ramp can reach -100 dBFS and come back down. Post keeps the rising and
// falling halves apart, so a gate or expander with hysteresis shows both of its
// thresholds.
namespace
{
// A tone ramping between lowDb and highDb (RMS), `seconds` each way, `cycles`
// times, through `plugin` (input level dB, sample -> output sample), into
// Post as Pre's ramp, with its position. Back down after each rise when
// `back` (asked of Post first), else jump back to lowDb and stay there for
// `holdSeconds`. The first sample is `startPos` into the cycle; Pre reports
// `id` as the stimulus id it plays (kAskedId: the one Post asked for).
constexpr uint32_t kAskedId = 0xffffffffu;

template <typename Plugin>
void rampThrough (P& proc, double lowDb, double highDb, double seconds, int cycles, bool back, Plugin&& plugin,
                  int startPos = 0, uint32_t id = kAskedId, double holdSeconds = 0.0)
{
    const double PI = 3.14159265358979323846;
    const int half = (int) (seconds * scopetest::kSR);
    const int cycle = back ? 2 * half : half + (int) (holdSeconds * scopetest::kSR);
    if (back)
    {
        scope::CmdBlock c {};
        c.rampBack = 1;
        proc.setRamp (c);
    }
    if (id == kAskedId) id = proc.askedStimulusIdForTest();
    proc.setTestPreActive (true);
    proc.setAlignLag (0);
    juce::AudioBuffer<float> pre (1, scopetest::kBlk), post (1, scopetest::kBlk);
    double phase = 0.0;
    const double inc = 2.0 * PI * 1000.0 / scopetest::kSR;
    int k = 0;
    P::PreStimulus stim;
    stim.mode = scope::StimLevelRamp;
    stim.cycleLength = (uint32_t) cycle;
    stim.riseLength  = (uint32_t) half;
    stim.stimulusId  = id;
    for (int64_t i = 0; i < (int64_t) cycle * cycles; ++i)
    {
        const int pos = (int) ((i + startPos) % cycle);
        if (k == 0) stim.position = (uint32_t) pos;
        const double t = pos < half ? (double) pos / half : back ? 1.0 - (double) (pos - half) / half : 0.0;
        const double L = lowDb + (highDb - lowDb) * t;
        phase += inc; if (phase > 2.0 * PI) phase -= 2.0 * PI;
        const float s = (float) (std::pow (10.0, L / 20.0) * std::sqrt (2.0) * std::sin (phase));
        pre.setSample (0, k, s);
        post.setSample (0, k, plugin (L, s));
        if (++k == scopetest::kBlk) { proc.injectProgramBlock (pre, post, stim); k = 0; }
    }
}

int countBins (const P::TransferResult& r, P::TransferCurve c)
{
    int n = 0;
    for (int b = 0; b < P::kTransferBins; ++b) n += r.valid[c][(size_t) b] ? 1 : 0;
    return n;
}

// The highest input level a curve has a point for.
double topOf (const P::TransferResult& r, P::TransferCurve c)
{
    for (int b = P::kTransferBins - 1; b >= 0; --b)
        if (r.valid[c][(size_t) b]) return P::kTransferMinDb + b * P::kTransferBinW;
    return -1000.0;
}

// The output level at input level L on one curve (NaN if the bin is empty).
float outAt (const P::TransferResult& r, P::TransferCurve c, double L)
{
    const int b = (int) std::lround ((L - P::kTransferMinDb) / P::kTransferBinW);
    return r.valid[c][(size_t) b] ? r.outDb[c][(size_t) b] : std::nanf ("");
}

// Where a curve's gain crosses -20 dB, searching up from lowDb.
double opensAt (const P::TransferResult& r, P::TransferCurve c, double lowDb)
{
    for (double L = lowDb; L <= 0.0; L += P::kTransferBinW)
        if (outAt (r, c, L) - L > -20.0) return L;
    return 1.0;
}
} // namespace

TEST_CASE ("Compression: a gate with hysteresis shows two thresholds, down to -100 dBFS")
{
    // Opens above -40 dBFS, closes below -50; 40 dB down while closed.
    bool open = false;
    auto gate = [&] (double L, float s)
    {
        if (! open && L > -40.0) open = true;
        if (open && L < -50.0)   open = false;
        return open ? s : s * 0.01f;
    };
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    rampThrough (proc, -100.0, 0.0, 4.0, 3, true, gate);

    P::TransferResult r;
    proc.getTransfer (r);
    const double up = opensAt (r, P::Rising, -95.0), down = opensAt (r, P::Falling, -95.0);
    INFO ("opens at " << up << " dBFS rising, closes at " << down << " falling");
    CHECK (up   == doctest::Approx (-40.0).epsilon (0.03));
    CHECK (down == doctest::Approx (-50.0).epsilon (0.03));
    CHECK (outAt (r, P::Rising,  -45.0) == doctest::Approx (-85.0).epsilon (0.02));
    CHECK (outAt (r, P::Falling, -45.0) == doctest::Approx (-45.0).epsilon (0.02));
    // The whole range, to -100 dBFS.
    CHECK (outAt (r, P::Rising,  -95.0) == doctest::Approx (-135.0).epsilon (0.02));
    CHECK (outAt (r, P::Falling, -95.0) == doctest::Approx (-135.0).epsilon (0.02));
    // Both ways reach the top: the turn goes to neither.
    CHECK (topOf (r, P::Falling) == topOf (r, P::Rising));
}

TEST_CASE ("Compression: today's ramp, which only rises, leaves the falling curve empty")
{
    auto comp = [] (double L, float s)
    {
        const double out = L <= -20.0 ? L : -20.0 + (L + 20.0) / 2.0;
        return (float) (s * std::pow (10.0, (out - L) / 20.0));
    };
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    rampThrough (proc, -60.0, 0.0, 6.0, 3, false, comp);

    P::TransferResult r;
    proc.getTransfer (r);
    CHECK (countBins (r, P::Falling) == 0);
    CHECK (countBins (r, P::Rising) > 100);
    CHECK (outAt (r, P::Rising, -10.0) == doctest::Approx (-15.0).epsilon (0.02));
}

// Up only, a compressor is still releasing from the top when the ramp
// starts again at the bottom, and the rise read that as expansion at the
// low end. Pre now holds at the bottom first (kSettleSeconds), and
// Post leaves the hold out: the low end reads 1:1.
namespace
{
// -30 dBFS, 4:1, 10 ms attack, `releaseMs` release (scopetest::dynamicsAt, a
// sample at a time).
struct Releasing
{
    double a, r, env = 0.0, threshold = std::pow (10.0, -30.0 / 20.0);
    explicit Releasing (double releaseMs)
        : a (std::exp (-1.0 / (10.0e-3 * scopetest::kSR))), r (std::exp (-1.0 / (releaseMs * 1.0e-3 * scopetest::kSR))) {}
    float operator() (double, float s)
    {
        const double v = std::abs (s);
        env = v > env ? a * env + (1.0 - a) * v : r * env + (1.0 - r) * v;
        return env > threshold ? (float) (s * std::pow (env / threshold, 1.0 / 4.0 - 1.0)) : s;
    }
};

// How far the rising curve is from 1:1 at most, from -58 to -40 dBFS
// (under the threshold).
double worstLowEnd (const P::TransferResult& r)
{
    double worst = 0.0;
    for (double L = -58.0; L <= -40.0; L += P::kTransferBinW)
    {
        const float out = outAt (r, P::Rising, L);
        worst = std::max (worst, std::isfinite (out) ? std::abs (out - L) : 100.0);
    }
    return worst;
}
} // namespace

TEST_CASE ("Compression: up only, the hold at the bottom lets a release finish before the rise")
{
    for (const double releaseMs : { 100.0, 400.0 })
    {
        CAPTURE (releaseMs);
        auto withHold = std::make_unique<P>(), without = std::make_unique<P>();   // too big for two on the stack
        withHold->prepareToPlay (scopetest::kSR, scopetest::kBlk);
        without ->prepareToPlay (scopetest::kSR, scopetest::kBlk);
        rampThrough (*withHold, -60.0, 0.0, 6.0, 3, false, Releasing (releaseMs), 0, kAskedId,
                     scope::LevelRamp::kSettleSeconds);
        rampThrough (*without,  -60.0, 0.0, 6.0, 3, false, Releasing (releaseMs));
        P::TransferResult r, old;
        withHold->getTransfer (r);
        without ->getTransfer (old);
        CHECK (worstLowEnd (r) < 0.5);
        // The hold is on no curve: the bottom bin has the rise's windows only.
        CHECK (countBins (r, P::Falling) == 0);
        // Above the threshold, the release is long over: the hold changes nothing there.
        CHECK (outAt (r, P::Rising, -10.0) < -20.0);
        CHECK (std::abs (outAt (r, P::Rising, -10.0) - outAt (old, P::Rising, -10.0)) < 0.2);
        // Without the hold, the release reads as expansion down there.
        if (releaseMs > 100.0) CHECK (worstLowEnd (old) > 3.0);
    }
}

namespace
{
// Pre's own ramp (`settings`) for `seconds`, through `comp`, into Post with
// its positions, reported as played with the stimulus id Post asked for.
// Every `loseEvery`th of Pre's blocks (0: none) Post doesn't see: late,
// or lost between two of Post's reads.
void rampFromPre (P& proc, scope::LevelRamp& ramp, const scope::LevelRamp::Settings& settings, double seconds,
                  Releasing& comp, double& phase, int loseEvery = 0)
{
    juce::AudioBuffer<float> pre (1, scopetest::kBlk), post (1, scopetest::kBlk);
    const int blocks = (int) (seconds * scopetest::kSR) / scopetest::kBlk;
    for (int b = 0; b < blocks; ++b)
    {
        ramp.render (pre.getWritePointer (0), scopetest::kBlk, scopetest::kSR, phase, settings);
        for (int k = 0; k < scopetest::kBlk; ++k) post.setSample (0, k, comp (0.0, pre.getSample (0, k)));
        if (loseEvery > 0 && b % loseEvery == loseEvery - 1) { proc.injectPostOnlyBlockForTest (post); continue; }
        P::PreStimulus stim;
        stim.mode = scope::StimLevelRamp;
        stim.position = ramp.blockStart();
        stim.cycleLength = ramp.cycleLength();
        stim.riseLength  = ramp.riseLength();
        stim.stimulusId  = proc.askedStimulusIdForTest();
        proc.injectProgramBlock (pre, post, stim);
    }
}

// The rising curve's furthest from 1:1 under the threshold (-61 to -45 dB
// RMS; Pre's level is peak dBFS, 3 dB over it), and how many bins it has
// there. Empty bins count as nothing.
std::pair<double, int> lowEnd (const P::TransferResult& r)
{
    double worst = 0.0;
    int bins = 0;
    for (double L = -61.0; L <= -45.0; L += P::kTransferBinW)
    {
        const float out = outAt (r, P::Rising, L);
        if (! std::isfinite (out)) continue;
        worst = std::max (worst, (double) std::abs (out - L));
        ++bins;
    }
    return { worst, bins };
}

std::unique_ptr<P> postAsking (bool back)
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    proc->setTestPreActive (true);
    proc->setAlignLag (0);
    scope::CmdBlock c {};
    c.rampBack = back ? 1u : 0u;
    proc->setRamp (c);
    return proc;
}
} // namespace

// The compressor may come to the ramp from anything loud: the Tone tab,
// the step, the music, the top of the ramp before new settings. Pre's own
// ramp starts in its hold, so the first rise, which lands on empty curves,
// is settled too.
TEST_CASE ("Compression: up only, the first rise after the ramp starts is settled too")
{
    auto proc = postAsking (false);
    Releasing comp (400.0);
    comp.env = 1.0;                                      // deep in gain reduction
    scope::LevelRamp ramp;
    ramp.park();
    double phase = 0.0;
    const scope::LevelRamp::Settings up;                   // the default: up only, 6 s
    rampFromPre (*proc, ramp, up, scope::LevelRamp::kSettleSeconds + up.seconds + 0.2, comp, phase);
    P::TransferResult r;
    proc->getTransfer (r);
    CHECK (countBins (r, P::Rising) > 100);              // one whole rise
    const auto [worst, bins] = lowEnd (r);
    CHECK (bins > 25);
    CHECK (worst < 0.5);
}

// Up and down starts with its rise, so Post waits the settle time before
// it averages, whenever the ramp starts: the bottom of the first rise is
// left out, and the rest of the curve is the compressor's.
TEST_CASE ("Compression: up and down, the first rise after the ramp starts is settled too")
{
    CHECK (scope::kRampSettleSeconds == scope::LevelRamp::kSettleSeconds);
    auto proc = postAsking (true);
    Releasing comp (400.0);
    comp.env = 1.0;
    scope::LevelRamp ramp;
    ramp.park();
    double phase = 0.0;
    scope::LevelRamp::Settings upDown;
    upDown.back = true;
    rampFromPre (*proc, ramp, upDown, upDown.seconds + 0.2, comp, phase);   // the first rise
    P::TransferResult r;
    proc->getTransfer (r);
    // Its first two seconds (20 dB) are left out: the low end is empty.
    CHECK (countBins (r, P::Rising) > 60);
    CHECK (lowEnd (r).second == 0);
    rampFromPre (*proc, ramp, upDown, 2.0 * upDown.seconds, comp, phase);   // down, and up again: all of it
    proc->getTransfer (r);
    const auto [worst, bins] = lowEnd (r);
    CHECK (bins > 25);
    CHECK (worst < 0.5);

    // A new rate: Pre starts the ramp again, and Post waits again.
    proc->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    comp.env = 1.0;
    ramp.park();
    rampFromPre (*proc, ramp, upDown, upDown.seconds + 0.2, comp, phase);
    proc->getTransfer (r);
    CHECK (countBins (r, P::Rising) > 60);
    CHECK (lowEnd (r).second == 0);
}

// Post may not see the ramp start again: Pre deactivated and back, or
// re-inserted, while Post plays on; or Pre bypassed, the plugin fed the
// music meanwhile. A break in Pre's ramp, or a stretch of Post with no Pre,
// starts the wait again, in both ways the ramp goes.
TEST_CASE ("Compression: a break in Pre's ramp starts the wait again")
{
    for (const bool back : { true, false })
    {
        for (const bool gap : { false, true })
        {
            CAPTURE (back);
            CAPTURE (gap);
            auto proc = postAsking (back);
            Releasing comp (400.0);
            scope::LevelRamp ramp;
            ramp.park();
            double phase = 0.0;
            scope::LevelRamp::Settings s;
            s.back = back;
            const double cycle = back ? 2.0 * s.seconds : s.seconds + scope::LevelRamp::kSettleSeconds;
            rampFromPre (*proc, ramp, s, 2.0 * cycle + 1.5, comp, phase);  // settled, part way into a cycle
            proc->resetDynamics();                                         // emptied, as new settings would
            comp.env = 1.0;                                                // the plugin played something loud
            if (gap)
            {
                // Pre bypassed for one block (0.1 s here): no Pre, and its
                // ramp goes on where it stopped (part way up, for up only).
                juce::AudioBuffer<float> post (1, scopetest::kBlk);
                post.clear();
                proc->injectPostOnlyBlockForTest (post);
            }
            else
            {
                ramp.park();                                               // Pre started again, unseen
            }
            rampFromPre (*proc, ramp, s, s.seconds + 0.2, comp, phase);
            P::TransferResult r;
            proc->getTransfer (r);
            CHECK (lowEnd (r).first < 0.5);
        }
    }
}

// A late or lost Pre block now and then is no break: its windows are left
// out, and the curve goes on filling, without the settle time each time.
TEST_CASE ("Compression: a lost Pre block now and then doesn't start the wait again")
{
    auto proc = postAsking (true);
    Releasing comp (400.0);
    scope::LevelRamp ramp;
    ramp.park();
    double phase = 0.0;
    scope::LevelRamp::Settings upDown;
    upDown.back = true;
    rampFromPre (*proc, ramp, upDown, 2.0 * 12.0 + 1.0, comp, phase);   // settled, a second into a rise
    proc->resetDynamics();
    rampFromPre (*proc, ramp, upDown, 1.5, comp, phase, 4);            // one block in four lost
    P::TransferResult r;
    proc->getTransfer (r);
    CHECK (countBins (r, P::Rising) > 10);
    CHECK (lowEnd (r).first < 0.5);
}

// Pre's blocks bigger than Post's: Post analyses the start of each, and
// goes without Pre for the rest of it. That is Pre moving on as it should,
// no break; the curve goes on as it did.
TEST_CASE ("Compression: Pre's blocks bigger than Post's are no break")
{
    auto proc = postAsking (true);
    scope::LevelRamp ramp;
    ramp.park();
    double phase = 0.0;
    scope::LevelRamp::Settings upDown;
    upDown.back = true;
    constexpr int kPre = 4096, kPost = 256;
    juce::AudioBuffer<float> pre (1, kPre), post (1, kPost);
    for (int b = 0; b < (int) (3.0 * 2.0 * upDown.seconds * scopetest::kSR) / kPre; ++b)
    {
        ramp.render (pre.getWritePointer (0), kPre, scopetest::kSR, phase, upDown);
        P::PreStimulus stim;
        stim.mode = scope::StimLevelRamp;
        stim.position = ramp.blockStart();
        stim.cycleLength = ramp.cycleLength();
        stim.riseLength  = ramp.riseLength();
        stim.stimulusId  = proc->askedStimulusIdForTest();
        for (int at = 0; at < kPre; at += kPost)
        {
            post.copyFrom (0, 0, pre, 0, at, kPost);   // the plugin: unity
            if (at == 0) proc->injectPreBlockForTest (pre, post, stim);
            else         proc->injectPostOnlyBlockForTest (post);
        }
    }
    P::TransferResult r;
    proc->getTransfer (r);
    CHECK (countBins (r, P::AllWindows) > 0);
}

// New settings while a break's settle is under way don't cut it short,
// though Pre plays them without starting again (they play as before).
TEST_CASE ("Compression: new settings during a break's wait keep the settle time")
{
    auto proc = postAsking (false);
    Releasing comp (400.0);
    scope::LevelRamp ramp;
    ramp.park();
    double phase = 0.0;
    const scope::LevelRamp::Settings up;
    rampFromPre (*proc, ramp, up, 2.0 * 8.0 + 3.5, comp, phase);       // settled, 1.5 s into a rise
    comp.env = 1.0;                                                    // Pre bypassed: music played
    juce::AudioBuffer<float> post (1, scopetest::kBlk);
    post.clear();
    for (int b = 0; b < 5; ++b) proc->injectPostOnlyBlockForTest (post);
    rampFromPre (*proc, ramp, up, 0.1, comp, phase);                   // back: the wait starts
    scope::CmdBlock c {};
    c.rampEndDb = 5.0;                                                 // plays as 0 dBFS, as before
    proc->setRamp (c);                                                 // a new id, the curves emptied
    rampFromPre (*proc, ramp, up, 2.0, comp, phase);
    P::TransferResult r;
    proc->getTransfer (r);
    CHECK (lowEnd (r).first < 0.5);
}

// Post leaves out every window with any of the hold, whatever the plugin
// does there; a ramp asked to come back down has no hold, and its way down
// is the falling curve.
TEST_CASE ("Compression: the hold's windows are on no curve")
{
    // The plugin is 1:1 on the rise and 20 dB down in the hold.
    const double hold = scope::LevelRamp::kSettleSeconds;
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    int at = 0;
    const int rise = (int) (1.0 * scopetest::kSR);
    const int cycle = rise + (int) (hold * scopetest::kSR);
    rampThrough (proc, -60.0, -40.0, 1.0, 3, false,
                 [&] (double, float s) { return at++ % cycle >= rise ? s * 0.1f : s; },
                 0, kAskedId, hold);
    P::TransferResult r;
    proc.getTransfer (r);
    REQUIRE (countBins (r, P::Rising) > 0);
    CHECK (countBins (r, P::Falling) == 0);
    int off = 0;
    for (int b = 0; b < P::kTransferBins; ++b)
        if (r.valid[P::AllWindows][(size_t) b])
        {
            const double L = P::kTransferMinDb + b * P::kTransferBinW;
            off += std::abs (r.outDb[P::AllWindows][(size_t) b] - L) > 0.5 ? 1 : 0;
        }
    CHECK (off == 0);
}

TEST_CASE ("Compression: the curve Dynamics draws is the same as before, -60 to 0 dBFS")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    rampThrough (proc, -80.0, 0.0, 4.0, 2, true, [] (double, float s) { return s * 0.5f; });
    P::DynResult d;
    proc.getDynamics (d);
    P::TransferResult r;
    proc.getTransfer (r);
    CHECK (P::kDynMinDb == -60.0f);
    CHECK (P::kDynBins == 121);
    for (int b = 0; b < P::kDynBins; ++b)
    {
        const int t = b + (int) std::lround ((P::kDynMinDb - P::kTransferMinDb) / P::kTransferBinW);
        CHECK (d.valid[(size_t) b] == r.valid[P::AllWindows][(size_t) t]);
        if (d.valid[(size_t) b]) CHECK (d.outDb[(size_t) b] == r.outDb[P::AllWindows][(size_t) t]);
    }
}

// A ramp over a few dB, the way one zooms in on a gate's thresholds: the jump
// back is small, and a window may straddle it. Neither puts a point on the
// falling curve.
TEST_CASE ("Compression: a narrow ramp that only rises leaves the falling curve empty")
{
    for (const double seconds : { 1.0, 6.0 })
        for (const double span : { 2.0, 5.0, 10.0, 16.0 })
        {
            P proc;
            proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
            // 40 dB down above -50 dBFS: a window across the jump mixes
            // the two and lands well off the curve.
            rampThrough (proc, -50.0 - span / 2, -50.0 + span / 2, seconds, 4, false,
                         [] (double L, float s) { return L > -50.0 ? s * 0.01f : s; }, 777);
            P::TransferResult r;
            proc.getTransfer (r);
            INFO (seconds << " s, " << span << " dB");
            CHECK (countBins (r, P::Falling) == 0);
            CHECK (countBins (r, P::Rising) > 0);
            int off = 0;
            for (double L = -60.0; L <= -40.0; L += P::kTransferBinW)
                if (std::abs (L + 50.0) > 1.5 && std::isfinite (outAt (r, P::Rising, L)))
                    off += std::abs (outAt (r, P::Rising, L) - (L > -50.0 ? L - 40.0 : L)) > 1.0 ? 1 : 0;
            CHECK (off == 0);
        }
}

// Pre's blocks can go missing (late or dropped): the aligned Pre is then
// silence while Post still plays. Those windows are no point at all.
TEST_CASE ("Compression: windows with stale Pre are left out")
{
    scope::TransferEngine e;
    e.prepare (scopetest::kSR);
    const double PI = 3.14159265358979323846;
    const int half = (int) (6.0 * scopetest::kSR);
    std::vector<float> pre ((size_t) scopetest::kBlk), post ((size_t) scopetest::kBlk);
    double phase = 0.0;
    int block = 0;
    for (int64_t i = 0; i < (int64_t) half * 2; i += scopetest::kBlk, ++block)
    {
        const bool dropout = block % 50 == 25;
        for (int k = 0; k < scopetest::kBlk; ++k)
        {
            const double L = -60.0 + 60.0 * (double) ((i + k) % half) / half;
            phase += 2.0 * PI * 1000.0 / scopetest::kSR;
            const float s = (float) (std::pow (10.0, L / 20.0) * std::sqrt (2.0) * std::sin (phase));
            pre [(size_t) k] = dropout ? 0.0f : s;
            post[(size_t) k] = s * 0.5f;
        }
        e.push (pre.data(), post.data(), scopetest::kBlk, (uint32_t) (i % half), (uint32_t) half, (uint32_t) half, ! dropout);
    }
    scope::TransferEngine::Curves c;
    e.read (c);
    int bad = 0, n = 0;
    for (int b = 0; b < scope::TransferEngine::kBins; ++b)
        if (c.valid[scope::TransferEngine::AllWindows][(size_t) b])
        {
            ++n;
            const double in = scope::TransferEngine::kMinDb + b * scope::TransferEngine::kBinW;
            if (std::abs (c.outDb[scope::TransferEngine::AllWindows][(size_t) b] - (in - 6.02)) > 0.6) ++bad;
        }
    INFO (bad << " of " << n << " points off the 0.5x line");
    CHECK (n > 100);
    CHECK (bad == 0);
}

// New ramp settings: the curves empty, and blocks Pre still plays with the
// old ones (its echoed stimulus id) are not averaged.
TEST_CASE ("Compression: new ramp settings restart the curves, without the old ramp")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto half = [] (double, float s) { return s * 0.5f; };
    rampThrough (proc, -60.0, 0.0, 1.0, 2, false, half);
    P::TransferResult r;
    proc.getTransfer (r);
    REQUIRE (countBins (r, P::Rising) > 0);

    scope::CmdBlock c {};
    c.dynMeasureMode = scope::StimLevelRamp;
    c.rampStartDb = -90.0;
    proc.postCommand (c);
    proc.getTransfer (r);
    CHECK (countBins (r, P::AllWindows) == 0);

    rampThrough (proc, -60.0, 0.0, 1.0, 2, false, half, 0, 0);   // Pre hasn't taken it yet
    proc.getTransfer (r);
    CHECK (countBins (r, P::AllWindows) == 0);

    rampThrough (proc, -90.0, 0.0, 1.0, 2, false, half, 0, 1);   // now it has
    proc.getTransfer (r);
    CHECK (countBins (r, P::Rising) > 0);
    CHECK (topOf (r, P::Rising) > -10.0);
    bool low = false;                                           // the new ramp's own range
    for (double L = -90.0; L < -60.0; L += P::kTransferBinW) low |= std::isfinite (outAt (r, P::Rising, L));
    CHECK (low);

    proc.postCommand (c);                                       // the same settings again: no restart
    proc.getTransfer (r);
    CHECK (countBins (r, P::Rising) > 0);
}


// The alignment lag moving can step the ramp's position over its start
// without landing on it. The window across that is no one way.
TEST_CASE ("Compression: a break in the ramp's positions ends the part")
{
    const double PI = 3.14159265358979323846;
    const uint32_t cycle = 48000;
    scope::TransferEngine e;
    e.prepare (scopetest::kSR);
    std::vector<float> pre ((size_t) scopetest::kBlk), post ((size_t) scopetest::kBlk);
    double phase = 0.0;
    uint32_t pos = cycle - 10 - 9 * (uint32_t) scopetest::kBlk;   // a block ends 10 samples before the jump
    // Half a window of nothing first, so the window across the jump holds
    // more of the top than of the bottom: in at -44 dB, out well off the curve.
    std::vector<float> none (1024, 0.0f);
    e.push (none.data(), none.data(), (int) none.size(), 0, 0, 0, false);
    for (int block = 0; block < 60; ++block)
    {
        const uint32_t start = pos;
        for (int k = 0; k < scopetest::kBlk; ++k)
        {
            const double L = -58.0 + 16.0 * pos / cycle;
            phase += 2.0 * PI * 1000.0 / scopetest::kSR;
            const float s = (float) (std::pow (10.0, L / 20.0) * std::sqrt (2.0) * std::sin (phase));
            pre [(size_t) k] = s;
            post[(size_t) k] = L > -50.0 ? s * 0.01f : s;
            pos = (pos + 1) % cycle;
        }
        e.push (pre.data(), post.data(), scopetest::kBlk, start, cycle, cycle, true);
        // There, the lag moves by 15 samples: the next block starts past
        // the jump without landing on 0.
        if (pos == cycle - 10) pos = 5;
    }
    scope::TransferEngine::Curves c;
    e.read (c);
    int off = 0;
    for (int b = 0; b < scope::TransferEngine::kBins; ++b)
        if (c.valid[scope::TransferEngine::Rising][(size_t) b])
        {
            const double L = scope::TransferEngine::kMinDb + b * scope::TransferEngine::kBinW;
            if (std::abs (L + 50.0) > 1.5
                && std::abs (c.outDb[scope::TransferEngine::Rising][(size_t) b] - (L > -50.0 ? L - 40.0 : L)) > 1.0)
                ++off;
        }
    CHECK (off == 0);
}

// Armed again with a long plugin delay: for alignLag samples the aligned Pre
// is still what played before the ramp, with no position of its own.
TEST_CASE ("Compression: the audio before the ramp isn't on its curves")
{
    constexpr int kLag = 6000;   // room for whole windows of what played before
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    proc.setTestPreActive (true);
    proc.setAlignLag (kLag);
    std::vector<float> line ((size_t) kLag, 0.0f);   // the plugin: kLag of delay, then 0.5x
    size_t at = 0;
    auto plugin = [&] (float s) { const float out = line[at] * 0.5f; line[at] = s; at = (at + 1) % line.size(); return out; };

    juce::AudioBuffer<float> pre (1, scopetest::kBlk), post (1, scopetest::kBlk);
    juce::Random rng (7);
    P::PreStimulus off;                                     // programme: noise around -20 dB
    SUBCASE ("disarmed") {}
    SUBCASE ("the tone on, Compression still asked for") { off.mode = scope::StimLevelRamp; }   // no cycle
    for (int b = 0; b < 10; ++b)
    {
        for (int k = 0; k < scopetest::kBlk; ++k)
        {
            const float s = 0.1f * (rng.nextFloat() * 2.0f - 1.0f) * 1.7f;
            pre.setSample (0, k, s); post.setSample (0, k, plugin (s));
        }
        proc.injectProgramBlock (pre, post, off);
    }

    const double PI = 3.14159265358979323846;
    const int half = (int) (6.0 * scopetest::kSR);
    P::PreStimulus ramp;
    ramp.mode = scope::StimLevelRamp;
    ramp.cycleLength = (uint32_t) (2 * half);
    ramp.riseLength  = (uint32_t) half;
    double phase = 0.0;
    for (int b = 0; b < 10; ++b)                            // 1 s up, from -60 dB
    {
        ramp.position = (uint32_t) (b * scopetest::kBlk);
        for (int k = 0; k < scopetest::kBlk; ++k)
        {
            const double L = -60.0 + 60.0 * (double) (b * scopetest::kBlk + k) / half;
            phase += 2.0 * PI * 1000.0 / scopetest::kSR;
            const float s = (float) (std::pow (10.0, L / 20.0) * std::sqrt (2.0) * std::sin (phase));
            pre.setSample (0, k, s); post.setSample (0, k, plugin (s));
        }
        proc.injectProgramBlock (pre, post, ramp);
    }
    P::TransferResult r;
    proc.getTransfer (r);
    CHECK (countBins (r, P::Falling) == 0);                 // nothing has fallen yet
    CHECK (countBins (r, P::Rising) > 0);
    CHECK (topOf (r, P::Rising) < -40.0);                   // the noise (-20 dB) is not on it
}

// A runaway level from the plugin, finite but far past any real gain: its
// windows are no point, not a point 400 dB up for the average to take its time
// over.
TEST_CASE ("Compression: windows holding a runaway level are left out")
{
    // 1e6 in one sample leaves the window's level under +100 dBFS: the
    // sample, not the level, decides.
    for (float spike : { 1.0e20f, 1.0e6f })
    {
        CAPTURE (spike);
        scope::TransferEngine e;
        e.prepare (scopetest::kSR);
        const double PI = 3.14159265358979323846;
        const int half = (int) (6.0 * scopetest::kSR);
        std::vector<float> pre ((size_t) scopetest::kBlk), post ((size_t) scopetest::kBlk);
        double phase = 0.0;
        int block = 0;
        for (int64_t i = 0; i < (int64_t) half * 2; i += scopetest::kBlk, ++block)
        {
            for (int k = 0; k < scopetest::kBlk; ++k)
            {
                const double L = -60.0 + 60.0 * (double) ((i + k) % half) / half;
                phase += 2.0 * PI * 1000.0 / scopetest::kSR;
                const float s = (float) (std::pow (10.0, L / 20.0) * std::sqrt (2.0) * std::sin (phase));
                pre [(size_t) k] = s;
                post[(size_t) k] = s * 0.5f;
            }
            if (block % 50 == 25) post[7] = spike;
            e.push (pre.data(), post.data(), scopetest::kBlk, (uint32_t) (i % half), (uint32_t) half, (uint32_t) half, true);
        }
        scope::TransferEngine::Curves c;
        e.read (c);
        int bad = 0, n = 0;
        for (int b = 0; b < scope::TransferEngine::kBins; ++b)
            if (c.valid[scope::TransferEngine::AllWindows][(size_t) b])
            {
                ++n;
                const double in = scope::TransferEngine::kMinDb + b * scope::TransferEngine::kBinW;
                if (std::abs (c.outDb[scope::TransferEngine::AllWindows][(size_t) b] - (in - 6.02)) > 0.6) ++bad;
            }
        INFO (bad << " of " << n << " points off the 0.5x line");
        CHECK (n > 100);
        CHECK (bad == 0);
    }
}
