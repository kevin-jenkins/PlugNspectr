/*
  ==============================================================================
    Biltroy Scope  -  Theme/ScopeTheme.h

    The Biltroy theme in JUCE terms. Every colour, font, size and stroke Scope
    draws with comes from the tokens in theme/biltroy-theme.json, generated
    into BiltroyThemeTokens.h; this header only turns them into JUCE types.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "BiltroyThemeTokens.h"
#include "BiltroyThemeFonts.h"   // the embedded typefaces (theme/fonts)

namespace scope::theme
{
namespace tokens = ::biltroy::theme;

inline juce::Colour colour (std::uint32_t argb) noexcept { return juce::Colour (argb); }

// Registers the embedded Inter and Bebas Neue with JUCE, once, for the life of
// the process, so a font asked for by family name finds them. Weights the
// variable font doesn't name come out as JUCE's synthetic bold.
inline void registerFonts()
{
    static const juce::Typeface::Ptr faces[] = {
        juce::Typeface::createSystemTypefaceFor (BiltroyThemeFonts::InterVariable_ttf,
                                                 (size_t) BiltroyThemeFonts::InterVariable_ttfSize),
        juce::Typeface::createSystemTypefaceFor (BiltroyThemeFonts::BebasNeueRegular_ttf,
                                                 (size_t) BiltroyThemeFonts::BebasNeueRegular_ttfSize) };
    juce::ignoreUnused (faces);
}

// Sizes are CSS pixels in the mockups, so they map to JUCE's point height.
inline juce::Font font (const tokens::FontStyle& s)
{
    registerFonts();
    auto o = juce::FontOptions().withName (tokens::familyName (s.family)).withPointHeight (s.size);
    return juce::Font (s.weight >= 600 ? o.withStyle ("Bold") : o);
}

// A line of text's width in f, as drawn.
inline int textWidth (const juce::Font& f, const juce::String& t)
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, t, 0.0f, 0.0f);
    return (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
}

// The spaced middle dot that separates the parts of a line of text.
inline const juce::String& separatorDot()
{
    static const juce::String dot = juce::String::fromUTF8 ("  \xc2\xb7  ");
    return dot;
}
} // namespace scope::theme
