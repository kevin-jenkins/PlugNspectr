/*
  ==============================================================================
    PnsEnvelopeFit.h
    How fast the plugin under test reacts to each of the step's level
    changes, from the averaged gain reduction against time
    (pns::EnvelopeEngine) and the step Pre plays (pns::StepShape).

    Two levels keep the readings the Attack/Release tab has always given:
      • the step up (attack): from the step to the first bin at 90% of the
        most gain reduction in that part;
      • the step down (release): from the step to the first bin back down to
        10% of the gain reduction at the step.
    Three levels time each step to 90% of the way from the gain reduction
    before it (the last bin of the part before) to where it settles (the
    last bin of its own part), up or down.

    A part runs over the bins that start in it, however long it is, so a
    release up to the part's length can be timed. Message thread; pure.
  ==============================================================================
*/

#pragma once
#include <array>
#include <cmath>
#include "PnsEnvelope.h"
#include "SharedMemoryBlock.h"

namespace pns
{

struct EnvelopeStep
{
    bool   up = false;    // the level steps up (attack) or down (release)
    double ms = -1.0;     // from the step to the reading; < 0: not reached in the part
};

struct EnvelopeFit
{
    int steps = 0;                         // one per part whose level differs from the one before
    std::array<EnvelopeStep, 3> step {};   // in the cycle's order
    int part[3] {};                        // the part each step starts
};

inline EnvelopeFit fitEnvelope (const EnvelopeEngine::Curve& c, const StepShape& s, double sampleRate)
{
    EnvelopeFit fit;
    if (c.bins <= 0 || c.period == 0 || sampleRate <= 0.0) return fit;
    const int    parts = s.segments();
    const double binMs = 1000.0 * c.period / (c.bins * sampleRate);

    // The first bin starting at or after `sample` into the cycle.
    auto binAt = [&] (double sample)
    {
        const double b = std::ceil (sample * c.bins / (double) c.period);
        return (int) std::fmin (std::fmax (b, 0.0), (double) c.bins);
    };
    int first[4];
    double at = 0.0;
    for (int p = 0; p < parts; ++p) { first[p] = binAt (at); at += s.seconds[p] * sampleRate; }
    first[parts] = c.bins;

    auto valid = [&] (int b) { return c.valid[(size_t) b]; };
    auto gr    = [&] (int b) { return (double) c.grDb[(size_t) b]; };
    auto last  = [&] (int p, double& g) {          // the last valid bin of part p
        for (int b = first[p + 1] - 1; b >= first[p]; --b) if (valid (b)) { g = gr (b); return true; }
        return false; };
    auto most  = [&] (int p, double& g) {          // the most gain reduction in part p
        bool any = false;
        for (int b = first[p]; b < first[p + 1]; ++b) if (valid (b)) { g = any ? std::fmax (g, gr (b)) : gr (b); any = true; }
        return any; };

    for (int p = 0; p < parts; ++p)
    {
        const int before = (p + parts - 1) % parts;
        if (s.levelDb[p] == s.levelDb[before]) continue;
        EnvelopeStep st;
        st.up = s.levelDb[p] > s.levelDb[before];

        if (parts == 2)
        {
            if (st.up)
            {
                double peak = 0.0;
                if (most (p, peak))
                    for (int b = first[p]; b < first[p + 1]; ++b)
                        if (valid (b) && gr (b) >= 0.9 * peak) { st.ms = (b - first[p]) * binMs; break; }
            }
            else
            {
                double startGr = 0.0;
                if (valid (first[p]))       startGr = gr (first[p]);
                else if (! most (before, startGr)) startGr = 0.0;
                for (int b = first[p]; b < first[p + 1]; ++b)
                    if (valid (b) && gr (b) <= 0.1 * startGr) { st.ms = (b - first[p]) * binMs; break; }
            }
        }
        else
        {
            double from = 0.0, to = 0.0;
            if (last (before, from) && last (p, to))
            {
                const double target = from + 0.9 * (to - from);
                for (int b = first[p]; b < first[p + 1]; ++b)
                    if (valid (b) && (to >= from ? gr (b) >= target : gr (b) <= target))
                        { st.ms = (b - first[p]) * binMs; break; }
            }
        }
        fit.part[fit.steps] = p;
        fit.step[(size_t) fit.steps++] = st;
    }
    return fit;
}

} // namespace pns
