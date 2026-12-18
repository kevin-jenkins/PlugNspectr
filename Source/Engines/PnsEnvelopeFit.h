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

namespace envelopefit
{
    // The curve's bins in time. Bins count on past the cycle's end (k % bins)
    // for a part that wraps.
    struct Bins
    {
        const EnvelopeEngine::Curve& c;
        double binMs = 0.0, winMs = 0.0;

        Bins (const EnvelopeEngine::Curve& curve, double sampleRate)
            : c (curve),
              binMs (1000.0 * curve.period / (curve.bins * sampleRate)),
              winMs (1000.0 * juce::jmax (1, curve.win) / sampleRate) {}

        bool   validK (int k) const { return c.valid[(size_t) (k % c.bins)]; }
        double grK (int k) const    { return (double) c.grDb[(size_t) (k % c.bins)]; }
        // A bin's time into the cycle: the middle of the windows ending in it.
        double timeMs (int b) const { return (b + 0.5) * binMs - 0.5 * winMs; }
        // The first bin whose time is at or past `ms`, and the bins whose
        // windows all end by `ms` (bin k's windows end in [k, k+1) bins).
        int firstBin (double ms) const  { return juce::jmax (0, (int) std::ceil ((ms + 0.5 * winMs) / binMs - 0.5)); }
        int endBefore (double ms) const { return juce::jmax (0, (int) std::floor (ms / binMs + 1.0e-9)); }
    };

    // The step's parts, equal neighbours merged, around the cycle too: they
    // start at the first part whose level differs from the one before it,
    // and the last may run on past the cycle's end into its start. n = 0:
    // one level, nothing to time.
    struct Parts
    {
        double startMs[4] {}, levelOf[3] {};
        int    partOf[3] {};
        int    n = 0;
        int  before (int i) const { return (i + n - 1) % n; }
        bool up (int i) const     { return levelOf[i] > levelOf[before (i)]; }
    };

    inline Parts mergedParts (const StepShape& s)
    {
        Parts m;
        const int shapeParts = s.segments();
        double partStart[3] {}, at = 0.0;
        for (int p = 0; p < shapeParts; ++p) { partStart[p] = at; at += s.seconds[p] * 1000.0; }
        int r = -1;
        for (int p = 0; p < shapeParts && r < 0; ++p)
            if (s.levelDb[p] != s.levelDb[(p + shapeParts - 1) % shapeParts]) r = p;
        if (r < 0) return m;
        double t = partStart[r];
        for (int j = 0; j < shapeParts; ++j)
        {
            const int p = (r + j) % shapeParts;
            if (m.n == 0 || s.levelDb[p] != m.levelOf[m.n - 1])
            {
                m.startMs[m.n] = t; m.levelOf[m.n] = s.levelDb[p]; m.partOf[m.n] = p; ++m.n;
            }
            t += s.seconds[p] * 1000.0;
        }
        m.startMs[m.n] = t;
        return m;
    }

    // The gain reduction in the bins whose windows lie wholly in one part
    // (not across a step, where any phase shift reads as a level change).
    struct CleanSpan { double lo = 1.0e9, hi = -1.0e9, sum = 0.0; int count = 0; };

    inline CleanSpan cleanSpan (const Bins& b, const Parts& m)
    {
        CleanSpan sp;
        for (int i = 0; i < m.n; ++i)
            for (int k = (int) std::ceil ((m.startMs[i] + b.winMs) / b.binMs); k < b.endBefore (m.startMs[i + 1]); ++k)
                if (b.validK (k))
                {
                    sp.lo = std::fmin (sp.lo, b.grK (k)); sp.hi = std::fmax (sp.hi, b.grK (k));
                    sp.sum += b.grK (k); ++sp.count;
                }
        return sp;
    }

    inline void addStep (EnvelopeFit& fit, const Parts& m, int i, const EnvelopeStep& st)
    {
        fit.part[(size_t) fit.steps] = m.partOf[i];
        fit.step[(size_t) fit.steps++] = st;
    }

    // No reaction: held if it sat at kMinReactionDb or more all through,
    // each step then read as Held.
    inline void readHeld (const Parts& m, const CleanSpan& sp, EnvelopeFit& fit)
    {
        fit.heldDb = sp.count > 0 ? sp.sum / sp.count : 0.0;
        fit.held   = std::abs (fit.heldDb) >= kMinReactionDb;
        if (! fit.held) return;
        for (int i = 0; i < m.n; ++i)
        {
            EnvelopeStep st;
            st.up = m.up (i);
            st.reading = EnvelopeStep::Held;
            addStep (fit, m, i, st);
        }
    }

