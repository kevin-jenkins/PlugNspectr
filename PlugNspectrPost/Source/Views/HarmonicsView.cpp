#include "../PnsNames.h"
#include "HarmonicsView.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>

//==============================================================================
// HarmonicsView
//==============================================================================
HarmonicsView::HarmonicsView (PlugNspectrPostProcessor& p) : m_proc (p)
{
    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
        m_bandBox.addItem (pns::analysis::kThdnBands[b].name, b + 1);
    m_bandBox.setSelectedId (m_proc.thdnBand() + 1, juce::dontSendNotification);
    m_bandBox.setTooltip ("THD+N band: the noise and distortion counted are those inside it");
    m_bandBox.onChange = [this]
    {
        // Every band is in the result already: nothing to re-read (a frozen
        // reading must stay the one measured).
        m_proc.setThdnBand (shownBand());
        repaint();
    };
    addChildComponent (m_bandBox);
    // THD+N's per-frame FFTs on a worker, not the host's message thread.
    m_proc.startHarmonicsBackground();
}

void HarmonicsView::resized()
{
    const int lx = getWidth() - kReadoutW + PnsTheme::kPaddingSmall;
    const int rx = getWidth() - PnsTheme::kPaddingMid;
    const int panelTop = PnsTheme::kPaddingLarge + 16 - PnsTheme::kPaddingSmall;
    m_bandBox.setBounds (lx, panelTop + kPanelH + kBandBoxGap, rx - lx, kBandBoxH);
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
        m_bandBox.setVisible (true);
        m_res             = {};
        m_lastGen         = 0xffffffffu;
    }
    else
    {
        // Deactivating — freeze the last measurement
        m_toneActive      = false;
        m_harmonicsPaused = true;
    }
    repaint();
}

void HarmonicsView::mouseMove (const juce::MouseEvent& e)
{
    (void) e;
    // Harmonic dot hit-testing is done in paint(); just trigger repaint on move.
    repaint();
}

void HarmonicsView::mouseExit (const juce::MouseEvent&)
{
    if (m_hoveredHarmonic != -1) { m_hoveredHarmonic = -1; repaint(); }
}

//──────────────────────────────────────────────────────────────────────────────
void HarmonicsView::update()
{
    // A project loaded with the editor open can change the band underneath;
    // the result holds every band, so a frozen one follows it too.
    if (m_bandBox.getSelectedId() != m_proc.thdnBand() + 1)
    {
        m_bandBox.setSelectedId (m_proc.thdnBand() + 1, juce::dontSendNotification);
        repaint();
    }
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
    }
    else if (tgen != m_lastThdnGen)
    {
        // The worker published THD+N for frames the last read didn't have.
        m_lastThdnGen = tgen;
        m_proc.getHarmonicsThdn (m_res);
    }
}

//──────────────────────────────────────────────────────────────────────────────
void HarmonicsView::paint (juce::Graphics& g)
{
    g.fillAll (PnsTheme::kBgDark);

    // Show "Activate" prompt only when tone has never been run (no frozen data)
    if (!m_toneActive && !m_harmonicsPaused)
    {
        g.setFont (PnsTheme::fontPrimary());
        g.setColour (PnsTheme::kTextSecondary);
        g.drawText (juce::String (PnsNames::kStartTone) + " - Pre plays a pure tone through your plugin",
                    getLocalBounds(), juce::Justification::centred);
        return;
    }

    // ── Split area: spectrum left, readouts right ─────────────────────────
    const float W = (float) getWidth(), H = (float) getHeight();
    const auto specArea    = juce::Rectangle<float> (0, 0, W - kReadoutW, H);
    const auto readoutArea = juce::Rectangle<float> (W - kReadoutW, 0, (float) kReadoutW, H);

    drawSpectrumArea (g, specArea);
    drawReadouts     (g, readoutArea);

    // ── Status badge in top-left of spectrum area ─────────────────────────
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary.withAlpha (0.65f));
    const juce::String badge = m_harmonicsPaused ? juce::String ("PAUSED")
                             : m_res.frames == 0 ? juce::String ("MEASURING...")
                             : "AVERAGING " + juce::String (juce::jmin (m_res.frames, PlugNspectrPostProcessor::kHarmAvg))
                               + "/" + juce::String (PlugNspectrPostProcessor::kHarmAvg);
    g.drawText (badge, (int) kSpecML + 4, (int) kSpecMT + 4, 140, 12, juce::Justification::centredLeft);
}

