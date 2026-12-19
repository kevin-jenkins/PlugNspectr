// Biltroy Scope role detection: which instance is Pre and which
// is Post, from the order the host processes them in. Headless, over plain
// memory, with a simulated host: each cycle has one stamp, and the host calls
// the inserts in chain order.

#include "doctest.h"
#include "Plugin/ScopeRole.h"

#include <algorithm>
#include <cstring>
#include <functional>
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

bool running (uint32_t) { return true; }
bool exited  (uint32_t) { return false; }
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

TEST_CASE ("Scope role: a long steady chain stays locked, its streak held at the lock")
{
    // The streak counts blocks voting the same way; left to count, it would
    // overflow after weeks of playback. Held at the lock, the pair
    // stays locked and ready however long it runs.
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    h.cycles (3 * kLock, { &a, &b });
    CHECK (a.streakForTest() == kLock);
    CHECK (b.streakForTest() == kLock);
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

TEST_CASE ("Scope role: the first Scope takes Pre at once, and never locks alone")
{
    Host h;
    RoleDetector a (11);
    a.attach (&h.shared);
    a.claimNow (h.nowMs, 1, &running);
    CHECK (a.autoRole() == Role::Pre);        // before the host calls it
    h.cycles (kLock * 5, { &a });
    CHECK (a.autoRole() == Role::Pre);
    CHECK (a.lockedRole() == Role::Unknown);
    CHECK_FALSE (a.movedByOrder());
}

TEST_CASE ("Scope role: the next Scope sees the Pre and takes Post at once")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    a.claimNow (h.nowMs, 1, &running);
    h.cycles (100, { &a });
    b.claimNow (h.nowMs, 1, &running);
    CHECK (b.autoRole() == Role::Post);
    // In the chain that way round, nothing moves.
    for (int i = 0; i < kLock + 5; ++i)
    {
        h.cycle ({ &a, &b });
        REQUIRE (a.autoRole() == Role::Pre);
        REQUIRE (b.autoRole() == Role::Post);
    }
    CHECK (a.lockedRole() == Role::Pre);
    CHECK_FALSE (b.movedByOrder());

    // Claimed by the host's first call instead (no prepare): the same.
    Host h2;
    RoleDetector c (33), d (44);
    c.attach (&h2.shared); d.attach (&h2.shared);
    h2.cycles (5, { &c, &d });
    CHECK (c.autoRole() == Role::Pre);
    CHECK (d.autoRole() == Role::Post);
}

TEST_CASE ("Scope role: the next Scope inserted before the plugin swaps the two once the order shows")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    a.claimNow (h.nowMs, 1, &running);
    b.claimNow (h.nowMs, 1, &running);
    REQUIRE (a.autoRole() == Role::Pre);
    REQUIRE (b.autoRole() == Role::Post);
    h.cycles (kLock / 2, { &b, &a });
    CHECK (a.autoRole() == Role::Pre);        // not on a few blocks
    h.cycles (kLock, { &b, &a });
    CHECK (b.autoRole() == Role::Pre);
    CHECK (a.autoRole() == Role::Post);
    CHECK (a.movedByOrder());
    CHECK (b.movedByOrder());
}

TEST_CASE ("Scope role: a Scope added beside a lone Post takes Pre")
{
    Host h;
    auto a = std::make_unique<RoleDetector> (11);
    RoleDetector b (22), c (33);
    a->attach (&h.shared); b.attach (&h.shared); c.attach (&h.shared);
    a->claimNow (h.nowMs, 1, &running);
    b.claimNow (h.nowMs, 1, &running);
    h.cycles (5, { a.get(), &b });
    a->release();                             // the Pre removed
    a.reset();
    h.cycles (5, { &b });
    CHECK (b.autoRole() == Role::Post);       // stays as it was
    c.claimNow (h.nowMs, 1, &running);
    CHECK (c.autoRole() == Role::Pre);
}

TEST_CASE ("Scope role: a Scope added next takes the other role from one set by hand")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    a.claimNow (h.nowMs, 1, &running);
    a.setForcedRole (Role::Post);
    b.claimNow (h.nowMs, 1, &running);
    CHECK (b.autoRole() == Role::Pre);
}

