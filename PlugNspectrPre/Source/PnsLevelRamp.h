/*
  ==============================================================================
    PnsLevelRamp.h
    Pre's level ramp for the Compression tab: a 1 kHz sine whose level sweeps
    -60 -> 0 dBFS over 6 s and repeats. Slow enough for a compressor to
    settle, so Post can plot the static transfer curve (output level against
    input level).

    Audio thread: no allocation, no locks.
  ==============================================================================
*/

#pragma once
#include <cmath>

namespace pns
{

class LevelRamp
{
public:
    // Back to the start of the ramp (-60 dBFS), so a new run begins there.
    void park() { m_pos = 0.0; }

    // `n` samples at `sampleRate` into `out`. `tonePhase` is the sine's
    // running phase, shared with the other tone stimuli.
    void render (float* out, int n, double sampleRate, double& tonePhase)
    {
        constexpr double kTwoPi   = 6.283185307179586476925286766559;
        const double     phaseInc = (kTwoPi * 1000.0) / sampleRate;
        const double     rampLen  = 6.0 * sampleRate;     // samples for a full sweep

        for (int i = 0; i < n; ++i)
        {
            tonePhase += phaseInc;
            if (tonePhase > kTwoPi) tonePhase -= kTwoPi;

            const double tt      = m_pos / rampLen;        // 0..1
            const double levelDb = -60.0 + 60.0 * tt;
            const double amp     = std::pow (10.0, levelDb / 20.0);
            out[i] = (float) (amp * std::sin (tonePhase));

            m_pos += 1.0;
            if (m_pos >= rampLen) m_pos = 0.0;
        }
    }

private:
    double m_pos = 0.0;   // samples into the ramp
};

} // namespace pns
