#include "../PnsNames.h"
#include "ThdSweepView.h"
#include "ViewCommon.h"

#include <algorithm>
#include <cmath>

namespace
{
// Curve colours: THD in Post's colour, its two main parts beside it.
const juce::Colour kColH2 = PnsTheme::kColorHarmLow;
const juce::Colour kColH3 = PnsTheme::kColorHarmHigh;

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
        b.setColour (juce::TextButton::buttonOnColourId, PnsTheme::kAccentPrimary.withAlpha (0.22f));
        b.setColour (juce::TextButton::textColourOnId,   PnsTheme::kAccentPrimary);
        b.setColour (juce::TextButton::textColourOffId,  PnsTheme::kTextSecondary);
        b.onClick = [this, i] { if (m_lengthBtn[(size_t) i].getToggleState()) selectLength (i); };
        addAndMakeVisible (b);
    }
    syncButtons();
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

void ThdSweepView::resized()
{
    const int y = PnsTheme::kPaddingSmall, h = PnsTheme::kButtonHeight;
    m_measureBtn.setBounds (getWidth() - 90, y, 78, h);
    m_freezeBtn .setBounds (getWidth() - 90 - 84, y, 78, h);
    int x = getWidth() - 90 - 84 - 12 - 3 * 44;
    for (auto& b : m_lengthBtn) { b.setBounds (x, y, 42, h); x += 44; }
}

//==============================================================================
float ThdSweepView::Axes::x (double f) const
{
    const double t = std::log (juce::jlimit (loHz, hiHz, f) / loHz) / std::log (hiHz / loHz);
    return plot.getX() + plot.getWidth() * (float) t;
}

float ThdSweepView::Axes::y (float pct) const
{
    const float lv = juce::jlimit (yLo, yHi, std::log10 (juce::jmax (pct, 1.0e-4f)));
    return plot.getY() + plot.getHeight() * (yHi - lv) / (yHi - yLo);
}

double ThdSweepView::rateShown() const
{
    if (m_dist.valid) return m_dist.sampleRate;
    return m_proc.getSampleRate() > 0.0 ? m_proc.getSampleRate() : 48000.0;
}

// 20 Hz to fs/4 across (the grid's 20 kHz above 80 kHz rates); a log-% scale three decades tall, topped one decade
// above the highest reading (live or frozen) and never above 100%.
ThdSweepView::Axes ThdSweepView::axes() const
{
    auto area = getLocalBounds().toFloat().reduced (8.0f);
    area.removeFromTop ((float) PnsTheme::kButtonHeight + 4.0f);
    constexpr float kML = 54.0f, kMR = 12.0f, kMT = 16.0f, kMB = 20.0f;
    Axes a;
    a.plot = { area.getX() + kML, area.getY() + kMT, area.getWidth() - kML - kMR, area.getHeight() - kMT - kMB };
    a.loHz = pns::sweepdist::kLoHz;
    a.hiHz = std::min (pns::sweepdist::hiHz (rateShown()), pns::sweep::kGridHiHz);
    float peak = 0.0f;
    for (int i = 0; i < m_dist.size(); ++i)
        if (m_dist.thdOk[(size_t) i]) peak = juce::jmax (peak, m_dist.thdPct[(size_t) i], m_dist.thdFloorPct[(size_t) i]);
    if (m_hasFrozen)
        for (float v : m_frozenThd) peak = juce::jmax (peak, v);
    a.yHi = juce::jlimit (0.0f, 2.0f, std::ceil (std::log10 (juce::jmax (peak, 1.0e-3f) * 1.5f)));
    a.yLo = a.yHi - 3.0f;
    return a;
}

