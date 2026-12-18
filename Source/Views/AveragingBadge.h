#pragma once

#include <JuceHeader.h>
#include "Post/PluginProcessor.h"

//==============================================================================
// The Harmonics and IMD views' badge: where the tone's average stands. Both
// read the same averager, so they say it in the same words.
//==============================================================================
namespace pns::view
{
    inline juce::String averagingBadge (bool paused, int frames)
    {
        return paused ? juce::String ("PAUSED")
             : frames == 0 ? juce::String ("MEASURING...")
             : "AVERAGING " + juce::String (juce::jmin (frames, PlugNspectrPostProcessor::kHarmAvg))
               + "/" + juce::String (PlugNspectrPostProcessor::kHarmAvg);
    }
}
