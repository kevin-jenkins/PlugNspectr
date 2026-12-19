// Biltroy Scope's wrapper: the role reaches the right processor,
// the manual setting wins and is saved, and two instances in a chain find
// their roles through the real processBlock path.

#include "doctest.h"
#include "Plugin/ScopeProcessor.h"
#include "helpers.h"
#include "case_segments.h"

#include <cstring>
#include <functional>
#include <memory>
#include <vector>

using scope::Role;
using Setting = BiltroyScopeProcessor::RoleSetting;

namespace
{
constexpr int    kBlk = 512;

struct Shared
{
    scope::RoleShared s;
    Shared() { std::memset ((void*) &s, 0, sizeof (s)); }
};

std::unique_ptr<BiltroyScopeProcessor> scopeOn (Shared& sh)
{
    auto p = std::make_unique<BiltroyScopeProcessor>();
    p->attachRoleForTest (&sh.s);
    p->prepareToPlay (scopetest::kSR, kBlk);
    return p;
}

juce::AudioBuffer<float> sineBlock (int block, float amp = 0.5f)
{
    juce::AudioBuffer<float> b (2, kBlk);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < kBlk; ++i)
            b.setSample (c, i, amp * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0
                                                       * (double) (block * kBlk + i) / scopetest::kSR));
    return b;
}

// Runs n cycles of a chain, each instance stamped with the cycle's timeline.
void runChain (std::initializer_list<BiltroyScopeProcessor*> chain, int cycles, int& block, uint32_t& ms)
{
    juce::MidiBuffer midi;
    for (int k = 0; k < cycles; ++k, ++block, ms += 11)
        for (auto* p : chain)
        {
            p->setBlockClockForTest (ms, scope::cycleStamp (true, true, (int64_t) block * kBlk, false, 0));
            auto b = sineBlock (block);
            p->processBlock (b, midi);
        }
}
} // namespace

TEST_CASE ("Scope: two instances in a chain take Pre and Post through processBlock")
{
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    int block = 0; uint32_t ms = 5000;
    CHECK (a->activeRole() == Role::Pre);       // in the order they were added
    CHECK (b->activeRole() == Role::Post);
    runChain ({ a.get(), b.get() }, 20, block, ms);
    CHECK (a->detectedRole() == Role::Unknown);   // the order not confirmed yet
    runChain ({ a.get(), b.get() }, scope::RoleDetector::kLockBlocks + 5, block, ms);
    CHECK (a->activeRole() == Role::Pre);
    CHECK (b->activeRole() == Role::Post);

    // And the other order.
    Shared sh2;
    auto c = scopeOn (sh2), d = scopeOn (sh2);
    block = 0;
    runChain ({ d.get(), c.get() }, scope::RoleDetector::kLockBlocks + 5, block, ms);
    CHECK (d->activeRole() == Role::Pre);
    CHECK (c->activeRole() == Role::Post);
}

TEST_CASE ("Scope: the first Scope takes Pre at once, passing audio through untouched")
{
    Shared sh;
    auto a = scopeOn (sh);
    CHECK (a->activeRole() == Role::Pre);   // before the host calls it, too
    juce::MidiBuffer midi;
    for (int k = 0; k < 50; ++k)
    {
        a->setBlockClockForTest (5000u + (uint32_t) k * 11u, scope::cycleStamp (true, true, (int64_t) k * kBlk, false, 0));
        auto in = sineBlock (k), b = sineBlock (k);
        a->processBlock (b, midi);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < kBlk; ++i)
                REQUIRE (b.getSample (c, i) == in.getSample (c, i));
    }
    CHECK (a->activeRole() == Role::Pre);
    CHECK (a->detectedRole() == Role::Unknown);   // it never locks alone
    CHECK (a->postProcessor().getRms().postDb <= -90.0f);
}

TEST_CASE ("Scope: a saved project reopens with the roles it had, whatever order it loads in")
{
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    int block = 0; uint32_t ms = 5000;
    runChain ({ b.get(), a.get() }, scope::RoleDetector::kLockBlocks + 5, block, ms);
    REQUIRE (b->activeRole() == Role::Pre);   // moved by the chain's order
    REQUIRE (a->activeRole() == Role::Post);
    juce::MemoryBlock savedA, savedB;
    a->getStateInformation (savedA);
    b->getStateInformation (savedB);

    // Reopened: the host loads A, then B, as it added them.
    Shared sh2;
    BiltroyScopeProcessor a2, b2;
    a2.attachRoleForTest (&sh2.s); b2.attachRoleForTest (&sh2.s);
    a2.setStateInformation (savedA.getData(), (int) savedA.getSize());
    b2.setStateInformation (savedB.getData(), (int) savedB.getSize());
    a2.prepareToPlay (scopetest::kSR, kBlk);
    b2.prepareToPlay (scopetest::kSR, kBlk);
    CHECK (a2.activeRole() == Role::Post);
    CHECK (b2.activeRole() == Role::Pre);
    CHECK (a2.roleSetting() == Setting::Auto);

    // A host that prepares both before it restores them.
    Shared sh3;
    BiltroyScopeProcessor a3, b3;
    a3.attachRoleForTest (&sh3.s); b3.attachRoleForTest (&sh3.s);
    a3.prepareToPlay (scopetest::kSR, kBlk);
    b3.prepareToPlay (scopetest::kSR, kBlk);
    a3.setStateInformation (savedA.getData(), (int) savedA.getSize());
    b3.setStateInformation (savedB.getData(), (int) savedB.getSize());
    CHECK (a3.activeRole() == Role::Post);
    CHECK (b3.activeRole() == Role::Pre);

    // Saved again by a host that never activated it: the role it was loaded
    // with goes back out.
    BiltroyScopeProcessor idle;
    idle.setStateInformation (savedA.getData(), (int) savedA.getSize());
    juce::MemoryBlock again;
    idle.getStateInformation (again);
    Shared sh4;
    BiltroyScopeProcessor a4;
    a4.attachRoleForTest (&sh4.s);
    a4.setStateInformation (again.getData(), (int) again.getSize());
    a4.prepareToPlay (scopetest::kSR, kBlk);
    CHECK (a4.activeRole() == Role::Post);   // alone, but its saved role
}