TEST_CASE ("Scope role: a saved role is kept, unless the other Scope already holds it")
{
    SUBCASE ("loaded in either order")
    {
        Host h;
        RoleDetector pre (11), post (22);
        pre.attach (&h.shared); post.attach (&h.shared);
        pre.preferRole (Role::Pre); post.preferRole (Role::Post);
        post.claimNow (h.nowMs, 1, &running);   // the later one loads first
        pre.claimNow (h.nowMs, 1, &running);
        CHECK (post.autoRole() == Role::Post);
        CHECK (pre.autoRole() == Role::Pre);
    }
    SUBCASE ("a copy of the Pre takes Post")
    {
        Host h;
        RoleDetector a (11), b (22);
        a.attach (&h.shared); b.attach (&h.shared);
        a.preferRole (Role::Pre); b.preferRole (Role::Pre);
        a.claimNow (h.nowMs, 1, &running);
        b.claimNow (h.nowMs, 1, &running);
        CHECK (a.autoRole() == Role::Pre);
        CHECK (b.autoRole() == Role::Post);
    }
    SUBCASE ("restored after both took slots the other way round, the saved Post first")
    {
        Host h;
        RoleDetector savedPost (11), savedPre (22);
        savedPost.attach (&h.shared); savedPre.attach (&h.shared);
        savedPost.claimNow (h.nowMs, 1, &running);              // Pre by arrival
        savedPre.claimNow (h.nowMs, 1, &running);               // Post by arrival
        savedPost.preferRole (Role::Post);
        savedPre.preferRole (Role::Pre);
        CHECK (savedPost.autoRole() == Role::Post);
        CHECK (savedPre.autoRole() == Role::Pre);
    }
    SUBCASE ("a copy restored late into the role the first one took: the first gives way")
    {
        Host h;
        RoleDetector a (11), b (22);
        a.attach (&h.shared); b.attach (&h.shared);
        a.claimNow (h.nowMs, 1, &running);                      // Pre, by arrival only
        b.claimNow (h.nowMs, 1, &running);
        b.preferRole (Role::Pre);                  // its saved role, restored now
        CHECK (b.autoRole() == Role::Pre);
        CHECK (a.autoRole() == Role::Post);        // not two Pre
    }
    SUBCASE ("not over a partner the order locked in that role")
    {
        Host h;
        RoleDetector a (11), c (33);
        auto b = std::make_unique<RoleDetector> (22);
        a.attach (&h.shared); b->attach (&h.shared); c.attach (&h.shared);
        h.cycles (kLock + 5, { &a, b.get() });
        REQUIRE (a.lockedRole() == Role::Pre);
        b->release();
        b.reset();
        c.preferRole (Role::Pre);                  // a Scope pasted in with a saved Pre
        c.claimNow (h.nowMs, 1, &running);
        CHECK (c.autoRole() == Role::Post);
    }
    SUBCASE ("restored after it took its slot")
    {
        Host h;
        RoleDetector a (11), b (22);
        a.attach (&h.shared); b.attach (&h.shared);
        a.claimNow (h.nowMs, 1, &running);
        a.preferRole (Role::Post);
        CHECK (a.autoRole() == Role::Post);
        b.claimNow (h.nowMs, 1, &running);
        b.preferRole (Role::Post);                 // a copy: a holds Post already
        CHECK (b.autoRole() == Role::Pre);
    }
}

TEST_CASE ("Scope role: a Pre the host stops calling keeps its slot and its role when the next Scope arrives")
{
    // Cubase stops calling a plugin whose input is silent, for as long as
    // it stays silent.
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    a.claimNow (h.nowMs, 1, &running);
    h.cycles (5, { &a });
    h.nowMs += 60000;                         // a minute uncalled
    b.claimNow (h.nowMs, 1, &running);
    CHECK_FALSE (b.isIdle());
    CHECK (b.autoRole() == Role::Post);       // it sees the Pre there
    h.cycles (5, { &a, &b });
    CHECK_FALSE (a.isIdle());
    CHECK (a.autoRole() == Role::Pre);
}

TEST_CASE ("Scope role: with both slots silent, a new Scope takes one, and doesn't pair with the other")
{
    // A pair in a closed or inactive project: the slots don't stay taken
    // for good.
    Host h;
    RoleDetector a (11), b (22), c (33), d (44);
    a.attach (&h.shared); b.attach (&h.shared); c.attach (&h.shared); d.attach (&h.shared);
    a.claimNow (h.nowMs, 1, &running);
    b.claimNow (h.nowMs, 1, &running);
    h.cycles (kLock + 5, { &b, &a });         // the order puts slot 1 (b) as Pre
    REQUIRE (b.autoRole() == Role::Pre);
    c.claimNow (h.nowMs, 1, &running);
    CHECK (c.isIdle());                       // not while they beat
    h.nowMs += RoleDetector::kSlotStaleMs + 1;
    RoleDetector e (55);
    e.attach (&h.shared);
    e.claimNow (h.nowMs, 1, &running);                     // takes slot 0
    CHECK_FALSE (e.isIdle());
    CHECK (e.autoRole() == Role::Pre);        // the silent Pre left in slot 1 isn't a partner
    d.claimNow (h.nowMs, 1, &running);
    CHECK_FALSE (d.isIdle());
    CHECK (d.autoRole() == Role::Post);       // the next pairs with it
}

TEST_CASE ("Scope role: what a crashed host left in a slot doesn't count as a partner")
{
    // On macOS the segment outlives a host that crashes.
    auto leftover = [] (Host& h, uint32_t pid)
    {
        auto& s = h.shared.slots[0];
        s.id.store (99);
        s.pid.store (pid);
        s.beatMs.store (h.nowMs);
        s.acting.store ((uint32_t) Role::Pre | (1u << 8));   // a saved Pre
        h.nowMs += 60000;
    };
    SUBCASE ("its process has exited")
    {
        Host h;
        leftover (h, 777);
        RoleDetector a (11);
        a.attach (&h.shared);
        a.claimNow (h.nowMs, 1, &exited);
        CHECK (a.autoRole() == Role::Pre);
        CHECK (h.shared.slots[0].id.load() == 11u);   // and the slot is taken again
    }
    SUBCASE ("its process still runs (a suspended Scope there)")
    {
        Host h;
        leftover (h, 777);
        RoleDetector a (11);
        a.attach (&h.shared);
        a.claimNow (h.nowMs, 1, &running);
        CHECK (a.autoRole() == Role::Post);
    }
    SUBCASE ("this process's own: never freed that way")
    {
        Host h;
        leftover (h, 1);
        RoleDetector a (11);
        a.attach (&h.shared);
        a.claimNow (h.nowMs, 1, &exited);
        CHECK (a.autoRole() == Role::Post);
    }
}

