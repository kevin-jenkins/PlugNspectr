#include "../PnsNames.h"
#include "HarmonicsView.h"
#include "AveragingBadge.h"
#include "ViewCommon.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace
{
float textWidth (const juce::Font& f, const juce::String& t)
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, t, 0.0f, 0.0f);
    return std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
}

// The legend's names: Pre's capture is the tone with nothing in between.
const char* const kPreName  = "Test tone alone";
const char* const kPostName = "Through your plugin";

constexpr int kReadoutRowH = 14;
constexpr float kToneClearDb = 20.0f;   // how far over its floor a tone must stand to be measured against
// The scan's steps are read by the same rule (#63).
static_assert (kToneClearDb == (float) pns::aliasscan::kToneClearDb, "the scan reads a tone as the bars do");

// The segments' text, in kThdnBands' order. Not the band's key: that is what
// a project saves, and must not move with a label.
const char* const kBandLabels[] = { "20-20k", "22-22k", "20-Nyq" };
static_assert (std::size (kBandLabels) == (size_t) pns::analysis::kNumThdnBands, "a label per THD+N band");
constexpr float kAxisFloorDb = -200.0f, kAxisTopFloorDb = -100.0f;   // the bottom's limits
constexpr float kAxisDefaultDb = -120.0f;

float ampToDb (double a) { return (float) (20.0 * std::log10 (juce::jmax (a, 1.0e-15))); }

// "Tone", "2nd", "3rd", "4th" .. "8th".
juce::String harmonicName (int h)
{
    const int n = h + 1;
    if (n == 1) return "Tone";
    return juce::String (n) + (n == 2 ? "nd" : n == 3 ? "rd" : "th");
}

juce::String hzText (double f)
{
    return f >= 1000.0 ? juce::String (f / 1000.0, 2) + " kHz" : juce::String (juce::roundToInt (f)) + " Hz";
}

// A harmonic not 10 dB clear of the floor reads "<fl"; one past Nyquist "n/a".
juce::String harmDbStr (const pns::analysis::Harmonics& h, int k, int frames)
{
    if (frames == 0)      return "---";
    if (! h.inBand[k])    return "n/a";
    if (h.amp[k] <= 0.0)  return "<fl";
    return juce::String (juce::roundToInt (20.0 * std::log10 (h.amp[k])));
}

// THD+N in dB, as it is usually quoted; "---" until there is a frame.
juce::String fmtThdn (const pns::analysis::Thdn& t)
{
    if (! t.valid) return "---";
    return juce::String (t.db, 1) + " dB";
}

// THD as a percentage while it is readable that way, in dB once it is tiny.
juce::String fmtThd (const pns::analysis::Harmonics& s, bool valid)
{
    if (! valid) return "---";
    const double pct = s.thdPct;
    if (pct <= 0.0)   // none read: "n/a" with none in band (a high tone), else "<fl", as their rows read
        return std::any_of (std::begin (s.inBand) + 1, std::end (s.inBand), [] (bool b) { return b; }) ? "<fl" : "n/a";
    if (pct >= 0.001) return juce::String (pct, pct < 0.1 ? 4 : 2) + " %";
    return juce::String (juce::roundToInt (20.0 * std::log10 (juce::jmax (pct / 100.0, 1.0e-15)))) + " dB";
}
} // namespace

//==============================================================================
HarmonicsView::HarmonicsView (PlugNspectrPostProcessor& p)
    : m_proc (p), m_slots (p.references(), pns::refs::Tab::Harmonics)
{
    m_zoom.fixX();
    m_zoom.setMinSpanY (kMinZoomDb);
    m_slots.capture   = [this] { return captureCurve(); };
    m_slots.onChanged = [this] { repaint(); };
    addAndMakeVisible (m_slots);
    addAndMakeVisible (m_shapeSeg);

    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
    {
        auto& btn = m_bandBtn[(size_t) b];
        btn.setButtonText (bandLabel (b));
        btn.setTooltip (juce::String ("THD+N band ") + pns::analysis::kThdnBands[b].name
                        + ": the noise and distortion counted are those inside it");
        btn.setClickingTogglesState (true);
        btn.setRadioGroupId (7301);
        btn.setConnectedEdges ((b > 0 ? juce::Button::ConnectedOnLeft : 0)
                             | (b + 1 < pns::analysis::kNumThdnBands ? juce::Button::ConnectedOnRight : 0));
        // Every band is in the result already: nothing to re-read (a frozen
        // reading must stay the one measured).
        btn.onClick = [this, b] { if (m_bandBtn[(size_t) b].getToggleState()) { m_proc.setThdnBand (b); repaint(); } };
        addChildComponent (btn);
    }
    m_bandBtn[(size_t) m_proc.thdnBand()].setToggleState (true, juce::dontSendNotification);

    m_scanBtn.setTooltip ("With this on, " + juce::String (PnsNames::kStartTone)
                          + " plays the tone in 1/3-octave steps from 500 Hz up and finds where aliasing starts");
    m_scanBtn.setClickingTogglesState (true);
    m_scanBtn.onClick = [this]
    {
        if (m_scanBtn.getToggleState() == m_scanMode) return;
        setScanMode (m_scanBtn.getToggleState());
        if (onScanModeChanged) onScanModeChanged();
    };
    addAndMakeVisible (m_scanBtn);
    // THD+N's per-frame FFTs on a worker, not the host's message thread.
    m_proc.startHarmonicsBackground();
}

juce::String HarmonicsView::bandLabel (int band) { return kBandLabels[band]; }

bool HarmonicsView::toneClear (const pns::analysis::Harmonics& h)
{
    return h.amp[0] > 0.0 && ampToDb (h.amp[0]) > (float) h.floorDb + kToneClearDb;
}

void HarmonicsView::setPlotStyle (const pns::plot::PlotStyle& s)
{
    m_style = s;   // the band's segments take the window's look: in Scope the frame's controls look
    repaint();
}

int HarmonicsView::shownBand() const
{
    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
        if (m_bandBtn[(size_t) b].getToggleState()) return b;
    return 0;
}

void HarmonicsView::selectBandForTest (int band)
{
    auto& b = m_bandBtn[(size_t) band];
    b.setToggleState (true, juce::dontSendNotification);
    if (b.onClick) b.onClick();
}

//──────────────────────────────────────────────────────────────────────────────
juce::Rectangle<float> HarmonicsView::titleRow() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (kRowTop).withHeight ((float) kRowH);
}

juce::Rectangle<int> HarmonicsView::panelBounds() const
{
    const int top = juce::roundToInt (kRowTop + (float) kRowH + kRowGap);
    return { getWidth() - kReadoutW, top, kReadoutW - kPanelPad, juce::jmin (kPanelH, getHeight() - top) };
}

// Right-aligned in the title row: the stored curves, the band's segments,
// its caption left of them.
void HarmonicsView::resized()
{
    auto row = titleRow().toNearestInt();
    m_shapeSeg.setBounds (row.withWidth (m_shapeSeg.preferredWidth()));
    m_slots.setBounds (row.removeFromRight (m_slots.preferredWidth()));
    row.removeFromRight (10);
    for (int b = pns::analysis::kNumThdnBands - 1; b >= 0; --b)
        m_bandBtn[(size_t) b].setBounds (row.removeFromRight (kBandW).withSizeKeepingCentre (kBandW, kSegmentH));
    layoutScanButton();
}

