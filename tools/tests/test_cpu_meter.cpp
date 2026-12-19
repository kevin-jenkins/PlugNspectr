// The plugin's processing cost: when a block can be read as the plugin's time,
// and what the meter makes of a run of them. The clock, the threads and the
// host's cycles are the test's own.

#include "doctest.h"
#include "helpers.h"
#include "Post/CpuMeter.h"
#include "Transport/SharedMemoryBlock.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

using namespace scope::cpu;

namespace
{
constexpr double kTicksPerSecond = 1.0e6;   // a microsecond clock
constexpr int    kBlk = 480;
constexpr int64_t kBudgetTicks = 10000;   // kBlk at kSR: a 10 ms budget, in microsecond ticks

const ThreadKey kAudio  { 7, 100 };
const ThreadKey kWorker { 7, 101 };
const ThreadKey kOtherProcess { 8, 100 };   // the same thread id, in another process

const Cycle kCycle { 5000, 0 };             // a host time, no position (stopped)

PreEnd preEnd (uint32_t count, int64_t ticks, ThreadKey t = kAudio, Cycle c = kCycle)
{
    return { count, { ticks, t }, c };
}

PostStart postStart (int64_t ticks, ThreadKey t = kAudio, Cycle c = kCycle)
{
    return { { ticks, t }, c, kBlk, scopetest::kSR, kTicksPerSecond };
}

enum class Run { BackToBack, OtherThread, OtherProcess, OtherTrack, OutOfOrder, Unchecked, FrozenTime, NanRate };

// A host running Pre, the plugin and Post on one thread, each cycle with its
// own host time; block() is one cycle whose plugin takes `gap` ticks, or one
// that can't be read that way.
struct Host
{
    Meter& m;
    uint32_t count = 0;
    int64_t  now = 1000000;
    void block (int64_t gap, Run run = Run::BackToBack)
    {
        ++count;
        const int64_t end = now;
        now += gap;
        const Cycle c { run == Run::FrozenTime ? 42u : (uint64_t) count * 7 + 1, 0 };
        const Cycle post = run == Run::OutOfOrder ? Cycle { c.hostTimeNs + 1, 0 } : run == Run::Unchecked ? Cycle {} : c;
        const ThreadKey pre = run == Run::OtherThread ? kWorker : run == Run::OtherProcess ? kOtherProcess : kAudio;
        auto p = preEnd (count, end, pre, c);
        auto q = postStart (now, kAudio, post);
        if (run == Run::OtherTrack) { p.track = trackKey ("Vocal"); q.track = trackKey ("Drums"); }
        if (run == Run::NanRate) q.sampleRate = std::numeric_limits<double>::quiet_NaN();
        m.onPostBlock (p, q);
        now += kBudgetTicks - gap;   // the rest of the callback period
    }
    void blocks (int n, int64_t gap, Run run = Run::BackToBack) { for (int k = 0; k < n; ++k) block (gap, run); }
};
} // namespace

TEST_CASE ("CPU timing: the same thread, Pre once, the same cycle: the gap is the plugin's share")
{
    const auto j = judge (preEnd (2, 5000), 1, postStart (7500));
    CHECK (j.verdict == Verdict::Measured);
    CHECK (j.share == doctest::Approx (0.25));   // 2500 of 10000 ticks
}

TEST_CASE ("CPU timing: Pre on another thread or in another process is not back to back")
{
    CHECK (judge (preEnd (2, 5000, kWorker), 1, postStart (7500)).verdict == Verdict::OtherThread);
    CHECK (judge (preEnd (2, 5000, kOtherProcess), 1, postStart (7500)).verdict == Verdict::OtherProcess);
    // ...even for the first block seen.
    CHECK (judge (preEnd (9, 5000, kWorker), 0, postStart (7500)).verdict == Verdict::OtherThread);
}