TEST_CASE ("Scope role: a role set by hand outranks a saved one, so the other gives way")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    a.preferRole (Role::Post); b.preferRole (Role::Pre);
    a.claimNow (h.nowMs, 1, &running);
    b.claimNow (h.nowMs, 1, &running);
    REQUIRE (b.autoRole() == Role::Pre);
    a.setForcedRole (Role::Pre);
    CHECK (b.autoRole() == Role::Post);
    a.setForcedRole (Role::Unknown);
    CHECK (a.autoRole() == Role::Post);
    CHECK (b.autoRole() == Role::Pre);
}

TEST_CASE ("Scope role: back to Auto, a Scope takes the role its partner leaves")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    a.claimNow (h.nowMs, 1, &running);                     // Pre
    a.setForcedRole (Role::Post);
    b.claimNow (h.nowMs, 1, &running);                     // so this one takes Pre
    REQUIRE (b.autoRole() == Role::Pre);
    a.setForcedRole (Role::Unknown);
    CHECK (a.autoRole() == Role::Post);       // not a second Pre
}

TEST_CASE ("Scope role: two claiming in the same moment still split")
{
    // Another process took the other slot and hasn't said its role yet.
    for (int mine = 0; mine < 2; ++mine)
    {
        Host h;
        h.shared.slots[1 - mine].id.store (99);
        h.shared.slots[1 - mine].beatMs.store (h.nowMs);
        RoleDetector a (11);
        a.attach (&h.shared);
        a.claimNow (h.nowMs, 1, &running);
        CHECK (a.autoRole() == (mine == 0 ? Role::Pre : Role::Post));
    }
}

TEST_CASE ("Scope role: a partner the host stops calling for several seconds is still there")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    h.cycles (50, { &a, &b });
    for (int i = 0; i < 8000 / 11; ++i)       // eight seconds of only the later Scope
    {
        h.cycle ({ &b });
        REQUIRE_FALSE (b.isConflicted());     // its last stamp isn't a second Pre
        REQUIRE (b.autoRole() == Role::Post);
    }
    CHECK_FALSE (b.partnerAlive());           // no votes without it
    h.cycles (kLock + 5, { &a, &b });
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);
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

TEST_CASE ("Scope role: once locked, a glitch doesn't move it, but moving a Scope does")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    h.cycles (kLock + 5, { &a, &b });
    REQUIRE (a.lockedRole() == Role::Pre);
    REQUIRE (b.lockedRole() == Role::Post);
    // A run of reordered cycles shorter than the lock: nothing moves.
    h.cycles (kLock / 2, { &b, &a });
    h.cycles (10, { &a, &b });
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);
    // The user drags A below the plugin: the roles follow, instead of every
    // measurement coming out inverted.
    h.cycles (kLock + 5, { &b, &a });
    CHECK (b.lockedRole() == Role::Pre);
    CHECK (a.lockedRole() == Role::Post);
}

TEST_CASE ("Scope role: when the two see different times for one cycle, nothing locks")
{
    // A host that shifts a later insert's timeline by the latency of the
    // plugin between them: B's stamp for a cycle is A's minus L. Neither
    // "same cycle" nor "previous cycle" holds, so nobody votes, rather than
    // both voting Pre.
    for (int lat : { 64, 1024 })
    {
        CAPTURE (lat);
        Host h;
        RoleDetector a (11), b (22);
        a.attach (&h.shared); b.attach (&h.shared);
        for (int i = 0; i < kLock * 5; ++i)
        {
            a.onBlock (h.nowMs, scope::cycleStamp (true, true, h.pos, false, 0));
            b.onBlock (h.nowMs, scope::cycleStamp (true, true, h.pos - lat, false, 0));
            h.pos += h.block; h.nowMs += 11;
        }
        CHECK (a.lockedRole() == Role::Unknown);
        CHECK (b.lockedRole() == Role::Unknown);
        CHECK (a.lastVoteMs() == 0u);
        CHECK (b.lastVoteMs() == 0u);
    }
}

