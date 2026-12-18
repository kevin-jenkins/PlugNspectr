/*
  ==============================================================================
    OctaveSmooth.h
    A per-bin curve averaged over a fractional-octave window, for display.

    The FFT is linearly spaced, so an octave at 10 kHz spans hundreds of bins
    and single-bin variance swamps the shape. The window is a constant ratio
    of the centre frequency: narrow in the lows, wide in the highs, where the
    noise is. Bins marked not valid (no energy) are left out of every window;
    a window with no valid bin keeps the bin's own value.

    Prefix sums keep it O(bins), not O(bins x window). The scratch lives in
    the smoother, so a call allocates nothing.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <array>
#include <cmath>

namespace scope
{

template <int Bins>
class OctaveSmoother
{
public:
    using Curve = std::array<float, (size_t) Bins>;
    using Valid = std::array<bool, (size_t) Bins>;

    static_assert (Bins > 0);

    // octaves > 0: the width of the window, centred on each bin.
    explicit OctaveSmoother (double octaves) : m_halfRatio (std::pow (2.0, octaves * 0.5))
    {
        jassert (octaves > 0.0);
    }

    void apply (const Curve& in, const Valid& valid, Curve& out)
    {
        m_cumV[0] = 0.0;
        m_cumN[0] = 0.0;
        for (int k = 0; k < Bins; ++k)
        {
            const bool v = valid[(size_t) k];
            m_cumV[(size_t) k + 1] = m_cumV[(size_t) k] + (v ? (double) in[(size_t) k] : 0.0);
            m_cumN[(size_t) k + 1] = m_cumN[(size_t) k] + (v ? 1.0 : 0.0);
        }
        for (int k = 0; k < Bins; ++k)
        {
            const int lo = juce::jlimit (0, Bins, (int) std::floor (k / m_halfRatio));
            const int hi = juce::jlimit (0, Bins, (int) std::ceil  (k * m_halfRatio) + 1);
            const double n = m_cumN[(size_t) hi] - m_cumN[(size_t) lo];
            out[(size_t) k] = (n > 0.0)
                            ? (float) ((m_cumV[(size_t) hi] - m_cumV[(size_t) lo]) / n)
                            : in[(size_t) k];
        }
    }

private:
    double m_halfRatio;
    std::array<double, (size_t) Bins + 1> m_cumV {}, m_cumN {};
};

} // namespace scope
