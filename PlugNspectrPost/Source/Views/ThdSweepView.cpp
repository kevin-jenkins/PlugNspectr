#include "../PnsNames.h"
#include "ThdSweepView.h"
#include "ViewCommon.h"

#include <algorithm>
#include <cmath>

namespace
{
// The legend's names: THD through the plugin, over the level the
// measurement's own noise would read as THD.
const char* const kThdName   = "Through your plugin";
const char* const kFloorName = "Measurement floor";

// THD in dB below the tone: 1 % is -40 dB. Floored where the Harmonics tab's
// readouts floor it (a ratio of 1e-15).
float pctToDb (float pct) { return 20.0f * std::log10 (juce::jmax (pct, 1.0e-13f) / 100.0f); }

// The fill under each stretch of a curve, down to the well's floor, ending
// where that stretch ends: a reading that stops short of the axis's top (the
// harmonics past the sweep, a clean top end under the floor) leaves no fill
// over what wasn't read.
void fillUnderRuns (juce::Graphics& g, const pns::plot::Plot& p, const juce::Path& curve, juce::Colour c)
{
    const float floorY = p.rect().getBottom();
    juce::Path fill;
    float startX = 0.0f, endX = 0.0f;
    bool open = false;
    auto close = [&]
    {
        if (! open) return;
        fill.lineTo (endX, floorY);
        fill.lineTo (startX, floorY);
        fill.closeSubPath();
        open = false;
    };
    for (juce::Path::Iterator it (curve); it.next();)
    {
        if (it.elementType == juce::Path::Iterator::startNewSubPath)
        {
            close();
            fill.startNewSubPath (it.x1, it.y1);
            startX = endX = it.x1;
            open = true;
        }
        else if (it.elementType == juce::Path::Iterator::lineTo && open)
        {
            fill.lineTo (it.x1, it.y1);
            endX = it.x1;
        }
    }
    close();
    g.setColour (c);
    g.fillPath (fill);
}

juce::String dbText (float db) { return juce::String (juce::roundToInt (db)) + " dB"; }

// The banner's figure for a THD: in % while that reads, in dB below the tone
// once it would round to 0.000 %, and no deeper than -180 dB (a bit-exact
// path reads 0).
struct HeroThd { juce::String value, unit; };
HeroThd heroThd (float pct)
{
    if (pct >= 0.0005f) return { PnsTheme::fmtPct (pct).dropLastCharacters (1), "%" };
    const int db = juce::roundToInt (20.0f * std::log10 (juce::jmax (pct, 1.0e-13f) / 100.0f));
    return { db < -180 ? juce::String ("<-180") : juce::String (db), "dB" };
}

// A level in % and dB below the tone; under 0.0005 % the percentage rounds
// to nothing, so the dB alone.
juce::String levelText (float pct)
{
    if (pct < 0.0005f) return dbText (pctToDb (pct));
    return PnsTheme::fmtPct (pct) + " (" + dbText (pctToDb (pct)) + ")";
}

float textWidth (const juce::Font& f, const juce::String& t)
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, t, 0.0f, 0.0f);
    return std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
}

// 1.3.0's frozen curve (the stepped sweep): kLegacyBins %THD values on a
// log grid, 50 Hz to 5 kHz, saved as "frozenCurve" and "frozenValid".
constexpr int    kLegacyBins = 120;
constexpr double kLegacyLoHz = 50.0, kLegacyHiHz = 5000.0;

const char* const kNotHearingPre = "Post isn't hearing Pre's sweep - check the routing (Pre before the plugin, Post after it, on the same track)";

// THD read clear of the floor at point i (not "<fl").
bool thdRead (const pns::SweepDistortion& d, int i) { return d.thdOk[(size_t) i] && ! d.thdFl[(size_t) i]; }

juce::String hzText (double f)
{
    return f >= 1000.0 ? juce::String (f / 1000.0, 2) + " kHz" : juce::String ((int) std::lround (f)) + " Hz";
}
} // namespace

