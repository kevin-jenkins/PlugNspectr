/*
  ==============================================================================
    ScopeRole.h  -  Biltroy Scope: which end of the chain this instance is.

    Two Biltroy Scope instances sit around the plugin under test. The one the
    host processes first in each audio cycle is upstream (Pre: it sends the
    clean signal); the other is downstream (Post: it measures and shows the
    full interface). Nothing in the audio says which is which, but the order
    the host calls them in does.

    Each block, an instance reads its partner's stamp from a small shared
    segment, then writes its own: the cycle it is processing (the host's
    timeline position while playing, else the host's time for the cycle).
    The call order alone can't tell (A,B,A,B is B,A,B,A shifted by one); the
    stamp splits the calls into cycles. A vote needs positive evidence:
      - the partner's stamp is this block's stamp: the partner already ran
        this cycle, so this instance is downstream: a Post vote;
      - the partner's stamp is this instance's previous stamp: the partner
        hasn't reached this cycle yet: a Pre vote;
      - anything else (the two see different times for one cycle, a host
        time that differs per call, the first block): no vote.
    While playing, the host's time for the cycle (when it gives one) is a
    second witness: if it gives the opposite vote, the block abstains. That
    stops a host whose later insert sees a timeline exactly one block ahead
    from looking like the reverse order.

    A host that compensates plugin delay hands a later insert the time of
    the audio it receives: its timeline is behind the earlier insert's by
    the latency of the plugin between them (Cubase). No stamps pair.
    In a host known to do that (setShiftedTimelines), the host's time votes
    alone, but only when the timelines say the same, by less than a block: a Post vote needs the partner at or up to a
    block ahead of this block; a Pre vote needs it at or up to a block
    behind this instance's last. Anything else abstains:
      - a block or more apart is as far as the previous cycle;
      - a later insert ahead of the earlier one. The timelines can't tell
        that one: A,B,A,B with B ahead by L looks exactly like B,A,B,A
        with B behind by a block minus L, and a host time read per call
        that ticks between the two would lock it inverted.
    Even "behind" can't be told apart: A,B,A,B with B ahead by one to two
    blocks, and a per-call host time, looks exactly like B,A,B,A with A
    behind by less than one. Only knowing the host shifts later inserts
    back rules that out, so any other host never takes this path. With no
    shared host time, such a host still gives no vote.

    An instance publishes a role as "ready" only while its last kLockBlocks
    votes agree. It locks only when its own streak is
    there AND the partner's published role is the opposite one: one stray
    vote on either side can't satisfy that. Two Scopes the host runs in
    parallel both build Pre streaks, see each other ready as Pre, and never
    lock; the panel says they run side by side.

    A full streak against the lock with the partner not opposite (it leans
    the same way) drops the lock to Unknown.

    Once locked, the role holds while there is no evidence against it (a
    partner that stops, a stopped transport, the odd reordered cycle). The
    same evidence that locked it can move it: kLockBlocks votes in a row for
    the other role, with the partner agreeing, re-lock it. So moving a Scope
    across the plugin swaps the two roles about two seconds later instead of
    inverting every measurement.

    When the timeline casts no votes (Cubase with a block or more of latency
    between the Scopes), the audio decides (AudioOrder.h): the Scope whose
    input arrives later is Post. It locks only when this Scope's audio is
    ready one way and the partner's the other, and only while the timeline
    has cast no vote for kAudioAfterMs, so it moves a lock the timeline made
    once the timeline falls quiet (a plugin's latency raised past a block).
    Only in a host that shifts later inserts back (setShiftedTimelines):
    there the timeline votes only with less than a block between the
    Scopes, where the audio can't lean at all. Elsewhere the timeline
    pairs at any latency, and alone decides.

    Two slots. A third instance finds both taken and stays idle. A slot frees
    at once when its instance goes away (release()), or after kSlotStaleMs of
    silence (a crashed host), long enough that a pair the host pauses for a
    while keeps its slots.

    Header-only and clock-free (callers pass the time), so the logic is
    tested headless over plain memory.
  ==============================================================================
*/

#pragma once

