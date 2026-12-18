/*
  ==============================================================================
    Biltroy Scope  -  Frame/MeasureButton.h
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

namespace scope
{
// The TEST tabs' one way to start and stop a test signal: "Measure" with the
// signal's name under it and a play icon; while measuring it fills amber,
// reads "Measuring" and shows a stop icon.
class MeasureButton : public juce::Button
{
public:
    MeasureButton() : juce::Button ("Measure") {}
    void setSignal (const juce::String& s) { if (s != m_signal) { m_signal = s; repaint(); } }
    const juce::String& signal() const noexcept { return m_signal; }
    juce::String label() const { return getToggleState() ? "Measuring" : "Measure"; }
    // Amber only while the signal is heard (a Pre is there to play it), as
    // the frame. Asked for and not heard: "Measuring", without the amber.
    void setHeard (bool h) { if (h != m_heard) { m_heard = h; repaint(); } }
    bool isAmber() const   { return getToggleState() && m_heard; }
    void paintButton (juce::Graphics&, bool over, bool down) override;

private:
    juce::String m_signal;
    bool m_heard = true;
};
} // namespace scope
