#pragma once

#include <JuceHeader.h>
#include "Plot.h"
#include "Engines/Waveshaper.h"

#include <vector>

//==============================================================================
// The Waveform tab's curve: out of
// the plugin against into it, one dot per sample pair, on a square plot with
// both axes over the same range, so a plugin that leaves the sound alone
// draws the 45-degree diagonal (dashed, for reference).
//==============================================================================
namespace scope::waveshaper
{
// An amplitude as the axes show it: 1, 0.5, 0.25, 0.125, with a real minus sign.
juce::String amplitudeLabel (float v);

// A square plot centred in `area`: both axes -range..range.
scope::plot::Plot curvePlot (const scope::plot::PlotStyle& style, const scope::plot::PlotGeometry& geo,
                           juce::Rectangle<float> area, float range);

// The grid, the diagonal, then the points, inside the well.
// `dots`: each point's square, placed by dotAt.
void drawCurve (juce::Graphics& g, const scope::plot::Plot& p, const scope::plot::PlotStyle& style,
                const scope::plot::PlotGeometry& geo, const juce::RectangleList<float>& dots, float range);

// What the plot says instead, centred in it.
void drawMessage (juce::Graphics& g, const scope::plot::Plot& p, const scope::plot::PlotStyle& style,
                  const juce::String& text);

// A box for a note in one corner of the well (0 top left, 1 top right,
// 2 bottom left, 3 bottom right), and the note drawn in it.
juce::Rectangle<float> noteCorner (const scope::plot::Plot& p, const scope::plot::PlotStyle& style, int corner);
void drawNote (juce::Graphics& g, const scope::plot::PlotStyle& style, juce::Rectangle<float> box,
               const juce::String& text);

// The dot's centre for a point, as drawn.
juce::Point<float> dotAt (const scope::plot::Plot& p, const Point& pt, float range);

inline constexpr float kDot = 2.0f;   // a point's size, px
} // namespace scope::waveshaper
