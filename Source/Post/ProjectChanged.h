/*
  ==============================================================================
    ProjectChanged.h
    What Scope tells the host when the project changed but no parameter did:
    a setting saved with the project (the role, the channel, a stored curve,
    the view's state).

    VST3 marks the project changed (setDirty) from the non-parameter flag
    alone. JUCE's AU wrapper ignores that flag: it acts only on latency,
    parameter-info and program changes. So on AU Scope reports a program
    change too, which has the wrapper tell the host its state changed
    (kAudioUnitProperty_ClassInfo); Logic and GarageBand then ask to save.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>

namespace scope
{

inline juce::AudioProcessor::ChangeDetails projectChanged (juce::AudioProcessor::WrapperType wrapper)
{
    auto d = juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true);
    if (wrapper == juce::AudioProcessor::wrapperType_AudioUnit)
        d = d.withProgramChanged (true);
    return d;
}

} // namespace scope
