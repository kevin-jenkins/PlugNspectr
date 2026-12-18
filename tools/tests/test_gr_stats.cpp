// The Dynamics tab's cut readings: the 30 s average weighted by
// audio, the lane and peak hold on audio time, "cut now", the smoothed
// levels, and the auto-restart on its own clock.

#include "doctest.h"
#include "helpers.h"
#include "Engines/GrStats.h"

#include <cmath>

using G = scope::GrStats;

namespace
{
constexpr int    kPoint = (int) scopetest::kSR / G::kLaneRateHz;   // samples per lane point

G::Tick tick (float cutDb, int samples = kPoint, bool audible = true)
{
    G::Tick t;
    t.samples = samples;
    t.sampleRate = scopetest::kSR;
    t.preValid = true;
    t.audible = audible;
    t.meanDb = cutDb;
    t.deepestDb = audible ? cutDb : 0.0f;
    t.preDb = -12.0f;
    t.postDb = -12.0f + cutDb;
    return t;
}
} // namespace

TEST_CASE ("gr stats: the average is weighted by the audio each tick covers, silence left out")
{
    G g;
    g.add (tick (-6.0f, 3 * kPoint), 0.0);
    g.add (tick (-2.0f, kPoint), 0.0);
    CHECK (g.readings().average == doctest::Approx ((-6.0 * 3 - 2.0) / 4.0));
    g.add (tick (0.0f, 10 * kPoint, false), 0.0);   // silence: not in the mean
    CHECK (g.readings().average == doctest::Approx ((-6.0 * 3 - 2.0) / 4.0));
    g.add (tick (0.0f, 4 * kPoint), 0.0);           // playing with no cut counts as 0
    CHECK (g.readings().average == doctest::Approx ((-6.0 * 3 - 2.0) / 8.0));
}

TEST_CASE ("gr stats: the average reaches back kAverageSeconds of audio and no further")
{
    G g;
    const int second = (int) scopetest::kSR;
    g.add (tick (-10.0f, second), 0.0);
    for (int i = 0; i < (int) G::kAverageSeconds; ++i) g.add (tick (-1.0f, second), 0.0);
    CHECK (g.readings().average == doctest::Approx (-1.0f));
}

TEST_CASE ("gr stats: one lane point per 1/kLaneRateHz s of audio, holding the deepest cut")
{
    G g;
    g.add (tick (-3.0f, kPoint / 2), 0.0);
    CHECK (g.readings().lanePos == 0);                 // half a point: nothing yet
    g.add (tick (-1.0f, kPoint / 2), 0.0);
    CHECK (g.readings().lanePos == 1);
    CHECK (g.readings().lane[0] == -3.0f);             // the deepest of the two
    g.add (tick (-2.0f, 3 * kPoint), 0.0);             // a big block: three points, all its cut
    CHECK (g.readings().lanePos == 4);
    CHECK (g.readings().lane[3] == -2.0f);
}

TEST_CASE ("gr stats: the lane stops at kLaneFloorDb, and Pre missing for long draws no cut")
{
    G g;
    g.add (tick (-40.0f), 0.0);
    CHECK (g.readings().lane[0] == G::kLaneFloorDb);
    auto t = tick (-6.0f, (G::kGapHoldPoints + 1) * kPoint);
    t.preValid = false;
    g.add (t, 0.0);
    CHECK (g.readings().lanePos == G::kGapHoldPoints + 2);
    CHECK (g.readings().lane[(size_t) G::kGapHoldPoints + 1] == 0.0f);
}

TEST_CASE ("gr stats: a gap with nothing to measure keeps the last point for kGapHoldPoints, then reads 0")
{
    G g;
    g.add (tick (-5.0f), 0.0);
    for (int i = 1; i <= G::kGapHoldPoints; ++i)
    {
        g.add (tick (0.0f, kPoint, false), 0.0);   // silent Pre: not measured
        CHECK (g.readings().lane[(size_t) i] == -5.0f);
    }
    g.add (tick (0.0f, kPoint, false), 0.0);
    CHECK (g.readings().lane[(size_t) G::kGapHoldPoints + 1] == 0.0f);
    CHECK (g.readings().cutNow == -5.0f);   // still in the last half second
}

TEST_CASE ("gr stats: Pre away is nothing measured, even on a tick marked audible")
{
    G g;
    g.add (tick (-5.0f), 0.0);
    auto away = tick (-6.0f);
    away.preValid = false;
    g.add (away, 0.0);
    CHECK (g.readings().lane[1] == -5.0f);
}

TEST_CASE ("gr stats: a measured point starts the gap's count over")
{
    G g;
    g.add (tick (-5.0f), 0.0);
    for (int i = 0; i < G::kGapHoldPoints; ++i) g.add (tick (0.0f, kPoint, false), 0.0);
    g.add (tick (-3.0f), 0.0);
    for (int i = 0; i < G::kGapHoldPoints; ++i) g.add (tick (0.0f, kPoint, false), 0.0);
    CHECK (g.readings().lane[(size_t) (2 * G::kGapHoldPoints + 1)] == -3.0f);
}

TEST_CASE ("gr stats: restarting the readings forgets the held point")
{
    G g;
    g.add (tick (-5.0f), 0.0);
    g.resetReadings();
    g.add (tick (0.0f, kPoint, false), 0.0);
    CHECK (g.readings().lane[0] == 0.0f);
}

TEST_CASE ("gr stats: the peak hold takes the deepest point and decays kPeakDecay a point")
{
    G g;
    g.add (tick (-8.0f), 0.0);
    CHECK (g.readings().peakHold == -8.0f);
    g.add (tick (-1.0f), 0.0);
    CHECK (g.readings().peakHold == doctest::Approx (-8.0f * G::kPeakDecay));
}