//──────────────────────────────────────────────────────────────────────────────
namespace
{
float ampToDb (double a) { return (float) (20.0 * std::log10 (juce::jmax (a, 1.0e-15))); }
}

// The spectrum plot's frame and axes: log frequency from just under the
// tone to past H8 (or Nyquist), dBFS from kMinDb to kMaxDb.
std::optional<HarmonicsView::SpecPlot> HarmonicsView::specPlot (juce::Rectangle<float> area) const
{
    const double sr = m_res.sampleRate > 0.0 ? m_res.sampleRate : m_proc.getSampleRate();
    if (sr <= 0.0) return std::nullopt;
    SpecPlot p;
    p.sr = sr;
    p.px = area.getX() + kSpecML;
    p.py = area.getY() + kSpecMT;
    p.pw = area.getWidth()  - kSpecML - kSpecMR;
    p.ph = area.getHeight() - kSpecMT - kSpecMB;
    if (p.pw <= 0 || p.ph <= 0) return std::nullopt;
    p.fund   = (float) (m_res.toneHz > 0.0 ? m_res.toneHz : m_toneFreq);
    p.xMin   = p.fund * 0.8f;
    p.xMax   = juce::jmin (p.fund * 8.0f * 1.5f, (float) sr * 0.5f);
    p.logMin = std::log10 (p.xMin);
    p.logMax = std::log10 (juce::jmax (p.xMax, p.xMin * 1.01f));
    return p;
}

float HarmonicsView::SpecPlot::x (float f) const
{
    f = juce::jlimit (xMin, xMax, f);
    return px + pw * (std::log10 (f) - logMin) / (logMax - logMin);
}

float HarmonicsView::SpecPlot::y (float db) const
{
    db = juce::jlimit (kMinDb, kMaxDb, db);
    return py + ph * (1.0f - (db - kMinDb) / (kMaxDb - kMinDb));
}

void HarmonicsView::drawSpectrumArea (juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto plot = specPlot (area);
    if (! plot) return;
    PnsTheme::drawPlotCard (g, { plot->px, plot->py, plot->pw, plot->ph });
    PnsTheme::drawPanelTitle (g, area.withHeight (kSpecMT), "WHAT IT ADDS", "harmonic spectrum, dBFS");
    drawSpectrumGrid (g, *plot, area.getX());
    drawSpectra      (g, *plot);
    drawHarmonicDots (g, *plot);
    drawHarmonicTip  (g, *plot);
    g.setColour (PnsTheme::kBorderSubtle);
    g.drawRect (plot->px, plot->py, plot->pw, plot->ph, 1.0f);
}

// dB grid lines, and the H1-H8 marker lines with their labels.
void HarmonicsView::drawSpectrumGrid (juce::Graphics& g, const SpecPlot& p, float areaX) const
{
    g.setFont (PnsTheme::fontLabel());
    for (float db = kMaxDb; db >= kMinDb; db -= 20.0f)
    {
        const float y = p.y (db);
        g.setColour (db == 0.0f ? PnsTheme::kZeroLine : PnsTheme::kGridLine);
        g.drawHorizontalLine (juce::roundToInt (y), p.px, p.px + p.pw);
        g.setColour (PnsTheme::kGridLabel);
        juce::String lbl = (db == 0.0f) ? "0" : juce::String (juce::roundToInt (db));
        g.drawText (lbl, (int) areaX, juce::roundToInt (y) - 7,
                    juce::roundToInt (kSpecML) - 4, 14, juce::Justification::centredRight);
    }
    for (int h = 0; h < kNumH; ++h)
    {
        const float freq = p.fund * (float) (h + 1);
        if (freq < p.xMin || freq > p.xMax) continue;
        const float x = p.x (freq);
        g.setColour (PnsTheme::kBorderSubtle);
        PnsTheme::drawDottedVLine (g, x, p.py, p.py + p.ph);
        g.setFont (PnsTheme::fontLabel());
        g.setColour (PnsTheme::kGridLabel);
        g.drawText ("H" + juce::String (h + 1),
                    juce::roundToInt (x) - 10, juce::roundToInt (p.py) - (int) kSpecMT + 2,
                    20, 12, juce::Justification::centred);
    }
}

