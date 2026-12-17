/*
  ==============================================================================
    PnsTransferFit.h
    What the Compression tab reads off its transfer curves (PnsTransfer.h),
    over the input range the ramp played:

      • the curve as up to three straight segments, fitted by least squares
        (#121): a floor below, a stretch tracking the input (slope 1, any
        offset, so make-up gain is not compression), and a compression
        segment above. Each segment costs squared error, so jitter can't buy
        one the curve doesn't have;
      • where compression starts (the knee): the input level, to the bin
        before it, where the curve falls 1 dB under the tracking line and
        stays there; the compression segment's ratio, or limiting (20:1 and
        over).
        With no tracking stretch, a compression segment that rises slower
        than its input compresses from where it starts;
      • below the tracking stretch, a floor: a gate (the output falls away
        from the line), an expander (falls away, steeper than it), or raised
        (above it: a noise floor, or upward compression). Parallel
        compression reads as a gentle ratio: the curve alone can't tell it
        from one;
      • where the curve on the ramp's way down (Falling) differs from the way
        up (Rising) by more than 1 dB. A gate or expander with two thresholds
        shows it, and so does a release slower than the ramp: the curves
        alone can't tell which.

    The curves are binned by RMS level; the ramp is set in peak dBFS, and a
    sine's RMS is 3 dB under its peak (fitRamp).

    Pure functions of the curves: no state, message thread or tests.
  ==============================================================================
*/

#pragma once
#include "PnsTransfer.h"
#include <algorithm>
#include <array>
#include <limits>
#include <cmath>

namespace pns
{

struct TransferFit
{
    bool  measured = false;     // enough of the curve to read (3 bins or more)
    float fromDb = 0.0f, toDb = 0.0f;   // the measured input range

    bool  compresses = false;   // a knee was found
    bool  fromStart  = false;   // ... at the ramp's start: it compresses already there
    float kneeDb   = 0.0f;
    bool  limiting = false;     // the output stops rising above the knee
    float ratio    = 1.0f;      // input dB per output dB above the knee

    // Below where the output tracks its input: nothing, a gate (the output
    // falls away) or a noise floor (it stops falling), up to floorToDb.
    enum class Floor { None, Gate, Expander, Raised };
    Floor floor = Floor::None;
    float floorToDb = 0.0f;

