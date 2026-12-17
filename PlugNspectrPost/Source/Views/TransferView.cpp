#include "../PnsNames.h"
#include "TransferView.h"

#include <limits>
#include "ViewCommon.h"

#include <algorithm>
#include <cmath>

namespace
{
float binDb (int b) { return pns::TransferEngine::kMinDb + (float) b * pns::TransferEngine::kBinW; }

// 1.x's plot spans -60..0 dB: the engine's bins from here up.
constexpr int kClassicFrom = (int) ((-60.0f - pns::TransferEngine::kMinDb) / pns::TransferEngine::kBinW);
constexpr int kClassicBins = pns::TransferEngine::kBins - kClassicFrom;
static_assert (kClassicBins == PlugNspectrPostProcessor::kDynBins, "1.x's plot ends at 0 dBFS, as the engine does");

juce::String dbText (double db) { return juce::String (juce::roundToInt (db)); }
} // namespace

//==============================================================================
// TransferView — measured dynamics transfer curve (output vs input level)
//==============================================================================
TransferView::TransferView (PlugNspectrPostProcessor& p)
    : m_proc (p), m_slots (p.references(), pns::refs::Tab::Compression, 1)   // pattern 0 is "No change"'s
{
    m_measureBtn.setClickingTogglesState (true);
    m_measureBtn.getProperties().set ("armed", true);
    m_measureBtn.onClick = [this]
    {
        m_measureActive = m_measureBtn.getToggleState();
        if (m_measureActive) m_proc.resetDynamics();   // start fresh; pausing keeps the curve
        if (onMeasureChanged) onMeasureChanged();
        repaint();
    };
    addAndMakeVisible (m_measureBtn);

    m_slots.capture   = [this] { return captureCurve(); };
    m_slots.onChanged = [this] { repaint(); };
    addAndMakeVisible (m_slots);

    // The ramp's way back and speed (Scope only): two segments each.
    const char* way[]   { "Up only", "Up and down" };
    const char* speed[] { "Slow ramp", "Fast ramp" };
    for (int i = 0; i < 2; ++i)
    {
        auto setup = [this, i] (juce::TextButton& b, const char* text, int group)
        {
            b.setButtonText (text);
            b.setClickingTogglesState (true);
            b.setRadioGroupId (group, juce::dontSendNotification);
            b.setConnectedEdges (i == 0 ? juce::Button::ConnectedOnRight : juce::Button::ConnectedOnLeft);
            addChildComponent (b);
        };
        setup (m_wayBtn[(size_t) i], way[i], 0x7261);
        setup (m_speedBtn[(size_t) i], speed[i], 0x7262);
        m_wayBtn[(size_t) i].onClick   = [this, i] { auto r = m_ramp; r.back = i == 1; setRamp (r); };
        m_speedBtn[(size_t) i].onClick = [this, i] { auto r = m_ramp; r.seconds = i == 0 ? kSlowRampSeconds : kFastRampSeconds; setRamp (r); };
    }
    syncRampButtons();
}

void TransferView::syncRampButtons()
{
    for (int i = 0; i < 2; ++i)
    {
        m_wayBtn[(size_t) i].setToggleState (m_ramp.back == (i == 1), juce::dontSendNotification);
        const double s = i == 0 ? kSlowRampSeconds : kFastRampSeconds;
        m_speedBtn[(size_t) i].setToggleState (m_ramp.seconds == s, juce::dontSendNotification);
    }
}

void TransferView::setScopeLayout (bool on)
{
    m_scope = on;
    for (auto* b : { &m_wayBtn[0], &m_wayBtn[1], &m_speedBtn[0], &m_speedBtn[1] })
        b->setVisible (on);
    resized();
    repaint();
}

// Something to keep: a curve of more than one level.
bool TransferView::storable() const
{
    int n = 0;
    for (const bool v : m_tr.valid[Engine::AllWindows]) n += v ? 1 : 0;
    return n > 1;
}

