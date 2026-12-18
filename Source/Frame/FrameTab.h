/*
  ==============================================================================
    Biltroy Scope  -  Frame/FrameTab.h
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

namespace scope
{
// A dock tab: the selected one sits on a lift with a short bar along its top.
// An icon over its name; arrow keys move between tabs, Enter or Space selects.
class FrameTab : public juce::Button
{
public:
    // `iconSvgPath`: a 24 x 24 SVG path, drawn as a stroke.
    FrameTab (const juce::String& label, const char* iconSvgPath);
    void setActive (bool on) { if (on != m_active) { m_active = on; repaint(); } }
    bool isActive() const noexcept { return m_active; }
    // The label's font: the design size times the scale the frame shares
    // across the dock, so every label shrinks alike in a narrow window.
    juce::Font labelFont() const;
    void setLabelScale (float s) { if (s != m_scale) { m_scale = s; repaint(); } }
    // Whether the label, in its bolder (selected) weight, fits at scale s.
    bool labelFitsAt (float s) const;
    // The largest scale at which every one of these tabs' labels fits.
    static float sharedLabelScale (const juce::Array<FrameTab*>& tabs);
    static constexpr int kLabelPad = 2;
    // The pad either side of the label: kLabelPad, or 1 px in a dock that
    // tightened its spacing for labels that don't fit (FrameLayout).
    void setLabelPad (int p) { if (p != m_labelPad) { m_labelPad = p; repaint(); } }
    int  labelPad() const noexcept { return m_labelPad; }
    static constexpr float kMinLabelHeight = 9.0f;
    static constexpr int   kLabelBreath = 8;   // air either side of a label, inside its padding
    int labelWidth() const;                    // the label's width at design size, selected weight
    void paintButton (juce::Graphics&, bool over, bool down) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost   (FocusChangeType) override { repaint(); }

    std::function<void (int step)> onArrow;   // -1 left, +1 right: the frame moves focus
    static constexpr int kIconSize = 22;
    static constexpr int kIconGap  = 2;        // between icon and label
    const juce::Path& iconForTest() const noexcept { return m_icon; }

private:
    juce::Font scaled (juce::Font f, float s) const;
    juce::Path m_icon;
    bool  m_active = false;
    float m_scale  = 1.0f;
    int   m_labelPad = kLabelPad;
};
} // namespace scope
