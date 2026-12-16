/*
  ==============================================================================
    Biltroy Scope  -  Theme/ScopePlotStyle.h

    The shared plot component's look in Scope (kevin-jenkins/biltroy-bench-
    backlog#96): every colour, stroke and font from the Biltroy theme tokens.
  ==============================================================================
*/

#pragma once

#include "ScopeTheme.h"
#include "../../../PlugNspectrPost/Source/Views/Plot.h"

namespace scope::theme
{
inline pns::plot::PlotStyle plotStyle()
{
    namespace tk = ::biltroy::theme;
    const auto& pal = tk::palette::standard;
    pns::plot::PlotStyle s;
    s.background = colour (tk::colour::surface::window);
    s.well       = colour (tk::colour::surface::plotWell);
    s.wellBorder = colour (tk::colour::surface::plotWell);
    s.squareEdge = false;   // the rounded well is its own frame: no square edge over it
    s.wellRadius = (float) tk::size::radiusWell;
    s.grid       = colour (tk::colour::surface::grid);
    s.zeroLine   = colour (tk::colour::surface::zeroLine);
    s.tickLabel  = colour (tk::colour::text::axis);
    s.zeroLabel  = colour (tk::colour::text::secondary);
    s.tickFont   = font (tk::font::axis);

    s.pre        = colour (pal.pre);
    s.post       = colour (pal.post);
    s.reference  = colour (pal.reference);
    s.preAlpha   = 1.0f;
    s.preStroke  = tk::stroke::pre;
    s.postStroke = tk::stroke::post;
    s.referenceStroke = tk::stroke::reference;
    s.postFillAlpha = (float) ((pal.postFill >> 24) & 0xFFu) / 255.0f;   // the fill token's own opacity
    s.preFillAlpha  = 0.0f;
    s.glow = false;

    s.cursorLine      = colour (tk::colour::text::cursor);
    s.cursorBox       = colour (tk::colour::surface::tooltip);
    s.cursorBoxBorder = colour (tk::colour::surface::hairline);
    s.cursorText      = colour (tk::colour::text::primary);
    s.cursorTextDim   = colour (tk::colour::text::secondary);
    s.lockDot         = colour (tk::colour::text::cursor);
    s.cursorFont      = font (tk::font::legend);

    s.title         = colour (tk::colour::text::primary);
    s.titleDim      = colour (tk::colour::text::axis);
    s.titleFont     = font (tk::font::plotTitle);
    s.titleTechFont = font (tk::font::legend);
    s.legendText    = colour (tk::colour::text::secondary);
    s.legendFont    = font (tk::font::legend);
    s.markLine      = colour (tk::colour::text::axis);
    s.markText      = colour (tk::colour::text::secondary);
    return s;
}
} // namespace scope::theme
