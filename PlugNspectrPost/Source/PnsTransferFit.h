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
        before it, where the compression segment falls 1 dB under the
        tracking line; its ratio, or that the output stops rising (limiting).
        With no tracking stretch, a compression segment that rises slower
        than its input compresses from where it starts;
      • below the tracking stretch, a floor: a gate (the output falls away
        from the line), an expander (falls away, steeper than it), or raised
        (above it: a noise floor, or upward compression, which parallel
        compression is too: the curve alone can't tell them apart);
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
    constexpr double kExpanderSlope = 1.25;   // falling away steeper than this: an expander, not a gate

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
    std::array<double, E::kBins> xs {};
    std::array<double, E::kBins + 1> Sx {}, Sy {}, Sxx {}, Sxy {}, Syy {}, Sr {}, Srr {};
    int n = 0;
    for (int b = first; b <= last; ++b)
    {
        if (! valid[(size_t) b]) continue;
        const double x = inDb (b), y = out[(size_t) b], r = y - x;
        xs[(size_t) n] = x;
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
    // something above it.
    int bestA = 0, bestK = n;
    double bestCost = std::numeric_limits<double>::max();
    auto okLen = [&] (int len) { return len == 0 || len >= kMinSegBins; };
    for (int A = 0; A < n; ++A)
    {
        if (! okLen (A)) continue;
        const double c1 = A > 0 ? freeLine (0, A).sse + 3.0 * kParamCostDb2 : 0.0;   // a, b, its breakpoint
        for (int K = A; K <= n; ++K)
        {
            if (! okLen (K - A) || ! okLen (n - K)) continue;
            const bool t = K > A, k = K < n;
            if (! t && ! k) continue;
            double cost = c1;
            if (t) cost += unitLine (A, K).sse + kParamCostDb2;
            if (k) cost += freeLine (K, n).sse + 2.0 * kParamCostDb2 + (t ? kParamCostDb2 : 0.0);
            if (cost < bestCost) { bestCost = cost; bestA = A; bestK = K; }
        }
    }
    const int A = bestA, K = bestK;
    const bool hasFloor = A > 0, hasTrack = K > A, hasComp = K < n;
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
                // Where the reduction reaches 1 dB, to the bin before it.
                const double at1Db = (comp.a - track.a + kKneeDb) / (1.0 - comp.b);
                const double bin = std::ceil ((at1Db - E::kMinDb) / E::kBinW - 1e-6) - 1.0;
                kneeX = std::clamp (E::kMinDb + bin * E::kBinW, xs[(size_t) A], xLast);
                compresses = true;
            }
        }
        else if (comp.b <= kCompressSlope)
        {
            kneeX = xs[(size_t) K];
            compresses = true;
            f.fromStart = ! hasFloor;
        }
        if (compresses)
        {
            f.compresses = true;
            f.kneeDb     = (float) kneeX;
            f.limiting   = comp.b * (xLast - kneeX) <= 0.1;
            f.ratio      = f.limiting ? 0.0f : (float) (1.0 / comp.b);
        }
    }

    if (hasFloor)
    {
        // The floor's mean offset from the reference line: the tracking
        // stretch, or (with none) the compression segment carried down.
        const Line floorLine = freeLine (0, A);
        const Line& ref = hasTrack ? track : comp;
        const double refB = hasTrack ? 1.0 : comp.b;
        const double mx = sum (Sx, 0, A) / A;
        const double off = (floorLine.a + floorLine.b * mx) - (ref.a + refB * mx);
        if (std::abs (off) > kFloorDb)
        {
            f.floor = off > 0.0 ? TransferFit::Floor::Raised
                    : floorLine.b > kExpanderSlope ? TransferFit::Floor::Expander : TransferFit::Floor::Gate;
            f.floorToDb = (float) xs[(size_t) A];
        }
    }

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