// Every window's curve and which bins it filled, with the ramp it was taken with.
std::optional<pns::refs::Curve> TransferView::captureCurve() const
{
    if (! storable()) return std::nullopt;
    pns::refs::Curve c;
    c.settings.set ("rampStartDb", m_curveRamp.first);
    c.settings.set ("rampEndDb",   m_curveRamp.second);
    c.settings.set ("rampToneHz",  m_ramp.toneHz);
    const auto& out = m_tr.outDb[Engine::AllWindows];
    const auto& valid = m_tr.valid[Engine::AllWindows];
    c.series["out"].assign (out.begin(), out.end());
    auto& v = c.series["valid"];
    for (const bool b : valid) v.push_back (b ? 1.0f : 0.0f);
    return c;
}

std::vector<TransferView::Stored> TransferView::stored() const
{
    std::vector<Stored> curves;
    int slot = 0;
    for (const auto& c : m_slots.slots())
    {
        const int dash = m_slots.dashOf (slot++);
        if (! drawable (c)) continue;   // not this tab's shape: nothing to draw
        const auto* out = c.get ("out");
        const auto* valid = c.get ("valid");
        Stored s;
        s.dash = dash;
        for (int b = 0; b < kBins; ++b)
        {
            s.out[(size_t) b]   = (*out)[(size_t) b];
            s.valid[(size_t) b] = (*valid)[(size_t) b] > 0.5f && std::isfinite (s.out[(size_t) b]);
        }
        curves.push_back (s);
    }
    return curves;
}

void TransferView::freezeForTest() { m_slots.storeForTest(); repaint(); }

//==============================================================================
TransferView::Ramp TransferView::sanitize (Ramp r)
{
    const Ramp d;
    auto ok = [] (double x) { return std::isfinite (x); };
    r.startDb = ok (r.startDb) ? juce::jlimit (kRampMinDb, kRampMaxDb, r.startDb) : d.startDb;
    r.endDb   = ok (r.endDb)   ? juce::jlimit (kRampMinDb, kRampMaxDb, r.endDb)   : d.endDb;
    // Upside down is not a ramp (Pre plays the default for one).
    if (r.endDb < r.startDb) { r.startDb = d.startDb; r.endDb = d.endDb; }
    // At least 1 dB apart: the end moves up, and at the top the start moves down.
    if (r.endDb - r.startDb < kRampMinSpanDb)
    {
        r.endDb = juce::jmin (kRampMaxDb, r.startDb + kRampMinSpanDb);
        r.startDb = r.endDb - kRampMinSpanDb;
    }
    r.toneHz  = ok (r.toneHz)  ? juce::jlimit (kRampMinHz, kRampMaxHz, r.toneHz)            : d.toneHz;
    r.seconds = ok (r.seconds) ? juce::jlimit (kRampMinSeconds, kRampMaxSeconds, r.seconds) : d.seconds;
    return r;
}

void TransferView::setRamp (const Ramp& asked)
{
    const Ramp r = sanitize (asked);
    if (r == m_ramp) return;
    m_ramp = r;
    syncRampButtons();
    if (onRampChanged) onRampChanged();
    repaint();
}

//==============================================================================
bool TransferView::cursorInPlot (juce::Point<float> p) const
{
    if (! m_scope) return classicPlot().contains (p);
    return levelPlot().contains (p) || gainPlot().contains (p);
}

void TransferView::mouseMove (const juce::MouseEvent& e)
{
    if (m_cursor.move (e.position, cursorInPlot (e.position))) repaint();
}

void TransferView::mouseExit (const juce::MouseEvent&)
{
    if (m_cursor.exit()) repaint();
}

void TransferView::mouseDown (const juce::MouseEvent& e)
{
    if (m_cursor.down (e.position, cursorInPlot (e.position))) repaint();
}

void TransferView::resized()
{
    const int y = PnsTheme::kPaddingSmall, h = PnsTheme::kButtonHeight;
    if (! m_scope)
    {
        m_measureBtn.setBounds (getWidth() - 90, y, 78, h);
        const int w = m_slots.preferredWidth();
        m_slots.setBounds (getWidth() - 90 - 6 - w, y, w, h);
        return;
    }
    // Right to left along the row, as every TEST tab: Measure (where the view
    // shows its own), the stored curves, then the speed and the way back as segments.
    auto row = titleRow().toNearestInt();
    if (m_measureBtn.isVisible())
    {
        m_measureBtn.setBounds (row.removeFromRight (kButtonW));
        row.removeFromRight (kGroupGap);
    }
    m_slots.setBounds (row.removeFromRight (m_slots.preferredWidth()));
    row.removeFromRight (kGroupGap);
    auto segments = [&] (std::array<juce::TextButton, 2>& b, int w0, int w1)
    {
        b[1].setBounds (row.removeFromRight (w1).withSizeKeepingCentre (w1, kSegmentH));
        b[0].setBounds (row.removeFromRight (w0).withSizeKeepingCentre (w0, kSegmentH));
        row.removeFromRight (kGroupGap);
    };
    segments (m_speedBtn, 84, 84);
    segments (m_wayBtn, 72, 100);
}

