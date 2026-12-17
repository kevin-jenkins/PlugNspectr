#include "WaveshaperPlot.h"

#include <cmath>

namespace pns::waveshaper
{
namespace
{
const juce::String kMinus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));

// -range, its half, 0, its half, range; the edges labelled but unlined (a
// line there would square off the well's rounded corners). The input axis
// leaves -range to the output's: both would meet in the corner.
struct Ticks { std::vector<pns::plot::Tick> lines, edges; };
Ticks ticks (float range, bool lowEdge)
{
    Ticks t;
    for (const float v : { -range, -range * 0.5f, 0.0f, range * 0.5f, range })
    {
        if (std::abs (v) != range)    t.lines.push_back ({ (double) v, amplitudeLabel (v) });
        else if (lowEdge || v > 0.0f) t.edges.push_back ({ (double) v, amplitudeLabel (v) });
    }
    return t;
}

void drawGrid (juce::Graphics& g, const pns::plot::Plot& p, const pns::plot::PlotStyle& style,
               const pns::plot::PlotGeometry& geo, float range)
{
    const auto in = ticks (range, false), out = ticks (range, true);
    p.drawXGrid (g, in.lines);
    p.drawYGrid (g, out.lines);
    auto labelsOnly = style;
    labelsOnly.grid = juce::Colours::transparentBlack;
    const pns::plot::Plot edges (labelsOnly, geo, p.area(), p.xAxis(), p.yAxis());
    edges.drawXGrid (g, in.edges);
    edges.drawYGrid (g, out.edges);
}
} // namespace

juce::String amplitudeLabel (float v)
{
    const juce::String t = juce::String (std::abs (v), 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    return (v < 0.0f && t != "0" ? kMinus : juce::String()) + t;
}

pns::plot::Plot curvePlot (const pns::plot::PlotStyle& style, const pns::plot::PlotGeometry& geo,
                           juce::Rectangle<float> area, float range)
{
    const float side = juce::jmax (0.0f, juce::jmin (area.getWidth()  - geo.marginL - geo.marginR,
                                                     area.getHeight() - geo.marginT - geo.marginB));
    const auto square = area.withSizeKeepingCentre (side + geo.marginL + geo.marginR, side + geo.marginT + geo.marginB);
    const auto axis = pns::plot::Axis::linear (-range, range);
    return { style, geo, square, axis, axis };
}

juce::Point<float> dotAt (const pns::plot::Plot& p, const Point& pt, float range)
{
    return { p.x (juce::jlimit (-range, range, pt.in)), p.y (juce::jlimit (-range, range, pt.out)) };
}

void drawCurve (juce::Graphics& g, const pns::plot::Plot& p, const pns::plot::PlotStyle& style,
                const pns::plot::PlotGeometry& geo, const juce::RectangleList<float>& dots, float range)
{
    p.drawWell (g);
    drawGrid (g, p, style, geo, range);
    juce::Graphics::ScopedSaveState clip (g);
    p.clipToWell (g);
    juce::Path diagonal;
    diagonal.startNewSubPath (p.x (-range), p.y (-range));
    diagonal.lineTo (p.x (range), p.y (range));
    p.strokeReference (g, diagonal);
    g.setColour (style.post);   // one fill for every dot
    g.fillRectList (dots);
}

void drawMessage (juce::Graphics& g, const pns::plot::Plot& p, const pns::plot::PlotStyle& style,
                  const juce::String& text)
{
    g.setFont (style.legendFont.withHeight (style.legendFont.getHeight() + 2.0f));
    g.setColour (style.legendText);
    g.drawFittedText (text, p.rect().toNearestInt().reduced (12), juce::Justification::centred, 3);
}
void drawNote (juce::Graphics& g, const pns::plot::Plot& p, const pns::plot::PlotStyle& style,
               const juce::String& text)
{
    auto box = p.rect().reduced (10.0f, 8.0f).removeFromTop (style.legendFont.getHeight() * 2.6f);
    g.setColour (style.background.withAlpha (0.85f));
    g.fillRoundedRectangle (box, 4.0f);
    g.setFont (style.legendFont);
    g.setColour (style.legendText);
    g.drawFittedText (text, box.toNearestInt().reduced (6, 2), juce::Justification::centred, 2);
}
} // namespace pns::waveshaper