TEST_CASE ("Scope: a project saved with one Scope set by hand reopens with one of each once it's back on Auto")
{
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);   // A Pre, B Post
    a->setRoleSetting (Setting::Post);
    b->setRoleSetting (Setting::Pre);          // the user swaps them by hand...
    b->setRoleSetting (Setting::Auto);         // ...and gives B back to Auto: it stays Pre
    REQUIRE (b->activeRole() == Role::Pre);
    juce::MemoryBlock savedA, savedB;
    a->getStateInformation (savedA);
    b->getStateInformation (savedB);

    Shared sh2;
    BiltroyScopeProcessor a2, b2;
    a2.attachRoleForTest (&sh2.s); b2.attachRoleForTest (&sh2.s);
    a2.setStateInformation (savedA.getData(), (int) savedA.getSize());
    b2.setStateInformation (savedB.getData(), (int) savedB.getSize());
    a2.prepareToPlay (scopetest::kSR, kBlk);
    b2.prepareToPlay (scopetest::kSR, kBlk);
    REQUIRE (a2.activeRole() == Role::Post);   // by hand
    CHECK (b2.activeRole() == Role::Pre);
    a2.setRoleSetting (Setting::Auto);
    CHECK (a2.activeRole() == Role::Post);     // not a second Pre
    CHECK (b2.activeRole() == Role::Pre);
}

TEST_CASE ("Scope: a Scope added before the first one swaps the two once the order shows")
{
    Shared sh;
    auto a = scopeOn (sh);
    int block = 0; uint32_t ms = 5000;
    runChain ({ a.get() }, 100, block, ms);
    REQUIRE (a->activeRole() == Role::Pre);
    auto b = scopeOn (sh);
    CHECK (b->activeRole() == Role::Post);      // it sees the Pre there
    runChain ({ b.get(), a.get() }, scope::RoleDetector::kLockBlocks + 5, block, ms);
    CHECK (b->activeRole() == Role::Pre);
    CHECK (a->activeRole() == Role::Post);
}

TEST_CASE ("Scope: the Post role runs Post's engines on the block")
{
    Shared sh;
    auto a = scopeOn (sh);
    a->setRoleSetting (Setting::Post);
    a->postProcessor().setTestPreActive (true);
    juce::MidiBuffer midi;
    for (int k = 0; k < 200; ++k)
    {
        a->setBlockClockForTest (5000u + (uint32_t) k * 11u, 0);
        auto b = sineBlock (k);
        a->processBlock (b, midi);
    }
    CHECK (a->postProcessor().getRms().postDb > -10.0f);   // a 0.5 sine is -9 dBFS RMS
}

TEST_CASE ("Scope: the manual role wins over detection, and Auto gives it back")
{
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    int block = 0; uint32_t ms = 5000;
    runChain ({ a.get(), b.get() }, scope::RoleDetector::kLockBlocks + 5, block, ms);
    REQUIRE (b->activeRole() == Role::Post);

    b->setRoleSetting (Setting::Pre);
    CHECK (b->activeRole() == Role::Pre);
    CHECK (b->detectedRole() == Role::Post);
    b->setRoleSetting (Setting::Auto);
    CHECK (b->activeRole() == Role::Post);

    // Set before anything is detected: it applies at once, on a lone Scope
    // too, and stays while it runs.
    Shared sh2;
    auto lone = scopeOn (sh2);
    lone->setRoleSetting (Setting::Post);
    CHECK (lone->activeRole() == Role::Post);
    int block2 = 0;
    runChain ({ lone.get() }, 50, block2, ms);
    CHECK (lone->activeRole() == Role::Post);
}

TEST_CASE ("Scope: the role setting is saved with the project and restored")
{
    for (auto s : { Setting::Auto, Setting::Pre, Setting::Post })
    {
        CAPTURE ((int) s);
        Shared sh;
        auto a = scopeOn (sh);
        a->setRoleSetting (s);
        juce::MemoryBlock mb;
        a->getStateInformation (mb);

        Shared sh2;
        auto b = scopeOn (sh2);
        b->setRoleSetting (s == Setting::Pre ? Setting::Post : Setting::Pre);   // something else first
        b->setStateInformation (mb.getData(), (int) mb.getSize());
        CHECK (b->roleSetting() == s);
    }
}

TEST_CASE ("Scope: the wrapped Post state round-trips inside the Scope state")
{
    Shared sh;
    auto a = scopeOn (sh);
    a->postProcessor().setChannelMode (PostProcessor::ChanSide);
    juce::MemoryBlock mb;
    a->getStateInformation (mb);

    Shared sh2;
    auto b = scopeOn (sh2);
    REQUIRE (b->postProcessor().getChannelMode() != PostProcessor::ChanSide);
    b->setStateInformation (mb.getData(), (int) mb.getSize());
    CHECK (b->postProcessor().getChannelMode() == PostProcessor::ChanSide);

    // A blob that isn't a Scope state changes nothing.
    const char junk[] = "not a state";
    b->setRoleSetting (Setting::Pre);
    b->setStateInformation (junk, (int) sizeof (junk));
    CHECK (b->roleSetting() == Setting::Pre);
}

