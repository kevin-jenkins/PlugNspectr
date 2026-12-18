/*
  ==============================================================================
    Biltroy Scope  -  Frame/FrameTab.cpp
  ==============================================================================
*/

#include "FrameTab.h"
#include "../Theme/ScopeTheme.h"

namespace scope
{
namespace tk = biltroy::theme;
using theme::colour;
using theme::font;
using theme::textWidth;

FrameTab::FrameTab (const juce::String& label, const char* iconSvgPath)
    : juce::Button (label),
      m_icon (juce::Drawable::parseSVGPath (iconSvgPath))
{
    // Reached with the keyboard only: a mouse click mustn't leave a tab
    // holding the focus, or it would take Space and the arrows from the host.
    setWantsKeyboardFocus (true);
    setMouseClickGrabsKeyboardFocus (false);
}

bool FrameTab::keyPressed (const juce::KeyPress& k)
{
    if (k == juce::KeyPress::leftKey  && onArrow) { onArrow (-1); return true; }
    if (k == juce::KeyPress::rightKey && onArrow) { onArrow (+1); return true; }
    if (k == juce::KeyPress::returnKey || k == juce::KeyPress::spaceKey)
    {
        if (onClick) onClick();
        return true;
    }
    return juce::Button::keyPressed (k);
}

int FrameTab::labelWidth() const
{
    return textWidth (scaled (font (tk::font::tabSelected), 1.0f), getName());   // as drawn
}

juce::Font FrameTab::scaled (juce::Font f, float s) const
{
    // One pixel height for every label, bold or not: the tab style's, times
    // the dock's scale. A point size alone isn't enough: each weight of a
    // typeface turns points into pixels by its own metrics, and on macOS the
    // bold label came out 2 px taller than the rest at the same 12 pt.
    const float h = font (tk::font::tab).getHeight() * juce::jmin (1.0f, s);
    return f.withHeight (juce::jmax (kMinLabelHeight, h));
}

bool FrameTab::labelFitsAt (float s) const
{
    return textWidth (scaled (font (tk::font::tabSelected), s), getName()) <= getWidth() - 2 * m_labelPad;
}

float FrameTab::sharedLabelScale (const juce::Array<FrameTab*>& tabs)
{
    // The largest scale at which every label fits its tab. Text width isn't
    // exactly linear in height (hinting, rounding), so step down until each
    // one really fits.
    float scale = 1.0f;
    for (auto* t : tabs)
    {
        const int room = t->getWidth() - 2 * t->labelPad();
        const int need = t->labelWidth();
        if (need > room && need > 0)
            scale = juce::jmin (scale, (float) juce::jmax (0, room) / (float) need);
    }
    for (int step = 0; step < 32; ++step)
    {
        bool fits = true;
        for (auto* t : tabs)
            fits = fits && t->labelFitsAt (scale);
        if (fits) break;
        scale *= 0.98f;
    }
    return scale;
}

juce::Font FrameTab::labelFont() const
{
    return scaled (font (m_active ? tk::font::tabSelected : tk::font::tab), m_scale);
}

void FrameTab::paintButton (juce::Graphics& g, bool over, bool)
{
    const auto b = getLocalBounds();
    if (m_active)
    {
        g.setColour (colour (tk::colour::selection::tab));
        g.fillRect (b);
        g.setColour (colour (tk::colour::accent::brand));
        g.fillRect (b.withHeight (tk::size::tabBar));
    }

    // The icon over the name, the pair centred in the tab.
    const auto f = labelFont();
    const int labelH = (int) std::ceil (f.getHeight());
    const int blockH = kIconSize + kIconGap + labelH;
    auto block = b.withSizeKeepingCentre (b.getWidth(), blockH);
    const auto iconBox = block.removeFromTop (kIconSize).withSizeKeepingCentre (kIconSize, kIconSize).toFloat();
    block.removeFromTop (kIconGap);

    const auto iconInk = m_active ? tk::colour::accent::brand
                       : over     ? tk::colour::text::primary
                                  : tk::colour::text::secondary;
    g.setColour (colour (iconInk));
    auto icon = m_icon;
    icon.applyTransform (juce::AffineTransform::scale (kIconSize / 24.0f).translated (iconBox.getX(), iconBox.getY()));
    g.strokePath (icon, juce::PathStrokeType (tk::stroke::icon * kIconSize / 24.0f,
                                              juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const auto ink = (m_active || over) ? tk::colour::text::primary : tk::colour::text::secondary;
    g.setColour (colour (ink));
    g.setFont (f);
    g.drawText (getName(), block.reduced (m_labelPad, 0), juce::Justification::centredTop, false);

    // Keyboard focus shows as a ring inside the tab.
    if (hasKeyboardFocus (false))
    {
        g.setColour (colour (tk::colour::text::cursor));
        g.drawRoundedRectangle (b.toFloat().reduced (1.5f), (float) tk::size::radiusSegment, (float) tk::size::hairline);
    }
}
} // namespace scope
