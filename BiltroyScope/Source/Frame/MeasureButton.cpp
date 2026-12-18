/*
  ==============================================================================
    Biltroy Scope  -  Frame/MeasureButton.cpp
  ==============================================================================
*/

#include "MeasureButton.h"
#include "../Theme/ScopeTheme.h"

namespace scope
{
namespace tk = biltroy::theme;
using theme::colour;
using theme::font;
using theme::textWidth;

void MeasureButton::paintButton (juce::Graphics& g, bool over, bool)
{
    const auto b = getLocalBounds().toFloat();
    const bool on = isAmber();
    const float r = (float) tk::size::radiusControl;
    const auto fill = on ? tk::colour::accent::warning : tk::colour::surface::control;
    const auto ink  = on ? tk::colour::text::onWarning : tk::colour::text::primary;
    g.setColour (colour (fill));
    g.fillRoundedRectangle (b, r);
    if (! on)
    {
        const auto edge = over ? tk::colour::text::secondary : tk::colour::surface::hairline;
        g.setColour (colour (edge));
        g.drawRoundedRectangle (b.reduced (0.5f), r, (float) tk::size::hairline);
    }

    // A play triangle, or a stop square while measuring, then the two lines.
    const auto lf = font (tk::font::measure);
    const auto sf = font (tk::font::measureSignal);
    const auto words = label();
    const int  textW = juce::jmax (textWidth (lf, words), textWidth (sf, m_signal));
    constexpr float kIcon = 12.0f, kGap = 8.0f;
    const float x0 = b.getCentreX() - (kIcon + kGap + (float) textW) / 2.0f;
    const juce::Rectangle<float> iconBox (x0, b.getCentreY() - kIcon / 2.0f, kIcon, kIcon);
    g.setColour (colour (ink));
    if (getToggleState())   // stop, while measuring, heard or not
        g.fillRect (iconBox.reduced (1.5f));
    else
    {
        juce::Path tri;
        tri.addTriangle (iconBox.getX() + 2.0f, iconBox.getY() + 1.0f,
                         iconBox.getRight() - 1.0f, iconBox.getCentreY(),
                         iconBox.getX() + 2.0f, iconBox.getBottom() - 1.0f);
        g.fillPath (tri);
    }

    const float tx = iconBox.getRight() + kGap;
    const float lh = lf.getHeight(), sh = sf.getHeight();
    const float ty = b.getCentreY() - (lh + 1.0f + sh) / 2.0f;
    g.setFont (lf);
    g.drawText (words, juce::Rectangle<float> (tx, ty, (float) textW + 2.0f, lh), juce::Justification::centredLeft, false);
    g.setFont (sf);
    g.drawText (m_signal, juce::Rectangle<float> (tx, ty + lh + 1.0f, (float) textW + 2.0f, sh), juce::Justification::centredLeft, false);
}
} // namespace scope
