/*
  ==============================================================================
    Biltroy Scope  -  Frame/ScopeBrand.h

    The Biltroy monogram, drawn from its small-size SVG (theme/brand/
    biltroy-mark-small.svg, embedded at build time) as vector paths, so it
    stays sharp at any size. The SVG's two paths are filled from the theme:
    the letter in text.primary, the waveform in accent.brand.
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

// Parsed once, from the embedded SVG.
inline const Mark& mark()
{
    static const Mark m = []
    {
        Mark k;
        const auto xml = juce::parseXML (juce::String::fromUTF8 (BiltroyScopeArt::biltroymarksmall_svg,
                                                                 BiltroyScopeArt::biltroymarksmall_svgSize));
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
    }();
    return m;
}

// Fills the mark into `area`, keeping its proportions, placed by `placement`.
inline void drawMark (juce::Graphics& g, juce::Rectangle<float> area, juce::RectanglePlacement placement)
{
    namespace tk = ::biltroy::theme;
    const auto& m = mark();
    if (! m.isValid()) return;
    const auto t = placement.getTransformToFit (m.viewBox, area);
    g.setColour (theme::colour (tk::colour::text::primary));
    g.fillPath (m.letter, t);
    g.setColour (theme::colour (tk::colour::accent::brand));
    g.fillPath (m.wave, t);
}
} // namespace scope::brand