TEST_CASE ("CPU timing: anything but one Pre, plugin and Post in one cycle is no measurement")
{
    // Pre ran twice since Post's last block.
    CHECK (judge (preEnd (3, 5000), 1, postStart (7500)).verdict == Verdict::NotBackToBack);
    // Another host cycle (Post before Pre, reading the previous cycle's end).
    CHECK (judge (preEnd (2, 5000, kAudio, { 5000, 0 }), 1, postStart (7500, kAudio, { 5100, 0 })).verdict == Verdict::NotBackToBack);
    // Pre's end after Post's start.
    CHECK (judge (preEnd (2, 8000), 1, postStart (7500)).verdict == Verdict::NotBackToBack);
    // A gap of more than kMaxShare budgets.
    CHECK (judge (preEnd (2, 0), 1, postStart ((int64_t) (kMaxShare * kBudgetTicks) + 1)).verdict == Verdict::NotBackToBack);
    // ...but exactly kMaxShare is still one callback's.
    CHECK (judge (preEnd (2, 0), 1, postStart ((int64_t) (kMaxShare * kBudgetTicks))).verdict == Verdict::Measured);
}

TEST_CASE ("CPU timing: a cycle is told by the host's time and the timeline, and never guessed")
{
    // Every witness both sides have agrees.
    CHECK (matchCycles ({ 900, 48001 }, { 900, 48001 }) == CycleMatch::Same);
    CHECK (matchCycles ({ 900, 0 }, { 900, 0 }) == CycleMatch::Same);              // stopped: the host's time
    CHECK (matchCycles ({ 0, 48001 }, { 0, 48001 }) == CycleMatch::Same);          // no host time: the timeline
    CHECK (matchCycles ({ 900, 48001 }, { 900, 0 }) == CycleMatch::Same);          // one side has only the time
    // Every shared witness disagrees: another cycle.
    CHECK (matchCycles ({ 900, 48001 }, { 901, 48513 }) == CycleMatch::Different);
    CHECK (matchCycles ({ 900, 0 }, { 901, 48513 }) == CycleMatch::Different);
    CHECK (matchCycles ({ 0, 48001 }, { 0, 48513 }) == CycleMatch::Different);
    // One agrees, the other doesn't: a timeline shifted by a plugin's
    // latency, or a host time that changes per call. Can't be told.
    CHECK (matchCycles ({ 900, 48001 }, { 900, 48513 }) == CycleMatch::Unknown);
    CHECK (matchCycles ({ 900, 48001 }, { 901, 48001 }) == CycleMatch::Unknown);
    // No witness in common.
    CHECK (matchCycles ({}, {}) == CycleMatch::Unknown);
    CHECK (matchCycles ({ 900, 0 }, { 0, 48513 }) == CycleMatch::Unknown);

    // And judge() never measures a block it can't place.
    CHECK (judge (preEnd (2, 5000, kAudio, {}), 1, postStart (7500, kAudio, {})).verdict == Verdict::Unconfirmed);
}

TEST_CASE ("CPU timing: the witnesses come from what the host says, and only what it says")
{
    const auto playing = cycleFrom (true, true, 48000, true, 123456789);
    CHECK (playing.hostTimeNs == 123456789u);
    CHECK (playing.position == 48001u);                         // + 1, so the start of the timeline isn't "none"
    CHECK (cycleFrom (true, true, 0, false, 0).position == 1u);
    CHECK (cycleFrom (false, true, 48000, true, 5).position == 0u);   // stopped: no timeline witness
    CHECK (cycleFrom (true, false, 48000, true, 5).position == 0u);   // no position given
    CHECK (cycleFrom (true, true, -64, true, 5).position == 0u);      // pre-roll before zero
    CHECK (cycleFrom (true, true, 48000, false, 77).hostTimeNs == 0u);
}

