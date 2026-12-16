/*
  ==============================================================================
    PnsStepShape.h
    The Attack/Release step's settings, as Pre plays them. Pre and Post both
    keep the command's step fields to this, so they agree on what plays.
    Pre and Post each have a copy; the two must stay byte-identical
    (tools/tests/test_shared_abi.cpp checks).
  ==============================================================================
*/

#ifndef PNS_STEP_SHAPE_H
#define PNS_STEP_SHAPE_H

#include <JuceHeader.h>
#include <cmath>

namespace pns
{

// The Attack/Release step as Pre plays the command's: levels kept to
// -100..0 dBFS, the first two lengths to 0.05..10 s and the third to 0 (two
// levels) or 0.05..10 s, the tone to 100 Hz..10 kHz and below Nyquist;
// anything not a number takes its default. Pre plays it; Post times the
// steps with it.
struct StepShape
{
    double levelDb[3] { -10.0, -40.0, -40.0 };
    double seconds[3] { 0.5, 0.5, 0.0 };
    double toneHz = 1000.0;

    int segments() const { return seconds[2] > 0.0 ? 3 : 2; }
    // Plays the same: a two-level step's third level is not played.
    bool operator== (const StepShape& o) const
    {
        for (int i = 0; i < 3; ++i)
            if (seconds[i] != o.seconds[i]) return false;
        for (int i = 0; i < segments(); ++i)
            if (levelDb[i] != o.levelDb[i]) return false;
        return toneHz == o.toneHz;
    }
    bool operator!= (const StepShape& o) const { return ! (*this == o); }

    static StepShape of (const double (&levelDb)[3], const double (&seconds)[3], double toneHz, double sampleRate)
    {
        const StepShape d;
        StepShape s;
        for (int i = 0; i < 3; ++i)
        {
            s.levelDb[i] = std::isfinite (levelDb[i]) ? juce::jlimit (-100.0, 0.0, levelDb[i]) : d.levelDb[i];
            const double t = seconds[i];
            if (i == 2 && ! (std::isfinite (t) && t > 0.0)) s.seconds[i] = 0.0;
            else s.seconds[i] = std::isfinite (t) ? juce::jlimit (0.05, 10.0, t) : d.seconds[i];
        }
        const double maxTone = juce::jmin (10000.0, 0.45 * sampleRate);
        s.toneHz = std::isfinite (toneHz) ? juce::jlimit (juce::jmin (100.0, maxTone), maxTone, toneHz) : d.toneHz;
        return s;
    }
};

} // namespace pns

#endif // PNS_STEP_SHAPE_H