//==============================================================================
ThdSweepView::ThdSweepView (PlugNspectrPostProcessor& p) : m_proc (p)
{
    m_proc.startSweepBackground();   // analyses each capture off the message thread

    m_measureBtn.setClickingTogglesState (true);
    m_measureBtn.getProperties().set ("armed", true);
    m_measureBtn.onClick = [this]
    {
        m_proc.setSweepMeasuring (m_measureBtn.getToggleState());
        if (onMeasureChanged) onMeasureChanged();
        repaint();
    };
    addAndMakeVisible (m_measureBtn);

    m_freezeBtn.onClick = [this]
    {
        if (m_hasFrozen) m_hasFrozen = false; else doFreeze();
        showFreeze();
        repaint();
    };
    addAndMakeVisible (m_freezeBtn);

    for (int i = 0; i < pns::sweep::kNumLengths; ++i)
    {
        auto& b = m_lengthBtn[(size_t) i];
        b.setButtonText (pns::sweep::kLengths[i].name);
        b.setClickingTogglesState (true);
        b.setRadioGroupId (7201);
        b.setTooltip ("Sweep length: longer reads lower harmonics at the bottom and averages more noise away");
        b.onClick = [this, i] { if (m_lengthBtn[(size_t) i].getToggleState()) selectLength (i); };
        b.setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0)
                           | (i + 1 < pns::sweep::kNumLengths ? juce::Button::ConnectedOnRight : 0));
        addAndMakeVisible (b);
    }
    syncButtons();
}

// The plots' look, and the toolbar's where the style has one: the sweep
// lengths as one segmented group, Freeze as a plain button.
void ThdSweepView::setPlotStyle (const pns::plot::PlotStyle& s)
{
    m_style = s;
    if (s.toolbar) m_toolbarLook.setStyle (*s.toolbar);
    auto* look = s.toolbar ? &m_toolbarLook : nullptr;
    m_freezeBtn.setLookAndFeel (look);
    for (auto& b : m_lengthBtn) b.setLookAndFeel (look);
    repaint();
}

// A new length: the processor drops the capture under way, and Pre must hear
// of it (the editor sends the command), or it keeps playing the old one.
void ThdSweepView::selectLength (int index)
{
    if (index == m_proc.getSweepLength()) return;
    m_proc.setSweepLength (index);
    if (onMeasureChanged) onMeasureChanged();
}

bool ThdSweepView::disarm()
{
    if (! m_proc.isSweepMeasuring()) return false;
    m_proc.setSweepMeasuring (false);
    syncButtons();
    repaint();
    return true;
}

// Buttons follow the processor: a load, the transport or another view may
// have changed what it measures.
void ThdSweepView::syncButtons()
{
    m_measureBtn.setToggleState (m_proc.isSweepMeasuring(), juce::dontSendNotification);
    const int len = m_proc.getSweepLength();
    for (int i = 0; i < pns::sweep::kNumLengths; ++i)
        m_lengthBtn[(size_t) i].setToggleState (i == len, juce::dontSendNotification);
}

void ThdSweepView::update()
{
    syncButtons();
    const float progress = m_proc.getSweepProgress();
    const bool  running  = m_proc.isSweepRunning();
    bool changed = progress != m_progress || running != m_running;
    m_progress = progress;
    m_running  = running;
    if (m_proc.sweepDistortionGeneration() != m_gen)
    {
        m_gen = m_proc.sweepDistortionGeneration();
        m_proc.getSweepDistortion (m_dist);   // the last good result: an unreadable capture doesn't replace it
        changed = true;
    }
    if (changed) repaint();
}

void ThdSweepView::doFreeze()
{
    m_frozenHz.clear();
    m_frozenThd.clear();
    for (int i = 0; i < m_dist.size(); ++i)
        if (thdRead (m_dist, i))
        {
            m_frozenHz.push_back ((float) m_dist.freqHz[(size_t) i]);
            m_frozenThd.push_back (m_dist.thdPct[(size_t) i]);
        }
    m_hasFrozen = m_frozenHz.size() > 1;
    m_frozenLegacy = false;
}

