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

struct SweepDistortion
{
    bool     valid = false;
    uint32_t capture = 0;                   // the sweep capture it is from
    double   sampleRate = 0.0;
    std::vector<double> freqHz;             // the sweep's grid, up to fs/4
    std::vector<float>  thdPct;
    std::vector<uint8_t> thdOk;
    std::vector<uint8_t> thdTop;            // the highest harmonic in THD there (5: all of H2..H5)
    std::array<std::vector<float>,   sweepdist::kNumHarmonics> harmonicPct;   // H2 .. H5
    std::array<std::vector<uint8_t>, sweepdist::kNumHarmonics> harmonicOk;

    int size() const { return (int) freqHz.size(); }
    float pct (int n, int i) const { return harmonicPct[(size_t) (n - 2)][(size_t) i]; }
    bool  ok  (int n, int i) const { return harmonicOk [(size_t) (n - 2)][(size_t) i] != 0; }
};

namespace sweepdist
{
    // One grid point: each harmonic's % (or absent / unknown) and THD.
    inline void point (const SweepResult& r, int i, double top, SweepDistortion& d)
    {
        const double f  = r.freqHz[(size_t) i];
        const double h1 = std::abs (r.linear[(size_t) i]);
        if (! (h1 >= kMinGain && std::isfinite (h1)))       // no fundamental: nothing to divide by
        {
            d.thdPct.push_back (0.0f);
            d.thdOk .push_back (0);
            d.thdTop.push_back (0);
            return;
        }
        bool known = true;
        int  highest = 0;
        double sum = 0.0;
        for (int n = 2; n <= kMaxHarmonic; ++n)
        {
            if (n * f > top) continue;                      // absent: past the sweep
            highest = n;
            if (! r.harmonicOk (n, i)) { known = false; continue; }
            const double pct = 100.0 * std::abs (r.harmonic[(size_t) (n - 2)][(size_t) i]) / h1;
            if (! std::isfinite (pct)) { known = false; continue; }
            d.harmonicPct[(size_t) (n - 2)].back() = (float) pct;
            d.harmonicOk [(size_t) (n - 2)].back() = 1;
            sum += pct * pct;
        }
        known = known && 2.0 * f <= top;                    // nothing to read past H2's top
        d.thdPct.push_back (known ? (float) std::sqrt (sum) : 0.0f);
        d.thdOk .push_back (known ? 1 : 0);
        d.thdTop.push_back ((uint8_t) (known ? highest : 0));
    }
}

// Distortion against frequency from one analysed sweep.
inline SweepDistortion distortionFrom (const SweepResult& r)
{
    SweepDistortion d;
    if (! r.valid) return d;
    d.capture    = r.capture;
    d.sampleRate = r.plan.sampleRate;
    const double hi  = sweepdist::hiHz (r.plan.sampleRate);
    const double top = sweep::harmonicTopHz (r.plan);
    for (int i = 0; i < (int) r.freqHz.size(); ++i)
    {
        if (r.freqHz[(size_t) i] > hi) break;
        d.freqHz.push_back (r.freqHz[(size_t) i]);
        for (int k = 0; k < sweepdist::kNumHarmonics; ++k)
        {
            d.harmonicPct[(size_t) k].push_back (0.0f);
            d.harmonicOk [(size_t) k].push_back (0);
        }
        sweepdist::point (r, i, top, d);
    }
    d.valid = std::any_of (d.thdOk.begin(), d.thdOk.end(), [] (uint8_t k) { return k != 0; });
    return d;
}
} // namespace pns