juce::Rectangle<float> TransferView::titleRow() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (kRowTop).withHeight ((float) kRowH);
}

void TransferView::update()
{
    m_proc.getTransfer (m_tr);
    m_curveRamp = m_proc.rampMeasuredDb();
    m_slots.refresh (storable());
}

// 1.x reads its -60..0 dB plot; Scope, the bins the curves' ramp filled.
pns::TransferFit TransferView::fit() const
{
    if (! m_scope) return pns::fitTransfer (m_tr, kLoDb, kHiDb);
    const auto r = shownRampDb();
    return pns::fitRamp (m_tr, r.first, r.second);
}

void TransferView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    if (m_scope) paintScope (g);
    else         paintClassic (g);
}

//==============================================================================
// 1.x's square plot, centred under the button row: its margins and label
// places are 1.x's, so it draws the same pixels through the shared plot.
pns::plot::Plot TransferView::classicPlot() const
{
    auto a = getLocalBounds().toFloat().reduced (8.0f);
    a.removeFromTop ((float) PnsTheme::kButtonHeight + 4.0f);
    const float side = juce::jmin (a.getWidth(), a.getHeight());
    const juce::Rectangle<float> r (a.getX() + (a.getWidth() - side) * 0.5f, a.getY(), side, side);

    pns::plot::PlotGeometry geo;
    geo.marginL = 40.0f; geo.marginR = 12.0f; geo.marginT = 16.0f; geo.marginB = 20.0f;
    geo.dottedGrid = false;
    geo.xLabelGap = 2.0f; geo.xLabelH = 12.0f; geo.xLabelW = 28.0f;
    geo.yLabelInset = 0.0f; geo.yLabelPad = 4.0f; geo.yLabelH = 12.0f;
    geo.zeroLabelBright = false; geo.outline = true;
    geo.zeroLine = false;   // 0 dB is the plot's edge, drawn as grid
    return { m_style, geo, r, pns::plot::Axis::linear (kLoDb, kHiDb), pns::plot::Axis::linear (kLoDb, kHiDb) };
}

