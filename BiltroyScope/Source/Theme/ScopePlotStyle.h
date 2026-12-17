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

    // The LISTEN tabs' extras, from the tokens there are: no colour of their own.
    s.preAverage  = colour (pal.preAverage);             // steady lines, paler than the live curves
    s.postAverage = colour (pal.postAverage);
    s.averageAlpha = 1.0f;                               // opaque: at 75 % Pre Avg greys into Pre
    s.gainChange  = colour (pal.postAverage);            // the cut trace and cut pills: paler than Post's own line
    s.ceiling     = colour (pal.reference);              // the ceiling (clip) line
    s.warn        = colour (tk::colour::text::primary);   // a result worth acting on: bright, not amber (#95)
    s.panel       = colour (tk::colour::surface::tooltip);
    s.panelBorder = colour (tk::colour::surface::hairline);
    s.panelRadius = (float) tk::size::radiusWell;
    s.panelText   = colour (tk::colour::text::primary);
    s.chip        = colour (tk::colour::surface::tooltip);    // the mockup's measure boxes
    s.chipBorder  = colour (tk::colour::surface::hairline);
    s.chipRadius  = (float) tk::size::radiusWell;
    s.highlight   = colour (pal.post);                       // a value that just changed: off the chips' cream
    s.scrim       = colour (tk::colour::surface::plotWell);
    s.readout       = colour (tk::colour::surface::tooltip);
    s.readoutBorder = colour (tk::colour::surface::hairline);
    s.threshold     = colour (tk::colour::surface::zeroLine);
    s.valueFont   = font (tk::font::measure);
    s.messageFont = font (tk::font::body);

    // The tabs' own controls: the mockups' segmented groups and plain buttons.
    pns::plot::ToolbarStyle bar;
    bar.fill          = colour (tk::colour::surface::control);
    bar.border        = colour (tk::colour::surface::hairline);
    bar.selected      = colour (tk::colour::selection::segment);
    bar.text          = colour (tk::colour::text::secondary);
    bar.textSelected  = colour (tk::colour::text::primary);
    bar.font          = font (tk::font::control);
    bar.radius        = (float) tk::size::radiusControl;
    bar.segmentRadius = (float) tk::size::radiusSegment;
    s.toolbar = bar;
    return s;
}
} // namespace scope::theme
