/*
  ==============================================================================
    ToolbarLook.h  -  a tab's own controls in the plot style's toolbar look

    The row of controls a tab keeps above its plot: a segmented control (a
    radio group of TextButtons, drawn as one rounded group with the chosen
    segment lifted) and plain buttons. The colours come from a ToolbarStyle;
    a PlotStyle without one leaves the controls to the window's own look
    (PlugNspectr Post's, which draws each segment as a button of its own).
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

namespace pns::plot
{
struct ToolbarStyle
{
    juce::Colour fill, border, selected, text, textSelected;
    juce::Font   font { juce::FontOptions() };
    float        radius = 8.0f, segmentRadius = 6.0f;
    float        segmentInset = 2.0f;   // the group's padding round its segments
};

class ToolbarLook : public juce::LookAndFeel_V4
{
public:
    void setStyle (const ToolbarStyle& s) { m_style = s; }
    const ToolbarStyle& style() const noexcept { return m_style; }

    // A segment: a button in a radio group. Its edges joined to a neighbour
    // (setConnectedEdges) are square; the group's outer edges are rounded.
    static bool isSegment (const juce::Button& b) { return b.getRadioGroupId() != 0; }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        const auto r = b.getLocalBounds().toFloat();
        if (isSegment (b)) { drawSegment (g, b, r, over || down); return; }
        g.setColour (over ? m_style.fill.brighter (0.06f) : m_style.fill);
        g.fillRoundedRectangle (r.reduced (0.5f), m_style.radius);
        g.setColour (b.getToggleState() ? m_style.textSelected.withAlpha (0.6f) : m_style.border);
        g.drawRoundedRectangle (r.reduced (0.5f), m_style.radius, 1.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        const bool on = b.getToggleState() || ! isSegment (b);
        g.setFont (m_style.font);
        g.setColour ((on ? m_style.textSelected : m_style.text).withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.5f));
        g.drawText (b.getButtonText(), b.getLocalBounds().reduced (4, 0), juce::Justification::centred, true);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int) override { return m_style.font; }

private:
    void drawSegment (juce::Graphics& g, juce::Button& b, juce::Rectangle<float> r, bool over) const
    {
        // The group's shared ground and border, rounded only on its outer ends.
        const bool joinL = b.isConnectedOnLeft(), joinR = b.isConnectedOnRight();
        auto rounded = [&] (juce::Rectangle<float> x)
        {
            juce::Path p;
            p.addRoundedRectangle (x.getX(), x.getY(), x.getWidth(), x.getHeight(), m_style.radius, m_style.radius,
                                   ! joinL, ! joinR, ! joinL, ! joinR);
            return p;
        };
        g.setColour (m_style.fill);
        g.fillPath (rounded (r));
        g.setColour (m_style.border);
        g.strokePath (rounded (r.reduced (0.5f)), juce::PathStrokeType (1.0f));
        // No seam where two segments meet.
        g.setColour (m_style.fill);
        if (joinL) g.fillRect (r.getX(), r.getY() + 1.0f, 1.0f, r.getHeight() - 2.0f);
        if (joinR) g.fillRect (r.getRight() - 1.0f, r.getY() + 1.0f, 1.0f, r.getHeight() - 2.0f);
        // The chosen segment lifted; one under the mouse a step towards it.
        if (b.getToggleState() || over)
        {
            g.setColour (b.getToggleState() ? m_style.selected : m_style.fill.interpolatedWith (m_style.selected, 0.5f));
            g.fillRoundedRectangle (r.reduced (m_style.segmentInset + 1.0f), m_style.segmentRadius);
        }
    }

    ToolbarStyle m_style;
};
} // namespace pns::plot
