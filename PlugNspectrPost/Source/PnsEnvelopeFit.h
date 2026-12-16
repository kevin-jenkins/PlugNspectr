/*
  ==============================================================================
    PnsEnvelopeFit.h
    How fast the plugin under test reacts to each of the step's level
    changes, from the averaged gain reduction against time
    (pns::EnvelopeEngine) and the step Pre plays (pns::StepShape).

    Parts at the same level as the one before are one part (a long quiet
    stretch made of two). Each level change is timed from the step to where
    the gain reduction has gone 90% of the way from where it settled in the
    part before to where it settles in its own: for today's two levels,
    attack to 90% of the reduction and release back to 10% of it, as the
    Attack/Release tab has always read them. The time is interpolated
    between bins, and a bin's time is its windows' middle.

    Where a part settles is read from its last 30% (only windows wholly in
    it): three stretches' means, and where they head if they are still
    closing in at a steady rate (an exponential's end). A part still moving
    faster than that, or one whose reading the curve doesn't reach in it,
    is too short: about once its 90% time passes 0.75 of the part (where
    noise can tip it either way). A curve that
    moves less than kMinReactionDb has no reaction to time, unless it holds
    at least that much gain reduction all through (held: a release or hold
    longer than the cycle, or a plain gain); a change that moves less is no
    change.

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
    // Held: the curve never moved, but sat at EnvelopeFit::heldDb all
    // through (a release or hold longer than the cycle, or a plain gain: a
    // negative heldDb is the output louder).
    enum Reading { Timed, TooShort, NoChange, Held };
    bool    up = false;        // the level steps up (attack) or down (release)
    Reading reading = NoChange;
    double  ms = -1.0;         // from the step to the reading (Timed only)
};

struct EnvelopeFit
{
    bool reacted = false;                  // the gain reduction moved at all
    bool held    = false;                  // it didn't, but sat at heldDb all through
    double heldDb = 0.0;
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
    const double winMs = 1000.0 * juce::jmax (1, c.win) / sampleRate;
    auto valid = [&] (int b) { return c.valid[(size_t) b]; };
    auto gr    = [&] (int b) { return (double) c.grDb[(size_t) b]; };
    // A bin's time into the cycle: the middle of the windows ending in it.
    auto timeMs = [&] (int b) { return (b + 0.5) * binMs - 0.5 * winMs; };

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
    // The first bin whose time is at or past `ms`, and the bins whose
    // windows all end by `ms` (bin k's windows end in [k, k+1) bins).
    auto firstBin = [&] (double ms) { return juce::jmax (0, (int) std::ceil ((ms + 0.5 * winMs) / binMs - 0.5)); };
    auto endBefore = [&] (double ms) { return juce::jmax (0, (int) std::floor (ms / binMs + 1.0e-9)); };

    // A reaction: the bins whose windows lie wholly in one part (not across
    // a step, where any phase shift reads as a level change) span at least
    // kMinReactionDb.
    double lo = 1.0e9, hi = -1.0e9, sum = 0.0;
    int    nClean = 0;
    for (int i = 0; i < n; ++i)
        for (int k = (int) std::ceil ((startMs[i] + winMs) / binMs); k < endBefore (startMs[i + 1]); ++k)
            if (validK (k)) { lo = std::fmin (lo, grK (k)); hi = std::fmax (hi, grK (k)); sum += grK (k); ++nClean; }
    fit.reacted = hi - lo >= kMinReactionDb;
    if (! fit.reacted)
    {
        fit.heldDb = nClean > 0 ? sum / nClean : 0.0;
        fit.held   = std::abs (fit.heldDb) >= kMinReactionDb;
        if (fit.held)
            for (int i = 0; i < n; ++i)
            {
                EnvelopeStep st;
                st.up = levelOf[i] > levelOf[(i + n - 1) % n];
                st.reading = EnvelopeStep::Held;
                fit.part[(size_t) fit.steps] = partOf[i];
                fit.step[(size_t) fit.steps++] = st;
            }
        return fit;
    }

    // Where part i settles, from its last 30%; false: still moving.
    auto settles = [&] (int i, double& at) {
        const int k0 = firstBin (startMs[i]), k1 = endBefore (startMs[i + 1]);
        const int len = (k1 - k0) * 3 / 10 / 3;          // a stretch
        if (len < 1) return false;
        double m[3];
        for (int j = 0; j < 3; ++j)
        {
            double s1 = 0.0; int nv = 0;
            for (int k = k1 - (3 - j) * len; k < k1 - (2 - j) * len; ++k) if (validK (k)) { s1 += grK (k); ++nv; }
            if (nv == 0) return false;
            m[j] = s1 / nv;
        }
        const double d1 = m[1] - m[0], d2 = m[2] - m[1];
        if (std::abs (d2) <= 0.02) { at = m[2]; return true; }                         // settled
        const double q = d2 / d1;
        if (d1 * d2 > 0.0 && q < 0.8) { at = m[2] + d2 * q / (1.0 - q); return true; }  // closing in
        return false; };

    for (int i = 0; i < n; ++i)
    {
        const int before = (i + n - 1) % n;
        EnvelopeStep st;
        st.up = levelOf[i] > levelOf[before];
        double from = 0.0, to = 0.0;
        // An attack from a part still on its way (a release too long for it)
        // starts from where the curve is at the step.
        auto atStep = [&] (int j, double& g) {
            for (int k = endBefore (startMs[j + 1]) - 1; k >= firstBin (startMs[j]); --k) if (validK (k)) { g = grK (k); return true; }
            return false; };
        const bool known = (settles (before, from) || atStep (before, from)) && settles (i, to);
        const int first = firstBin (startMs[i]), end = firstBin (startMs[i + 1]);
        if (! known) st.reading = EnvelopeStep::TooShort;
        else if (std::abs (to - from) >= kMinReactionDb)
        {
            st.reading = EnvelopeStep::TooShort;                  // unless the curve gets there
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
                    st.reading = EnvelopeStep::Timed;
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