// In the readout panel's top row, at its right: beside the Alias column,
// in no room the bars or the readouts need, at any window size.
void HarmonicsView::layoutScanButton()
{
    // Right of the first section's title, above the first value row.
    const auto panel = panelBounds();
    m_scanBtn.setBounds (panel.getRight() - kPanelPad - kScanBtnW, panel.getY() + 2, kScanBtnW, kScanBtnH);
}

// Between the signal segments and the badge: at the smallest window the
// engineering term gives way rather than run under the badge.
juce::Rectangle<float> HarmonicsView::titleArea() const
{
    auto r = titleRow().withTrimmedLeft ((float) (m_shapeSeg.preferredWidth() + ToneShapeSegments::kGapAfter));
    r.setRight (juce::jmax (r.getX(), badgeLeft() - 8.0f));
    return r;
}

void HarmonicsView::drawTitle (juce::Graphics& g, const pns::plot::Plot& p) const
{
    const auto r = titleArea();
    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (r.toNearestInt());
    p.drawTitle (g, r, kPlotTitle, kPlotTech);
}

// Where the badge's text may start: the badge sits left of the band's caption.
float HarmonicsView::badgeLeft() const
{
    const auto row = titleRow();
    const float right = m_bandBtn[0].isVisible() ? (float) m_bandBtn[0].getX() - bandCaptionWidth() - kCaptionGap - kBadgeGap
                                                 : row.getRight();
    return right - badgeWidth();
}

// As wide as the badge's longest text in the legend font, so the title
// keeps whatever the badge doesn't need.
float HarmonicsView::badgeWidth() const
{
    float w = 0.0f;
    using pns::view::averagingBadge;
    for (const auto& t : { averagingBadge (true, 0), averagingBadge (false, 0),
                           averagingBadge (false, PlugNspectrPostProcessor::kHarmAvg) })
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (m_style.legendFont, t, 0.0f, 0.0f);
        w = juce::jmax (w, ga.getBoundingBox (0, -1, true).getWidth());
    }
    return std::ceil (w) + 4.0f;
}

// The caption's text width in the legend font.
float HarmonicsView::bandCaptionWidth() const
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (m_style.legendFont, kBandCaption, 0.0f, 0.0f);
    return std::ceil (ga.getBoundingBox (0, -1, true).getWidth()) + 2.0f;
}

void HarmonicsView::drawBandCaption (juce::Graphics& g) const
{
    if (! m_bandBtn[0].isVisible()) return;
    const auto r = titleRow();
    const float w = bandCaptionWidth();
    const float left = (float) m_bandBtn[0].getX() - w - kCaptionGap;
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawText (kBandCaption, juce::Rectangle<float> (left, r.getY(), w, r.getHeight()),
                juce::Justification::centredRight, false);
}

//──────────────────────────────────────────────────────────────────────────────
void HarmonicsView::setToneFreq (double freq)
{
    m_toneFreq = freq;
    repaint();
}

void HarmonicsView::setToneActive (bool active)
{
    if (active)
    {
        // Reactivating — clear freeze and start fresh (the processor restarts
        // its average when the tone starts).
        m_toneActive      = true;
        m_harmonicsPaused = false;
        m_res             = {};
        m_lastGen         = 0xffffffffu;
        if (m_scanMode) m_scan.start (m_toneLevelDb, m_clock());   // a scan starts from its first step
    }
    else
    {
        // Deactivating — freeze the last measurement
        m_toneActive      = false;
        m_harmonicsPaused = true;
        m_scan.stop();                     // the steps read are kept
    }
    for (auto& b : m_bandBtn) b.setVisible (hasResult() && ! m_scanMode);
    layoutScanButton();
    repaint();
}

// The harmonic whose column is under the mouse.
void HarmonicsView::mouseMove (const juce::MouseEvent& e)
{
    const auto p = plot();
    const int h = p.contains (e.position) ? juce::roundToInt (p.xValueAt (e.position.x)) - 1 : -1;
    const int now = h >= 0 && h < kCols ? h : -1;
    if (now != m_hovered) { m_hovered = now; repaint(); }
}

void HarmonicsView::mouseExit (const juce::MouseEvent&)
{
    if (m_hovered != -1) { m_hovered = -1; repaint(); }
}

// Zoom on the level alone (#57): the harmonics stay where they are. The
// scan plot doesn't zoom, and the bars' plot, hidden under it, isn't zoomed
// from it.
void HarmonicsView::mouseDown (const juce::MouseEvent& e)        { if (! m_scanMode) m_zoom.down (e.position, plot()); }
void HarmonicsView::mouseDrag (const juce::MouseEvent& e)        { if (! m_scanMode && m_zoom.drag (e.position)) repaint(); }
void HarmonicsView::mouseUp   (const juce::MouseEvent& e)        { if (! m_scanMode && m_zoom.up (e.position, plot())) repaint(); }
void HarmonicsView::mouseDoubleClick (const juce::MouseEvent& e) { if (! m_scanMode && m_zoom.doubleClick (e.position, plot())) repaint(); }
void HarmonicsView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    if (! m_scanMode && m_zoom.wheel (e.position, w, plot())) repaint();
}

//──────────────────────────────────────────────────────────────────────────────
void HarmonicsView::update()
{
    // A project loaded with the editor open can change the band underneath;
    // the result holds every band, so a frozen one follows it too.
    if (shownBand() != m_proc.thdnBand())
    {
        m_bandBtn[(size_t) m_proc.thdnBand()].setToggleState (true, juce::dontSendNotification);
        repaint();
    }
    m_slots.refresh (storable());
    if (m_harmonicsPaused || ! m_toneActive) return;

    // The FFT (32k points or more, double precision) runs only when the
    // processor has averaged a new frame — about once every 0.7 s.
    const uint32_t gen  = m_proc.harmonicsGeneration();
    const uint32_t tgen = m_proc.harmonicsThdnGeneration();
    if (gen != m_lastGen)
    {
        m_lastGen = gen;
        m_lastThdnGen = tgen;
        m_proc.getHarmonics (m_res);
        // A step is read from the average of its own tone only (Scan::offer).
        if (m_scan.running() && m_scan.offer (m_res, m_clock()))
        {
            repaint();
            if (onScanStep) onScanStep();
            return;
        }
    }
    // No reading of the step in time (every frame dropped): skipped, not read.
    if (m_scan.running() && m_scan.expire (m_clock(), m_proc.getSampleRate()))
    {
        repaint();
        if (onScanStep) onScanStep();
        return;
    }
    else if (tgen != m_lastThdnGen)
    {
        // The worker published THD+N for frames the last read didn't have.
        m_lastThdnGen = tgen;
        m_proc.getHarmonicsThdn (m_res);
    }
}

//──────────────────────────────────────────────────────────────────────────────
float HarmonicsView::relDb (const pns::analysis::Harmonics& h, int k)
{
    return ampToDb (h.amp[k]) - ampToDb (h.amp[0]);
}

