/*
  ==============================================================================
    ScopeRole.h  -  Biltroy Scope: which end of the chain this instance is.

    Two Biltroy Scope instances sit around the plugin under test. The one the
    host processes first in each audio cycle is upstream (Pre: it sends the
    clean signal); the other is downstream (Post: it measures and shows the
    full interface). Nothing in the audio says which is which, but the order
    the host calls them in does (backlog #77, decided in #30).

    Each block, an instance stamps the cycle it is processing (the host's
    timeline position while playing, else the host's time for the cycle,
    both the same for every insert in one cycle) into its slot of a small
    shared segment, after reading its partner's stamp:
      - the partner's stamp is this same cycle: the partner went first in it,
        so this instance is downstream (Post);
      - the partner's stamp is an older cycle: this instance went first (Pre).
    In a chain A -> B the host calls A then B in every cycle, in either load
    order, with any block size, and under ASIO-Guard or anticipative
    processing, which run cycles ahead but keep the order within one. The
    Pre-to-Post audio handoff already relies on that order. The order of
    calls alone can't tell (A,B,A,B is the same stream as B,A,B,A shifted by
    one); the cycle stamp is what splits it into cycles. A block whose stamp
    hasn't moved (stopped transport, no host time) doesn't vote.

    A vote counts only while the partner is alive. After kLockBlocks votes in
    a row agree, the role locks and stays locked: a partner that stops (host
    bypass that skips the plugin, a stopped transport) can't flip it. Votes
    that keep disagreeing (the two run on different threads, so the order
    is arbitrary) never lock; the UI then asks for the role to be set by
    hand. A third instance finds both slots taken and stays idle.

    Header-only and clock-free (callers pass the time), so the logic is
    tested headless over plain memory.
  ==============================================================================
*/

#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace scope
{

enum class Role : int { Unknown = 0, Pre = 1, Post = 2, Idle = 3 };

inline constexpr uint32_t kRoleMagic = 0x42535231u;   // 'BSR1'; bump if the layout changes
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
    };
    std::atomic<uint32_t> magic;
    uint32_t              pad = 0;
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
    static constexpr int      kLockBlocks = 200;   // ~2 s at 512 samples / 48 kHz
    static constexpr uint32_t kAliveMs    = 500;   // a partner silent this long is gone

    explicit RoleDetector (uint32_t instanceId) : m_id (instanceId == 0 ? 1u : instanceId) {}

    // Message thread, before the first block (and only then). Null: detection off.
    void attach (RoleShared* shared) { m_shared = shared; }

    // Audio thread: once per block the host processes, including blocks it
    // processes bypassed. `stamp`: cycleStamp() for this block. Returns the
    // locked role, Idle while a third instance, or Unknown while deciding.
    Role onBlock (uint32_t nowMs, uint64_t stamp)
    {
        if (m_shared == nullptr) return Role::Unknown;

        if (m_slot >= 0 && m_shared->slots[m_slot].id.load (std::memory_order_acquire) != m_id)
            m_slot = -1;   // went silent long enough for another instance to take the slot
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
        const uint64_t theirs = other.stamp.load (std::memory_order_acquire);
        const bool moved = stamp != 0 && stamp != m_lastStamp;
        mine.stamp.store (stamp, std::memory_order_release);
        m_lastStamp = stamp;

        if (partner && moved && m_locked.load (std::memory_order_relaxed) == Role::Unknown)
        {
            const Role vote = (theirs == stamp) ? Role::Post : Role::Pre;
            m_agree = (vote == m_vote) ? m_agree + 1 : 1;
            m_vote  = vote;
            if (m_agree >= kLockBlocks)
                m_locked.store (vote, std::memory_order_release);
        }
        return m_locked.load (std::memory_order_relaxed);
    }

    // Gives up the slot at once (the instance is going away).
    void release()
    {
        if (m_shared == nullptr || m_slot < 0) return;
        uint32_t expected = m_id;
        m_shared->slots[m_slot].id.compare_exchange_strong (expected, 0u, std::memory_order_acq_rel);
        m_slot = -1;
    }

    // Any thread.
    Role lockedRole()    const { return m_locked.load (std::memory_order_acquire); }
    bool isIdle()        const { return m_idle.load (std::memory_order_relaxed); }
    bool partnerAlive()  const { return m_partner.load (std::memory_order_relaxed); }

private:
    bool claim (uint32_t nowMs)
    {
        for (int k = 0; k < 2; ++k)
        {
            auto& s = m_shared->slots[k];
            uint32_t cur = s.id.load (std::memory_order_acquire);
            const bool free = cur == 0u
                           || (uint32_t) (nowMs - s.beatMs.load (std::memory_order_relaxed)) >= kAliveMs;
            if (free && s.id.compare_exchange_strong (cur, m_id, std::memory_order_acq_rel))
            {
                s.beatMs.store (nowMs, std::memory_order_relaxed);
                m_slot = k;
                return true;
            }
        }
        return false;
    }

    RoleShared*       m_shared = nullptr;
    const uint32_t    m_id;
    int               m_slot = -1;
    uint64_t          m_lastStamp = 0;
    Role              m_vote  = Role::Unknown;
    int               m_agree = 0;
    std::atomic<Role> m_locked  { Role::Unknown };
    std::atomic<bool> m_idle    { false };
    std::atomic<bool> m_partner { false };
};

} // namespace scope
