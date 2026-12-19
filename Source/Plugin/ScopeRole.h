/*
  ==============================================================================
    ScopeRole.h  -  Biltroy Scope: which end of the chain this instance is.

    Two Biltroy Scope instances sit around the plugin under test. The one the
    host processes first in each audio cycle is upstream (Pre: it sends the
    clean signal); the other is downstream (Post: it measures and shows the
    full interface). Nothing in the audio says which is which, but the order
    the host calls them in does.

    Until that order is seen, each takes a role on arrival, so a Scope
    shows a role at once: the first one to take a slot is Pre; the next
    takes the opposite of what the first acts as (each slot says, and
    where its role came from). A role set by hand outranks one the order
    locked, which outranks a saved project's, which outranks arrival; a
    Scope gives way to a partner of higher rank in the same role, and a
    saved role is taken over a partner of lower rank (a copy of a Pre
    takes Post). Once the
    order below locks, it wins over all of that: a Scope added before the
    plugin arrived as Post, and moves to Pre. Two that turn out to run
    side by side (both lean Pre) act as neither until something locks:
    they pass audio through, and the panel says why.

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

    Two slots. Off the audio thread, before claiming, a Scope frees a
    silent slot whose process has exited (a crashed host, on macOS where
    the segment outlives it); a slot of its own process is never freed
    that way. Then it takes an empty slot first, so one the host has
    stopped calling (Cubase's suspend on a silent track) keeps its slot and
    its role when the next Scope arrives. Only with both slots held does a
    Scope take one silent for kSlotStaleMs (a closed or inactive project, a
    crashed host), and then it doesn't count the other slot as there unless
    that one still beats. Otherwise a third instance stays idle. A slot
    frees at once when its instance goes away (release()).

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
inline constexpr uint32_t kRoleMagic = 0x42535235u;   // 'BSR5'
inline constexpr char     kRoleSegmentName[] = "BiltroyScopeRole5";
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
        std::atomic<uint32_t> pid;      // the process holding the slot
        std::atomic<uint32_t> acting;   // the role it acts as: a Role (Unknown = none yet), | where it came from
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
    static constexpr uint32_t kSlotStaleMs = 5000;   // with no slot empty, one silent this long can be taken
    static constexpr uint32_t kAudioAfterMs = 2000;  // the audio decides once the timeline is this quiet

    explicit RoleDetector (uint32_t instanceId) : m_id (instanceId == 0 ? 1u : instanceId) {}

    // Off the audio thread while no block runs (prepareToPlay), before the
    // first block or on a later prepare once the segment opens. Null:
    // detection off.
    void attach (RoleShared* shared) { m_shared = shared; }

    // Whether a process still runs (off the audio thread).
    using ProcessAlive = bool (*) (uint32_t pid);

    // Off the audio thread while no block runs (prepareToPlay): takes a slot
    // at once, so the role is there before the host's first call (a host
    // may not call a plugin on a silent track at all). `pid`: this process.
    // First frees a slot silent for kSlotStaleMs whose process `alive` says
    // has exited, so what a crashed host left doesn't count as a partner.
    void claimNow (uint32_t nowMs, uint32_t pid, ProcessAlive alive)
    {
        m_pid = pid;   // first: a slot the audio thread claims later carries it too
        if (m_shared == nullptr || m_slot >= 0) return;
        for (auto& s : m_shared->slots)
        {
            uint32_t cur = s.id.load (std::memory_order_acquire);
            const uint32_t owner = s.pid.load (std::memory_order_relaxed);
            if (cur != 0u && owner != pid && silentFor (s, nowMs) >= kSlotStaleMs && ! alive (owner))
                s.id.compare_exchange_strong (cur, 0u, std::memory_order_acq_rel);
        }
        m_idle.store (! claim (nowMs), std::memory_order_relaxed);
    }

    // Any thread: the role set by hand (Unknown: Auto). The partner reads
    // it, so a Scope added next takes the other one. Back to Auto, a role
    // from arrival is taken again against what the partner acts as now.
    void setForcedRole (Role r) noexcept
    {
        m_forced.store (r, std::memory_order_relaxed);
        const int slot = m_slot;
        if (r == Role::Unknown && slot >= 0 && m_shared != nullptr && ! m_firm.load (std::memory_order_relaxed))
            m_arrival.store (arrive (slot, 0u), std::memory_order_relaxed);
        publishActing();
    }

    // The saved role it was given (Unknown: none), kept for a save made
    // before it takes a slot.
    Role     savedRole() const { return m_wanted.load (std::memory_order_relaxed); }

    // Off the audio thread (a saved project): the role this Scope had. It
    // takes it at its claim, or now if it holds a slot and the partner
    // doesn't hold that role firmly or by a lock (a copy of a Pre takes
    // Post). A partner there by arrival alone gives way.
    void preferRole (Role r)
    {
        if (r != Role::Pre && r != Role::Post) return;
        m_wanted.store (r, std::memory_order_relaxed);
        const int slot = m_slot;
        if (m_shared == nullptr || slot < 0) return;
        const auto theirs = partnerSlot (slot, 0u);
        if (theirs.held && theirs.role == r && theirs.rank >= kSaved) return;
        m_arrival.store (r, std::memory_order_relaxed);
        m_firm.store (true, std::memory_order_relaxed);
        publishActing();
    }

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
        const bool theyMoved = theirs.stamp != m_theirLastStamp;   // it ran since this one last voted
        if (vote != Role::Unknown) m_theirLastStamp = theirs.stamp;
        publishStamps (mine, stamp, check);
        if (vote != Role::Unknown) recordVote (mine, vote, theirs.lean, theyMoved, nowMs);
        publishReady (mine, theirs.ready, partner);
        if (vote != Role::Unknown) updateLock (vote, theirs.ready);
        m_audio.onBlock (mine.audio, other.audio, partner ? other.id.load (std::memory_order_relaxed) : 0u, in);
        if (partner) lockFromAudio (nowMs, other);
        publishActing();
        return m_locked.load (std::memory_order_relaxed);
    }

    // Gives up the slot at once (the instance is going away).
    void release()
    {
        if (m_shared == nullptr || m_slot < 0) return;
        m_shared->slots[m_slot].lean .store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
        m_shared->slots[m_slot].ready.store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
        m_shared->slots[m_slot].audio.ready.store (0, std::memory_order_relaxed);
        m_shared->slots[m_slot].acting.store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
        uint32_t expected = m_id;
        m_shared->slots[m_slot].id.compare_exchange_strong (expected, 0u, std::memory_order_acq_rel);
        m_slot = -1;
    }

    // Any thread.
    Role     lockedRole()    const { return m_locked.load (std::memory_order_acquire); }
    bool     isIdle()        const { return m_idle.load (std::memory_order_relaxed); }
    bool     partnerAlive()  const { return m_partner.load (std::memory_order_relaxed); }
    // What Auto acts as: the order the host runs the two in, once seen;
    // neither while the two run side by side; else the arrival role.
    Role     autoRole() const
    {
        const Role locked = m_locked.load (std::memory_order_acquire);
        if (locked != Role::Unknown) return locked;
        if (isConflicted()) return Role::Unknown;
        return arrivalRole();
    }
    // The order the host runs them in put this one in the other role.
    bool     movedByOrder() const
    {
        const Role locked = m_locked.load (std::memory_order_acquire);
        const Role arrival = arrivalRole();
        return locked != Role::Unknown && arrival != Role::Unknown && locked != arrival;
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
            m_slot = -1;   // silent long enough, with no slot empty, for another to take it
        if (m_slot < 0 && ! claim (nowMs))
        {
            m_idle.store (true, std::memory_order_relaxed);
            return false;
        }
        m_idle.store (false, std::memory_order_relaxed);
        return true;
    }

    // This instance's heartbeat; whether a partner beats too.
    bool beat (RoleShared::Slot& mine, const RoleShared::Slot& other, uint32_t nowMs)
    {
        mine.beatMs.store (nowMs, std::memory_order_relaxed);
        const bool partner = other.id.load (std::memory_order_acquire) != 0u
                          && (uint32_t) (nowMs - other.beatMs.load (std::memory_order_relaxed)) < kAliveMs;
        m_partner.store (partner, std::memory_order_relaxed);
        // Two can only lean the same way while both run. A partner that
        // stops leaves its last stamp behind, which reads as Pre votes
        // for kAliveMs: that isn't a pair side by side.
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

    void recordVote (RoleShared::Slot& mine, Role vote, Role theyLean, bool theyMoved, uint32_t nowMs)
    {
        m_lastVoteMs.store (nowMs == 0 ? 1u : nowMs, std::memory_order_relaxed);
        mine.lean.store ((uint32_t) vote, std::memory_order_release);
        // The streak only has to reach the lock: held there, it can't
        // overflow however long the host plays.
        m_agree = (vote == m_vote) ? std::min (m_agree + 1, kLockBlocks) : 1;
        m_vote  = vote;
        // Both leaning the same way: one of them can't be right. Not a
        // partner that has stopped: its last stamp reads as a Pre vote, and
        // its last lean is Pre too.
        m_conflict.store (theyMoved && theyLean == vote, std::memory_order_relaxed);
    }

    // What this instance stands behind: a live full streak only. Not its
    // lock: a lock from before the order changed is stale evidence, and a
    // partner locking against it would hold the same role.
    // In a steady chain the streak never breaks, so a locked pair stays ready.
    void publishReady (RoleShared::Slot& mine, Role theyReady, bool partner)
    {
        const Role ready = (m_agree >= kLockBlocks) ? m_vote : Role::Unknown;
        mine.ready.store ((uint32_t) ready, std::memory_order_release);
        if (partner && ready != Role::Unknown && theyReady == ready) m_conflict.store (true, std::memory_order_relaxed);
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

    // Takes an empty slot, else (both held) one silent for kSlotStaleMs.
    bool claim (uint32_t nowMs)
    {
        for (const bool displace : { false, true })
            for (int k = 0; k < 2; ++k)
            {
                auto& s = m_shared->slots[k];
                uint32_t cur = s.id.load (std::memory_order_acquire);
                const bool free = displace ? cur != 0u && silentFor (s, nowMs) >= kSlotStaleMs
                                           : cur == 0u;
                if (free && s.id.compare_exchange_strong (cur, m_id, std::memory_order_acq_rel))
                {
                    s.beatMs.store (nowMs, std::memory_order_relaxed);
                    s.stamp.store (0, std::memory_order_relaxed);
                    s.check.store (0, std::memory_order_relaxed);
                    s.lean .store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
                    s.ready.store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
                    s.acting.store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
                    s.pid.store (m_pid, std::memory_order_relaxed);
                    m_audio.reset (s.audio);
                    const Role wanted = m_wanted.load (std::memory_order_relaxed);
                    const Role role = arrive (k, displace ? nowMs : 0u);
                    m_firm.store (wanted != Role::Unknown && role == wanted, std::memory_order_relaxed);
                    m_arrival.store (role, std::memory_order_relaxed);
                    m_displaced.store (displace, std::memory_order_relaxed);
                    m_slot = k;
                    publishActing();
                    return true;
                }
            }
        return false;
    }

    static uint32_t silentFor (const RoleShared::Slot& s, uint32_t nowMs)
    {
        return nowMs - s.beatMs.load (std::memory_order_relaxed);
    }

    // In `acting`, beside the role, where it came from: its rank. A Scope
    // gives way to a partner of higher rank in the same role.
    static constexpr uint32_t kArrived = 0, kSaved = 1, kLockedRank = 2, kByHand = 3;
    static constexpr int      kRankShift = 8;

    struct Other { bool held = false; uint32_t rank = kArrived; Role role = Role::Unknown; };

    // The other slot as it stands. `displacedAt`: this one took a silent
    // slot at that time (nonzero), so the other counts only if it beats.
    Other partnerSlot (int mySlot, uint32_t displacedAt) const
    {
        const auto& s = m_shared->slots[1 - mySlot];
        Other o;
        o.held = s.id.load (std::memory_order_acquire) != 0u
              && (displacedAt == 0u || silentFor (s, displacedAt) < kSlotStaleMs);
        if (! o.held) return o;
        const uint32_t a = s.acting.load (std::memory_order_acquire);
        o.role = (Role) (a & 0xffu);
        o.rank = a >> kRankShift;
        return o;
    }

    // The role to take on arrival in slot `k`: Pre with nobody there; else
    // the opposite of what the other acts as. A saved role wins unless the
    // other holds it firmly. One there that hasn't said yet (it claimed in
    // the same moment): slot 0 is Pre, so the two still split.
    Role arrive (int k, uint32_t displacedAt) const
    {
        const Other o = partnerSlot (k, displacedAt);
        const Role wanted = m_wanted.load (std::memory_order_relaxed);
        if (wanted != Role::Unknown && ! (o.role == wanted && o.rank >= kSaved)) return wanted;
        if (! o.held) return Role::Pre;
        if (o.role == Role::Unknown) return k == 0 ? Role::Pre : Role::Post;
        return o.role == Role::Post ? Role::Pre : Role::Post;
    }

    // The arrival role, given way to a partner of higher rank in it: by
    // hand, saved when this one's isn't, or locked while this one isn't (a
    // lock one side dropped). Not a lock while this one is locked too: the
    // arrival then stays what it was, for movedByOrder. A Scope that took a
    // silent slot counts the other only while it beats.
    Role arrivalRole() const
    {
        const Role arrival = m_arrival.load (std::memory_order_relaxed);
        const int slot = m_slot;
        if (arrival == Role::Unknown || slot < 0 || m_shared == nullptr) return arrival;
        const uint32_t mine = m_firm.load (std::memory_order_relaxed) ? kSaved : kArrived;
        const uint32_t myBeat = m_shared->slots[slot].beatMs.load (std::memory_order_relaxed);
        const Other o = partnerSlot (slot, m_displaced.load (std::memory_order_relaxed) ? (myBeat == 0u ? 1u : myBeat) : 0u);
        const bool lockedHere = m_locked.load (std::memory_order_relaxed) != Role::Unknown;
        if (o.held && o.role == arrival && o.rank > mine && (o.rank != kLockedRank || ! lockedHere))
            return arrival == Role::Pre ? Role::Post : Role::Pre;
        return arrival;
    }

    // The role this instance acts as, for the partner (and a Scope added
    // next) to read: set by hand, else Auto's, with where it came from.
    void publishActing()
    {
        const int slot = m_slot;
        if (m_shared == nullptr || slot < 0) return;
        const Role forced = m_forced.load (std::memory_order_relaxed);
        const bool locked = m_locked.load (std::memory_order_relaxed) != Role::Unknown;
        const Role role = forced != Role::Unknown ? forced : autoRole();
        const uint32_t rank = forced != Role::Unknown ? kByHand
                            : locked ? kLockedRank
                            : m_firm.load (std::memory_order_relaxed) ? kSaved : kArrived;
        m_shared->slots[slot].acting.store ((uint32_t) role | (rank << kRankShift), std::memory_order_release);
    }

    RoleShared*           m_shared = nullptr;
    const uint32_t        m_id;
    std::atomic<int>      m_slot { -1 };   // audio thread, or off it while no block runs; read by publishActing
    std::atomic<Role>     m_arrival { Role::Unknown };
    std::atomic<Role>     m_wanted  { Role::Unknown };   // a saved project's role
    std::atomic<Role>     m_forced  { Role::Unknown };   // the role set by hand
    std::atomic<bool>     m_firm    { false };           // the arrival role came from a saved project
    std::atomic<bool>     m_displaced { false };         // its slot was taken from a silent holder
    uint64_t              m_lastStamp = 0;
    uint64_t              m_lastCheck = 0;
    uint64_t              m_theirLastStamp = 0;   // the partner's stamp at this one's last vote
    uint32_t              m_pid = 0;
    Role                  m_vote  = Role::Unknown;
    int                   m_agree = 0;
    std::atomic<Role>     m_locked   { Role::Unknown };
    std::atomic<bool>     m_idle     { false };
    std::atomic<bool>     m_partner  { false };
    std::atomic<bool>     m_conflict { false };
    std::atomic<uint32_t> m_lastVoteMs { 0 };
    std::atomic<bool>     m_shiftedTimelines { false };   // the host shifts later inserts back
    AudioOrder            m_audio;                        // audio thread
};

} // namespace scope