void TransferView::paintClassic (juce::Graphics& g)
{
    const auto p = classicPlot();
    if (! p.isValid()) return;
    const auto pr = p.rect();

    p.drawTitle (g, "Output level vs input level", "transfer curve, dB");
    p.drawWell (g);

    std::vector<pns::plot::Tick> ticks;
    for (int v = (int) kLoDb; v <= (int) kHiDb; v += 10)
        ticks.push_back ({ (double) v, juce::String (v) });
    p.drawYGrid (g, ticks);
    p.drawXGrid (g, ticks);

    // Unity (no-change) reference diagonal.
    g.setColour (m_style.zeroLine);
    g.drawLine (p.x (kLoDb), p.y (kLoDb), p.x (kHiDb), p.y (kHiDb), 1.0f);

    auto buildPath = [&] (const std::array<float, kBins>& out,
                          const std::array<bool, kBins>& valid, int& count) -> juce::Path
    {
        juce::Path path;
        bool started = false;
        count = 0;
        for (int b = kClassicFrom; b < kBins; ++b)
        {
            if (! valid[(size_t) b]) continue;
            const float x = p.x (binDb (b)), y = p.y (juce::jlimit (kLoDb, kHiDb, out[(size_t) b]));
            if (! started) { path.startNewSubPath (x, y); started = true; }
            else             path.lineTo (x, y);
            ++count;
        }
        return path;
    };

    // The stored curves, dashed, under the live curve.
    for (const auto& s : stored())
    {
        int fc = 0;
        const juce::Path fp = buildPath (s.out, s.valid, fc);
        if (fc > 1) p.strokeReference (g, fp, m_style.reference, s.dash);
    }

    const auto& out   = m_tr.outDb[Engine::AllWindows];
    const auto& valid = m_tr.valid[Engine::AllWindows];
    int nValid = 0;
    const juce::Path path = buildPath (out, valid, nValid);
    if (nValid > 1)
        p.strokeLine (g, path, m_style.post, 1.5f, m_style.glow);

    // Cursor readout — input level → output level / gain reduction.
    if (nValid > 1 && m_cursor.x >= 0.0f)
    {
        const float cx = juce::jlimit (pr.getX(), pr.getRight(), m_cursor.x);
        const float inDb = (float) p.xValueAt (cx);
        const int b = juce::jlimit (kClassicFrom, kBins - 1,
                                    (int) std::lround ((inDb - Engine::kMinDb) / Engine::kBinW));
        if (valid[(size_t) b])
        {
            const float outDb = juce::jlimit (kLoDb, kHiDb, out[(size_t) b]);
            juce::StringArray rows;
            rows.add (juce::String (inDb, 1) + " dB in");
            rows.add (juce::String (outDb, 1) + " dB out");
            rows.add ("GR " + juce::String (inDb - outDb, 1) + " dB");
            p.drawCursorLine (g, cx, { { p.y (outDb), m_style.post } });
            p.drawCursorBox (g, cx, pr.getY() + 6.0f, 104.0f, rows, m_cursor.locked, pr.getRight());
        }
    }

    p.drawOutline (g);

    if (nValid < 2)
    {
        g.setFont (PnsTheme::fontPrimary());
        g.setColour (m_style.legendText);
        g.drawText (juce::String (PnsNames::kPressMeasure) + " - Pre ramps a tone up in level to map how hard your plugin compresses",
                    getLocalBounds().reduced (20), juce::Justification::centred);
    }
}

//==============================================================================
// Scope: level in vs out (square, on the left) beside the gain change.
namespace
{
pns::plot::PlotGeometry scopeGeometry()
{
    pns::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 8.0f; geo.marginT = 22.0f; geo.marginB = 22.0f;
    geo.dottedGrid = false;
    geo.xLabelGap = 4.0f; geo.xLabelH = 14.0f; geo.xLabelW = 36.0f;
    geo.yLabelInset = 0.0f; geo.yLabelPad = 6.0f; geo.yLabelH = 14.0f;
    geo.zeroLabelBright = false;
    return geo;
}

struct Areas { juce::Rectangle<float> level, gain; };
Areas scopeAreas (juce::Rectangle<int> bounds)
{
    // Under the TEST tabs' row and its gap, where every tab's plot starts.
    auto a = bounds.toFloat().reduced (8.0f, 0.0f);
    a.removeFromTop (TransferView::kRowTop + (float) TransferView::kRowH + TransferView::kRowGap);
    a.removeFromBottom (8.0f);
    constexpr float kGap = 24.0f;
    const float levelW = juce::jmin (a.getHeight(), (a.getWidth() - kGap) * 0.42f);
    Areas r;
    r.level = a.removeFromLeft (levelW);
    a.removeFromLeft (kGap);
    r.gain = a;
    return r;
}

float gridStep (float span, std::initializer_list<float> steps, float maxLines = 6.0f)
{
    for (const float s : steps)
        if (span / s <= maxLines) return s;
    return *(steps.end() - 1);
}
} // namespace

std::pair<double, double> TransferView::shownRampDb() const
{
    for (int c = 0; c < Engine::kCurves; ++c)
        for (const bool v : m_tr.valid[c])
            if (v) return m_curveRamp;
    return { m_ramp.startDb, m_ramp.endDb };
}

TransferView::Range TransferView::inRange() const
{
    const auto r = shownRampDb();
    double from = r.first - pns::kSineRmsUnderPeakDb, to = r.second - pns::kSineRmsUnderPeakDb;
    for (const auto& s : stored())   // a stored curve keeps its whole range beside a narrower ramp
        for (int b = 0; b < kBins; ++b)
            if (s.valid[(size_t) b]) { from = juce::jmin (from, (double) binDb (b)); to = juce::jmax (to, (double) binDb (b)); }
    float lo = (float) std::floor (from / 5.0) * 5.0f;
    float hi = (float) std::ceil  (to   / 5.0) * 5.0f;
    hi = juce::jlimit ((float) kRampMinDb + 10.0f, (float) kRampMaxDb, hi);
    lo = juce::jlimit ((float) kRampMinDb, hi - 10.0f, lo);
    return { lo, hi, gridStep (hi - lo, { 10.0f, 20.0f }, 7.0f) };
}

