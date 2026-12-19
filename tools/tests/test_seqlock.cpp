// Seqlock concurrency test. Hammers the Transport's audio seqlock with a
// dedicated writer + reader thread over heap memory (Transport::openForTest, so
// no named segment is touched) and asserts the reader never observes a torn
// snapshot — fields written together must always be read together.
#include "doctest.h"
#include "helpers.h"
#include "Transport/SharedMemoryBlock.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

TEST_CASE ("Seqlock: concurrent writer/reader never tears")
{
    auto mem = std::make_unique<scope::SharedHeader>();   // heap — not OS shared memory
    scope::Transport tx;
    tx.openForTest (mem.get());

    constexpr int N = 256;
    std::vector<float> chan ((size_t) N);
    const float* chans[1] = { chan.data() };

    std::atomic<bool> stop { false };
    std::atomic<long> torn  { 0 };
    std::atomic<long> compared { 0 };   // clean reads with data, checked for tearing
    std::atomic<long> misses { 0 };   // reads that gave up: the writer was mid-write every try

    // Writer: every block stamps the SAME value v into the sample data, the
    // sample count, the sample rate, and dynEnvPos — so a torn read shows up as
    // those fields disagreeing. It writes in bursts of back-to-back blocks,
    // where the reader keeps landing mid-write, and yields between bursts, as
    // Pre leaves time between its audio blocks. Without the gaps, a fast
    // writer can leave the reader no clean read at all (macOS runners did),
    // and the torn check then checks nothing. The yield is outside a write,
    // so it hides nothing inside one.
    std::thread writer ([&]
    {
        for (uint32_t v = 1; ! stop.load (std::memory_order_relaxed); ++v)
        {
            for (int i = 0; i < N; ++i) chan[(size_t) i] = (float) v;
            tx.writeBlock (chans, 1, N, (double) v, v, v & 3u);
            if ((v & 63u) == 0) std::this_thread::yield();
        }
    });

    auto outPtr = std::make_unique<scope::AudioPayload>();   // 256 KB: keep it off the stack
    auto& out = *outPtr;
    // Wait for the writer's first block: reads of the empty header are
    // nearly free, and a late-starting writer thread would otherwise leave
    // every read below with nothing to compare.
    const double deadline = juce::Time::getMillisecondCounterHiRes() + scopetest::kWorkerWaitMs;
    while (! (tx.readBlock (out) && out.numSamples > 0) && juce::Time::getMillisecondCounterHiRes() < deadline)
        std::this_thread::yield();
    for (int i = 0; i < 300000; ++i)
    {
        if (! tx.readBlock (out)) { misses.fetch_add (1, std::memory_order_relaxed); continue; }
        if (out.numSamples <= 0) continue;   // before the writer's first block: nothing to compare
        compared.fetch_add (1, std::memory_order_relaxed);
        const float first = out.preData[0][0];
        const float last  = out.preData[0][out.numSamples - 1];
        const float sr    = (float) out.sampleRate;
        if (first != last || first != sr || first != (float) out.dynEnvPos)
            torn.fetch_add (1, std::memory_order_relaxed);   // fields from different writes
    }

    stop.store (true, std::memory_order_relaxed);
    writer.join();

    INFO ("compared=" << compared.load() << " misses=" << misses.load() << " torn=" << torn.load());
    CHECK (compared.load() > 0);   // the torn check below checked something
    CHECK (torn.load()  == 0);
}

// Both writer threads start writing at the same moment, so their writes
// overlap instead of one thread finishing before the other starts.
static void startTogether (std::atomic<int>& ready)
{
    ready.fetch_add (1);
    while (ready.load() < 2) std::this_thread::yield();
}

