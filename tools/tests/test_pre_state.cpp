// Saved state (kevin-jenkins/biltroy-bench-backlog#13), Pre: a versioned,
// empty state that round-trips, and foreign data that is ignored.
#include "doctest.h"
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