TransferView::Range TransferView::gainRange() const
{
    const auto r = inRange();
    float mn = 0.0f, mx = 0.0f;
    auto scan = [&] (const std::array<float, kBins>& out, const std::array<bool, kBins>& valid)
    {
        for (int b = 0; b < kBins; ++b)
            if (valid[(size_t) b] && binDb (b) >= r.lo && binDb (b) <= r.hi)
            {
                const float d = out[(size_t) b] - binDb (b);
                mn = juce::jmin (mn, d);
                mx = juce::jmax (mx, d);
            }
    };
    for (int c = 0; c < Engine::kCurves; ++c) scan (m_tr.outDb[c], m_tr.valid[c]);
    for (const auto& s : stored()) scan (s.out, s.valid);
    mn = juce::jmax (mn, -60.0f);   // a gate's floor: keep the rest of the curve readable
    mx = juce::jmin (mx,  24.0f);
    const float step = gridStep (juce::jmax (6.0f, mx - mn), { 3.0f, 6.0f, 12.0f });
    float lo = std::floor (mn / step) * step, hi = std::ceil (mx / step) * step;
    if (hi - lo < 2.0f * step) lo = hi - 2.0f * step;   // at least -6 dB with no reduction
    return { lo, hi, step };
}

pns::plot::Plot TransferView::levelPlot() const
{
    const auto r = inRange();
    return { m_style, scopeGeometry(), scopeAreas (getLocalBounds()).level,
             pns::plot::Axis::linear (r.lo, r.hi), pns::plot::Axis::linear (r.lo, r.hi) };
}

pns::plot::Plot TransferView::gainPlot() const
{
    const auto r = inRange();
    const auto gr = gainRange();
    return { m_style, scopeGeometry(), scopeAreas (getLocalBounds()).gain,
             pns::plot::Axis::linear (r.lo, r.hi), pns::plot::Axis::linear (gr.lo, gr.hi) };
}

juce::Rectangle<float> TransferView::levelPlotRectForTest() const { return m_scope ? levelPlot().rect() : classicPlot().rect(); }
juce::Rectangle<float> TransferView::gainPlotRectForTest()  const { return m_scope ? gainPlot().rect()  : juce::Rectangle<float>(); }

// What to draw: the ways up and down apart when Pre says which is which,
// else every window (an older Pre, or the injected test seam).
std::vector<TransferView::Series> TransferView::shownSeries() const
{
    auto count = [this] (Engine::Curve c)
    {
        int n = 0;
        for (int b = 0; b < kBins; ++b) n += m_tr.valid[c][(size_t) b] ? 1 : 0;
        return n;
    };
    std::vector<Series> series;
    const bool up = count (Engine::Rising) > 1, down = count (Engine::Falling) > 1;
    if (up || down)
    {
        if (up)   series.push_back ({ Engine::Rising,  m_style.post, down ? "Level rising" : "Your plugin", down ? "up" : "" });
        if (down) series.push_back ({ Engine::Falling, m_style.postAverage, "Level falling", "down" });
    }
    else if (count (Engine::AllWindows) > 1)
        series.push_back ({ Engine::AllWindows, m_style.post, "Your plugin", "" });
    return series;
}

std::vector<pns::plot::LegendItem> TransferView::legendItems (const std::vector<Series>& series) const
{
    std::vector<pns::plot::LegendItem> legend;
    const auto refs = m_slots.legend (m_style.reference, [] (const pns::refs::Curve& c) { return drawable (c); });
    if (series.empty() && refs.empty()) return legend;
    legend.push_back ({ "No change", m_style.reference, true });
    legend.insert (legend.end(), refs.begin(), refs.end());
    for (const auto& s : series) legend.push_back ({ s.name, s.colour, false });
    return legend;
}

