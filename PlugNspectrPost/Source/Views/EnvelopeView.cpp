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
EnvelopeView::EnvelopeView (PlugNspectrPostProcessor& p)
    : m_proc (p), m_slots (p.references(), pns::refs::Tab::AttackRelease)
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

    m_slots.capture   = [this] { return captureCurve(); };
    m_slots.onChanged = [this] { rescale(); repaint(); };
    addAndMakeVisible (m_slots);
}

// The gain curve with every bin it read, as the store keeps it.
std::optional<pns::refs::Curve> EnvelopeView::captureCurve() const
{
    if (validBins() < 2) return std::nullopt;
    pns::refs::Curve c;
    auto& gr = c.series["gr"];
    auto& valid = c.series["valid"];
    for (int b = 0; b < kBins; ++b)
    {
        gr.push_back (readable (b) ? m_env.grDb[(size_t) b] : 0.0f);
        valid.push_back (readable (b) ? 1.0f : 0.0f);
    }
    return c;
}

// The row above the plot: its title at left, Measure (where the view shows
// its own) and the stored curves at right.
juce::Rectangle<float> EnvelopeView::titleRow() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (kRowTop).withHeight ((float) kRowH);
}

void EnvelopeView::resized()
{
    auto row = titleRow().toNearestInt();
    if (m_measureBtn.isVisible())
    {
        m_measureBtn.setBounds (row.removeFromRight (kButtonW));
        row.removeFromRight (10);
    }
    m_slots.setBounds (row.removeFromRight (m_slots.preferredWidth()));
}

void EnvelopeView::update()
{
    m_proc.getEnvelope (m_env);
    m_slots.refresh (validBins() >= 2);
    rescale();
}

// The cut's range, from a ladder of round ranges, each with its tick step:
// the smallest at least 20 % past the most it cut. It moves only when the
// cut no longer fits, or fills under half of it, so a live reading near an
// edge doesn't make the axis jump from tick to tick.
const std::array<EnvelopeView::Range, 15>& EnvelopeView::ranges()
{
    static const std::array<Range, 15> r { { { 6, 2 }, { 8, 2 }, { 10, 2 }, { 12, 3 }, { 15, 3 }, { 20, 5 },
                                             { 25, 5 }, { 30, 5 }, { 40, 10 }, { 50, 10 }, { 60, 10 },
                                             { 80, 20 }, { 100, 20 }, { 120, 20 }, { 160, 40 } } };
    return r;
}

void EnvelopeView::rescale()
{
    float peak = 0.0f;
    for (int b = 0; b < kBins; ++b)
        if (m_env.valid[(size_t) b]) peak = juce::jmax (peak, m_env.grDb[(size_t) b]);
    for (const auto& c : m_slots.slots())   // a stored curve stays in view beside a smaller live one
        if (const auto* gr = c.get ("gr"); gr != nullptr && gr->size() == (size_t) kBins)
            for (float v : *gr) if (std::isfinite (v)) peak = juce::jmax (peak, v);
    const float want = peak * 1.2f;
    const auto& r = ranges();
    if (want <= m_range.span && want >= 0.5f * m_range.span) return;
    if (want <= m_range.span && m_range.span == r.front().span) return;
    m_range = r.back();
    for (const auto& c : r)
        if (c.span >= want) { m_range = c; break; }
}

std::vector<pns::plot::Tick> EnvelopeView::gainTicks() const
{
    std::vector<pns::plot::Tick> t;
    for (float v = -m_range.span; v <= m_range.step + 0.01f; v += m_range.step)
        t.push_back ({ (double) v, juce::String (juce::roundToInt (v)) });
    return t;
}

int EnvelopeView::validBins() const
{
    int n = 0;
    for (int b = 0; b < kBins; ++b) n += readable (b) ? 1 : 0;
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
    m_zoom.down (e.position, plot());
    // The second press of a double-click is mouseDoubleClick's.
    if (e.getNumberOfClicks() < 2 && m_cursor.down (e.position, plot().contains (e.position))) repaint();
}

