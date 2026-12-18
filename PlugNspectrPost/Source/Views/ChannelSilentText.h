/*
  ==============================================================================
    ChannelSilentText.h
    What a waiting tab says when the chosen channel is silent while Post has
    audio (kevin-jenkins/biltroy-bench-backlog#164): one wording for every
    view, in place of asking for audio that is already playing.
  ==============================================================================
*/
#pragma once

#include <JuceHeader.h>
#include "../PluginProcessor.h"

namespace pns
{

// "Finding  -  subline", as the views' headlines split it. Empty for Stereo,
// which is never called silent (PnsChannelSilence.h).
inline juce::String channelSilentText (int mode)
{
    using P = PlugNspectrPostProcessor;
    switch (mode)
    {
        case P::ChanSide: return "Side is silent on this track  -  it's mono or centered, so choose Stereo, Left or Right.";
        case P::ChanL:    return "Left is silent on this track  -  it's panned right, so choose Stereo or Right.";
        case P::ChanR:    return "Right is silent on this track  -  it's panned left, so choose Stereo or Left.";
        default:          return {};
    }
}

} // namespace pns