void ThdSweepView::drawGrid (juce::Graphics& g, const Axes& a) const
{
    const auto& p = a.plot;
    PnsTheme::drawPlotCard (g, p);
    for (int e = (int) a.yLo; e <= (int) a.yHi; ++e)
    {
        const float d = std::pow (10.0f, (float) e), gy = a.y (d);
        g.setColour (PnsTheme::kGridLine);
        g.drawHorizontalLine (juce::roundToInt (gy), p.getX(), p.getRight());
        g.setColour (PnsTheme::kGridLabel);
        const juce::String lbl = d >= 1.0f ? juce::String ((int) d) + "%"
                                           : juce::String (d, d >= 0.1f ? 1 : (d >= 0.01f ? 2 : 3)) + "%";
        g.drawText (lbl, (int) p.getX() - 54, juce::roundToInt (gy) - 6, 50, 12, juce::Justification::centredRight);
    }
    for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
    {
        if (f > a.hiHz) break;
        const float gx = a.x (f);
        g.setColour (PnsTheme::kGridLine);
        g.drawVerticalLine (juce::roundToInt (gx), p.getY(), p.getBottom());
        g.setColour (PnsTheme::kGridLabel);
        const juce::String lbl = f >= 1000.0 ? juce::String (f / 1000.0, 0) + "k" : juce::String ((int) f);
        g.drawText (lbl, juce::roundToInt (gx) - 14, juce::roundToInt (p.getBottom()) + 2, 28, 11, juce::Justification::centred);
    }
}

juce::Path ThdSweepView::curve (const Axes& a, const std::vector<double>& hz, const std::vector<float>& pct,
                                const std::vector<uint8_t>& ok) const
{
    juce::Path path;
    bool started = false;
    for (size_t i = 0; i < hz.size(); ++i)
    {
        if (! ok.empty() && ! ok[i]) { started = false; continue; }   // a gap where it isn't read
        if (hz[i] < a.loHz || hz[i] > a.hiHz) { started = false; continue; }   // off the axis (a curve frozen at another rate)
        const float x = a.x (hz[i]), y = a.y (pct[i]);
        if (! started) { path.startNewSubPath (x, y); started = true; }
        else             path.lineTo (x, y);
    }
    return path;
}

void ThdSweepView::drawCurves (juce::Graphics& g, const Axes& a) const
{
    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (a.plot.toNearestInt());
    if (m_hasFrozen)
    {
        const std::vector<double> hz (m_frozenHz.begin(), m_frozenHz.end());
        g.setColour (PnsTheme::kTextSecondary.withAlpha (0.5f));
        g.strokePath (curve (a, hz, m_frozenThd, {}), juce::PathStrokeType (1.0f));
    }
    if (! m_dist.valid) return;
    // The floor: the THD noise alone would read, dashed.
    juce::Path dashed;
    const float dashes[] = { 3.0f, 3.0f };
    juce::PathStrokeType (1.0f).createDashedStroke (dashed, curve (a, m_dist.freqHz, m_dist.thdFloorPct, floorShown()),
                                                    dashes, 2);
    g.setColour (PnsTheme::kTextSecondary.withAlpha (0.45f));
    g.fillPath (dashed);
    g.setColour (kColH3.withAlpha (0.75f));
    g.strokePath (curve (a, m_dist.freqHz, m_dist.harmonicPct[1], m_dist.harmonicOk[1]), juce::PathStrokeType (1.0f));
    g.setColour (kColH2.withAlpha (0.75f));
    g.strokePath (curve (a, m_dist.freqHz, m_dist.harmonicPct[0], m_dist.harmonicOk[0]), juce::PathStrokeType (1.0f));
    PnsTheme::drawGlowLine (g, curve (a, m_dist.freqHz, m_dist.thdPct, thdShown()), PnsTheme::kColorPost, 1.5f);
}

// The frozen curve's name: one from 1.3.0 measured something else (H2..H8
// from a stepped tone, noise in its peaks), so it says so.
juce::String ThdSweepView::frozenLabel() const
{
    if (! m_hasFrozen) return {};
    return m_frozenLegacy ? "Frozen (1.3.0, H2-H8)" : "Frozen";
}

