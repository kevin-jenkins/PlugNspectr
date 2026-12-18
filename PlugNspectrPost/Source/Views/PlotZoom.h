/*
  ==============================================================================
    PlotZoom.h  -  zoom on the shared plot component
                   (kevin-jenkins/biltroy-bench-backlog#57)

    One per plot: drag a rectangle in the well to zoom to it, turn the wheel
    over the well (both axes) or over an axis's labels (that axis alone), and
    double-click to go back to the plot's own range. Each view keeps its own
    automatic range and asks x() and y() for the axes to draw with: those
    are that range where not zoomed, so a plot no one zooms draws exactly as
    it did. A zoomed range is kept in values and held inside the automatic
    range, so it stays on what the user picked while the data moves.
  ==============================================================================
*/

#pragma once

#include "Plot.h"
#include <array>
#include <optional>

namespace pns::plot
{
class Zoom
{
public:
    static constexpr float  kDragPx  = 4.0f;     // a press moving less is a click
    // The narrowest zoom, as a fraction of the automatic range: 500 times
    // in, where a three-decimal label still tells the ticks apart.
    static constexpr double kMinSpan = 2.0e-3;

    // The axes to draw with, given the plot's own (automatic) ones.
    Axis x (const Axis& autoX) const { m_autoX = autoX; return apply (m_x, autoX, 0.0); }
    Axis y (const Axis& autoY) const { m_autoY = autoY; return apply (m_y, autoY, m_minSpanY); }
    bool zoomed() const noexcept { return m_x.has_value() || m_y.has_value(); }
    bool xZoomed() const noexcept { return m_x.has_value(); }
    // An x axis of categories (Harmonics' H2..H8) isn't zoomed: the level is.
    void fixX() { m_fixX = true; m_x.reset(); }
    // A value scale whose ends mean something (Stereo's correlation, -1..1) isn't either.
    void fixY() { m_fixY = true; m_y.reset(); }
    // The narrowest level range, in the axis's own values (a linear axis),
    // past kMinSpan's fraction of it: a scale read in whole units (Harmonics'
    // dB) zoomed to a fraction of one shows nothing but bars past its top. A
    // drag narrower than this zooms to it about the same centre, the wheel
    // about the pointer; a held range the automatic one has since cut
    // narrower is drawn unzoomed, and held, like any other.
    void setMinSpanY (double values) { m_minSpanY = values; }

    // Back to the automatic range; true if that changed anything.
    bool reset()
    {
        const bool was = zoomed() || m_band;
        m_x.reset(); m_y.reset(); m_pressed = m_band = false;
        return was;
    }
    // Ranges set directly (a test, a linked panel). An empty optional is the
    // automatic range.
    void setX (std::optional<std::pair<double, double>> r) { m_x = r; }
    void setY (std::optional<std::pair<double, double>> r) { m_y = r; }
    std::optional<std::pair<double, double>> xRange() const { return m_x; }

    //==========================================================================
    // The mouse, on a plot drawn with x() and y(). Each returns true when the
    // view should repaint.
    bool down (juce::Point<float> p, const Plot& plot)
    {
        m_pressed = plot.isValid() && plot.contains (p);
        m_band = false;
        m_from = m_to = p;
        return false;
    }
    // A press that moves becomes a rectangle; the view's click (a cursor lock)
    // is then undone: started() says it just did.
    bool drag (juce::Point<float> p)
    {
        if (! m_pressed) return false;
        m_to = p;
        m_started = ! m_band && m_from.getDistanceFrom (p) >= kDragPx;
        if (m_started) m_band = true;
        return m_band;
    }
    bool started() const noexcept { return m_started; }
    bool dragging() const noexcept { return m_band; }
    // Zooms to the rectangle: on an axis it spans less than kDragPx, it
    // doesn't (a flat rectangle zooms the x axis alone).
    bool up (juce::Point<float> p, const Plot& plot)
    {
        const bool band = m_band;
        m_pressed = m_band = m_started = false;
        if (! band) return false;
        m_to = p;
        const auto r = juce::Rectangle<float> (m_from, m_to).getIntersection (plot.rect());
        if (r.getWidth() >= kDragPx && ! m_fixX)
            m_x = within (m_autoX, sorted (plot.xValueAt (r.getX()), plot.xValueAt (r.getRight())), m_x, 0.0);
        if (r.getHeight() >= kDragPx && ! m_fixY)
            m_y = within (m_autoY, sorted (plot.yValueAt (r.getBottom()), plot.yValueAt (r.getY())), m_y, m_minSpanY);
        return true;
    }
    bool cancel()
    {
        const bool band = m_band;
        m_pressed = m_band = m_started = false;
        return band;
    }

