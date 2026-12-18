/*
  ==============================================================================
    Biltroy Scope  -  Frame/SoloButton.cpp
  ==============================================================================
*/

#include "SoloButton.h"
#include "ScopeControls.h"
#include "../Theme/ScopeTheme.h"

namespace scope
{
namespace tk = biltroy::theme;
using theme::colour;
using theme::font;
using theme::textWidth;

namespace
{
constexpr float kIcon = 14.0f, kGap = 6.0f;
}

SoloButton::SoloButton()
    : juce::TextButton (kOffLabel),
      m_headphones (juce::Drawable::parseSVGPath (kHeadphonesPath))
{
    setClickingTogglesState (true);
    setTooltip ("Hear only what the plugin changes: Post minus Pre, matched in delay and level.");
}

void SoloButton::paintButton (juce::Graphics& g, bool over, bool down)
{
    // Off, or on and not heard: the plain toggle's own look. Heard: amber,
    // keeping the plain look's hover, press and focus outline.
    const auto* laf = dynamic_cast<const ControlsLookAndFeel*> (&getLookAndFeel());
    const bool focused = laf != nullptr && laf->focusVisible() && hasKeyboardFocus (false);
    const auto plain = ControlsLookAndFeel::coloursFor (ControlsLookAndFeel::Kind::Plain, getToggleState(),
                                                        over, down, focused, isEnabled());
    juce::Colour ink = plain.text;
    if (isAmber())
    {
        const auto b = getLocalBounds().toFloat();
        const float r = (float) tk::size::radiusControl;
        g.setColour (colour (tk::colour::accent::warning));
        g.fillRoundedRectangle (b, r);
        if (over || down || focused)
        {
            g.setColour (plain.edge);
            g.drawRoundedRectangle (b.reduced (0.5f), r, (float) tk::size::hairline);
        }
        ink = colour (tk::colour::text::onWarning);
    }
    else
        getLookAndFeel().drawButtonBackground (g, *this, {}, over, down);

    // The icon, then the words, the pair centred.
    const auto f = font (tk::font::control);
    const auto words = label();
    const auto b = getLocalBounds().toFloat();
    const float textW = (float) textWidth (f, words);
    const float x0 = juce::jmax (4.0f, b.getCentreX() - (kIcon + kGap + textW) / 2.0f);
    g.setColour (ink);
    paintIcon (g, { x0, b.getCentreY() - kIcon / 2.0f, kIcon, kIcon });
    g.setFont (f);
    const float tx = x0 + kIcon + kGap;
    g.drawFittedText (words, juce::Rectangle<float> (tx, b.getY(), b.getRight() - tx - 4.0f, b.getHeight()).toNearestInt(),
                      juce::Justification::centredLeft, 1, 0.9f);
}

void SoloButton::paintIcon (juce::Graphics& g, juce::Rectangle<float> box) const
{
    if (icon() == Icon::Stop)   // stop, while soloing, heard or not
    {
        g.fillRect (box.reduced (2.5f));
        return;
    }
    auto p = m_headphones;
    p.applyTransform (juce::AffineTransform::scale (kIcon / 24.0f).translated (box.getX(), box.getY()));
    g.strokePath (p, juce::PathStrokeType (tk::stroke::icon * kIcon / 24.0f,
                                           juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}
} // namespace scope
