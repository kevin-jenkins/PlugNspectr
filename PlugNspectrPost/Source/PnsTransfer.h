/*
  ==============================================================================
    PnsTransfer.h
    The Compression tab's transfer curve: output level against input level.

    Pre plays a tone whose level ramps; the windowed RMS of the aligned Pre
    (input) and of Post (output) gives one point per window, binned by input
    level (-100..0 dBFS) and exponentially averaged per bin, on three curves:

      • AllWindows: every window, as the curve has always been drawn;
      • Rising / Falling: only windows on the way up, or on the way down, so a
        gate or expander with hysteresis shows both of its thresholds.

    The direction comes from where each sample is in Pre's ramp: Pre
    publishes the position, the cycle's length and the rising part's. A
    window whose samples aren't all in one part (across the turn), that
    passes the cycle's start (the jump back, the bottom turn, a restart), or
    whose positions break (a lost block, the alignment lag moving), goes on
    AllWindows only. A window with any sample the caller marks unusable
    (stale Pre, or Pre not yet playing the settings asked for) is dropped,
    and so is one with any of the hold at the bottom of a ramp that jumps
    back: what follows the rise there is the compressor releasing (#168).
    With no position (cycle 0), windows go on AllWindows only.

    Audio thread: push(). No allocation, and the bins are written under a
    try-lock that never waits (a window the reader holds the lock for is
    dropped from the average). read() and reset() take the lock; reset()
    leaves the windows under way to the audio thread to restart.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include "PnsInvalidOutput.h"
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace pns
{

class TransferEngine
{
public:
    // Input range and resolution of the curves.
    static constexpr float kMinDb = -100.0f;
    static constexpr float kBinW  = 0.5f;
    static constexpr int   kBins  = 201;
    static constexpr int   kWin48k = 2048;   // RMS window at 48 kHz (42.7 ms); as long at other rates

    enum Curve { AllWindows, Rising, Falling, kCurves };

    struct Curves
    {
        std::array<float, kBins> outDb[kCurves] {};
        std::array<bool,  kBins> valid[kCurves] {};
    };

    // Before audio (prepareToPlay): the window's length at this rate.
    void prepare (double sampleRate)
    {
        m_win = sampleRate > 0.0 ? juce::jmax (256, (int) std::lround (kWin48k * sampleRate / 48000.0)) : kWin48k;
        reset();
        restartWindows();
    }

    int windowLength() const { return m_win; }

    // Audio thread: `n` samples, the first at `posAtStart` in a ramp cycle of
    // `cycle` samples whose first `rise` rise. The rest fall, or with
    // `holdAfterRise` (the ramp jumps back) are the hold at the bottom, left
    // out. `usable`: all of them may be averaged.
    void push (const float* pre, const float* post, int n, uint32_t posAtStart, uint32_t rise, uint32_t cycle,
               bool usable, bool holdAfterRise = false)
    {
        if (pre == nullptr || post == nullptr) return;
        if (m_restart.exchange (false)) restartWindows();   // reset() since the last block
        if (! usable) m_winUnusable = true;

        uint32_t pos = cycle > 0 ? posAtStart % cycle : 0;
        for (int i = 0; i < n; ++i)
        {
            const bool rising = pos < rise;
            if (holdAfterRise && cycle > 0 && ! rising) m_winUnusable = true;
            if (m_winCount == 0)                                  { m_winRising = rising; m_winOnePart = cycle > 0; }
            // The cycle's start ends a part too (the jump back to the start,
            // the bottom turn, a restart), and so does any break in the
            // positions (a lost block, the alignment lag moving).
            else if (rising != m_winRising || pos == 0 || pos != m_nextPos) m_winOnePart = false;
            pos = cycle > 0 ? (pos + 1) % cycle : 0;
            m_nextPos = pos;

            m_sumSqPre  += (double) pre [i] * pre [i];
            m_sumSqPost += (double) post[i] * post[i];
            // NaN, Inf or a runaway sample: its window is left out, however
            // little it moves the window's level (#138).
            if (InvalidOutputWatch::invalid (pre[i]) || InvalidOutputWatch::invalid (post[i])) m_winUnusable = true;
            if (++m_winCount < m_win) continue;

            const double preRms  = std::sqrt (m_sumSqPre  / m_win);
            const double postRms = std::sqrt (m_sumSqPost / m_win);
            const bool   keep = ! m_winUnusable, onePart = m_winOnePart, up = m_winRising;
            m_sumSqPre = m_sumSqPost = 0.0;
            m_winCount = 0;
            m_winUnusable = ! usable;   // the rest of this block belongs to the next window
            if (! keep) continue;

            const double inDb  = 20.0 * std::log10 (juce::jmax (preRms,  1.0e-7));
            const double outDb = 20.0 * std::log10 (juce::jmax (postRms, 1.0e-7));
            store (AllWindows, inDb, outDb);
            if (onePart) store (up ? Rising : Falling, inDb, outDb);
        }
    }

    // The averaged output level per input bin on each curve.
    void read (Curves& out) const
    {
        const juce::SpinLock::ScopedLockType sl (m_lock);
        out = m_curves;
    }

    // Empties the curves; the audio thread starts its windows over on its
    // next block.
    void reset()
    {
        m_restart = true;   // first: a window the audio thread finishes from here on is not stored
        const juce::SpinLock::ScopedLockType sl (m_lock);
        m_curves = {};
    }

private:
    void restartWindows()
    {
        m_sumSqPre = m_sumSqPost = 0.0;
        m_winCount = 0;
        m_winUnusable = false;
    }

    void store (Curve c, double inDb, double outDb)
    {
        constexpr double kDecay = 0.9;
        if (! std::isfinite (inDb) || InvalidOutputWatch::invalidDb (outDb)) return;   // NaN or runaway from the plugin: no point (#138)
        if (inDb < kMinDb || inDb > 0.0) return;
        const int b = juce::jlimit (0, kBins - 1, (int) std::lround ((inDb - kMinDb) / kBinW));

        const juce::SpinLock::ScopedTryLockType sl (m_lock);
        if (! sl.isLocked()) return;
        // From before a reset() not yet taken up. Read under the lock, which
        // reset() takes after raising the flag.
        if (m_restart.load()) return;
        auto& o = m_curves.outDb[c][(size_t) b];
        auto& v = m_curves.valid[c][(size_t) b];
        if (v) o = (float) (o * kDecay + outDb * (1.0 - kDecay));
        else { o = (float) outDb; v = true; }
    }

    int    m_win       = kWin48k;
    double m_sumSqPre  = 0.0;
    double m_sumSqPost = 0.0;
    int    m_winCount  = 0;

    // The window under way: its part of the ramp, whether all its samples
    // were in it (and none at the cycle's start but the first), and whether
    // any was unusable.
    bool m_winRising = true, m_winOnePart = false, m_winUnusable = false;
    uint32_t m_nextPos = 0;   // the position that follows the last sample, across blocks

    std::atomic<bool>      m_restart { false };
    Curves                 m_curves;
    mutable juce::SpinLock m_lock;
};

} // namespace pns