    // Each notch in (a Windows wheel's 0.23), about 20 % narrower about the
    // pointer; out, wider, back to the automatic range at most. A reversed
    // wheel (natural scrolling) turns the other way, as JUCE's sliders do.
    bool wheel (juce::Point<float> p, const juce::MouseWheelDetails& w, const Plot& plot)
    {
        if (! plot.isValid() || w.deltaY == 0.0f) return false;
        const auto r = plot.rect(), a = plot.area();
        const bool inX = p.x >= r.getX() && p.x <= r.getRight();
        const bool inY = p.y >= r.getY() && p.y <= r.getBottom();
        const bool well  = inX && inY;
        const bool xBand = inX && p.y > r.getBottom() && p.y <= a.getBottom();   // the x axis's labels
        const bool yBand = inY && p.x < r.getX()      && p.x >= a.getX();        // the y axis's labels
        if (! (well || xBand || yBand)) return false;
        const double dy = (double) (w.isReversed ? -w.deltaY : w.deltaY);
        const double f = juce::jlimit (0.25, 4.0, std::exp (-dy));
        const auto before = std::make_pair (m_x, m_y);
        if ((well || xBand) && ! m_fixX)
            m_x = scaled (plot.xAxis(), m_autoX, plot.xAxis().toUnit (plot.xValueAt (p.x)), f, m_x, 0.0);
        if ((well || yBand) && ! m_fixY)
            m_y = scaled (plot.yAxis(), m_autoY, plot.yAxis().toUnit (plot.yValueAt (p.y)), f, m_y, m_minSpanY);
        return before != std::make_pair (m_x, m_y);
    }

    // In the well or on an axis's labels: back to the automatic range.
    bool doubleClick (juce::Point<float> p, const Plot& plot)
    {
        if (! plot.isValid() || ! plot.area().contains (p)) return false;
        cancel();
        const bool was = zoomed();
        m_x.reset(); m_y.reset();
        return was;
    }

    void drawBand (juce::Graphics& g, const Plot& plot) const
    {
        if (m_band) plot.drawZoomBand (g, juce::Rectangle<float> (m_from, m_to));
    }
    // The zoomed note (#161) in plot, clear of keepClear; noteBox() is where
    // it was last drawn (empty: not zoomed then).
    void drawNote (juce::Graphics& g, const Plot& plot, const std::vector<juce::Rectangle<float>>& keepClear = {}) const
    {
        m_noteBox = plot.zoomNoteBox (keepClear);
        plot.drawZoomNote (g, m_noteBox);
    }
    juce::Rectangle<float> noteBox() const noexcept { return m_noteBox; }

private:
    using Range = std::pair<double, double>;   // low, high

    static Range sorted (double a, double b) { return { juce::jmin (a, b), juce::jmax (a, b) }; }
    // Narrower than a minimum, past rounding (a range widened to it exactly
    // is not).
    static bool narrower (const Range& r, double minValues)
    {
        return minValues > 0.0 && r.second - r.first < minValues * (1.0 - 1.0e-9);
    }

    // The range inside the automatic one; none if it covers all of it, or
    // is too narrow to draw (then the zoom stays as it was): under kMinSpan
    // of the automatic range, or under minValues. With grow (a drag, the
    // wheel), a range under minValues is widened to it about its centre,
    // inside the automatic range, instead.
    static std::optional<Range> within (const Axis& a, Range r, std::optional<Range> keep, double minValues, bool grow = true)
    {
        if (! a.isValid()) return std::nullopt;
        const double lo = juce::jmin (a.lo, a.hi), hi = juce::jmax (a.lo, a.hi);
        r.first = juce::jmax (r.first, lo);
        r.second = juce::jmin (r.second, hi);
        if (grow && narrower (r, minValues) && hi - lo > minValues)
        {
            const double c = juce::jlimit (lo + 0.5 * minValues, hi - 0.5 * minValues, 0.5 * (r.first + r.second));
            r = { c - 0.5 * minValues, c + 0.5 * minValues };
        }
        if (r.first <= lo && r.second >= hi) return std::nullopt;
        Axis full = a; full.clamp = false;
        if (std::abs (full.toUnit (r.second) - full.toUnit (r.first)) < kMinSpan || ! (r.second > r.first)
            || narrower (r, minValues)) return keep;
        return r;
    }
    // The current range scaled by f about unit position u of it.
    // Under minValues, minValues with the value under the pointer kept where
    // it is, so notches past it change nothing (about the middle, they'd
    // walk the range towards the pointer).
    static std::optional<Range> scaled (const Axis& now, const Axis& autoAxis, double u, double f,
                                        std::optional<Range> keep, double minValues)
    {
        Axis cur = now; cur.clamp = false;
        auto r = sorted (cur.fromUnit (u - u * f), cur.fromUnit (u + (1.0 - u) * f));
        if (narrower (r, minValues) && autoAxis.isValid()
            && std::abs (autoAxis.hi - autoAxis.lo) > minValues && autoAxis.scale == Scale::Linear)
        {
            const double v = cur.fromUnit (u), t = now.lo <= now.hi ? u : 1.0 - u;   // t: from the range's low end
            const double lo = juce::jmin (autoAxis.lo, autoAxis.hi), hi = juce::jmax (autoAxis.lo, autoAxis.hi);
            const double first = juce::jlimit (lo, hi - minValues, v - t * minValues);
            r = { first, first + minValues };
        }
        return within (autoAxis, r, keep, minValues);
    }
    // The axis to draw: the automatic one, or the zoomed range on it (in
    // the automatic axis's direction), which doesn't clamp.
    static Axis apply (const std::optional<Range>& r, const Axis& a, double minValues)
    {
        if (! r || ! a.isValid()) return a;
        const auto in = within (a, *r, std::nullopt, minValues, false);
        if (! in) return a;
        Axis z = a;
        z.clamp = false;
        if (a.lo <= a.hi) { z.lo = in->first; z.hi = in->second; }
        else              { z.lo = in->second; z.hi = in->first; }
        return z;
    }