TEST_CASE ("Scope: a third instance stays idle and passes audio through")
{
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh), c = scopeOn (sh);
    int block = 0; uint32_t ms = 5000;
    runChain ({ a.get(), b.get() }, 3, block, ms);
    runChain ({ a.get(), c.get(), b.get() }, scope::RoleDetector::kLockBlocks + 5, block, ms);
    CHECK (c->activeRole() == Role::Idle);
    CHECK (a->activeRole() == Role::Pre);
    CHECK (b->activeRole() == Role::Post);

    juce::MidiBuffer midi;
    auto in = sineBlock (block), out = sineBlock (block);
    c->setBlockClockForTest (ms, scope::cycleStamp (true, true, (int64_t) block * kBlk, false, 0));
    c->processBlock (out, midi);
    for (int i = 0; i < kBlk; ++i) REQUIRE (out.getSample (0, i) == in.getSample (0, i));
}

TEST_CASE ("Scope: a bypassed upstream Scope still counts as upstream")
{
    // Hosts that bypass through the plugin call processBlockBypassed: it
    // stamps, so detection is the same as when it processes.
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    juce::MidiBuffer midi;
    for (int k = 0; k < scope::RoleDetector::kLockBlocks + 5; ++k)
    {
        const auto stamp = scope::cycleStamp (true, true, (int64_t) k * kBlk, false, 0);
        auto x = sineBlock (k), y = sineBlock (k);
        a->setBlockClockForTest (5000u + (uint32_t) k * 11u, stamp);
        a->processBlockBypassed (x, midi);
        b->setBlockClockForTest (5000u + (uint32_t) k * 11u, stamp);
        b->processBlock (y, midi);
    }
    CHECK (a->activeRole() == Role::Pre);
    CHECK (b->activeRole() == Role::Post);
}

TEST_CASE ("Scope: a third instance stays idle even when set by hand")
{
    // Forcing it would make a second Post beside the pair's.
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh), c = scopeOn (sh);
    int block = 0; uint32_t ms = 5000;
    runChain ({ a.get(), b.get(), c.get() }, 5, block, ms);
    c->setRoleSetting (Setting::Post);
    runChain ({ a.get(), b.get(), c.get() }, 1, block, ms);
    CHECK (c->activeRole() == Role::Idle);
}

TEST_CASE ("Scope: leaving the Post role resets Post's listen fades")
{
    // Post stops being called when the role moves; coming back must start
    // from Post's own audio again, not from where the fade was frozen.
    Shared sh;
    auto a = scopeOn (sh);
    a->setRoleSetting (Setting::Post);
    a->postProcessor().setNullActive (true);
    a->postProcessor().setNullListen (true);
    juce::MidiBuffer midi;
    int k = 0;
    auto run = [&] (int n) { for (int i = 0; i < n; ++i, ++k) { a->setBlockClockForTest (5000u + (uint32_t) k * 11u, 0); auto b = sineBlock (k); a->processBlock (b, midi); } };
    run (40);                               // listening: no Pre, so the difference is silence
    a->setRoleSetting (Setting::Pre);
    run (1);
    a->setRoleSetting (Setting::Post);
    k = 7;                                  // a block that doesn't start on a zero crossing
    auto in = sineBlock (k), out = sineBlock (k);
    a->setBlockClockForTest (9000u, 0);
    a->processBlock (out, midi);
    float inPeak = 0.0f, diff = 0.0f;
    for (int i = 0; i < 16; ++i)
    {
        inPeak = juce::jmax (inPeak, std::abs (in.getSample (0, i)));
        diff   = juce::jmax (diff,   std::abs (out.getSample (0, i) - in.getSample (0, i)));
    }
    REQUIRE (inPeak > 0.1f);
    CHECK (diff < 0.03f);                   // Post's audio, fading toward the difference
}

TEST_CASE ("Scope: leaving the Post role while listening fades, no click")
{
    // A mixer listening to the difference when the role moves (a reorder,
    // or set by hand) hears Post's output fade into the new role's over
    // ~10 ms, not a one-sample cut.
    Shared sh;
    auto a = scopeOn (sh);
    a->setRoleSetting (Setting::Post);
    a->postProcessor().setNullActive (true);
    a->postProcessor().setNullListen (true);
    juce::MidiBuffer midi;
    int k = 0;
    juce::AudioBuffer<float> last;
    auto run = [&] { a->setBlockClockForTest (5000u + (uint32_t) k * 11u, 0); auto b = sineBlock (k++); a->processBlock (b, midi); return b; };
    for (int i = 0; i < 40; ++i) last = run();   // listening: no Pre, so the difference is silence
    REQUIRE (last.getMagnitude (0, kBlk - 16, 16) < 1.0e-4f);

    a->setRoleSetting (Setting::Pre);
    const auto in  = sineBlock (k);
    const auto out = run();
    const int fade = juce::roundToInt (0.010 * scopetest::kSR);
    REQUIRE (fade < kBlk);
    // Starts from where Post was (silence) and ramps up, never jumping.
    CHECK (std::abs (out.getSample (0, 0)) < 0.01f);
    float maxStep = 0.0f;
    for (int i = 1; i < kBlk; ++i)
        maxStep = juce::jmax (maxStep, std::abs (out.getSample (0, i) - out.getSample (0, i - 1)));
    const float sineStep = 0.5f * (float) (2.0 * juce::MathConstants<double>::pi * 1000.0 / scopetest::kSR);
    CHECK (maxStep < sineStep * 1.2f);
    // And after the fade, the new role's audio, exactly.
    for (int i = fade; i < kBlk; ++i)
        REQUIRE (out.getSample (0, i) == in.getSample (0, i));
    const auto in2 = sineBlock (k);
    const auto out2 = run();
    for (int i = 0; i < kBlk; ++i)
        REQUIRE (out2.getSample (1, i) == in2.getSample (1, i));
}