float HarmonicsView::floorRelDb (const pns::analysis::Harmonics& h) const
{
    return (float) h.floorDb - ampToDb (h.amp[0]);
}

pns::plot::Plot HarmonicsView::plot() const
{
    auto area = getLocalBounds().toFloat().reduced (8.0f, 0.0f);
    area.removeFromTop (kRowTop + (float) kRowH + kRowGap);
    area.removeFromRight ((float) kReadoutW - 8.0f);
    pns::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 12.0f; geo.marginT = 0.0f; geo.marginB = 22.0f;
    geo.zeroLabelBright = false;

    // Down past the lower floor, in 20 dB steps, within kAxisFloorDb..kAxisTopFloorDb;
    // nothing read yet, -120.
    float lo = kAxisDefaultDb;
    if (preRead() || postRead())
    {
        float lowest = 0.0f;
        if (preRead())  lowest = juce::jmin (lowest, floorRelDb (m_res.pre));
        if (postRead()) lowest = juce::jmin (lowest, floorRelDb (m_res.post));
        lo = juce::jlimit (kAxisFloorDb, kAxisTopFloorDb, std::floor ((lowest - 10.0f) / 20.0f) * 20.0f);
    }
    return { m_style, geo, area, m_zoom.x (pns::plot::Axis::linear (0.5, kCols + 0.5)), m_zoom.y (pns::plot::Axis::linear (lo, 0.0)) };
}

std::vector<pns::plot::LegendItem> HarmonicsView::legend() const
{
    std::vector<pns::plot::LegendItem> items { { kPreName, m_style.pre }, { kPostName, m_style.post } };
    const auto refs = m_slots.legend (m_style.reference, [] (const pns::refs::Curve& c) { return drawable (c); });
    items.insert (items.end(), refs.begin(), refs.end());
    return items;
}

// Something to keep: the plugin's tone read, and a harmonic over its floor.
bool HarmonicsView::storable() const
{
    if (m_scanMode) return false;   // the plot is the scan's, not these bars
    if (! hasResult() || ! postRead()) return false;
    for (int h = 1; h < kNumH; ++h)
        if (m_res.post.amp[h] > 0.0) return true;
    return false;
}

std::optional<pns::refs::Curve> HarmonicsView::captureCurve() const
{
    if (! storable()) return std::nullopt;
    pns::refs::Curve c;
    auto& db = c.series["db"];
    auto& valid = c.series["valid"];
    for (int h = 0; h < kNumH; ++h)
    {
        const bool ok = m_res.post.amp[h] > 0.0 && std::isfinite (relDb (m_res.post, h));
        db.push_back (ok ? relDb (m_res.post, h) : 0.0f);
        valid.push_back (ok ? 1.0f : 0.0f);
    }
    c.settings.set ("toneHz", m_res.toneHz);   // the tone it was measured at, not the one set now
    c.settings.set ("thdnBand", shownBand());
    return c;
}

// Across the tops of where the plugin's bars would be, H2 to H8; a harmonic
// not read breaks it.
juce::Path HarmonicsView::storedPath (const pns::plot::Plot& p, const pns::refs::Curve& c) const
{
    juce::Path path;
    if (! drawable (c)) return path;
    const auto* db = c.get ("db");
    const auto* valid = c.get ("valid");
    bool joined = false;
    for (int h = 1; h < kNumH; ++h)
    {
        const float v = (*db)[(size_t) h];
        if ((*valid)[(size_t) h] < 0.5f || ! std::isfinite (v)) { joined = false; continue; }
        const auto bar = barRect (p, h, true, v);
        const juce::Point<float> pt (bar.getCentreX(), juce::jlimit (p.rect().getY(), p.rect().getBottom(), p.y (v)));
        if (joined) path.lineTo (pt); else path.startNewSubPath (pt);
        joined = true;
    }
    return path;
}

void HarmonicsView::drawStored (juce::Graphics& g, const pns::plot::Plot& p) const
{
    juce::Graphics::ScopedSaveState clip (g);
    p.clipToWell (g);
    int slot = 0;
    for (const auto& c : m_slots.slots())
        p.strokeReference (g, storedPath (p, c), m_style.reference, m_slots.dashOf (slot++));
}

// A column per harmonic: the tone alone narrow at left, the plugin's wide beside it.
juce::Rectangle<float> HarmonicsView::barRect (const pns::plot::Plot& p, int h, bool post, float db) const
{
    const float colW  = p.rect().getWidth() / (float) kCols;
    const float postW = juce::jlimit (8.0f, 40.0f, colW * 0.36f), preW = postW * 0.45f, gap = 3.0f;
    const float left  = p.x (h + 1) - (preW + gap + postW) / 2.0f;
    const float x = post ? left + preW + gap : left, w = post ? postW : preW;
    const float top = juce::jlimit (p.rect().getY(), p.rect().getBottom(), p.y (db));
    return { x, top, w, p.rect().getBottom() - top };
}

void HarmonicsView::drawBars (juce::Graphics& g, const pns::plot::Plot& p) const
{
    juce::Graphics::ScopedSaveState clip (g);
    p.clipToWell (g);
    for (int h = 0; h < kNumH; ++h)
    {
        if (preRead() && m_res.pre.amp[h] > 0.0)
        {
            g.setColour (m_style.pre);
            g.fillRect (barRect (p, h, false, relDb (m_res.pre, h)));
        }
        if (postRead() && m_res.post.amp[h] > 0.0)
        {
            g.setColour (m_style.post);
            g.fillRect (barRect (p, h, true, relDb (m_res.post, h)));
        }
    }
    // Aliasing: the tone alone dim, the plugin's bright, both in its colour;
    // none where the reading is blind.
    if (preRead() && m_res.pre.numAlias > 0 && ! m_res.pre.aliasBlind)
    {
        g.setColour (m_style.warn.withMultipliedAlpha (0.45f));
        g.fillRect (barRect (p, kAliasCol, false, (float) m_res.pre.aliasDb()));
    }
    if (postRead() && m_res.post.numAlias > 0 && ! m_res.post.aliasBlind)
    {
        g.setColour (m_style.warn);
        g.fillRect (barRect (p, kAliasCol, true, (float) m_res.post.aliasDb()));
    }
}

// The aliasing over its column: in dB below the tone, "none", "<fl" when
// none stood over a floor high enough to hide some, "n/a" at a tone whose
// folds land on its harmonics, or nothing until it is read.
juce::String HarmonicsView::aliasLabel() const
{
    if (! postRead() || ! m_res.post.aliasRead) return {};
    return aliasText (m_res.post, true).upToFirstOccurrenceOf (" dB", false, false);
}

// One side's aliasing for the hover and the export: "-63 dB", "none",
// "<fl", "n/a" or "---".
juce::String HarmonicsView::aliasText (const pns::analysis::Harmonics& s, bool read)
{
    if (! read || ! s.aliasRead) return "---";
    if (s.aliasBlind) return "n/a";   // partly hidden: no number is right
    if (s.numAlias == 0)
        return (float) s.floorDb - ampToDb (s.amp[0]) > kAliasFloorRelDb ? "<fl" : "none";
    return juce::String (juce::roundToInt (s.aliasDb())) + " dB";
}