    // Where part i settles, from its last 30%: three stretches' means, and
    // where they head if still closing in at a steady rate. False: still moving.
    inline bool settles (const Bins& b, const Parts& m, int i, double& at)
    {
        const int k0 = b.firstBin (m.startMs[i]), k1 = b.endBefore (m.startMs[i + 1]);
        const int len = (k1 - k0) * 3 / 10 / 3;          // a stretch
        if (len < 1) return false;
        double mean[3];
        for (int j = 0; j < 3; ++j)
        {
            double s1 = 0.0; int nv = 0;
            for (int k = k1 - (3 - j) * len; k < k1 - (2 - j) * len; ++k) if (b.validK (k)) { s1 += b.grK (k); ++nv; }
            if (nv == 0) return false;
            mean[j] = s1 / nv;
        }
        const double d1 = mean[1] - mean[0], d2 = mean[2] - mean[1];
        if (std::abs (d2) <= 0.02) { at = mean[2]; return true; }                         // settled
        const double q = d2 / d1;
        if (d1 * d2 > 0.0 && q < 0.8) { at = mean[2] + d2 * q / (1.0 - q); return true; }  // closing in
        return false;
    }

    // Where the curve is at the end of part j (its last valid bin).
    inline bool atStep (const Bins& b, const Parts& m, int j, double& g)
    {
        for (int k = b.endBefore (m.startMs[j + 1]) - 1; k >= b.firstBin (m.startMs[j]); --k)
            if (b.validK (k)) { g = b.grK (k); return true; }
        return false;
    }

    // The time from part i's step to where the curve passes 90% of the way
    // from `from` to `to`, interpolated between bins; TooShort if it doesn't
    // get there in the part.
    inline void timeTo90 (const Bins& b, const Parts& m, int i, double from, double to, EnvelopeStep& st)
    {
        st.reading = EnvelopeStep::TooShort;                  // unless the curve gets there
        const double target = from + 0.9 * (to - from);
        const bool rises = to > from;
        auto past = [&] (double g) { return rises ? g >= target : g <= target; };
        const int first = b.firstBin (m.startMs[i]), end = b.firstBin (m.startMs[i + 1]);
        int prev = -1;
        for (int k = first; k < end; ++k)
        {
            if (! b.validK (k)) continue;
            if (past (b.grK (k)))
            {
                double tk = b.timeMs (k);
                if (prev >= 0)   // between the last bin short of it and this one
                    tk = b.timeMs (prev) + (b.timeMs (k) - b.timeMs (prev)) * (b.grK (prev) - target) / (b.grK (prev) - b.grK (k));
                st.ms = std::fmax (0.0, tk - m.startMs[i]);
                st.reading = EnvelopeStep::Timed;
                return;
            }
            prev = k;
        }
    }

    // Part i's level change: from where the part before settled (or, for a
    // part still on its way, such as a release too long for it, where the
    // curve is at the step) to where part i settles.
    inline EnvelopeStep timeStep (const Bins& b, const Parts& m, int i)
    {
        EnvelopeStep st;
        st.up = m.up (i);
        const int before = m.before (i);
        double from = 0.0, to = 0.0;
        const bool known = (settles (b, m, before, from) || atStep (b, m, before, from)) && settles (b, m, i, to);
        if (! known) st.reading = EnvelopeStep::TooShort;
        else if (std::abs (to - from) >= kMinReactionDb) timeTo90 (b, m, i, from, to, st);
        return st;
    }
} // namespace envelopefit

inline EnvelopeFit fitEnvelope (const EnvelopeEngine::Curve& c, const StepShape& s, double sampleRate)
{
    namespace ef = envelopefit;
    EnvelopeFit fit;
    if (c.bins <= 0 || c.period == 0 || sampleRate <= 0.0) return fit;
    const ef::Bins bins (c, sampleRate);
    const ef::Parts parts = ef::mergedParts (s);
    if (parts.n == 0) return fit;                            // one level: nothing to time

    // A reaction: the clean bins span at least kMinReactionDb.
    const auto span = ef::cleanSpan (bins, parts);
    fit.reacted = span.hi - span.lo >= kMinReactionDb;
    if (! fit.reacted) { ef::readHeld (parts, span, fit); return fit; }

    for (int i = 0; i < parts.n; ++i)
        ef::addStep (fit, parts, i, ef::timeStep (bins, parts, i));
    return fit;
}

} // namespace pns
