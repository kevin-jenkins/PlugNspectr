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

    The direction comes from the input level itself, so the engine needs to
    know nothing of the ramp's settings. It flips only once the level has
    moved kTurnDb past its last extreme (a tone's RMS ripples a little), and a
    step of more than kJumpDb between windows (the ramp jumping back to its
    start) is no direction: the window that straddles it is dropped, and the
    next ones count once the level moves again.

    Audio thread: push(). No allocation, and the bins are written under a
    try-lock that never waits (a window the reader holds the lock for is
    dropped from the average). read() and reset() take the lock; reset()
    leaves the windows under way to the audio thread to restart.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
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

    static constexpr double kTurnDb = 0.5;   // movement past the last extreme that turns the direction
    static constexpr double kJumpDb = 8.0;   // a step between windows no ramp makes (100 dB in 1 s is 4.3)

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

    // Audio thread.
    void push (const float* pre, const float* post, int n)
    {
        if (pre == nullptr || post == nullptr) return;
        if (m_restart.exchange (false)) restartWindows();   // reset() since the last block

        for (int i = 0; i < n; ++i)
        {
            m_sumSqPre  += (double) pre [i] * pre [i];
            m_sumSqPost += (double) post[i] * post[i];

            if (++m_winCount < m_win) continue;

            const double preRms  = std::sqrt (m_sumSqPre  / m_win);
            const double postRms = std::sqrt (m_sumSqPost / m_win);
            m_sumSqPre = m_sumSqPost = 0.0;
            m_winCount = 0;

            const double inDb  = 20.0 * std::log10 (juce::jmax (preRms,  1.0e-7));
            const double outDb = 20.0 * std::log10 (juce::jmax (postRms, 1.0e-7));
            window (inDb, outDb);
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
        {
            const juce::SpinLock::ScopedLockType sl (m_lock);
            m_curves = {};
        }
        m_restart = true;
    }

private:
    void restartWindows()
    {
        m_sumSqPre = m_sumSqPost = 0.0;
        m_winCount = 0;
        m_hasPrev = m_hasPending = false;
        m_dir = 0;
    }

    void window (double inDb, double outDb)
    {
        store (AllWindows, inDb, outDb);

        // A jump: the ramp went back to its start. The window before it may
        // straddle the jump, so it is dropped, and no direction until the
        // level moves again.
        if (m_hasPrev && std::abs (inDb - m_prevDb) > kJumpDb)
        {
            m_hasPending = false;
            m_dir = 0;
            m_extDb = inDb;
        }
        else
        {
            if (! m_hasPrev)                    m_extDb = inDb;
            else if (m_dir == 0)
            {
                if      (inDb > m_extDb + kTurnDb) { m_dir = +1; m_extDb = inDb; }
                else if (inDb < m_extDb - kTurnDb) { m_dir = -1; m_extDb = inDb; }
            }
            else if (m_dir > 0)
            {
                if (inDb > m_extDb)                  m_extDb = inDb;
                else if (inDb < m_extDb - kTurnDb) { m_dir = -1; m_extDb = inDb; }
            }
            else
            {
                if (inDb < m_extDb)                  m_extDb = inDb;
                else if (inDb > m_extDb + kTurnDb) { m_dir = +1; m_extDb = inDb; }
            }

            // This window held no jump after it: the one before counts.
            if (m_hasPending) store (m_pendingCurve, m_pendingIn, m_pendingOut);
            m_hasPending = m_dir != 0;
            m_pendingCurve = m_dir > 0 ? Rising : Falling;
            m_pendingIn = inDb;
            m_pendingOut = outDb;
        }
        m_prevDb = inDb;
        m_hasPrev = true;
    }

    void store (Curve c, double inDb, double outDb)
    {
        constexpr double kDecay = 0.9;
        if (inDb < kMinDb || inDb > 0.0) return;
        const int b = juce::jlimit (0, kBins - 1, (int) std::lround ((inDb - kMinDb) / kBinW));

        const juce::SpinLock::ScopedTryLockType sl (m_lock);
        if (! sl.isLocked()) return;
        auto& o = m_curves.outDb[c][(size_t) b];
        auto& v = m_curves.valid[c][(size_t) b];
        if (v) o = (float) (o * kDecay + outDb * (1.0 - kDecay));
        else { o = (float) outDb; v = true; }
    }

    int    m_win       = kWin48k;
    double m_sumSqPre  = 0.0;
    double m_sumSqPost = 0.0;
    int    m_winCount  = 0;

    // Direction of the input level: +1 up, -1 down, 0 not known yet.
    int    m_dir = 0;
    double m_extDb = 0.0, m_prevDb = 0.0;
    bool   m_hasPrev = false;
    // The last window, stored once the next shows no jump after it.
    bool   m_hasPending = false;
    Curve  m_pendingCurve = Rising;
    double m_pendingIn = 0.0, m_pendingOut = 0.0;

    std::atomic<bool>      m_restart { false };
    Curves                 m_curves;
    mutable juce::SpinLock m_lock;
};

} // namespace pns