// Between the plots (a locked cursor after a resize), the nearer one's edge.
float TransferView::cursorInputDb() const
{
    const auto lp = levelPlot(), gp = gainPlot();
    const float x = m_cursor.x;
    auto dist = [x] (juce::Rectangle<float> r) { return x < r.getX() ? r.getX() - x : x > r.getRight() ? x - r.getRight() : 0.0f; };
    const auto& hp = dist (gp.rect()) < dist (lp.rect()) ? gp : lp;
    return (float) hp.xValueAt (juce::jlimit (hp.rect().getX(), hp.rect().getRight(), x));
}

float TransferView::cursorInputDbForTest() const { return cursorInputDb(); }

void TransferView::paintScope (juce::Graphics& g)
{
    const auto lp = levelPlot(), gp = gainPlot();
    if (! lp.isValid() || ! gp.isValid()) return;
    const auto in = inRange();
    const auto f  = fit();

    auto ticksFor = [] (const Range& r)   // the step's multiples: 0 dB is one whenever it is in range
    {
        std::vector<pns::plot::Tick> t;
        for (float v = std::ceil (r.lo / r.step - 0.001f) * r.step; v <= r.hi + 0.01f; v += r.step)
            t.push_back ({ (double) v, dbText (v) });
        return t;
    };
    const auto inTicks = ticksFor (in);
    const auto grTicks = ticksFor (gainRange());

    const auto series = shownSeries();
    const auto storedNow = stored();

    // A curve clamped to the axis's ends stays half the wider stroke (live or
    // stored) inside the well, drawn whole on the floor or the top (#134).
    const float inset = juce::jmax (m_style.postStroke, m_style.referenceStroke);
    auto pathOf = [&] (const pns::plot::Plot& p, const std::array<float, kBins>& out,
                       const std::array<bool, kBins>& valid, bool gain)
    {
        juce::Path path;
        bool started = false;
        const auto& ya = p.yAxis();
        for (int b = 0; b < kBins; ++b)
        {
            const float x = binDb (b);
            if (! valid[(size_t) b] || x < in.lo || x > in.hi) continue;
            const float v = gain ? out[(size_t) b] - x : out[(size_t) b];
            const float px = p.x (x), py = p.yInWell (p.y (juce::jlimit ((float) ya.lo, (float) ya.hi, v)), inset);
            if (! started) { path.startNewSubPath (px, py); started = true; }
            else             path.lineTo (px, py);
        }
        return path;
    };

    // One legend for both plots, in the gain plot's header (or its well, if
    // the header is too narrow for it beside the title).
    const auto legend = legendItems (series);

    auto drawOne = [&] (const pns::plot::Plot& p, bool gain, const juce::String& title, const juce::String& tech)
    {
        p.drawTitle (g, title, tech);
        p.drawWell (g);
        p.drawYGrid (g, gain ? grTicks : inTicks);
        p.drawXGrid (g, inTicks);

        {
            // Curves keep half a stroke inside the well (pathOf), and its rounded
            // corners trim them and the unity line, which runs corner to corner (#134).
            juce::Graphics::ScopedSaveState inWell (g);
            p.clipToWell (g);
            if (! gain)
            {
                juce::Path unity;
                unity.startNewSubPath (p.x (in.lo), p.y (in.lo));
                unity.lineTo (p.x (in.hi), p.y (in.hi));
                p.strokeReference (g, unity);
            }
            // Stored curves offset as the live one is, so they coincide at an edge.
            for (const auto& s : storedNow)
                p.strokeReference (g, pathOf (p, s.out, s.valid, gain), m_style.reference, s.dash);
            for (const auto& s : series)
                p.strokeLine (g, pathOf (p, m_tr.outDb[s.curve], m_tr.valid[s.curve], gain), s.colour,
                              m_style.postStroke, m_style.glow);
        }
        if (f.compresses)   // named once, where the curve leaves the top of the well clear
            p.drawMark (g, f.kneeDb, gain ? juce::String() : "Threshold " + dbText (f.kneeDb) + " dB");
        p.drawOutline (g);
    };
    const juce::String gainTitle = "Gain change", gainTech = "dB, out minus in";
    drawOne (lp, false, "Level in vs out", "dBFS");
    drawOne (gp, true,  gainTitle, gainTech);

    if (! legend.empty())
    {
        auto textW = [] (const juce::Font& font, const juce::String& t)
        {
            juce::GlyphArrangement ga;
            ga.addLineOfText (font, t, 0.0f, 0.0f);
            return ga.getBoundingBox (0, -1, true).getWidth();
        };
        // drawTitle's layout: 2 px in, the plain name, 8 px, the technical term.
        const float titleRight = gp.area().getX() + 2.0f + textW (m_style.titleFont, gainTitle.toUpperCase())
                               + 8.0f + textW (m_style.titleTechFont, gainTech);
        const juce::Rectangle<float> header (gp.rect().getX(), gp.area().getY(), gp.rect().getWidth(), 14.0f);
        if (gp.legendWidth (legend) + 16.0f <= header.getRight() - titleRight) gp.drawLegend (g, legend, header);
        else                                                                   gp.drawLegend (g, legend);
    }

    // Cursor: one input level, on both plots; the readout on the gain plot,
    // the wider of the two.
    if (! series.empty() && m_cursor.x >= 0.0f)
    {
        const float inDb = cursorInputDb();
        const int b = juce::jlimit (0, kBins - 1, (int) std::lround ((inDb - Engine::kMinDb) / Engine::kBinW));

        juce::StringArray rows;
        rows.add (juce::String (inDb, 1) + " dB in");
        std::vector<pns::plot::Plot::CursorDot> lDots, gDots;
        for (const auto& s : series)
        {
            if (! m_tr.valid[s.curve][(size_t) b]) continue;
            const float out = m_tr.outDb[s.curve][(size_t) b];
            const juce::String tag = s.shortName.isEmpty() ? juce::String() : s.shortName + "  ";
            rows.add (tag + juce::String (out, 1) + " dB out, " + juce::String (out - inDb, 1) + " dB");
            const float w = pns::plot::Plot::kCursorDot;   // whole, inside the well, over the curve there
            lDots.push_back ({ lp.yInWell (lp.y (juce::jlimit ((float) lp.yAxis().lo, (float) lp.yAxis().hi, out)), w), s.colour });
            gDots.push_back ({ gp.yInWell (gp.y (juce::jlimit ((float) gp.yAxis().lo, (float) gp.yAxis().hi, out - inDb)), w), s.colour });
        }
        const float gx = gp.x (inDb);
        lp.drawCursorLine (g, lp.x (inDb), lDots);
        gp.drawCursorLine (g, gx, gDots);
        if (rows.size() > 1)
            gp.drawCursorBox (g, gx, gp.rect().getY() + 30.0f, 188.0f, rows, m_cursor.locked, gp.rect().getRight());
    }

    if (series.empty())
    {
        g.setFont (m_style.legendFont.withHeight (m_style.legendFont.getHeight() + 2.0f));
        g.setColour (m_style.legendText);
        g.drawText (juce::String (PnsNames::kPressMeasure) + " - Pre ramps a tone from " + dbText (m_ramp.startDb) + " to " + dbText (m_ramp.endDb)
                        + " dBFS to map how hard your plugin compresses",
                    getLocalBounds().reduced (20), juce::Justification::centred);
    }
}