TEST_CASE ("Scope role: a host time that differs per call (stopped transport) doesn't lock")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    uint64_t ns = 7'000'000'000ull;
    for (int i = 0; i < kLock * 5; ++i)
    {
        a.onBlock (h.nowMs, scope::cycleStamp (false, true, 0, true, ns));
        b.onBlock (h.nowMs, scope::cycleStamp (false, true, 0, true, ns + 20'000));   // a little later
        h.nowMs += 11;
        ns += 10'666'667ull;
    }
    CHECK (a.lockedRole() == Role::Unknown);
    CHECK (b.lockedRole() == Role::Unknown);
}

TEST_CASE ("Scope role: two Scopes processed in parallel both lean Pre, and neither locks")
{
    // Different tracks on different cores: each reads the other's stamp
    // before the other writes this cycle's, so both see "the previous
    // cycle" and lean Pre. The cross-check on the partner's lean stops
    // either from locking, and the conflict shows.
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    for (int i = 0; i < kLock * 5; ++i)
    {
        auto& slotA = h.shared.slots[0];   // A claimed first
        const uint64_t before = slotA.stamp.load();
        a.onBlock (h.nowMs, h.stamp());
        const uint64_t after = slotA.stamp.exchange (before);   // B reads before A's write lands
        b.onBlock (h.nowMs, h.stamp());
        slotA.stamp.store (after);
        h.pos += h.block; h.nowMs += 11;
    }
    CHECK (a.lockedRole() == Role::Unknown);
    CHECK (b.lockedRole() == Role::Unknown);
    CHECK (a.isConflicted());
    CHECK (b.isConflicted());
    CHECK (a.autoRole() == Role::Unknown);    // not a pair: neither role
    CHECK (b.autoRole() == Role::Unknown);
    // One stops being called, long past full streaks: no longer side by
    // side once it counts as stopped.
    h.cycles (RoleDetector::kAliveMs / 11 + 1, { &a });
    CHECK_FALSE (a.isConflicted());
}

namespace
{
// One cycle of two Scopes side by side: B reads A's stamp from before A's
// write lands, so both lean Pre. `calls`: how many times the host calls
// the two in turn in the cycle (A, B, A, B), all with the cycle's one stamp.
void parallelCycle (Host& h, RoleDetector& a, RoleDetector& b, int calls = 1)
{
    auto& slotA = h.shared.slots[0];   // A claimed first
    const uint64_t before = slotA.stamp.load();
    for (int c = 0; c < calls; ++c)
    {
        a.onBlock (h.nowMs, h.stamp());
        const uint64_t after = slotA.stamp.exchange (before);
        b.onBlock (h.nowMs, h.stamp());
        slotA.stamp.store (after);
    }
    h.pos += h.block; h.nowMs += 11;
}
} // namespace

TEST_CASE ("Scope role: a host that calls the two in turn twice a cycle still shows them side by side at once")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    int flagged = -1;
    for (int i = 0; i < kLock && flagged < 0; ++i)
    {
        parallelCycle (h, a, b, 2);
        if (a.isConflicted() && b.isConflicted()) flagged = i;
    }
    CHECK (flagged >= 0);
    CHECK (flagged < 10);
}

TEST_CASE ("Scope role: a lock one side dropped doesn't leave both Pre once the other stops")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    a.claimNow (h.nowMs, 1, &running);   // slot 0, Pre on arrival
    b.claimNow (h.nowMs, 1, &running);
    h.cycles (kLock + 5, { &b, &a });    // the order: B first
    REQUIRE (a.lockedRole() == Role::Post);
    REQUIRE (b.lockedRole() == Role::Pre);
    for (int i = 0; i < kLock + 5; ++i) parallelCycle (h, a, b);   // then side by side
    REQUIRE (a.lockedRole() == Role::Unknown);   // its full Pre streak dropped it
    REQUIRE (b.lockedRole() == Role::Pre);
    h.cycles (RoleDetector::kAliveMs / 11 + 2, { &a });   // B stops being called
    CHECK (a.autoRole() == Role::Post);  // gives way to B's locked Pre
    CHECK (b.autoRole() == Role::Pre);
}

TEST_CASE ("Scope role: parallel Scopes with the odd sequential cycle never both lock")
{
    // Different tracks whose threads mostly overlap, now and then one
    // finishing before the other starts, either way. A single stray vote
    // used to satisfy the partner check and both locked Pre: a lock
    // now needs the partner's full streak the other way.
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    uint32_t rng = 12345;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % 100u; };
    for (int i = 0; i < 60000; ++i)   // ~11 minutes at 512 / 48 kHz
    {
        const auto r = next();
        if (r == 0)      h.cycle ({ &a, &b });
        else if (r == 1) h.cycle ({ &b, &a });
        else
        {
            auto& slotA = h.shared.slots[0];
            const uint64_t before = slotA.stamp.load();
            a.onBlock (h.nowMs, h.stamp());
            const uint64_t after = slotA.stamp.exchange (before);
            b.onBlock (h.nowMs, h.stamp());
            slotA.stamp.store (after);
            h.pos += h.block; h.nowMs += 11;
        }
        REQUIRE_FALSE ((a.lockedRole() != Role::Unknown && a.lockedRole() == b.lockedRole()));
    }
    CHECK (a.lockedRole() == Role::Unknown);
    CHECK (b.lockedRole() == Role::Unknown);
    CHECK (a.isConflicted());
}