// What a blind reading tells the user to do: a bass tone stays blind for
// tens of Hz either way, so it is sent up; any other moves a little.
juce::String HarmonicsView::blindAdvice() const
{
    return m_res.toneHz < kBlindBassHz ? juce::String ("try a tone of 1 kHz or more to read aliasing")
                                       : juce::String ("move the tone a few percent to read aliasing");
}

// The plugin aliases: its folds are read, and stand 3 dB over the test
// tone's own (the tone alone has none, unless the host's path folds).
bool HarmonicsView::aliases() const
{
    return postRead() && m_res.post.numAlias > 0 && ! m_res.post.aliasBlind
        && m_res.post.aliasDb() > (preRead() ? m_res.pre.aliasDb() : -300.0) + 3.0;
}

// Over the plugin's bar: its level below the tone, "<fl" or "n/a".
juce::String HarmonicsView::barLabel (int h) const
{
    if (h == kAliasCol) return aliasLabel();
    if (! postRead() || h == 0) return {};
    const auto s = harmDbStr (m_res.post, h, m_res.frames);
    if (m_res.post.amp[h] <= 0.0) return s;
    const int db = juce::roundToInt (relDb (m_res.post, h));
    return (db > 0 ? "+" : "") + juce::String (db);   // over the tone: signed, so it isn't read as below it
}

std::vector<HarmonicsView::BarLabel> HarmonicsView::barLabels (const pns::plot::Plot& p) const
{
    std::vector<BarLabel> out;
    const auto legendBox = p.legendBounds (legend());
    const float floorDb = postRead() ? floorRelDb (m_res.post) : (float) p.yAxis().lo;
    for (int h = 1; h < kCols; ++h)
    {
        const auto text = barLabel (h);
        if (text.isEmpty()) continue;
        const bool alias = h == kAliasCol;
        const float db  = alias ? (m_res.post.numAlias > 0 && ! m_res.post.aliasBlind ? (float) m_res.post.aliasDb() : floorDb)
                                : m_res.post.amp[h] > 0.0 ? relDb (m_res.post, h) : floorDb;
        const auto bar  = barRect (p, h, true, db);
        const float w   = textWidth (m_style.tickFont, text) + 6.0f;
        auto r = juce::Rectangle<float> (bar.getCentreX() - w / 2.0f, bar.getY() - 16.0f, w, 14.0f)
                     .constrainedWithin (p.rect());
        // A bar up into the legend's row (a loud harmonic, or zoomed in,
        // #57): its label under the legend. Either way, a label held down
        // onto its own bar (one running off the top) reads on a panel.
        const bool underLegend = r.intersects (legendBox);
        if (underLegend) r = r.withY (legendBox.getBottom() + 3.0f).constrainedWithin (p.rect());
        const bool onPanel = underLegend || r.intersects (bar.withTrimmedTop (1.0f));
        out.push_back ({ h, text, r, onPanel });
    }
    return out;
}

void HarmonicsView::drawBarLabels (juce::Graphics& g, const pns::plot::Plot& p) const
{
    g.setFont (m_style.tickFont);
    for (const auto& l : barLabels (p))
    {
        if (l.onPanel) p.drawFrostedPanel (g, l.box);
        g.setColour (l.h == kAliasCol ? m_style.warn : m_style.legendText);
        g.drawText (l.text, l.box, juce::Justification::centred, false);
    }
}

// The plugin's floor: the deepest a harmonic reads to, dashed across.
void HarmonicsView::drawFloor (juce::Graphics& g, const pns::plot::Plot& p) const
{
    if (! postRead()) return;
    const float db = floorRelDb (m_res.post);
    if (db < (float) p.yAxis().lo) return;   // under the axis's bottom: the "<fl" labels say it
    if (! p.yAxis().clamp && db > (float) p.yAxis().hi) return;   // zoomed (#57) under it: off the top
    const float fy = (float) p.lineRow (p.y (db));
    const auto r = p.rect();
    const float dash[] = { 4.0f, 4.0f };
    g.setColour (m_style.markLine);
    g.drawDashedLine ({ r.getX(), fy, r.getRight(), fy }, dash, 2, 1.0f);
    if (const auto box = floorLabelBox (p); ! box.isEmpty())
    {
        g.setFont (m_style.legendFont);
        g.setColour (m_style.markText);
        g.drawText (floorLabel(), box, juce::Justification::centredRight, false);
    }
}

// Under the line: the labels over the bars sit on it, so with no room under
// it (a floor near the axis's bottom), or where it would meet the legend or
// a label, it goes without; never pushed up onto the line over them.
juce::Rectangle<float> HarmonicsView::floorLabelBox (const pns::plot::Plot& p) const
{
    if (! postRead()) return {};
    const float db = floorRelDb (m_res.post);
    const auto r = p.rect();
    if (db < (float) p.yAxis().lo || (! p.yAxis().clamp && db > (float) p.yAxis().hi)) return {};
    const float fy = (float) p.lineRow (p.y (db));
    const auto text = floorLabel();
    const float w = textWidth (m_style.legendFont, text) + 2.0f;
    const juce::Rectangle<float> box (r.getRight() - 8.0f - w, fy + 3.0f, w, 14.0f);
    if (box.getBottom() > r.getBottom() - 1.0f) return {};
    // Zoomed (#57) with the line near the top: clear of the legend and of
    // the labels moved under it, or left off.
    if (box.intersects (p.legendBounds (legend()))) return {};
    for (const auto& l : barLabels (p))
        if (box.intersects (l.box)) return {};
    return box;
}

// In the title row, left of the band: the bars reach the well's top.
// Below the tone, and in dBFS as the panel's Floor row reads it.
juce::String HarmonicsView::floorLabel() const
{
    if (! postRead()) return {};
    return "floor " + juce::String (juce::roundToInt (floorRelDb (m_res.post))) + " dB  ("
         + juce::String (juce::roundToInt (m_res.post.floorDb)) + " dBFS)";
}

void HarmonicsView::drawBadge (juce::Graphics& g, const pns::plot::Plot&) const
{
    const juce::String badge = pns::view::averagingBadge (m_harmonicsPaused, m_res.frames);
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    const auto row = titleRow();
    g.drawText (badge, juce::Rectangle<float> (badgeLeft(), row.getY(), badgeWidth(), row.getHeight()),
                juce::Justification::centredRight, false);
}

