// The shared segment's name carries the layout version.
//
// A segment left behind by an older build keeps its old magic. On macOS a
// POSIX segment outlives the host, so if a new build used the same name it
// would open that leftover, reject its magic and never connect until a
// reboot. Versioning the name sidesteps it. Both the name and kMagic
// derive from scope::kLayoutVersion; these tests leave
// old-format segments in place, as an update would.
//
// Each test writes only to segments it created itself, under names a current
// build never opens, so a DAW running PlugNspectr meanwhile is not disturbed.
// Test builds name every segment for their process and test case, so
// no plugin running on the machine, nor a run killed earlier, shares one:
// what each case finds is only what it planted. Heartbeats are on a clock of
// the test's own, not the wall clock a busy machine stalls.
#include "doctest.h"
#include "Transport/SharedMemoryBlock.h"
#include "Post/PostProcessor.h"
#include "helpers.h"
#include "Plugin/ScopeRole.h"

#include <cstring>

namespace
{
// Another version's name, for staging: the newest one the probe looks at.
// It is kNewerVersionsProbed versions ahead, so no build has shipped it; a
// real older version's segment is never unlinked or impersonated.
juce::String otherVersionName()
{
    return scope::segmentNameFor (scope::kLayoutVersion + scope::kNewerVersionsProbed);
}

// An older version's name, for staging: version 1. Releases went from the
// unversioned 1.x name straight to versioned layout 6, so 1 never shipped.
static_assert (scope::kLayoutVersion > 1, "version 1 must be older than this build");
juce::String olderVersionName()
{
    return scope::segmentNameFor (1);
}

// A magic no build uses: every real one ends in '0' + version, which is at
// least '1'. A plugin that opens the staged name by chance rejects it.
constexpr uint32_t kStagedMagic = 0x504E5321u;   // 'PNS!'
static_assert ((kStagedMagic & 0xffu) < '0' + 1u, "the staged magic must not be a real version's");

// A segment under `name`, stamped as another version's (`magic`, heartbeats),
// held until destroyed. Writes only a segment it created.
struct OtherVersionSegment
{
    OtherVersionSegment (const juce::String& n, uint32_t magic, uint32_t heartbeatMs) : name (n)
    {
        if (! region.open (sizeof (scope::SharedHeader), name.toRawUTF8()) || ! region.created())
            return;
        auto* h = static_cast<scope::SharedHeader*> (region.data());
        std::memset (static_cast<void*> (h), 0, sizeof (scope::SharedHeader));
        h->preHeartbeat .store (heartbeatMs);
        h->postHeartbeat.store (heartbeatMs);
        h->magic.store (magic, std::memory_order_release);
        planted = true;
    }
    ~OtherVersionSegment()
    {
        region.close();   // close() keeps the name, so unlink it here
       #if ! JUCE_WINDOWS
        if (planted) ::shm_unlink (("/" + scope::SharedRegion::processName (name.toRawUTF8())).toRawUTF8());
       #endif
    }

    juce::String      name;
    scope::SharedRegion region;
    bool              planted = false;
};

// An older magic under the 1.x name. Not 1.3.0's own 'PNS5', so a 1.3 Pre or
// Post that loads while the test holds the name doesn't attach to it.
constexpr uint32_t kOldMagic = 0x504E5334u;   // 'PNS4'

} // namespace

TEST_CASE ("Segment name: the name and the magic both come from the layout version")
{
    CHECK (juce::String (scope::kSegmentName) == juce::String (scope::kSegmentBase) + juce::String (scope::kLayoutVersion));
    CHECK (scope::segmentNameFor (scope::kLayoutVersion) == juce::String (scope::kSegmentName));
    CHECK (scope::segmentNameFor (0) == juce::String (scope::kSegmentBase));
    CHECK ((scope::kMagic >> 8) == 0x504E53u);
    CHECK ((scope::kMagic & 0xffu) == '0' + scope::kLayoutVersion);
    // Past 9 the names stay distinct: no single-digit cap.
    CHECK (scope::segmentNameFor (12) == juce::String (scope::kSegmentBase) + "12");
    CHECK (scope::segmentNameFor (12) != scope::segmentNameFor (1));
}