// Tens of thousands of bins: the loudest bin per pixel column (a peak-hold
// decimation, so no harmonic disappears between pixels).
juce::Path HarmonicsView::spectrumPath (const SpecPlot& pl, const std::vector<float>& spec) const
{
    juce::Path p;
    const int  n    = m_res.fftSize;
    const auto binW = n > 0 ? pl.sr / n : 0.0;
    if (n == 0 || spec.size() < (size_t) (n / 2 + 1)) return p;
    const int cols = juce::jmax (1, (int) pl.pw);
    bool started = false;
    for (int c = 0; c < cols; ++c)
    {
        const double f0 = std::pow (10.0, pl.logMin + (pl.logMax - pl.logMin) * (double) c / cols);
        const double f1 = std::pow (10.0, pl.logMin + (pl.logMax - pl.logMin) * (double) (c + 1) / cols);
        const int k0 = juce::jlimit (1, n / 2, (int) std::floor (f0 / binW));
        const int k1 = juce::jlimit (k0, n / 2, (int) std::ceil (f1 / binW));
        float pk = -1000.0f;
        for (int k = k0; k <= k1; ++k) pk = juce::jmax (pk, spec[(size_t) k]);
        const float x = pl.px + (float) c, y = pl.y (pk);
        if (! started) { p.startNewSubPath (x, y); started = true; }
        else             p.lineTo (x, y);
    }
    return p;
}

// Pre ghosted, Post with its glow, and Post's noise floor dashed.
void HarmonicsView::drawSpectra (juce::Graphics& g, const SpecPlot& p) const
{
    if (m_res.preFrames > 0)
    {
        g.setColour (PnsTheme::kColorPre.withAlpha (0.40f));
        g.strokePath (spectrumPath (p, m_res.specPreDb), juce::PathStrokeType (1.0f));
    }
    if (m_res.frames == 0) return;
    PnsTheme::drawGlowLine (g, spectrumPath (p, m_res.specPostDb), PnsTheme::kColorPost, 1.5f);
    const float fy = p.y ((float) m_res.post.floorDb);
    g.setColour (PnsTheme::kTextSecondary.withAlpha (0.6f));
    const float dash[] = { 4.0f, 4.0f };
    g.drawDashedLine ({ p.px, fy, p.px + p.pw, fy }, dash, 2, 1.0f);
    g.setFont (PnsTheme::fontLabel());
    g.drawText ("floor " + juce::String (juce::roundToInt (m_res.post.floorDb)) + " dB",
                juce::roundToInt (p.px + p.pw) - 90, juce::roundToInt (fy) - 13, 86, 12,
                juce::Justification::centredRight);
}

// Post's H2-H8 peaks: cyan to pink, with a glow; notes the one under the mouse.
void HarmonicsView::drawHarmonicDots (juce::Graphics& g, const SpecPlot& p)
{
    const juce::Point<float> mousePos = getMouseXYRelative().toFloat();
    m_hoveredHarmonic = -1;
    for (int h = 1; h < kNumH; ++h)   // H2-H8
    {
        const float freq  = p.fund * (float) (h + 1);
        if (freq < p.xMin || freq > p.xMax || m_res.post.amp[h] <= 0.0) continue;
        const float x     = p.x (freq);
        const float y     = p.y (ampToDb (m_res.post.amp[h]));
        const float t     = (float) (h - 1) / (float) (kNumH - 2);  // 0=H2, 1=H8
        const juce::Colour col = PnsTheme::kColorHarmLow.interpolatedWith (PnsTheme::kColorHarmHigh, t);
        g.setColour (col.withAlpha (0.22f));
        g.fillEllipse (x - 7.0f, y - 7.0f, 14.0f, 14.0f);
        g.setColour (col.withAlpha (0.45f));
        g.fillEllipse (x - 5.0f, y - 5.0f, 10.0f, 10.0f);
        g.setColour (col);
        g.fillEllipse (x - 3.5f, y - 3.5f, 7.0f, 7.0f);
        if (mousePos.getDistanceFrom ({ x, y }) < 10.0f)
            m_hoveredHarmonic = h;
    }
}