void ThdSweepView::drawLegend (juce::Graphics& g, const Axes& a) const
{
    std::vector<std::pair<juce::String, juce::Colour>> items;
    if (m_dist.valid)
        items = { { "THD", PnsTheme::kColorPost }, { "H2", kColH2 }, { "H3", kColH3 } };
    if (m_hasFrozen) items.push_back ({ frozenLabel(), PnsTheme::kTextSecondary.withAlpha (0.5f) });
    g.setFont (PnsTheme::fontSized (11.0f, false));
    float x = a.plot.getRight() - 8.0f;
    for (const auto& item : items) x -= 26.0f + (float) item.first.length() * 6.0f;
    const float y = a.plot.getY() + 6.0f;
    for (const auto& [name, col] : items)
    {
        const float w = 10.0f + (float) name.length() * 6.0f;
        g.setColour (col);
        g.fillRect (x, y + 5.0f, 12.0f, 2.0f);
        g.setColour (PnsTheme::kTextSecondary);
        g.drawText (name, (int) x + 16, (int) y, (int) w, 12, juce::Justification::centredLeft);
        x += 26.0f + (float) name.length() * 6.0f;
    }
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

// The cursor readout's rows at point i: frequency, THD, H2, H3 ("<fl"
// under the floor).
juce::StringArray ThdSweepView::readoutRows (int i) const
{
    juce::StringArray rows;
    rows.add (hzText (m_dist.freqHz[(size_t) i]));
    rows.add (thdName (i) + " " + (m_dist.thdFl[(size_t) i] ? juce::String ("<fl") : PnsTheme::fmtPct (m_dist.thdPct[(size_t) i])));
    for (int n = 2; n <= 3; ++n)
    {
        if (m_dist.ok (n, i))      rows.add ("H" + juce::String (n) + " " + PnsTheme::fmtPct (m_dist.pct (n, i)));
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

void ThdSweepView::drawCursor (juce::Graphics& g, const Axes& a) const
{
    if (! m_dist.valid || m_cursor.x < 0.0f) return;
    const float cx = juce::jlimit (a.plot.getX(), a.plot.getRight(), m_cursor.x);
    const double f = a.loHz * std::pow (a.hiHz / a.loHz, (double) (cx - a.plot.getX()) / a.plot.getWidth());
    int i = 0;
    for (int k = 0; k < m_dist.size(); ++k)
        if (std::abs (std::log (m_dist.freqHz[(size_t) k] / f)) < std::abs (std::log (m_dist.freqHz[(size_t) i] / f))) i = k;
    if (! m_dist.thdOk[(size_t) i]) return;
    const float at = m_dist.thdFl[(size_t) i] ? m_dist.thdFloorPct[(size_t) i] : m_dist.thdPct[(size_t) i];
    drawCursorChip (g, a.plot, cx, a.y (at), PnsTheme::kColorPost, readoutRows (i), m_cursor.locked);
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

void ThdSweepView::drawStatus (juce::Graphics& g, const Axes& a) const
{
    const auto text = statusText();
    if (text.isEmpty()) return;
    g.setFont (PnsTheme::fontPrimary());
    g.setColour (PnsTheme::kTextSecondary);
    if (! m_dist.valid && ! m_proc.isSweepMeasuring() && ! notHearingPre())
    {
        g.drawText (text, getLocalBounds().reduced (20), juce::Justification::centred);
        return;
    }
    g.drawText (text, a.plot.reduced (8.0f).withHeight (14.0f).toNearestInt(), juce::Justification::centredLeft);
    if (m_running)
    {
        g.setColour (PnsTheme::kColorPost.withAlpha (0.6f));
        g.fillRect (a.plot.getX(), a.plot.getBottom() - 2.0f, a.plot.getWidth() * m_progress, 2.0f);
    }
}

void ThdSweepView::paint (juce::Graphics& g)
{
    g.fillAll (PnsTheme::kBgDark);
    const auto a = axes();
    if (a.plot.getWidth() <= 0 || a.plot.getHeight() <= 0) return;
    auto title = getLocalBounds().toFloat().reduced (8.0f);
    title.removeFromTop ((float) PnsTheme::kButtonHeight + 4.0f);
    PnsTheme::drawPanelTitle (g, title.withHeight (13.0f), "DISTORTION BY FREQUENCY", "THD, H2, H3 - %");
    drawGrid (g, a);
    drawCurves (g, a);
    drawLegend (g, a);
    drawCursor (g, a);
    g.setColour (PnsTheme::kBorderSubtle);
    g.drawRect (a.plot, 1.0f);
    drawStatus (g, a);
}

//==============================================================================
void ThdSweepView::mouseMove (const juce::MouseEvent& e)
{
    if (m_cursor.move (e.position, axes().plot.contains (e.position))) repaint();
}

void ThdSweepView::mouseExit (const juce::MouseEvent&)
{
    if (m_cursor.exit()) repaint();
}

void ThdSweepView::mouseDown (const juce::MouseEvent& e)
{
    if (m_cursor.down (e.position, axes().plot.contains (e.position))) repaint();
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
        return { "Clean at every frequency  -  under 0.01% distortion", false, "Worst",
                 PnsTheme::fmtPct (hi).dropLastCharacters (1), "%" };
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