//==============================================================================
PnsTheme::Summary TransferView::summary() const
{
    const auto f = fit();
    if (! f.measured)
        return { "Press Measure  -  Pre ramps a tone up in level to map how hard your plugin compresses." };

    // Under the line the output tracks: a gate, an expander or a raised floor, named (#121).
    juce::String floor;
    if (f.floor == pns::TransferFit::Floor::Gate)  floor = "  -  gated below " + dbText (f.floorToDb) + " dB";
    if (f.floor == pns::TransferFit::Floor::Expander) floor = "  -  expanding below " + dbText (f.floorToDb) + " dB";
    if (f.floor == pns::TransferFit::Floor::Raised) floor = "  -  noise floor or upward compression below " + dbText (f.floorToDb) + " dB";

    juce::String hyst;
    if (f.hysteresis)
        hyst = "  -  up to " + juce::String (f.hystMaxDb, 1) + " dB different coming down (slow release or hysteresis)";

    if (! f.compresses)
        return { "No compression across the measured range  -  " + dbText (f.fromDb) + " to " + dbText (f.toDb) + " dB" + floor + hyst,
                 false, "Ratio", "1.0", ":1" };

    const juce::String ratio = f.limiting ? juce::String ("limiting (output stops rising)")
                                          : "ratio about " + juce::String (f.ratio, 1) + ":1";
    const juce::String where = f.fromStart ? "Already compressing at " + dbText (f.kneeDb) + " dB, where the ramp starts"
                                           : "Starts compressing near " + dbText (f.kneeDb) + " dB";
    return { where + "  -  " + ratio + floor + hyst,
             false, "Ratio", f.limiting ? juce::String ("Limit") : juce::String (f.ratio, 1),
             f.limiting ? "" : ":1" };
}