void HarmonicsView::drawHarmonicTip (juce::Graphics& g, const SpecPlot& p) const
{
    if (m_hoveredHarmonic < 1) return;
    const float freq = p.fund * (float) (m_hoveredHarmonic + 1);
    const float db   = ampToDb (m_res.post.amp[m_hoveredHarmonic]);
    const juce::String tip = "H" + juce::String (m_hoveredHarmonic + 1)
                           + ": " + juce::String (db, 1) + " dB";
    const float tx = p.x (freq);
    const float ty = p.y (db) - 18.0f;
    g.setColour (PnsTheme::kBgWidget);
    g.fillRoundedRectangle (tx - 2.0f, ty - 2.0f, 76.0f, 15.0f, 3.0f);
    g.setColour (PnsTheme::kBorderSubtle);
    g.drawRoundedRectangle (tx - 2.0f, ty - 2.0f, 76.0f, 15.0f, 3.0f, 1.0f);
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextPrimary);
    g.drawText (tip, (int) tx - 2, (int) ty - 2, 76, 15, juce::Justification::centred);
}

//──────────────────────────────────────────────────────────────────────────────
// THD+N in dB, as it is usually quoted; "---" until there is a frame.
static juce::String fmtThdn (const pns::analysis::Thdn& t)
{
    if (! t.valid) return "---";
    return juce::String (t.db, 1) + " dB";
}

HarmonicsView::ThdnLabel HarmonicsView::thdnLabel() const
{
    const auto b = (size_t) shownBand();
    return { fmtThdn (m_res.thdnPreBand[b]), fmtThdn (m_res.thdnPostBand[b]),
             m_res.thdnAtFloorBand[b] ? juce::String ("at floor") : juce::String() };
}

// THD as a percentage while it is readable that way, in dB once it is tiny.
static juce::String fmtThd (double pct, bool valid)
{
    if (! valid) return "---";
    if (pct >= 0.001) return juce::String (pct, pct < 0.1 ? 4 : 2) + " %";
    return juce::String (juce::roundToInt (20.0 * std::log10 (juce::jmax (pct / 100.0, 1.0e-15)))) + " dB";
}

namespace
{
constexpr int kRowH = 15;

// A harmonic not 10 dB clear of the floor reads "<fl"; one past Nyquist "n/a".
juce::String harmDbStr (const pns::analysis::Harmonics& h, int k, int frames)
{
    if (frames == 0)      return "---";
    if (! h.inBand[k])    return "n/a";
    if (h.amp[k] <= 0.0)  return "<fl";
    return juce::String (juce::roundToInt (20.0 * std::log10 (h.amp[k])));
}

void drawSectionTitle (juce::Graphics& g, int lx, int rx, int y, const juce::String& title)
{
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary);
    g.drawText (title, lx, y, rx - lx, 11, juce::Justification::centredLeft);
}

// A "Pre" or "Post" label with its reading right-aligned.
void drawReadoutRow (juce::Graphics& g, int lx, int rx, int y, const juce::String& label,
                     const juce::String& value, juce::Colour colour, int valueX = HarmonicsView::kValueX)
{
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary);
    g.drawText (label, lx, y, HarmonicsView::kLabelW, 12, juce::Justification::centredLeft);
    g.setFont (PnsTheme::fontReadout());
    g.setColour (colour);
    g.drawText (value, lx + valueX, y - 1, rx - lx - valueX, 14, juce::Justification::centredRight);
}
} // namespace

void HarmonicsView::drawReadouts (juce::Graphics& g, juce::Rectangle<float> area)
{
    const Column col { (int) area.getX() + PnsTheme::kPaddingSmall,
                       (int) area.getRight() - PnsTheme::kPaddingMid };
    int y = (int) area.getY() + PnsTheme::kPaddingLarge + 16;
    // Frosted panel under all the readouts (THD, THD+N, harmonics, floor).
    PnsTheme::drawFrostedPanel (g, juce::Rectangle<float> (
        (float) col.lx, (float) (y - PnsTheme::kPaddingSmall), (float) (col.rx - col.lx), (float) kPanelH));
    y = drawThdRows (g, col, y);
    y = drawDivider (g, col, y);
    y = drawThdnRows (g, col, y);
    y = drawDivider (g, col, y);
    y = drawHarmonicRows (g, col, y);
    drawFloorRow (g, col, drawDivider (g, col, y + 2));
}