TEST_CASE ("Scope role: parallel Scopes whose order changes in stretches never hold the same role past a swap")
{
    // Sticky runs of A first, B first or overlapping, hundreds of cycles
    // each. A lock advertised as "ready" after its streak broke let the
    // partner lock against it, both holding one role for seconds.
    // "Ready" is now a live streak only.
    for (uint32_t seed = 1; seed <= 100; ++seed)
    {
        CAPTURE (seed);
        Host h;
        RoleDetector a (11), b (22);
        a.attach (&h.shared); b.attach (&h.shared);
        uint32_t rng = seed;
        auto next = [&] { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % 1000u; };
        int mode = 0, same = 0;
        for (int i = 0; i < 60000; ++i)
        {
            if (next() < 5) mode = (int) (next() % 3);   // switch about every 200 cycles
            if (mode == 0)      h.cycle ({ &a, &b });
            else if (mode == 1) h.cycle ({ &b, &a });
            else
            {
                auto& slotA = h.shared.slots[0];
                const uint64_t before = slotA.stamp.load();
                a.onBlock (h.nowMs, h.stamp());
                const uint64_t after = slotA.stamp.exchange (before);
                b.onBlock (h.nowMs, h.stamp());
                slotA.stamp.store (after);
                h.pos += h.block; h.nowMs += 11;
            }
            // A swap takes one cycle: the first to see the partner's new
            // streak re-locks, the other on its next block. Never longer.
            const Role ra = a.lockedRole(), rb = b.lockedRole();
            same = (ra != Role::Unknown && ra == rb) ? same + 1 : 0;
            REQUIRE (same <= 1);
        }
    }
}

TEST_CASE ("Scope role: a later insert one block ahead on the timeline doesn't lock inverted")
{
    // The downstream insert's timeline exactly one block ahead looks like
    // the reverse order on the timeline alone. The host's time for the
    // cycle, the same for both, says otherwise, so those blocks abstain.
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    uint64_t ns = 9'000'000'000ull;
    for (int i = 0; i < kLock * 5; ++i)
    {
        const uint64_t c = scope::checkStamp (true, true, ns);
        a.onBlock (h.nowMs, scope::cycleStamp (true, true, h.pos, true, ns), c);
        b.onBlock (h.nowMs, scope::cycleStamp (true, true, h.pos + h.block, true, ns), c);
        h.pos += h.block; h.nowMs += 11; ns += 10'666'667ull;
    }
    CHECK (a.lockedRole() == Role::Unknown);
    CHECK (b.lockedRole() == Role::Unknown);
}

TEST_CASE ("Scope role: the host-time witness agrees in a plain chain")
{
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    uint64_t ns = 9'000'000'000ull;
    for (int i = 0; i < kLock + 5; ++i)
    {
        const uint64_t c = scope::checkStamp (true, true, ns);
        a.onBlock (h.nowMs, h.stamp(), c);
        b.onBlock (h.nowMs, h.stamp(), c);
        h.pos += h.block; h.nowMs += 11; ns += 10'666'667ull;
    }
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);
}

TEST_CASE ("Scope role: a host that splits a cycle per plugin still decides")
{
    // A(pos), A(pos + 256), B(pos), B(pos + 256): half the votes abstain,
    // the other half are right.
    Host h;
    RoleDetector a (11), b (22);
    a.attach (&h.shared); b.attach (&h.shared);
    for (int i = 0; i < kLock * 3; ++i)
    {
        const int64_t p = h.pos;
        a.onBlock (h.nowMs, scope::cycleStamp (true, true, p, false, 0));
        a.onBlock (h.nowMs, scope::cycleStamp (true, true, p + 256, false, 0));
        b.onBlock (h.nowMs, scope::cycleStamp (true, true, p, false, 0));
        b.onBlock (h.nowMs, scope::cycleStamp (true, true, p + 256, false, 0));
        h.pos += 512; h.nowMs += 11;
    }
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);
}

TEST_CASE ("Scope role: a pair the host pauses keeps its slots from a third instance")
{
    Host h;
    RoleDetector a (11), b (22), c (33);
    a.attach (&h.shared); b.attach (&h.shared); c.attach (&h.shared);
    h.cycles (kLock + 5, { &a, &b, &c });
    REQUIRE (c.isIdle());
    // The host stops calling the pair for a second (a stopped track, an
    // auto-suspend) while the third one keeps running.
    h.cycles (1000 / 11, { &c });
    CHECK (c.isIdle());
    h.cycles (5, { &a, &b, &c });
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);
    CHECK_FALSE (a.isIdle());
    CHECK (c.isIdle());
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

    // With both slots held, one silent past kSlotStaleMs (a crashed host)
    // can be taken.
    Host h2;
    RoleDetector d (44), e (55), f (66);
    d.attach (&h2.shared); e.attach (&h2.shared); f.attach (&h2.shared);
    h2.cycles (5, { &d, &e, &f });
    REQUIRE (f.isIdle());
    h2.cycles ((int) (RoleDetector::kSlotStaleMs / 11) + 2, { &e, &f });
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