TEST_CASE ("gr stats: cut now is the deepest point of the last half second, and falls back to 0")
{
    G g;
    g.add (tick (-5.0f), 0.0);
    CHECK (g.readings().cutNow == -5.0f);
    for (int i = 0; i < G::kLaneRateHz / 2 - 1; ++i) g.add (tick (0.0f), 0.0);
    CHECK (g.readings().cutNow == -5.0f);
    g.add (tick (0.0f), 0.0);
    CHECK (g.readings().cutNow == 0.0f);
}

TEST_CASE ("gr stats: the levels in and out are smoothed kLevelSmooth a tick, only while Pre is connected")
{
    G g;
    g.add (tick (-6.0f), 0.0);
    CHECK (g.readings().preDb == doctest::Approx (-90.0f * G::kLevelSmooth - 12.0f * (1.0f - G::kLevelSmooth)));
    const float pre = g.readings().preDb;
    auto t = tick (-6.0f);
    t.preValid = false;
    g.add (t, 0.0);
    CHECK (g.readings().preDb == pre);
}

TEST_CASE ("gr stats: a lasting change of cut restarts the readings after kShiftHoldMs")
{
    G g;
    // 3 s at -2 dB: an average with history.
    for (int i = 0; i < 3 * G::kLaneRateHz; ++i) g.add (tick (-2.0f), 0.0);
    REQUIRE (g.readings().average == doctest::Approx (-2.0f));
    // Then -10 dB. The fast average leaves the slow one within half a second;
    // the readings restart once that has lasted kShiftHoldMs.
    double now = 1000.0;
    bool restarted = false;
    for (int i = 0; i < 10 * G::kLaneRateHz && ! restarted; ++i)
    {
        now += 1000.0 / G::kLaneRateHz;
        g.add (tick (-10.0f), now);
        restarted = g.restartNoteEnd() > 0.0;
    }
    REQUIRE (restarted);
    CHECK (g.restartNoteEnd() == doctest::Approx (now + G::kRestartNoteMs));
    CHECK (g.readings().average == 0.0f);   // forgotten; the next tick starts it again
    // The lane and the hold start again from the tick that restarted them.
    CHECK (g.readings().lanePos == 1);
    CHECK (g.readings().lane[1] == 0.0f);
    CHECK (g.readings().peakHold == -10.0f);
}

TEST_CASE ("gr stats: a swing within the bar, or a pause, is not a change")
{
    G g;
    for (int i = 0; i < 25 * G::kLaneRateHz; ++i) g.add (tick (-6.0f), 0.0);
    // A 6 dB average: the bar is kShiftShare of it, about 2.4 dB. Swinging
    // 2.2 dB either way, 4.5 s each way, stays past kMinShiftDb for longer
    // than kShiftHoldMs but inside the bar: no restart.
    double now = 0.0;
    for (int i = 0; i < 18 * G::kLaneRateHz; ++i)
    {
        now += 1000.0 / G::kLaneRateHz;
        g.add (tick (i % 270 < 135 ? -8.2f : -3.8f), now);
    }
    CHECK (g.restartNoteEnd() == 0.0);
    // Away for 2.9 s, a pause, away for 2.9 s: never kShiftHoldMs in a row.
    for (int rep = 0; rep < 2; ++rep)
    {
        for (int i = 0; i < 87; ++i) { now += 1000.0 / G::kLaneRateHz; g.add (tick (-20.0f), now); }
        now += 100.0;
        g.add (tick (0.0f, kPoint, false), now);
    }
    CHECK (g.restartNoteEnd() == 0.0);
}

TEST_CASE ("gr stats: no restart before 2 s of audio in the average")
{
    // 1 s with no cut, then 5 s of ticks at -20 dB carrying 0.9 s of audio
    // between them. The fast average is soon far past the bar and stays
    // there for over kShiftHoldMs, but the average has heard only 1.9 s.
    G g;
    double now = 0.0;
    g.add (tick (0.0f, (int) scopetest::kSR), now);
    constexpr int kTicks = 5 * G::kLaneRateHz;
    for (int i = 0; i < kTicks; ++i)
    {
        now += 1000.0 / G::kLaneRateHz;
        g.add (tick (-20.0f, (int) (0.9 * scopetest::kSR) / kTicks), now);
    }
    CHECK (g.restartNoteEnd() == 0.0);
    // The same after 3 s with no cut, past the 2 s from the start: it restarts.
    G heard;
    now = 0.0;
    heard.add (tick (0.0f, (int) (3.0 * scopetest::kSR)), now);
    for (int i = 0; i < kTicks; ++i)
    {
        now += 1000.0 / G::kLaneRateHz;
        heard.add (tick (-20.0f, (int) (0.9 * scopetest::kSR) / kTicks), now);
    }
    CHECK (heard.restartNoteEnd() > 0.0);
}

TEST_CASE ("gr stats: resetReadings keeps the levels; reset forgets them too")
{
    G g;
    g.add (tick (-6.0f), 0.0);
    const float pre = g.readings().preDb;
    g.resetReadings();
    CHECK (g.readings().average == 0.0f);
    CHECK (g.readings().cutNow == 0.0f);
    CHECK (g.readings().lanePos == 0);
    CHECK (g.readings().lane[0] == 0.0f);
    CHECK (g.readings().preDb == pre);
    g.reset();
    CHECK (g.readings().preDb == G::kSilentLevelDb);
    CHECK (g.readings().postDb == G::kSilentLevelDb);
}
