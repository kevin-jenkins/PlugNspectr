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

namespace transferfit
{
    using E = TransferEngine;
    inline constexpr float  kKneeDb = 1.0f;       // gain reduction that counts as compressing
    inline constexpr float  kHystDb = 1.0f;       // a difference between the ways up and down that counts
    inline constexpr int    kHystBins = 3;        // ... over at least this many bins (1.5 dB of input)
    inline constexpr int    kMinSegBins = 3;      // a segment spans at least this many valid bins
    inline constexpr double kParamCostDb2 = 1.0;  // squared error (dB^2) each parameter or breakpoint must save
    inline constexpr double kCompressSlope = 0.9; // a compression segment rises slower than this (over 1.11:1)
    inline constexpr double kFloorDb = 1.0;       // a floor off the reference line by this, on average
    inline constexpr double kExpanderSlope = 1.05;   // a floor steeper than the input: an expander
    inline constexpr double kTrackSlopeLo = 0.9, kTrackSlopeHi = 1.1;   // a stretch measured this steep tracks
    inline constexpr double kRangeStepDb = 3.0;   // a step down to a floor this deep: a gate's range
    inline constexpr double kParallelStepDb = 1.0;   // ... or this deep, where the floor runs parallel to the line
    inline constexpr double kParallelSlope = 0.1;    // ... to within this slope
    inline constexpr double kLimitRatioSlope = 0.05; // 20:1 and over reads as limiting
    inline constexpr int    kMaxRefits = 4;       // fits again above a floor, for a floor under it
    inline constexpr double kConvexSlope = 0.93;  // a floor flatter than this (upward 1.07:1 and over), under a steeper curve
    inline constexpr int    kShortTrackBins = 6;  // a track shorter than 3 dB over a floor it continues is more of a knee
    inline constexpr double kNearUnitySlope = 0.85;  // a raised floor this steep, under under 6 dB of track, is the knee's foot
    inline constexpr int    kLongTrackBins  = 12;

    inline int   binOf (double db) { return (int) std::lround ((db - E::kMinDb) / E::kBinW); }
    inline float inDb (int b)      { return E::kMinDb + (float) b * E::kBinW; }

    // Where the ways up and down differ by more than kHystDb, over kHystBins
    // bins or more, within [lo, hi].
    inline void readHysteresis (const E::Curves& c, int lo, int hi, TransferFit& f)
    {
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
        if (hCount < kHystBins) return;
        f.hysteresis = true;
        f.hystFromDb = inDb (hFirst);
        f.hystToDb   = inDb (hLast);
        f.hystMaxDb  = hMax;
    }

    struct Line { double a = 0.0, b = 1.0, sse = 0.0; };

    // The valid bins of the curve, in order, with their prefix sums (x, y,
    // x², xy, y², and r = y - x, r²), so any run's line fits in O(1).
    struct Points
    {
        using Sums = std::array<double, E::kBins + 1>;
        std::array<double, E::kBins> xs {}, ys {};
        Sums Sx {}, Sy {}, Sxx {}, Sxy {}, Syy {}, Sr {}, Srr {};
        int n = 0;

        static double sum (const Sums& s, int i, int j) { return s[(size_t) j] - s[(size_t) i]; }

        void add (double x, double y)
        {
            const double r = y - x;
            const auto k = (size_t) n;
            xs[k] = x; ys[k] = y;
            Sx [k + 1] = Sx [k] + x;     Sy [k + 1] = Sy [k] + y;
            Sxx[k + 1] = Sxx[k] + x * x; Sxy[k + 1] = Sxy[k] + x * y;
            Syy[k + 1] = Syy[k] + y * y;
            Sr [k + 1] = Sr [k] + r;     Srr[k + 1] = Srr[k] + r * r;
            ++n;
        }

        // y = a + b x over the valid bins [i, j), by least squares.
        Line freeLine (int i, int j) const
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
        }

