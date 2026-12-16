// Biltroy Scope role detection (backlog #77): which instance is Pre and which
// is Post, from the order the host processes them in. Headless, over plain
// memory, with a simulated host: each cycle has one stamp, and the host calls
// the inserts in chain order.

#include "doctest.h"
#include "ScopeRole.h"

#include <cstring>
#include <memory>
#include <random>
#include <vector>

using scope::Role;
using scope::RoleDetector;
using scope::RoleShared;

namespace
{
struct Host
{
    RoleShared shared;
    uint32_t   nowMs = 1000;
    int64_t    pos   = 0;          // timeline, in samples
    int        block = 512;

    Host() { std::memset ((void*) &shared, 0, sizeof (shared)); }

    uint64_t stamp() const { return scope::cycleStamp (true, true, pos, false, 0); }

    // One audio cycle: the given instances, in chain order.
    void cycle (std::vector<RoleDetector*> chain)
    {
        for (auto* d : chain) d->onBlock (nowMs, stamp());
        pos   += block;
        nowMs += 11;               // ~512 samples at 48 kHz
    }
    void cycles (int n, std::vector<RoleDetector*> chain) { for (int i = 0; i < n; ++i) cycle (chain); }
};

constexpr int kLock = RoleDetector::kLockBlocks;
} // namespace

TEST_CASE ("Scope role: A before B makes A Pre and B Post, and locks")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    h.cycles (kLock / 2, { &a, &b });
    CHECK (a.lockedRole() == Role::Unknown);   // not before a few hundred blocks agree
    h.cycles (kLock, { &a, &b });
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);
}

TEST_CASE ("Scope role: the load order doesn't matter, only the chain order")
{
    // B was created (and started processing) first, but sits after A.
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    h.cycles (50, { &b });                    // B alone for a while
    h.cycles (kLock + 5, { &a, &b });
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);

    // And the other way round: B before A in the chain.
    Host h2;
    RoleDetector a2 (11), b2 (22);
    a2.attach (&h2.shared); b2.attach (&h2.shared);
    h2.cycles (kLock + 5, { &b2, &a2 });
    CHECK (b2.lockedRole() == Role::Pre);
    CHECK (a2.lockedRole() == Role::Post);
}

TEST_CASE ("Scope role: a lone instance doesn't decide")
{
    Host h;
    RoleDetector a (11);
    a.attach (&h.shared);
    h.cycles (kLock * 5, { &a });
    CHECK (a.lockedRole() == Role::Unknown);
    CHECK_FALSE (a.partnerAlive());
    CHECK_FALSE (a.isIdle());
}

TEST_CASE ("Scope role: a third instance stays idle, and the pair still decides")
{
    Host h;
    RoleDetector a (11), b (22), c (33);
    a.attach (&h.shared); b.attach (&h.shared); c.attach (&h.shared);
    h.cycles (kLock + 5, { &a, &b, &c });
    CHECK (c.isIdle());
    CHECK (c.lockedRole() == Role::Unknown);
    CHECK (c.onBlock (h.nowMs, h.stamp()) == Role::Idle);
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);

    // Wherever the third one sits in the chain: the two that were there
    // first keep their slots.
    Host h2;
    RoleDetector a2 (11), b2 (22), c2 (33);
    a2.attach (&h2.shared); b2.attach (&h2.shared); c2.attach (&h2.shared);
    h2.cycles (3, { &a2, &b2 });
    h2.cycles (kLock + 5, { &c2, &a2, &b2 });
    CHECK (c2.isIdle());
    CHECK (a2.lockedRole() == Role::Pre);
    CHECK (b2.lockedRole() == Role::Post);
}

TEST_CASE ("Scope role: a bypassed upstream instance")
{
    // A host that bypasses through the plugin still calls it
    // (processBlockBypassed), which stamps like any block: no difference.
    {
        Host h;
        RoleDetector a (11), b (22);
        a.attach (&h.shared); b.attach (&h.shared);
        h.cycles (kLock + 5, { &a, &b });
        CHECK (a.lockedRole() == Role::Pre);
        CHECK (b.lockedRole() == Role::Post);
    }
    // A host that skips a bypassed plugin altogether: once locked, the
    // downstream one stays Post while the upstream one is silent...
    {
        Host h;
        RoleDetector a (11), b (22);
        a.attach (&h.shared); b.attach (&h.shared);
        h.cycles (kLock + 5, { &a, &b });
        REQUIRE (b.lockedRole() == Role::Post);
        h.cycles (kLock * 5, { &b });
        CHECK_FALSE (b.partnerAlive());
        CHECK (b.lockedRole() == Role::Post);
        // ...and both are right when it comes back.
        h.cycles (10, { &a, &b });
        CHECK (a.lockedRole() == Role::Pre);
        CHECK (b.lockedRole() == Role::Post);
    }
    // Skipped before anything locked: the downstream one, alone, doesn't
    // take the wrong role.
    {
        Host h;
        RoleDetector a (11), b (22);
        a.attach (&h.shared); b.attach (&h.shared);
        h.cycles (20, { &a, &b });
        h.cycles (kLock * 5, { &b });
        CHECK (b.lockedRole() == Role::Unknown);
        h.cycles (kLock + 5, { &a, &b });
        CHECK (b.lockedRole() == Role::Post);
    }
}

