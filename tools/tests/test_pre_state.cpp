// Saved state, Pre: a versioned, empty state that round-trips, and foreign data
// that is ignored.
#include "doctest.h"
#include "helpers.h"
#include <atomic>
#include <thread>
#include "Pre/PreProcessor.h"   // by path: the Scope tests build Pre and Post together

TEST_CASE ("Pre state: versioned, round-trips, ignores foreign data")
{
    PreProcessor a;
    juce::MemoryBlock mb;
    a.getStateInformation (mb);
    REQUIRE (mb.getSize() > 0);

    const auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
    REQUIRE (xml != nullptr);
    CHECK (xml->hasTagName (PreProcessor::kStateTag));
    CHECK (xml->getIntAttribute ("version") == PreProcessor::kStateVersion);

    PreProcessor b;
    CHECK (b.loadedStateVersion() == 0);
    b.setStateInformation (mb.getData(), (int) mb.getSize());
    CHECK (b.loadedStateVersion() == 1);

    juce::MemoryBlock again;
    b.getStateInformation (again);
    CHECK (again == mb);

    PreProcessor c;
    const char junk[] = "junk";
    c.setStateInformation (junk, (int) sizeof (junk));
    c.setStateInformation (nullptr, 0);
    CHECK (c.loadedStateVersion() == 0);
}

//==============================================================================
// A host may call releaseResources() off the message thread while the
// editor reads the link status. Unmapping the segment there let the editor
// read unmapped memory, so release keeps the mapping; only the destructor
// (after the editor is gone) unmaps it.
TEST_CASE ("Pre: releaseResources keeps the IPC segment mapped")
{
    PreProcessor p;
    p.prepareToPlay (scopetest::kSR, 256);
    REQUIRE (p.ipcOpenForTest());
    p.releaseResources();
    CHECK (p.ipcOpenForTest());
    p.prepareToPlay (scopetest::kSR, 256);
    CHECK (p.ipcOpenForTest());
}

TEST_CASE ("Pre: the editor's link reads stay valid while the host releases and re-prepares")
{
    PreProcessor p;
    p.prepareToPlay (scopetest::kSR, 256);
    std::atomic<bool> stop { false };
    std::atomic<int> reads { 0 };
    std::thread ui ([&] { while (! stop.load()) { (void) p.isPostConnected(); ++reads; } });
    while (reads.load() == 0) std::this_thread::yield();   // the reads run across every release
    for (int i = 0; i < 200; ++i)
    {
        p.releaseResources();
        p.prepareToPlay (scopetest::kSR, 256);
    }
    stop = true;
    ui.join();
    CHECK (p.ipcOpenForTest());
}

// Stopping the test-wave worker waits for it, however long the wave in hand
// takes. A stop on a timeout kills the thread (TerminateThread), which can
// leave the loader lock or the heap locked and the host hung as the project
// closes or Scope is removed. The hook holds the worker longer
// than the old 1 s timeout, as a busy machine can.
TEST_CASE ("Pre: closing or releasing waits for the test-wave worker, however long it takes, and never kills it")
{
    static constexpr int kOutlastMs = 1500;
    std::atomic<int> state { 0 };   // 0 not yet, 1 held, 2 let go
    auto hold = [&state]
    {
        int idle = 0;
        if (state.compare_exchange_strong (idle, 1)) { juce::Thread::sleep (kOutlastMs); state = 2; }
    };
    auto waitHeld = [&state]
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + 60000.0;
        while (state.load() == 0 && juce::Time::getMillisecondCounterHiRes() < end) juce::Thread::sleep (1);
        return state.load() >= 1;
    };

    auto pre = std::make_unique<PreProcessor>();
    pre->setWaveBuilderHookForTest (hold);
    pre->prepareToPlay (scopetest::kSR, 512);
    REQUIRE (waitHeld());
    pre->releaseResources();       // the host stops playing
    CHECK (state.load() == 2);     // waited for, not killed

    state = 0;
    pre->prepareToPlay (scopetest::kSR, 512);
    REQUIRE (waitHeld());
    pre.reset();                   // the host removes Scope
    CHECK (state.load() == 2);
}

// Not low: the host deactivating or removing Scope waits for the test-wave
// worker to stop, and a busy machine can leave a low-priority thread seconds
// without running.
TEST_CASE ("Pre: the test-wave worker runs at normal priority")
{
    auto pre = std::make_unique<PreProcessor>();
    pre->prepareToPlay (scopetest::kSR, 512);
    const auto end = juce::Time::getMillisecondCounterHiRes() + 60000.0;
    while (pre->waveBuilderRanAtForTest() < 0 && juce::Time::getMillisecondCounterHiRes() < end) juce::Thread::sleep (1);
    CHECK (pre->waveBuilderRanAtForTest() == static_cast<int> (juce::Thread::Priority::normal));
    pre->releaseResources();
}