void ThdSweepView::freezeForTest() { doFreeze(); showFreeze(); repaint(); }

void ThdSweepView::showFreeze()
{
    m_freezeBtn.setToggleState (m_hasFrozen, juce::dontSendNotification);
    m_freezeBtn.setButtonText (m_hasFrozen ? "Frozen" : "Freeze");
}

// Right to left along the title row: Measure (where the view shows its own),
// Freeze, then the sweep lengths as one segmented group.
void ThdSweepView::resized()
{
    auto row = titleRow().toNearestInt();
    if (m_measureBtn.isVisible())
    {
        m_measureBtn.setBounds (row.removeFromRight (kButtonW));
        row.removeFromRight (kGroupGap);
    }
    m_freezeBtn.setBounds (row.removeFromRight (kButtonW));
    row.removeFromRight (kGroupGap);
    for (int i = pns::sweep::kNumLengths - 1; i >= 0; --i)
        m_lengthBtn[(size_t) i].setBounds (row.removeFromRight (kSegW));
}

//==============================================================================
double ThdSweepView::rateShown() const
{
    if (m_dist.valid) return m_dist.sampleRate;
    return m_proc.getSampleRate() > 0.0 ? m_proc.getSampleRate() : 48000.0;
}

// The row above the plot: its title at left, the tab's controls at right.
juce::Rectangle<float> ThdSweepView::titleRow() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (kRowTop).withHeight ((float) kRowH);
}

pns::plot::Plot ThdSweepView::plot() const
{
    auto area = getLocalBounds().toFloat().reduced (8.0f, 0.0f);
    area.removeFromTop (kRowTop + (float) kRowH + kRowGap);
    pns::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 4.0f; geo.marginT = 0.0f; geo.marginB = 22.0f;
    geo.zeroLabelBright = false;

    float peak = 0.0f;
    for (int i = 0; i < m_dist.size(); ++i)
        if (m_dist.thdOk[(size_t) i]) peak = juce::jmax (peak, m_dist.thdPct[(size_t) i], m_dist.thdFloorPct[(size_t) i]);
    if (m_hasFrozen)
        for (float v : m_frozenThd) peak = juce::jmax (peak, v);
    // Topped one decade (20 dB) above the highest reading, never above 100 %.
    const float top = pctToDb (std::pow (10.0f, std::ceil (std::log10 (juce::jmax (peak, 1.0e-3f) * 1.5f))));
    const float hi  = juce::jlimit (-kSpanDb / 2.0f, 0.0f, top);
    const double hiHz = std::min (pns::sweepdist::hiHz (rateShown()), pns::sweep::kGridHiHz);
    return { m_style, geo, area, pns::plot::Axis::log (pns::sweepdist::kLoHz, hiHz),
             pns::plot::Axis::linear (hi - kSpanDb, hi) };
}

juce::Path ThdSweepView::curve (const pns::plot::Plot& p, const std::vector<double>& hz, const std::vector<float>& pct,
                                const std::vector<uint8_t>& ok) const
{
    // Points off the axis (a curve frozen at another rate) are left out; a
    // point not read, or with no finite level, breaks the line.
    return pns::plot::curvePath (p, (int) hz.size(),
                                 [&] (int i) { return hz[(size_t) i]; },
                                 // A level that isn't finite gets one, or the reducer would
                                 // drop the point and its break with it.
                                 [&] (int i) { return std::isfinite (pct[(size_t) i]) ? (double) pctToDb (pct[(size_t) i]) : 0.0; },
                                 [&] (int i) { return (ok.empty() || ok[(size_t) i]) && std::isfinite (pct[(size_t) i]) ? 1.0 : 0.0; },
                                 pns::plot::Reduce::None, 0.5);
}

