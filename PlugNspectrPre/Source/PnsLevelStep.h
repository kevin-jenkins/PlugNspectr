/*
  ==============================================================================
    PnsLevelStep.h
    Pre's level step for the Attack/Release tab: a sine stepping between two
    or three levels (pns::StepShape), over and over. Pre publishes where each
    block starts in the cycle and the cycle's length, so Post can average the
    gain reduction cycle by cycle.

    The default is the step Pre has always played: 1 kHz, -10 dBFS for 0.5 s
    (the step up: attack), then -40 dBFS for 0.5 s (the step down: release).

    Audio thread: no allocation, no locks.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <cmath>
#include <cstdint>
#include "../../PlugNspectrPost/Source/PnsStepShape.h"   // one copy for both roles

namespace pns
{

class LevelStep
{
public:
    // Back to the cycle's start, for the next time the step plays.
    void park() { m_pos = 0.0; }

    // For the block last rendered: where it started in the cycle, and the
    // cycle's length (samples).
    uint32_t blockStart()  const { return m_blockStart; }
    uint32_t cycleLength() const { return m_cycleLength; }

    // `n` samples of `shape` (already kept to what Pre plays, see
    // StepShape::of) into `out`; a new shape starts the cycle again. The
    // tone's phase is the caller's (shared with its other tones).
    void render (float* out, int n, double sampleRate, double& tonePhase, const StepShape& shape)
    {
        const double end0   = shape.seconds[0] * sampleRate;
        const double end1   = end0 + shape.seconds[1] * sampleRate;
        const double period = end1 + shape.seconds[2] * sampleRate;
        // A new shape, or a cycle shorter than where it was (a lower sample
        // rate), starts the cycle again.
        if (shape != m_playing || m_pos >= period) { m_playing = shape; m_pos = 0.0; }
        const StepShape& s = m_playing;

        const double phaseInc = (2.0 * juce::MathConstants<double>::pi * s.toneHz) / sampleRate;

        // m_pos counts whole samples: the cycle is the first whole sample at
        // or past its (fractional) end.
        m_blockStart  = (uint32_t) m_pos;
        m_cycleLength = (uint32_t) std::ceil (period);
        for (int i = 0; i < n; ++i)
        {
            tonePhase += phaseInc;
            if (tonePhase > juce::MathConstants<double>::twoPi) tonePhase -= juce::MathConstants<double>::twoPi;

            const double levelDb = m_pos < end0 ? s.levelDb[0] : m_pos < end1 ? s.levelDb[1] : s.levelDb[2];
            const double amp     = std::pow (10.0, levelDb / 20.0);
            out[i] = (float) (amp * std::sin (tonePhase));

            m_pos += 1.0;
            if (m_pos >= period) m_pos = 0.0;
        }
    }

private:
    double    m_pos = 0.0;          // cycle position (samples)
    uint32_t  m_blockStart = 0, m_cycleLength = 0;
    StepShape m_playing;
};

} // namespace pns
