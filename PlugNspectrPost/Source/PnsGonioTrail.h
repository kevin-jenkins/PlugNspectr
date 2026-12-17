/*
  ==============================================================================
    PnsGonioTrail.h
    The Stereo tab's goniometer: a short trail of rotated L/R points for Post
    and Pre, and the auto-gain that lets quiet material fill the square.

    A point is X = (L-R)/sqrt2, Y = (L+R)/sqrt2, so mono draws a vertical
    line. The trail is a ring of Points; once it is full, the oldest point
    sits at pos. Each chunk is decimated to a few hundred points.

    The gain tracks a peak envelope that takes a transient at once and decays
    over about 3 s: the raw per-chunk peak swings too much between chunks,
    and a scale that followed it overflowed the square on an onset and then
    collapsed to a dot.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <array>
#include <cmath>

namespace pns
{

template <int Points>
struct GonioTrail
{
    static constexpr int   kMaxPointsPerChunk = 512;
    static constexpr float kPeakDecay = 0.995f;      // per chunk
    static constexpr float kFillTarget = 0.9f;       // the envelope's share of the square
    static constexpr float kMinScale = 0.5f, kMaxScale = 12.0f;
    static constexpr float kScaleFollow = 0.20f;     // per chunk
    static constexpr float kSilence = 1.0e-4f;       // a chunk this quiet leaves the gain alone

    std::array<float, (size_t) Points> xPost {}, yPost {}, xPre {}, yPre {};
    int   pos  = 0;        // where the next point goes
    int   fill = 0;        // points in the ring
    float scale = 2.0f;    // the gain the trail is drawn at
    float peak  = 0.0f;    // the envelope the gain tracks

    // The points, not the gain: a cleared trail redraws at the gain it had.
    void clear()
    {
        xPost.fill (0.0f); yPost.fill (0.0f);
        xPre .fill (0.0f); yPre .fill (0.0f);
        pos = fill = 0;
    }

    int oldest() const noexcept { return fill == Points ? pos : 0; }

    // n samples of Post L/R and, when preL is not null, Pre L/R.
    void push (const float* postL, const float* postR, const float* preL, const float* preR, int n)
    {
        if (n <= 0) return;
        constexpr float kR = 0.70710678f;   // 1/sqrt2
        float chunkPeak = 0.0f;
        const int step = juce::jmax (1, n / kMaxPointsPerChunk);
        for (int i = 0; i < n; i += step)
        {
            const float l = postL[i], r = postR[i];
            xPost[(size_t) pos] = (l - r) * kR;
            yPost[(size_t) pos] = (l + r) * kR;
            if (preL != nullptr)
            {
                xPre[(size_t) pos] = (preL[i] - preR[i]) * kR;
                yPre[(size_t) pos] = (preL[i] + preR[i]) * kR;
            }
            chunkPeak = juce::jmax (chunkPeak, std::abs (l), std::abs (r));
            pos  = (pos + 1) % Points;
            fill = juce::jmin (fill + 1, Points);
        }
        followGain (chunkPeak);
    }

private:
    void followGain (float chunkPeak)
    {
        if (! (chunkPeak > kSilence)) return;   // a NaN peak leaves it alone too
        peak = juce::jmax (chunkPeak, peak * kPeakDecay);
        const float target = juce::jlimit (kMinScale, kMaxScale, kFillTarget / juce::jmax (peak, kSilence));
        scale += (target - scale) * kScaleFollow;
    }
};

} // namespace pns
