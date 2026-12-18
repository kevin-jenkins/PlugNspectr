// LagTracker (#154): the delay estimate runs on the tracker's own worker,
// never on the thread calling update() (the editor's tick, on the message
// thread), and an answer for audio from before the tracking started over is
// dropped.

#include "doctest.h"
#include "helpers.h"
#include "programme.h"
#include "PnsLagTracker.h"

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

namespace
{
constexpr double kSr = 48000.0;

struct Feed
{
    std::atomic<bool> hold { false };   // first: outlives the tracker, whose worker reads it
    pns::LagTracker t;
    std::vector<float> pre, post;
    uint64_t pos = 0;

    Feed (int lag, double seconds = 30.0)
    {
        pre = pnst::programme ((int) (seconds * kSr), 154, kSr);
        post.assign (pre.size(), 0.0f);
        for (size_t i = (size_t) lag; i < pre.size(); ++i) post[i] = 0.5f * pre[i - (size_t) lag];
        t.setEstimateHookForTest ([this] { while (hold.load()) std::this_thread::sleep_for (std::chrono::milliseconds (1)); });
    }
    ~Feed() { hold = false; }
    // One editor tick's capture (1/60 s), as PostTabs hands it over.
    void tick (double sr = kSr)
    {
        const int n = (int) (kSr / 60.0);
        const size_t at = (size_t) (pos % (uint64_t) (pre.size() - (size_t) n));
        pos += (uint64_t) n;
        t.update (pre.data() + at, post.data() + at, n, sr, pos);
    }
    // Ticks until an estimate has been handed to the worker.
    void tickUntilRunning (double sr = kSr)
    {
        for (int i = 0; i < 60 * 20 && ! t.estimateRunningForTest(); ++i) tick (sr);
        REQUIRE (t.estimateRunningForTest());
    }
    // Waits (bounded) for the worker to have run `n` estimates in all.
    void waitForEstimates (int n)
    {
        for (int i = 0; i < 20000 && t.estimatesForTest() < n; ++i)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
        REQUIRE (t.estimatesForTest() >= n);
    }
    // Ticks, letting each estimate finish, until the lag locks.
    void lockOn()
    {
        for (int i = 0; i < 60 * 20 && ! t.locked(); ++i)
        {
            tick();
            if (t.estimateRunningForTest()) waitForEstimates (t.estimatesForTest() + 1);
        }
        REQUIRE (t.locked());
    }
};
} // namespace

TEST_CASE ("Delay estimate (#154): update hands the estimate to a worker and returns; the answer is applied on a later tick")
{
    Feed f (300);
    f.hold = true;   // the worker stays inside its estimate
    f.tickUntilRunning();
    // A second of ticks while the estimate runs: every one returns, none
    // runs an estimate of its own or queues a second.
    for (int i = 0; i < 60; ++i) f.tick();
    CHECK (f.t.estimatesForTest() == 0);
    CHECK_FALSE (f.t.locked());

    f.hold = false;
    f.waitForEstimates (1);
    CHECK (f.t.estimatesForTest() == 1);
    f.tick();
    CHECK (f.t.locked());
    CHECK (f.t.lagSamples() == 300);
}

TEST_CASE ("Delay estimate (#154): the answer is the same as when the estimate ran inline")
{
    // Waiting for each estimate makes the timing the old inline one; the
    // estimate itself is the same function on the same window.
    for (const int lag : { 0, 128, 300, 4800 })
    {
        CAPTURE (lag);
        Feed f (lag);
        f.t.setWaitForEstimateForTest (true);
        int ticks = 0;
        while (! f.t.locked() && ticks < 60 * 20) { f.tick(); ++ticks; }
        REQUIRE (f.t.locked());
        CHECK (f.t.lagSamples() == lag);
    }
}

TEST_CASE ("Delay estimate (#154): an answer for audio from before a reconfirm is dropped")
{
    Feed f (300);
    f.lockOn();
    REQUIRE (f.t.lagSamples() == 300);

    f.hold = true;
    f.tickUntilRunning();
    const int before = f.t.estimatesForTest();
    f.t.reconfirm();          // a new window: that estimate heard the old one's audio
    f.hold = false;
    f.waitForEstimates (before + 1);
    f.tick();
    CHECK_FALSE (f.t.locked());     // not confirmed by audio from before
    CHECK (f.t.aligning());         // the kept lag still lines Pre up meanwhile
    CHECK (f.t.lagSamples() == 300);
}

TEST_CASE ("Delay estimate (#154): an answer for the old sample rate is dropped")
{
    Feed f (300);
    f.lockOn();

    f.hold = true;
    f.tickUntilRunning();
    const int before = f.t.estimatesForTest();
    f.tick (96000.0);         // the host changed rate: the tracking starts over
    f.hold = false;
    f.waitForEstimates (before + 1);
    f.tick (96000.0);
    CHECK_FALSE (f.t.locked());
    CHECK_FALSE (f.t.aligning());
}