// The harmonic under the mouse: its name and frequency, then each side's
// level below its tone and in dBFS.
juce::StringArray HarmonicsView::readoutRows (int h) const
{
    juce::StringArray rows;
    if (h == kAliasCol)   // the aliasing: each side's total, then the plugin's loudest peaks
    {
        rows.add ("Aliasing  (harmonics past Nyquist, folded back)");
        rows.add (juce::String (kPostName) + "  " + aliasText (m_res.post, postRead()));
        rows.add (juce::String (kPreName) + "  " + aliasText (m_res.pre, preRead()));
        if (postRead() && m_res.post.aliasBlind)
            rows.add ("At this tone they land on its harmonics: " + blindAdvice());
        else if (postRead())
            for (int i = 0; i < juce::jmin (m_res.post.numAlias, kAliasRows); ++i)
            {
                const auto& a = m_res.post.alias[i];
                rows.add (hzText (a.hz) + (a.from > 0 ? "  from H" + juce::String (a.from) : juce::String())
                          + "  " + juce::String (juce::roundToInt (ampToDb (a.amp) - ampToDb (m_res.post.amp[0]))) + " dB");
            }
        return rows;
    }
    const double f = (m_res.toneHz > 0.0 ? m_res.toneHz : m_toneFreq) * (h + 1);
    rows.add (harmonicName (h) + (h == 0 ? juce::String() : juce::String (" harmonic")) + "  " + hzText (f));
    auto side = [h] (const char* name, const pns::analysis::Harmonics& s, int frames, bool read)
    {
        auto v = harmDbStr (s, h, frames);
        if (read && s.amp[h] > 0.0)
        {
            const int db = h == 0 ? 0 : juce::roundToInt (relDb (s, h));
            v = (db > 0 ? "+" : "") + juce::String (db) + " dB  (" + v + " dBFS)";
        }
        else if (s.amp[h] > 0.0 && frames > 0 && s.inBand[h])
            v += " dBFS";   // no tone to measure against: the level alone
        return juce::String (name) + "  " + v;
    };
    rows.add (side (kPostName, m_res.post, m_res.frames, postRead()));
    rows.add (side (kPreName, m_res.pre, m_res.preFrames, preRead()));
    return rows;
}

void HarmonicsView::drawHover (juce::Graphics& g, const pns::plot::Plot& p) const
{
    if (m_hovered < 0 || m_res.frames == 0) return;
    const float cx = p.x (m_hovered + 1);
    const auto rows = readoutRows (m_hovered);
    float w = 0.0f;
    for (const auto& row : rows)
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (m_style.cursorFont, row, 0.0f, 0.0f);
        w = juce::jmax (w, std::ceil (ga.getBoundingBox (0, -1, true).getWidth()));
    }
    p.drawCursorBox (g, cx + p.rect().getWidth() / (float) kCols * 0.25f, p.rect().getY() + 28.0f,
                     w + 18.0f, rows, false, p.rect().getRight());
}

//──────────────────────────────────────────────────────────────────────────────
void HarmonicsView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    if (m_scanMode)
    {
        const auto sp = scanPlot();
        if (sp.isValid()) paintScan (g, sp);
        return;
    }
    const auto p = plot();
    if (! p.isValid()) return;
    drawTitle (g, p);
    drawBandCaption (g);
    p.drawWell (g);
    p.drawYGrid (g, pns::plot::linearTicks (p.yAxis(), 8));
    std::vector<pns::plot::Tick> ticks;
    for (int h = 0; h < kNumH; ++h) ticks.push_back ({ (double) (h + 1), harmonicName (h) });
    ticks.push_back ({ (double) kCols, "Alias" });
    p.drawXGrid (g, ticks);

    // Nothing run yet, or no tone to measure against: say so, in the well,
    // over any stored curves (which name themselves).
    if (const auto msg = wellMessage(); msg.isNotEmpty())
    {
        if (! hasResult())
        {
            drawStored (g, p);
            p.drawLegend (g, m_slots.legend (m_style.reference, [] (const pns::refs::Curve& c) { return drawable (c); }));
            drawZoomNote (g, p);   // stored curves on a zoomed level
        }
        g.setFont (m_style.messageFont);
        g.setColour (m_style.legendText);
        g.drawFittedText (msg, p.rect().reduced (20.0f).toNearestInt(), juce::Justification::centred, 2);
        if (! hasResult()) return;
    }
    {
        const pns::plot::Plot::WellClip clip (p, g);
        drawBars (g, p);
        drawStored (g, p);
        drawFloor (g, p);
        drawBarLabels (g, p);
    }
    m_zoom.drawBand (g, p);
    p.drawLegend (g, legend());
    drawZoomNote (g, p);
    drawBadge (g, p);
    drawHover (g, p);
    drawReadouts (g, p);
}

// Zoomed (#57): bottom left in the well, on a panel over the bars.
juce::String HarmonicsView::zoomNote (const pns::plot::Plot& p) const
{
    return p.yAxis().clamp ? juce::String() : juce::String (kZoomNote);
}

juce::Rectangle<float> HarmonicsView::zoomNoteBox (const pns::plot::Plot& p) const
{
    const auto text = zoomNote (p);
    if (text.isEmpty()) return {};
    const auto r = p.rect();
    const float w = textWidth (m_style.legendFont, text) + 16.0f;
    const juce::Rectangle<float> start (r.getX() + 8.0f, r.getBottom() - 8.0f - 20.0f, w, 20.0f);
    // Over a label near the bottom (a bar just inside the zoomed range), the
    // floor's label or the legend: above it. Moving up only, so this ends.
    std::vector<juce::Rectangle<float>> keepClear { p.legendBounds (legend()) };
    if (hasResult())
    {
        for (const auto& l : barLabels (p)) keepClear.push_back (l.box);
        keepClear.push_back (floorLabelBox (p));
    }
    auto box = start;
    for (bool moved = true; moved && box.getY() >= r.getY();)
    {
        moved = false;
        for (const auto& k : keepClear)
            if (! k.isEmpty() && box.intersects (k)) { box.setY (k.getY() - 4.0f - box.getHeight()); moved = true; }
    }
    // No room above them all (a short well): where it started, over them,
    // rather than no word that the plot is zoomed.
    return box.getY() >= r.getY() ? box : start;
}

void HarmonicsView::drawZoomNote (juce::Graphics& g, const pns::plot::Plot& p) const
{
    const auto box = zoomNoteBox (p);
    if (box.isEmpty()) return;
    p.drawFrostedPanel (g, box);
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawText (zoomNote (p), box, juce::Justification::centred, false);
}

juce::String HarmonicsView::thdPostTextForTest() const { return fmtThd (m_res.post, postRead()); }

juce::String HarmonicsView::wellMessage() const
{
    if (m_scanMode && m_scan.steps().empty())
        return juce::String (PnsNames::kStartTone) + " - Pre plays the tone in steps from 500 Hz up, and each is read for aliasing";
    if (! hasResult())
        return juce::String (PnsNames::kStartTone) + " - Pre plays a pure tone through your plugin";
    if (m_res.frames > 0 && ! postRead())
        return "The tone isn't coming through your plugin clearly - there is nothing to measure its harmonics against";
    return {};
}

//──────────────────────────────────────────────────────────────────────────────
HarmonicsView::ThdnLabel HarmonicsView::thdnLabel() const
{
    const auto b = (size_t) shownBand();
    // A side with frames but no tone clear of its floor has nothing to take
    // THD+N against, as THD and the well say.
    const bool preNone  = m_res.preFrames > 0 && ! preRead();
    const bool postNone = m_res.frames > 0 && ! postRead();
    // The mark compares Post with Pre's THD+N: neither shown, no mark.
    return { preNone ? juce::String ("---") : fmtThdn (m_res.thdnPreBand[b]),
             postNone ? juce::String ("---") : fmtThdn (m_res.thdnPostBand[b]),
             m_res.thdnAtFloorBand[b] && ! postNone && ! preNone ? juce::String ("at floor") : juce::String() };
}

