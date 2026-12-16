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

namespace scope::theme
{
namespace tokens = ::biltroy::theme;

inline juce::Colour colour (std::uint32_t argb) noexcept { return juce::Colour (argb); }

// Sizes are CSS pixels in the mockups, so they map to JUCE's point height.
inline juce::Font font (const tokens::FontStyle& s)
{
    auto o = juce::FontOptions().withName (tokens::familyName (s.family)).withPointHeight (s.size);
    return juce::Font (s.weight >= 600 ? o.withStyle ("Bold") : o);
}
} // namespace scope::theme