//==============================================================================
void TransferView::saveState (juce::ValueTree& v) const
{
    v.setProperty ("rampStartDb", m_ramp.startDb, nullptr);
    v.setProperty ("rampEndDb",   m_ramp.endDb,   nullptr);
    v.setProperty ("rampToneHz",  m_ramp.toneHz,  nullptr);
    v.setProperty ("rampSeconds", m_ramp.seconds, nullptr);
    v.setProperty ("rampBack",    m_ramp.back,    nullptr);

    // The stored curves are the processor's store's now (#55): the old
    // frozen-curve keys go, so a cleared curve can't come back from them.
    for (const auto* k : { "frozen", "frozenCurve", "frozenValid", "frozenCurveFull", "frozenValidFull" })
        v.removeProperty (k, nullptr);
}

void TransferView::loadState (const juce::ValueTree& v)
{
    // A number, or NaN (which sanitize turns into the default): a property
    // that isn't one would otherwise read as 0.
    auto num = [&v] (const char* key, double def)
    {
        if (! v.hasProperty (key)) return def;
        const auto& x = v[key];
        if (x.isString())
        {
            const auto t = x.toString().trim();
            if (t.isEmpty() || ! t.containsOnly ("0123456789+-.eE")) return std::numeric_limits<double>::quiet_NaN();
            return t.getDoubleValue();
        }
        return (double) x;
    };
    const Ramp d;
    Ramp r;
    r.startDb = num ("rampStartDb", d.startDb);
    r.endDb   = num ("rampEndDb",   d.endDb);
    r.toneHz  = num ("rampToneHz",  d.toneHz);
    r.seconds = num ("rampSeconds", d.seconds);
    r.back    = (bool) v.getProperty ("rampBack", d.back);
    setRamp (r);

    // A project from before the store (#55) kept one frozen curve here:
    // -100..0 dB under its own keys, else (1.x's, or the full one unreadable)
    // 1.x's -60..0 dB. It becomes the first slot, once.
    std::array<float, kBins> out {};
    std::array<bool,  kBins> valid {};
    auto read = [&] (const char* curveKey, const char* validKey)
    {
        std::vector<float> curve;
        if (! pns::state::decodeFloats (v[curveKey].toString(), curve)) return false;
        out = {}; valid = {};
        if (curve.size() == (size_t) kBins)
        {
            std::copy (curve.begin(), curve.end(), out.begin());
            return pns::state::decodeBools (v[validKey].toString(), valid);
        }
        if (curve.size() != (size_t) kClassicBins) return false;
        std::array<bool, kClassicBins> old {};
        if (! pns::state::decodeBools (v[validKey].toString(), old)) return false;
        std::copy (curve.begin(), curve.end(), out.begin() + kClassicFrom);
        std::copy (old.begin(), old.end(), valid.begin() + kClassicFrom);
        return true;
    };
    if ((bool) v.getProperty ("frozen", false) && m_proc.references().takeLegacy (pns::refs::Tab::Compression)
        && (read ("frozenCurveFull", "frozenValidFull") || read ("frozenCurve", "frozenValid")))
    {
        pns::refs::Curve c;
        c.name = "Frozen";
        c.series["out"].assign (out.begin(), out.end());
        auto& vs = c.series["valid"];
        for (const bool b : valid) vs.push_back (b ? 1.0f : 0.0f);
        m_proc.references().add (pns::refs::Tab::Compression, std::move (c));
    }
    m_slots.refresh (storable());
    repaint();
}
