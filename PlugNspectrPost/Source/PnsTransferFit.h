/*
  ==============================================================================
    PnsTransferFit.h
    What the Compression tab reads off its transfer curves (PnsTransfer.h),
    over the input range the ramp played:

      • where compression starts (the knee): the first input level whose gain
        reduction, counted from the quietest point so make-up gain doesn't
        read as compression, passes 1 dB; and the ratio above it, or that the
        output stops rising (limiting);
      • hysteresis: where the curve on the ramp's way down (Falling) differs
        from the way up (Rising) by more than 1 dB, as a gate or expander
        with two thresholds, or a slow release, shows it.

    Pure functions of the curves: no state, message thread or tests.
  ==============================================================================
*/

#pragma once
#include "PnsTransfer.h"
#include <algorithm>
#include <cmath>

namespace pns
{

struct TransferFit
{
    bool  measured = false;     // enough of the curve to read (3 bins or more)
    float fromDb = 0.0f, toDb = 0.0f;   // the measured input range

    bool  compresses = false;   // a knee was found
    float kneeDb   = 0.0f;
    bool  limiting = false;     // the output stops rising above the knee
    float ratio    = 1.0f;      // input dB per output dB above the knee

    bool  hysteresis = false;   // the way down differs from the way up
    float hystFromDb = 0.0f, hystToDb = 0.0f;   // the input range where it does
    float hystMaxDb  = 0.0f;                    // the largest difference there
};

inline TransferFit fitTransfer (const TransferEngine::Curves& c, double rampStartDb = -60.0, double rampEndDb = 0.0)
{
    using E = TransferEngine;
    constexpr float kKneeDb = 1.0f;       // gain reduction that counts as compressing
    constexpr float kHystDb = 1.0f;       // a difference between the ways up and down that counts
    constexpr int   kHystBins = 3;        // ... over at least this many bins (1.5 dB of input)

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

    const float offset = inDb (first) - out[(size_t) first];
    auto grAt = [&] (int b) { return (inDb (b) - out[(size_t) b]) - offset; };
    int knee = -1;
    for (int b = first; b <= last; ++b)
        if (valid[(size_t) b] && grAt (b) > kKneeDb) { knee = std::max (first, b - 1); break; }
    if (knee >= 0)
    {
        f.compresses = true;
        f.kneeDb = inDb (knee);
        const float dIn  = inDb (last) - inDb (knee);
        const float dOut = out[(size_t) last] - out[(size_t) knee];
        f.limiting = dOut <= 0.1f;
        f.ratio    = f.limiting ? 0.0f : dIn / dOut;
    }

    return f;
}

} // namespace pns
