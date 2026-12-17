/*
  ==============================================================================
    PnsInvalidOutput.h - whether the plugin under test is putting out NaN or
    Inf (kevin-jenkins/biltroy-bench-backlog#138).

    Every average leaves a frame holding one out, so while the plugin keeps
    doing it the readings hold at the last good measurement. This says so,
    so a held curve isn't taken for a live one.

    Recent: a non-finite sample arrived within the last kHoldSeconds, of
    audio and of wall-clock time. Audio, so a host rendering faster than real
    time clears it as it plays; wall-clock, so it clears when the host stops
    calling (transport stopped, bypassed, removed) instead of sticking on.

    push() is the audio thread's: no allocation, no lock, no wait. recent()
    is any thread's.
  ==============================================================================
*/
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>

namespace pns
{
class InvalidOutputWatch
{
public:
    static constexpr double kHoldSeconds = 0.5;   // the warning outlasts the last bad sample by this

    void prepare (double sampleRate)
    {
        m_holdSamples = (int64_t) ((sampleRate > 0.0 ? sampleRate : 48000.0) * kHoldSeconds);
        m_holdLeft = 0;
        m_recent.store (false, std::memory_order_relaxed);
    }

    // One block of the plugin's output. `nowMs()`: a millisecond counter,
    // called only on a block holding a non-finite sample.
    template <typename Clock>
    void push (const float* const* ch, int numCh, int n, Clock&& nowMs) noexcept
    {
        if (ch == nullptr || n <= 0) return;
        bool bad = false;
        for (int c = 0; c < numCh && ! bad; ++c)
            if (const float* x = ch[c])
                for (int i = 0; i < n; ++i)
                    if (! std::isfinite (x[i])) { bad = true; break; }
        if (bad)
        {
            m_holdLeft = m_holdSamples;
            m_lastBadMs.store (nowMs(), std::memory_order_relaxed);
            m_recent.store (true, std::memory_order_release);
        }
        else if (m_holdLeft > 0)
        {
            m_holdLeft -= n;
            if (m_holdLeft <= 0) m_recent.store (false, std::memory_order_release);
        }
    }

    // A non-finite sample within the last kHoldSeconds of audio and of time.
    bool recent (uint32_t nowMs) const noexcept
    {
        if (! m_recent.load (std::memory_order_acquire)) return false;
        const uint32_t since = nowMs - m_lastBadMs.load (std::memory_order_relaxed);   // wraps safely
        return since < (uint32_t) (kHoldSeconds * 1000.0);
    }

private:
    int64_t               m_holdSamples = 24000;
    int64_t               m_holdLeft = 0;          // audio thread
    std::atomic<bool>     m_recent { false };
    std::atomic<uint32_t> m_lastBadMs { 0 };
};
} // namespace pns
