// Seqlock concurrency test. Hammers the Transport's audio seqlock with a
// dedicated writer + reader thread over heap memory (Transport::openForTest, so
// no named segment is touched) and asserts the reader never observes a torn
// snapshot — fields written together must always be read together.
#include "doctest.h"
#include "helpers.h"
#include "SharedMemoryBlock.h"

#include <atomic>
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