// The sine sweep end to end: the Pre role plays the sweep Post's command asks
// for, over the real shared-memory segment, through an EQ, and the Post role
// records and analyses it.
TEST_CASE ("Scope: a sweep from the Pre role through an EQ is measured by the Post role")
{
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    a->setRoleSetting (Setting::Pre);
    b->setRoleSetting (Setting::Post);
    auto& post = b->postProcessor();
    post.setSweepLength (0);
    post.setSweepMeasuring (true);
    post.postCommand (post.withSweepCommand (scope::CmdBlock {}));   // as the editor sends it

    const auto bell = scopetest::Biquad::peak (scopetest::kSR, 1000.0, 1.0, 6.0);
    scopetest::Biquad eq[2] = { bell, bell };
    const auto plan = scope::sweep::planFor (scopetest::kSR, scope::sweep::kLengths[0].seconds);
    juce::MidiBuffer midi;
    float progressSeen = 0.0f;
    for (int k = 0; k < 3 * plan.cycleSamples / kBlk && post.sweepCaptures() == 0u; ++k)
    {
        const uint32_t ms = 5000u + (uint32_t) k * 11u;
        juce::AudioBuffer<float> buf (2, kBlk);
        buf.clear();
        a->setBlockClockForTest (ms, 0);
        a->processBlock (buf, midi);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < kBlk; ++i)
                buf.setSample (c, i, eq[c].process (buf.getSample (c, i)));
        b->setBlockClockForTest (ms, 0);
        b->processBlock (buf, midi);
        progressSeen = std::max (progressSeen, post.getSweepProgress());
    }
    REQUIRE (post.sweepCaptures() >= 1u);
    CHECK (progressSeen > 0.9f);
    scope::SweepResult r;
    REQUIRE (post.analyseSweep (r));
    double worst = 0.0;
    for (size_t i = 0; i < r.freqHz.size(); ++i)
        worst = std::max (worst, std::abs (r.linearDb ((int) i) - bell.magDb (r.freqHz[i], scopetest::kSR)));
    INFO ("worst " << worst << " dB");
    CHECK (worst < 0.2);
}

//==============================================================================
// Scope releases both of its processors; both keep their segments, since
// the editor may still be reading them.
TEST_CASE ("Scope: releaseResources keeps both roles' IPC segments mapped")
{
    BiltroyScopeProcessor s;
    s.prepareToPlay (scopetest::kSR, 256);
    REQUIRE (s.preProcessor().ipcOpenForTest());
    REQUIRE (s.postProcessor().ipcOpenForTest());
    s.releaseResources();
    CHECK (s.preProcessor().ipcOpenForTest());
    CHECK (s.postProcessor().ipcOpenForTest());
}

//==============================================================================
// Test cases don't share live IPC state, and liveness runs on the test's
// clock, so the suites pass under load and beside a parallel copy.

// Each subcase runs the case again from the top, as doctest does, so the
// second sees what the first left in its segment, were it still the same one.
TEST_CASE ("Test isolation: a test case never meets the IPC state another left")
{
    static juce::String firstName;
    SUBCASE ("one case leaves a Pre claimed, beating, and a tone commanded")
    {
        scope::Transport t;
        REQUIRE (t.open());
        REQUIRE (t.claimPre (7u, scope::kHeartbeatTimeoutMs));
        t.preHeartbeat();
        scope::CmdBlock c {};
        c.testToneActive = 1u;
        REQUIRE (t.writeCommand (c));
        firstName = scope::SharedRegion::processName (scope::kSegmentName);
        // Kept open past the case, as a processor a test leaks would be.
        static scope::Transport leaked;
        REQUIRE (leaked.open());
    }
    SUBCASE ("the next finds a segment of its own, as a host's first plugin would")
    {
        REQUIRE (firstName.isNotEmpty());
        CHECK (scope::SharedRegion::processName (scope::kSegmentName) != firstName);
        scope::Transport t;
        REQUIRE (t.open());
        CHECK (t.header()->preOwner.load() == 0u);
        CHECK_FALSE (t.isPreAlive (scope::kHeartbeatTimeoutMs));
        scope::CmdBlock c {};
        REQUIRE (t.readCommand (c));
        CHECK (c.testToneActive == 0u);
        CHECK (t.claimPre (8u, scope::kHeartbeatTimeoutMs));
    }
}

// The listener, as doctest calls it when a case starts and when it runs
// again for a subcase: the names move on, and (POSIX) the names earlier
// cases created are gone.
TEST_CASE ("Test isolation: a new test case gets new segment names")
{
    const auto* opts = doctest::getContextOptions();
    REQUIRE (opts->currentTest != nullptr);
    scopetest::CaseSegments listener (*opts);
    using Event = void (scopetest::CaseSegments::*) (const doctest::TestCaseData&);
    for (Event event : { &scopetest::CaseSegments::test_case_start, &scopetest::CaseSegments::test_case_reenter })
    {
        const auto before = scope::SharedRegion::processName (scope::kSegmentName);
        scope::Transport t;
        REQUIRE (t.open());
        (listener.*event) (*opts->currentTest);
        CHECK (scope::SharedRegion::processName (scope::kSegmentName) != before);
       #if ! JUCE_WINDOWS
        const int fd = ::shm_open (("/" + before).toRawUTF8(), O_RDONLY, 0);
        CHECK (fd < 0);
        if (fd >= 0) ::close (fd);
       #endif
    }
}

// Pre's heartbeat ages on the block clock the test sets, as Post sees it: a
// stalled machine (wall clock running on) doesn't lose the link, and a
// silent Pre (block clock running on) does.
TEST_CASE ("Test isolation: the Pre link lives on the test's block clock, not the wall clock")
{
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    a->setRoleSetting (Setting::Pre);
    b->setRoleSetting (Setting::Post);
    juce::MidiBuffer midi;
    auto block = [&] (BiltroyScopeProcessor& p, uint32_t ms)
    {
        juce::AudioBuffer<float> buf (2, kBlk);
        buf.clear();
        p.setBlockClockForTest (ms, 0);
        p.processBlock (buf, midi);
    };
    const uint32_t t0 = 5000u;
    block (*a, t0);
    block (*b, t0);
    CHECK (b->postProcessor().isPreActive());

    // Pre goes quiet; Post's blocks run on to just inside the timeout...
    block (*b, t0 + scope::kHeartbeatTimeoutMs - 1u);
    CHECK (b->postProcessor().isPreActive());
    // ...and past it: the link is lost, whatever the wall clock did.
    block (*b, t0 + scope::kHeartbeatTimeoutMs);
    CHECK_FALSE (b->postProcessor().isPreActive());
    // Pre beats again: back.
    block (*a, t0 + scope::kHeartbeatTimeoutMs);
    CHECK (b->postProcessor().isPreActive());
}

