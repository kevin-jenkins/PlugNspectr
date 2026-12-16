/*
  ==============================================================================
    PnsEnvelopeFit.h
    How fast the plugin under test reacts to each of the step's level
    changes, from the averaged gain reduction against time
    (pns::EnvelopeEngine) and the step Pre plays (pns::StepShape).

    Parts at the same level as the one before are one part (a long quiet
    stretch made of two). Each level change is timed from the step to where
    the gain reduction has gone 90% of the way from where it had settled
    before the step to where it settles in its own part: for today's two
    levels, attack to 90% of the reduction and release back to 10% of it,
    as the Attack/Release tab has always read them. The time is interpolated
    between bins, and a bin's time is its windows' middle.

    Where it settles is where it is at the end of the part, so a reading
    needs the part to be at least twice as long: a later one is not reached
    (the part is too short for it, and the plugin may still be moving). A
    curve that moves less than kMinReactionDb has no reaction to time.

    Message thread; pure.
  ==============================================================================
*/

#pragma once
#include <array>
#include <cmath>
#include "PnsEnvelope.h"
#include "PnsStepShape.h"

namespace pns
{

struct EnvelopeStep
{
    bool   up = false;    // the level steps up (attack) or down (release)
    double ms = -1.0;     // from the step to the reading; < 0: not reached in its part
};

struct EnvelopeFit
{
    bool reacted = false;                  // the gain reduction moved at all
    int  steps = 0;                        // one per level change, in the cycle's order
    std::array<EnvelopeStep, 3> step {};
    std::array<int, 3> part {};            // the shape's part each step starts
};

inline constexpr double kMinReactionDb = 0.5;

inline EnvelopeFit fitEnvelope (const EnvelopeEngine::Curve& c, const StepShape& s, double sampleRate)
{
    EnvelopeFit fit;
    if (c.bins <= 0 || c.period == 0 || sampleRate <= 0.0) return fit;
    const double binMs = 1000.0 * c.period / (c.bins * sampleRate);
    const double winMs = 1000.0 * EnvelopeEngine::kWin / sampleRate;
    auto valid = [&] (int b) { return c.valid[(size_t) b]; };
    auto gr    = [&] (int b) { return (double) c.grDb[(size_t) b]; };
    // A bin's time into the cycle: the middle of the windows ending in it.
    auto timeMs = [&] (int b) { return (b + 0.5) * binMs - 0.5 * winMs; };

    double lo = 1.0e9, hi = -1.0e9;
    for (int b = 0; b < c.bins; ++b) if (valid (b)) { lo = std::fmin (lo, gr (b)); hi = std::fmax (hi, gr (b)); }
    fit.reacted = hi - lo >= kMinReactionDb;
    if (! fit.reacted) return fit;

    // The parts, equal neighbours merged, around the cycle too: they start
    // at the first part whose level differs from the one before it, and the
    // last may run on past the cycle's end into its start.
    const int shapeParts = s.segments();
    double partStart[3] {}, at = 0.0;
    for (int p = 0; p < shapeParts; ++p) { partStart[p] = at; at += s.seconds[p] * 1000.0; }
    int r = -1;
    for (int p = 0; p < shapeParts && r < 0; ++p)
        if (s.levelDb[p] != s.levelDb[(p + shapeParts - 1) % shapeParts]) r = p;
    if (r < 0) return fit;                            // one level: nothing to time
    double startMs[4] {}, levelOf[3] {};
    int    partOf[3] {};
    int    n = 0;
    double t = partStart[r];
    for (int j = 0; j < shapeParts; ++j)
    {
        const int p = (r + j) % shapeParts;
        if (n == 0 || s.levelDb[p] != levelOf[n - 1]) { startMs[n] = t; levelOf[n] = s.levelDb[p]; partOf[n] = p; ++n; }
        t += s.seconds[p] * 1000.0;
    }
    startMs[n] = t;

    // Bins count on past the cycle's end (k % bins) for a part that wraps.
    auto validK = [&] (int k) { return valid (k % c.bins); };
    auto grK    = [&] (int k) { return gr (k % c.bins); };
    // The first bin whose time is at or past `ms`.
    auto firstBin = [&] (double ms) { return juce::jmax (0, (int) std::ceil ((ms + 0.5 * winMs) / binMs - 0.5)); };
    auto lastValid = [&] (int i, double& g) {
        for (int k = firstBin (startMs[i + 1]) - 1; k >= firstBin (startMs[i]); --k) if (validK (k)) { g = grK (k); return k; }
        return -1; };

    for (int i = 0; i < n; ++i)
    {
        const int before = (i + n - 1) % n;
        EnvelopeStep st;
        st.up = levelOf[i] > levelOf[before];
        double from = 0.0, to = 0.0;
        const int lastBefore = lastValid (before, from), last = lastValid (i, to);
        const int first = firstBin (startMs[i]), end = firstBin (startMs[i + 1]);
        if (lastBefore >= 0 && last >= 0 && std::abs (to - from) >= kMinReactionDb)
        {
            const double target = from + 0.9 * (to - from);
            const bool rises = to > from;
            auto past = [&] (double g) { return rises ? g >= target : g <= target; };
            int prev = -1;
            for (int k = first; k < end; ++k)
            {
                if (! validK (k)) continue;
                if (past (grK (k)))
                {
                    double tk = timeMs (k);
                    if (prev >= 0)   // between the last bin short of it and this one
                        tk = timeMs (prev) + (timeMs (k) - timeMs (prev)) * (grK (prev) - target) / (grK (prev) - grK (k));
                    st.ms = std::fmax (0.0, tk - startMs[i]);
                    if (st.ms > 0.5 * (startMs[i + 1] - startMs[i])) st.ms = -1.0;
                    break;
                }
                prev = k;
            }
        }
        fit.part[(size_t) fit.steps] = partOf[i];
        fit.step[(size_t) fit.steps++] = st;
    }
    return fit;
}

} // namespace pns
