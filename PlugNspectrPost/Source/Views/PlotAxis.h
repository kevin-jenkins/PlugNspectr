/*
  ==============================================================================
    PlotAxis.h  -  the shared plot component's arithmetic
                   (kevin-jenkins/biltroy-bench-backlog#96)

    Value <-> pixel mapping on a linear or log axis, the choice of ticks and
    their labels, and the reduction of a long curve to one point per pixel
    column. Pure: no drawing, no theme, so every rule here is unit-tested.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include <cmath>
#include <vector>

namespace pns::plot
{
enum class Scale { Linear, Log };

struct Axis
{
    Scale  scale = Scale::Linear;
    double lo = 0.0, hi = 1.0;
    // A value past an end goes to that end (the plot's own range, which holds
    // all its data), or, on a zoomed axis, past it: the plot clips it to the
    // well, so a line leaving the view keeps its slope (#57).
    bool   clamp = true;

    static Axis linear (double lo, double hi) { return { Scale::Linear, lo, hi }; }
    static Axis log    (double lo, double hi) { return { Scale::Log,    lo, hi }; }
    static Axis frequency()                   { return log (20.0, 20000.0); }

    // A usable range: finite, not empty, and above zero on a log axis.
    // How far past its ends an unclamped axis maps, in lengths of it: far
    // enough to leave the well in any direction, near enough that a pixel
    // stays in a renderer's fixed-point range.
    static constexpr double kOffAxis = 1000.0;

    bool isValid() const
    {
        return std::isfinite (lo) && std::isfinite (hi) && lo != hi
            && (scale == Scale::Linear || (lo > 0.0 && hi > 0.0));
    }
    // 0 at lo, 1 at hi; values outside are clamped to the ends. A value that
    // is not finite, or any value on an unusable range, goes to 0, never NaN.
    double toUnit (double v) const
    {
        if (! isValid() || ! std::isfinite (v)) return 0.0;
        if (scale == Scale::Log)
        {
            v = clamp ? juce::jlimit (juce::jmin (lo, hi), juce::jmax (lo, hi), v)
                      : juce::jmax (v, juce::jmin (lo, hi) * 1.0e-6);   // 0 and below: far off the low end
            const double t = std::log10 (v / lo) / std::log10 (hi / lo);
            return clamp ? t : juce::jlimit (-kOffAxis, 1.0 + kOffAxis, t);
        }
        const double t = (v - lo) / (hi - lo);
        return clamp ? juce::jlimit (0.0, 1.0, t) : juce::jlimit (-kOffAxis, 1.0 + kOffAxis, t);
    }
    double fromUnit (double t) const
    {
        if (! isValid()) return lo;
        return scale == Scale::Log ? lo * std::pow (hi / lo, t) : lo + t * (hi - lo);
    }
    // Pixel between a (at lo) and b (at hi): for a y axis pass bottom, top.
    float  toPixel   (double v, float a, float b) const { return a + (float) toUnit (v) * (b - a); }
    double fromPixel (float p, float a, float b) const
    {
        if (a == b || ! std::isfinite (p)) return fromUnit (0.0);
        return fromUnit (juce::jlimit (0.0, 1.0, (double) ((p - a) / (b - a))));
    }
};

//==============================================================================
// Ticks
struct Tick { double value; juce::String label; };

// "20", "500", "1k", "2.5k", "20k".
inline juce::String frequencyLabel (double hz)
{
    if (hz >= 1000.0)
    {
        const double k = hz / 1000.0;
        const bool whole = std::abs (k - std::round (k)) < 1.0e-9;
        return (whole ? juce::String (juce::roundToInt (k)) : juce::String (k, 1)) + "k";
    }
    return juce::String (juce::roundToInt (hz));
}

// A plain number: no decimals when the step is whole, else as many as the step needs.
inline juce::String valueLabel (double v, double step, bool signedPlus = false)
{
    int dec = 0;
    for (double s = std::abs (step); dec < 3 && std::abs (s - std::round (s)) > 1.0e-6; s *= 10.0) ++dec;
    if (std::abs (v) < 0.5 * std::pow (10.0, -dec)) v = 0.0;   // never "-0"
    auto s = dec == 0 ? juce::String (juce::roundToInt (v)) : juce::String (v, dec);
    return (signedPlus && v > 0.0) ? "+" + s : s;
}

// Log-axis ticks on the 1-2-5 sequence, dropping any that would sit closer
// than minSpacingPx to the one before, so labels never collide.
inline std::vector<Tick> logTicks (const Axis& a, float lengthPx, float minSpacingPx)
{
    std::vector<Tick> out;
    if (a.scale != Scale::Log || a.lo <= 0.0 || a.hi <= a.lo || lengthPx <= 0.0f) return out;
    float lastPx = -1.0e9f;
    for (double decade = std::pow (10.0, std::floor (std::log10 (a.lo))); decade <= a.hi; decade *= 10.0)
        for (double m : { 1.0, 2.0, 5.0 })
        {
            const double v = m * decade;
            if (v < a.lo - 1.0e-9 || v > a.hi + 1.0e-9) continue;
            const float px = (float) a.toUnit (v) * lengthPx;
            if (px - lastPx < minSpacingPx) continue;
            out.push_back ({ v, frequencyLabel (v) });
            lastPx = px;
        }
    return out;
}

// The step for about maxCount linear ticks: 1, 2, 2.5 or 5 times a power of ten.
inline double niceStep (double span, int maxCount)
{
    if (span <= 0.0 || maxCount < 1) return 1.0;
    const double raw  = span / maxCount;
    const double base = std::pow (10.0, std::floor (std::log10 (raw)));
    for (double m : { 1.0, 2.0, 2.5, 5.0, 10.0 })
        if (m * base >= raw - 1.0e-12) return m * base;
    return 10.0 * base;
}

// Linear ticks at multiples of a nice step, at most maxCount + 1 of them.
inline std::vector<Tick> linearTicks (const Axis& a, int maxCount, bool signedPlus = false)
{
    std::vector<Tick> out;
    const double lo = juce::jmin (a.lo, a.hi), hi = juce::jmax (a.lo, a.hi);
    if (! a.isValid() || maxCount < 1) return out;
    const double step = niceStep (hi - lo, maxCount);
    if (! (step > 0.0) || ! std::isfinite (step)) return out;
    // By index, not by `v += step`: a step under the values' own precision
    // would never move v. The count is bounded either way.
    const double first = std::ceil (lo / step - 1.0e-9) * step;
    for (int i = 0; i <= maxCount + 1; ++i)
    {
        const double v = first + (double) i * step;
        if (v > hi + 1.0e-9 * step) break;
        if (! out.empty() && v <= out.back().value) continue;   // below the values' precision: no repeats
        out.push_back ({ v, valueLabel (v, step, signedPlus) });
    }
    return out;
}

// Ticks for a frequency axis at any span (a zoomed one, #57): the 1-2-5
// ones, or, on a span too narrow to hold two of them, round values on a
// linear step (a narrow log span is nearly linear), labelled to the step.
inline std::vector<Tick> frequencyTicks (const Axis& a, float lengthPx, float minSpacingPx)
{
    auto t = logTicks (a, lengthPx, minSpacingPx);
    if (t.size() >= 2 || ! a.isValid()) return t;
    Axis lin = a;
    lin.scale = Scale::Linear;
    t = linearTicks (lin, juce::jmax (2, (int) (lengthPx / (2.0f * minSpacingPx))));
    const double step = t.size() >= 2 ? t[1].value - t[0].value : std::abs (a.hi - a.lo);
    for (auto& k : t)
        k.label = std::abs (k.value) >= 1000.0 ? valueLabel (k.value / 1000.0, step / 1000.0) + "k"
                                               : valueLabel (k.value, step);
    return t;
}

// Ticks at given values (a view that keeps its own, well-known set).
inline std::vector<Tick> fixedTicks (std::initializer_list<double> values, bool frequency, double step = 1.0)
{
    std::vector<Tick> out;
    for (double v : values) out.push_back ({ v, frequency ? frequencyLabel (v) : valueLabel (v, step) });
    return out;
}

//==============================================================================
// Decimation: many points onto few pixel columns.
//
// Feeds points in x order; whenever the pixel column changes it emits one
// point for the finished column: the mean x, and either the mean value, the
// column's first value (for wrapped quantities such as phase, where a mean
// across the wrap is a false midpoint), or its min and max (both emitted, so
// a peak narrower than a pixel still shows). None keeps every point, for a
// curve already short enough.
enum class Reduce { None, Mean, First, MinMax };

class ColumnReducer
{
public:
    // emit (x, value, weight): weight is the column's mean of the weights fed.
    template <typename Emit>
    void add (float x, double v, double weight, Reduce mode, Emit&& emit)
    {
        if (! std::isfinite (x) || ! std::isfinite (v)) return;   // a NaN point is no point
        if (! std::isfinite (weight)) weight = 0.0;               // nor is a NaN weight trusted
        if (mode == Reduce::None) { emit (x, v, weight); return; }
        const int c = (int) std::floor (x);
        if (c != m_col) { flush (mode, emit); m_col = c; m_n = 0; m_sx = m_sv = m_sw = 0.0; m_first = v; m_min = m_max = v; }
        m_sx += x; m_sv += v; m_sw += weight; ++m_n;
        m_min = juce::jmin (m_min, v); m_max = juce::jmax (m_max, v);
    }
    template <typename Emit>
    void flush (Reduce mode, Emit&& emit)
    {
        if (m_n == 0) return;
        const float x = (float) (m_sx / m_n);
        const double w = m_sw / m_n;
        if (mode == Reduce::MinMax && m_n > 1) { emit (x, m_min, w); emit (x, m_max, w); }
        else emit (x, mode == Reduce::First ? m_first : m_sv / m_n, w);
        m_n = 0;
        m_col = INT_MIN;   // the next point starts a fresh column, even in the same pixel
    }

private:
    int    m_col = INT_MIN, m_n = 0;
    double m_sx = 0.0, m_sv = 0.0, m_sw = 0.0, m_first = 0.0, m_min = 0.0, m_max = 0.0;
};
} // namespace pns::plot
