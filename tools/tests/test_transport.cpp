// Transport command + heartbeat coverage — the half of the IPC layer the
// seqlock test doesn't touch. The seqlock test exercises the audio path
// (writeBlock/readBlock); this covers the Post->Pre command channel and the
// Pre/Post liveness logic. All over heap memory via Transport::openForTest, so
// no named OS segment is opened.
#include <algorithm>
#include "doctest.h"
#include "helpers.h"
#include "Transport/SharedMemoryBlock.h"

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

TEST_CASE ("Transport: command round-trips intact")
{
    auto mem = std::make_unique<scope::SharedHeader>();   // heap — not OS shared memory
    scope::Transport tx;
    tx.openForTest (mem.get());

    scope::CmdBlock c;
    c.testToneActive    = 1u;
    c.testToneFrequency = 440.0;
    c.measureActive     = 0u;
    c.dynMeasureMode    = 3u;
    c.testToneLevelDb   = -12.5;
    c.sweepLength       = 2u;
    tx.writeCommand (c);

    scope::CmdBlock out;
    REQUIRE (tx.readCommand (out));
    CHECK (out.testToneActive    == 1u);
    CHECK (out.testToneFrequency == doctest::Approx (440.0));
    CHECK (out.measureActive     == 0u);
    CHECK (out.dynMeasureMode    == 3u);
    CHECK (out.testToneLevelDb   == doctest::Approx (-12.5));
    CHECK (out.sweepLength       == 2u);
}

TEST_CASE ("Transport: a block carries Pre's stimulus mode, cycle position and sweep length")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());
    std::vector<float> chan (64, 0.5f);
    const float* chans[1] = { chan.data() };
    tx.writeBlock (chans, 1, 64, scopetest::kSR, 12345u, scope::StimSweep, 2u);
    auto out = std::make_unique<scope::AudioPayload>();
    REQUIRE (tx.readBlock (*out));
    CHECK (out->dynEnvPos     == 12345u);
    CHECK (out->dynModeActive == (uint32_t) scope::StimSweep);
    CHECK (out->sweepLength   == 2u);
}

TEST_CASE ("Transport: concurrent command writer/reader never tears")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());

    std::atomic<bool> stop  { false };
    std::atomic<long> torn  { 0 };
    std::atomic<long> reads { 0 };

    // Every command stamps the SAME counter v into both double fields, so a
    // torn read (one field from write N, the other from write N+1) shows up as
    // testToneFrequency != testToneLevelDb.
    std::thread writer ([&]
    {
        for (uint32_t v = 1; ! stop.load (std::memory_order_relaxed); ++v)
        {
            scope::CmdBlock c;
            c.testToneActive    = v & 1u;
            c.testToneFrequency = (double) v;
            c.measureActive     = v & 1u;
            c.dynMeasureMode    = v & 3u;
            c.testToneLevelDb   = (double) v;
            tx.writeCommand (c);
        }
    });

    scope::CmdBlock out;
    for (int i = 0; i < 300000; ++i)
    {
        if (! tx.readCommand (out)) continue;
        reads.fetch_add (1, std::memory_order_relaxed);
        if (out.testToneFrequency != out.testToneLevelDb)
            torn.fetch_add (1, std::memory_order_relaxed);   // fields from different writes
    }

    stop.store (true, std::memory_order_relaxed);
    writer.join();

    INFO ("reads=" << reads.load() << " torn=" << torn.load());
    CHECK (reads.load() > 0);
    CHECK (torn.load()  == 0);
}

TEST_CASE ("Transport: heartbeats drive Pre/Post liveness independently")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());
    uint32_t now = 100000u;   // the test's clock, which no stall moves
    tx.setClockForTest (&now);

    // Fresh segment: heartbeats are 0, i.e. "ages ago" — neither side is alive.
    CHECK_FALSE (tx.isPreAlive  (500));
    CHECK_FALSE (tx.isPostAlive (500));

    // A Pre heartbeat marks Pre alive without affecting Post.
    tx.preHeartbeat();
    CHECK       (tx.isPreAlive  (500));
    CHECK_FALSE (tx.isPostAlive (500));

    // ...and a Post heartbeat marks Post alive.
    tx.postHeartbeat();
    CHECK (tx.isPostAlive (500));

    // The timeout window is real: an aged heartbeat falls outside a tight window
    // but stays inside a generous one.
    now += 30u;
    CHECK_FALSE (tx.isPreAlive (30));    // 30 ms old, 30 ms window -> stale
    CHECK       (tx.isPreAlive (31));    // just inside 31 ms
}