#include "AudioOrder.h"

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace scope
{

enum class Role : int { Unknown = 0, Pre = 1, Post = 2, Idle = 3 };

// Bump both together when the layout changes: on macOS the name outlives the
// host (SharedRegion never unlinks it), so a new layout needs a new name, not just a new
// magic, or it would find the old segment and give up until a reboot.
inline constexpr uint32_t kRoleMagic = 0x42535234u;   // 'BSR4'
inline constexpr char     kRoleSegmentName[] = "BiltroyScopeRole4";
static_assert (kRoleSegmentName[sizeof (kRoleSegmentName) - 2] == (char) (kRoleMagic & 0xffu),
               "the role segment name ends in the layout digit: bump both together");

// The shared part. Lock-free atomics only, so it can live in a mapped
// segment shared by two processes.
struct RoleShared
{
    struct Slot
    {
        std::atomic<uint32_t> id;       // instance holding the slot (0 = free)
        std::atomic<uint32_t> beatMs;   // when it last processed a block
        std::atomic<uint64_t> stamp;    // the cycle it last processed (0 = none)
        std::atomic<uint64_t> check;    // the host's time for that cycle while playing (0 = none)
        std::atomic<uint32_t> lean;     // its latest vote: a Role (Unknown = none yet)
        std::atomic<uint32_t> ready;    // a role backed by a full streak or a lock (Unknown = none)
        AudioOrderShared      audio;    // its input's envelope, and what the audio says (AudioOrder.h)
    };
    std::atomic<uint32_t> magic;
    uint32_t              pad;
    Slot slots[2];
};

static_assert (std::atomic<uint32_t>::is_always_lock_free, "atomics must be lock-free in shared memory");
static_assert (std::atomic<uint64_t>::is_always_lock_free, "atomics must be lock-free in shared memory");

// A cycle stamp from what the host says about the block. Nonzero, and the
// two kinds never compare equal. 0: nothing to go on.
inline uint64_t cycleStamp (bool playing, bool hasSamples, int64_t timeInSamples, bool hasHostTime, uint64_t hostTimeNs)
{
    if (playing && hasSamples && timeInSamples >= 0) return ((uint64_t) timeInSamples << 1) | 1u;
    if (hasHostTime && hostTimeNs != 0)               return (hostTimeNs << 1) & ~(uint64_t) 1;
    return 0;
}

// The second witness while playing: the host's time for the cycle. 0: none
// (stopped, where it is already the stamp, or no host time).
inline uint64_t checkStamp (bool playing, bool hasHostTime, uint64_t hostTimeNs)
{
    return (playing && hasHostTime && hostTimeNs != 0) ? (hostTimeNs << 1) & ~(uint64_t) 1 : 0;
}

class RoleDetector
{
public:
    static constexpr int      kLockBlocks  = 200;    // ~2 s at 512 samples / 48 kHz
    static constexpr uint32_t kAliveMs     = 500;    // a partner silent this long isn't there
    static constexpr uint32_t kSlotStaleMs = 5000;   // a slot silent this long can be taken
    static constexpr uint32_t kAudioAfterMs = 2000;  // the audio decides once the timeline is this quiet
    static constexpr uint32_t kGoneMs      = 30000;  // a partner silent this long has gone: this one is alone

    explicit RoleDetector (uint32_t instanceId) : m_id (instanceId == 0 ? 1u : instanceId) {}

    // Off the audio thread while no block runs (prepareToPlay), before the
    // first block or on a later prepare once the segment opens. Null:
    // detection off.
    void attach (RoleShared* shared) { m_shared = shared; }

    // Off the audio thread, before blocks run: the host hands a later insert
    // the time of the audio it receives, behind the earlier insert's (Cubase,
    // Nuendo). Only then may the host's time pair shifted timelines.
    void setShiftedTimelines (bool on) noexcept { m_shiftedTimelines.store (on, std::memory_order_relaxed); }
    bool attached() const noexcept   { return m_shared != nullptr; }

    // Audio thread: once per block the host processes, including blocks it
    // processes bypassed. `stamp`: cycleStamp() for this block; `check`:
    // checkStamp() (0: none); `in`: the block's input, before anything
    // replaces it. Returns the locked role, Idle while a third instance, or
    // Unknown while deciding.
    Role onBlock (uint32_t nowMs, uint64_t stamp, uint64_t check = 0, const AudioOrder::Input& in = {})
    {
        if (m_shared == nullptr) return Role::Unknown;
        if (! holdSlot (nowMs)) return Role::Idle;
        auto& mine  = m_shared->slots[m_slot];
        auto& other = m_shared->slots[1 - m_slot];
        const bool partner = beat (mine, other, nowMs);

        const auto theirs = readPartner (other);   // the partner's, before ours is written
        const Role vote = partner ? voteOn (theirs, stamp, check) : Role::Unknown;
        publishStamps (mine, stamp, check);
        if (vote != Role::Unknown) recordVote (mine, vote, theirs.lean, nowMs);
        publishReady (mine, theirs.ready);
        if (vote != Role::Unknown) updateLock (vote, theirs.ready);
        m_audio.onBlock (mine.audio, other.audio, partner ? other.id.load (std::memory_order_relaxed) : 0u, in);
        if (partner) lockFromAudio (nowMs, other);
        const Role locked = m_locked.load (std::memory_order_relaxed);
        if (locked != Role::Unknown)               m_alone.store (Alone::No,  std::memory_order_relaxed);
        else if (! m_present.load (std::memory_order_relaxed)) m_alone.store (Alone::Yes, std::memory_order_relaxed);
        else if (m_alone.load (std::memory_order_relaxed) == Alone::NotYetRun) m_alone.store (Alone::No, std::memory_order_relaxed);
        return locked;
    }

    // Gives up the slot at once (the instance is going away).
    void release()
    {
        if (m_shared == nullptr || m_slot < 0) return;
        m_shared->slots[m_slot].lean .store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
        m_shared->slots[m_slot].ready.store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
        m_shared->slots[m_slot].audio.ready.store (0, std::memory_order_relaxed);
        uint32_t expected = m_id;
        m_shared->slots[m_slot].id.compare_exchange_strong (expected, 0u, std::memory_order_acq_rel);
        m_slot = -1;
    }

    // Any thread.
    Role     lockedRole()    const { return m_locked.load (std::memory_order_acquire); }
    bool     isIdle()        const { return m_idle.load (std::memory_order_relaxed); }
    bool     partnerAlive()  const { return m_partner.load (std::memory_order_relaxed); }
    // The other slot is held by an instance heard from within kGoneMs: it
    // may be paused (a host that stops calling a plugin on silence), but
    // it's there.
    bool     partnerPresent() const { return m_present.load (std::memory_order_relaxed); }
    // Unlocked, and alone when it last looked: Auto acts as Pre for now.
    // Before the host's first block it looks at the slots itself; once a
    // partner is there it holds until a lock, so a Scope added after this
    // one doesn't take its role away. Not while the two lean the same way
    // (side by side): the panel says so instead.
    bool     actsAsPre() const
    {
        if (m_shared == nullptr || isIdle() || isConflicted()) return false;
        switch (m_alone.load (std::memory_order_relaxed))
        {
            case Alone::NotYetRun: return m_shared->slots[0].id.load (std::memory_order_acquire) == 0u
                                       && m_shared->slots[1].id.load (std::memory_order_acquire) == 0u;
            case Alone::Yes:       return m_locked.load (std::memory_order_relaxed) == Role::Unknown;
            case Alone::No:        break;
        }
        return false;
    }
    // The two lean the same way (both Pre: they run in parallel, not in a chain).
    bool     isConflicted()  const { return m_conflict.load (std::memory_order_relaxed); }
    // When the last vote was cast (0: never). No votes with a partner there:
    // the host gives nothing to tell cycles apart (stopped), or the two see
    // different times for one cycle.
    uint32_t lastVoteMs()    const { return m_lastVoteMs.load (std::memory_order_relaxed); }
    // Audio thread (tests): how many blocks in a row have voted the same way.
    int      streakForTest() const { return m_agree; }
    // Audio thread: this instance's audio arrives after its partner's, as
    // estimates in a row have it: the host can't be running it first.
    // The partner's says the same the other way round.
    bool     audioSaysDownstream() const { return m_shiftedTimelines.load (std::memory_order_relaxed) && m_audio.downstreamAgreed(); }

private:
    // What the partner last published, read in one go before ours is written.
    struct Partner
    {
        uint64_t stamp = 0, check = 0;
        Role lean = Role::Unknown, ready = Role::Unknown;
    };

    // Keeps this instance's slot, or claims one; false (Idle) while a third.
    bool holdSlot (uint32_t nowMs)
    {
        if (m_slot >= 0 && m_shared->slots[m_slot].id.load (std::memory_order_acquire) != m_id)
            m_slot = -1;   // silent long enough for another instance to take the slot
        if (m_slot < 0 && ! claim (nowMs))
        {
            m_idle.store (true, std::memory_order_relaxed);
            return false;
        }
        m_idle.store (false, std::memory_order_relaxed);
        return true;
    }

    // This instance's heartbeat; whether a partner beats too (and, apart,
    // whether one is there at all, beating or paused).
    bool beat (RoleShared::Slot& mine, const RoleShared::Slot& other, uint32_t nowMs)
    {
        mine.beatMs.store (nowMs, std::memory_order_relaxed);
        const bool held = other.id.load (std::memory_order_acquire) != 0u;
        const uint32_t silent = nowMs - other.beatMs.load (std::memory_order_relaxed);
        const bool partner = held && silent < kAliveMs;
        m_partner.store (partner, std::memory_order_relaxed);
        m_present.store (held && silent < kGoneMs, std::memory_order_relaxed);
        // Two can only lean the same way while both run. A partner that
        // stops leaves its last stamp behind, which reads as Pre votes
        // until it counts as gone: that isn't a pair side by side.
        if (! partner) m_conflict.store (false, std::memory_order_relaxed);
        return partner;
    }

    static Partner readPartner (const RoleShared::Slot& other)
    {
        Partner p;
        p.stamp = other.stamp.load (std::memory_order_acquire);
        p.check = other.check.load (std::memory_order_acquire);
        p.lean  = (Role) other.lean.load (std::memory_order_acquire);
        p.ready = (Role) other.ready.load (std::memory_order_acquire);
        return p;
    }

    // This block's vote, from a new stamp against the partner's. The second
    // witness, when it has something to say, must agree; when the stamps
    // don't pair, it decides alone if the host is known to shift later
    // inserts back and the timelines put the later insert behind the
    // earlier by less than a block.
    Role voteOn (const Partner& theirs, uint64_t stamp, uint64_t check) const
    {
        if (stamp == 0 || stamp == m_lastStamp) return Role::Unknown;
        const Role vote = voteFrom (theirs.stamp, stamp, m_lastStamp);
        if (check == 0 || check == m_lastCheck) return vote;
        const Role w = voteFrom (theirs.check, check, m_lastCheck);
        if (vote != Role::Unknown)
            return (w != Role::Unknown && w != vote) ? Role::Unknown : vote;
        if (! m_shiftedTimelines.load (std::memory_order_relaxed)) return Role::Unknown;
        if (w == Role::Post) return behindByLessThanABlock (stamp, theirs.stamp, stamp, m_lastStamp) ? w : Role::Unknown;
        if (w == Role::Pre)  return behindByLessThanABlock (theirs.stamp, m_lastStamp, stamp, m_lastStamp) ? w : Role::Unknown;
        return Role::Unknown;
    }

    // The later insert's timeline stamp at or behind the earlier's by less
    // than this instance's last block (its last two stamps, `now` and
    // `last`). False for anything but timeline stamps, or a timeline that
    // didn't move forward (a locate back, a loop).
    static bool behindByLessThanABlock (uint64_t later, uint64_t earlier, uint64_t now, uint64_t last)
    {
        if ((later & earlier & now & last & 1u) == 0 || now <= last || later > earlier) return false;
        return earlier - later < now - last;
    }

    void publishStamps (RoleShared::Slot& mine, uint64_t stamp, uint64_t check)
    {
        mine.stamp.store (stamp, std::memory_order_release);
        mine.check.store (check, std::memory_order_release);
        if (stamp != 0) m_lastStamp = stamp;
        if (check != 0) m_lastCheck = check;
    }

    void recordVote (RoleShared::Slot& mine, Role vote, Role theyLean, uint32_t nowMs)
    {
        m_lastVoteMs.store (nowMs == 0 ? 1u : nowMs, std::memory_order_relaxed);
        mine.lean.store ((uint32_t) vote, std::memory_order_release);
        // The streak only has to reach the lock: held there, it can't
        // overflow however long the host plays.
        m_agree = (vote == m_vote) ? std::min (m_agree + 1, kLockBlocks) : 1;
        m_vote  = vote;
        // Both leaning the same way: one of them can't be right.
        m_conflict.store (theyLean == vote, std::memory_order_relaxed);
    }

    // What this instance stands behind: a live full streak only. Not its
    // lock: a lock from before the order changed is stale evidence, and a
    // partner locking against it would hold the same role.
    // In a steady chain the streak never breaks, so a locked pair stays ready.
    void publishReady (RoleShared::Slot& mine, Role theyReady)
    {
        const Role ready = (m_agree >= kLockBlocks) ? m_vote : Role::Unknown;
        mine.ready.store ((uint32_t) ready, std::memory_order_release);
        if (ready != Role::Unknown && theyReady == ready) m_conflict.store (true, std::memory_order_relaxed);
    }

    // A full streak locks the role once the partner stands behind the other.
    void updateLock (Role vote, Role theyReady)
    {
        if (m_agree < kLockBlocks) return;
        const Role opposite = vote == Role::Pre ? Role::Post : Role::Pre;
        if (theyReady == opposite)
        {
            m_locked.store (vote, std::memory_order_release);
        }
        else if (m_locked.load (std::memory_order_relaxed) == opposite)
        {
            // A full streak against my lock and no partner to pair with
            // (it leans my way too: the two now run side by side). The
            // lock is stale; holding it would leave both in one role.
            m_locked.store (Role::Unknown, std::memory_order_release);
        }
    }

    // The audio's lock: this instance's audio ready one way, the partner's
    // the other, and the timeline quiet long enough that it has nothing
    // to say.
    void lockFromAudio (uint32_t nowMs, const RoleShared::Slot& other)
    {
        if (! m_shiftedTimelines.load (std::memory_order_relaxed)) return;
        const uint32_t lastVote = m_lastVoteMs.load (std::memory_order_relaxed);
        if (lastVote != 0 && (uint32_t) (nowMs - lastVote) < kAudioAfterMs) return;
        const int mine = m_audio.ready();
        if (mine == 0) return;
        if (other.audio.ready.load (std::memory_order_acquire) != -mine) return;
        m_locked.store (mine > 0 ? Role::Pre : Role::Post, std::memory_order_release);
    }

    // The partner's stamp is this cycle: it ran first (Post). It is this
    // instance's previous cycle: it hasn't run yet (Pre). Else nothing.
    static Role voteFrom (uint64_t theirs, uint64_t mine, uint64_t myLast)
    {
        if (theirs == mine)                    return Role::Post;
        if (myLast != 0 && theirs == myLast)   return Role::Pre;
        return Role::Unknown;
    }

    bool claim (uint32_t nowMs)
    {
        for (int k = 0; k < 2; ++k)
        {
            auto& s = m_shared->slots[k];
            uint32_t cur = s.id.load (std::memory_order_acquire);
            const bool free = cur == 0u
                           || (uint32_t) (nowMs - s.beatMs.load (std::memory_order_relaxed)) >= kSlotStaleMs;
            if (free && s.id.compare_exchange_strong (cur, m_id, std::memory_order_acq_rel))
            {
                s.beatMs.store (nowMs, std::memory_order_relaxed);
                s.stamp.store (0, std::memory_order_relaxed);
                s.check.store (0, std::memory_order_relaxed);
                s.lean .store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
                s.ready.store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
                m_audio.reset (s.audio);
                m_slot = k;
                return true;
            }
        }
        return false;
    }

    RoleShared*           m_shared = nullptr;
    const uint32_t        m_id;
    int                   m_slot = -1;
    uint64_t              m_lastStamp = 0;
    uint64_t              m_lastCheck = 0;
    Role                  m_vote  = Role::Unknown;
    int                   m_agree = 0;
    std::atomic<Role>     m_locked   { Role::Unknown };
    std::atomic<bool>     m_idle     { false };
    std::atomic<bool>     m_partner  { false };
    std::atomic<bool>     m_present  { false };
    enum class Alone : uint8_t { NotYetRun, Yes, No };
    std::atomic<Alone>    m_alone    { Alone::NotYetRun };   // what the last block found (actsAsPre)
    std::atomic<bool>     m_conflict { false };
    std::atomic<uint32_t> m_lastVoteMs { 0 };
    std::atomic<bool>     m_shiftedTimelines { false };   // the host shifts later inserts back
    AudioOrder            m_audio;                        // audio thread
};

} // namespace scope