TEST_CASE ("Delay estimate (#154): a first estimate still out when the window closes doesn't lock the reopened one")
{
    // Nothing kept yet: the answer from the old window's audio would lock
    // the new one, Null Listen and all, with no fresh measurement.
    Feed f (300);
    f.hold = true;
    f.tickUntilRunning();
    REQUIRE_FALSE (f.t.locked());
    const int before = f.t.estimatesForTest();
    f.t.reconfirm();          // the window closed and a new one opened
    f.hold = false;
    f.waitForEstimates (before + 1);
    f.tick();
    CHECK_FALSE (f.t.locked());
}

TEST_CASE ("Delay estimate (#154): an answer for the old rate that finished before the rate change is dropped too")
{
    Feed f (300);
    f.hold = true;
    f.tickUntilRunning();
    const int before = f.t.estimatesForTest();
    f.hold = false;
    f.waitForEstimates (before + 1);   // finished, not yet taken
    f.tick (96000.0);
    CHECK_FALSE (f.t.locked());
    CHECK (f.t.lagSamples() == 0);     // never applied
}

// kevin-jenkins/biltroy-bench-backlog#169: the Attack/Release step through a
// compressor that adds no delay read 22 samples at 44.1 kHz, half a cycle of
// its 1 kHz tone. While the step plays, the tracker finds the delay from
// its edges.
namespace
{
// Ticks a step through a compressor at `lag` into t for `seconds`.
void feedStep (pns::LagTracker& t, int lag, double sr, double seconds)
{
    const auto pre = pnst::levelStep ((int) (seconds * sr), sr);
    const auto comp = pnst::compressAt (pre, sr);
    std::vector<float> post (pre.size(), 0.0f);
    for (size_t i = (size_t) lag; i < pre.size(); ++i) post[i] = comp[i - (size_t) lag];
    const int n = (int) (sr / 60.0);
    for (size_t at = 0; at + (size_t) n <= pre.size(); at += (size_t) n)
        t.update (pre.data() + at, post.data() + at, n, sr, (uint64_t) (at + (size_t) n));
}
} // namespace

TEST_CASE ("LagTracker: while the Attack/Release step plays, the delay is the plugin's, not half a cycle (#169)")
{
    for (int lag : { 0, 64 })
    {
        CAPTURE (lag);
        pns::LagTracker t;
        t.setWaitForEstimateForTest (true);
        t.setStepTone (1000.0);
        feedStep (t, lag, 44100.0, 20.0);
        CHECK (t.locked());
        CHECK (t.lagSamples() == lag);
    }
    // Without being told, the tracker lands half a cycle out: the test is not vacuous.
    pns::LagTracker blind;
    blind.setWaitForEstimateForTest (true);
    feedStep (blind, 0, 44100.0, 20.0);
    CHECK (blind.lagSamples() != 0);
}

TEST_CASE ("LagTracker: the step starting drops what was heard before it (#169)")
{
    Feed f (0, 10.0);
    f.t.setWaitForEstimateForTest (true);
    f.lockOn();
    const int before = f.t.estimatesForTest();
    f.t.setStepTone (1000.0);
    // No estimate until a whole window of audio from after the switch.
    const int need = pns::analysis::requiredLagSamples (kSr);
    const int ticks = need / (int) (kSr / 60.0) - 1;
    for (int i = 0; i < ticks; ++i) f.tick();
    CHECK (f.t.estimatesForTest() == before);
    CHECK (f.t.lagSamples() == 0);   // kept meanwhile
}

TEST_CASE ("LagTracker: a step it can't read keeps the delay music gave it (#169)")
{
    // A low tone through a compressor: once, this locked about 250 ms out
    // over the right lag.
    Feed f (64, 10.0);
    f.t.setWaitForEstimateForTest (true);
    f.lockOn();
    REQUIRE (f.t.lagSamples() == 64);
    f.t.setStepTone (100.0);
    const auto pre = pnst::levelSteps ((int) (15.0 * kSr), kSr, { -10.0, -40.0 }, 0.5, 100.0);
    const auto comp = pnst::compressAt (pre, kSr);
    std::vector<float> post (pre.size(), 0.0f);
    for (size_t i = 64; i < pre.size(); ++i) post[i] = comp[i - 64];
    const int n = (int) (kSr / 60.0);
    for (size_t at = 0; at + (size_t) n <= pre.size(); at += (size_t) n)
    {
        f.pos += (uint64_t) n;
        f.t.update (pre.data() + at, post.data() + at, n, kSr, f.pos);
    }
    CHECK (f.t.lagSamples() == 64);
}