// The floor under everything, the frozen curve, then THD over its fill.
void ThdSweepView::drawCurves (juce::Graphics& g, const pns::plot::Plot& p) const
{
    juce::Graphics::ScopedSaveState clip (g);
    p.clipToWell (g);
    if (m_dist.valid)
        p.strokePre (g, curve (p, m_dist.freqHz, m_dist.thdFloorPct, floorShown()));
    if (m_hasFrozen)
    {
        const std::vector<double> hz (m_frozenHz.begin(), m_frozenHz.end());
        p.strokeReference (g, curve (p, hz, m_frozenThd, {}));
    }
    if (! m_dist.valid) return;
    const auto thd = curve (p, m_dist.freqHz, m_dist.thdPct, thdShown());
    fillUnderRuns (g, p, thd, m_style.post.withMultipliedAlpha (m_style.postFillAlpha));
    p.strokePost (g, thd);
}

// The frozen curve's name: one from 1.3.0 measured something else (H2..H8
// from a stepped tone, noise in its peaks), so it says so.
juce::String ThdSweepView::frozenLabel() const
{
    if (! m_hasFrozen) return {};
    return m_frozenLegacy ? "Frozen (1.3.0, H2-H8)" : "Frozen";
}

std::vector<pns::plot::LegendItem> ThdSweepView::legend() const
{
    std::vector<pns::plot::LegendItem> items;
    if (m_dist.valid)
        items = { { kFloorName, m_style.pre.withMultipliedAlpha (m_style.preAlpha) }, { kThdName, m_style.post } };
    if (m_hasFrozen) items.push_back ({ frozenLabel(), m_style.reference, true });
    return items;
}

// Where the THD line is drawn (read, clear of the floor), and the floor's.
std::vector<uint8_t> ThdSweepView::thdShown() const
{
    std::vector<uint8_t> v ((size_t) m_dist.size());
    for (int i = 0; i < m_dist.size(); ++i) v[(size_t) i] = thdRead (m_dist, i) ? 1 : 0;
    return v;
}

std::vector<uint8_t> ThdSweepView::floorShown() const
{
    std::vector<uint8_t> v ((size_t) m_dist.size());
    for (int i = 0; i < m_dist.size(); ++i) v[(size_t) i] = m_dist.thdOk[(size_t) i] && m_dist.thdFloorPct[(size_t) i] > 0.0f;
    return v;
}

// The cursor readout's rows at point i: frequency, THD (in % and dB below the
// tone), H2, H3 ("<fl" under the floor).
juce::StringArray ThdSweepView::readoutRows (int i) const
{
    juce::StringArray rows;
    rows.add (hzText (m_dist.freqHz[(size_t) i]));
    const float thd = m_dist.thdPct[(size_t) i];
    rows.add (thdName (i) + " " + (m_dist.thdFl[(size_t) i] ? juce::String ("<fl") : levelText (thd)));
    for (int n = 2; n <= 3; ++n)
    {
        if (m_dist.ok (n, i))      rows.add ("H" + juce::String (n) + " " + levelText (m_dist.pct (n, i)));
        else if (m_dist.fl (n, i)) rows.add ("H" + juce::String (n) + " <fl");
    }
    return rows;
}

// "THD", or which harmonics it covers where the top ones are past the sweep.
juce::String ThdSweepView::thdName (int i) const
{
    const int top = m_dist.thdTop[(size_t) i];
    if (top >= pns::sweepdist::kMaxHarmonic) return "THD";
    return top <= 2 ? "THD (H2)" : "THD (H2-H" + juce::String (top) + ")";
}

int ThdSweepView::pointAt (double f) const
{
    int i = 0;
    for (int k = 0; k < m_dist.size(); ++k)
        if (std::abs (std::log (m_dist.freqHz[(size_t) k] / f)) < std::abs (std::log (m_dist.freqHz[(size_t) i] / f))) i = k;
    return i;
}