TEST_CASE ("CPU timing: Pre and Post on tracks the host names differently are not one chain")
{
    auto pre = preEnd (2, 5000);
    auto post = postStart (7500);
    pre.track = trackKey ("Vocal");
    post.track = trackKey ("Vocal bus");
    CHECK (judge (pre, 1, post).verdict == Verdict::OtherTrack);
    post.track = trackKey ("Vocal");
    CHECK (judge (pre, 1, post).verdict == Verdict::Measured);
    post.track = trackKey ("");          // a host that names only one of them proves nothing
    CHECK (post.track == 0u);
    CHECK (judge (pre, 1, post).verdict == Verdict::Measured);
}
TEST_CASE ("CPU timing: nothing new from Pre, or nothing to measure against, is not judged")
{
    CHECK (judge (preEnd (0, 5000), 0, postStart (7500)).verdict == Verdict::Nothing);   // Pre never stamped
    CHECK (judge (preEnd (4, 5000), 4, postStart (7500)).verdict == Verdict::Nothing);   // no Pre block since the last
    auto noBlock = postStart (7500);
    noBlock.numSamples = 0;
    CHECK (judge (preEnd (2, 5000), 1, noBlock).verdict == Verdict::Nothing);
    noBlock = postStart (7500);
    noBlock.sampleRate = 0.0;
    CHECK (judge (preEnd (2, 5000), 1, noBlock).verdict == Verdict::Nothing);
    // The first Pre block seen: how many ran before it is unknown.
    CHECK (judge (preEnd (9, 5000), 0, postStart (7500)).verdict == Verdict::First);
}

TEST_CASE ("CPU timing: a rate that isn't a finite number is nothing to measure against, never a reading")
{
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    constexpr double inf = std::numeric_limits<double>::infinity();
    for (double rate : { nan, inf, -inf })
    {
        CAPTURE (rate);
        auto post = postStart (7500);
        post.sampleRate = rate;
        CHECK (judge (preEnd (2, 5000), 1, post).verdict == Verdict::Nothing);
        post = postStart (7500);
        post.ticksPerSecond = rate;
        CHECK (judge (preEnd (2, 5000), 1, post).verdict == Verdict::Nothing);
    }
}

TEST_CASE ("CPU meter: a block with a rate that isn't a number leaves the reading as it was")
{
    Meter m;
    Host h { m };
    h.blocks (40, 2500);
    const auto before = m.read();
    REQUIRE (before.state == Meter::State::Measuring);
    h.block (2500, Run::NanRate);
    const auto after = m.read();
    CHECK (after.typical == before.typical);
    CHECK (after.worst == before.worst);
    CHECK (after.peak == before.peak);
    CHECK (std::isfinite (after.typical));
}

TEST_CASE ("CPU meter: steady blocks read as typical, worst and peak")
{
    Meter m;
    Host h { m };
    h.blocks (Meter::kMinBlocks, 1000);
    // The first block only starts the count: one short of the minimum.
    CHECK (m.read().state == Meter::State::Waiting);
    h.block (1000);
    const auto r = m.read();
    CHECK (r.state == Meter::State::Measuring);
    CHECK (r.blocks == Meter::kMinBlocks);
    CHECK (r.typical == doctest::Approx (0.1));
    CHECK (r.worst   == doctest::Approx (0.1));
    CHECK (r.peak    == doctest::Approx (0.1));
}

TEST_CASE ("CPU meter: spikes reach worst and peak, not typical")
{
    Meter m;
    Host h { m };
    h.block (1000);   // the first, not measured
    // 200 blocks: one in fifty takes 80 % of the budget, one takes 150 %.
    for (int k = 0; k < 200; ++k)
        h.block (k == 100 ? 15000 : k % 50 == 7 ? 8000 : 1000);
    const auto r = m.read();
    REQUIRE (r.state == Meter::State::Measuring);
    CHECK (r.blocks == 200);
    CHECK (r.typical == doctest::Approx (0.1));
    CHECK (r.worst   == doctest::Approx (0.8));    // the 99th percentile of 200: among the 80 % spikes
    CHECK (r.peak    == doctest::Approx (1.5));
}