        // y = a + x over [i, j): a stretch that tracks its input.
        Line unitLine (int i, int j) const
        {
            Line L;
            const double m = j - i, sr = sum (Sr, i, j);
            L.a = sr / m;
            L.sse = std::max (0.0, sum (Srr, i, j) - sr * sr / m);
            return L;
        }
    };

    inline Points pointsOf (const E::Curves& c, int first, int last)
    {
        const auto& out   = c.outDb[E::AllWindows];
        const auto& valid = c.valid[E::AllWindows];
        Points p;
        for (int b = first; b <= last; ++b)
            if (valid[(size_t) b]) p.add (inDb (b), out[(size_t) b]);
        return p;
    }

    // One fit of the three segments over the valid bins [i0, n): its
    // readings, and where its floor ends (i0 if it has none).
    struct Segments
    {
        TransferFit g;
        int    floorEnd = 0;
        bool   tracks = false;
        double edgeDb = 0.0;      // the step up at the floor's end
        double floorSlope = 0.0;
        int    trackBins = 0;
    };

    // A split's breakpoints: floor [i0, A), tracking [A, K), compression [K, n).
    struct Split { int A = 0, K = 0; };

    // The cost of the tracking and compression segments of a split whose
    // floor (if any) costs c1, or a negative cost if the split can't be one.
    // Over jitter a few bins track at any slope, and a curved knee could buy
    // a floor or a tracking stretch that isn't there, so:
    //   - a short track over a floor it simply continues (no gate's step, not
    //     an expander) is the bend of a wide knee, not a reference;
    //   - a stretch measured well off the input's slope, that a free slope
    //     fits better by a parameter's cost, is not tracking;
    //   - a floor is flatter than the curve just above it (a noise floor,
    //     upward compression, a closed gate), or steeper than the input (an
    //     expander), or a step down from the line (a gate's range: 3 dB, or
    //     1 dB running parallel to it). Anything else is more of the knee.
    inline double splitCost (const Points& p, int i0, int A, int K, const Line& fl, double c1)
    {
        const int n = p.n;
        const bool t = K > A, k = K < n;
        double cost = c1;
        Line tl, cl, tFree;
        if (t)
        {
            tl = p.unitLine (A, K);
            if (A > i0 && K - A < kShortTrackBins && fl.b <= kExpanderSlope
                && (tl.a + p.xs[(size_t) A]) - (fl.a + fl.b * p.xs[(size_t) A]) < kRangeStepDb) return -1.0;
            tFree = p.freeLine (A, K);
            if ((tFree.b < kTrackSlopeLo || tFree.b > kTrackSlopeHi) && tl.sse - tFree.sse > kParamCostDb2) return -1.0;
            cost += tl.sse + kParamCostDb2;
        }
        if (k)
        {
            cl = p.freeLine (K, n);
            cost += cl.sse + 2.0 * kParamCostDb2 + (t ? kParamCostDb2 : 0.0);
        }
        if (A > i0)
        {
            const double x = p.xs[(size_t) A];
            const Line& next = t ? tl : cl;
            const double nextB = t ? 1.0 : cl.b;
            const double step = (next.a + nextB * x) - (fl.a + fl.b * x);
            const double above = t ? tFree.b : cl.b;   // the slope just above, as measured
            const bool floorLike = fl.b < std::min (above, kConvexSlope) || fl.b > kExpanderSlope || step >= kRangeStepDb
                                || (step >= kParallelStepDb && std::abs (fl.b - above) <= kParallelSlope);
            if (! floorLike) return -1.0;
        }
        return cost;
    }

    // Every split, the cheapest: a segment is empty or at least kMinSegBins
    // long, and a floor needs something above it. Each segment costs its
    // squared error and kParamCostDb2 a parameter, so jitter can't buy one.
    inline Split cheapestSplit (const Points& p, int i0, bool floors)
    {
        const int n = p.n;
        Split best { i0, n };
        double bestCost = std::numeric_limits<double>::max();
        auto okLen = [] (int len) { return len == 0 || len >= kMinSegBins; };
        for (int A = i0; A < n; ++A)
        {
            if (! okLen (A - i0) || (! floors && A > i0)) continue;
            const Line fl = A > i0 ? p.freeLine (i0, A) : Line {};
            const double c1 = A > i0 ? fl.sse + 3.0 * kParamCostDb2 : 0.0;   // a, b, its breakpoint
            for (int K = A; K <= n; ++K)
            {
                if (! okLen (K - A) || ! okLen (n - K)) continue;
                if (K == A && K == n) continue;
                const double cost = splitCost (p, i0, A, K, fl, c1);
                if (cost >= 0.0 && cost < bestCost) { bestCost = cost; best = { A, K }; }
            }
        }
        return best;
    }

    // Tracking, then a step up to what follows: the lower stretch is a gate's
    // range, and what follows tracks (if parallel) or compresses. A tracking
    // line costs less than a floor, so the search can't see it.
    inline Split withGateRange (const Points& p, int i0, Split s)
    {
        if (! (s.A == i0 && s.K > s.A && s.K < p.n)) return s;
        const Line tl = p.unitLine (s.A, s.K), cl = p.freeLine (s.K, p.n);
        const double x = p.xs[(size_t) s.K];
        if ((cl.a + cl.b * x) - (tl.a + x) >= kRangeStepDb)
        {
            s.A = s.K;
            if (cl.b >= kTrackSlopeLo && cl.b <= kTrackSlopeHi) s.K = p.n;
        }
        return s;
    }

    // The bin before the curve's own reduction from the tracking line passes
    // kKneeDb and stays past it (kMinSegBins bins), so a soft knee reads where
    // it acts, not where the lines meet.
    inline double softKneeDb (const Points& p, int i0, Split s, const Line& track)
    {
        double kneeX = p.xs[(size_t) s.K];
        // With no floor and a short track, a wide knee already bends inside it
        // and pulls the line down: count from where the window starts instead,
        // as far as it is higher.
        double refA = track.a;
        if (s.A == i0 && s.K - s.A < 2 * kLongTrackBins)
        {
            double start = 0.0;
            for (int j = s.A; j < s.A + kMinSegBins; ++j) start += p.ys[(size_t) j] - p.xs[(size_t) j];
            refA = std::max (refA, start / kMinSegBins);
        }
        for (int i = s.A; i + kMinSegBins <= p.n; ++i)
        {
            bool past = true;
            for (int j = i; j < i + kMinSegBins; ++j)
                past = past && (p.xs[(size_t) j] + refA) - p.ys[(size_t) j] > kKneeDb;
            if (past) { kneeX = std::max (p.xs[(size_t) i] - E::kBinW, p.xs[(size_t) s.A]); break; }
        }
        return kneeX;
    }

    // The compression segment [K, n): where it starts compressing, and its ratio.
    inline void readCompression (const Points& p, int i0, Split s, const Line& track, const Line& comp, TransferFit& g)
    {
        const bool hasFloor = s.A > i0, hasTrack = s.K > s.A;
        const double xLast = p.xs[(size_t) p.n - 1];
        double kneeX = 0.0;
        bool compresses = false;
        if (hasTrack)
        {
            // Gain change against the tracking line: past 1 dB at the top?
            const double grLast = (xLast + track.a) - (comp.a + comp.b * xLast);
            if (comp.b <= kCompressSlope && grLast > kKneeDb)
            {
                kneeX = softKneeDb (p, i0, s, track);
                compresses = true;
            }
        }
        else if (comp.b <= kCompressSlope)
        {
            kneeX = p.xs[(size_t) s.K];
            compresses = true;
            g.fromStart = ! hasFloor;
        }
        if (! compresses) return;
        g.compresses = true;
        g.kneeDb     = (float) kneeX;
        g.limiting   = comp.b <= kLimitRatioSlope;
        g.ratio      = g.limiting ? 0.0f : (float) (1.0 / comp.b);
    }

    // The floor [i0, A) against the reference line (the tracking stretch, or
    // the compression segment carried down), kMinSegBins bins at a time:
    // anywhere under it by kFloorDb, a gate (an expander if steeper than the
    // input); else anywhere over it, raised. A gate closed onto the plugin's
    // own noise crosses the line, so its mean offset can be nothing.
    inline void readFloor (const Points& p, int i0, Split s, const Line& track, const Line& comp, Segments& out)
    {
        const bool hasTrack = s.K > s.A;
        const Line floorLine = p.freeLine (i0, s.A);
        const Line& ref = hasTrack ? track : comp;
        const double refB = hasTrack ? 1.0 : comp.b;
        double lowest = 0.0, highest = 0.0;
        for (int i = i0; i + kMinSegBins <= s.A; ++i)
        {
            double d = 0.0;
            for (int j = i; j < i + kMinSegBins; ++j)
                d += p.ys[(size_t) j] - (ref.a + refB * p.xs[(size_t) j]);
            d /= kMinSegBins;
            lowest = std::min (lowest, d);
            highest = std::max (highest, d);
        }
        auto& g = out.g;
        if (lowest < -kFloorDb)
            g.floor = floorLine.b > kExpanderSlope ? TransferFit::Floor::Expander : TransferFit::Floor::Gate;
        else if (highest > kFloorDb)
            g.floor = TransferFit::Floor::Raised;
        if (g.floor != TransferFit::Floor::None)
            g.floorToDb = (float) p.xs[(size_t) s.A];
        const double xA = p.xs[(size_t) s.A];
        out.edgeDb = (ref.a + refB * xA) - (floorLine.a + floorLine.b * xA);
        out.floorSlope = floorLine.b;
        out.trackBins  = s.K - s.A;
    }

    // One three-segment fit over [i0, n), floors allowed or not.
    inline Segments segments (const Points& p, int i0, bool floors)
    {
        const Split s = withGateRange (p, i0, cheapestSplit (p, i0, floors));
        const bool hasFloor = s.A > i0, hasTrack = s.K > s.A, hasComp = s.K < p.n;
        const Line track = hasTrack ? p.unitLine (s.A, s.K) : Line {};
        const Line comp  = hasComp  ? p.freeLine (s.K, p.n) : Line {};
        Segments out;
        if (hasComp)  readCompression (p, i0, s, track, comp, out.g);
        if (hasFloor) readFloor (p, i0, s, track, comp, out);
        out.floorEnd = s.A;
        out.tracks = hasTrack;
        return out;
    }

    // A floor under a floor (a gate's range or an expander over the plugin's
    // noise, or over the engine's -140 dB clamp) is four pieces, one more
    // than a fit has. So fit again above each floor found, up to kMaxRefits
    // times, and read the gate or expander that turns up there. A raised
    // floor, or one named nothing, found that way is only the noise's tail:
    // go on past it, and stop at a fit with no floor.
    inline Segments bestSegments (const Points& p)
    {
        Segments s = segments (p, 0, true);
        // A floor that departs from nothing is more of the curve, and so is a
        // raised one near the input's slope under a short track (a wide knee's
        // foot, bent by jitter): it mustn't move the line.
        const bool kneeFoot = s.g.floor == TransferFit::Floor::Raised && s.floorSlope >= kNearUnitySlope && s.trackBins < kLongTrackBins;
        if (s.floorEnd > 0 && (s.g.floor == TransferFit::Floor::None || kneeFoot))
            s = segments (p, 0, false);
        Segments best = s;
        for (int pass = 0; pass < kMaxRefits; ++pass)
        {
            if (s.floorEnd <= 0 || p.n - s.floorEnd < kMinSegBins) break;
            const int from = s.floorEnd;
            s = segments (p, from, true);
            // A floor named nothing (the tail of the noise's skirt) is passed
            // over like a raised one: the gate can still be above it.
            // A gate or expander under a stretch that tracks, or with a gate's
            // edge (a step up of kRangeStepDb) into a compressor already acting:
            // measured against a compression line carried down, a plain tracking
            // stretch can look like one, but has no edge.
            if ((s.tracks || s.edgeDb >= kRangeStepDb) && (s.g.floor == TransferFit::Floor::Gate || s.g.floor == TransferFit::Floor::Expander)) best = s;
            if (s.floorEnd <= from) break;
        }
        return best;
    }

    // The segments' readings into the fit.
    inline void takeSegments (const TransferFit& g, TransferFit& f)
    {
        f.compresses = g.compresses;
        f.fromStart  = g.fromStart;
        f.kneeDb     = g.kneeDb;
        f.limiting   = g.limiting;
        f.ratio      = g.ratio;
        f.floor      = g.floor;
        f.floorToDb  = g.floorToDb;
    }
} // namespace transferfit

inline TransferFit fitTransfer (const TransferEngine::Curves& c, double rampStartDb = -60.0, double rampEndDb = 0.0)
{
    namespace tf = transferfit;
    const int lo = std::clamp (tf::binOf (std::min (rampStartDb, rampEndDb)), 0, tf::E::kBins - 1);
    const int hi = std::clamp (tf::binOf (std::max (rampStartDb, rampEndDb)), 0, tf::E::kBins - 1);

    TransferFit f;
    tf::readHysteresis (c, lo, hi, f);

    const auto& valid = c.valid[tf::E::AllWindows];
    int first = -1, last = -1;
    for (int b = lo; b <= hi; ++b)
        if (valid[(size_t) b]) { if (first < 0) first = b; last = b; }
    if (first < 0 || last - first < 2) return f;

    f.measured = true;
    f.fromDb = tf::inDb (first);
    f.toDb   = tf::inDb (last);
    tf::takeSegments (tf::bestSegments (tf::pointsOf (c, first, last)).g, f);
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
