// Saved state (kevin-jenkins/biltroy-bench-backlog#13), Pre: a versioned,
// empty state that round-trips, and foreign data that is ignored.
#include "doctest.h"
#include <atomic>
#include <thread>
#include "../../PlugNspectrPre/Source/PluginProcessor.h"   // by path: the Scope tests build Pre and Post together

TEST_CASE ("Pre state: versioned, round-trips, ignores foreign data")
{
    PlugNspectrPreProcessor a;
    juce::MemoryBlock mb;
    a.getStateInformation (mb);
    REQUIRE (mb.getSize() > 0);

    const auto xml = juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
    REQUIRE (xml != nullptr);
    CHECK (xml->hasTagName (PlugNspectrPreProcessor::kStateTag));
    CHECK (xml->getIntAttribute ("version") == PlugNspectrPreProcessor::kStateVersion);

    PlugNspectrPreProcessor b;
    CHECK (b.loadedStateVersion() == 0);
    b.setStateInformation (mb.getData(), (int) mb.getSize());
    CHECK (b.loadedStateVersion() == 1);

    juce::MemoryBlock again;
    b.getStateInformation (again);
    CHECK (again == mb);

    PlugNspectrPreProcessor c;
    const char junk[] = "junk";
    c.setStateInformation (junk, (int) sizeof (junk));
    c.setStateInformation (nullptr, 0);
    CHECK (c.loadedStateVersion() == 0);
}

//==============================================================================
// #127: a host may call releaseResources() off the message thread while the
// editor reads the link status. Unmapping the segment there let the editor
// read unmapped memory, so release keeps the mapping; only the destructor
// (after the editor is gone) unmaps it.
TEST_CASE ("Pre (#127): releaseResources keeps the IPC segment mapped")
{
    PlugNspectrPreProcessor p;
    p.prepareToPlay (48000.0, 256);
    REQUIRE (p.ipcOpenForTest());
    p.releaseResources();
    CHECK (p.ipcOpenForTest());
    p.prepareToPlay (48000.0, 256);
    CHECK (p.ipcOpenForTest());
}

TEST_CASE ("Pre (#127): the editor's link reads stay valid while the host releases and re-prepares")
{
    PlugNspectrPreProcessor p;
    p.prepareToPlay (48000.0, 256);
    std::atomic<bool> stop { false };
    std::atomic<int> reads { 0 };
    std::thread ui ([&] { while (! stop.load()) { (void) p.isPostConnected(); ++reads; } });
    while (reads.load() == 0) std::this_thread::yield();   // the reads run across every release
    for (int i = 0; i < 200; ++i)
    {
        p.releaseResources();
        p.prepareToPlay (48000.0, 256);
    }
    stop = true;
    ui.join();
    CHECK (p.ipcOpenForTest());
}
