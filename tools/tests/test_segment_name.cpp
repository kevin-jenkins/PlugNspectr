// The shared segment's name carries the layout version (backlog #83).
//
// A segment left behind by an older build keeps its old magic. On macOS a
// POSIX segment outlives the host, so if a new build used the same name it
// would open that leftover, reject its magic and never connect until a
// reboot. Versioning the name sidesteps it. The static_asserts in
// SharedMemoryBlock.h tie the name to kMagic at build time; these tests leave
// old-format segments in place, as an update would.
//
// Each test writes only to segments it created itself, under names a current
// build never opens, so a DAW running PlugNspectr meanwhile is not disturbed.
#include "doctest.h"
#include "SharedMemoryBlock.h"

#include <cstring>

namespace
{
// Another version's name: this build's name with the digit before its own.
juce::String otherVersionName()
{
    const juce::String name (pns::kSegmentName);
    const auto digit = name.getLastCharacter();
    return name.dropLastCharacters (1)
         + juce::String::charToString (digit == '0' ? (juce::juce_wchar) '9' : digit - 1);
}

// A segment under `name`, stamped as another version's (`magic`, heartbeats),
// held until destroyed. Writes only a segment it created, so a pair of
// another version running right now is never touched (`planted` is false).
struct OtherVersionSegment
{
    OtherVersionSegment (const juce::String& n, uint32_t magic, uint32_t heartbeatMs) : name (n)
    {
        if (! region.open (sizeof (pns::SharedHeader), name.toRawUTF8()) || ! region.created())
            return;
        auto* h = static_cast<pns::SharedHeader*> (region.data());
        std::memset (static_cast<void*> (h), 0, sizeof (pns::SharedHeader));
        h->preHeartbeat .store (heartbeatMs);
        h->postHeartbeat.store (heartbeatMs);
        h->magic.store (magic, std::memory_order_release);
        planted = true;
    }
    ~OtherVersionSegment()
    {
        region.close();   // the creator unlinks the name...
       #if ! JUCE_WINDOWS && defined (PNS_SHM_KEEP_NAME)
        if (planted) ::shm_unlink (("/" + name).toRawUTF8());   // ...except in builds that keep names
       #endif
    }

    juce::String      name;
    pns::SharedRegion region;
    bool              planted = false;
};

constexpr uint32_t kMagicPNS5 = 0x504E5335u;   // what 1.3.0 shipped under "PlugNspectrIPC"
} // namespace

TEST_CASE ("Segment name: Pre and Post open with the 1.x segment left in place")
{
    OtherVersionSegment old ("PlugNspectrIPC", kMagicPNS5, 0u);
    if (! old.planted) MESSAGE ("PlugNspectrIPC is held by a running 1.x pair; opening anyway");

    // Opening writes nothing a live pair of this version would notice.
    pns::Transport pre, post;
    CHECK (pre.open());
    CHECK (post.open());
    pre.close();
    post.close();
}

TEST_CASE ("Segment name: another version's plugin is seen only while it runs")
{
    const bool before = pns::isOtherVersionAlive();
    if (before) MESSAGE ("another version is running on this machine; skipping the absent case");

    SUBCASE ("a live heartbeat under another version's name is a clash")
    {
        OtherVersionSegment other (otherVersionName(), pns::kMagic - 1u, juce::Time::getMillisecondCounter());
        REQUIRE (other.planted);
        CHECK (pns::isOtherVersionAlive());
    }
    SUBCASE ("the unversioned 1.x name counts too")
    {
        OtherVersionSegment old ("PlugNspectrIPC", kMagicPNS5, juce::Time::getMillisecondCounter());
        if (! old.planted) return;   // a real 1.x pair holds it: nothing to stage
        if (juce::String (pns::kSegmentName).startsWith ("PlugNspectrIPC"))
            CHECK (pns::isOtherVersionAlive());
    }
    SUBCASE ("a leftover whose heartbeats stopped is not")
    {
        OtherVersionSegment stale (otherVersionName(), pns::kMagic - 1u,
                                   juce::Time::getMillisecondCounter() - 10u * pns::kHeartbeatTimeoutMs);
        REQUIRE (stale.planted);
        if (! before) CHECK_FALSE (pns::isOtherVersionAlive());
    }
}