// Two writers on one slot: two Post instances in separate hosts both
// send commands, or a Pre that lost the claim is still mid-block. Each write
// that reports success must move the sequence by exactly 2 and leave it even.
// A writer that loads the sequence and stores it back loses updates when the
// two overlap, and can leave it odd, which locks every reader out for good.
TEST_CASE ("Seqlock: two command writers never share a write")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport a, b;
    a.openForTest (mem.get());
    b.openForTest (mem.get());
    // On a frozen clock no write is ever old enough to take over as stuck,
    // however long a loaded machine stalls a writer mid-write.
    const uint32_t frozen = 100000;
    a.setClockForTest (&frozen);
    b.setClockForTest (&frozen);

    constexpr int kWrites = 200000;
    std::atomic<long> written { 0 };
    std::atomic<int> ready { 0 };
    auto hammer = [&] (scope::Transport& tx)
    {
        startTogether (ready);
        scope::CmdBlock c;
        for (int i = 0; i < kWrites; ++i)
        {
            c.testToneActive = (uint32_t) i;
            if (tx.writeCommand (c)) written.fetch_add (1, std::memory_order_relaxed);
        }
    };
    std::thread t1 (hammer, std::ref (a)), t2 (hammer, std::ref (b));
    t1.join(); t2.join();

    const uint32_t seq = mem->cmdSeq.load();
    INFO ("written=" << written.load() << " seq=" << seq);
    CHECK (written.load() > 0);
    CHECK (seq == 2u * (uint32_t) written.load());
    scope::CmdBlock out;
    CHECK (a.readCommand (out));
}

TEST_CASE ("Seqlock: two audio writers never share a write")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport a, b;
    a.openForTest (mem.get());
    b.openForTest (mem.get());
    const uint32_t frozen = 100000;         // never a takeover
    a.setClockForTest (&frozen);
    b.setClockForTest (&frozen);

    // Each block carries one value, in every sample and in dynEnvPos, unique
    // to its writer and its index. A reader running alongside checks that a
    // block it reads never mixes two writes. Values stay below 2^24, so a
    // float holds them exactly.
    constexpr int kWrites = 100000;
    constexpr int N = 64;
    std::atomic<long> written { 0 };
    std::atomic<int> ready { 0 };
    std::atomic<bool> done { false };
    auto hammer = [&] (scope::Transport& tx, uint32_t base)
    {
        startTogether (ready);
        std::vector<float> chan ((size_t) N);
        const float* chans[1] = { chan.data() };
        for (uint32_t i = 1; i <= (uint32_t) kWrites; ++i)
        {
            const uint32_t v = base + i;
            std::fill (chan.begin(), chan.end(), (float) v);
            if (tx.writeBlock (chans, 1, N, scopetest::kSR, v, 0u))
                written.fetch_add (1, std::memory_order_relaxed);
        }
    };
    long reads = 0, torn = 0;
    std::thread reader ([&]
    {
        auto out = std::make_unique<scope::AudioPayload>();
        while (! done.load())
        {
            if (! a.readBlock (*out) || out->numSamples != N) continue;
            ++reads;
            const float v = (float) out->dynEnvPos;
            if (out->preData[0][0] != v || out->preData[0][N - 1] != v) ++torn;
        }
    });
    std::thread t1 (hammer, std::ref (a), 0u), t2 (hammer, std::ref (b), 1000000u);
    t1.join(); t2.join();
    done.store (true);
    reader.join();

    const uint32_t seq = mem->audioSeq.load();
    INFO ("written=" << written.load() << " seq=" << seq << " reads=" << reads << " torn=" << torn);
    CHECK (written.load() > 0);
    CHECK (torn == 0);
    CHECK (seq == 2u * (uint32_t) written.load());
    auto out = std::make_unique<scope::AudioPayload>();
    CHECK (a.readBlock (*out));
}

// A write in progress (the sequence odd) is left alone: a second writer
// neither publishes over it nor moves the sequence. The audio writer gives
// up at once, so the audio thread never waits; the command writer gives up
// after its wait. On a frozen clock the write is never old enough to take
// over as stuck; the cases below take one over.
TEST_CASE ("Seqlock: a writer that finds a write in progress leaves it alone")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());
    const uint32_t now = 100000;            // a write open, but not for long
    tx.setClockForTest (&now);
    mem->audioSeq.store (7u);
    mem->cmdSeq.store (9u);

    const float chan[4] = { 0.f, 0.f, 0.f, 0.f };
    const float* chans[1] = { chan };
    CHECK_FALSE (tx.writeBlock (chans, 1, 4, scopetest::kSR, 0u, 0u));
    CHECK (mem->audioSeq.load() == 7u);
    CHECK_FALSE (tx.writeCommand (scope::CmdBlock {}));
    CHECK (mem->cmdSeq.load() == 9u);
}