    std::optional<Range> m_x, m_y;
    double m_minSpanY = 0.0;         // setMinSpanY: none past kMinSpan
    mutable Axis m_autoX, m_autoY;   // the last automatic axes asked for: a zoom is held inside them
    mutable juce::Rectangle<float> m_noteBox;   // where the zoomed note was last drawn
    bool m_pressed = false, m_band = false, m_started = false, m_fixX = false, m_fixY = false;
    juce::Point<float> m_from, m_to;
};

//==============================================================================
// A locked cursor is kept as a pixel; this keeps its value across zoom
// changes (#57), so its readout stays on what the user locked. While the
// value is out of view the cursor waits at the well's nearer edge, and
// comes back to it when the zoom does. A lock the user moves, or a new
// one, is read afresh. before and after are the plot as drawn either side
// of the change; the cursor stays in that plot's well.
class LockedX
{
public:
    void keep (float& x, bool locked, const Plot& before, const Plot& after)
    {
        if (! locked || x < 0.0f || ! before.isValid() || ! after.isValid()) { m_valid = false; return; }
        if (! m_valid || x != m_px) { m_value = before.xValueAt (x); m_valid = true; }
        const auto r = after.rect();
        const float to = after.x (m_value);
        // Waiting at an edge, a third of a pixel in: a pixel the mouse can't
        // report at the usual display scales (100 to 200 %), so a lock
        // the user makes on the edge is read afresh, not taken for this one.
        x = m_px = to < r.getX()     ? r.getX() + kEdgeIn
                 : to > r.getRight() ? r.getRight() - kEdgeIn : to;
    }

private:
    static constexpr float kEdgeIn = 1.0f / 3.0f + 0.01f;
    double m_value = 0.0;
    float  m_px = -1.0f;      // where it last put the cursor
    bool   m_valid = false;
};

//==============================================================================
// Plots on one x quantity (EQ's two panels, Compression's two plots): a
// Zoom each, the x range shared, so a zoom on one moves the other with it.
// plotOf (i) is plot i as the view draws it.
template <size_t N>
class ZoomGroup
{
public:
    Zoom&       operator[] (size_t i)       { return m_z[i]; }
    const Zoom& operator[] (size_t i) const { return m_z[i]; }
    bool zoomed() const { for (const auto& z : m_z) if (z.zoomed()) return true; return false; }

    template <typename PlotOf> bool down (juce::Point<float> p, PlotOf&& plotOf)
    {
        m_press = at (p, plotOf);
        if (m_press >= 0) m_z[(size_t) m_press].down (p, plotOf (m_press));
        return false;
    }
    bool drag (juce::Point<float> p)    { return m_press >= 0 && m_z[(size_t) m_press].drag (p); }
    bool started() const noexcept       { return m_press >= 0 && m_z[(size_t) m_press].started(); }
    template <typename PlotOf> bool up (juce::Point<float> p, PlotOf&& plotOf)
    {
        const int i = std::exchange (m_press, -1);
        return i >= 0 && link (i, m_z[(size_t) i].up (p, plotOf (i)));
    }
    template <typename PlotOf> bool wheel (juce::Point<float> p, const juce::MouseWheelDetails& w, PlotOf&& plotOf)
    {
        const int i = at (p, plotOf);
        return i >= 0 && link (i, m_z[(size_t) i].wheel (p, w, plotOf (i)));
    }
    // The x range on every plot, the level on this one.
    template <typename PlotOf> bool doubleClick (juce::Point<float> p, PlotOf&& plotOf)
    {
        const int i = at (p, plotOf);
        return i >= 0 && link (i, m_z[(size_t) i].doubleClick (p, plotOf (i)));
    }
    void drawBand (juce::Graphics& g, size_t i, const Plot& plot) const
    {
        if ((int) i == m_press) m_z[i].drawBand (g, plot);
    }
    void drawNote (juce::Graphics& g, size_t i, const Plot& plot, const std::vector<juce::Rectangle<float>>& keepClear = {}) const
    {
        m_z[i].drawNote (g, plot, keepClear);
    }

private:
    template <typename PlotOf> int at (juce::Point<float> p, PlotOf&& plotOf) const
    {
        for (int i = 0; i < (int) N; ++i)
            if (plotOf (i).area().contains (p)) return i;
        return -1;
    }
    bool link (int from, bool changed)
    {
        if (changed)
            for (auto& z : m_z) if (&z != &m_z[(size_t) from]) z.setX (m_z[(size_t) from].xRange());
        return changed;
    }

    std::array<Zoom, N> m_z;
    int m_press = -1;   // the plot a press started in
};
} // namespace pns::plot