namespace
{
// One block through `p` on the shared role segment; true if it took a slot.
bool holdsSlot (BiltroyScopeProcessor& p, const scope::RoleShared& shared)
{
    p.setBlockClockForTest (100000, 1);
    juce::AudioBuffer<float> b (2, kBlk);
    b.clear();
    juce::MidiBuffer m;
    p.processBlock (b, m);
    return shared.slots[0].id.load() != 0u || shared.slots[1].id.load() != 0u;
}
}

TEST_CASE ("Scope: a role segment its creator never stamped is stamped by the next instance")
{
    // Another instance made the role segment and died before stamping it.
    scope::SharedRegion planted;
    REQUIRE (planted.open (sizeof (scope::RoleShared), scope::kRoleSegmentName));
    REQUIRE (planted.created());
    auto* shared = static_cast<scope::RoleShared*> (planted.data());

    BiltroyScopeProcessor p;
    p.prepareToPlay (scopetest::kSR, kBlk);
    CHECK (p.roleSegmentOpenForTest());
    CHECK (shared->magic.load() == scope::kRoleMagic);
    CHECK (holdsSlot (p, *shared));
}

TEST_CASE ("Scope: a role segment with another magic is closed and tried again on the next prepareToPlay")
{
    scope::SharedRegion planted;
    REQUIRE (planted.open (sizeof (scope::RoleShared), scope::kRoleSegmentName));
    REQUIRE (planted.created());
    auto* shared = static_cast<scope::RoleShared*> (planted.data());
    shared->magic.store (0xdeadbeefu);

    BiltroyScopeProcessor p;
    p.prepareToPlay (scopetest::kSR, kBlk);
    CHECK_FALSE (p.roleSegmentOpenForTest());
    CHECK (shared->magic.load() == 0xdeadbeefu);

    shared->magic.store (scope::kRoleMagic);
    p.prepareToPlay (scopetest::kSR, kBlk);
    CHECK (p.roleSegmentOpenForTest());
    CHECK (holdsSlot (p, *shared));
}

// The plugin's processing cost, through the real processBlock path:
// Pre stamps its block's end into the shared segment, Post reads it at the
// start of its block. The clock and threads are the test's.
namespace
{
// Moves on by `step` ticks at every reading, so a stamp taken at the wrong
// point in a block reads differently from one taken at the right point.
struct FakeCpuClock final : scope::cpu::Clock
{
    mutable int64_t ticks = 0;
    int64_t step = 0;
    scope::cpu::ThreadKey thread { 1, 10 };
    scope::cpu::Moment now() const override { const auto t = ticks; ticks += step; return { t, thread }; }
    double ticksPerSecond() const override { return 1.0e6; }
};

struct TimedChain
{
    std::vector<BiltroyScopeProcessor*> order;   // in the host's call order
    BiltroyScopeProcessor* pre = nullptr;        // whose thread is preThread
    FakeCpuClock clock;
    int64_t pluginTicks = 2000;                  // after each Scope set to Pre
    scope::cpu::ThreadKey preThread { 1, 10 }, postThread { 1, 10 };
    bool stamps = true;                          // the host gives a timeline position

    void run (int cycles)
    {
        juce::MidiBuffer midi;
        for (int k = 0; k < cycles; ++k)
        {
            const uint32_t ms = 5000u + (uint32_t) k * 11u;
            const uint64_t stamp = stamps ? scope::cycleStamp (true, true, (int64_t) k * kBlk, false, 0) : 0;
            clock.ticks = 1000000 + (int64_t) k * 20000;
            for (auto* p : order)
            {
                const bool isPre = p->roleSetting() == Setting::Pre;
                clock.thread = isPre ? preThread : postThread;
                p->setCpuClockForTest (clock);
                p->setBlockClockForTest (ms, stamp);
                auto b = sineBlock (k);
                p->processBlock (b, midi);
                if (isPre) clock.ticks += pluginTicks;
            }
        }
    }
};

std::unique_ptr<BiltroyScopeProcessor> scopeAs (Shared& sh, Setting s)
{
    auto p = scopeOn (sh);
    p->setRoleSetting (s);
    return p;
}

scope::cpu::Meter::Reading postReading (BiltroyScopeProcessor& post) { return post.postProcessor().cpuMeter().read(); }
} // namespace

TEST_CASE ("Scope: Post reads the plugin's time from the end of Pre's block, as a share of the buffer")
{
    Shared sh;
    auto pre = scopeAs (sh, Setting::Pre), post = scopeAs (sh, Setting::Post);
    TimedChain c;
    c.order = { pre.get(), post.get() };
    c.clock.step = 500;   // each reading of the clock is 500 ticks later
    c.run (40);
    const auto r = postReading (*post);
    REQUIRE (r.state == scope::cpu::Meter::State::Measuring);
    // Pre reads the clock at its start and its end: its stamp is the end,
    // 500 ticks after the start, so the gap is the plugin's 2000 plus the
    // 500 the end reading moved the clock on by.
    const double budgetTicks = 1.0e6 * kBlk / scopetest::kSR;   // 10667 ticks
    CHECK (r.typical == doctest::Approx (2500.0 / budgetTicks));
    CHECK (r.peak    == doctest::Approx (2500.0 / budgetTicks));
}

