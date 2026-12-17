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

// Each moment is checked before it is paired: the shift, within kMaxTrim of
// the delay found, that best lines up its input and output. The delay found
// is the LagTracker's from audio up to its last estimate; a plugin's latency
// can change after that (oversampling or lookahead switched), and only the
// moment itself says whether it still holds.
inline constexpr double kMinLineUp = 0.5;   // the best shift's correlation, as a coefficient, to count

struct Correlation
{
    // Per shift (index kMaxTrim + shift), over the samples both sides have:
    // the sum of products, and each side's sum of squares. Summed over the
    // channels added.
    std::array<double, 2 * kMaxTrim + 1> products {}, preSquares {}, postSquares {};
    double coefficient (int shift) const
    {
        const auto k = (size_t) (shift + kMaxTrim);
        const double scale = std::sqrt (preSquares[k] * postSquares[k]);
        return scale > 0.0 ? products[k] / scale : 0.0;
    }
};

// Adds post[i] against pre[i - s] for every shift s in -kMaxTrim..kMaxTrim.
inline void addCorrelation (const float* pre, const float* post, int n, Correlation& acc)
{
    if (pre == nullptr || post == nullptr || n <= 0) return;
    for (int s = -kMaxTrim; s <= kMaxTrim; ++s)
    {
        const int first = std::max (0, s), last = std::min (n, n + s);
        double pq = 0.0, pp = 0.0, qq = 0.0;
        for (int i = first; i < last; ++i)
        {
            const double p = pre[i - s], q = post[i];
            pq += p * q; pp += p * p; qq += q * q;
        }
        const auto k = (size_t) (s + kMaxTrim);
        acc.products[k] += pq; acc.preSquares[k] += pp; acc.postSquares[k] += qq;
    }
}

struct Shift
{
    int  samples = 0;
    bool lined = false;   // a clear best within reach: not at its edge, not silence
};

// The best shift by correlation coefficient: an output that is its input
// delayed scores exactly 1 there, and a curve that rises with its input
// peaks there too. A near-tie (a steady tone's every period) goes to the
// one nearest the delay found. It lines the moment up only if it isn't at
// the reach's edge (the delay moved beyond it) and correlates clearly:
// noise-like audio paired far off peaks anywhere, weakly.
inline Shift bestShift (const Correlation& acc)
{
    double top = 0.0;
    for (int s = -kMaxTrim; s <= kMaxTrim; ++s) top = std::max (top, acc.coefficient (s));
    if (! (top > 0.0)) return {};
    Shift best { kMaxTrim + 1, false };
    for (int s = -kMaxTrim; s <= kMaxTrim; ++s)
        if (acc.coefficient (s) >= top - 1.0e-7 && std::abs (s) < std::abs (best.samples))
            best.samples = s;
    best.lined = std::abs (best.samples) < kMaxTrim && top >= kMinLineUp;
    return best;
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