TEST_CASE ("Transport: block sequence tells a new block from a repeated one")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());

    std::vector<float> chan (300, 0.25f);
    const float* chans[1] = { chan.data() };
    auto out = std::make_unique<scope::AudioPayload>();

    tx.writeBlock (chans, 1, 300, scopetest::kSR, 0u, 0u);
    uint32_t s1 = 0, s2 = 0, s3 = 0;
    REQUIRE (tx.readBlock (*out, &s1));
    CHECK (out->numSamples == 300);
    CHECK (out->preData[0][299] == doctest::Approx (0.25f));

    // Nothing written since: the same block, so the same sequence.
    REQUIRE (tx.readBlock (*out, &s2));
    CHECK (s2 == s1);

    tx.writeBlock (chans, 1, 300, scopetest::kSR, 0u, 0u);
    REQUIRE (tx.readBlock (*out, &s3));
    CHECK (s3 != s1);
}

TEST_CASE ("Transport: a block larger than 4096 samples arrives whole")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());

    constexpr int N = 8192;
    std::vector<float> chan ((size_t) N);
    for (int i = 0; i < N; ++i) chan[(size_t) i] = (float) i;
    const float* chans[1] = { chan.data() };
    tx.writeBlock (chans, 1, N, scopetest::kSR, 0u, 0u);

    auto out = std::make_unique<scope::AudioPayload>();
    REQUIRE (tx.readBlock (*out));
    CHECK (out->numSamples == N);
    CHECK (out->preData[0][N - 1] == (float) (N - 1));
}

TEST_CASE ("Transport: only one Pre owns the segment; a second is turned away")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());
    uint32_t now = 100000u;   // the test's clock: A stays live however long the thread stalls
    tx.setClockForTest (&now);

    constexpr uint32_t a = 11u, b = 22u;
    CHECK_FALSE (tx.isPreConflict (1000));

    REQUIRE (tx.claimPre (a, 500));      // free segment: A takes it
    CHECK (tx.claimPre (a, 500));        // and keeps it
    CHECK_FALSE (tx.claimPre (b, 500));  // B is turned away while A is live...
    CHECK (tx.isPreConflict (1000));     // ...and the conflict is visible

    tx.releasePre (b);                   // releasing a claim you don't hold does nothing
    CHECK_FALSE (tx.claimPre (b, 500));

    tx.releasePre (a);                   // A leaves: B takes over at once
    CHECK (tx.claimPre (b, 500));
    CHECK_FALSE (tx.claimPre (a, 500));
}

TEST_CASE ("Transport: a Pre that stops is replaced after the timeout")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());

    uint32_t now = 100000u;   // the test's clock
    tx.setClockForTest (&now);

    REQUIRE (tx.claimPre (11u, 500));
    now += 499u;
    CHECK_FALSE (tx.claimPre (22u, 500));   // just inside the timeout: still the owner's
    now += 1u;                               // owner's heartbeat goes stale
    CHECK (tx.claimPre (22u, 500));
}

TEST_CASE ("Transport: a segment its creator never stamped is stamped by the next to open it")
{
    // The creator made the segment and died (or stalled) before stamping it.
    scope::SharedRegion planted;
    REQUIRE (planted.open (sizeof (scope::SharedHeader), scope::kSegmentName));
    REQUIRE (planted.created());
    auto* ph = static_cast<scope::SharedHeader*> (planted.data());

    scope::Transport tx;
    CHECK (tx.open());
    CHECK (ph->magic.load() == scope::kMagic);
}

TEST_CASE ("Transport: a segment with another magic is closed at once, and the next open tries it again")
{
    scope::SharedRegion planted;
    REQUIRE (planted.open (sizeof (scope::SharedHeader), scope::kSegmentName));
    REQUIRE (planted.created());
    auto* ph = static_cast<scope::SharedHeader*> (planted.data());
    ph->magic.store (0xdeadbeefu);

    scope::SharedRegion r;
    // No 200 ms wait for a stamp. The quickest of five opens: a wait would
    // make every one slow, where a busy machine only delays some.
    double quickest = 1.0e9;
    for (int i = 0; i < 5; ++i)
    {
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        CHECK (scope::openStamped<scope::SharedHeader> (r, scope::kSegmentName, scope::kMagic) == nullptr);
        quickest = std::min (quickest, juce::Time::getMillisecondCounterHiRes() - t0);
    }
    CHECK (quickest < 100.0);
    CHECK (r.data() == nullptr);                 // closed, so the next open starts afresh
    CHECK (ph->magic.load() == 0xdeadbeefu);     // and never restamped

    scope::Transport tx;
    CHECK_FALSE (tx.open());

    ph->magic.store (scope::kMagic);
    auto* h = scope::openStamped<scope::SharedHeader> (r, scope::kSegmentName, scope::kMagic);
    REQUIRE (h != nullptr);
    CHECK_FALSE (r.created());
    h->cmdSeq.store (42u);                       // the same segment, another view
    CHECK (ph->cmdSeq.load() == 42u);
    CHECK (tx.open());
}