    bool  hysteresis = false;   // the way down differs from the way up (or the release lags)
    float hystFromDb = 0.0f, hystToDb = 0.0f;   // the input range where it does
    float hystMaxDb  = 0.0f;                    // the largest difference there
};

inline TransferFit fitTransfer (const TransferEngine::Curves& c, double rampStartDb = -60.0, double rampEndDb = 0.0)
{
    using E = TransferEngine;
    constexpr float kKneeDb = 1.0f;       // gain reduction that counts as compressing
    constexpr float kHystDb = 1.0f;       // a difference between the ways up and down that counts
    constexpr int   kHystBins = 3;        // ... over at least this many bins (1.5 dB of input)
    constexpr int    kMinSegBins = 3;     // a segment spans at least this many valid bins
    constexpr double kParamCostDb2 = 1.0; // squared error (dB^2) each parameter or breakpoint must save
    constexpr double kCompressSlope = 0.9;   // a compression segment rises slower than this (over 1.11:1)
    constexpr double kFloorDb = 1.0;      // a floor off the reference line by this, on average
    constexpr double kExpanderSlope = 1.05;   // a floor steeper than the input: an expander
    constexpr double kTrackSlopeLo = 0.9, kTrackSlopeHi = 1.1;   // a stretch measured this steep tracks
    constexpr double kRangeStepDb = 3.0;  // a step down to a floor this deep: a gate's range
    constexpr double kParallelStepDb = 1.0;   // ... or this deep, where the floor runs parallel to the line
    constexpr double kParallelSlope = 0.1;    // ... to within this slope
    constexpr double kLimitRatioSlope = 0.05;   // 20:1 and over reads as limiting
    constexpr int    kMaxRefits = 4;      // fits again above a floor, for a floor under it
    constexpr double kConvexSlope = 0.93; // a floor flatter than this (upward 1.07:1 and over), under a steeper curve
    constexpr int    kShortTrackBins = 6;   // a track shorter than 3 dB over a floor it continues is more of a knee
    constexpr double kNearUnitySlope = 0.85; // a raised floor this steep, under under 6 dB of track, is the knee's foot
    constexpr int    kLongTrackBins  = 12;

    auto binOf = [] (double db) { return (int) std::lround ((db - E::kMinDb) / E::kBinW); };
    auto inDb  = [] (int b) { return E::kMinDb + (float) b * E::kBinW; };
    const int lo = std::clamp (binOf (std::min (rampStartDb, rampEndDb)), 0, E::kBins - 1);
    const int hi = std::clamp (binOf (std::max (rampStartDb, rampEndDb)), 0, E::kBins - 1);

    TransferFit f;
    const auto& up = c.outDb[E::Rising];
    const auto& dn = c.outDb[E::Falling];
    int hFirst = -1, hLast = -1, hCount = 0;
    float hMax = 0.0f;
    for (int b = lo; b <= hi; ++b)
    {
        if (! c.valid[E::Rising][(size_t) b] || ! c.valid[E::Falling][(size_t) b]) continue;
        const float d = std::abs (up[(size_t) b] - dn[(size_t) b]);
        if (d <= kHystDb) continue;
        if (hFirst < 0) hFirst = b;
        hLast = b;
        ++hCount;
        hMax = std::max (hMax, d);
    }
    if (hCount >= kHystBins)
    {
        f.hysteresis = true;
        f.hystFromDb = inDb (hFirst);
        f.hystToDb   = inDb (hLast);
        f.hystMaxDb  = hMax;
    }

    const auto& out   = c.outDb[E::AllWindows];
    const auto& valid = c.valid[E::AllWindows];
    int first = -1, last = -1;
    for (int b = lo; b <= hi; ++b)
        if (valid[(size_t) b]) { if (first < 0) first = b; last = b; }
    if (first < 0 || last - first < 2) return f;

    f.measured = true;
    f.fromDb = inDb (first);
    f.toDb   = inDb (last);

    // The valid bins' prefix sums: x, y, x², xy, y², and r = y - x, r².
    std::array<double, E::kBins> xs {}, ys {};
    std::array<double, E::kBins + 1> Sx {}, Sy {}, Sxx {}, Sxy {}, Syy {}, Sr {}, Srr {};
    int n = 0;
    for (int b = first; b <= last; ++b)
    {
        if (! valid[(size_t) b]) continue;
        const double x = inDb (b), y = out[(size_t) b], r = y - x;
        xs[(size_t) n] = x; ys[(size_t) n] = y;
        Sx [(size_t) n + 1] = Sx [(size_t) n] + x;     Sy [(size_t) n + 1] = Sy [(size_t) n] + y;
        Sxx[(size_t) n + 1] = Sxx[(size_t) n] + x * x; Sxy[(size_t) n + 1] = Sxy[(size_t) n] + x * y;
        Syy[(size_t) n + 1] = Syy[(size_t) n] + y * y;
        Sr [(size_t) n + 1] = Sr [(size_t) n] + r;     Srr[(size_t) n + 1] = Srr[(size_t) n] + r * r;
        ++n;
    }
    auto sum = [] (const std::array<double, E::kBins + 1>& s, int i, int j) { return s[(size_t) j] - s[(size_t) i]; };
    struct Line { double a = 0.0, b = 1.0, sse = 0.0; };
    auto freeLine = [&] (int i, int j)   // y = a + b x over valid bins [i, j)
    {
        Line L;
        const double m = j - i, sx = sum (Sx, i, j), sy = sum (Sy, i, j);
        const double vx = sum (Sxx, i, j) - sx * sx / m, cxy = sum (Sxy, i, j) - sx * sy / m;
        const double vy = sum (Syy, i, j) - sy * sy / m;
        if (vx <= 1e-9) { L.b = 1.0; L.a = (sy - sx) / m; L.sse = std::max (0.0, vy); return L; }
        L.b = cxy / vx;
        L.a = (sy - L.b * sx) / m;
        L.sse = std::max (0.0, vy - L.b * cxy);
        return L;
    };
    auto unitLine = [&] (int i, int j)   // y = a + x
    {
        Line L;
        const double m = j - i, sr = sum (Sr, i, j);
        L.a = sr / m;
        L.sse = std::max (0.0, sum (Srr, i, j) - sr * sr / m);
        return L;
    };

    // Every split: floor [0, A), tracking [A, K), compression [K, n); a
    // segment is empty or at least kMinSegBins long, and a floor needs
    // something above it. A curved knee could otherwise buy a floor or a
    // tracking stretch that isn't there, so:
    //   - a stretch measured well off the input's slope, that a free slope
    //     fits better by a parameter's cost, is not tracking;
    //   - a floor is flatter than the curve just above it (a noise floor,
    //     upward compression, a closed gate), or steeper than the input (an
    //     expander), or a step down from the line (a gate's range: 3 dB, or
    //     1 dB running parallel to it). Anything else is more of the knee.
    // One fit of the three segments over the valid bins [i0, n): its
    // readings, and where its floor ends (i0 if it has none).
    struct Segments { TransferFit g; int floorEnd = 0; bool tracks = false; double edgeDb = 0.0;
                      double floorSlope = 0.0; int trackBins = 0; };
    auto segments = [&] (int i0, bool floors)
    {
        Segments out;
        out.floorEnd = i0;
        TransferFit& g = out.g;
        int bestA = i0, bestK = n;
        double bestCost = std::numeric_limits<double>::max();
        auto okLen = [&] (int len) { return len == 0 || len >= kMinSegBins; };
        for (int A = i0; A < n; ++A)
        {
            if (! okLen (A - i0) || (! floors && A > i0)) continue;
            const Line fl = A > i0 ? freeLine (i0, A) : Line {};
            const double c1 = A > i0 ? fl.sse + 3.0 * kParamCostDb2 : 0.0;   // a, b, its breakpoint
            for (int K = A; K <= n; ++K)
            {
                if (! okLen (K - A) || ! okLen (n - K)) continue;
                const bool t = K > A, k = K < n;
                if (! t && ! k) continue;
                double cost = c1;
                Line tl, cl, tFree;
                if (t)
                {
                    tl = unitLine (A, K);
                    // Over jitter a few bins track at any slope: a short track
                    // over a floor it simply continues (no gate's step, not an
                    // expander) is the bend of a wide knee, not a reference.
                    if (A > i0 && K - A < kShortTrackBins && fl.b <= kExpanderSlope
                        && (tl.a + xs[(size_t) A]) - (fl.a + fl.b * xs[(size_t) A]) < kRangeStepDb) continue;
                    tFree = freeLine (A, K);
                    if ((tFree.b < kTrackSlopeLo || tFree.b > kTrackSlopeHi) && tl.sse - tFree.sse > kParamCostDb2) continue;
                    cost += tl.sse + kParamCostDb2;
                }
                if (k)
                {
                    cl = freeLine (K, n);
                    cost += cl.sse + 2.0 * kParamCostDb2 + (t ? kParamCostDb2 : 0.0);
                }
                if (A > i0)
                {
                    const double x = xs[(size_t) A];
                    const Line& next = t ? tl : cl;
                    const double nextB = t ? 1.0 : cl.b;
                    const double step = (next.a + nextB * x) - (fl.a + fl.b * x);
                    const double above = t ? tFree.b : cl.b;   // the slope just above, as measured
                    const bool floorLike = fl.b < std::min (above, kConvexSlope) || fl.b > kExpanderSlope || step >= kRangeStepDb
                                        || (step >= kParallelStepDb && std::abs (fl.b - above) <= kParallelSlope);
                    if (! floorLike) continue;
                }
                if (cost < bestCost) { bestCost = cost; bestA = A; bestK = K; }
            }
        }
        int A = bestA, K = bestK;
        if (A == i0 && K > A && K < n)
        {
            // Tracking, then a step up to what follows: the lower stretch is a
            // gate's range, and what follows tracks (if parallel) or compresses.
            // A tracking line costs less than a floor, so the search can't see it.
            const Line tl = unitLine (A, K), cl = freeLine (K, n);
            const double x = xs[(size_t) K];
            if ((cl.a + cl.b * x) - (tl.a + x) >= kRangeStepDb)
            {
                A = K;
                if (cl.b >= kTrackSlopeLo && cl.b <= kTrackSlopeHi) K = n;
            }
        }
        const bool hasFloor = A > i0, hasTrack = K > A, hasComp = K < n;
        const double xLast = xs[(size_t) n - 1];
        const Line track = hasTrack ? unitLine (A, K) : Line {};
        const Line comp  = hasComp  ? freeLine (K, n) : Line {};

        if (hasComp)
        {
            double kneeX = 0.0;
            bool compresses = false;
            if (hasTrack)
            {
                // Gain change against the tracking line: past 1 dB at the top?
                const double grLast = (xLast + track.a) - (comp.a + comp.b * xLast);
                if (comp.b <= kCompressSlope && grLast > kKneeDb)
                {
                    // The bin before the curve's own reduction from the line
                    // passes 1 dB and stays past it (3 bins), so a soft knee
                    // reads where it acts, not where the lines meet.
                    kneeX = xs[(size_t) K];
                    // With no floor and a short track, a wide knee already bends
                    // inside it and pulls the line down: count from where the
                    // window starts instead, as far as it is higher.
                    double refA = track.a;
                    if (A == i0 && K - A < 2 * kLongTrackBins)
                    {
                        double start = 0.0;
                        for (int j = A; j < A + kMinSegBins; ++j) start += ys[(size_t) j] - xs[(size_t) j];
                        refA = std::max (refA, start / kMinSegBins);
                    }
                    for (int i = A; i + kMinSegBins <= n; ++i)
                    {
                        bool past = true;
                        for (int j = i; j < i + kMinSegBins; ++j)
                            past = past && (xs[(size_t) j] + refA) - ys[(size_t) j] > kKneeDb;
                        if (past) { kneeX = std::max (xs[(size_t) i] - E::kBinW, xs[(size_t) A]); break; }
                    }
                    compresses = true;
                }
            }
            else if (comp.b <= kCompressSlope)
            {
                kneeX = xs[(size_t) K];
                compresses = true;
                g.fromStart = ! hasFloor;
            }
            if (compresses)
            {
                g.compresses = true;
                g.kneeDb     = (float) kneeX;
                g.limiting   = comp.b <= kLimitRatioSlope;
                g.ratio      = g.limiting ? 0.0f : (float) (1.0 / comp.b);
            }
        }

        if (hasFloor)
        {
            // The curve under the reference line (the tracking stretch, or the
            // compression segment carried down), 3 bins at a time: anywhere
            // under it by 1 dB, a gate (an expander if steeper than the input);
            // else anywhere over it, raised. A gate closed onto the plugin's own
            // noise crosses the line, so its mean offset can be nothing.
            const Line floorLine = freeLine (i0, A);
            const Line& ref = hasTrack ? track : comp;
            const double refB = hasTrack ? 1.0 : comp.b;
            double lowest = 0.0, highest = 0.0;
            for (int i = i0; i + kMinSegBins <= A; ++i)
            {
                double d = 0.0;
                for (int j = i; j < i + kMinSegBins; ++j)
                    d += ys[(size_t) j] - (ref.a + refB * xs[(size_t) j]);
                d /= kMinSegBins;
                lowest = std::min (lowest, d);
                highest = std::max (highest, d);
            }
            if (lowest < -kFloorDb)
                g.floor = floorLine.b > kExpanderSlope ? TransferFit::Floor::Expander : TransferFit::Floor::Gate;
            else if (highest > kFloorDb)
                g.floor = TransferFit::Floor::Raised;
            if (g.floor != TransferFit::Floor::None)
                g.floorToDb = (float) xs[(size_t) A];
            const double xA = xs[(size_t) A];
            out.edgeDb = (ref.a + refB * xA) - (floorLine.a + floorLine.b * xA);   // the step up at the floor's end
            out.floorSlope = floorLine.b;
            out.trackBins  = K - A;
        }
        out.floorEnd = A;
        out.tracks = hasTrack;
        return out;
    };

    // A floor under a floor (a gate's range or an expander over the
    // plugin's noise, or over the engine's -140 dB clamp) is four pieces,
    // one more than a fit has. So fit again above each floor found, up to
    // kMaxRefits times, and read the gate or expander that turns up there.
    // A raised floor, or one named nothing, found that way is only the
    // noise's tail: go on past it, and stop at a fit with no floor.
    Segments s = segments (0, true);
    // A floor that departs from nothing is more of the curve, and so is a
    // raised one near the input's slope under a short track (a wide knee's
    // foot, bent by jitter): it mustn't move the line.
    const bool kneeFoot = s.g.floor == TransferFit::Floor::Raised && s.floorSlope >= kNearUnitySlope && s.trackBins < kLongTrackBins;
    if (s.floorEnd > 0 && (s.g.floor == TransferFit::Floor::None || kneeFoot))
        s = segments (0, false);
    Segments best = s;
    for (int pass = 0; pass < kMaxRefits; ++pass)
    {
        if (s.floorEnd <= 0 || n - s.floorEnd < kMinSegBins) break;
        const int from = s.floorEnd;
        s = segments (from, true);
        // A floor named nothing (the tail of the noise's skirt) is passed
        // over like a raised one: the gate can still be above it.
        // A gate or expander under a stretch that tracks, or with a gate's
        // edge (a step up of kRangeStepDb) into a compressor already acting:
        // measured against a compression line carried down, a plain tracking
        // stretch can look like one, but has no edge.
        if ((s.tracks || s.edgeDb >= kRangeStepDb) && (s.g.floor == TransferFit::Floor::Gate || s.g.floor == TransferFit::Floor::Expander)) best = s;
        if (s.floorEnd <= from) break;
    }
    f.compresses = best.g.compresses;
    f.fromStart  = best.g.fromStart;
    f.kneeDb     = best.g.kneeDb;
    f.limiting   = best.g.limiting;
    f.ratio      = best.g.ratio;
    f.floor      = best.g.floor;
    f.floorToDb  = best.g.floorToDb;

    return f;
}

// A sine's RMS under its peak (dB): the ramp's levels are peaks, the bins RMS.
inline constexpr double kSineRmsUnderPeakDb = 3.0103;

// The fit over the bins a ramp from startDb to endDb (peak dBFS) fills.
inline TransferFit fitRamp (const TransferEngine::Curves& c, double startDb, double endDb)
{
    return fitTransfer (c, startDb - kSineRmsUnderPeakDb, endDb - kSineRmsUnderPeakDb);
}

} // namespace pns