TEST_CASE ("CPU meter: the window rolls, the peak holds until Reset")
{
    Meter m;
    Host h { m };
    h.block (1000);
    h.block (9000);
    h.blocks (Meter::kWindow, 2000);
    auto r = m.read();
    CHECK (r.blocks == Meter::kWindow);
    CHECK (r.worst == doctest::Approx (0.2));   // the spike has rolled out
    CHECK (r.peak  == doctest::Approx (0.9));   // ...but is still the peak

    m.reset();
    CHECK (m.read().state == Meter::State::Waiting);   // until the audio thread has cleared it
    h.blocks (Meter::kMinBlocks, 3000);
    r = m.read();
    REQUIRE (r.state == Meter::State::Measuring);
    CHECK (r.blocks == Meter::kMinBlocks);
    CHECK (r.peak == doctest::Approx (0.3));
}

TEST_CASE ("CPU meter: one block on another thread means parallel, and drops what was measured")
{
    Meter m;
    Host h { m };
    h.blocks (100, 1000);
    REQUIRE (m.read().state == Meter::State::Measuring);
    // A pool that put Pre on another worker once: the earlier same-thread
    // blocks were chance, not order.
    h.block (1000, Run::OtherThread);
    auto r = m.read();
    CHECK (r.state == Meter::State::Parallel);
    CHECK (r.blocks == 0);
    // It stays so while that block is in the history...
    h.blocks (Meter::kHistory - 1, 1000);
    CHECK (m.read().state == Meter::State::Parallel);
    // ...and only once it has gone does a number show, from blocks measured since.
    h.block (3000);
    r = m.read();
    CHECK (r.state == Meter::State::Measuring);
    CHECK (r.blocks == Meter::kHistory);
    CHECK (r.peak == doctest::Approx (0.3));
}

TEST_CASE ("CPU meter: a host that runs the chain in parallel shows no number")
{
    Meter m;
    Host h { m };
    h.blocks (2 * Meter::kMinBlocks, 1000, Run::OtherThread);
    const auto r = m.read();
    CHECK (r.state == Meter::State::Parallel);
    CHECK (r.blocks == 0);
}

TEST_CASE ("CPU meter: Pre and Post in separate processes say so")
{
    Meter m;
    Host h { m };
    h.blocks (2 * Meter::kMinBlocks, 1000, Run::OtherProcess);
    CHECK (m.read().state == Meter::State::Separate);
    CHECK (m.read().blocks == 0);
}

TEST_CASE ("CPU meter: an odd block out of order is tolerated, more than one in eight is not")
{
    const int allowed = Meter::kHistory / Meter::kMaxMissedShare;   // 8 of 64
    {
        Meter m;
        Host h { m };
        h.block (1000);
        h.blocks (Meter::kHistory - allowed, 1000);
        h.blocks (allowed, 1000, Run::OutOfOrder);
        CHECK (m.read().state == Meter::State::Measuring);
    }
    {
        Meter m;
        Host h { m };
        h.block (1000);
        h.blocks (Meter::kHistory - allowed - 1, 1000);
        h.blocks (allowed + 1, 1000, Run::OutOfOrder);
        CHECK (m.read().state == Meter::State::Unconfirmed);   // not called parallel: only another thread says that
    }
}

TEST_CASE ("CPU meter: a host that gives nothing to tell its cycles by can't be measured")
{
    Meter m;
    Host h { m };
    h.blocks (2 * Meter::kMinBlocks, 1000, Run::Unchecked);
    const auto r = m.read();
    CHECK (r.state == Meter::State::Unconfirmed);
    CHECK (r.blocks == 0);
}

