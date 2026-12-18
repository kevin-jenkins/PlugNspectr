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
class GonioTrail
{
public:
    static_assert (Points > 1, "a trail needs two points to draw a line");
    using Ring = std::array<float, (size_t) Points>;

    static constexpr int   kMaxPointsPerChunk = 512;
    static constexpr float kPeakDecay = 0.995f;      // per chunk
    static constexpr float kFillTarget = 0.9f;       // the envelope's share of the square
    static constexpr float kMinScale = 0.5f, kMaxScale = 12.0f;
    static constexpr float kScaleFollow = 0.20f;     // per chunk
    static constexpr float kSilence = 1.0e-4f;       // a chunk this quiet leaves the gain alone
    static constexpr float kInitialScale = 2.0f;
    // The envelope's ceiling: any peak above it gives kMinScale anyway, so a
    // runaway sample (a broken plugin's 1e30) recovers like any transient
    // rather than pinning the gain for minutes (#159).
    static constexpr float kMaxPeak = kFillTarget / kMinScale;

    const Ring& xPost() const noexcept { return m_xPost; }
    const Ring& yPost() const noexcept { return m_yPost; }
    const Ring& xPre()  const noexcept { return m_xPre; }
    const Ring& yPre()  const noexcept { return m_yPre; }
    int   pos()   const noexcept { return m_pos; }     // where the next point goes
    int   fill()  const noexcept { return m_fill; }    // points in the ring
    float scale() const noexcept { return m_scale; }   // the gain the trail is drawn at
    float peak()  const noexcept { return m_peak; }    // the envelope the gain tracks
    int   oldest() const noexcept { return m_fill == Points ? m_pos : 0; }

    // The points, not the gain: a cleared trail redraws at the gain it had.
    void clear()
    {
        m_xPost.fill (0.0f); m_yPost.fill (0.0f);
        m_xPre .fill (0.0f); m_yPre .fill (0.0f);
        m_pos = m_fill = 0;
    }

    // n samples each of Post L/R and Pre L/R. The gain follows Post alone.
    // A sample that isn't a number (an Inf or NaN from a broken plugin) is
    // held as silence, as the other views hold one (#138): an Inf would pin
    // the envelope, and so the gain, for good (#159).
    void push (const float* postL, const float* postR, const float* preL, const float* preR, int n)
    {
        if (n <= 0) return;
        float chunkPeak = 0.0f;
        const int step = juce::jmax (1, n / kMaxPointsPerChunk);
        for (int i = 0; i < n; i += step)
        {
            const float l = held (postL[i]), r = held (postR[i]);
            setPoint (m_pos, l, r, held (preL[i]), held (preR[i]));
            chunkPeak = juce::jmax (chunkPeak, std::abs (l), std::abs (r));
            m_pos  = (m_pos + 1) % Points;
            m_fill = juce::jmin (m_fill + 1, Points);
        }
        followGain (chunkPeak);
    }

    // A full ring of given points, oldest first, drawn at `scale`: the
    // editor's demo picture. The envelope is left as it was.
    template <typename PointAt>
    void fillForTest (PointAt pointAt, float scale)
    {
        for (int i = 0; i < Points; ++i)
            pointAt (i, m_xPost[(size_t) i], m_yPost[(size_t) i], m_xPre[(size_t) i], m_yPre[(size_t) i]);
        m_fill = Points; m_pos = 0; m_scale = scale;
    }

private:
    static constexpr float kRot = 0.70710678f;   // 1/sqrt2

    static float held (float v) { return std::isfinite (v) ? v : 0.0f; }

    void setPoint (int at, float l, float r, float preL, float preR)
    {
        m_xPost[(size_t) at] = (l - r) * kRot;
        m_yPost[(size_t) at] = (l + r) * kRot;
        m_xPre [(size_t) at] = (preL - preR) * kRot;
        m_yPre [(size_t) at] = (preL + preR) * kRot;
    }

    // push holds a non-finite sample as silence, so chunkPeak is a number.
    void followGain (float chunkPeak)
    {
        if (chunkPeak <= kSilence) return;
        m_peak = juce::jmin (kMaxPeak, juce::jmax (chunkPeak, m_peak * kPeakDecay));
        const float target = juce::jlimit (kMinScale, kMaxScale, kFillTarget / juce::jmax (m_peak, kSilence));
        m_scale += (target - m_scale) * kScaleFollow;
    }

    Ring  m_xPost {}, m_yPost {}, m_xPre {}, m_yPre {};
    int   m_pos  = 0;
    int   m_fill = 0;
    float m_scale = kInitialScale;
    float m_peak  = 0.0f;
};

} // namespace pns
