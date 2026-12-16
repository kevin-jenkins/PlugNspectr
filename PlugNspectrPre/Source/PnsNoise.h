/*
  ==============================================================================
    PnsNoise.h
    Pre's white-noise measurement stimulus (the EQ Curve's stimulus).

    Uniform white noise at a given peak amplitude. A second, independent
    generator feeds R when the routing asks for independent channels, so Post
    can solve the full 2x2 response (L, R and the crosstalk between them)
    from one measurement.

    Audio thread: no allocation, no locks.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>

namespace pns
{

class NoiseGenerator
{
public:
    // Today's fixed level: peak 0.25, about -12 dBFS.
    static constexpr float kDefaultAmp = 0.25f;

    // `n` samples of noise at peak `amp` into `l`, and independent noise
    // into `r` unless it is null.
    void render (float* l, float* r, int n, float amp)
    {
        for (int i = 0; i < n; ++i)
            l[i] = amp * (m_rngL.nextFloat() * 2.0f - 1.0f);
        if (r != nullptr)
            for (int i = 0; i < n; ++i)
                r[i] = amp * (m_rngR.nextFloat() * 2.0f - 1.0f);
    }

private:
    juce::Random m_rngL;
    juce::Random m_rngR { 0x5eed5eedLL };
};

} // namespace pns
