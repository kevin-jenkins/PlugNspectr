/*
  ==============================================================================
    PnsLoudness.h - short-term loudness (ITU-R BS.1770 / EBU R128), for the
    loudness-matched before/after (kevin-jenkins/biltroy-bench-backlog#54).

    K-weighting (BS.1770's high shelf and high-pass, designed for the sample
    rate as libebur128 does, so it is exact at 48 kHz and close elsewhere),
    then the mean square over the last 3 s, kept as thirty 100 ms segments:

        L = -0.691 + 10 log10 (mean square)   LUFS

    For two channels the mean square is their average, not BS.1770's sum
    (3.01 dB less): a mono Pre feeding a stereo plugin then compares with
    its stereo Post as the same loudness, which is what a match needs.

    Plain C++, no JUCE. prepare() allocates; push() never does, so it runs
    on the audio thread.
  ==============================================================================
*/
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace pns
{
namespace loudness
{
    constexpr double kWindowSeconds  = 3.0;    // short-term (EBU R128)
    constexpr double kSegmentSeconds = 0.1;
    constexpr int    kSegments       = 30;     // kWindowSeconds / kSegmentSeconds
    constexpr int    kMaxChannels    = 2;
    constexpr double kSilentLufs     = -70.0;  // BS.1770's absolute gate: below it, nothing to match

    inline double lufsOf (double meanSquare)
    {
        return meanSquare > 0.0 ? -0.691 + 10.0 * std::log10 (meanSquare) : -200.0;
    }

    // One biquad, direct form II transposed, in double.
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        double process (double x)
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void reset() { z1 = z2 = 0.0; }
    };

    // BS.1770's two K-weighting stages for `sampleRate`.
    inline void kWeighting (double sampleRate, Biquad& shelf, Biquad& highPass)
    {
        constexpr double pi = 3.14159265358979323846;
        {
            const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
            const double K  = std::tan (pi * f0 / sampleRate);
            const double Vh = std::pow (10.0, G / 20.0);
            const double Vb = std::pow (Vh, 0.4996667741545416);
            const double a0 = 1.0 + K / Q + K * K;
            shelf.b0 = (Vh + Vb * K / Q + K * K) / a0;
            shelf.b1 = 2.0 * (K * K - Vh) / a0;
            shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
            shelf.a1 = 2.0 * (K * K - 1.0) / a0;
            shelf.a2 = (1.0 - K / Q + K * K) / a0;
        }
        {
            const double f0 = 38.13547087602444, Q = 0.5003270373238773;
            const double K  = std::tan (pi * f0 / sampleRate);
            const double a0 = 1.0 + K / Q + K * K;
            highPass.b0 = 1.0;
            highPass.b1 = -2.0;
            highPass.b2 = 1.0;
            highPass.a1 = 2.0 * (K * K - 1.0) / a0;
            highPass.a2 = (1.0 - K / Q + K * K) / a0;
        }
    }
}

class ShortTermLoudness
{
public:
    void prepare (double sampleRate)
    {
        m_segmentLen = std::max (1, (int) std::lround (loudness::kSegmentSeconds * sampleRate));
        for (int c = 0; c < loudness::kMaxChannels; ++c)
            loudness::kWeighting (sampleRate, m_shelf[(size_t) c], m_highPass[(size_t) c]);
        reset();
    }

    void reset()
    {
        for (int c = 0; c < loudness::kMaxChannels; ++c) { m_shelf[(size_t) c].reset(); m_highPass[(size_t) c].reset(); }
        m_segments.fill (0.0);
        m_filled = m_write = m_inSegment = 0;
        m_count = 0;
        m_acc = 0.0;
    }

    // `n` samples of one channel (`right` null or equal to `left`) or two.
    // `mid`: two channels heard as one, (L + R) / 2, as a mono output plays
    // them. A non-finite sample counts as silence and never reaches the
    // filters, whose state it would poison for good.
    void push (const float* left, const float* right, int n, bool mid = false)
    {
        if (left == nullptr || m_segmentLen <= 0) return;
        const bool stereo = right != nullptr && right != left;
        auto finite = [] (float v) { return std::isfinite (v) ? (double) v : 0.0; };
        for (int i = 0; i < n; ++i)
        {
            const double xl = finite (left[i]);
            const double xr = stereo ? finite (right[i]) : xl;
            const double l = m_highPass[0].process (m_shelf[0].process (stereo && mid ? 0.5 * (xl + xr) : xl));
            double e = l * l;
            if (stereo && ! mid)
            {
                const double r = m_highPass[1].process (m_shelf[1].process (xr));
                e = 0.5 * (e + r * r);
            }
            m_acc += e;
            if (++m_inSegment == m_segmentLen)
            {
                m_segments[(size_t) m_write] = m_acc / m_segmentLen;
                m_write = (m_write + 1) % loudness::kSegments;
                m_filled = std::min (loudness::kSegments, m_filled + 1);
                ++m_count;
                m_acc = 0.0;
                m_inSegment = 0;
            }
        }
    }

    // A whole window heard since the last reset.
    bool ready() const { return m_filled == loudness::kSegments; }
    // The last 3 s (or as much as has been heard), LUFS.
    double lufs() const
    {
        if (m_filled == 0) return -200.0;
        double s = 0.0;
        for (int k = 0; k < m_filled; ++k) s += m_segments[(size_t) k];
        return loudness::lufsOf (s / m_filled);
    }
    // The newest 100 ms segment alone, LUFS.
    double lastSegmentLufs() const
    {
        if (m_filled == 0) return -200.0;
        return loudness::lufsOf (m_segments[(size_t) ((m_write + loudness::kSegments - 1) % loudness::kSegments)]);
    }
    // Segments finished since the last reset (a reader's clock).
    uint64_t segments() const { return m_count; }

private:
    std::array<loudness::Biquad, loudness::kMaxChannels> m_shelf, m_highPass;
    std::array<double, loudness::kSegments> m_segments {};
    int    m_segmentLen = 0, m_filled = 0, m_write = 0, m_inSegment = 0;
    double m_acc = 0.0;
    uint64_t m_count = 0;
};
} // namespace pns
