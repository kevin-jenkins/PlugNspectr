// Seqlock concurrency test. Hammers the Transport's audio seqlock with a
// dedicated writer + reader thread over heap memory (Transport::openForTest, so
// no named segment is touched) and asserts the reader never observes a torn
// snapshot — fields written together must always be read together.
#include "doctest.h"
#include "helpers.h"
#include "SharedMemoryBlock.h"

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

TEST_CASE ("Seqlock: concurrent writer/reader never tears")
{
    auto mem = std::make_unique<pns::SharedHeader>();   // heap — not OS shared memory
    pns::Transport tx;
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

    auto outPtr = std::make_unique<pns::AudioPayload>();   // 256 KB: keep it off the stack
    auto& out = *outPtr;
    // Wait for the writer's first block: reads of the empty header are
    // nearly free, and a late-starting writer thread would otherwise leave
    // every read below with nothing to compare (#150).
    const double deadline = juce::Time::getMillisecondCounterHiRes() + pnst::kWorkerWaitMs;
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

// Two writers on one slot (#140): two Post instances in separate hosts both
// send commands, or a Pre that lost the claim is still mid-block. Each write
// that reports success must move the sequence by exactly 2 and leave it even.
// A writer that loads the sequence and stores it back loses updates when the
// two overlap, and can leave it odd, which locks every reader out for good.
TEST_CASE ("Seqlock: two command writers never share a write")
{
    auto mem = std::make_unique<pns::SharedHeader>();
    pns::Transport a, b;
    a.openForTest (mem.get());
    b.openForTest (mem.get());

    constexpr int kWrites = 200000;
    std::atomic<long> written { 0 };
    std::atomic<int> ready { 0 };
    auto hammer = [&] (pns::Transport& tx)
    {
        startTogether (ready);
        pns::PNS_CmdBlock c;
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
    pns::PNS_CmdBlock out;
    CHECK (a.readCommand (out));
}

TEST_CASE ("Seqlock: two audio writers never share a write")
{
    auto mem = std::make_unique<pns::SharedHeader>();
    pns::Transport a, b;
    a.openForTest (mem.get());
    b.openForTest (mem.get());

    constexpr int kWrites = 100000;
    constexpr int N = 64;
    std::atomic<long> written { 0 };
    std::atomic<int> ready { 0 };
    auto hammer = [&] (pns::Transport& tx)
    {
        startTogether (ready);
        std::vector<float> chan ((size_t) N, 0.5f);
        const float* chans[1] = { chan.data() };
        for (int i = 0; i < kWrites; ++i)
            if (tx.writeBlock (chans, 1, N, 48000.0, (uint32_t) i, 0u))
                written.fetch_add (1, std::memory_order_relaxed);
    };
    std::thread t1 (hammer, std::ref (a)), t2 (hammer, std::ref (b));
    t1.join(); t2.join();

    const uint32_t seq = mem->audioSeq.load();
    INFO ("written=" << written.load() << " seq=" << seq);
    CHECK (written.load() > 0);
    CHECK (seq == 2u * (uint32_t) written.load());
    auto out = std::make_unique<pns::AudioPayload>();
    CHECK (a.readBlock (*out));
}

// A write already open (the sequence odd) is left alone: a second writer
// neither publishes over it nor moves the sequence. The audio writer gives
// up at once, so the audio thread never waits; the command writer gives up
// after its retries.
TEST_CASE ("Seqlock: a writer that finds a write open leaves it alone")
{
    auto mem = std::make_unique<pns::SharedHeader>();
    pns::Transport tx;
    tx.openForTest (mem.get());
    mem->audioSeq.store (7u);
    mem->cmdSeq.store (9u);

    const float chan[4] = { 0.f, 0.f, 0.f, 0.f };
    const float* chans[1] = { chan };
    CHECK_FALSE (tx.writeBlock (chans, 1, 4, 48000.0, 0u, 0u));
    CHECK (mem->audioSeq.load() == 7u);
    CHECK_FALSE (tx.writeCommand (pns::PNS_CmdBlock {}));
    CHECK (mem->cmdSeq.load() == 9u);
}
