/*
  ==============================================================================
    Plot.h  -  the shared plot component (kevin-jenkins/biltroy-bench-backlog#96)

    One painter for every graph: the well, the grid and its tick labels, the
    series (Pre, Post with its fill, the stored reference), legend, marks and
    the cursor with its readout box. A view describes its plot (area, axes,
    ticks, geometry) and hands its data over; the look comes from a PlotStyle
    value, built from the Biltroy theme.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include <array>
#include "PlotAxis.h"

namespace pns::plot
{
//==============================================================================
// The look: colours, strokes and fonts. Scope builds it from the Biltroy
// theme tokens (scope::theme::plotStyle()).
struct PlotStyle
{
    juce::Colour background, well, wellBorder;
    float        wellRadius = 8.0f;
    juce::Colour grid, zeroLine, tickLabel, zeroLabel;
    juce::Font   tickFont { juce::FontOptions() };

    juce::Colour pre, post, reference;
    juce::Colour second;                       // a second live curve beside Post's (EQ curve's R, Side)
    // The EQ curve's family by drive level (#62), quietest to loudest: a
    // curve per level, each told from the others in every palette.
    std::array<juce::Colour, 5> levels;
    float preAlpha = 1.0f;                     // the Pre line's opacity
    float preStroke = 1.0f, postStroke = 2.0f, referenceStroke = 1.0f;
    float postFillAlpha = 0.10f, preFillAlpha = 0.05f;
    bool  glow = true;                         // a soft halo under the Post line

    juce::Colour cursorLine, cursorBox, cursorBoxBorder, cursorText, cursorTextDim, lockDot;
    juce::Font   cursorFont { juce::FontOptions() };

    juce::Colour title, titleDim, legendText, markLine, markText;
    juce::Font   titleFont { juce::FontOptions() }, titleTechFont { juce::FontOptions() }, legendFont { juce::FontOptions() };

    // What the LISTEN tabs draw beyond Pre and Post: long-term averages, the
    // gain-change trace and cut pills, the ceiling (clip) line, a result worth
    // acting on, and the floating panels (legend, readouts) over a plot.
    juce::Colour preAverage, postAverage, gainChange, ceiling, warn;
    float        averageAlpha = 1.0f;   // the averages' opacity over the well
    juce::Colour panel, panelBorder, panelText;
    float        panelRadius = 6.0f;
    // Readout chips (a label over a big value), and the cover over a plot with
    // nothing to show (opaque: each view lays it on at its own strength).
    juce::Colour chip, chipBorder, highlight, scrim;   // highlight: a value that just changed
    // A readout table's box, and a line where a scale changes meaning.
    juce::Colour readout, readoutBorder, threshold;
    float        chipRadius = 8.0f;
    juce::Font   valueFont { juce::FontOptions() }, messageFont { juce::FontOptions() };
};

//==============================================================================
// Where a view puts things in its plot: margins round the well and the tick
// labels' places. Belongs to the view, not the look.
struct PlotGeometry
{
    float marginL = 44.0f, marginR = 12.0f, marginT = 10.0f, marginB = 24.0f;
    bool  dottedGrid = true;
    float xLabelGap = 3.0f, xLabelH = 14.0f, xLabelW = 28.0f;
    float yLabelInset = 2.0f, yLabelPad = 5.0f, yLabelH = 14.0f;
    bool  truncateLabelY = false;   // label y from (int) rather than rounding
    bool  zeroLabelBright = true;   // the 0 label in zeroLabel, not tickLabel
};

// dash picks one of kNumDashes patterns for a dashed item (0: the reference's
// own); stored curves in one colour are told apart by it.
struct LegendItem { juce::String name; juce::Colour colour; bool dashed = false; int dash = 0; };
constexpr int kNumDashes = 5;   // four slots, past a tab's own reference line

class Plot
{
public:
    Plot (const PlotStyle& s, const PlotGeometry& geo, juce::Rectangle<float> area, Axis xAxis, Axis yAxis);

    juce::Rectangle<float> rect() const noexcept { return m_rect; }
    juce::Rectangle<float> area() const noexcept { return m_area; }
    bool  isValid() const noexcept { return m_rect.getWidth() > 0.0f && m_rect.getHeight() > 0.0f; }
    float x (double v) const { return m_x.toPixel (v, m_rect.getX(), m_rect.getRight()); }
    float y (double v) const { return m_y.toPixel (v, m_rect.getBottom(), m_rect.getY()); }
    double xValueAt (float px) const { return m_x.fromPixel (px, m_rect.getX(), m_rect.getRight()); }
    bool  contains (juce::Point<float> p) const { return p.x >= m_rect.getX() && p.x <= m_rect.getRight() && p.y >= m_rect.getY() && p.y <= m_rect.getBottom(); }
    const Axis& xAxis() const noexcept { return m_x; }
    const Axis& yAxis() const noexcept { return m_y; }
    double yValueAt (float py) const { return m_y.fromPixel (py, m_rect.getBottom(), m_rect.getY()); }
    // A zoomed axis (#57) puts values past the well's edges: the series
    // strokes and fills below clip to the well then.
    bool  zoomed() const noexcept { return ! m_x.clamp || ! m_y.clamp; }
    // For a scope: what's drawn in it is clipped to the well while zoomed.
    struct WellClip
    {
        WellClip (const Plot& p, juce::Graphics& g) : save (g) { if (p.zoomed()) p.clipToWell (g); }
        juce::Graphics::ScopedSaveState save;
    };

    void drawWell    (juce::Graphics&) const;
    // For views that draw inside the well themselves. The rounded well keeps
    // everything inside it: clipToWell clips to its rounded shape (wrap in a ScopedSaveState), and
    // lineRow moves a horizontal line on the bottom edge one row up, and
    // lineCol a vertical line on the right edge one column left.
    void clipToWell  (juce::Graphics&) const;
    int  lineRow     (float y) const;
    int  lineCol     (float x) const;
    // A curve's y kept half its stroke (`width`) inside the well, so one
    // clamped to the floor or the top is drawn whole (#134); y as it is in a
    // well too short for the stroke.
    float yInWell    (float y, float width) const;
    // The grids' lines stay inside the well (lineCol / lineRow on its edges).
    void drawXGrid   (juce::Graphics&, const std::vector<Tick>&) const;
    void drawYGrid   (juce::Graphics&, const std::vector<Tick>&) const;   // 0 gets the zero line
    void drawTitle   (juce::Graphics&, const juce::String& plain, const juce::String& tech) const;   // at the area's top
    void drawTitle   (juce::Graphics&, juce::Rectangle<float> r, const juce::String& plain, const juce::String& tech) const;   // centred in r
    void drawLegend  (juce::Graphics&, const std::vector<LegendItem>&) const;   // top right, inside the well
    // The same, right-aligned in a row of the caller's (a plot's header, say),
    // and the width it needs there.
    void  drawLegend  (juce::Graphics&, const std::vector<LegendItem>&, juce::Rectangle<float> row) const;
    float legendWidth (const std::vector<LegendItem>&) const;
    // Where drawLegend (top right, inside the well) puts the items: labels a
    // view draws in the well keep clear of it. Empty with no items.
    juce::Rectangle<float> legendBounds (const std::vector<LegendItem>&) const;
    void drawMark    (juce::Graphics&, double xValue, const juce::String& label) const;   // dashed vertical line
    void drawFrostedPanel (juce::Graphics&, juce::Rectangle<float>) const;   // a floating panel over the plot: legend, readout
    void drawZoomBand (juce::Graphics&, juce::Rectangle<float>) const;       // the rectangle being dragged to zoom (#57)
    // While zoomed (#57), the well says so and how to go back (#161): a zoom
    // the wheel made by chance otherwise reads as the data itself. Bottom
    // left in the well, on a frosted panel, moved up past anything a view
    // draws there (keepClear); where it started if no room is left above
    // them. Empty when not zoomed.
    static constexpr const char* kZoomNote = "Zoomed - double-click to reset";
    juce::Rectangle<float> zoomNoteBox (const std::vector<juce::Rectangle<float>>& keepClear) const;
    void drawZoomNote (juce::Graphics&, juce::Rectangle<float> box) const;

    // Series
    void strokePre       (juce::Graphics&, const juce::Path&) const;
    void strokePost      (juce::Graphics&, const juce::Path&) const;
    void strokeReference (juce::Graphics&, const juce::Path&) const;   // dashed
    void strokeReference (juce::Graphics&, const juce::Path&, juce::Colour, int dash = 0) const;   // dashed, in its own colour and pattern
    void strokeLine      (juce::Graphics&, const juce::Path&, juce::Colour, float width, bool glow) const;
    void fillUnder       (juce::Graphics&, const juce::Path&, juce::Colour, float alpha) const;

    // The cursor: a hairline across the well, a dot per series, and the readout
    // box beside it, which flips to the left when it would pass flipRight and
    // never starts left of `left` (the plot's own left edge when drawn).
    struct CursorDot { float y; juce::Colour colour; };
    static constexpr float kCursorDot = 6.0f;   // a cursor dot's diameter
    // The line is clipped to the well and, at a rounded well's right edge,
    // drawn on its last column; the dots are drawn whole, on the line.
    void drawCursorLine (juce::Graphics&, float cx, const std::vector<CursorDot>&) const;
    // The dots alone, for a view that places them itself.
    void drawCursorDots (juce::Graphics&, float cx, const std::vector<CursorDot>&) const;
    juce::Rectangle<float> drawCursorBox (juce::Graphics&, float cx, float top, float boxW,
                                          const juce::StringArray& rows, bool locked, float flipRight) const;
    static juce::Rectangle<float> cursorBoxBounds (float cx, float top, float boxW, int rows, float flipRight, float left);

private:
    const PlotStyle&       m_style;
    PlotGeometry           m_geo;
    juce::Rectangle<float> m_area, m_rect;
    Axis                   m_x, m_y;
};

//==============================================================================
// A curve's path from samples at x values: points that land in one pixel
// column become one (or two, for MinMax) points, so a 64k-point curve costs
// a few thousand segments. A weight under minWeight breaks the line there.
// inset: the stroke's width, so a curve on the axis's end (clamped to it, or
// on a zoomed axis's edge) is drawn whole, half its width inside the well
// (yInWell, #153); past a zoomed edge, it runs on and the well clips it.
template <typename XOf, typename VOf, typename WOf>
juce::Path curvePath (const Plot& p, int count, XOf&& xValueOf, VOf&& valueOf, WOf&& weightOf,
                      Reduce mode, double minWeight = -1.0, float inset = 0.0f)
{
    juce::Path path;
    bool started = false;
    const auto& ya = p.yAxis();
    const double vlo = juce::jmin (ya.lo, ya.hi), vhi = juce::jmax (ya.lo, ya.hi);
    ColumnReducer r;
    auto emit = [&] (float x, double v, double w)
    {
        // On a zoomed level axis the line runs on past the well, which clips it.
        const float yy = ya.clamp          ? p.yInWell (p.y (juce::jlimit (vlo, vhi, v)), inset)
                       : v >= vlo && v <= vhi ? p.yInWell (p.y (v), inset) : p.y (v);
        if (w < minWeight) started = false;
        else if (! started) { path.startNewSubPath (x, yy); started = true; }
        else                  path.lineTo (x, yy);
    };
    // Points off the x axis are left out; on a zoomed one, the last before it
    // and the first after it are kept, so the line reaches the well's edges.
    const double xlo = juce::jmin (p.xAxis().lo, p.xAxis().hi), xhi = juce::jmax (p.xAxis().lo, p.xAxis().hi);
    const bool edges = ! p.xAxis().clamp;
    int before = -1;
    for (int i = 0; i < count; ++i)
    {
        const double xv = xValueOf (i);
        if (xv < xlo) { before = i; continue; }
        if (edges && before >= 0)
        {
            r.add (p.x (xValueOf (before)), valueOf (before), weightOf (before), mode, emit);
            before = -1;
        }
        if (xv > xhi)
        {
            if (edges) r.add (p.x (xv), valueOf (i), weightOf (i), mode, emit);
            break;
        }
        r.add (p.x (xv), valueOf (i), weightOf (i), mode, emit);
    }
    r.flush (mode, emit);
    return path;
}
} // namespace pns::plot
