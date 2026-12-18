#pragma once

#include <JuceHeader.h>
#include "Post/PostProcessor.h"

//==============================================================================
// The Harmonics and IMD views' badge: where the tone's average stands. Both
// read the same averager, so they say it in the same words.
//==============================================================================
namespace scope::view
{
    inline juce::String averagingBadge (bool paused, int frames)
    {
        return paused ? juce::String ("PAUSED")
             : frames == 0 ? juce::String ("MEASURING...")
             : "AVERAGING " + juce::String (juce::jmin (frames, PostProcessor::kHarmAvg))
               + "/" + juce::String (PostProcessor::kHarmAvg);
    }
}
