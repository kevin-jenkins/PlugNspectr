/*
  ==============================================================================
    Biltroy Scope  -  Theme/ThemeContrast.h

    WCAG 2 contrast between two opaque theme colours (0xAARRGGBB), so the
    theme's text and line pairs can be checked against their minimum ratios.
  ==============================================================================
*/

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace scope::theme
{
// One sRGB channel (0..255) in linear light.
inline double linearChannel (std::uint32_t c8) noexcept
{
    const double c = (double) c8 / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow ((c + 0.055) / 1.055, 2.4);
}

inline double relativeLuminance (std::uint32_t argb) noexcept
{
    return 0.2126 * linearChannel ((argb >> 16) & 0xffu)
         + 0.7152 * linearChannel ((argb >>  8) & 0xffu)
         + 0.0722 * linearChannel ( argb        & 0xffu);
}

// 1 (no contrast) to 21 (black on white), in either order.
inline double contrastRatio (std::uint32_t a, std::uint32_t b) noexcept
{
    const double la = relativeLuminance (a), lb = relativeLuminance (b);
    return (std::max (la, lb) + 0.05) / (std::min (la, lb) + 0.05);
}
} // namespace scope::theme