void HarmonicsView::drawSectionTitle (juce::Graphics& g, Column col, int y, const juce::String& title) const
{
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawText (title, col.lx, y, col.rx - col.lx, 12, juce::Justification::centredLeft);
}

// A "Pre" or "Post" label with its reading right-aligned.
void HarmonicsView::drawReadoutRow (juce::Graphics& g, Column col, int y, const juce::String& label,
                                    const juce::String& value, juce::Colour colour, int valueX) const
{
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawText (label, col.lx, y, kLabelW, 12, juce::Justification::centredLeft);
    g.setFont (readoutValueFont (m_style));
    g.setColour (colour);
    g.drawText (value, col.lx + valueX, y - 1, col.rx - col.lx - valueX, 14, juce::Justification::centredRight);
}

void HarmonicsView::drawReadouts (juce::Graphics& g, const pns::plot::Plot& p) const
{
    const auto panel = panelBounds();
    p.drawFrostedPanel (g, panel.toFloat());
    const Column col { panel.getX() + kPanelPad, panel.getRight() - kPanelPad };
    int y = panel.getY() + 8;
    y = drawThdRows (g, col, y);
    y = drawDivider (g, col, y);
    y = drawThdnRows (g, col, y);
    y = drawDivider (g, col, y);
    y = drawHarmonicRows (g, col, y);
    drawFloorRow (g, col, drawDivider (g, col, y + 2));
}

int HarmonicsView::drawDivider (juce::Graphics& g, Column col, int y) const
{
    g.setColour (m_style.panelBorder);
    g.drawHorizontalLine (y, (float) col.lx, (float) col.rx);
    return y + 6;
}

int HarmonicsView::drawThdRows (juce::Graphics& g, Column col, int y) const
{
    drawSectionTitle (g, col, y, "DISTORTION (THD)");
    y += 14;
    // THD is a ratio to the tone: none without one standing clear of the floor.
    drawReadoutRow (g, col, y, "Pre", fmtThd (m_res.pre, preRead()), m_style.panelText);
    y += kReadoutRowH;
    drawReadoutRow (g, col, y, "Post", fmtThd (m_res.post, postRead()), m_style.post);
    return y + kReadoutRowH + 4;
}

// THD+N: Pre's reading is the floor (the tone and the measurement with
// nothing in between); Post near it is marked by the engine (backlog #64).
int HarmonicsView::drawThdnRows (juce::Graphics& g, Column col, int y) const
{
    drawSectionTitle (g, col, y, "THD+N  (Pre is the floor)");
    y += 14;
    const auto lab = thdnLabel();
    drawReadoutRow (g, col, y, "Pre", lab.pre, m_style.panelText);
    y += kReadoutRowH;
    const bool marked = lab.mark.isNotEmpty();
    // The value starts right of the mark, so the two never overlap.
    drawReadoutRow (g, col, y, "Post", lab.post, marked ? m_style.legendText : m_style.post, kMarkedValueX);
    if (marked)
    {
        g.setFont (m_style.legendFont);
        g.setColour (m_style.legendText);
        g.drawText (lab.mark, col.lx + kMarkX, y, kMarkW, 12, juce::Justification::centredLeft);
    }
    return y + kReadoutRowH + 4;
}

int HarmonicsView::drawPairRow (juce::Graphics& g, Column col, int y, const juce::String& label,
                                const juce::String& pre, const juce::String& post) const
{
    const int lx = col.lx;
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawText (label, lx, y, 40, 12, juce::Justification::centredLeft);
    g.setColour (m_style.pre);
    g.drawText (pre,  lx + 42, y, 40, 12, juce::Justification::centredLeft);
    g.setColour (m_style.legendText);
    g.drawText ("/",  lx + 82, y, 8, 12, juce::Justification::centred);
    g.setColour (m_style.post);
    g.drawText (post, lx + 92, y, 40, 12, juce::Justification::centredLeft);
    return y + kReadoutRowH;
}

int HarmonicsView::drawHarmonicRows (juce::Graphics& g, Column col, int y) const
{
    drawSectionTitle (g, col, y, "EACH HARMONIC (dBFS)");
    y += 14;
    for (int h = 1; h < kNumH; ++h)   // H2-H8
        y = drawPairRow (g, col, y, "H" + juce::String (h + 1) + ":",
                         harmDbStr (m_res.pre, h, m_res.preFrames), harmDbStr (m_res.post, h, m_res.frames));
    return y;
}

// The deepest level the harmonics above can be read to.
void HarmonicsView::drawFloorRow (juce::Graphics& g, Column col, int y) const
{
    auto floorStr = [] (double db, int frames) {
        return frames > 0 ? juce::String (juce::roundToInt (db)) : juce::String ("---");
    };
    drawPairRow (g, col, y, "Floor:", floorStr (m_res.pre.floorDb, m_res.preFrames),
                 floorStr (m_res.post.floorDb, m_res.frames));
}

PnsTheme::Summary HarmonicsView::summary() const
{
    if (m_scanMode) return scanSummary();
    if (! m_toneActive && ! m_harmonicsPaused)
        return { juce::String (PnsNames::kStartToneNow) + "  -  Pre plays a pure tone through your plugin." };
    if (m_res.frames == 0)
        return { "Measuring...  the first reading takes about a second." };
    if (! postRead())
        return { "Can't measure  -  the tone isn't coming through your plugin clearly" };

    const float added = thdPost() - (preRead() ? thdPre() : 0.0f);
    const auto hero = heroThd (thdPost());
    // Aliasing the plugin made (#66), after the verdict on its harmonics.
    const juce::String aliasDb = juce::String (juce::roundToInt (m_res.post.aliasDb())) + " dB";
    const juce::String aliasing = aliases() ? "  -  aliasing " + aliasDb : juce::String();
    if (thdPost() < 0.01f || added < 0.005f)
        return { aliases()                ? "No harmonics added in band, but it aliases  -  " + aliasDb
               : m_res.post.aliasBlind    ? "No harmonics added in band  -  " + blindAdvice()
                                          : juce::String ("Clean  -  no measurable harmonics added"),
                 false, "Distortion", hero.value, hero.unit };

    int dom = 1;                                 // loudest of H2..H8 at the output
    for (int h = 2; h < kNumH; ++h)
        if (m_res.post.amp[(size_t) h] > m_res.post.amp[(size_t) dom]) dom = h;
    const int n = dom + 1;
    const juce::String which = n == 2 ? juce::String ("2nd") : n == 3 ? juce::String ("3rd")
                                                             : juce::String (n) + "th";
    const juce::String flavour = (n % 2 == 0) ? "even - smooth, warm" : "odd - edgier, brighter";
    return { "Adds mostly the " + juce::String (which) + " harmonic  -  " + flavour + aliasing, false, "Distortion", hero.value, hero.unit };
}

