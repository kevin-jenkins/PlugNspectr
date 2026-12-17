#include "../PnsNames.h"
#include "EnvelopeView.h"
#include "ViewCommon.h"

#include <algorithm>
#include <cmath>

namespace
{
const char* const kPostName = "Your plugin";

float textWidth (const juce::Font& f, const juce::String& t)
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, t, 0.0f, 0.0f);
    return std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
}
} // namespace

//==============================================================================
EnvelopeView::EnvelopeView (PlugNspectrPostProcessor& p) : m_proc (p)
{
    m_measureBtn.setClickingTogglesState (true);
    m_measureBtn.getProperties().set ("armed", true);
    m_measureBtn.onClick = [this]
    {
        m_measureActive = m_measureBtn.getToggleState();
        if (m_measureActive) m_proc.resetEnvelope();   // start fresh; pausing keeps the curve
        if (onMeasureChanged) onMeasureChanged();
        repaint();
    };
    addAndMakeVisible (m_measureBtn);
}

// The row above the plot: its title at left, Measure (where the view shows
// its own) at right.
juce::Rectangle<float> EnvelopeView::titleRow() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (kRowTop).withHeight ((float) kRowH);
}

void EnvelopeView::resized()
{
    auto row = titleRow().toNearestInt();
    m_measureBtn.setBounds (row.removeFromRight (kButtonW));
}

void EnvelopeView::update()
{
    m_proc.getEnvelope (m_env);
    rescale();
}

// The cut's range: 20 % past the most it reached, never under 6 dB.
void EnvelopeView::rescale()
{
    float hi = 0.0f;
    for (int b = 0; b < kBins; ++b)
        if (m_env.valid[(size_t) b]) hi = juce::jmax (hi, m_env.grDb[(size_t) b]);
    m_grHi = juce::jmax (6.0f, hi * 1.2f);
}

int EnvelopeView::validBins() const
{
    int n = 0;
    for (int b = 0; b < kBins; ++b) n += m_env.valid[(size_t) b] ? 1 : 0;
    return n;
}

void EnvelopeView::mouseMove (const juce::MouseEvent& e)
{
    if (m_cursor.move (e.position, plot().contains (e.position))) repaint();
}

void EnvelopeView::mouseExit (const juce::MouseEvent&)
{
    if (m_cursor.exit()) repaint();
}

void EnvelopeView::mouseDown (const juce::MouseEvent& e)
{
    if (m_cursor.down (e.position, plot().contains (e.position))) repaint();
}

//==============================================================================
// Time across the cycle; the gain as a cut below 0 dB, on round steps, with
// a step of headroom over 0.
pns::plot::Plot EnvelopeView::plot() const
{
    auto area = getLocalBounds().toFloat().reduced (8.0f, 0.0f);
    area.removeFromTop (kRowTop + (float) kRowH + kRowGap);
    pns::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 12.0f; geo.marginT = 0.0f; geo.marginB = 22.0f;
    geo.zeroLabelBright = false;
    const float step = m_grHi <= 12.0f ? 2.0f : m_grHi <= 30.0f ? 6.0f : 12.0f;
    const float lo = -std::ceil (m_grHi / step) * step;
    return { m_style, geo, area, pns::plot::Axis::linear (0.0, kCycleMs), pns::plot::Axis::linear (lo, step) };
}

std::vector<pns::plot::LegendItem> EnvelopeView::legend() const
{
    if (validBins() < 2) return {};
    return { { kPostName, m_style.post } };
}

EnvelopeView::Times EnvelopeView::times() const
{
    Times t;
    const int half = kBins / 2;
    for (int b = 0; b < half; ++b)
        if (m_env.valid[(size_t) b]) { t.peak = juce::jmax (t.peak, m_env.grDb[(size_t) b]); ++t.nValid; }
    for (int b = 0; b < half; ++b)                       // 90% of the full reduction
        if (m_env.valid[(size_t) b] && m_env.grDb[(size_t) b] >= 0.9f * t.peak) { t.att = b; break; }
    const float startGr = m_env.valid[(size_t) half] ? m_env.grDb[(size_t) half] : t.peak;
    for (int b = half; b < kBins; ++b)                   // back down to 10% of where it started
        if (m_env.valid[(size_t) b] && m_env.grDb[(size_t) b] <= 0.1f * startGr) { t.rel = b; break; }
    return t;
}

// A level step: the plot's dashed mark, named to its right at the name's
// own width (the plot's mark label is a fixed 100 px, too short here).
void EnvelopeView::drawStep (juce::Graphics& g, const pns::plot::Plot& p, float ms, const char* name) const
{
    p.drawMark (g, ms, {});
    const auto r = p.rect();
    const float gx = p.x (ms);
    g.setFont (m_style.legendFont);
    g.setColour (m_style.markText);
    g.drawText (name, juce::Rectangle<float> (gx + 4.0f, r.getY() + 4.0f, textWidth (m_style.legendFont, name) + 2.0f, 14.0f),
                juce::Justification::centredLeft, false);
}

