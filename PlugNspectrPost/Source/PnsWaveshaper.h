/*
  ==============================================================================
    PnsWaveshaper.h  -  the plugin's transfer curve, sample by sample
    (kevin-jenkins/biltroy-bench-backlog#68)

    Each sample out of the plugin against the sample into it that made it:
    for a plugin without memory (a clipper, a saturator) the points lie on its
    curve; a filter or compressor spreads them into loops. Pre and Post come
    in already lined up by the plugin's delay (the LagTracker's); a trim of a
    few samples either way corrects a delay found one or two samples off.

    Message thread only: it reads the Waveform view's held moment, which the
    editor's drain fills. Nothing here runs on, or allocates on, the audio
    thread; the point buffer is reserved once.
  ==============================================================================
*/

#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace pns::waveshaper
{
inline constexpr int kMaxPoints = 2048;   // drawn at most: evenly through the window
inline constexpr int kMaxTrim   = 32;     // samples either way

struct Point { float in = 0.0f, out = 0.0f; };

// Pairs post[i] with pre[i - trim] (a positive trim reads Pre that many
// samples earlier) over the n samples both have, keeping at most kMaxPoints,
// evenly spaced. `points` is cleared and refilled; its capacity is kept.
inline void pairSamples (const float* pre, const float* post, int n, int trim, std::vector<Point>& points)
{
    points.clear();
    if (pre == nullptr || post == nullptr || n <= 0) return;
    trim = std::clamp (trim, -kMaxTrim, kMaxTrim);
    const int first = std::max (0, trim), last = std::min (n, n + trim);   // post indices with a pre partner
    const int count = last - first;
    if (count <= 0) return;
    const int stride = (count + kMaxPoints - 1) / kMaxPoints;
    for (int i = first; i < last; i += stride)
        points.push_back ({ pre[i - trim], post[i] });
}

} // namespace pns::waveshaper