//==============================================================================
pns::exporting::Table HarmonicsView::exportTable() const
{
    if (m_scanMode) return scanTable();
    pns::exporting::Table t;
    t.settings = { { "Tone (Hz)", juce::String (m_res.toneHz, 2) },
                   { "Sample rate (Hz)", juce::String (m_res.sampleRate, 0) },
                   { "THD Pre / Post (%)", juce::String (m_res.pre.thdPct, 4) + " / " + juce::String (m_res.post.thdPct, 4) },
                   { "Aliasing Pre / Post (re tone)", aliasText (m_res.pre, preRead()) + " / " + aliasText (m_res.post, postRead()) } };
    t.xName = "Harmonic";
    if (! hasResult()) return t;
    for (int h = 0; h < kNumH; ++h) t.x.push_back (h + 1);
    auto& hz = t.add ("Frequency (Hz)").values;
    for (int h = 0; h < kNumH; ++h) hz[(size_t) h] = m_res.toneHz * (h + 1);
    auto side = [&] (const juce::String& name, const pns::analysis::Harmonics& r, bool read)
    {
        auto& c = t.add (name).values;
        for (int h = 0; h < kNumH; ++h)
            if (read && r.amp[h] > 0.0) c[(size_t) h] = relDb (r, h);
    };
    side ("Test tone alone (dB re tone)",     m_res.pre,  preRead());
    side ("Through your plugin (dB re tone)", m_res.post, postRead());
    for (const auto& c : m_slots.slots())
        if (drawable (c))
        {
            auto& col = t.add (c.name + " (dB re tone)").values;
            const auto& db = *c.get ("db");
            const auto& valid = *c.get ("valid");
            for (int h = 0; h < kNumH; ++h)
                if (valid[(size_t) h] >= 0.5f && std::isfinite (db[(size_t) h])) col[(size_t) h] = db[(size_t) h];
        }
    return t;
}

//──────────────────────────────────────────────────────────────────────────────
// Where aliasing starts (#63).
void HarmonicsView::ScanToggle::paintButton (juce::Graphics& g, bool over, bool down)
{
    const bool on = getToggleState();
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (on ? style.post.withAlpha (down ? 0.35f : 0.22f) : style.panelBorder.withAlpha (down ? 0.6f : over ? 0.4f : 0.0f));
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (on ? style.post : style.panelBorder.brighter (over ? 0.6f : 0.3f));
    g.drawRoundedRectangle (r, 4.0f, 1.0f);
    g.setFont (style.legendFont);
    g.setColour (on ? style.post : style.legendText);
    g.drawText (getName(), getLocalBounds(), juce::Justification::centred, false);
}

void HarmonicsView::setScanMode (bool on)
{
    m_scanMode = on;
    m_scanBtn.setToggleState (on, juce::dontSendNotification);
    if (! on) m_scan.stop();
    for (auto& b : m_bandBtn) b.setVisible (hasResult() && ! m_scanMode);
    layoutScanButton();
    repaint();
}

juce::String HarmonicsView::scanVerdict() const
{
    return pns::aliasscan::verdictOf (m_scan.steps()).text;
}

juce::String HarmonicsView::scanStatus() const
{
    const auto& steps = m_scan.steps();
    const int total = (int) steps.size();
    if (m_scan.running())
        return "Step " + juce::String (m_scan.stepIndex() + 1) + " of " + juce::String (total) + ": "
             + pns::aliasscan::hzText (m_scan.wantHz());
    const int taken = (int) std::count_if (steps.begin(), steps.end(),
                                           [] (const auto& s) { return s.state != pns::aliasscan::StepState::Pending; });
    if (total == 0) return {};
    if (taken < total) return "Stopped after " + juce::String (taken) + " of " + juce::String (total) + " steps";
    return "Tone at " + juce::String (m_scan.levelDb(), 1) + " dBFS; counted from "
         + juce::String (juce::roundToInt (pns::aliasscan::kOnsetDb)) + " dB below it";
}

void HarmonicsView::setToneLevel (double db)
{
    if (db == m_toneLevelDb) return;
    m_toneLevelDb = db;
    if (m_scan.running()) m_scan.start (db, m_clock());   // one level per scan: over from the first step
}

// The scan as the export has it: each step's tone, and its aliasing where read.
pns::exporting::Table HarmonicsView::scanTable() const
{
    namespace as = pns::aliasscan;
    pns::exporting::Table t;
    const auto v = as::verdictOf (m_scan.steps());
    t.settings = { { "Aliasing scan", v.text.isNotEmpty() ? v.text : scanStatus() },
                   { "Tone level (dBFS)", juce::String (m_scan.steps().empty() ? m_toneLevelDb : m_scan.levelDb(), 1) },
                   { "Counts from (dB re tone)", juce::String (juce::roundToInt (as::kOnsetDb)) } };
    t.xName = "Tone (Hz)";
    for (const auto& s : m_scan.steps()) t.x.push_back (s.hz);
    // Enough to rebuild the verdict: a step counts where the plugin's
    // aliasing reaches the line and is over what its input carried.
    t.add ("Aliasing (dB re tone)");
    t.add ("Input's own aliasing (dB re tone)");
    t.add ("Counts (1) or not (0)");
    t.add ("Read (1) / n/a (2) / tone not clear (3) / no reading (4)");   // all added first: a reference across an add would dangle
    for (size_t i = 0; i < m_scan.steps().size(); ++i)
    {
        const auto& s = m_scan.steps()[i];
        if (s.state == as::StepState::Read)
        {
            if (s.aliasDb > -300.0)    t.columns[0].values[i] = s.aliasDb;
            if (s.preAliasDb > -300.0) t.columns[1].values[i] = s.preAliasDb;
            t.columns[2].values[i] = s.aliases() ? 1.0 : 0.0;
        }
        if (s.state != as::StepState::Pending) t.columns[3].values[i] = (double) (int) s.state;
    }
    return t;
}

void HarmonicsView::saveState (juce::ValueTree& v) const
{
    v.setProperty ("aliasScan", m_scanMode, nullptr);
    // The level the steps were played at; none without steps.
    if (m_scan.steps().empty()) v.removeProperty ("aliasScanLevelDb", nullptr);
    else                        v.setProperty ("aliasScanLevelDb", m_scan.levelDb(), nullptr);
    if (! m_scan.steps().empty()) v.setProperty ("aliasScanSteps", pns::aliasscan::toString (m_scan.steps()), nullptr);
    else                          v.removeProperty ("aliasScanSteps", nullptr);
}

// A scan that was running when saved comes back as far as it got.
void HarmonicsView::loadState (const juce::ValueTree& v)
{
    const double level = v.getProperty ("aliasScanLevelDb", -6.0);
    m_scan.setSteps (pns::aliasscan::fromString (v["aliasScanSteps"].toString()),
                     std::isfinite (level) ? juce::jlimit (-48.0, 0.0, level) : -6.0);
    setScanMode ((bool) v.getProperty ("aliasScan", false));
}