void EnvelopeView::mouseDrag (const juce::MouseEvent& e)
{
    if (! m_zoom.drag (e.position)) return;
    if (m_zoom.started()) m_cursor.cancelDown();   // a drag, not a click
    repaint();
}

void EnvelopeView::mouseUp (const juce::MouseEvent& e)
{
    const auto before = plot();
    if (! m_zoom.up (e.position, before)) return;
    m_lockedX.keep (m_cursor.x, m_cursor.locked, before, plot());
    repaint();
}

void EnvelopeView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const auto before = plot();
    if (! m_zoom.wheel (e.position, w, before)) return;
    m_lockedX.keep (m_cursor.x, m_cursor.locked, before, plot());
    repaint();
}

void EnvelopeView::mouseDoubleClick (const juce::MouseEvent& e)
{
    m_cursor.cancelDown();   // its first press was no click: the lock stays as it was
    const auto before = plot();
    if (m_zoom.doubleClick (e.position, before))
        m_lockedX.keep (m_cursor.x, m_cursor.locked, before, plot());
    repaint();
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
    return { m_style, geo, area, m_zoom.x (pns::plot::Axis::linear (0.0, kCycleMs)),
             m_zoom.y (pns::plot::Axis::linear (-m_range.span, m_range.step)) };
}

std::vector<pns::plot::LegendItem> EnvelopeView::legend() const
{
    std::vector<pns::plot::LegendItem> items;
    if (validBins() >= 2) items.push_back ({ kPostName, m_style.post });
    // Each stored curve this tab can draw, in its slot's pattern.
    int slot = 0;
    for (const auto& c : m_slots.slots())
    {
        const int dash = m_slots.dashOf (slot++);
        const auto* gr = c.get ("gr");
        const auto* valid = c.get ("valid");
        if (gr != nullptr && valid != nullptr && gr->size() == (size_t) kBins && valid->size() == (size_t) kBins)
            items.push_back ({ c.name, m_style.reference, true, dash });
    }
    return items;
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
    const auto box = stepNameBox (p, ms, name);
    if (box.isEmpty()) return;
    g.setFont (m_style.legendFont);
    g.setColour (m_style.markText);
    g.drawText (name, box, juce::Justification::centredLeft, false);
}

juce::Rectangle<float> EnvelopeView::stepNameBox (const pns::plot::Plot& p, float ms, const char* name) const
{
    const auto r = p.rect();
    const float gx = p.x (ms);
    if (gx < r.getX() || gx > r.getRight()) return {};   // zoomed out of view (#57): no mark, no name
    const auto legendBox = p.legendBounds (legend());
    const float w = textWidth (m_style.legendFont, name) + 2.0f;
    const juce::Rectangle<float> right (gx + 4.0f, r.getY() + 4.0f, w, 14.0f);
    if (right.getRight() <= r.getRight() && ! right.intersects (legendBox)) return right;
    const auto left = right.withX (gx - 4.0f - w);
    if (left.getX() >= r.getX() && ! left.intersects (legendBox)) return left;
    // Under the legend, on whichever side of the mark has room, so it is
    // whole and the mark never runs through it.
    const auto side = right.getRight() <= r.getRight() ? right : left;
    return side.withY (legendBox.getBottom() + 4.0f).constrainedWithin (r);
}

juce::Rectangle<float> EnvelopeView::stepDownNameBoxForTest() const { return stepNameBox (plot(), kStepDownMs, kStepDown); }

// The gain through the cycle, joined across bins not read: at some rates
// the window never ends in some bins, so they stay empty every cycle.
juce::Path EnvelopeView::curve (const pns::plot::Plot& p) const
{
    std::vector<float> valid (kBins);
    for (int b = 0; b < kBins; ++b) valid[(size_t) b] = readable (b) ? 1.0f : 0.0f;
    return curve (p, m_env.grDb.data(), valid.data());
}

