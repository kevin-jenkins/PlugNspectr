/*
  ==============================================================================
    PnsCpuMeter.h
    The plugin's processing cost over recent blocks (kevin-jenkins/biltroy-bench-backlog#72).

    Post's audio thread hands every block's Pre end and Post start to
    onPostBlock(); the meter judges it (PnsCpuTiming.h) and keeps the
    measured shares in a rolling window. The editor reads typical (median),
    worst (99th percentile) and the peak since the last reset, or why there
    is no number.

    Never a guess: one block in the recent history that Pre ended on another
    thread, in another process or on another named track means the host doesn't run the chain back
    to back, so no number shows, and the blocks measured until then are
    dropped (the same thread then was chance, not order). Blocks that are
    out of order, or that can't be checked, may be the odd one (a skipped
    block); more than one in kMaxMissedShare of the recent ones and no
    number shows either.

    The audio thread only stores to atomics: no locks, no allocation. The
    editor's reset is a request the audio thread carries out at its next
    block, so the two never write the same state.
  ==============================================================================
*/

#pragma once

#include "PnsCpuTiming.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

namespace pns::cpu
{

class Meter
{
public:
    static constexpr int kWindow      = 1024;   // measured blocks kept: about 11 s at 512 / 48 kHz
    static constexpr int kHistory     = 64;     // judged blocks the state is decided from
    static constexpr int kMinBlocks   = 16;     // judged, and measured, before anything is shown
    static constexpr int kMaxMissedShare = 8;   // at most 1 in 8 recent blocks out of order or unchecked
    static constexpr double kWorstQuantile = 0.99;

    enum class State
    {
        Waiting,       // not enough blocks judged or measured yet
        Parallel,      // Pre ended on another thread: the host runs the chain in parallel
        Separate,      // Pre and Post run in different processes
        OtherTracks,   // the host names their tracks, and they differ
        Unconfirmed,   // the host's timing can't confirm one Pre, plugin and Post per cycle
        Measuring
    };

    struct Reading
    {
        State    state   = State::Waiting;
        float    typical = 0.0f, worst = 0.0f, peak = 0.0f;   // shares of the budget (1 = all of it)
        int      blocks  = 0;                                  // measured blocks in the window
        uint32_t judgedTotal = 0;                              // blocks judged since construction: moves while audio flows
    };

    Meter() { for (auto& v : m_window) v.store (0.0f, std::memory_order_relaxed); }

    //==========================================================================
    // Audio thread: one call per Post block.
    void onPostBlock (const PreEnd& pre, const PostStart& post) noexcept
    {
        applyReset();
        const auto j = judge (pre, m_lastCount, withPerCycleTime (post), m_shiftedTimelines.load (std::memory_order_relaxed));
        if (pre.count != 0) m_lastCount = pre.count;
        if (j.verdict == Verdict::Nothing || j.verdict == Verdict::First) return;
        if (j.verdict == Verdict::OtherThread || j.verdict == Verdict::OtherProcess || j.verdict == Verdict::OtherTrack)
            dropMeasured();   // the blocks measured until now were chance, not order
        remember (j.verdict);
        if (stateFromHistory() == State::Unconfirmed)
        {
            dropMeasured();   // the order can't be confirmed: neither can what was measured around it
            return;
        }
        if (j.verdict == Verdict::Measured) record ((float) j.share);
    }

    // Off the audio thread, before blocks run: the host hands a later insert
    // the time of the audio it receives (Cubase, Nuendo; #162).
    void setShiftedTimelines (bool on) noexcept { m_shiftedTimelines.store (on, std::memory_order_relaxed); }

    //==========================================================================
    // Any thread but the audio thread: clears the window, the peak and the
    // history at the next block. Until then read() says Waiting.
    void reset() noexcept { m_resetAsked.fetch_add (1, std::memory_order_relaxed); }

    Reading read() const
    {
        Reading r;
        r.judgedTotal = m_judgedTotal.load (std::memory_order_relaxed);
        if (m_resetAsked.load (std::memory_order_relaxed) != m_resetDone.load (std::memory_order_acquire))
            return r;
        r.state = stateFromHistory();
        const uint32_t written = m_written.load (std::memory_order_acquire);
        r.blocks = (int) std::min<uint32_t> (written, (uint32_t) kWindow);
        if (r.state != State::Measuring) return r;
        if (r.blocks < kMinBlocks) { r.state = State::Waiting; return r; }

        std::array<float, kWindow> v;
        for (int i = 0; i < r.blocks; ++i) v[(size_t) i] = m_window[(size_t) i].load (std::memory_order_relaxed);
        r.typical = quantile (v, r.blocks, 0.5);
        r.worst   = quantile (v, r.blocks, kWorstQuantile);
        r.peak    = m_peak.load (std::memory_order_relaxed);
        return r;
    }

private:
    enum Kind { kThread, kProcess, kTrack, kOrder, kKinds };