TEST_CASE ("Scope: Pre and Post on different threads read as can't measure, with no number")
{
    Shared sh;
    auto pre = scopeAs (sh, Setting::Pre), post = scopeAs (sh, Setting::Post);
    TimedChain c;
    c.order = { pre.get(), post.get() };
    c.preThread = { 1, 11 };
    c.run (40);
    const auto r = postReading (*post);
    CHECK (r.state == scope::cpu::Meter::State::Parallel);
    CHECK (r.blocks == 0);
}

TEST_CASE ("Scope: roles set the wrong way round read as can't confirm, not the time between cycles")
{
    // Post is called before Pre each cycle: the Pre end it reads is the
    // previous cycle's, and the cycle stamps say so.
    Shared sh;
    auto pre = scopeAs (sh, Setting::Pre), post = scopeAs (sh, Setting::Post);
    TimedChain c;
    c.order = { post.get(), pre.get() };
    c.run (40);
    const auto r = postReading (*post);
    CHECK (r.state == scope::cpu::Meter::State::Unconfirmed);
    CHECK (r.blocks == 0);
}

TEST_CASE ("Scope: a host with no timeline or host time can't be measured, not guessed")
{
    Shared sh;
    auto pre = scopeAs (sh, Setting::Pre), post = scopeAs (sh, Setting::Post);
    TimedChain c;
    c.order = { pre.get(), post.get() };
    c.stamps = false;
    c.run (40);
    const auto r = postReading (*post);
    CHECK (r.state == scope::cpu::Meter::State::Unconfirmed);
    CHECK (r.blocks == 0);
}

TEST_CASE ("Scope: a second Pre, turned away, stamps nothing")
{
    // Its own role slots, the same IPC segment: it finds the first Pre
    // owning the segment and sends nothing, so it must not stamp either.
    Shared sh, other;
    auto pre = scopeAs (sh, Setting::Pre), post = scopeAs (sh, Setting::Post);
    auto second = scopeAs (other, Setting::Pre);
    TimedChain c;
    c.order = { pre.get(), second.get(), post.get() };
    c.pluginTicks = 1000;   // after each Pre: 2000 in all between the first Pre and Post
    c.run (40);
    REQUIRE (second->preProcessor().isIdle());
    const auto r = postReading (*post);
    REQUIRE (r.state == scope::cpu::Meter::State::Measuring);
    const double budgetTicks = 1.0e6 * kBlk / scopetest::kSR;
    CHECK (r.typical == doctest::Approx (2000.0 / budgetTicks));
}

TEST_CASE ("Scope: Pre and Post on tracks the host names differently read as can't measure")
{
    Shared sh;
    auto pre = scopeAs (sh, Setting::Pre), post = scopeAs (sh, Setting::Post);
    juce::AudioProcessor::TrackProperties vocal, bus;
    vocal.name = juce::String ("Vocal");
    bus.name = juce::String ("Vocal bus");
    pre->updateTrackProperties (vocal);
    post->updateTrackProperties (bus);
    TimedChain c;
    c.order = { pre.get(), post.get() };
    c.run (40);
    CHECK (postReading (*post).state == scope::cpu::Meter::State::OtherTracks);
    CHECK (postReading (*post).blocks == 0);

    // The same name: one track, measured.
    post->updateTrackProperties (vocal);
    post->postProcessor().cpuMeter().reset();
    c.run (40);
    CHECK (postReading (*post).state == scope::cpu::Meter::State::Measuring);
}

//==============================================================================
// Cubase with a plugin of some latency between the Scopes: the later
// insert's timeline is behind by that latency, the host's time for the
// cycle is the same for both, and the block size varies.
namespace
{
struct CubaseChain
{
    BiltroyScopeProcessor* first = nullptr;   // upstream insert
    BiltroyScopeProcessor* second = nullptr;  // after the plugin
    int64_t shift = -67;                      // the second's timeline, against the first's
    std::vector<int> sizes { 512, 384, 448, 256 };
    FakeCpuClock clock;
    int64_t pos = 0, k = 0;
    uint64_t ns = 7'000'000'000ull;
    bool shiftedHost = true;   // the Scopes know the host shifts later inserts back

    void run (int cycles)
    {
        juce::MidiBuffer midi;
        for (int c = 0; c < cycles; ++c, ++k)
        {
            const int n = sizes[(size_t) k % sizes.size()];
            const uint32_t ms = 5000u + (uint32_t) k * 11u;
            clock.ticks = 1000000 + k * 20000;
            for (auto* p : { first, second })
            {
                juce::AudioPlayHead::PositionInfo info;
                info.setIsPlaying (true);
                info.setTimeInSamples (pos + (p == second ? shift : 0));
                info.setHostTimeNs (ns);
                p->setCpuClockForTest (clock);
                p->setShiftedTimelinesForTest (shiftedHost);
                p->setBlockPositionForTest (ms, info);
                juce::AudioBuffer<float> b (2, n);
                b.clear();
                p->processBlock (b, midi);
                if (p == first) clock.ticks += 2000;   // the plugin
            }
            pos += n;
            ns += (uint64_t) n * 20'833ull;
        }
    }
};
} // namespace

TEST_CASE ("Scope: in Cubase with a latent plugin between them, Auto roles lock and Plugin CPU measures")
{
    for (int64_t shift : { -67, -1, -255 })
    {
        CAPTURE (shift);
        Shared sh;
        auto a = scopeOn (sh), b = scopeOn (sh);
        CubaseChain c;
        c.first = a.get(); c.second = b.get(); c.shift = shift;
        c.run (scope::RoleDetector::kLockBlocks + 10);
        CHECK (a->activeRole() == Role::Pre);
        CHECK (b->activeRole() == Role::Post);
        c.run (2 * scope::cpu::Meter::kMinBlocks);
        const auto r = postReading (*b);
        CHECK (r.state == scope::cpu::Meter::State::Measuring);
        CHECK (r.blocks > 0);
    }
    // Any other host: as before, nothing pairs the shifted timelines.
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    CubaseChain c;
    c.first = a.get(); c.second = b.get(); c.shiftedHost = false;
    c.run (scope::RoleDetector::kLockBlocks + 10 + 2 * scope::cpu::Meter::kMinBlocks);
    CHECK (a->detectedRole() == Role::Unknown);
    CHECK (b->detectedRole() == Role::Unknown);
}