juce::Path EnvelopeView::curve (const pns::plot::Plot& p, const float* grDb, const float* valid) const
{
    juce::Path path;
    bool started = false;
    for (int b = 0; b < kBins; ++b)
    {
        if (valid[b] < 0.5f || ! std::isfinite (grDb[b])) continue;
        const float x = p.x (binMs (b));
        const float y = p.y (juce::jlimit (-m_range.span, m_range.step, -grDb[b]));
        if (! started) { path.startNewSubPath (x, y); started = true; }
        else             path.lineTo (x, y);
    }
    return path;
}

// The stored curves, dashed, under the live one.
void EnvelopeView::drawStored (juce::Graphics& g, const pns::plot::Plot& p) const
{
    juce::Graphics::ScopedSaveState clip (g);
    p.clipToWell (g);
    int slot = 0;
    for (const auto& c : m_slots.slots())
    {
        const int dash = m_slots.dashOf (slot++);
        const auto* gr = c.get ("gr");
        const auto* valid = c.get ("valid");
        if (gr == nullptr || valid == nullptr || gr->size() != (size_t) kBins || valid->size() != (size_t) kBins) continue;
        p.strokeReference (g, curve (p, gr->data(), valid->data()), m_style.reference, dash);
    }
}

void EnvelopeView::drawCurve (juce::Graphics& g, const pns::plot::Plot& p) const
{
    if (validBins() < 2) return;
    const auto path = curve (p);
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
    const auto box = attackLabelBox (p);
    if (box.isEmpty()) return;
    const auto t = times();
    const auto r = p.rect();
    const float ax = p.x (binMs (t.att));
    const float ay = juce::jlimit (r.getY(), r.getBottom(), p.y (-m_env.grDb[(size_t) t.att]));
    g.setColour (m_style.post);
    g.fillEllipse (ax - 3.5f, ay - 3.5f, 7.0f, 7.0f);
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawText (attackLabel(), box, juce::Justification::centredLeft, false);
}

juce::Rectangle<float> EnvelopeView::attackLabelBox (const pns::plot::Plot& p) const
{
    const auto label = attackLabel();
    if (label.isEmpty()) return {};
    const auto t = times();
    const auto r = p.rect();
    const float ax = p.x (binMs (t.att));
    const float rawY = p.y (-m_env.grDb[(size_t) t.att]);
    // Zoomed (#57) away from the dot: no dot, and no name pinned to the
    // well's edge for a point that isn't there.
    if (p.zoomed() && ! p.contains ({ ax, rawY })) return {};
    const float ay = juce::jlimit (r.getY(), r.getBottom(), rawY);
    return juce::Rectangle<float> (ax + 8.0f, ay - 7.0f, textWidth (m_style.legendFont, label) + 4.0f, 14.0f)
               .constrainedWithin (r);
}

// The readout at the cursor's time: the time, then the gain reduction in
// its bin.
// The gain reduction the curve shows at a time: on the line it draws
// between the read bins either side (joined over bins never read; some
// rates leave bins empty every cycle). Within the last bin read, that bin's;
// before the first read or past the last, nothing. onAxis takes each bin
// as the curve draws it, held to the axis, for the cursor's dot; the
// readout gives the value itself.
std::optional<float> EnvelopeView::grAt (float ms, bool onAxis) const
{
    auto gr = [&] (int bin)
    {
        const float v = m_env.grDb[(size_t) bin];
        return onAxis ? juce::jlimit (-m_range.step, m_range.span, v) : v;
    };
    const int b = juce::jlimit (0, kBins - 1, (int) (ms / kCycleMs * kBins));
    int lo = b, hi = b + 1;
    while (lo >= 0 && ! readable (lo)) --lo;
    while (hi < kBins && ! readable (hi)) ++hi;
    if (lo < 0) return std::nullopt;
    if (hi >= kBins) return lo == b ? std::optional<float> (gr (lo)) : std::nullopt;
    const float t = juce::jlimit (0.0f, 1.0f, (ms - binMs (lo)) / (binMs (hi) - binMs (lo)));
    return gr (lo) + t * (gr (hi) - gr (lo));
}