// The gain through the cycle; a bin not read breaks the line.
void EnvelopeView::drawCurve (juce::Graphics& g, const pns::plot::Plot& p) const
{
    if (validBins() < 2) return;
    const auto path = pns::plot::curvePath (p, kBins,
                                            [] (int b) { return (double) binMs (b); },
                                            [this] (int b) { return -(double) m_env.grDb[(size_t) b]; },
                                            [this] (int b) { return m_env.valid[(size_t) b] ? 1.0 : 0.0; },
                                            pns::plot::Reduce::None, 0.5);
    juce::Graphics::ScopedSaveState clip (g);
    p.clipToWell (g);
    p.strokePost (g, path);
}

juce::String EnvelopeView::attackLabel() const
{
    const auto t = times();
    if (t.nValid < 2 || t.peak < 0.5f) return {};
    return "Attack " + juce::String (juce::roundToInt (binMs (t.att))) + " ms";
}

// Where it reached 90 % of the cut: a dot on the curve, named beside it.
void EnvelopeView::drawAttack (juce::Graphics& g, const pns::plot::Plot& p) const
{
    const auto label = attackLabel();
    if (label.isEmpty()) return;
    const auto t = times();
    const auto r = p.rect();
    const float ax = p.x (binMs (t.att));
    const float ay = juce::jlimit (r.getY(), r.getBottom(), p.y (-m_env.grDb[(size_t) t.att]));
    g.setColour (m_style.post);
    g.fillEllipse (ax - 3.5f, ay - 3.5f, 7.0f, 7.0f);
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    const auto box = juce::Rectangle<float> (ax + 8.0f, ay - 7.0f, textWidth (m_style.legendFont, label) + 4.0f, 14.0f)
                         .constrainedWithin (r);
    g.drawText (label, box, juce::Justification::centredLeft, false);
}

// The readout at bin b: the time, then the gain reduction there.
juce::StringArray EnvelopeView::readoutRows (int b) const
{
    juce::StringArray rows;
    rows.add (juce::String (juce::roundToInt (binMs (b))) + " ms");
    rows.add ("GR " + juce::String (m_env.grDb[(size_t) b], 2) + " dB");
    return rows;
}

void EnvelopeView::drawCursor (juce::Graphics& g, const pns::plot::Plot& p) const
{
    if (validBins() < 2 || m_cursor.x < 0.0f) return;
    const auto r = p.rect();
    const float cx = juce::jlimit (r.getX(), r.getRight(), m_cursor.x);
    const float ms = (float) p.xValueAt (cx);
    const int b = juce::jlimit (0, kBins - 1, (int) (ms / kCycleMs * kBins));
    if (! m_env.valid[(size_t) b]) return;
    const float dotY = juce::jlimit (r.getY(), r.getBottom(), p.y (-m_env.grDb[(size_t) b]));
    p.drawCursorLine (g, cx, { { dotY, m_style.post } });
    const auto rows = readoutRows (b);
    float w = 0.0f;
    for (const auto& row : rows) w = juce::jmax (w, textWidth (m_style.cursorFont, row));
    p.drawCursorBox (g, cx, r.getY() + 28.0f, w + 18.0f, rows, m_cursor.locked, r.getRight());
}

juce::String EnvelopeView::wellMessage() const
{
    if (validBins() >= 2) return {};
    return juce::String (PnsNames::kPressMeasure) + " - Pre steps the level up and down to time how fast your plugin reacts";
}

void EnvelopeView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    const auto p = plot();
    if (! p.isValid()) return;
    p.drawTitle (g, titleRow(), kPlotTitle, kPlotTech);
    p.drawWell (g);
    p.drawYGrid (g, pns::plot::linearTicks (p.yAxis(), 8));
    std::vector<pns::plot::Tick> ticks;
    for (int ms = 0; ms <= (int) kCycleMs; ms += 100)
        ticks.push_back ({ (double) ms, juce::String (ms) });
    p.drawXGrid (g, ticks);
    if (validBins() >= 2)   // empty, the well says what the steps are
    {
        drawStep (g, p, 0.0f, kStepUp);
        drawStep (g, p, kStepDownMs, kStepDown);
    }
    drawCurve (g, p);
    drawAttack (g, p);
    p.drawLegend (g, legend());
    drawCursor (g, p);
    p.drawOutline (g);

    if (const auto msg = wellMessage(); msg.isNotEmpty())
    {
        g.setFont (m_style.messageFont);
        g.setColour (m_style.legendText);
        g.drawFittedText (msg, p.rect().reduced (20.0f).toNearestInt(), juce::Justification::centred, 2);
    }
}

PnsTheme::Summary EnvelopeView::summary() const
{
    const auto t = times();
    if (t.nValid < 2)
        return { "Press Measure  -  Pre steps the level up and down to time how fast your plugin reacts." };
    if (t.peak < 0.5f)
        return { "The test step didn't trigger any gain reduction  -  try a lower threshold." };

    juce::String s = "Grabs in about " + juce::String (juce::roundToInt (binMs (t.att))) + " ms";
    s << ",  lets go in " << (t.rel < 0 ? juce::String ("more than 500 ms")
                                        : "about " + juce::String (juce::roundToInt (binMs (t.rel) - kStepDownMs)) + " ms");
    s << "  -  " << juce::String (t.peak, 1) << " dB of gain reduction on the step";
    return { s, false, "Attack", juce::String (juce::roundToInt (binMs (t.att))), "ms" };
}