//==============================================================================
// Cubase with a plugin whose latency is more than a block between the Scopes
// (a linear-phase EQ): the later insert's timeline is behind by the latency,
// so no timelines pair, and ASIO-Guard varies the block size. The roles come
// from the audio: the Scope whose input arrives later is Post. Plugin CPU
// then pairs Pre's block with the Post block after it on the same thread.
namespace
{
// Music-like material: noise in bursts of random length and level, with
// gaps, so the two Scopes' envelopes have one clear best match.
std::vector<float> burstyNoise (int n, uint32_t seed)
{
    std::vector<float> x ((size_t) n);
    juce::Random r ((juce::int64) seed);
    int left = 0;
    float level = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        if (left-- <= 0)
        {
            left  = 480 + r.nextInt (9600);                              // 10..210 ms
            level = r.nextFloat() < 0.25f ? 0.0f : 0.05f + 0.5f * r.nextFloat();
        }
        x[(size_t) i] = level * (2.0f * r.nextFloat() - 1.0f);
    }
    return x;
}

struct LatentChain
{
    BiltroyScopeProcessor* first  = nullptr;   // called first each cycle
    BiltroyScopeProcessor* second = nullptr;   // called after the plugin
    int latency = 3344;                        // samples between them (Pro-Q 4 Low at 48 kHz)
    std::vector<int> sizes { 2048, 1024, 2048, 1536, 512, 2048 };   // ASIO-Guard: the block size varies
    bool hostTimePerInsert = false;            // the host's time differs between the two inserts
    bool shifted = true;                       // the host shifts later inserts back (Cubase)
    bool playing = true;                       // stopped: no timeline, no host time
    std::vector<float> in;                     // what reaches the first
    std::function<float (int64_t)> intoSecond; // what reaches the second, by sample
    std::function<bool (int64_t)> secondSkipped;   // the host doesn't call the second at this cycle
    FakeCpuClock clock;
    int64_t pos = 0, k = 0;
    uint64_t ns = 7'000'000'000ull;

    LatentChain() : in (burstyNoise (48000 * 30, 7))
    {
        intoSecond = [this] (int64_t t) { return t >= latency ? 0.7f * in[(size_t) (t - latency)] : 0.0f; };
    }

    void run (double seconds)
    {
        juce::MidiBuffer midi;
        const int64_t end = pos + (int64_t) (seconds * scopetest::kSR);
        while (pos < end)
        {
            const int n = sizes[(size_t) (k++ % (int64_t) sizes.size())];
            const uint32_t ms = 5000u + (uint32_t) (pos * 1000 / (int64_t) scopetest::kSR);
            clock.ticks = 1000000 + k * 50000;
            for (auto* p : { first, second })
            {
                const bool later = p == second;
                if (later && secondSkipped && secondSkipped (pos)) continue;
                juce::AudioPlayHead::PositionInfo info;
                info.setIsPlaying (playing);
                if (playing)
                {
                    info.setTimeInSamples (pos - (later && shifted ? latency : 0));
                    info.setHostTimeNs (ns + (later && hostTimePerInsert ? 3000u : 0u));
                }
                p->setCpuClockForTest (clock);
                p->setShiftedTimelinesForTest (shifted);
                p->setBlockPositionForTest (ms, info);
                juce::AudioBuffer<float> b (2, n);
                for (int i = 0; i < n; ++i)
                {
                    const float v = later ? intoSecond (pos + i) : in[(size_t) (pos + i)];
                    b.setSample (0, i, v);
                    b.setSample (1, i, v);
                }
                p->processBlock (b, midi);
                if (! later) clock.ticks += 2000;   // the plugin
            }
            pos += n;
            ns += (uint64_t) n * 20'833ull;
        }
    }
};
} // namespace

TEST_CASE ("Scope: in Cubase with more than a block of latency between them, the audio locks the roles and Plugin CPU measures")
{
    for (int latency : { 3344, 10031 })            // Pro-Q 4 linear phase, Low and High, at 48 kHz
        for (bool perInsert : { false, true })
        {
            CAPTURE (latency); CAPTURE (perInsert);
            Shared sh;
            auto a = scopeOn (sh), b = scopeOn (sh);
            LatentChain c;
            c.first = a.get(); c.second = b.get();
            c.latency = latency; c.hostTimePerInsert = perInsert;
            c.run (12.0);
            CHECK (a->activeRole() == Role::Pre);
            CHECK (b->activeRole() == Role::Post);
            c.run (1.0);
            const auto r = postReading (*b);
            CHECK (r.state == scope::cpu::Meter::State::Measuring);
            CHECK (r.blocks > 0);
        }
}

TEST_CASE ("Scope: with the chain the other way round, the audio locks the roles the other way")
{
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    LatentChain c;
    c.first = b.get(); c.second = a.get();
    c.run (12.0);
    CHECK (b->activeRole() == Role::Pre);
    CHECK (a->activeRole() == Role::Post);
}