juce::StringArray EnvelopeView::readoutRows (float ms) const
{
    const auto gr = grAt (ms, false);
    if (! gr) return {};
    juce::StringArray rows;
    rows.add (juce::String (juce::roundToInt (ms)) + " ms");
    rows.add ("GR " + juce::String (*gr, 2) + " dB");
    return rows;
}

void EnvelopeView::drawCursor (juce::Graphics& g, const pns::plot::Plot& p) const
{
    if (validBins() < 2 || m_cursor.x < 0.0f) return;
    const auto r = p.rect();
    const float cx = juce::jlimit (r.getX(), r.getRight(), m_cursor.x);
    const float ms = (float) p.xValueAt (cx);
    const auto gr = grAt (ms, true);
    if (! gr) return;
    const auto& ya = p.yAxis();   // zoomed, a gain off the axis is shown at its end
    const float dotY = p.y (juce::jlimit (juce::jmin (ya.lo, ya.hi), juce::jmax (ya.lo, ya.hi), (double) -*gr));
    p.drawCursorLine (g, cx, { { dotY, m_style.post } });
    const auto rows = readoutRows (ms);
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
    // Zoomed (#57), round ticks for the range shown.
    p.drawYGrid (g, p.yAxis().clamp ? gainTicks() : pns::plot::linearTicks (p.yAxis(), 6));
    std::vector<pns::plot::Tick> ticks;
    if (p.xAxis().clamp)
        for (int ms = 0; ms <= (int) kCycleMs; ms += 100)
            ticks.push_back ({ (double) ms, juce::String (ms) });
    else
        ticks = pns::plot::linearTicks (p.xAxis(), 8);
    p.drawXGrid (g, ticks);
    {
        const pns::plot::Plot::WellClip clip (p, g);
        if (validBins() >= 2)   // empty, the well says what the steps are
        {
            drawStep (g, p, 0.0f, kStepUp);
            drawStep (g, p, kStepDownMs, kStepDown);
        }
        drawStored (g, p);
        drawCurve (g, p);
        drawAttack (g, p);
    }
    m_zoom.drawBand (g, p);
    p.drawLegend (g, legend());
    m_zoom.drawNote (g, p, { p.legendBounds (legend()), attackLabelBox (p) });   // under the cursor's box (#161)
    drawCursor (g, p);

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

//==============================================================================
pns::exporting::Table EnvelopeView::exportTable() const
{
    pns::exporting::Table t;
    t.settings = { { "Sample rate (Hz)", juce::String (m_env.sampleRate, 0) },
                   { "Cycle (ms)", juce::String (kCycleMs, 0) } };
    t.xName = "Time (ms)";
    for (int b = 0; b < kBins; ++b) t.x.push_back (binMs (b));
    if (validBins() >= 2)
    {
        auto& c = t.add ("Your plugin gain change (dB)").values;
        for (int b = 0; b < kBins; ++b)
            if (readable (b)) c[(size_t) b] = -m_env.grDb[(size_t) b];
    }
    for (const auto& s : m_slots.slots())
    {
        const auto* gr = s.get ("gr");
        const auto* valid = s.get ("valid");
        if (gr == nullptr || valid == nullptr || gr->size() != (size_t) kBins || valid->size() != (size_t) kBins) continue;
        auto& c = t.add (s.name + " gain change (dB)").values;
        for (int b = 0; b < kBins; ++b)
            if ((*valid)[(size_t) b] >= 0.5f && std::isfinite ((*gr)[(size_t) b])) c[(size_t) b] = -(*gr)[(size_t) b];
    }
    if (t.columns.empty()) t.x.clear();
    return t;
}
