#include "Post/Names.h"
#include "TransferView.h"

#include <limits>
#include "ViewCommon.h"

#include <algorithm>
#include <cmath>

namespace
{
float binDb (int b) { return scope::TransferEngine::kMinDb + (float) b * scope::TransferEngine::kBinW; }

// The saved frozen curve's older keys hold -60..0 dB (1.x's plot): the
// engine's bins from here up. Kept so older projects load, and 1.x reads ours.
constexpr int kClassicFrom = (int) ((-60.0f - scope::TransferEngine::kMinDb) / scope::TransferEngine::kBinW);
constexpr int kClassicBins = scope::TransferEngine::kBins - kClassicFrom;
static_assert (kClassicBins == PostProcessor::kDynBins, "1.x's plot ends at 0 dBFS, as the engine does");

juce::String dbText (double db) { return juce::String (juce::roundToInt (db)); }
} // namespace

//==============================================================================
// TransferView — measured dynamics transfer curve (output vs input level)
//==============================================================================
TransferView::TransferView (PostProcessor& p)
    : m_proc (p), m_slots (p.references(), scope::refs::Tab::Compression, 1)   // pattern 0 is "No change"'s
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

    // The ramp's way back and speed: two segments each.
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
            addAndMakeVisible (b);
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

// Something to keep: a curve of more than one level.
bool TransferView::storable() const
{
    int n = 0;
    for (const bool v : m_tr.valid[Engine::AllWindows]) n += v ? 1 : 0;
    return n > 1;
}

// Every window's curve and which bins it filled, with the ramp it was taken with.
std::optional<scope::refs::Curve> TransferView::captureCurve() const
{
    if (! storable()) return std::nullopt;
    scope::refs::Curve c;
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

scope::exporting::Table TransferView::exportTable() const
{
    scope::exporting::Table t;
    const auto in = inRange();
    const auto ramp = shownRampDb();
    t.settings = { { "Ramp (dBFS peak)", juce::String (ramp.first, 1) + " to " + juce::String (ramp.second, 1) },
                   { "Tone (Hz)", juce::String (m_ramp.toneHz, 0) },
                   { "Sample rate (Hz)", juce::String (m_tr.sampleRate, 0) } };
    t.xName = "Input (dBFS)";
    std::vector<int> bins;
    for (int b = 0; b < kBins; ++b)
        if (binDb (b) >= in.lo && binDb (b) <= in.hi) { bins.push_back (b); t.x.push_back (binDb (b)); }

    auto curve = [&] (const juce::String& name, auto&& out, auto&& valid)
    {
        t.add (name + " out (dBFS)");
        t.add (name + " gain (dB)");
        auto& level = t.columns[t.columns.size() - 2].values;
        auto& gain  = t.columns.back().values;
        for (size_t i = 0; i < bins.size(); ++i)
        {
            const auto b = (size_t) bins[i];
            if (! valid (b) || ! std::isfinite (out (b))) continue;
            level[i] = out (b);
            gain[i]  = out (b) - binDb ((int) b);
        }
    };
    for (const auto& s : shownSeries())
        curve (s.name, [&] (size_t b) { return (double) m_tr.outDb[s.curve][b]; },
                       [&] (size_t b) { return (bool) m_tr.valid[s.curve][b]; });
    for (const auto& c : m_slots.slots())
        if (drawable (c))
            curve (c.name, [&] (size_t b) { return (double) (*c.get ("out"))[b]; },
                           [&] (size_t b) { return (*c.get ("valid"))[b] > 0.5f; });
    return t;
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
    m_zoom.down (e.position, [this] (int i) { return scopePlot (i); });
    // The second press of a double-click is mouseDoubleClick's.
    if (e.getNumberOfClicks() < 2 && m_cursor.down (e.position, cursorInPlot (e.position))) repaint();
}

void TransferView::mouseDrag (const juce::MouseEvent& e)
{
    if (! m_zoom.drag (e.position)) return;
    if (m_zoom.started()) m_cursor.cancelDown();   // a drag, not a click
    repaint();
}

void TransferView::mouseUp (const juce::MouseEvent& e)
{
    const auto before = std::make_pair (levelPlot(), gainPlot());
    if (! m_zoom.up (e.position, [this] (int i) { return scopePlot (i); })) return;
    keepCursor (before.first, before.second);
    repaint();
}

void TransferView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const auto before = std::make_pair (levelPlot(), gainPlot());
    if (! m_zoom.wheel (e.position, w, [this] (int i) { return scopePlot (i); })) return;
    keepCursor (before.first, before.second);
    repaint();
}