TEST_CASE ("CPU meter: a host time that doesn't move between Post's blocks isn't taken as the cycle's")
{
    // A frozen or coarse host clock would call every pair of blocks one
    // cycle, the previous cycle's Pre end too.
    Meter m;
    Host h { m };
    h.blocks (2 * Meter::kMinBlocks, 1000, Run::FrozenTime);
    const auto r = m.read();
    CHECK (r.state == Meter::State::Unconfirmed);
    CHECK (r.blocks == 0);
}

TEST_CASE ("CPU meter: Pre and Post on differently named tracks say so, and drop what was measured")
{
    Meter m;
    Host h { m };
    h.blocks (40, 1000);
    REQUIRE (m.read().state == Meter::State::Measuring);
    h.block (1000, Run::OtherTrack);
    CHECK (m.read().state == Meter::State::OtherTracks);
    CHECK (m.read().blocks == 0);
}

TEST_CASE ("CPU meter: a gap in Pre's blocks is no measurement, and the next back-to-back block is")
{
    Meter m;
    Host h { m };
    h.blocks (Meter::kMinBlocks + 1, 1000);
    // Pre runs twice before Post's next block (a skipped Post block).
    ++h.count;
    h.block (5000);
    auto r = m.read();
    CHECK (r.blocks == Meter::kMinBlocks);              // not counted
    CHECK (r.peak == doctest::Approx (0.1));
    h.block (2000);
    r = m.read();
    CHECK (r.blocks == Meter::kMinBlocks + 1);
    CHECK (r.peak == doctest::Approx (0.2));
}

TEST_CASE ("CPU meter: the judged count moves only while blocks arrive")
{
    Meter m;
    Host h { m };
    h.blocks (5, 1000);
    const auto before = m.read().judgedTotal;
    CHECK (before == 4u);   // the first starts the count
    // Pre stops: Post's blocks find nothing new.
    for (int k = 0; k < 10; ++k) m.onPostBlock (preEnd (h.count, 0), postStart (100));
    CHECK (m.read().judgedTotal == before);
}

TEST_CASE ("CPU timing: Pre's block end crosses the shared segment whole, and counts")
{
    auto hdr = std::make_unique<scope::SharedHeader>();
    scope::Transport pre, post;
    pre.openForTest (hdr.get());
    post.openForTest (hdr.get());   // the same memory: as two processes map it
    CHECK (post.readPreEnd().count == 0);

    pre.writePreEnd ({ 123456789012345, { 4242, 0xABCDEF0123ull } }, { 77, 99 }, 0x5151ull);
    auto e = post.readPreEnd();
    CHECK (e.count == 1);
    CHECK (e.end.ticks == 123456789012345);
    CHECK (e.end.thread.process == 4242u);
    CHECK (e.end.thread.thread == 0xABCDEF0123ull);
    CHECK (e.cycle.hostTimeNs == 77u);
    CHECK (e.cycle.position == 99u);
    CHECK (e.track == 0x5151ull);

    pre.writePreEnd ({ 5, kAudio }, {}, 0);
    CHECK (post.readPreEnd().count == 2);

    // Mid-write (an odd sequence) reads as nothing, and the next write closes it.
    hdr->preTiming.seq.store (5);
    CHECK (post.readPreEnd().count == 0);
    pre.writePreEnd ({ 6, kAudio }, {}, 0);
    e = post.readPreEnd();
    CHECK (e.count == 4);
    CHECK (e.end.ticks == 6);
}