TEST_CASE ("Scope role: once locked, the role stays")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    h.cycles (kLock + 5, { &a, &b });
    REQUIRE (a.lockedRole() == Role::Pre);
    REQUIRE (b.lockedRole() == Role::Post);
    // A glitch in the order (a host that once reorders, a moved insert) doesn't flip it.
    h.cycles (kLock * 3, { &b, &a });
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);
}

TEST_CASE ("Scope role: a stopped transport with no host time doesn't vote")
{
    // Every block repeats the same stamp (the timeline doesn't move and the
    // host gives no time): nothing to go on, so nothing locks, rather than
    // both taking Post.
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    for (int i = 0; i < kLock * 3; ++i)
    {
        a.onBlock (h.nowMs, scope::cycleStamp (false, true, 1000, false, 0));
        b.onBlock (h.nowMs, scope::cycleStamp (false, true, 1000, false, 0));
        h.nowMs += 11;
    }
    CHECK (a.lockedRole() == Role::Unknown);
    CHECK (b.lockedRole() == Role::Unknown);

    // Stopped, but the host gives each cycle's time: that decides.
    uint64_t ns = 5'000'000'000ull;
    for (int i = 0; i < kLock + 5; ++i)
    {
        a.onBlock (h.nowMs, scope::cycleStamp (false, true, 1000, true, ns));
        b.onBlock (h.nowMs, scope::cycleStamp (false, true, 1000, true, ns));
        h.nowMs += 11;
        ns += 10'666'667ull;
    }
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);
}

TEST_CASE ("Scope role: no fixed order (two threads) never locks")
{
    // Instances on different tracks processed in parallel: the order changes
    // from cycle to cycle, the votes keep disagreeing, and neither locks, so
    // the UI asks for the role to be set by hand.
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    std::mt19937 rng (7);
    for (int i = 0; i < kLock * 20; ++i)
    {
        if (rng() & 1u) h.cycle ({ &a, &b });
        else            h.cycle ({ &b, &a });
    }
    CHECK (a.lockedRole() == Role::Unknown);
    CHECK (b.lockedRole() == Role::Unknown);
}

TEST_CASE ("Scope role: a removed instance's slot frees at once, or after it goes silent")
{
    Host h;
    auto a = std::make_unique<RoleDetector> (11);
    RoleDetector b (22), c (33);
    a->attach (&h.shared); b.attach (&h.shared); c.attach (&h.shared);
    h.cycles (5, { a.get(), &b, &c });
    REQUIRE (c.isIdle());
    a->release();
    a.reset();
    h.cycles (1, { &b, &c });
    CHECK_FALSE (c.isIdle());

    // An instance that just stops (crashed, or a host that skips it) gives
    // its slot up after kAliveMs.
    Host h2;
    RoleDetector d (44), e (55), f (66);
    d.attach (&h2.shared); e.attach (&h2.shared); f.attach (&h2.shared);
    h2.cycles (5, { &d, &e, &f });
    REQUIRE (f.isIdle());
    h2.cycles ((int) (RoleDetector::kAliveMs / 11) + 2, { &e, &f });
    CHECK_FALSE (f.isIdle());
}

TEST_CASE ("Scope role: the cycle stamp")
{
    // Playing: the timeline; the two kinds never collide, and 0 means none.
    CHECK (scope::cycleStamp (true, true, 0, false, 0) != 0u);
    CHECK (scope::cycleStamp (true, true, 512, true, 99) == scope::cycleStamp (true, true, 512, false, 0));
    CHECK (scope::cycleStamp (false, true, 512, true, 99) != scope::cycleStamp (true, true, 49, false, 0));
    CHECK (scope::cycleStamp (false, false, 0, false, 0) == 0u);
    CHECK (scope::cycleStamp (false, true, 512, false, 0) == 0u);
}