void TransferView::mouseDoubleClick (const juce::MouseEvent& e)
{
    m_cursor.cancelDown();   // its first press was no click: the lock stays as it was
    const auto before = std::make_pair (levelPlot(), gainPlot());
    if (m_zoom.doubleClick (e.position, [this] (int i) { return scopePlot (i); }))
        keepCursor (before.first, before.second);
    repaint();
}

// A locked cursor stays on its input level across a zoom change: on the plot
// its x is read from (cursorInputDb's choice), at that level's new x.
void TransferView::keepCursor (const scope::plot::Plot& lpBefore, const scope::plot::Plot& gpBefore)
{
    if (! m_cursor.locked || m_cursor.x < 0.0f) return;
    const float x = m_cursor.x;
    auto dist = [x] (juce::Rectangle<float> r) { return x < r.getX() ? r.getX() - x : x > r.getRight() ? x - r.getRight() : 0.0f; };
    const bool onGain = dist (gpBefore.rect()) < dist (lpBefore.rect());
    if (onGain) m_lockedX.keep (m_cursor.x, true, gpBefore, gainPlot());
    else        m_lockedX.keep (m_cursor.x, true, lpBefore, levelPlot());
}

void TransferView::resized()
{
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
    return TitleRow::in (getLocalBounds());
}

void TransferView::update()
{
    m_proc.getTransfer (m_tr);
    m_curveRamp = m_proc.rampMeasuredDb();
    m_slots.refresh (storable());
}

// The fit reads the bins the curves' ramp filled.
scope::TransferFit TransferView::fit() const
{
    const auto r = shownRampDb();
    return scope::fitRamp (m_tr, r.first, r.second);
}

void TransferView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    paintScope (g);
}

