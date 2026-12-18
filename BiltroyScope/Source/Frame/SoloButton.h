/*
  ==============================================================================
    Biltroy Scope  -  Frame/SoloButton.h
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

namespace scope
{
// Null's switch to hear only the difference (backlog #166): "Solo difference"
// with a headphones icon, drawn as a plain toggle (ScopeControls). While the
// difference is heard it fills amber, the frame's "Scope is changing what you
// hear", reads "Soloing difference" and shows a stop square. On but not heard
// (the host bypassing Scope, an offline render): the plain toggle's "on",
// with its own words and icon, since nothing is being soloed. The button's
// name stays "Solo difference"; its toggle state says whether it's on.
class SoloButton : public juce::TextButton
{
public:
    static constexpr const char* kOffLabel = "Solo difference";
    static constexpr const char* kOnLabel  = "Soloing difference";
    // 24 x 24, stroked like the dock's tab icons: the band and two cups.
    static constexpr const char* kHeadphonesPath = "M4 18v-6a8 8 0 0 1 16 0v6M4 14h3v6H4zM17 14h3v6h-3z";

    enum class Icon { Headphones, Stop };

    SoloButton();
    juce::String label() const { return isAmber() ? kOnLabel : kOffLabel; }
    Icon icon() const          { return isAmber() ? Icon::Stop : Icon::Headphones; }
    // Amber only while the difference is heard, as the frame.
    void setHeard (bool h) { if (h != m_heard) { m_heard = h; repaint(); } }
    bool isAmber() const   { return getToggleState() && m_heard; }
    void paintButton (juce::Graphics&, bool over, bool down) override;

private:
    void paintIcon (juce::Graphics&, juce::Rectangle<float> box) const;

    juce::Path m_headphones;
    bool m_heard = false;
};
} // namespace scope
