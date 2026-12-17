/*
  ==============================================================================
    Plot.h  -  the shared plot component (kevin-jenkins/biltroy-bench-backlog#96)

    One painter for every graph: the well, the grid and its tick labels, the
    series (Pre, Post with its fill, the stored reference), legend, marks and
    the cursor with its readout box. A view describes its plot (area, axes,
    ticks, geometry) and hands its data over; the look comes from a PlotStyle
    value, so the same view draws 1.x's look in PlugNspectr Post and the Biltroy
    theme in Scope without a second code path.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PlotAxis.h"

namespace pns::plot
{
//==============================================================================
// The look: colours, strokes and fonts. classic() is PlugNspectr 1.x; Scope
// builds its own from the Biltroy theme tokens.
struct PlotStyle
{
    juce::Colour background, well, wellBorder;
    float        wellRadius = 8.0f;
    bool         squareEdge = true;    // 1.x's square 1 px edge over the well; off, the rounded well is its own frame
    juce::Colour grid, zeroLine, tickLabel, zeroLabel;
    juce::Font   tickFont { juce::FontOptions() };

    juce::Colour pre, post, reference;
    juce::Colour second;                       // a second live curve beside Post's (EQ curve's R, Side)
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

    static PlotStyle classic();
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
    bool  outline = false;          // a square outline over the well, after the curves
    bool  zeroLine = true;          // a 0 tick gets the zero line; off, it is an ordinary grid line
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

    void drawWell    (juce::Graphics&) const;
    // For views that draw inside the well themselves. 1.x's square-edged card
    // lets lines sit on its edge; a rounded well keeps everything inside it:
    // clipToWell clips to its rounded shape (wrap in a ScopedSaveState), and
    // lineRow moves a horizontal line on the bottom edge one row up, and
    // lineCol a vertical line on the right edge one column left.
    void clipToWell  (juce::Graphics&) const;
    int  lineRow     (float y) const;
    int  lineCol     (float x) const;
    // A curve's y kept half its stroke (`width`) inside a rounded well, so one
    // clamped to the floor or the top is drawn whole (#134); y as it is in the
    // square-edged style, or in a well too short for the stroke.
    float yInWell    (float y, float width) const;
    // The grids' lines stay inside the well (lineCol / lineRow on its edges).
    void drawXGrid   (juce::Graphics&, const std::vector<Tick>&) const;
    void drawYGrid   (juce::Graphics&, const std::vector<Tick>&) const;   // 0 gets the zero line
    void drawOutline (juce::Graphics&) const;                             // when the geometry asks for it
    void drawTitle   (juce::Graphics&, const juce::String& plain, const juce::String& tech) const;   // at the area's top
    void drawTitle   (juce::Graphics&, juce::Rectangle<float> r, const juce::String& plain, const juce::String& tech) const;   // centred in r
    void drawLegend  (juce::Graphics&, const std::vector<LegendItem>&) const;   // top right, inside the well
    // The same, right-aligned in a row of the caller's (a plot's header, say),
    // and the width it needs there.
    void  drawLegend  (juce::Graphics&, const std::vector<LegendItem>&, juce::Rectangle<float> row) const;
    float legendWidth (const std::vector<LegendItem>&) const;
    void drawMark    (juce::Graphics&, double xValue, const juce::String& label) const;   // dashed vertical line
    void drawFrostedPanel (juce::Graphics&, juce::Rectangle<float>) const;   // a floating panel over the plot: legend, readout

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
template <typename XOf, typename VOf, typename WOf>
juce::Path curvePath (const Plot& p, int count, XOf&& xValueOf, VOf&& valueOf, WOf&& weightOf,
                      Reduce mode, double minWeight = -1.0)
{
    juce::Path path;
    bool started = false;
    const auto& ya = p.yAxis();
    const double vlo = juce::jmin (ya.lo, ya.hi), vhi = juce::jmax (ya.lo, ya.hi);
    const float  top = p.rect().getY(), bottom = p.rect().getBottom();
    ColumnReducer r;
    auto emit = [&] (float x, double v, double w)
    {
        const float yy = juce::jlimit (top, bottom, p.y (juce::jlimit (vlo, vhi, v)));
        if (w < minWeight) started = false;
        else if (! started) { path.startNewSubPath (x, yy); started = true; }
        else                  path.lineTo (x, yy);
    };
    for (int i = 0; i < count; ++i)
    {
        const double xv = xValueOf (i);
        if (xv < juce::jmin (p.xAxis().lo, p.xAxis().hi)) continue;
        if (xv > juce::jmax (p.xAxis().lo, p.xAxis().hi)) break;
        r.add (p.x (xv), valueOf (i), weightOf (i), mode, emit);
    }
    r.flush (mode, emit);
    return path;
}
} // namespace pns::plot
