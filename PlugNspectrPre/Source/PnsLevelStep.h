/*
  ==============================================================================
    PnsLevelStep.h
    Pre's level step for the Attack/Release tab: a 1 kHz sine at -10 dBFS for
    the first half of a 1 s cycle (the step up: attack) and -40 dBFS for the
    second (the step down: release). Pre publishes where each block starts in
    the cycle, so Post can average the gain reduction cycle by cycle.

    Audio thread: no allocation, no locks.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <cmath>
#include <cstdint>

namespace pns
{

class LevelStep
{
public:
    // Back to the cycle's start, for the next time the step plays.
    void park() { m_pos = 0.0; }

    // Where the last rendered block started in the cycle (samples).
    uint32_t blockStart() const { return m_blockStart; }

    // `n` samples into `out`; the tone's phase is the caller's (shared with
    // its other tones).
    void render (float* out, int n, double sampleRate, double& tonePhase)
    {
        const double phaseInc = (2.0 * juce::MathConstants<double>::pi * 1000.0) / sampleRate;
        const double period   = 1.0 * sampleRate;
        const double half     = period * 0.5;

        m_blockStart = (uint32_t) m_pos;
        for (int i = 0; i < n; ++i)
        {
            tonePhase += phaseInc;
            if (tonePhase > juce::MathConstants<double>::twoPi) tonePhase -= juce::MathConstants<double>::twoPi;

            const double levelDb = (m_pos < half) ? -10.0 : -40.0;
            const double amp     = std::pow (10.0, levelDb / 20.0);
            out[i] = (float) (amp * std::sin (tonePhase));

            m_pos += 1.0;
            if (m_pos >= period) m_pos = 0.0;
        }
    }

private:
    double   m_pos = 0.0;          // cycle position (samples)
    uint32_t m_blockStart = 0;
};

} // namespace pns
