// The shared segment's name carries the layout version (backlog #83).
//
// A segment left behind by an older build keeps its old magic. On macOS a
// POSIX segment outlives the host, so if a new build used the same name it
// would open that leftover, reject its magic and never connect until a
// reboot. Versioning the name sidesteps it. Both the name and kMagic
// derive from pns::kLayoutVersion; these tests leave
// old-format segments in place, as an update would.
//
// Each test writes only to segments it created itself, under names a current
// build never opens, so a DAW running PlugNspectr meanwhile is not disturbed.
#include "doctest.h"
#include "SharedMemoryBlock.h"
#include "PluginProcessor.h"
#include "helpers.h"

#include <cstring>

namespace
{
// Another version's name, for staging: the newest one the probe looks at.
// It is kNewerVersionsProbed versions ahead, so no build has shipped it; a
// real older version's segment is never unlinked or impersonated.
juce::String otherVersionName()
{
    return pns::segmentNameFor (pns::kLayoutVersion + pns::kNewerVersionsProbed);
}

// An older version's name, for staging: version 1. Releases went from the
// unversioned 1.x name straight to versioned layout 6, so 1 never shipped.
static_assert (pns::kLayoutVersion > 1, "version 1 must be older than this build");
juce::String olderVersionName()
{
    return pns::segmentNameFor (1);
}

// A magic no build uses: every real one ends in '0' + version, which is at
// least '1'. A plugin that opens the staged name by chance rejects it.
constexpr uint32_t kStagedMagic = 0x504E5321u;   // 'PNS!'
static_assert ((kStagedMagic & 0xffu) < '0' + 1u, "the staged magic must not be a real version's");

// On POSIX a name outlives its process, so a test run killed mid-case leaves
// its staged segment behind. Clear it if nothing beats in it. Only for the
// test's own staging names, which no build has shipped.
void clearDeadLeftover (const juce::String& name)
{
   #if ! JUCE_WINDOWS
    uint32_t w[3] = {};
    const uint32_t now = juce::Time::getMillisecondCounter();
    if (pns::SharedRegion::peek (name.toRawUTF8(), w, 3)
        && now - w[1] >= pns::kHeartbeatTimeoutMs && now - w[2] >= pns::kHeartbeatTimeoutMs)
        ::shm_unlink (("/" + pns::SharedRegion::processName (name.toRawUTF8())).toRawUTF8());
   #else
    juce::ignoreUnused (name);   // a mapping dies with its last handle
   #endif
}

// A segment under `name`, stamped as another version's (`magic`, heartbeats),
// held until destroyed. Writes only a segment it created, so a pair of
// another version running right now is never touched (`planted` is false).
struct OtherVersionSegment
{
    OtherVersionSegment (const juce::String& n, uint32_t magic, uint32_t heartbeatMs) : name (n)
    {
        if (name == otherVersionName() || name == olderVersionName())
            clearDeadLeftover (name);   // only the staging names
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
        if (planted) ::shm_unlink (("/" + pns::SharedRegion::processName (name.toRawUTF8())).toRawUTF8());   // ...except in builds that keep names
       #endif
    }

    juce::String      name;
    pns::SharedRegion region;
    bool              planted = false;
};

// An older magic under the 1.x name. Not 1.3.0's own 'PNS5', so a 1.3 Pre or
// Post that loads while the test holds the name doesn't attach to it.
constexpr uint32_t kOldMagic = 0x504E5334u;   // 'PNS4'

} // namespace

TEST_CASE ("Segment name: the name and the magic both come from the layout version")
{
    CHECK (juce::String (pns::kSegmentName) == juce::String (pns::kSegmentBase) + juce::String (pns::kLayoutVersion));
    CHECK (pns::segmentNameFor (pns::kLayoutVersion) == juce::String (pns::kSegmentName));
    CHECK (pns::segmentNameFor (0) == juce::String (pns::kSegmentBase));
    CHECK ((pns::kMagic >> 8) == 0x504E53u);
    CHECK ((pns::kMagic & 0xffu) == '0' + pns::kLayoutVersion);
    // Past 9 the names stay distinct: no single-digit cap.
    CHECK (pns::segmentNameFor (12) == juce::String (pns::kSegmentBase) + "12");
    CHECK (pns::segmentNameFor (12) != pns::segmentNameFor (1));
}

TEST_CASE ("Segment name: Pre and Post open with the 1.x segment left in place")
{
    OtherVersionSegment old ("PlugNspectrIPC", kOldMagic, 0u);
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

    SUBCASE ("a live heartbeat under another (newer) version's name is a clash")
    {
        OtherVersionSegment other (otherVersionName(), kStagedMagic, juce::Time::getMillisecondCounter());
        REQUIRE (other.planted);
        CHECK (pns::isOtherVersionAlive());
    }
    SUBCASE ("an older version counts as well as a newer one")
    {
        OtherVersionSegment older (olderVersionName(), kStagedMagic, juce::Time::getMillisecondCounter());
        REQUIRE (older.planted);
        CHECK (pns::isOtherVersionAlive());
    }
    SUBCASE ("a live PlugNspectr 1.x pair is not a clash: Scope has its own segment")
    {
        // 1.x pairs and Scope pairs share a project (ScopeProcessor.h), so
        // 1.x's unversioned name is not one of Scope's versions.
        OtherVersionSegment old ("PlugNspectrIPC", kOldMagic, juce::Time::getMillisecondCounter());
        if (! old.planted) return;   // a real 1.x pair holds it: nothing to stage
        REQUIRE (juce::String (pns::kSegmentName).startsWith ("BiltroyScope"));
        if (! before) CHECK_FALSE (pns::isOtherVersionAlive());
    }
    SUBCASE ("a leftover whose heartbeats stopped is not")
    {
        OtherVersionSegment stale (otherVersionName(), kStagedMagic,
                                   juce::Time::getMillisecondCounter() - 10u * pns::kHeartbeatTimeoutMs);
        REQUIRE (stale.planted);
        if (! before) CHECK_FALSE (pns::isOtherVersionAlive());
    }
}

TEST_CASE ("Segment name: Post reports a version clash only while another version runs")
{
    if (pns::isOtherVersionAlive()) { MESSAGE ("another version is running on this machine; skipped"); return; }

    PlugNspectrPostProcessor post;
    post.prepareToPlay (pnst::kSR, 512);
    if (post.isPreActive()) { MESSAGE ("a Pre of this version is running; skipped"); return; }
    REQUIRE_FALSE (post.isVersionClash());
    {
        OtherVersionSegment other (otherVersionName(), kStagedMagic, juce::Time::getMillisecondCounter());
        REQUIRE (other.planted);
        CHECK (post.isVersionClash());

        post.setTestPreActive (true);   // a connected Pre: nothing to warn about
        CHECK_FALSE (post.isVersionClash());
        post.setTestPreActive (false);
    }
    CHECK_FALSE (post.isVersionClash());
    post.releaseResources();
}