// macOS caps shared memory names at 31 bytes, the '/' and the NUL included
// (PSHMNAMLEN); a longer one fails to open. Test builds add a suffix.
TEST_CASE ("Segment name: test builds' names stay inside macOS's limit")
{
    constexpr juce::uint64 kMacMaxPid = 99999;   // kern.maxproc's pid range
    constexpr uint32_t kCases = 36u * 36u * 36u - 1u;   // three base-36 digits
    for (const auto* base : { scope::kSegmentName, scope::kRoleSegmentName, "PlugNspectrIPC" })
        CHECK (("/" + juce::String (base) + scope::SharedRegion::testSuffix (kMacMaxPid, kCases)).length() + 1 <= 31);
    CHECK (("/" + otherVersionName() + scope::SharedRegion::testSuffix (kMacMaxPid, kCases)).length() + 1 <= 31);
    // Distinct for distinct runs and cases.
    CHECK (scope::SharedRegion::testSuffix (12, 3) != scope::SharedRegion::testSuffix (123, 0));
    CHECK (scope::SharedRegion::testSuffix (1, 23) != scope::SharedRegion::testSuffix (12, 3));
}

TEST_CASE ("Segment name: Pre and Post open with the 1.x segment left in place")
{
    OtherVersionSegment old ("PlugNspectrIPC", kOldMagic, 0u);
    REQUIRE (old.planted);

    // Opening writes nothing a live pair of this version would notice.
    scope::Transport pre, post;
    CHECK (pre.open());
    CHECK (post.open());
    pre.close();
    post.close();
}

TEST_CASE ("Segment name: another version's plugin is seen only while it runs")
{
    // The test's clock: a beat at kNow is live, one kHeartbeatTimeoutMs old is not.
    const uint32_t kNow = 1000000u;
    auto alive = [&] { return scope::isOtherVersionAlive (scope::kHeartbeatTimeoutMs, &kNow); };
    REQUIRE_FALSE (alive());

    SUBCASE ("a live heartbeat under another (newer) version's name is a clash")
    {
        OtherVersionSegment other (otherVersionName(), kStagedMagic, kNow - 1u);
        REQUIRE (other.planted);
        CHECK (alive());
    }
    SUBCASE ("an older version counts as well as a newer one")
    {
        OtherVersionSegment older (olderVersionName(), kStagedMagic, kNow - 1u);
        REQUIRE (older.planted);
        CHECK (alive());
    }
    SUBCASE ("a live PlugNspectr 1.x pair is not a clash: Scope has its own segment")
    {
        // 1.x pairs and Scope pairs share a project (ScopeProcessor.h), so
        // 1.x's unversioned name is not one of Scope's versions.
        OtherVersionSegment old ("PlugNspectrIPC", kOldMagic, kNow - 1u);
        REQUIRE (old.planted);
        REQUIRE (juce::String (scope::kSegmentName).startsWith ("BiltroyScope"));
        CHECK_FALSE (alive());
    }
    SUBCASE ("a leftover whose heartbeats stopped is not")
    {
        OtherVersionSegment stale (otherVersionName(), kStagedMagic, kNow - scope::kHeartbeatTimeoutMs);
        REQUIRE (stale.planted);
        CHECK_FALSE (alive());
        // The same leftover, read a timeout earlier, was live: the age decides.
        const uint32_t earlier = kNow - scope::kHeartbeatTimeoutMs + 1u;
        CHECK (scope::isOtherVersionAlive (scope::kHeartbeatTimeoutMs, &earlier));
    }
}

TEST_CASE ("Segment name: Post reports a version clash only while another version runs")
{
    uint32_t now = 1000000u;
    PostProcessor post;
    post.setIpcClockForTest (&now);
    post.prepareToPlay (scopetest::kSR, 512);
    REQUIRE_FALSE (post.isPreActive());
    REQUIRE_FALSE (post.isVersionClash());
    {
        OtherVersionSegment other (otherVersionName(), kStagedMagic, now);
        REQUIRE (other.planted);
        CHECK (post.isVersionClash());

        post.setTestPreActive (true);   // a connected Pre: nothing to warn about
        CHECK_FALSE (post.isVersionClash());
        post.setTestPreActive (false);

        now += scope::kHeartbeatTimeoutMs;   // its heartbeats stopped
        CHECK_FALSE (post.isVersionClash());
    }
    CHECK_FALSE (post.isVersionClash());
    post.releaseResources();
}