pns::plot::Plot HarmonicsView::scanPlot() const
{
    auto area = getLocalBounds().toFloat().reduced (8.0f, 0.0f);
    area.removeFromTop (kRowTop + (float) kRowH + kRowGap);
    area.removeFromRight ((float) kReadoutW - 8.0f);
    pns::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 12.0f; geo.marginT = 0.0f; geo.marginB = 22.0f;
    geo.zeroLabelBright = false;
    return { m_style, geo, area, pns::plot::Axis::log (400.0, 25000.0), pns::plot::Axis::linear (kScanFloorDb, 0.0) };
}

void HarmonicsView::paintScan (juce::Graphics& g, const pns::plot::Plot& p) const
{
    namespace as = pns::aliasscan;
    {
        const auto r = titleArea();
        juce::Graphics::ScopedSaveState clip (g);
        g.reduceClipRegion (r.toNearestInt());
        p.drawTitle (g, r, kScanTitle, kScanTech);
    }
    p.drawWell (g);
    p.drawYGrid (g, pns::plot::linearTicks (p.yAxis(), 8));
    p.drawXGrid (g, pns::plot::fixedTicks ({ 500, 1000, 2000, 5000, 10000, 20000 }, true));

    const auto& steps = m_scan.steps();
    if (steps.empty())
    {
        g.setFont (m_style.messageFont);
        g.setColour (m_style.legendText);
        g.drawFittedText (juce::String (PnsNames::kStartTone) + " - Pre plays the tone in steps from 500 Hz up, "
                          "and each is read for aliasing", p.rect().reduced (20.0f).toNearestInt(),
                          juce::Justification::centred, 2);
        drawScanPanel (g, p);
        return;
    }
    const auto v = as::verdictOf (steps);
    {
        const pns::plot::Plot::WellClip clip (p, g);
        // The threshold: aliasing this loud or louder counts.
        const float ty = p.y (as::kOnsetDb);
        g.setColour (m_style.warn.withAlpha (0.6f));
        const float dash[] { 4.0f, 4.0f };
        g.drawDashedLine ({ p.rect().getX(), ty, p.rect().getRight(), ty }, dash, 2, 1.0f);

        // The steps read, joined; a step with none found sits on the floor.
        juce::Path line;
        bool started = false;
        for (const auto& s : steps)
        {
            if (s.state != as::StepState::Read) { started = false; continue; }   // a gap: not joined over
            const juce::Point<float> pt (p.x (s.hz), p.y (juce::jmax (kScanFloorDb, s.aliasDb)));
            if (! started) line.startNewSubPath (pt); else line.lineTo (pt);
            started = true;
        }
        p.strokePost (g, line);
        for (const auto& s : steps)
        {
            const float x = p.x (s.hz);
            if (s.state == as::StepState::Read)
            {
                g.setColour (s.aliases() ? m_style.warn : m_style.post);
                g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ x, p.y (juce::jmax (kScanFloorDb, s.aliasDb)) }));
            }
            else if (s.state != as::StepState::Pending)
            {
                // Can't be read: said on the floor, under where a reading would be.
                g.setFont (m_style.legendFont);
                g.setColour (m_style.legendText);
                g.drawText (s.state == as::StepState::Blind ? "n/a" : "---",
                            juce::Rectangle<float> (30.0f, 14.0f).withCentre ({ x, p.rect().getBottom() - 10.0f }),
                            juce::Justification::centred, false);
            }
        }
    }
    if (v.onset >= 0) p.drawMark (g, steps[(size_t) v.onset].hz, "starts");
    if (m_scan.running()) p.drawMark (g, m_scan.wantHz(), as::hzText (m_scan.wantHz()));
    p.drawLegend (g, { { kPostName, m_style.post } });
    drawScanPanel (g, p);
}

void HarmonicsView::drawScanPanel (juce::Graphics& g, const pns::plot::Plot& p) const
{
    const auto panel = panelBounds().withHeight (juce::jmin (panelBounds().getHeight(), kScanPanelH));
    p.drawFrostedPanel (g, panel.toFloat());
    const Column col { panel.getX() + kPanelPad, panel.getRight() - kPanelPad };
    int y = panel.getY() + 8;
    drawSectionTitle (g, col, y, "ALIASING SCAN");
    y += 18;
    const auto v = pns::aliasscan::verdictOf (m_scan.steps());
    g.setFont (readoutValueFont (m_style));
    g.setColour (v.onset >= 0 ? m_style.warn : m_style.post);
    const auto verdict = v.text.isNotEmpty() ? v.text : juce::String (m_scan.running() ? "Reading..." : "---");
    g.drawFittedText (verdict, col.lx, y, col.rx - col.lx, 34, juce::Justification::topLeft, 2, 1.0f);
    y += 40;
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawFittedText (scanStatus(), col.lx, y, col.rx - col.lx, 28, juce::Justification::topLeft, 2, 1.0f);
}

// The banner while Scan is on: the verdict, and where it starts as the hero.
PnsTheme::Summary HarmonicsView::scanSummary() const
{
    namespace as = pns::aliasscan;
    const auto& steps = m_scan.steps();
    if (steps.empty())
        return { juce::String (PnsNames::kStartToneNow) + "  -  Pre plays the tone in steps and finds where aliasing starts." };
    const auto v = as::verdictOf (steps);
    auto hero = [] (double hz) -> std::pair<juce::String, juce::String>
    {
        const auto t = as::hzText (hz);
        return { t.upToFirstOccurrenceOf (" ", false, false), t.fromFirstOccurrenceOf (" ", false, false) };
    };
    const juce::String counted = "counted from " + juce::String (juce::roundToInt (as::kOnsetDb)) + " dB below a "
                               + juce::String (m_scan.levelDb(), 1) + " dBFS tone";
    if (v.onset >= 0)
    {
        const auto [value, unit] = hero (steps[(size_t) v.onset].hz);
        // Nothing under it read clean (a step that couldn't be read, or none at
        // all below the first): it may start lower. By, not from.
        const bool from = ! v.gapBefore && v.lastClean >= 0;
        return { v.text + "  -  " + counted, false, from ? "Aliasing from" : "Aliasing by", value, unit };
    }
    if (m_scan.running())
        return { "Scanning for aliasing  -  " + scanStatus() };
    if (! v.complete)
        return { scanStatus() + "  -  " + juce::String (PnsNames::kStartTone) + " to scan again" };
    if (v.numRead == 0)
    {
        // Say which: a tone that came in buried, steps whose folds all hid,
        // or no clean reading in time (Pre not playing, or the plugin putting
        // out NaN: either side, so it names both).
        const auto any = [&steps] (as::StepState st)
            { return std::any_of (steps.begin(), steps.end(), [st] (const as::Step& s) { return s.state == st; }); };
        if (any (as::StepState::NoTone))
            return { v.text + "  -  the tone isn't coming through your plugin clearly" };
        if (any (as::StepState::Blind))
            return { v.text + "  -  where the tone came through, its folds landed on harmonics (n/a)" };
        return { v.text + "  -  no clean reading of the tone came in time; check that Pre is playing it and your plugin passes it" };
    }
    const auto [value, unit] = hero (steps[(size_t) v.lastClean].hz);
    return { v.text + "  -  " + counted, false, "No aliasing up to", value, unit };
}
