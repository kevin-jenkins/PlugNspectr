/*
  ==============================================================================
    PnsWaveshaper.h  -  the plugin's transfer curve, sample by sample
    (kevin-jenkins/biltroy-bench-backlog#68)

    Each sample out of the plugin against the sample into it that made it:
    for a plugin without memory (a clipper, a saturator) the points lie on its
    curve; a filter or compressor spreads them into loops. Pairs are taken per
    raw channel (left with left, right with right): a mix of the two would put
    a saturator's (f(L) + f(R)) / 2 against (L + R) / 2, which is no curve at
    all. Pre and Post come in already lined up by the plugin's delay (the
    LagTracker's); a trim of a few samples either way corrects a delay found a
    little off.

    Message thread only: it reads the Waveform view's held moment, which the
    editor's drain fills. Nothing here runs on, or allocates on, the audio
    thread; the point buffer is reserved once.
  ==============================================================================
*/

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace pns::waveshaper
{
// Every sample of the longest window (100 ms) up to 192 kHz is kept, per
// channel: keeping every n-th would lock to a tone's phase and draw a dotted
// curve, or drop the peak.
inline constexpr int kMaxPoints = 19200;
inline constexpr int kMaxTrim   = 64;      // samples either way: 0.33 ms at 192 kHz
// The axes' reach, both ways: up to 2^17, past the 1e5 at which a sample
// counts as invalid (InvalidOutputWatch), so no valid output is pinned.
inline constexpr float kMinRange = 0.125f, kMaxRange = 131072.0f;

struct Point { float in = 0.0f, out = 0.0f; };

// Post samples per point: 1 unless the window holds more than kMaxPoints.
inline int strideFor (int count) { return count <= kMaxPoints ? 1 : (count + kMaxPoints - 1) / kMaxPoints; }

// Appends post[i] against pre[i - trim] (a positive trim reads Pre that many
// samples earlier) over the n samples both have. An input of exactly zero is
// left out: a Pre block that missed its turn arrives as zeros, and its pairs
// would draw a line up the output axis.
inline void appendPairs (const float* pre, const float* post, int n, int trim, std::vector<Point>& points)
{
    if (pre == nullptr || post == nullptr || n <= 0) return;
    trim = std::clamp (trim, -kMaxTrim, kMaxTrim);
    const int first = std::max (0, trim), last = std::min (n, n + trim);   // post indices with a pre partner
    if (last <= first) return;
    const int stride = strideFor (last - first);
    for (int i = first; i < last; i += stride)
        if (pre[i - trim] != 0.0f) points.push_back ({ pre[i - trim], post[i] });
}

// One channel's pairs: `points` is cleared and refilled; its capacity is kept.
inline void pairSamples (const float* pre, const float* post, int n, int trim, std::vector<Point>& points)
{
    points.clear();
    appendPairs (pre, post, n, trim, points);
}

// Each moment is lined up before it is paired. The delay found is the
// LagTracker's, from audio up to its last estimate; a plugin's latency can
// change after that (oversampling or lookahead switched), and the hold takes
// seconds to follow. The curve's own test settles it: a plugin without
// memory makes its output a function of its input, so at the right pairing
// the points lie thin along one curve, rising or falling (a polarity flip),
// folded (a rectifier) or offset (DC). The shift within kMaxTrim that pairs
// the moment thinnest is the line-up, if the pairing there is thin and
// clearly thinner than at the delay found. A plugin with memory (a filter,
// a compressor, modulation) pairs thin nowhere: it is paired at the delay
// found, and its loops are drawn as they are.
inline constexpr int    kSpreadBins = 64;     // input bins, each fitted with a line
inline constexpr double kThinSpread = 0.02;   // a thin pairing: residual RMS / output RMS
inline constexpr double kClearlyThinner = 0.5;   // a shift's spread under this share of the found delay's

// How far the outputs stray from a curve of the inputs, at a shift: the RMS
// of what a straight-line fit within each input bin leaves, over the output's
// RMS. 0 for an output that is any smooth function of the input.
struct Spread { double residual = 0.0, n = 0.0, sum = 0.0, squares = 0.0; };
inline void addSpread (const float* pre, const float* post, int n, int shift, Spread& acc)
{
    if (pre == nullptr || post == nullptr || n <= 0) return;
    const int first = std::max (0, shift), last = std::min (n, n + shift);
    float reach = 0.0f;
    for (int i = first; i < last; ++i) reach = std::max (reach, std::abs (pre[i - shift]));
    if (! (reach > 0.0f)) return;
    struct Bin { double n = 0, x = 0, y = 0, xx = 0, xy = 0, yy = 0; };
    std::array<Bin, kSpreadBins> bins {};
    for (int i = first; i < last; ++i)
    {
        const double x = pre[i - shift], y = post[i];
        const int b = std::clamp ((int) ((x / reach + 1.0) * 0.5 * kSpreadBins), 0, kSpreadBins - 1);
        auto& k = bins[(size_t) b];
        k.n += 1; k.x += x; k.y += y; k.xx += x * x; k.xy += x * y; k.yy += y * y;
        acc.n += 1; acc.sum += y; acc.squares += y * y;
    }
    for (const auto& k : bins)
    {
        if (k.n < 1) continue;
        const double sxx = k.xx - k.x * k.x / k.n, sxy = k.xy - k.x * k.y / k.n, syy = k.yy - k.y * k.y / k.n;
        acc.residual += std::max (0.0, sxx > 1.0e-12 ? syy - sxy * sxy / sxx : syy);
    }
}
// Over the output's AC power: an offset is no curve of its own.
inline double spreadOf (const Spread& s)
{
    const double power = s.n > 0.0 ? s.squares - s.sum * s.sum / s.n : 0.0;
    return power > 1.0e-12 ? std::sqrt (s.residual / power) : 1.0;
}

struct Shift
{
    int  samples = 0;
    bool thin = false;   // the moment pairs as a curve there: no memory to show
};

// The line-up: from the delay found (0), the shift that pairs thinnest, if
// it is thin and clearly thinner. `spreadAt (s)` gives a shift's spread.
template <typename SpreadAt>
inline Shift bestShift (SpreadAt spreadAt)
{
    const double atFound = spreadAt (0);
    if (atFound <= kThinSpread) return { 0, true };
    Shift best { 0, false };
    double least = atFound;
    for (int s = -kMaxTrim + 1; s < kMaxTrim; ++s)   // not the reach's edges: a best there lies past it
        if (s != 0)
            if (const double v = spreadAt (s); v < least) { least = v; best.samples = s; }
    if (least <= kThinSpread && least < atFound * kClearlyThinner) return { best.samples, true };
    return { 0, false };
}

// Both axes' reach: the smallest power of two from kMinRange that holds every
// point, up to kMaxRange, so a plugin that leaves the sound alone draws the
// diagonal, and output past full scale isn't flattened into a clip.
inline float rangeFor (const std::vector<Point>& points)
{
    float tallest = 0.0f;
    for (const auto& p : points) tallest = std::max ({ tallest, std::abs (p.in), std::abs (p.out) });
    float range = kMinRange;
    while (range < kMaxRange && tallest > range) range *= 2.0f;
    return range;
}

} // namespace pns::waveshaper