//==============================================================================
// Scope: level in vs out (square, on the left) beside the gain change.
namespace
{
scope::plot::PlotGeometry scopeGeometry()
{
    scope::plot::PlotGeometry geo;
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
    auto a = TitleRow::below (bounds);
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
    double from = r.first - scope::kSineRmsUnderPeakDb, to = r.second - scope::kSineRmsUnderPeakDb;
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

scope::plot::Plot TransferView::levelPlot() const
{
    const auto r = inRange();
    return { m_style, scopeGeometry(), scopeAreas (getLocalBounds()).level,
             m_zoom[0].x (scope::plot::Axis::linear (r.lo, r.hi)), m_zoom[0].y (scope::plot::Axis::linear (r.lo, r.hi)) };
}

scope::plot::Plot TransferView::gainPlot() const
{
    const auto r = inRange();
    const auto gr = gainRange();
    return { m_style, scopeGeometry(), scopeAreas (getLocalBounds()).gain,
             m_zoom[1].x (scope::plot::Axis::linear (r.lo, r.hi)), m_zoom[1].y (scope::plot::Axis::linear (gr.lo, gr.hi)) };
}

juce::Rectangle<float> TransferView::levelPlotRectForTest() const { return levelPlot().rect(); }
juce::Rectangle<float> TransferView::gainPlotRectForTest()  const { return gainPlot().rect(); }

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

std::vector<scope::plot::LegendItem> TransferView::legendItems (const std::vector<Series>& series) const
{
    std::vector<scope::plot::LegendItem> legend;
    const auto refs = m_slots.legend (m_style.reference, [] (const scope::refs::Curve& c) { return drawable (c); });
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

// The step's multiples: 0 dB is one whenever it is in range.
std::vector<scope::plot::Tick> TransferView::ticksFor (const Range& r)
{
    std::vector<scope::plot::Tick> t;
    for (float v = std::ceil (r.lo / r.step - 0.001f) * r.step; v <= r.hi + 0.01f; v += r.step)
        t.push_back ({ (double) v, r.step < 1.0f ? scope::plot::valueLabel (v, r.step) : dbText (v) });   // a zoomed 0.5 dB step
    return t;
}

// Zoomed, round steps for the range shown.
std::vector<scope::plot::Tick> TransferView::ticksOn (const scope::plot::Axis& a, const Range& r)
{
    if (a.clamp) return ticksFor (r);
    const float span = (float) std::abs (a.hi - a.lo);
    const Range z { (float) juce::jmin (a.lo, a.hi), (float) juce::jmax (a.lo, a.hi),
                    gridStep (span, { 0.5f, 1.0f, 2.0f, 3.0f, 5.0f, 10.0f, 20.0f }) };
    return ticksFor (z);
}

// One curve over the input range: the output level, or (gain) out minus in.
// A curve clamped to the axis's ends stays half the wider stroke (live or
// stored) inside the well, drawn whole on the floor or the top.
juce::Path TransferView::curvePath (const scope::plot::Plot& p, const std::array<float, kBins>& out,
                                    const std::array<bool, kBins>& valid, bool gain, const Range& in) const
{
    const float inset = juce::jmax (m_style.postStroke, m_style.referenceStroke);
    juce::Path path;
    bool started = false;
    const auto& ya = p.yAxis();
    for (int b = 0; b < kBins; ++b)
    {
        const float x = binDb (b);
        if (! valid[(size_t) b] || x < in.lo || x > in.hi) continue;
        const float v = gain ? out[(size_t) b] - x : out[(size_t) b];
        const float px = p.x (x), py = ya.clamp ? p.yInWell (p.y (juce::jlimit ((float) ya.lo, (float) ya.hi, v)), inset)
                                                : p.y (v);   // zoomed: past the ends, the well clips it
        if (! started) { path.startNewSubPath (px, py); started = true; }
        else             path.lineTo (px, py);
    }
    return path;
}

namespace
{
constexpr const char* kGainTitle = "Gain change";
constexpr const char* kGainTech  = "dB, out minus in";
}

void TransferView::paintScope (juce::Graphics& g)
{
    const auto lp = levelPlot(), gp = gainPlot();
    if (! lp.isValid() || ! gp.isValid()) return;

    // What both plots share: the input range, the fit, the curves shown and
    // stored, and the one legend for both.
    const auto series = shownSeries();
    const ScopePass pass { inRange(), fit(), series, stored(), legendItems (series) };
    drawPlot (g, lp, false, pass, "Level in vs out", "dBFS");
    drawPlot (g, gp, true,  pass, kGainTitle, kGainTech);
    drawSharedLegend (g, gp, pass.legend);
    drawCursor (g, lp, gp, pass.series);
    if (series.empty()) drawMeasurePrompt (g);
}

// One plot: its title, well and grid, the curves (Pre's unity line on the
// level plot), the threshold mark and the zoom band and note.
void TransferView::drawPlot (juce::Graphics& g, const scope::plot::Plot& p, bool gain, const ScopePass& pass,
                             const juce::String& title, const juce::String& tech) const
{
    const auto& in = pass.in;
    p.drawTitle (g, title, tech);
    p.drawWell (g);
    p.drawYGrid (g, ticksOn (p.yAxis(), gain ? gainRange() : in));
    p.drawXGrid (g, ticksOn (p.xAxis(), in));

    {
        // Curves keep half a stroke inside the well (curvePath), and its rounded
        // corners trim them and the unity line, which runs corner to corner.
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
        for (const auto& s : pass.stored)
            p.strokeReference (g, curvePath (p, s.out, s.valid, gain, in), m_style.reference, s.dash);
        for (const auto& s : pass.series)
            p.strokeLine (g, curvePath (p, m_tr.outDb[s.curve], m_tr.valid[s.curve], gain, in), s.colour,
                          m_style.postStroke, m_style.glow);
    }
    if (pass.fit.compresses)   // named once, where the curve leaves the top of the well clear
        p.drawMark (g, pass.fit.kneeDb, gain ? juce::String() : "Threshold " + dbText (pass.fit.kneeDb) + " dB");
    m_zoom.drawBand (g, gain ? 1 : 0, p);
    // The zoom note keeps clear of the gain plot's legend, which falls back into its well when the header has no room.
    m_zoom.drawNote (g, gain ? 1 : 0, p, { gain ? p.legendBounds (pass.legend) : juce::Rectangle<float>() });
}

// One legend for both plots, in the gain plot's header beside its title,
// or in its well when the header is too narrow for it.
void TransferView::drawSharedLegend (juce::Graphics& g, const scope::plot::Plot& gp,
                                     const std::vector<scope::plot::LegendItem>& legend) const
{
    if (legend.empty()) return;
    const auto textW = ViewTheme::textWidthExact;
    // drawTitle's layout: 2 px in, the plain name, 8 px, the technical term.
    const float titleRight = gp.area().getX() + 2.0f + textW (m_style.titleFont, juce::String (kGainTitle).toUpperCase())
                           + 8.0f + textW (m_style.titleTechFont, kGainTech);
    const juce::Rectangle<float> header (gp.rect().getX(), gp.area().getY(), gp.rect().getWidth(), 14.0f);
    if (gp.legendWidth (legend) + 16.0f <= header.getRight() - titleRight) gp.drawLegend (g, legend, header);
    else                                                                   gp.drawLegend (g, legend);
}

// Cursor: one input level, on both plots; the readout on the gain plot,
// the wider of the two.
void TransferView::drawCursor (juce::Graphics& g, const scope::plot::Plot& lp, const scope::plot::Plot& gp,
                               const std::vector<Series>& series) const
{
    if (series.empty() || m_cursor.x < 0.0f) return;
    const float inDb = cursorInputDb();
    const int b = juce::jlimit (0, kBins - 1, (int) std::lround ((inDb - Engine::kMinDb) / Engine::kBinW));

    juce::StringArray rows;
    rows.add (juce::String (inDb, 1) + " dB in");
    std::vector<scope::plot::Plot::CursorDot> lDots, gDots;
    for (const auto& s : series)
    {
        if (! m_tr.valid[s.curve][(size_t) b]) continue;
        const float out = m_tr.outDb[s.curve][(size_t) b];
        const juce::String tag = s.shortName.isEmpty() ? juce::String() : s.shortName + "  ";
        rows.add (tag + juce::String (out, 1) + " dB out, " + juce::String (out - inDb, 1) + " dB");
        const float w = scope::plot::Plot::kCursorDot;   // whole, inside the well, over the curve there
        lDots.push_back ({ lp.yInWell (lp.y (juce::jlimit ((float) lp.yAxis().lo, (float) lp.yAxis().hi, out)), w), s.colour });
        gDots.push_back ({ gp.yInWell (gp.y (juce::jlimit ((float) gp.yAxis().lo, (float) gp.yAxis().hi, out - inDb)), w), s.colour });
    }
    const float gx = gp.x (inDb);
    lp.drawCursorLine (g, lp.x (inDb), lDots);
    gp.drawCursorLine (g, gx, gDots);
    if (rows.size() > 1)
        gp.drawCursorBox (g, gx, gp.rect().getY() + 30.0f, 188.0f, rows, m_cursor.locked, gp.rect().getRight());
}

// Before any measurement: what Measure does, across the view.
void TransferView::drawMeasurePrompt (juce::Graphics& g) const
{
    g.setFont (m_style.legendFont.withHeight (m_style.legendFont.getHeight() + 2.0f));
    g.setColour (m_style.legendText);
    g.drawText (juce::String (Names::kPressMeasure) + " - Pre ramps a tone from " + dbText (m_ramp.startDb) + " to " + dbText (m_ramp.endDb)
                    + " dBFS to map how hard your plugin compresses",
                getLocalBounds().reduced (20), juce::Justification::centred);
}

//==============================================================================
ViewTheme::Summary TransferView::summary() const
{
    const auto f = fit();
    if (! f.measured)
        return { "Press Measure  -  Pre ramps a tone up in level to map how hard your plugin compresses." };

    // Under the line the output tracks: a gate, an expander or a raised floor, named.
    juce::String floor;
    if (f.floor == scope::TransferFit::Floor::Gate)  floor = "  -  gated below " + dbText (f.floorToDb) + " dB";
    if (f.floor == scope::TransferFit::Floor::Expander) floor = "  -  expanding below " + dbText (f.floorToDb) + " dB";
    if (f.floor == scope::TransferFit::Floor::Raised) floor = "  -  noise floor or upward compression below " + dbText (f.floorToDb) + " dB";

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

    // The stored curves are the processor's store's now: the old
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

    // A project from before the store kept one frozen curve here:
    // -100..0 dB under its own keys, else (1.x's, or the full one unreadable)
    // 1.x's -60..0 dB. It becomes the first slot, once.
    std::array<float, kBins> out {};
    std::array<bool,  kBins> valid {};
    auto read = [&] (const char* curveKey, const char* validKey)
    {
        std::vector<float> curve;
        if (! scope::state::decodeFloats (v[curveKey].toString(), curve)) return false;
        out = {}; valid = {};
        if (curve.size() == (size_t) kBins)
        {
            std::copy (curve.begin(), curve.end(), out.begin());
            return scope::state::decodeBools (v[validKey].toString(), valid);
        }
        if (curve.size() != (size_t) kClassicBins) return false;
        std::array<bool, kClassicBins> old {};
        if (! scope::state::decodeBools (v[validKey].toString(), old)) return false;
        std::copy (curve.begin(), curve.end(), out.begin() + kClassicFrom);
        std::copy (old.begin(), old.end(), valid.begin() + kClassicFrom);
        return true;
    };
    if ((bool) v.getProperty ("frozen", false) && m_proc.references().takeLegacy (scope::refs::Tab::Compression)
        && (read ("frozenCurveFull", "frozenValidFull") || read ("frozenCurve", "frozenValid")))
    {
        scope::refs::Curve c;
        c.name = "Frozen";
        c.series["out"].assign (out.begin(), out.end());
        auto& vs = c.series["valid"];
        for (const bool b : valid) vs.push_back (b ? 1.0f : 0.0f);
        m_proc.references().add (scope::refs::Tab::Compression, std::move (c));
    }
    m_slots.refresh (storable());
    repaint();
}
