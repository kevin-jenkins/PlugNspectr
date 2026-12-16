/*
  ==============================================================================
    PnsSweepDistortion.h - distortion against frequency from one exponential
    sweep (kevin-jenkins/biltroy-bench-backlog#61): THD and each of H2..H5,
    as a percentage of the fundamental at the output, from 20 Hz to a quarter
    of the sample rate.

    A plain function of a pns::SweepResult (PnsSweep.h): no JUCE, no state.
    At each point of the sweep's grid, for a tone at f:
    - Hn % = 100 |Hn| / |H1|, where Hn is the n-th harmonic's response and H1
      the linear one (both against the input tone), so the input level
      cancels and the ratio is the one the Harmonics tab reads from a
      single tone;
    - THD % = the root sum of squares of H2..H5.

    A harmonic above the top of what the sweep reads (n f past
    sweep::harmonicTopHz: next to Nyquist, where Pre plays nothing) is taken
    as absent; it is out of THD and not drawn. The grid itself stops at
    20 kHz, so above 80 kHz rates the curves do too. One the sweep can't resolve
    at the bottom (its window too short, SweepResult::harmonicOk) is
    unknown, so THD there is not given either. Above about fs/10 the top
    harmonics drop out one by one; each point says which harmonics its THD
    covers (thdTop), so a reader can say "THD (H2-H3)".

    Where the fundamental at the output is below kMinGain of the input
    (Post silent, or the device muting), nothing is read; a sweep with no
    point read is no result at all.

    Each response holds noise (SweepResult's floors, PnsSweepFloor.h). A
    harmonic less than 10 dB over its floor reads "<fl" and leaves THD
    alone, as on the Harmonics tab; where none is clear of it, THD is
    "<fl" too. A point whose fundamental isn't clear of its floor isn't
    read; a capture where most aren't is Post not hearing Pre's sweep (a
    routing mistake, a send, a generator), reported as that and not as a
    number (backlog #86).
  ==============================================================================
*/
#pragma once

