/*
  ==============================================================================
    PnsInvalidOutput.h - whether the plugin under test is putting out invalid
    samples: NaN, Inf, or past kMaxValid (+100 dBFS: no plugin's real gain)
    (kevin-jenkins/biltroy-bench-backlog#138).

    Every average leaves a frame holding one out, so while the plugin keeps
    doing it the readings hold at the last good measurement. This says so,
    so a held curve isn't taken for a live one.

    Recent: an invalid sample in a host block within the last kHoldSeconds,
    of audio and of wall-clock time. Audio, so a host rendering faster than
    real time clears it as it plays; wall-clock, so it clears when the host
    stops calling (transport stopped, bypassed, removed) instead of sticking
    on. Both holds are at least two host blocks long, so a host calling in
    blocks longer than kHoldSeconds neither hides it nor makes it blink.

    push() takes a whole host block and is the audio thread's: no
    allocation, no lock, no wait. recent() is any thread's.
  ==============================================================================
*/
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace pns
{
class InvalidOutputWatch
{
public:
    static constexpr double kHoldSeconds = 0.5;    // the warning outlasts the last bad block by this
    static constexpr float  kMaxValid    = 1e5f;   // +100 dBFS: past any real gain, a plugin blowing up
    static constexpr uint32_t kAheadMs   = 1000;   // a stamp this far past a reader's clock is a race, not old

    static constexpr double kMaxValidDb  = 100.0;  // kMaxValid as a level
    static bool invalid (float x) noexcept { return ! (std::abs (x) <= kMaxValid); }   // NaN too
    static bool invalidDb (double db) noexcept { return ! (db <= kMaxValidDb); }       // NaN too

    void prepare (double sampleRate)
    {
        m_sampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;
        m_holdLeft = 0;
        m_holdMs.store ((uint32_t) (kHoldSeconds * 1000.0), std::memory_order_relaxed);
        m_recent.store (false, std::memory_order_relaxed);
    }

    // One whole host block of the plugin's output. `nowMs()`: a millisecond
    // counter, called only on a block holding an invalid sample.
    template <typename Clock>
    void push (const float* const* ch, int numCh, int n, Clock&& nowMs) noexcept
    {
        if (ch == nullptr || n <= 0) return;
        bool bad = false;
        for (int c = 0; c < numCh && ! bad; ++c)
            if (const float* x = ch[c])
                for (int i = 0; i < n; ++i)
                    if (invalid (x[i])) { bad = true; break; }
        const int64_t holdSamples = std::max ((int64_t) (m_sampleRate * kHoldSeconds), 2 * (int64_t) n);
        if (bad)
        {
            m_holdLeft = holdSamples;
            m_holdMs.store ((uint32_t) std::ceil (1000.0 * (double) holdSamples / m_sampleRate), std::memory_order_relaxed);
            m_lastBadMs.store (nowMs(), std::memory_order_relaxed);
            m_recent.store (true, std::memory_order_release);
        }
        else if (m_holdLeft > 0)
        {
            m_holdLeft -= n;
            if (m_holdLeft <= 0) m_recent.store (false, std::memory_order_release);
        }
    }

    // An invalid sample within the last hold of audio: the analysis leaves
    // out what it gathers meanwhile, so every reading holds together. A
    // frame holding the bad sample ends within it. Audio thread.
    bool holding() const noexcept { return m_holdLeft > 0; }

    // An invalid sample within the hold, of audio and of time. A stamp up to
    // a second newer than `nowMs` (the audio thread moved on since the caller
    // read its clock) counts as recent; any other is old, however long ago.
    bool recent (uint32_t nowMs) const noexcept
    {
        if (! m_recent.load (std::memory_order_acquire)) return false;
        const uint32_t since = nowMs - m_lastBadMs.load (std::memory_order_relaxed);   // wraps safely
        return since < m_holdMs.load (std::memory_order_relaxed) || since > 0u - kAheadMs;
    }

private:
    double                m_sampleRate = 48000.0;
    int64_t               m_holdLeft = 0;          // audio thread
    std::atomic<uint32_t> m_holdMs { 500 };
    std::atomic<bool>     m_recent { false };
    std::atomic<uint32_t> m_lastBadMs { 0 };
};
// Every sample of a frame valid: the engines leave out a frame that isn't,
// so a runaway plugin's level never enters an average they then take
// minutes to forget (#138).
inline bool allValid (const float* x, size_t n) noexcept
{
    for (size_t i = 0; i < n; ++i)
        if (InvalidOutputWatch::invalid (x[i])) return false;
    return true;
}

// No NaN or Inf in x[0..n): an FFT's output, which a level so huge it
// overflows leaves non-finite (#138). A frame holding one is left out of an
// average, which would otherwise stay NaN for good (decay * NaN is NaN).
inline bool allFinite (const float* v, size_t n) noexcept
{
    return std::all_of (v, v + n, [] (float x) { return std::isfinite (x); });
}
} // namespace pns
