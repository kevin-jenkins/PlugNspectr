/*
  ==============================================================================
    PnsDriveFamily.h - the frequency response at several drive levels
    (kevin-jenkins/biltroy-bench-backlog#62): a saturator's or a dynamic
    EQ's tone as it changes with how hard it is driven, as a family of
    curves.

    Pre plays the exponential sweep (PnsSweepPlan.h) at each level in turn;
    every analysed capture (pns::SweepResult) is filed under the level it
    was played at, read from Pre's own capture (SweepResult::preLevelDb),
    not from what was asked for, so a capture that straddles a change of
    level, or one played at a level no longer listed, can't land under the
    wrong curve. Each curve is the linear response's magnitude in dB on the
    sweep's grid; a linear device gives the same curve at every level. A
    capture where Post isn't heard (a gate shut at a low level, a routing
    mistake: SweepStatus other than Read) is filed as that level heard
    nothing, with no point read, and the steps go on.

    The level is Pre's output: a trim or fader between Pre and the device
    shifts the real drive, and the labels don't follow it (as every
    measurement here is referenced to Pre).

    No threads of its own: the owner (SweepAnalyser) locks.
  ==============================================================================
*/
#pragma once

#include "PnsSweep.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pns
{
namespace drive
{
    constexpr int   kMinLevels  = 3;
    constexpr int   kMaxLevels  = 5;
    constexpr float kLowestDb   = -60.0f;   // dBFS, the sweep's peak
    constexpr float kHighestDb  = 0.0f;
    constexpr float kMinApartDb = 1.0f;     // closer levels would draw the same curve twice
    // A capture belongs to a level when Pre's peak is this close to it: the
    // sweep's peak reads within a few hundredths of a dB of what Pre played.
    constexpr double kMatchDb   = 0.5;
    // A point less than 10 dB over the noise the response holds is the
    // noise's, not the device's (as the Harmonics tab).
    constexpr double kClearOfFloor = 3.1623;
    // Where the floor couldn't be measured, a point is read when its gain is
    // at least this (-100 dB, as the THD sweep): a silent output isn't.
    constexpr double kMinGain = 1.0e-5;
    inline const std::vector<float>& defaultLevels()
    {
        static const std::vector<float> levels { -30.0f, -18.0f, -6.0f };
        return levels;
    }
}

struct DriveCurve
{
    float    levelDb = 0.0f;        // what it is played at (one of the levels set)
    bool     valid   = false;       // a capture at this level has been analysed
    bool     heard   = false;       // and Post was heard in it (else no point is read)
    uint32_t capture = 0;           // the sweep capture it is from
    std::vector<float>   gainDb;    // |linear response| in dB on freqHz
    std::vector<uint8_t> ok;        // clear of the noise the response holds there
};

struct DriveFamilyResult
{
    double sampleRate = 0.0;
    std::vector<double>     freqHz;   // the sweep's grid
    std::vector<DriveCurve> curves;   // one per level, quietest first
    int validCount() const
    {
        return (int) std::count_if (curves.begin(), curves.end(), [] (const DriveCurve& c) { return c.valid; });
    }
};

class DriveFamily
{
public:
    DriveFamily() { setLevels (drive::defaultLevels()); }

    // kMinLevels..kMaxLevels levels in dBFS, kLowestDb..kHighestDb, at least
    // kMinApartDb apart (any order: kept quietest first). False, and nothing
    // changed, for any other set. A new set forgets the curves.
    bool setLevels (std::vector<float> levels)
    {
        if ((int) levels.size() < drive::kMinLevels || (int) levels.size() > drive::kMaxLevels) return false;
        std::sort (levels.begin(), levels.end());
        for (size_t i = 0; i < levels.size(); ++i)
        {
            if (! std::isfinite (levels[i]) || levels[i] < drive::kLowestDb || levels[i] > drive::kHighestDb) return false;
            if (i > 0 && levels[i] - levels[i - 1] < drive::kMinApartDb) return false;
        }
        m_levels = std::move (levels);
        clear();
        return true;
    }
    const std::vector<float>& levels() const { return m_levels; }

    // The level Pre should play next: the one after the last filed, round
    // the list (the quietest first).
    float nextLevelDb() const { return m_levels[(size_t) m_next]; }

    // Files an analysed capture under the level it was played at; `heard`
    // false: Post held nothing of the sweep (its SweepStatus wasn't Read).
    // False (nothing filed) if it isn't a reading or matches no level.
    bool add (const SweepResult& r, bool heard)
    {
        if (! r.valid || r.freqHz.empty() || r.linear.size() != r.freqHz.size()) return false;
        int at = -1;
        for (int i = 0; i < (int) m_levels.size(); ++i)
            if (std::abs (r.preLevelDb - m_levels[(size_t) i]) <= drive::kMatchDb) at = i;
        if (at < 0) return false;
        // Another rate, grid or sweep length (its windows, so its low end and
        // its floor): the other curves can't be compared with it.
        if (r.plan.sampleRate != m_result.sampleRate || r.freqHz != m_result.freqHz
            || r.plan.cycleSamples != m_cycleSamples)
        {
            clearCurves();
            m_result.sampleRate = r.plan.sampleRate;
            m_result.freqHz = r.freqHz;
            m_cycleSamples = r.plan.cycleSamples;
        }
        auto& c = m_result.curves[(size_t) at];
        c.valid   = true;
        c.heard   = heard;
        c.capture = r.capture;
        c.gainDb.resize (r.freqHz.size());
        c.ok.resize (r.freqHz.size());
        for (size_t i = 0; i < r.freqHz.size(); ++i)
        {
            c.gainDb[i] = (float) SweepResult::db (r.linear[i]);
            const double floor = i < r.linearFloor.size() ? r.linearFloor[i] : 0.0;
            const double gain = std::abs (r.linear[i]);
            c.ok[i] = heard && gain >= drive::kMinGain && gain >= drive::kClearOfFloor * floor ? 1 : 0;   // NaN: no
        }
        m_next = (at + 1) % (int) m_levels.size();
        return true;
    }

    const DriveFamilyResult& result() const { return m_result; }

    void clear()
    {
        m_result = {};
        m_cycleSamples = 0;
        clearCurves();
        m_next = 0;
    }

private:
    void clearCurves()
    {
        m_result.curves.assign (m_levels.size(), {});
        for (size_t i = 0; i < m_levels.size(); ++i) m_result.curves[i].levelDb = m_levels[i];
    }

    std::vector<float> m_levels;
    DriveFamilyResult  m_result;
    int                m_cycleSamples = 0;   // the sweep the curves are from
    int                m_next = 0;
};
} // namespace pns
