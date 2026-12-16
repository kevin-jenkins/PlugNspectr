/*
  ==============================================================================
    ScopeRole.h  -  Biltroy Scope: which end of the chain this instance is.

    Two Biltroy Scope instances sit around the plugin under test. The one the
    host processes first in each audio cycle is upstream (Pre: it sends the
    clean signal); the other is downstream (Post: it measures and shows the
    full interface). Nothing in the audio says which is which, but the order
    the host calls them in does (backlog #77, decided in #30).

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
        that shifts a later insert's timeline by the plugin's latency, a
        host time that differs per call, the first block): no vote.
    Each instance publishes its lean (its latest vote). A role locks only
    after kLockBlocks votes in a row agree AND the partner leans the other
    way, so two instances can never both lock the same role: two Scopes the
    host runs in parallel (both see the other's previous cycle, both lean
    Pre) never lock, and say so.

    Once locked, the role holds while there is no evidence against it (a
    partner that stops, a stopped transport, the odd reordered cycle). The
    same evidence that locked it can move it: kLockBlocks votes in a row for
    the other role, with the partner agreeing, re-lock it. So moving a Scope
    across the plugin swaps the two roles about two seconds later instead of
    inverting every measurement.

    Two slots. A third instance finds both taken and stays idle. A slot frees
    at once when its instance goes away (release()), or after kSlotStaleMs of
    silence (a crashed host), long enough that a pair the host pauses for a
    while keeps its slots.

    Header-only and clock-free (callers pass the time), so the logic is
    tested headless over plain memory.
  ==============================================================================
*/

#pragma once

#include <atomic>
#include <cstdint>

namespace scope
{

enum class Role : int { Unknown = 0, Pre = 1, Post = 2, Idle = 3 };

inline constexpr uint32_t kRoleMagic = 0x42535232u;   // 'BSR2'; bump if the layout changes
inline constexpr char     kRoleSegmentName[] = "BiltroyScopeRole";

// The shared part. Lock-free atomics only, so it can live in a mapped
// segment shared by two processes.
struct RoleShared
{
    struct Slot
    {
        std::atomic<uint32_t> id;       // instance holding the slot (0 = free)
        std::atomic<uint32_t> beatMs;   // when it last processed a block
        std::atomic<uint64_t> stamp;    // the cycle it last processed (0 = none)
        std::atomic<uint32_t> lean;     // its latest vote: a Role (Unknown = none yet)
        uint32_t              pad;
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

class RoleDetector
{
public:
    static constexpr int      kLockBlocks  = 200;    // ~2 s at 512 samples / 48 kHz
    static constexpr uint32_t kAliveMs     = 500;    // a partner silent this long isn't there
    static constexpr uint32_t kSlotStaleMs = 5000;   // a slot silent this long can be taken

    explicit RoleDetector (uint32_t instanceId) : m_id (instanceId == 0 ? 1u : instanceId) {}

    // Before the first block (and only then). Null: detection off.
    void attach (RoleShared* shared) { m_shared = shared; }

    // Audio thread: once per block the host processes, including blocks it
    // processes bypassed. `stamp`: cycleStamp() for this block. Returns the
    // locked role, Idle while a third instance, or Unknown while deciding.
    Role onBlock (uint32_t nowMs, uint64_t stamp)
    {
        if (m_shared == nullptr) return Role::Unknown;

        if (m_slot >= 0 && m_shared->slots[m_slot].id.load (std::memory_order_acquire) != m_id)
            m_slot = -1;   // silent long enough for another instance to take the slot
        if (m_slot < 0 && ! claim (nowMs))
        {
            m_idle.store (true, std::memory_order_relaxed);
            return Role::Idle;
        }
        m_idle.store (false, std::memory_order_relaxed);
        auto& mine  = m_shared->slots[m_slot];
        auto& other = m_shared->slots[1 - m_slot];
        mine.beatMs.store (nowMs, std::memory_order_relaxed);

        const bool partner = other.id.load (std::memory_order_acquire) != 0u
                          && (uint32_t) (nowMs - other.beatMs.load (std::memory_order_relaxed)) < kAliveMs;
        m_partner.store (partner, std::memory_order_relaxed);

        // Read the partner's stamp before writing ours.
        const uint64_t theirs   = other.stamp.load (std::memory_order_acquire);
        const auto     theyLean = (Role) other.lean.load (std::memory_order_acquire);
        Role vote = Role::Unknown;
        if (partner && stamp != 0 && stamp != m_lastStamp)
        {
            if (theirs == stamp)                              vote = Role::Post;
            else if (m_lastStamp != 0 && theirs == m_lastStamp) vote = Role::Pre;
        }
        mine.stamp.store (stamp, std::memory_order_release);
        if (stamp != 0) m_lastStamp = stamp;

        if (vote != Role::Unknown)
        {
            m_lastVoteMs.store (nowMs == 0 ? 1u : nowMs, std::memory_order_relaxed);
            mine.lean.store ((uint32_t) vote, std::memory_order_release);
            m_agree = (vote == m_vote) ? m_agree + 1 : 1;
            m_vote  = vote;
            const Role opposite = vote == Role::Pre ? Role::Post : Role::Pre;
            // Both leaning the same way: one of them can't be right.
            m_conflict.store (theyLean == vote, std::memory_order_relaxed);
            if (m_agree >= kLockBlocks && theyLean == opposite)
                m_locked.store (vote, std::memory_order_release);
        }
        return m_locked.load (std::memory_order_relaxed);
    }

    // Gives up the slot at once (the instance is going away).
    void release()
    {
        if (m_shared == nullptr || m_slot < 0) return;
        m_shared->slots[m_slot].lean.store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
        uint32_t expected = m_id;
        m_shared->slots[m_slot].id.compare_exchange_strong (expected, 0u, std::memory_order_acq_rel);
        m_slot = -1;
    }

    // Any thread.
    Role     lockedRole()    const { return m_locked.load (std::memory_order_acquire); }
    bool     isIdle()        const { return m_idle.load (std::memory_order_relaxed); }
    bool     partnerAlive()  const { return m_partner.load (std::memory_order_relaxed); }
    // The two lean the same way (both Pre: they run in parallel, not in a chain).
    bool     isConflicted()  const { return m_conflict.load (std::memory_order_relaxed); }
    // When the last vote was cast (0: never). No votes with a partner there:
    // the host gives nothing to tell cycles apart (stopped), or the two see
    // different times for one cycle.
    uint32_t lastVoteMs()    const { return m_lastVoteMs.load (std::memory_order_relaxed); }

private:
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
                s.lean.store ((uint32_t) Role::Unknown, std::memory_order_relaxed);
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
    Role                  m_vote  = Role::Unknown;
    int                   m_agree = 0;
    std::atomic<Role>     m_locked   { Role::Unknown };
    std::atomic<bool>     m_idle     { false };
    std::atomic<bool>     m_partner  { false };
    std::atomic<bool>     m_conflict { false };
    std::atomic<uint32_t> m_lastVoteMs { 0 };
};

} // namespace scope