TEST_CASE ("CPU meter: blocks measured while the order can't be confirmed never reach the reading")
{
    Meter m;
    Host h { m };
    h.blocks (64, 1000);
    REQUIRE (m.read().state == Meter::State::Measuring);
    // A run where half the blocks are out of order, and the other half read
    // long (the time between cycles, say).
    for (int k = 0; k < 20; ++k) { h.block (1000, Run::OutOfOrder); h.block (9000); }
    CHECK (m.read().state == Meter::State::Unconfirmed);
    // Once the history is clean again, only blocks measured since show.
    h.blocks (Meter::kHistory, 1000);
    const auto r = m.read();
    REQUIRE (r.state == Meter::State::Measuring);
    CHECK (r.peak  == doctest::Approx (0.1));
    CHECK (r.worst == doctest::Approx (0.1));
}
TEST_CASE ("CPU timing: one host time, and Post's timeline behind Pre's by less than a block, is one cycle")
{
    // A host that hands a later insert the time of the audio it receives
    // (Cubase): the host's time for the cycle pairs them, while Post is
    // behind by less than its block.
    CHECK (matchCycles ({ 900, 48001 }, { 900, 48001 - 67 }, kBlk) == CycleMatch::Same);
    CHECK (matchCycles ({ 900, 48001 }, { 900, 48001 - (kBlk - 1) }, kBlk) == CycleMatch::Same);
    // A block or more behind: as far as the previous cycle, so not told.
    CHECK (matchCycles ({ 900, 48001 }, { 900, 48001 - kBlk }, kBlk) == CycleMatch::Unknown);
    // Post ahead: could be roles the wrong way round with a host time read
    // per call. Not told.
    CHECK (matchCycles ({ 900, 48001 }, { 900, 48001 + 67 }, kBlk) == CycleMatch::Unknown);
    // No shared host time: the timeline alone can't pair a shifted cycle.
    CHECK (matchCycles ({ 0, 48001 }, { 0, 48001 - 67 }, kBlk) == CycleMatch::Different);
    CHECK (matchCycles ({ 900, 48001 }, { 901, 48001 - 67 }, kBlk) == CycleMatch::Different);

    // judge() pairs by Post's block size, and only in a host known to shift
    // later inserts back.
    CHECK (judge (preEnd (2, 5000, kAudio, { 900, 48001 }), 1, postStart (7500, kAudio, { 900, 48001 - 67 }), true).verdict == Verdict::Measured);
    CHECK (judge (preEnd (2, 5000, kAudio, { 900, 48001 }), 1, postStart (7500, kAudio, { 900, 48001 - kBlk }), true).verdict == Verdict::Unconfirmed);
    CHECK (judge (preEnd (2, 5000, kAudio, { 900, 48001 }), 1, postStart (7500, kAudio, { 900, 48001 - 67 })).verdict == Verdict::Unconfirmed);
}
TEST_CASE ("CPU timing: Post's audio arriving after Pre's pairs them by call order alone")
{
    // A timeline a block and more behind, a host time per insert: the
    // witnesses can't place the two in one cycle...
    auto post = postStart (7500, kAudio, { 901, 48001 - 4000 });
    CHECK (judge (preEnd (2, 5000, kAudio, { 900, 48001 }), 1, post, true).verdict == Verdict::NotBackToBack);
    CHECK (judge (preEnd (2, 5000, kAudio, { 900, 48001 }), 1, postStart (7500, kAudio, { 900, 48001 - 4000 }), true).verdict == Verdict::Unconfirmed);
    // ...but Post's audio arrives after Pre's: Post can't have run first.
    post.orderFromAudio = true;
    const auto j = judge (preEnd (2, 5000, kAudio, { 900, 48001 }), 1, post, true);
    CHECK (j.verdict == Verdict::Measured);
    CHECK (j.share == doctest::Approx (0.25));
    // Everything else still holds: another thread, Pre twice, a gap too long.
    CHECK (judge (preEnd (2, 5000, kWorker), 1, post).verdict == Verdict::OtherThread);
    CHECK (judge (preEnd (3, 5000), 1, post).verdict == Verdict::NotBackToBack);
    auto late = post;
    late.start.ticks = (int64_t) (kMaxShare * kBudgetTicks) + 5001;
    CHECK (judge (preEnd (2, 5000), 1, late).verdict == Verdict::NotBackToBack);
}
