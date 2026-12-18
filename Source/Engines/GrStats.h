/*
  ==============================================================================
    GrStats.h
    The Dynamics tab's readings of how much the plugin turns down: the 30 s
    average, "cut now", the peak hold, the 3 s lane, and the smoothed levels
    in and out.

    Fed once per tick that carried audio, with the gain reduction measured
    over it. Ticks with no audio are not fed: at large buffer sizes some
    ticks drain nothing, and counting them as no cut put a sawtooth in the
    history and the average.

    - Average: over the last kAverageSeconds of audio, each tick weighted
      by the audio it covers. Moments with no cut count as 0; silence counts
      towards the span but not the mean.
    - Auto-restart: when the cut changes for good (a plugin switched off or
      on, a big setting change), the average and the hold would take a
      minute to forget the old state. A fast average (about 0.5 s) that
      stays away from the slow one for kShiftHoldMs restarts the readings.
      The bar scales with the cut, so a compressor riding 6 dB that swings a
      few dB between phrases is not a change; and the average needs 2 s of
      audio first, so a warm-up never fires it. Timed by the caller's clock.
    - Lane and hold: one point per 1/kLaneRateHz s of audio holding the
      deepest cut in it, so the lane spans kLaneLen points of audio and the
      hold decays at the same rate at any buffer size. "Cut now" is the
      deepest point of the last half second. A point with nothing to
      measure (Pre silent, or away) keeps the last one for up to
      kGapHoldPoints: a gap between notes is not a release. Longer, it
      reads 0.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <array>
#include <cmath>

namespace scope
{

class GrStats
{
public:
    static constexpr int    kLaneLen = 90, kLaneRateHz = 30;   // 3 s of audio
    static constexpr int    kGapHoldPoints = kLaneRateHz / 2;  // half a second
    static constexpr int    kAvgLen = 4096;                    // 30 s down to about 7 ms blocks
    static constexpr double kAverageSeconds = 30.0;
    static constexpr double kFastSeconds = 0.5;
    static constexpr double kShiftHoldMs = 3000.0, kRestartNoteMs = 4000.0;
    static constexpr float  kMinShiftDb = 1.5f, kShiftShare = 0.4f;
    static constexpr float  kPeakDecay = 0.998f;    // per lane point: about 3 s
    static constexpr float  kLevelSmooth = 0.9f;    // per tick
    static constexpr float  kLaneFloorDb = -24.0f;
    static constexpr float  kSilentLevelDb = -90.0f;
    // The smoothed levels start at kSilentLevelDb: within a dB of it is no level yet.
    static constexpr float  kNoLevelDb = kSilentLevelDb + 1.0f;
    static bool noLevel (float db) noexcept { return db <= kNoLevelDb; }

    struct Tick
    {
        int    samples = 0;            // audio this tick covered
        double sampleRate = 0.0;
        bool   preValid = false;       // Pre is connected
        bool   audible = false;        // the cut was measured: playing, the delay known
        float  meanDb = 0.0f;          // the cut over the tick
        float  deepestDb = 0.0f;       // its deepest window (0 when not audible)
        float  preDb = kSilentLevelDb, postDb = kSilentLevelDb;   // RMS levels
    };

    struct Readings
    {
        float cutNow = 0.0f, average = 0.0f, peakHold = 0.0f;
        float preDb = kSilentLevelDb, postDb = kSilentLevelDb;
        std::array<float, kLaneLen> lane {};
        int lanePos = 0;   // the oldest point
    };

    const Readings& readings() const noexcept { return m_r; }
    Readings& readingsForTest() noexcept { return m_r; }
    double restartNoteEnd() const noexcept { return m_restartNoteEnd; }   // "readings restarted" shows until then

    void add (const Tick& t, double nowMs)
    {
        if (t.preValid)
        {
            const double heard = addToAverage (t);
            if (t.audible) watchForShift (t, heard, nowMs);
            else           m_shiftSinceMs = 0.0;   // a pause breaks the run; it must be sustained while playing
            m_r.preDb  = m_r.preDb  * kLevelSmooth + t.preDb  * (1.0f - kLevelSmooth);
            m_r.postDb = m_r.postDb * kLevelSmooth + t.postDb * (1.0f - kLevelSmooth);
        }
        addToLane (t);
    }

    // The cut readings only. The fast average is kept: it already reflects
    // the new state.
    void resetReadings()
    {
        m_r.cutNow   = 0.0f;
        m_r.average  = 0.0f;
        m_r.peakHold = 0.0f;
        m_avgBuf.fill (0.0f);
        m_avgDur.fill (0);
        m_avgPos  = 0;
        m_avgFill = 0;
        m_r.lane.fill (0.0f);
        m_r.lanePos = 0;
        m_laneClock   = 0;
        m_laneDeepest = 0.0f;
        m_laneHeard = false;
        m_laneUnheard = 0;
        m_laneLastPoint = 0.0f;
        m_shiftSinceMs = 0.0;
    }

    // Everything, the levels and the fast average too.
    void reset()
    {
        resetReadings();
        m_fastGr  = 0.0f;
        m_r.preDb = m_r.postDb = kSilentLevelDb;
    }

private:
    Readings m_r;
    std::array<float, kAvgLen> m_avgBuf {};
    std::array<int,   kAvgLen> m_avgDur {};   // samples each entry covers
    int    m_avgPos = 0, m_avgFill = 0;
    float  m_fastGr = 0.0f;
    double m_shiftSinceMs = 0.0;     // when the fast and slow averages began to disagree; 0 = agreeing
    double m_restartNoteEnd = 0.0;
    int    m_laneClock = 0;          // samples since the last lane point
    float  m_laneDeepest = 0.0f;     // deepest cut since the last lane point
    bool   m_laneHeard = false;      // something was measured since the last lane point
    int    m_laneUnheard = 0;        // lane points in a row with nothing measured
    float  m_laneLastPoint = 0.0f;   // the last lane point written

    // Returns the audio in the average that was heard (not silence), in samples.
    double addToAverage (const Tick& t)
    {
        m_avgBuf[(size_t) m_avgPos] = t.audible ? t.meanDb : 1.0f;   // silence: +1, skipped
        m_avgDur[(size_t) m_avgPos] = t.samples;
        m_avgPos  = (m_avgPos + 1) % kAvgLen;
        m_avgFill = juce::jmin (m_avgFill + 1, kAvgLen);

        const double span = kAverageSeconds * juce::jmax (1.0, t.sampleRate);
        double sum = 0.0, heard = 0.0, covered = 0.0;
        for (int k = 0; k < m_avgFill && covered < span; ++k)
        {
            const int    i = (m_avgPos - 1 - k + kAvgLen) % kAvgLen;
            const double d = (double) m_avgDur[(size_t) i];
            covered += d;
            if (m_avgBuf[(size_t) i] <= 0.0f) { sum += m_avgBuf[(size_t) i] * d; heard += d; }
        }
        m_r.average = heard > 0.0 ? (float) (sum / heard) : 0.0f;
        return heard;
    }

    void watchForShift (const Tick& t, double heard, double nowMs)
    {
        const double sr = t.sampleRate;
        const float  k  = (float) juce::jlimit (0.0, 1.0, (double) t.samples / (kFastSeconds * sr));
        m_fastGr += k * (t.meanDb - m_fastGr);
        const float bar = juce::jmax (kMinShiftDb, kShiftShare * std::abs (m_r.average));
        if (heard > 2.0 * sr && std::abs (m_fastGr - m_r.average) > bar)
        {
            if (m_shiftSinceMs == 0.0) m_shiftSinceMs = nowMs;
            else if (nowMs - m_shiftSinceMs > kShiftHoldMs)
            {
                resetReadings();
                m_restartNoteEnd = nowMs + kRestartNoteMs;
            }
        }
        else
            m_shiftSinceMs = 0.0;
    }

    void addToLane (const Tick& t)
    {
        m_laneDeepest = juce::jmin (m_laneDeepest, t.preValid ? t.deepestDb : 0.0f);
        m_laneHeard   = m_laneHeard || (t.preValid && t.audible);
        m_laneClock  += t.samples;
        const int perPoint = juce::jmax (1, (int) (juce::jmax (1.0, t.sampleRate) / kLaneRateHz));
        // One tick can cover several points (big host blocks); they all hold
        // this tick's measurement: it is the only one there is for them.
        float point = juce::jlimit (kLaneFloorDb, 0.0f, m_laneDeepest);
        if (const int due = m_laneClock / perPoint; due > 0)
        {
            if (m_laneHeard)                                     m_laneUnheard = 0;
            else if ((m_laneUnheard += due) <= kGapHoldPoints)   point = m_laneLastPoint;
            m_laneLastPoint = point;
        }
        bool emitted = false;
        while (m_laneClock >= perPoint)
        {
            m_laneClock -= perPoint;
            emitted = true;
            m_r.lane[(size_t) m_r.lanePos] = point;
            m_r.lanePos = (m_r.lanePos + 1) % kLaneLen;
            if (point < m_r.peakHold) m_r.peakHold = point;
            else                      m_r.peakHold = juce::jmin (0.0f, m_r.peakHold * kPeakDecay);
            float recent = 0.0f;
            for (int k = 1; k <= kLaneRateHz / 2; ++k)
                recent = juce::jmin (recent, m_r.lane[(size_t) ((m_r.lanePos - k + kLaneLen) % kLaneLen)]);
            m_r.cutNow = recent;
        }
        if (emitted) { m_laneDeepest = 0.0f; m_laneHeard = false; }
    }
};

} // namespace scope
