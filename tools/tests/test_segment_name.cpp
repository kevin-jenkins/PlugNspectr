// The shared segment's name carries the layout version (backlog #83).
//
// A segment left behind by an older build keeps its old magic. On macOS a
// POSIX segment outlives the host, so if a new build used the same name it
// would open that leftover, reject its magic and never connect until a
// reboot. Versioning the name sidesteps it: the new pair never opens the old
// segment. These tests leave an old-format segment in place, as an update
// would, and check that a new Pre and Post still open and connect.
#include "doctest.h"
#include "SharedMemoryBlock.h"

#include <cstring>
#include <vector>

namespace
{
// The name a build with the previous layout used: the same name, one digit
// lower. The 1.x releases used the bare "PlugNspectrIPC".
juce::String previousLayoutName()
{
    const juce::String name (pns::kSegmentName);
    return name.dropLastCharacters (1) + juce::String::charToString ((juce::juce_wchar) (name.getLastCharacter() - 1));
}

// Holds a segment under `name` stamped with an older magic, the way an
// update leaves it, until destroyed. Writes only a segment it created, so a
// pair from an older build that is running right now is never touched.
struct StaleSegment
{
    explicit StaleSegment (const juce::String& n) : name (n)
    {
        if (! region.open (sizeof (pns::SharedHeader), name.toRawUTF8()) || ! region.created())
            return;
        auto* h = static_cast<pns::SharedHeader*> (region.data());
        std::memset (static_cast<void*> (h), 0, sizeof (pns::SharedHeader));
        h->magic.store (pns::kMagic - 1u, std::memory_order_release);
        planted = true;
    }
    ~StaleSegment()
    {
        region.close();
       #if ! JUCE_WINDOWS
        // Scope builds keep names (PNS_SHM_KEEP_NAME); don't leave this one behind.
        if (planted) ::shm_unlink (("/" + name).toRawUTF8());
       #endif
    }

    juce::String      name;
    pns::SharedRegion region;
    bool              planted = false;
};

// A Pre and a Post on the current name: both open, and a block Pre writes
// reaches Post.
void checkPairConnects()
{
    pns::Transport pre, post;
    REQUIRE (pre.open());
    REQUIRE (post.open());

    std::vector<float> l (64, 0.25f), r (64, -0.25f);
    const float* chans[] = { l.data(), r.data() };
    pre.preHeartbeat();
    pre.writeBlock (chans, 2, 64, 48000.0, 0, pns::StimOff);

    pns::AudioPayload got;
    REQUIRE (post.readBlock (got));
    CHECK (got.numSamples == 64);
    CHECK (got.preData[0][10] == doctest::Approx (0.25f));
    CHECK (post.isPreAlive (500));

    pre.close();
    post.close();
}
} // namespace

TEST_CASE ("Segment name: ends in the layout digit")
{
    const juce::String name (pns::kSegmentName);
    CHECK (name.getLastCharacter() == (juce::juce_wchar) (pns::kMagic & 0xffu));
}

TEST_CASE ("Segment name: a pair connects with the 1.x segment left in place")
{
    StaleSegment old ("PlugNspectrIPC");
    if (! old.planted) MESSAGE ("PlugNspectrIPC is held by a running 1.x pair; checking the pair anyway");
    checkPairConnects();
}

TEST_CASE ("Segment name: a pair connects with the previous layout's segment left in place")
{
    StaleSegment old (previousLayoutName());
    if (! old.planted) MESSAGE (old.name << " is held by a running older pair; checking the pair anyway");
    checkPairConnects();
}