    State stateFromHistory() const
    {
        const int judged = m_judged.load (std::memory_order_relaxed);
        if (judged < kMinBlocks) return State::Waiting;
        auto count = [this] (Kind k) { return m_missed[(size_t) k].load (std::memory_order_relaxed); };
        if (count (kProcess) > 0) return State::Separate;
        if (count (kThread)  > 0) return State::Parallel;
        if (count (kTrack)   > 0) return State::OtherTracks;
        if (count (kOrder) * kMaxMissedShare > judged) return State::Unconfirmed;
        return State::Measuring;
    }

    // The value at quantile q of the first n, nearest rank.
    static float quantile (std::array<float, kWindow>& v, int n, double q)
    {
        const int k = juce::jlimit (0, n - 1, (int) std::ceil (q * n) - 1);
        std::nth_element (v.begin(), v.begin() + k, v.begin() + n);
        return v[(size_t) k];
    }

    void applyReset() noexcept
    {
        const uint32_t asked = m_resetAsked.load (std::memory_order_relaxed);
        if (asked == m_resetDone.load (std::memory_order_relaxed)) return;
        dropMeasured();
        m_bits.fill (0);
        m_bitCount = 0;
        m_judged.store (0, std::memory_order_relaxed);
        for (auto& m : m_missed) m.store (0, std::memory_order_relaxed);
        m_resetDone.store (asked, std::memory_order_release);
    }

    // A host time that hasn't changed since Post's last block isn't the
    // cycle's: a frozen or coarse clock. Post's block goes without it.
    PostStart withPerCycleTime (PostStart post) noexcept
    {
        const uint64_t t = post.cycle.hostTimeNs;
        if (t != 0 && t == m_lastPostTime) post.cycle.hostTimeNs = 0;
        m_lastPostTime = t;
        return post;
    }

    void dropMeasured() noexcept
    {
        m_written.store (0, std::memory_order_relaxed);
        m_peak.store (0.0f, std::memory_order_relaxed);
    }

    static int kindOf (Verdict v) noexcept
    {
        switch (v)
        {
            case Verdict::OtherThread:   return kThread;
            case Verdict::OtherProcess:  return kProcess;
            case Verdict::OtherTrack:    return kTrack;
            case Verdict::NotBackToBack:
            case Verdict::Unconfirmed:   return kOrder;
            case Verdict::Nothing:
            case Verdict::First:
            case Verdict::Measured:      break;
        }
        return -1;
    }

    // The last kHistory judged blocks, one bit per block in each kind's word.
    void remember (Verdict v) noexcept
    {
        const int kind = kindOf (v);
        m_bitCount = std::min (m_bitCount + 1, kHistory);
        const uint64_t mask = m_bitCount >= 64 ? ~(uint64_t) 0 : (((uint64_t) 1 << m_bitCount) - 1);
        for (int k = 0; k < kKinds; ++k)
        {
            auto& w = m_bits[(size_t) k];
            w = ((w << 1) | (k == kind ? 1u : 0u)) & mask;
            m_missed[(size_t) k].store (juce::countNumberOfBits (w), std::memory_order_relaxed);
        }
        m_judged.store (m_bitCount, std::memory_order_relaxed);
        m_judgedTotal.store (m_judgedTotal.load (std::memory_order_relaxed) + 1u, std::memory_order_relaxed);
    }

    void record (float share) noexcept
    {
        const uint32_t n = m_written.load (std::memory_order_relaxed);
        m_window[(size_t) (n % (uint32_t) kWindow)].store (share, std::memory_order_relaxed);
        if (share > m_peak.load (std::memory_order_relaxed)) m_peak.store (share, std::memory_order_relaxed);
        m_written.store (n + 1, std::memory_order_release);
    }

    static_assert (kHistory <= 64, "the history is one 64-bit word per kind");

    // Audio thread only.
    uint32_t m_lastCount = 0;
    uint64_t m_lastPostTime = 0;
    std::array<uint64_t, kKinds> m_bits {};
    int      m_bitCount  = 0;

    // Published to the editor.
    std::array<std::atomic<float>, kWindow> m_window;
    std::atomic<uint32_t> m_written { 0 };
    std::atomic<float>    m_peak    { 0.0f };
    std::atomic<int>      m_judged  { 0 };
    std::array<std::atomic<int>, kKinds> m_missed {};
    std::atomic<uint32_t> m_judgedTotal { 0 };
    std::atomic<uint32_t> m_resetAsked { 0 }, m_resetDone { 0 };
    std::atomic<bool>     m_shiftedTimelines { false };   // the host shifts later inserts back (#162)
};

} // namespace pns::cpu
