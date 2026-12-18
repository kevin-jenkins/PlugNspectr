/*
  ==============================================================================
    Biltroy Scope  -  Frame/ScopeBrand.h

    The Biltroy monogram, drawn from its SVGs (theme/brand, embedded at
    build time) as vector paths, so it stays sharp at any size: the small
    cut up to 32 physical px tall, the master above. Each SVG's two paths
    are filled from the theme: the letter in text.primary, the waveform in
    accent.brand.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "BiltroyScopeArt.h"
#include "../Theme/ScopeTheme.h"

namespace scope::brand
{
struct Mark
{
    juce::Path letter, wave;
    juce::Rectangle<float> viewBox;
    bool isValid() const { return ! letter.isEmpty() && ! wave.isEmpty() && ! viewBox.isEmpty(); }
    float widthFor (float height) const { return isValid() ? height * viewBox.getWidth() / viewBox.getHeight() : 0.0f; }
};

// One cut of the mark, parsed from its SVG.
inline Mark parseMark (const char* svg, int size)
{
    Mark k;
    const auto xml = juce::parseXML (juce::String::fromUTF8 (svg, size));
    if (xml == nullptr) return k;
    const auto vb = juce::StringArray::fromTokens (xml->getStringAttribute ("viewBox"), " ,", "");
    if (vb.size() == 4)
        k.viewBox = { vb[0].getFloatValue(), vb[1].getFloatValue(), vb[2].getFloatValue(), vb[3].getFloatValue() };
    for (auto* e : xml->getChildWithTagNameIterator ("path"))
    {
        auto path = juce::Drawable::parseSVGPath (e->getStringAttribute ("d"));
        path.setUsingNonZeroWinding (e->getStringAttribute ("fill-rule") != "evenodd");
        const auto id = e->getStringAttribute ("id");
        if (id == "letter") k.letter = path;
        else if (id == "wave") k.wave = path;
    }
    return k;
}

// The master cut, for large sizes.
inline const Mark& masterMark()
{
    static const Mark m = parseMark (BiltroyScopeArt::biltroymark_svg, BiltroyScopeArt::biltroymark_svgSize);
    return m;
}

// The small cut: larger counters and slimmer bars, so it stays legible at 16-24 px.
inline const Mark& smallMark()
{
    static const Mark m = parseMark (BiltroyScopeArt::biltroymarksmall_svg, BiltroyScopeArt::biltroymarksmall_svgSize);
    return m;
}

// Drawn taller than this, in physical pixels, the mark is the master cut.
inline constexpr float smallMarkMaxPx = 32.0f;

inline const Mark& markFor (float physicalHeight)
{
    return physicalHeight > smallMarkMaxPx ? masterMark() : smallMark();
}

// Both cuts share one 4:3 frame, so layout sizes the mark from either.
inline const Mark& mark() { return smallMark(); }

// Fills `m` into `area`, keeping its proportions, placed by `placement`.
inline void drawMark (juce::Graphics& g, const Mark& m, juce::Rectangle<float> area, juce::RectanglePlacement placement)
{
    namespace tk = ::biltroy::theme;
    if (! m.isValid()) return;
    const auto t = placement.getTransformToFit (m.viewBox, area);
    g.setColour (theme::colour (tk::colour::text::primary));
    g.fillPath (m.letter, t);
    g.setColour (theme::colour (tk::colour::accent::brand));
    g.fillPath (m.wave, t);
}

// Fills the mark into `area`: the cut that suits its height on the screen.
inline void drawMark (juce::Graphics& g, juce::Rectangle<float> area, juce::RectanglePlacement placement)
{
    const float physical = area.getHeight() * g.getInternalContext().getPhysicalPixelScaleFactor();
    drawMark (g, markFor (physical), area, placement);
}

// A window's title bar: the bar and its hairline, then the mark, `markH`
// tall, and "Scope" in `logo`. The main window and the small panel share it.
inline void drawTitleBar (juce::Graphics& g, juce::Rectangle<int> bar, juce::Rectangle<int> logo, float markH)
{
    namespace tk = ::biltroy::theme;
    g.setColour (theme::colour (tk::colour::surface::bar));
    g.fillRect (bar);
    g.setColour (theme::colour (tk::colour::surface::hairline));
    g.fillRect (bar.withTop (bar.getBottom() - tk::size::hairline));

    const float markW = mark().widthFor (markH);
    const auto  area  = logo.toFloat();
    drawMark (g, { area.getX(), area.getCentreY() - markH * 0.5f, markW, markH }, juce::RectanglePlacement::centred);
    g.setColour (theme::colour (tk::colour::text::primary));
    g.setFont (theme::font (tk::font::productName));
    g.drawText ("Scope", area.withTrimmedLeft (markW + (float) tk::size::logoGap), juce::Justification::centredLeft, false);
}
} // namespace scope::brand