#include "PnsSweep.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace pns
{
namespace sweepdist
{
    constexpr int    kMaxHarmonic = 5;                  // THD over H2..H5 (#61)
    constexpr int    kNumHarmonics = kMaxHarmonic - 1;
    constexpr double kLoHz = sweep::kGridLoHz;          // 20 Hz
    constexpr double kTopFraction = 0.25;               // up to fs/4
    constexpr double kMinGain = 1.0e-5;                 // -100 dB: below it the output has no fundamental to read

    inline double hiHz (double sampleRate) { return kTopFraction * sampleRate; }
}

// What one capture gave: a reading, or why there is none.
enum class SweepStatus : int
{
    None = 0,          // nothing analysed yet
    Read,              // a result
    PreSilent,         // nothing to divide by (Pre played nothing)
    NoFundamental,     // Post silent, or the device muting: nothing at the output
    NotHearingPre      // Post holds mostly noise: it isn't hearing Pre's sweep (routing)
};

struct SweepDistortion
{
    bool     valid = false;
    SweepStatus status = SweepStatus::None;
    uint32_t capture = 0;                   // the sweep capture it is from
    double   sampleRate = 0.0;
    std::vector<double> freqHz;             // the sweep's grid, up to fs/4
    std::vector<float>  thdPct;             // over the harmonics clear of the floor
    std::vector<uint8_t> thdOk;             // THD known there (thdFl too: known to be under the floor)
    std::vector<uint8_t> thdFl;             // no harmonic clear of the floor: THD reads "<fl"
    std::vector<float>  thdFloorPct;        // the THD noise alone would read there (0: not measured)
    std::vector<uint8_t> thdTop;            // the highest harmonic in THD there (5: all of H2..H5)
    std::array<std::vector<float>,   sweepdist::kNumHarmonics> harmonicPct;   // H2 .. H5
    std::array<std::vector<uint8_t>, sweepdist::kNumHarmonics> harmonicOk;    // read, clear of the floor
    std::array<std::vector<uint8_t>, sweepdist::kNumHarmonics> harmonicFl;    // under the floor: "<fl"

    int size() const { return (int) freqHz.size(); }
    float pct (int n, int i) const { return harmonicPct[(size_t) (n - 2)][(size_t) i]; }
    bool  ok  (int n, int i) const { return harmonicOk [(size_t) (n - 2)][(size_t) i] != 0; }
    bool  fl  (int n, int i) const { return harmonicFl [(size_t) (n - 2)][(size_t) i] != 0; }
};

namespace sweepdist
{
    // A reading less than this far over the noise it holds (10 dB, as the
    // Harmonics tab) is the noise's, not the device's.
    constexpr double kClearOfFloor = 3.1623;
    // A capture where fewer than this share of points have a fundamental
    // clear of the floor: Post isn't hearing Pre's sweep. Noise alone
    // clears 10 dB at almost no point; most filters pass far more of the
    // range than this (an octave is 13% of 20 Hz to 12 kHz). One that
    // passes less (a brickwall sub feed, a third-octave band) reads as not
    // hearing Pre: the sweep can't tell it from noise.
    constexpr double kHeardShare = 0.1;

    inline double floorOf (const std::vector<double>& v, int i) { return i < (int) v.size() ? v[(size_t) i] : 0.0; }

    // One harmonic at a point: absent (false), or its % and floor % read
    // into d; `unknown` set where the sweep can't resolve it.
    struct Totals { double sum = 0.0, floorSum = 0.0; int clear = 0, highest = 0; bool unknown = false; };
    inline void harmonic (const SweepResult& r, int n, int i, double h1, double top, SweepDistortion& d, Totals& t)
    {
        if (n * r.freqHz[(size_t) i] > top) return;          // absent: past the sweep
        t.highest = n;
        const double pct = 100.0 * std::abs (r.harmonic[(size_t) (n - 2)][(size_t) i]) / h1;
        if (! r.harmonicOk (n, i) || ! std::isfinite (pct)) { t.unknown = true; return; }
        const double floorPct = 100.0 * floorOf (r.harmonicFloor[(size_t) (n - 2)], i) / h1;
        t.floorSum += floorPct * floorPct;
        d.harmonicPct[(size_t) (n - 2)].back() = (float) pct;
        if (pct < kClearOfFloor * floorPct) { d.harmonicFl[(size_t) (n - 2)].back() = 1; return; }
        d.harmonicOk[(size_t) (n - 2)].back() = 1;
        t.sum += pct * pct;
        ++t.clear;
    }

    // One grid point: each harmonic's % (or absent / unknown / under the
    // floor) and THD. False if its fundamental isn't clear of the floor.
    inline bool point (const SweepResult& r, int i, double top, SweepDistortion& d)
    {
        const double h1 = std::abs (r.linear[(size_t) i]);
        const bool heard = h1 >= kMinGain && h1 >= kClearOfFloor * floorOf (r.linearFloor, i);   // NaN: no
        Totals t;
        if (heard)
            for (int n = 2; n <= kMaxHarmonic; ++n)
                harmonic (r, n, i, h1, top, d, t);
        const bool known = heard && ! t.unknown && 2.0 * r.freqHz[(size_t) i] <= top;   // nothing past H2's top
        d.thdPct     .push_back (known ? (float) std::sqrt (t.sum) : 0.0f);
        d.thdOk      .push_back (known ? 1 : 0);
        d.thdFl      .push_back (known && t.clear == 0 ? 1 : 0);
        d.thdFloorPct.push_back (known ? (float) std::sqrt (t.floorSum) : 0.0f);
        d.thdTop     .push_back ((uint8_t) (known ? t.highest : 0));
        return heard;
    }

    inline void addPoint (SweepDistortion& d, double f)
    {
        d.freqHz.push_back (f);
        for (int k = 0; k < kNumHarmonics; ++k)
        {
            d.harmonicPct[(size_t) k].push_back (0.0f);
            d.harmonicOk [(size_t) k].push_back (0);
            d.harmonicFl [(size_t) k].push_back (0);
        }
    }

    // Why a result was or wasn't read, from how many points heard a
    // fundamental clear of the floor, and how many had one at all.
    inline SweepStatus statusOf (const SweepDistortion& d, int heard, int withFundamental)
    {
        if (d.size() == 0) return SweepStatus::NoFundamental;
        if (heard < kHeardShare * d.size())
            return withFundamental == 0 ? SweepStatus::NoFundamental : SweepStatus::NotHearingPre;
        const bool any = std::any_of (d.thdOk.begin(), d.thdOk.end(), [] (uint8_t k) { return k != 0; });
        return any ? SweepStatus::Read : SweepStatus::NoFundamental;
    }
}

// Distortion against frequency from one analysed sweep.
inline SweepDistortion distortionFrom (const SweepResult& r)
{
    SweepDistortion d;
    if (! r.valid) { d.status = SweepStatus::PreSilent; return d; }
    d.capture    = r.capture;
    d.sampleRate = r.plan.sampleRate;
    const double hi  = sweepdist::hiHz (r.plan.sampleRate);
    const double top = sweep::harmonicTopHz (r.plan);
    int heard = 0, withFundamental = 0;
    for (int i = 0; i < (int) r.freqHz.size(); ++i)
    {
        if (r.freqHz[(size_t) i] > hi) break;
        sweepdist::addPoint (d, r.freqHz[(size_t) i]);
        heard += sweepdist::point (r, i, top, d) ? 1 : 0;
        withFundamental += std::abs (r.linear[(size_t) i]) >= sweepdist::kMinGain ? 1 : 0;   // NaN: no
    }
    d.status = sweepdist::statusOf (d, heard, withFundamental);
    d.valid  = d.status == SweepStatus::Read;
    return d;
}
} // namespace pns