//==============================================================================
// A host that hands a later insert the time of the audio it receives: its
// timeline behind the earlier insert's by the latency of the plugin between
// them (Cubase does). The two Scopes never see one stamp for a cycle; the
// host's time for the cycle, the same for both, pairs them.
namespace
{
struct Shifted
{
    Host h;
    uint64_t ns = 9'000'000'000ull;
    std::vector<int> blocks { 512 };   // block sizes, in turn
    size_t next = 0;
    bool shiftedHost = true;   // a host known to shift later inserts back (Cubase)

    void attach (RoleDetector& a, RoleDetector& b)
    {
        a.attach (&h.shared); b.attach (&h.shared);
        a.setShiftedTimelines (shiftedHost); b.setShiftedTimelines (shiftedHost);
    }

    // One block of `d`, its timeline `shift` samples off the cycle's, with
    // the host time given.
    void call (RoleDetector& d, int64_t cyclePos, uint64_t hostNs, int64_t shift)
    {
        d.onBlock (h.nowMs, scope::cycleStamp (true, true, cyclePos + shift, true, hostNs), scope::checkStamp (true, true, hostNs));
    }
    void advance()
    {
        const int b = blocks[next++ % blocks.size()];
        h.pos += b; h.nowMs += 11; ns += (uint64_t) b * 20'833ull;
    }
    // The chain A then B, B's timeline shifted, `cycles` times. `bNs`: B's
    // host time, from the cycle's (default: the same).
    void run (RoleDetector& a, RoleDetector& b, int cycles, int64_t shift,
              std::function<uint64_t (uint64_t cycleNs, uint64_t nextNs)> bNs = {})
    {
        for (int i = 0; i < cycles; ++i)
        {
            const int64_t p = h.pos; const uint64_t n = ns;
            const uint64_t nextNs = n + (uint64_t) blocks[next % blocks.size()] * 20'833ull;
            call (a, p, n, 0);
            call (b, p, bNs ? bNs (n, nextNs) : n, shift);
            advance();
        }
    }
};
} // namespace

TEST_CASE ("Scope role: a later insert's timeline behind by less than a block, with one host time per cycle, locks")
{
    for (const auto& sizes : std::vector<std::vector<int>> { { 128 }, { 256 }, { 512 }, { 512, 384, 448, 256 } })
    {
        const int smallest = *std::min_element (sizes.begin(), sizes.end());
        for (int lat : { 1, 67, smallest - 1 })
        {
            CAPTURE (sizes.size()); CAPTURE (smallest); CAPTURE (lat);
            Shifted s;
            s.blocks = sizes;
            RoleDetector a (11), b (22);
            s.attach (a, b);
            s.run (a, b, kLock + 10, -lat);
            CHECK (a.lockedRole() == Role::Pre);
            CHECK (b.lockedRole() == Role::Post);
        }
    }
}

TEST_CASE ("Scope role: a shifted timeline locks when the host runs each Scope two blocks at a time")
{
    // Pre, Pre, Post, Post: a host that processes ahead in pairs.
    Shifted s;
    RoleDetector a (11), b (22);
    s.attach (a, b);
    for (int i = 0; i < kLock * 3; ++i)
    {
        const int64_t p0 = s.h.pos; const uint64_t n0 = s.ns; s.advance();
        const int64_t p1 = s.h.pos; const uint64_t n1 = s.ns; s.advance();
        s.call (a, p0, n0, 0);
        s.call (a, p1, n1, 0);
        s.call (b, p0, n0, -67);
        s.call (b, p1, n1, -67);
    }
    CHECK (a.lockedRole() == Role::Pre);
    CHECK (b.lockedRole() == Role::Post);
}