namespace
{
scope::CmdBlock toneCommand()
{
    scope::CmdBlock c;
    c.testToneActive    = 1u;
    c.testToneFrequency = 997.0;
    return c;
}
}

// A writer that died (or stopped) mid-write leaves the sequence odd, and every
// reader refuses an odd sequence. The next writer to find it open at one
// value for kStuckWriteMs takes the write over.
TEST_CASE ("Seqlock: a command write left open is taken over once it is stuck")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());
    uint32_t now = 100000;
    tx.setClockForTest (&now);
    mem->cmdSeq.store (9u);                 // a writer died with its write open

    scope::CmdBlock out;
    CHECK_FALSE (tx.readCommand (out));
    CHECK_FALSE (tx.writeCommand (toneCommand()));     // first seen open now
    now += scope::Transport::kStuckWriteMs - 1;
    CHECK_FALSE (tx.writeCommand (toneCommand()));
    CHECK (mem->cmdSeq.load() == 9u);
    now += 1;
    CHECK (tx.writeCommand (toneCommand()));
    CHECK (mem->cmdSeq.load() == 12u);      // taken over at 11, closed at 12
    REQUIRE (tx.readCommand (out));
    CHECK (out.testToneActive == 1u);
    CHECK (out.testToneFrequency == doctest::Approx (997.0));
    CHECK (tx.writeCommand (scope::CmdBlock {}));   // and writes go on as before
    CHECK (mem->cmdSeq.load() == 14u);
}

TEST_CASE ("Seqlock: an audio write left open is taken over once it is stuck")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());
    uint32_t now = 100000;
    tx.setClockForTest (&now);
    mem->audioSeq.store (7u);

    const float chan[4] = { 0.25f, 0.25f, 0.25f, 0.25f };
    const float* chans[1] = { chan };
    scope::AudioPayload out {};
    CHECK_FALSE (tx.readBlock (out));
    CHECK_FALSE (tx.writeBlock (chans, 1, 4, scopetest::kSR, 0u, 0u));
    now += scope::Transport::kStuckWriteMs - 1;
    CHECK_FALSE (tx.writeBlock (chans, 1, 4, scopetest::kSR, 0u, 0u));
    CHECK (mem->audioSeq.load() == 7u);
    now += 1;
    CHECK (tx.writeBlock (chans, 1, 4, scopetest::kSR, 0u, 0u));
    CHECK (mem->audioSeq.load() == 10u);
    REQUIRE (tx.readBlock (out));
    CHECK (out.numSamples == 4);
    CHECK (out.preData[0][3] == 0.25f);
}

// A write open at a value that moves is a live writer's, however long the
// slot stays busy: the watch starts again at each new value.
TEST_CASE ("Seqlock: a write whose sequence moves is never taken over")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());
    uint32_t now = 100000;
    tx.setClockForTest (&now);
    mem->cmdSeq.store (9u);
    CHECK_FALSE (tx.writeCommand (scope::CmdBlock {}));
    mem->cmdSeq.store (11u);                // another writer closed it and opened the next
    now += scope::Transport::kStuckWriteMs;
    CHECK_FALSE (tx.writeCommand (scope::CmdBlock {}));
    CHECK (mem->cmdSeq.load() == 11u);
    now += scope::Transport::kStuckWriteMs;   // 11 now stuck as long
    CHECK (tx.writeCommand (scope::CmdBlock {}));
    CHECK (mem->cmdSeq.load() == 14u);
}