TEST_CASE ("Scope: the audio never locks roles it can't tell apart")
{
    SUBCASE ("silence")
    {
        Shared sh;
        auto a = scopeOn (sh), b = scopeOn (sh);
        LatentChain c;
        c.first = a.get(); c.second = b.get();
        std::fill (c.in.begin(), c.in.end(), 0.0f);
        c.run (10.0);
        CHECK (a->detectedRole() == Role::Unknown);
        CHECK (b->detectedRole() == Role::Unknown);
    }
    SUBCASE ("a plugin whose output shares nothing with its input")
    {
        Shared sh;
        auto a = scopeOn (sh), b = scopeOn (sh);
        LatentChain c;
        c.first = a.get(); c.second = b.get();
        const auto other = burstyNoise (48000 * 30, 99);
        c.intoSecond = [&other] (int64_t t) { return other[(size_t) t]; };
        c.run (10.0);
        CHECK (a->detectedRole() == Role::Unknown);
        CHECK (b->detectedRole() == Role::Unknown);
    }
    SUBCASE ("a loop whose period is twice the latency: as late one way as the other")
    {
        Shared sh;
        auto a = scopeOn (sh), b = scopeOn (sh);
        LatentChain c;
        c.first = a.get(); c.second = b.get();
        const int period = 2 * c.latency;
        for (size_t i = 0; i < c.in.size(); ++i)
            c.in[i] = c.in[i % (size_t) period];
        c.run (10.0);
        CHECK (a->activeRole() != Role::Post);   // never inverted
        CHECK (b->activeRole() != Role::Pre);
        CHECK (a->detectedRole() == Role::Unknown);
    }
    SUBCASE ("latency under half a block: the timeline's to decide, not the audio's")
    {
        Shared sh;
        auto a = scopeOn (sh), b = scopeOn (sh);
        LatentChain c;
        c.first = a.get(); c.second = b.get();
        c.latency = 300;
        c.sizes = { 2048 };
        c.hostTimePerInsert = true;   // so the 2.0.1 timeline rule can't pair them either
        c.run (10.0);
        CHECK (a->detectedRole() == Role::Unknown);
        CHECK (b->detectedRole() == Role::Unknown);
    }
}

namespace
{
// A beat: a decaying noise hit every `period` samples, its level a little
// different each time, as a drum loop is.
std::vector<float> beat (int n, int period, uint32_t seed)
{
    std::vector<float> x ((size_t) n);
    juce::Random r ((juce::int64) seed);
    float level = 0.5f;
    for (int i = 0; i < n; ++i)
    {
        const int k = i % period;
        if (k == 0) level = 0.4f + 0.2f * r.nextFloat();
        x[(size_t) i] = level * std::exp (-(float) k / 2400.0f) * (2.0f * r.nextFloat() - 1.0f);
    }
    return x;
}
} // namespace

TEST_CASE ("Scope: a beat that repeats inside the range never locks the roles the wrong way round")
{
    // A linear-phase EQ at Very High (395 ms) and at Maximum (1.5 s), a beat
    // every 500 ms: the beat before matches as well as the true one.
    for (int latency : { 18960, 72440, 100000 })   // the last past the range
    {
        CAPTURE (latency);
        Shared sh;
        auto a = scopeOn (sh), b = scopeOn (sh);
        LatentChain c;
        c.in = beat (48000 * 30, 24000, 3);
        c.first = a.get(); c.second = b.get(); c.latency = latency;
        c.run (14.0);
        CHECK (a->activeRole() != Role::Post);
        CHECK (b->activeRole() != Role::Pre);
    }
}

TEST_CASE ("Scope: a linear-phase EQ at its highest setting still locks the roles from the audio")
{
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    LatentChain c;
    c.first = a.get(); c.second = b.get();
    c.latency = 72440;   // Pro-Q 4 Maximum at 48 kHz, 1.51 s
    c.run (14.0);
    CHECK (a->activeRole() == Role::Pre);
    CHECK (b->activeRole() == Role::Post);
}

TEST_CASE ("Scope: a Scope the host stops calling for a while never locks the roles the wrong way round")
{
    // Cubase suspends a plugin whose input is silent: the later Scope misses
    // 40 to 260 ms of blocks every 10 s, its timeline jumping on. A match
    // needs ~4 s without a gap (2 s compared, and the range).
    for (int gapBlocks : { 1, 3, 6 })
    {
        CAPTURE (gapBlocks);
        Shared sh;
        auto a = scopeOn (sh), b = scopeOn (sh);
        LatentChain c;
        c.first = a.get(); c.second = b.get();
        c.sizes = { 2048 };
        const int64_t every = 48000 * 10, gap = 2048 * gapBlocks;
        c.secondSkipped = [=] (int64_t pos) { return pos % every < gap && pos > every; };
        for (int k = 0; k < 12; ++k)
        {
            c.run (2.0);
            CHECK (a->activeRole() != Role::Post);
            CHECK (b->activeRole() != Role::Pre);
        }
        CHECK (a->activeRole() == Role::Pre);   // the stretches in between are long enough to decide
        CHECK (b->activeRole() == Role::Post);
    }
}

TEST_CASE ("Scope: a plugin's latency raised past a block, and the Scopes swapped, moves the timeline's lock")
{
    // The timeline locked the roles while the plugin had no latency; then
    // it goes linear-phase (the timeline falls quiet) and the user moves the
    // Scopes round it. Only the audio can tell, and it must be able to.
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    LatentChain c;
    c.first = a.get(); c.second = b.get();
    c.latency = 0;   // the timelines pair
    c.run (10.0);
    REQUIRE (a->activeRole() == Role::Pre);
    REQUIRE (b->activeRole() == Role::Post);
    c.first = b.get(); c.second = a.get();
    c.latency = 10031;
    c.run (16.0);
    CHECK (b->activeRole() == Role::Pre);
    CHECK (a->activeRole() == Role::Post);
}

TEST_CASE ("Scope: in a host that doesn't shift later inserts back, the audio never decides the roles")
{
    // There the timeline pairs at any latency, so a quiet timeline means
    // stopped, not a latent plugin: the audio could only overrule it.
    Shared sh;
    auto a = scopeOn (sh), b = scopeOn (sh);
    LatentChain c;
    c.first = a.get(); c.second = b.get();
    c.latency = 10031; c.shifted = false; c.playing = false;
    c.run (14.0);
    CHECK (a->detectedRole() == Role::Unknown);
    CHECK (b->detectedRole() == Role::Unknown);
}