int HarmonicsView::drawDivider (juce::Graphics& g, Column col, int y)
{
    g.setColour (PnsTheme::kBorderSubtle);
    g.drawHorizontalLine (y, (float) col.lx, (float) col.rx);
    return y + 6;
}

int HarmonicsView::drawThdRows (juce::Graphics& g, Column col, int y) const
{
    drawSectionTitle (g, col.lx, col.rx, y, "DISTORTION (THD)");
    y += 14;
    drawReadoutRow (g, col.lx, col.rx, y, "Pre", fmtThd (m_res.pre.thdPct, m_res.preFrames > 0),
                    PnsTheme::kTextPrimary);
    y += kRowH;
    drawReadoutRow (g, col.lx, col.rx, y, "Post", fmtThd (m_res.post.thdPct, m_res.frames > 0),
                    PnsTheme::kColorPost);
    return y + kRowH + 4;
}

// THD+N: Pre's reading is the floor (the tone and the measurement with
// nothing in between); Post near it is marked by the engine (backlog #64).
int HarmonicsView::drawThdnRows (juce::Graphics& g, Column col, int y) const
{
    drawSectionTitle (g, col.lx, col.rx, y, "THD+N  (Pre is the floor)");
    y += 14;
    const auto lab = thdnLabel();
    drawReadoutRow (g, col.lx, col.rx, y, "Pre", lab.pre, PnsTheme::kTextPrimary);
    y += kRowH;
    const bool marked = lab.mark.isNotEmpty();
    // The value starts right of the mark, so the two never overlap.
    drawReadoutRow (g, col.lx, col.rx, y, "Post", lab.post,
                    marked ? PnsTheme::kTextSecondary : PnsTheme::kColorPost, kMarkedValueX);
    if (marked)
    {
        g.setFont (PnsTheme::fontLabel());
        g.setColour (PnsTheme::kTextSecondary.withAlpha (0.8f));
        g.drawText (lab.mark, col.lx + kMarkX, y, kMarkW, 12, juce::Justification::centredLeft);
    }
    return y + kRowH + 4;
}

int HarmonicsView::drawPairRow (juce::Graphics& g, Column col, int y, const juce::String& label,
                                const juce::String& pre, const juce::String& post)
{
    const int lx = col.lx;
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary);
    g.drawText (label, lx, y, 34, 12, juce::Justification::centredLeft);
    g.setColour (PnsTheme::kColorPreAvg);
    g.drawText (pre,  lx + 36, y, 34, 12, juce::Justification::centredLeft);
    g.setColour (PnsTheme::kTextSecondary);
    g.drawText ("/",  lx + 70, y, 8, 12, juce::Justification::centred);
    g.setColour (PnsTheme::kColorPost);
    g.drawText (post, lx + 80, y, 34, 12, juce::Justification::centredLeft);
    return y + kRowH;
}

int HarmonicsView::drawHarmonicRows (juce::Graphics& g, Column col, int y) const
{
    drawSectionTitle (g, col.lx, col.rx, y, "EACH HARMONIC (dBFS)");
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
    if (! m_toneActive && ! m_harmonicsPaused)
        return { juce::String (PnsNames::kStartToneNow) + "  -  Pre plays a pure tone through your plugin." };
    if (m_res.frames == 0)
        return { "Measuring...  the first reading takes about a second." };

    const float added = thdPost() - thdPre();
    const juce::String hero = PnsTheme::fmtPct (thdPost()).dropLastCharacters (1);
    if (thdPost() < 0.01f || added < 0.005f)
        return { "Clean  -  no measurable harmonics added", false, "Distortion", hero, "%" };

    int dom = 1;                                 // loudest of H2..H8 at the output
    for (int h = 2; h < kNumH; ++h)
        if (m_res.post.amp[(size_t) h] > m_res.post.amp[(size_t) dom]) dom = h;
    const int n = dom + 1;
    const juce::String which = n == 2 ? juce::String ("2nd") : n == 3 ? juce::String ("3rd")
                                                             : juce::String (n) + "th";
    const juce::String flavour = (n % 2 == 0) ? "even - smooth, warm" : "odd - edgier, brighter";
    return { "Adds mostly the " + which + " harmonic  -  " + flavour, false, "Distortion", hero, "%" };
}