// A writer stalled mid-write, whose write another took over as stuck, finds
// on resuming that it no longer holds the write. Its copy may have landed in
// the taker's: it writes its command again, whole, so the slot ends holding
// one command, and never closes the taker's write.
TEST_CASE ("Seqlock: a writer whose write was taken over writes again, whole")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport zombie, taker;
    zombie.openForTest (mem.get());
    taker.openForTest (mem.get());
    uint32_t now = 100000;
    zombie.setClockForTest (&now);
    taker.setClockForTest (&now);

    scope::CmdBlock mine = toneCommand(), theirs;
    theirs.testToneActive    = 0u;
    theirs.testToneFrequency = 55.0;
    uint32_t seqWhenTaken = 0;
    zombie.setCommandWritePauseForTest ([&]
    {
        CHECK (mem->cmdSeq.load() == 1u);          // the zombie's write, open
        CHECK_FALSE (taker.writeCommand (theirs)); // first seen open
        now += scope::Transport::kStuckWriteMs;
        CHECK (taker.writeCommand (theirs));       // taken over at 3, closed at 4
        seqWhenTaken = mem->cmdSeq.load();
    });
    CHECK (zombie.writeCommand (mine));
    CHECK (seqWhenTaken == 4u);
    CHECK (mem->cmdSeq.load() == 6u);   // not closed back to 2: written again at 5, closed at 6
    scope::CmdBlock out;
    REQUIRE (taker.readCommand (out));
    CHECK (out.testToneActive == 1u);
    CHECK (out.testToneFrequency == doctest::Approx (997.0));
}

// The same, with the slot busy when the stalled writer finds its write taken:
// a third writer has the next write open. The stalled writer waits for it
// with a wait of its own (its stall spent the first), then writes its command
// again, whole. The wait runs on a clock the test moves, and the third writer
// closes its write at the wait's first pause, so the test holds however
// slowly the machine runs it.
TEST_CASE ("Seqlock: a writer whose write was taken over waits out a busy slot to write again")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport zombie, taker;
    zombie.openForTest (mem.get());
    taker.openForTest (mem.get());
    uint32_t now = 100000;
    zombie.setClockForTest (&now);
    taker.setClockForTest (&now);
    double waitNow = 0.0;                          // the zombie's wait clock, ms
    zombie.setCommandWaitClockForTest (&waitNow);

    scope::CmdBlock theirs;
    theirs.testToneFrequency = 55.0;
    zombie.setCommandWritePauseForTest ([&]
    {
        CHECK_FALSE (taker.writeCommand (theirs));
        now += scope::Transport::kStuckWriteMs;
        CHECK (taker.writeCommand (theirs));       // taken over at 3, closed at 4
        mem->cmdSeq.store (5u);                    // a third writer opens the next
        waitNow += 1000.0;                         // the stall: longer than a whole wait
    });
    int pauses = 0;
    zombie.setCommandWaitPauseForTest ([&]
    {
        if (++pauses == 1)
        {
            CHECK (mem->cmdSeq.load() == 5u);      // the zombie waits on the third writer's write
            mem->cmdSeq.store (6u);                // which closes now
        }
        waitNow += 1.0;                            // a slot still busy runs the wait out, and fails below
    });
    const bool wrote = zombie.writeCommand (toneCommand());
    CHECK (pauses == 1);                           // waited, once, for the third writer
    CHECK (wrote);
    CHECK (mem->cmdSeq.load() == 8u);              // written again at 7, closed at 8
    scope::CmdBlock out;
    REQUIRE (taker.readCommand (out));
    CHECK (out.testToneFrequency == doctest::Approx (997.0));
}

// One writer alone never drops a write: every block and command lands.
TEST_CASE ("Seqlock: a single writer never drops a write")
{
    auto mem = std::make_unique<scope::SharedHeader>();
    scope::Transport tx;
    tx.openForTest (mem.get());
    const float chan[4] = { 0.f, 0.f, 0.f, 0.f };
    const float* chans[1] = { chan };
    int dropped = 0;
    for (int i = 0; i < 1000; ++i)
    {
        if (! tx.writeBlock (chans, 1, 4, scopetest::kSR, 0u, 0u)) ++dropped;
        if (! tx.writeCommand (scope::CmdBlock {})) ++dropped;
    }
    CHECK (dropped == 0);
    CHECK (mem->audioSeq.load() == 2000u);
    CHECK (mem->cmdSeq.load() == 2000u);
}