TEST_CASE ("Scope role: a shifted timeline the host time can't vouch for doesn't vote")
{
    // A host time that differs per insert: nothing pairs the two.
    {
        Shifted s;
        RoleDetector a (11), b (22);
        s.attach (a, b);
        s.run (a, b, kLock * 3, -67, [] (uint64_t n, uint64_t) { return n + 20'000; });
        CHECK (a.lastVoteMs() == 0u);
        CHECK (b.lastVoteMs() == 0u);
    }
    // Behind by a block or more: as far apart as the previous cycle.
    for (int lat : { 512, 700 })
    {
        CAPTURE (lat);
        Shifted s;
        RoleDetector a (11), b (22);
        s.attach (a, b);
        s.run (a, b, kLock * 3, -lat);
        CHECK (a.lockedRole() == Role::Unknown);
        CHECK (b.lockedRole() == Role::Unknown);
    }
    // A later insert ahead of the earlier one: A,B,A,B with B ahead by L is
    // B,A,B,A with B behind by a block minus L. Not taken.
    for (int lat : { 1, 67, 511 })
    {
        CAPTURE (lat);
        Shifted s;
        RoleDetector a (11), b (22);
        s.attach (a, b);
        s.run (a, b, kLock * 3, lat);
        CHECK (a.lockedRole() == Role::Unknown);
        CHECK (b.lockedRole() == Role::Unknown);
    }
}

TEST_CASE ("Scope role: a host time read per call that ticks between the two Scopes never locks them inverted")
{
    // A coarse clock read per call, ticking while the plugin runs: B's host
    // time is the next cycle's. On the host time alone, B looks first.
    for (int lat : { -67, -1, 0, 1, 67, 200, 511 })
    {
        CAPTURE (lat);
        Shifted s;
        RoleDetector a (11), b (22);
        s.attach (a, b);
        s.run (a, b, kLock * 3, lat, [] (uint64_t, uint64_t next) { return next; });
        CHECK (a.lockedRole() != Role::Post);
        CHECK (b.lockedRole() != Role::Pre);
    }
}

TEST_CASE ("Scope role: in a host not known to shift later inserts back, a shifted timeline never votes")
{
    // A,B,A,B with B ahead by one to two blocks and a per-call host time
    // looks exactly like B,A,B,A with A behind by less than one: only the
    // host's identity tells them apart. Anywhere else, the host time never
    // pairs shifted timelines, so neither locks, let alone inverted. (Ahead
    // by exactly a block pairs both stamps, as on any host: not this path.)
    for (int lat : { -67, -1, 67, 511, 513, 600, 1023 })
        for (bool perCall : { false, true })
        {
            CAPTURE (lat); CAPTURE (perCall);
            Shifted s;
            s.shiftedHost = false;
            RoleDetector a (11), b (22);
            s.attach (a, b);
            if (perCall) s.run (a, b, kLock * 3, lat, [] (uint64_t, uint64_t next) { return next; });
            else         s.run (a, b, kLock * 3, lat);
            CHECK (a.lastVoteMs() == 0u);
            CHECK (b.lastVoteMs() == 0u);
            CHECK (a.lockedRole() == Role::Unknown);
            CHECK (b.lockedRole() == Role::Unknown);
        }
}

TEST_CASE ("Scope role: a shifted timeline in the reverse chain order locks the other way")
{
    // B before A, A's timeline behind: the host time puts B first.
    Shifted s;
    RoleDetector a (11), b (22);
    s.attach (a, b);
    s.run (b, a, kLock + 10, -67);
    CHECK (b.lockedRole() == Role::Pre);
    CHECK (a.lockedRole() == Role::Post);
}
//==============================================================================
// The audio's lean (AudioOrder.h): the match over lags -lr..lr, where lags
// within `guard` of 0 can't be told from the alignment's own error.
namespace
{
struct Match
{
    int lr, guard;
    std::vector<float> r;
    Match (int lr_, int guard_) : lr (lr_), guard (guard_), r ((size_t) (2 * lr_ + 1), 0.1f) {}
    // A peak at lag t: `top` there, falling away over a few bins.
    Match& peak (int t, float top)
    {
        for (int d = -3; d <= 3; ++d)
            if (t + d >= -lr && t + d <= lr)
                r[(size_t) (lr + t + d)] = std::max (r[(size_t) (lr + t + d)], top - 0.1f * (float) std::abs (d));
        return *this;
    }
    int lean() const { return scope::AudioOrder::decide (r.data(), lr, guard); }
};
} // namespace

TEST_CASE ("Scope audio order: a partner whose audio arrives later is downstream")
{
    CHECK (Match (60, 6).peak (20, 0.95f).lean() == 1);     // the partner later: this Scope is Pre
    CHECK (Match (60, 6).peak (-20, 0.95f).lean() == -1);   // the partner earlier: Post
}

TEST_CASE ("Scope audio order: no lean where the sign could be the alignment's")
{
    for (int t : { 0, 3, -3, 6, -6, 8, -8 })   // within the guard plus a peak's width
    {
        CAPTURE (t);
        CHECK (Match (60, 6).peak (t, 0.95f).lean() == 0);
    }
    CHECK (Match (60, 6).peak (9, 0.95f).lean() == 1);   // just past it
}

TEST_CASE ("Scope audio order: no lean from a weak, blunt or edge match")
{
    CHECK (Match (60, 6).peak (20, 0.6f).lean() == 0);   // weak
    Match blunt (60, 6);
    for (auto& v : blunt.r) v = 0.9f;                    // as good everywhere
    CHECK (blunt.lean() == 0);
    CHECK (Match (60, 6).peak (60, 0.95f).lean() == 0);  // on the edge: the peak may lie past the range
    CHECK (Match (60, 6).peak (-59, 0.95f).lean() == 0);
}

TEST_CASE ("Scope audio order: a match about as good across 0 gives no lean")
{
    // Periodic material: as late one way as the other.
    CHECK (Match (60, 6).peak (20, 0.95f).peak (-20, 0.9f).lean() == 0);
    // ...and a match near 0 about as good, too.
    CHECK (Match (60, 6).peak (20, 0.95f).peak (2, 0.9f).lean() == 0);
    // Clearly the better one wins.
    CHECK (Match (60, 6).peak (20, 0.95f).peak (-20, 0.8f).lean() == 1);
    // A repeat on the same side, about as good: the audio repeats, so the
    // true match may be another one, past the range.
    CHECK (Match (60, 6).peak (20, 0.95f).peak (45, 0.9f).lean() == 0);
}

TEST_CASE ("Scope audio order: a match about as good at the range's edge gives no lean")
{
    // The true match may lie just past it.
    Match m (60, 6);
    m.peak (20, 0.95f);
    m.r[(size_t) (2 * m.lr)] = 0.9f;
    CHECK (m.lean() == 0);
    Match n (60, 6);
    n.peak (-20, 0.95f);
    n.r[0] = 0.9f;
    CHECK (n.lean() == 0);
}

namespace
{
// Two Scopes' AudioOrder over plain memory, in a chain with `latency`
// samples between them, the host calling the first and then the second.
struct AudioChain
{
    std::unique_ptr<scope::AudioOrderShared> a { new scope::AudioOrderShared() }, b { new scope::AudioOrderShared() };
    scope::AudioOrder first, second;
    std::vector<float> x;
    int latency = 2880, block = 512;
    int64_t pos = 0;
    bool firstWrong = false, secondWrong = false;   // ever ready the wrong way round
    bool wasReady = false, dropped = false;         // ready both ways, and later not

    explicit AudioChain (uint32_t seed) : x ((size_t) (48000 * 70))
    {
        std::memset ((void*) a.get(), 0, sizeof (*a));
        std::memset ((void*) b.get(), 0, sizeof (*b));
        std::mt19937 rng (seed);
        std::uniform_real_distribution<float> u (0.0f, 1.0f);
        int left = 0; float level = 0.0f;
        for (auto& v : x)
        {
            if (left-- <= 0) { left = 480 + (int) (u (rng) * 9600); level = u (rng) < 0.25f ? 0.0f : 0.05f + 0.5f * u (rng); }
            v = level * (2.0f * u (rng) - 1.0f);
        }
    }
    // One cycle of `n` samples (0: `block`), the host calling neither, one or both.
    void cycle (bool skipFirst, bool skipSecond, int n = 0)
    {
        if (n == 0) n = block;
        std::vector<float> in1 (x.begin() + pos, x.begin() + pos + n), in2 ((size_t) n);
        for (int i = 0; i < n; ++i) in2[(size_t) i] = pos + i >= latency ? x[(size_t) (pos + i - latency)] : 0.0f;
        if (! skipFirst) first.onBlock (*a, *b, 22, { in1.data(), nullptr, n, 48000.0 });
        if (! skipSecond) second.onBlock (*b, *a, 11, { in2.data(), nullptr, n, 48000.0 });
        firstWrong  |= first.ready()  < 0;
        secondWrong |= second.ready() > 0;
        const bool both = first.ready() == 1 && second.ready() == -1;
        dropped  |= wasReady && ! both;
        wasReady |= both;
        pos += n;
    }
    void run (double seconds) { for (int k = 0; k < (int) (seconds * 48000) / block; ++k) cycle (false, false); }
};
} // namespace

TEST_CASE ("Scope audio order: blocks the host skips on one Scope never lean the wrong way")
{
    // A Scope the host suspends for a while falls behind on its counter:
    // audio from before the gap, lined up by the counters after it, is off
    // by the gap. Upstream, that is towards 0 and past it. Only audio since
    // the gap counts, so no lean comes from it at all: a ready lean stays
    // ready. Both suspended, the upstream one longer (the plugin's tail
    // keeps the downstream one going), is a gap too, wherever the timeline
    // goes: a loop's jump back doesn't hide it.
    enum Who { Upstream, Downstream, BothUpstreamLonger };
    for (Who who : { Upstream, Downstream, BothUpstreamLonger })
    for (uint32_t seed : { 1u, 2u, 3u, 4u, 5u })
        for (int gapBlocks : { 10, 20, 40 })
        {
            CAPTURE (who); CAPTURE (seed); CAPTURE (gapBlocks);
            AudioChain c (seed);
            const int every = 48000 * 10 / c.block;
            for (int k = 0; k < 48000 * 56 / c.block; ++k)
            {
                const int at = k > every ? k % every : every;
                const bool gap = at < gapBlocks;
                if (who == BothUpstreamLonger) c.cycle (at < gapBlocks + gapBlocks / 2, gap);
                else c.cycle (gap && who == Upstream, gap && who == Downstream);
            }
            CHECK_FALSE (c.firstWrong);
            CHECK_FALSE (c.secondWrong);
            CHECK_FALSE (c.dropped);
            CHECK (c.first.ready() == 1);
            CHECK (c.second.ready() == -1);
        }
}

TEST_CASE ("Scope audio order: a lean nothing bears out drops, however the match stalls")
{
    // The partner stops being called (suspended, or the host stopped with
    // the order changed meanwhile): no match can start, and what was ready
    // must not stand for good.
    AudioChain c (1);
    c.run (12.0);
    REQUIRE (c.first.ready() == 1);
    for (int k = 0; k < 48000 * 12 / c.block; ++k) c.cycle (false, true);
    CHECK (c.first.ready() == 0);
    CHECK_FALSE (c.first.downstreamAgreed());
}

TEST_CASE ("Scope audio order: one huge block doesn't keep the audio from deciding for good")
{
    // An offline render's or a bounce's block: past what the alignment can
    // tell apart, so no match while it counts; it stops counting.
    AudioChain c (2);
    c.cycle (false, false, 24000);
    c.run (16.0);
    CHECK (c.first.ready() == 1);
    CHECK (c.second.ready() == -1);
}