void ThdSweepView::drawCursor (juce::Graphics& g, const pns::plot::Plot& p) const
{
    if (! m_dist.valid || m_dist.size() == 0 || m_cursor.x < 0.0f) return;
    const auto r  = p.rect();
    const float cx = juce::jlimit (r.getX(), r.getRight(), m_cursor.x);
    const int i = pointAt (p.xValueAt (cx));
    if (! m_dist.thdOk[(size_t) i]) return;
    const float at = m_dist.thdFl[(size_t) i] ? m_dist.thdFloorPct[(size_t) i] : m_dist.thdPct[(size_t) i];
    const float dotY = juce::jlimit (r.getY(), r.getBottom(), p.y (pctToDb (at)));
    p.drawCursorLine (g, cx, { { dotY, m_style.post } });
    const auto rows = readoutRows (i);
    float w = 0.0f;
    for (const auto& row : rows) w = juce::jmax (w, textWidth (m_style.cursorFont, row));
    p.drawCursorBox (g, cx, r.getY() + kLegendClear, w + 18.0f, rows, m_cursor.locked, r.getRight());
}

// What the tab is doing, in words: empty when there is a curve and nothing new.
juce::String ThdSweepView::statusText() const
{
    // A sweep in progress always shows; the routing hint, from the last
    // capture, goes with it.
    if (m_proc.isSweepMeasuring() && m_running)
        return "Sweeping  " + juce::String (juce::roundToInt (m_progress * 100.0f)) + "%"
             + (notHearingPre() ? juce::String ("  -  ") + kNotHearingPre : juce::String());
    if (notHearingPre()) return kNotHearingPre;
    if (m_proc.isSweepMeasuring()) return "Waiting for Pre to play the sweep";
    if (! m_dist.valid)
        return juce::String (PnsNames::kPressMeasure) + " - Pre plays a sweep from 20 Hz up and every harmonic is read from it";
    return {};
}

// The status line at the well's top left: under the legend's row when there
// is one, so the two never overprint.
juce::Rectangle<float> ThdSweepView::statusRect (const pns::plot::Plot& p) const
{
    const auto r = p.rect();
    const float top = r.getY() + (legend().empty() ? 8.0f : kLegendClear - 6.0f);
    return { r.getX() + 10.0f, top, r.getWidth() - 20.0f, 30.0f };
}

// Nothing measured: the message centred in the well. Otherwise the status
// at the well's top left, and the sweep's progress along its bottom.
void ThdSweepView::drawStatus (juce::Graphics& g, const pns::plot::Plot& p) const
{
    const auto text = statusText();
    const auto r = p.rect();
    if (text.isNotEmpty())
    {
        g.setColour (m_style.legendText);
        if (! m_dist.valid && ! m_proc.isSweepMeasuring() && ! notHearingPre())
        {
            g.setFont (m_style.messageFont);
            g.drawFittedText (text, r.reduced (20.0f).toNearestInt(), juce::Justification::centred, 2);
        }
        else
        {
            g.setFont (m_style.legendFont);
            g.drawFittedText (text, statusRect (p).toNearestInt(), juce::Justification::topLeft, 2);
        }
    }
    if (m_running)
    {
        juce::Graphics::ScopedSaveState clip (g);
        p.clipToWell (g);
        g.setColour (m_style.post);
        g.fillRect (r.getX(), r.getBottom() - 2.0f, r.getWidth() * m_progress, 2.0f);
    }
}

void ThdSweepView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    const auto p = plot();
    if (! p.isValid()) return;
    p.drawTitle (g, titleRow(), kPlotTitle, kPlotTech);
    p.drawWell (g);
    p.drawYGrid (g, pns::plot::linearTicks (p.yAxis(), 8));
    p.drawXGrid (g, pns::plot::logTicks (p.xAxis(), p.rect().getWidth(), 36.0f));
    drawCurves (g, p);
    p.drawLegend (g, legend());
    drawStatus (g, p);
    drawCursor (g, p);   // over the status: it's what the mouse asked for
    p.drawOutline (g);
}

//==============================================================================
void ThdSweepView::mouseMove (const juce::MouseEvent& e)
{
    if (m_cursor.move (e.position, plot().contains (e.position))) repaint();
}

void ThdSweepView::mouseExit (const juce::MouseEvent&)
{
    if (m_cursor.exit()) repaint();
}

void ThdSweepView::mouseDown (const juce::MouseEvent& e)
{
    if (m_cursor.down (e.position, plot().contains (e.position))) repaint();
}

