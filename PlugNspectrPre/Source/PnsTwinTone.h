/*
  ==============================================================================
    PnsTwinTone.h
    Pre's twin-tone stimulus for intermodulation (backlog #65): the two tones
    of an IMD standard (SMPTE or CCIF, PnsImd.h) at a peak level, each made
    the way the sine is (a double phase accumulator, float samples).

    Audio thread: no allocation, no locks.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include "../../PlugNspectrPost/Source/PnsImd.h"   // the plan Post reads with, by path: one for both

namespace pns
{

class TwinToneGenerator
{
public:
    // Back to the tones' start: the next render begins both at phase 0.
    void reset() { m_phase = { 0.0, 0.0 }; }

    // `n` samples of the standard's twin tone at `sampleRate`, peaking at
    // `amp`, into `out`. A twin tone that can't be played at this rate (CCIF
    // below 44.1 kHz) is silence.
    void render (float* out, int n, const imd::Standard& s, double sampleRate, double amp)
    {
        const auto t = imd::twinTone (s, sampleRate);
        if (! t.valid) { std::fill (out, out + n, 0.0f); reset(); return; }
        constexpr double twoPi = juce::MathConstants<double>::twoPi;
        const double inc[2] = { twoPi * t.lowHz / sampleRate, twoPi * t.highHz / sampleRate };
        const double a[2]   = { amp * t.lowAmp, amp * t.highAmp };
        for (int i = 0; i < n; ++i)
        {
            double x = 0.0;
            for (size_t k = 0; k < 2; ++k)
            {
                m_phase[k] += inc[k];
                if (m_phase[k] > twoPi) m_phase[k] -= twoPi;
                x += a[k] * std::sin (m_phase[k]);
            }
            out[i] = (float) x;
        }
    }

private:
    std::array<double, 2> m_phase { 0.0, 0.0 };
};

} // namespace pns