PnsTheme::Summary ThdSweepView::summary() const
{
    if (notHearingPre()) return { kNotHearingPre };
    double sum = 0.0; int n = 0, under = 0; float hi = 0.0f; double hiHz = 0.0;
    for (int i = 0; i < m_dist.size(); ++i)
    {
        under += m_dist.thdOk[(size_t) i] && m_dist.thdFl[(size_t) i] ? 1 : 0;
        if (! thdRead (m_dist, i)) continue;
        const float v = m_dist.thdPct[(size_t) i];
        sum += v; ++n;
        if (v > hi) { hi = v; hiHz = m_dist.freqHz[(size_t) i]; }
    }
    if (n < 2 && under > 1)
        return { "Under the measurement floor at every frequency  -  cleaner than the noise lets it read" };
    if (n < 2)
        return { "Press Measure  -  Pre plays a sweep from 20 Hz up and every harmonic is read from it." };
    if (hi < 0.01f)
    {
        const auto hero = heroThd (hi);
        return { "Clean at every frequency  -  under 0.01% distortion", false, "Worst", hero.value, hero.unit };
    }
    return { "Most distortion near " + PnsTheme::fmtHz (hiHz) + "  -  averages " + PnsTheme::fmtPct ((float) (sum / n))
             + " across the sweep", false, "Worst", PnsTheme::fmtPct (hi).dropLastCharacters (1), "%" };
}

//==============================================================================
// Saved: the frozen THD curve as its frequencies and values. A 1.3.0 project
// saved the stepped sweep's 120 bins instead; those convert to the same form
// (each bin's frequency and value, where it was measured). The editor saves
// into a fresh tree, so the old keys don't come along.
void ThdSweepView::saveState (juce::ValueTree& v) const
{
    v.setProperty ("frozen", m_hasFrozen, nullptr);
    if (! m_hasFrozen) return;
    v.setProperty ("frozenFrom130", m_frozenLegacy, nullptr);
    v.setProperty ("frozenHz",  pns::state::encodeFloats (m_frozenHz),  nullptr);
    v.setProperty ("frozenThd", pns::state::encodeFloats (m_frozenThd), nullptr);
}

static bool loadLegacyFrozen (const juce::ValueTree& v, std::vector<float>& hz, std::vector<float>& thd)
{
    std::vector<float> curve;
    std::array<bool, kLegacyBins> valid {};
    if (! pns::state::decodeFloats (v["frozenCurve"].toString(), curve, (size_t) kLegacyBins)
        || ! pns::state::decodeBools (v["frozenValid"].toString(), valid))
        return false;
    for (int b = 0; b < kLegacyBins; ++b)
        if (valid[(size_t) b])
        {
            hz .push_back ((float) (kLegacyLoHz * std::pow (kLegacyHiHz / kLegacyLoHz, (double) b / (kLegacyBins - 1))));
            thd.push_back (curve[(size_t) b]);
        }
    return true;
}

void ThdSweepView::loadState (const juce::ValueTree& v)
{
    m_frozenHz.clear();
    m_frozenThd.clear();
    bool ok = false;
    m_frozenLegacy = false;
    if ((bool) v.getProperty ("frozen", false))
    {
        if (v.hasProperty ("frozenHz"))
        {
            ok = pns::state::decodeFloats (v["frozenHz"].toString(),  m_frozenHz)
              && pns::state::decodeFloats (v["frozenThd"].toString(), m_frozenThd, m_frozenHz.size());
            m_frozenLegacy = (bool) v.getProperty ("frozenFrom130", false);
        }
        else
        {
            ok = loadLegacyFrozen (v, m_frozenHz, m_frozenThd);
            m_frozenLegacy = true;
        }
    }
    m_hasFrozen = ok && m_frozenHz.size() > 1 && m_frozenHz.size() == m_frozenThd.size();
    if (! m_hasFrozen) { m_frozenHz.clear(); m_frozenThd.clear(); }
    showFreeze();
    repaint();
}
