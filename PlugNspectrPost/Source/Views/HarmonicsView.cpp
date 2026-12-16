#include "HarmonicsView.h"

#include <algorithm>
#include <cmath>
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
    m_bandBox.setBounds (lx, panelTop + kPanelH + 6, rx - lx, 20);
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
        m_atFloor         = {};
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
    else return;
    markFloor();
}

void HarmonicsView::markFloor()
{
    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
        m_atFloor[(size_t) b] = pns::analysis::thdnAtFloor (m_res.thdnPreBand[(size_t) b],
                                                            m_res.thdnPostBand[(size_t) b], m_atFloor[(size_t) b]);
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
        g.drawText ("Turn on Test Tone (bottom bar) - Pre plays a pure tone through your plugin",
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
    constexpr float kML = 52.0f, kMT = 28.0f;
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary.withAlpha (0.65f));
    const juce::String badge = m_harmonicsPaused ? juce::String ("PAUSED")
                             : m_res.frames == 0 ? juce::String ("MEASURING...")
                             : "AVERAGING " + juce::String (juce::jmin (m_res.frames, PlugNspectrPostProcessor::kHarmAvg))
                               + "/" + juce::String (PlugNspectrPostProcessor::kHarmAvg);
    g.drawText (badge, (int) kML + 4, (int) kMT + 4, 140, 12, juce::Justification::centredLeft);
}

//──────────────────────────────────────────────────────────────────────────────
void HarmonicsView::drawSpectrumArea (juce::Graphics& g, juce::Rectangle<float> area)
{
    const double sr = m_res.sampleRate > 0.0 ? m_res.sampleRate : m_proc.getSampleRate();
    if (sr <= 0.0) return;

    constexpr float kML = 52.0f, kMR = 8.0f, kMT = 28.0f, kMB = 22.0f;
    const float px = area.getX() + kML,  py = area.getY() + kMT;
    const float pw = area.getWidth()  - kML - kMR;
    const float ph = area.getHeight() - kMT - kMB;
    if (pw <= 0 || ph <= 0) return;

    const float fund     = (float) (m_res.toneHz > 0.0 ? m_res.toneHz : m_toneFreq);
    const float xMin     = fund * 0.8f;
    const float xMax     = juce::jmin (fund * 8.0f * 1.5f, (float) sr * 0.5f);
    const float kLogMin  = std::log10 (xMin);
    const float kLogMax  = std::log10 (juce::jmax (xMax, xMin * 1.01f));

    auto freqToX = [&] (float f) -> float {
        f = juce::jlimit (xMin, xMax, f);
        return px + pw * (std::log10 (f) - kLogMin) / (kLogMax - kLogMin);
    };
    auto dbToY = [&] (float db) -> float {
        db = juce::jlimit (kMinDb, kMaxDb, db);
        return py + ph * (1.0f - (db - kMinDb) / (kMaxDb - kMinDb));
    };
    auto ampToDb = [] (double a) { return (float) (20.0 * std::log10 (juce::jmax (a, 1.0e-15))); };

    // Background
    PnsTheme::drawPlotCard (g, { px, py, pw, ph });

    // Title
    PnsTheme::drawPanelTitle (g, area.withHeight (kMT), "WHAT IT ADDS", "harmonic spectrum, dBFS");

    // dB grid
    g.setFont (PnsTheme::fontLabel());
    for (float db = kMaxDb; db >= kMinDb; db -= 20.0f)
    {
        const float y = dbToY (db);
        g.setColour (db == 0.0f ? PnsTheme::kZeroLine : PnsTheme::kGridLine);
        g.drawHorizontalLine (juce::roundToInt (y), px, px + pw);
        g.setColour (PnsTheme::kGridLabel);
        juce::String lbl = (db == 0.0f) ? "0" : juce::String (juce::roundToInt (db));
        g.drawText (lbl, (int) area.getX(), juce::roundToInt (y) - 7,
                    juce::roundToInt (kML) - 4, 14, juce::Justification::centredRight);
    }

    // Harmonic marker lines and labels (H1-H8)
    for (int h = 0; h < kNumH; ++h)
    {
        const float freq = fund * (float) (h + 1);
        if (freq < xMin || freq > xMax) continue;
        const float x = freqToX (freq);
        g.setColour (PnsTheme::kBorderSubtle);
        PnsTheme::drawDottedVLine (g, x, py, py + ph);
        g.setFont (PnsTheme::fontLabel());
        g.setColour (PnsTheme::kGridLabel);
        g.drawText ("H" + juce::String (h + 1),
                    juce::roundToInt (x) - 10, juce::roundToInt (py) - (int) kMT + 2,
                    20, 12, juce::Justification::centred);
    }

    // Spectra: tens of thousands of bins, so draw the loudest bin per pixel
    // column (a peak-hold decimation, so no harmonic disappears between pixels).
    const int  n    = m_res.fftSize;
    const auto binW = n > 0 ? sr / n : 0.0;
    auto buildPath = [&] (const std::vector<float>& spec) -> juce::Path
    {
        juce::Path p;
        if (n == 0 || spec.size() < (size_t) (n / 2 + 1)) return p;
        const int cols = juce::jmax (1, (int) pw);
        bool started = false;
        for (int c = 0; c < cols; ++c)
        {
            const double f0 = std::pow (10.0, kLogMin + (kLogMax - kLogMin) * (double) c / cols);
            const double f1 = std::pow (10.0, kLogMin + (kLogMax - kLogMin) * (double) (c + 1) / cols);
            const int k0 = juce::jlimit (1, n / 2, (int) std::floor (f0 / binW));
            const int k1 = juce::jlimit (k0, n / 2, (int) std::ceil (f1 / binW));
            float pk = -1000.0f;
            for (int k = k0; k <= k1; ++k) pk = juce::jmax (pk, spec[(size_t) k]);
            const float x = px + (float) c, y = dbToY (pk);
            if (! started) { p.startNewSubPath (x, y); started = true; }
            else             p.lineTo (x, y);
        }
        return p;
    };

    // PRE spectrum — ghosted at 40%, 1px
    if (m_res.preFrames > 0)
    {
        g.setColour (PnsTheme::kColorPre.withAlpha (0.40f));
        g.strokePath (buildPath (m_res.specPreDb), juce::PathStrokeType (1.0f));
    }

    // POST spectrum — teal with glow
    if (m_res.frames > 0)
        PnsTheme::drawGlowLine (g, buildPath (m_res.specPostDb), PnsTheme::kColorPost, 1.5f);

    // Noise floor (Post) — dashed, labelled at the right
    if (m_res.frames > 0)
    {
        const float fy = dbToY ((float) m_res.post.floorDb);
        g.setColour (PnsTheme::kTextSecondary.withAlpha (0.6f));
        const float dash[] = { 4.0f, 4.0f };
        g.drawDashedLine ({ px, fy, px + pw, fy }, dash, 2, 1.0f);
        g.setFont (PnsTheme::fontLabel());
        g.drawText ("floor " + juce::String (juce::roundToInt (m_res.post.floorDb)) + " dB",
                    juce::roundToInt (px + pw) - 90, juce::roundToInt (fy) - 13, 86, 12,
                    juce::Justification::centredRight);
    }

    // Harmonic peak dots on POST (H2-H8): cyan→pink gradient with glow + hover tooltip
    const juce::Point<float> mousePos = getMouseXYRelative().toFloat();
    m_hoveredHarmonic = -1;
    for (int h = 1; h < kNumH; ++h)   // H2-H8
    {
        const float freq  = fund * (float) (h + 1);
        if (freq < xMin || freq > xMax || m_res.post.amp[h] <= 0.0) continue;
        const float x     = freqToX (freq);
        const float db    = ampToDb (m_res.post.amp[h]);
        const float y     = dbToY (db);
        const float t     = (float) (h - 1) / (float) (kNumH - 2);  // 0=H2, 1=H8
        const juce::Colour col = PnsTheme::kColorHarmLow.interpolatedWith (PnsTheme::kColorHarmHigh, t);

        // Glow halo
        g.setColour (col.withAlpha (0.22f));
        g.fillEllipse (x - 7.0f, y - 7.0f, 14.0f, 14.0f);
        g.setColour (col.withAlpha (0.45f));
        g.fillEllipse (x - 5.0f, y - 5.0f, 10.0f, 10.0f);
        // Core dot
        g.setColour (col);
        g.fillEllipse (x - 3.5f, y - 3.5f, 7.0f, 7.0f);

        // Hover detection
        if (mousePos.getDistanceFrom ({ x, y }) < 10.0f)
            m_hoveredHarmonic = h;
    }

    // Tooltip for hovered harmonic
    if (m_hoveredHarmonic >= 1)
    {
        const float freq = fund * (float) (m_hoveredHarmonic + 1);
        const float db   = ampToDb (m_res.post.amp[m_hoveredHarmonic]);
        const juce::String tip = "H" + juce::String (m_hoveredHarmonic + 1)
                               + ": " + juce::String (db, 1) + " dB";
        const float tx = freqToX (freq);
        const float ty = dbToY (db) - 18.0f;
        g.setColour (PnsTheme::kBgWidget);
        g.fillRoundedRectangle (tx - 2.0f, ty - 2.0f, 76.0f, 15.0f, 3.0f);
        g.setColour (PnsTheme::kBorderSubtle);
        g.drawRoundedRectangle (tx - 2.0f, ty - 2.0f, 76.0f, 15.0f, 3.0f, 1.0f);
        g.setFont (PnsTheme::fontLabel());
        g.setColour (PnsTheme::kTextPrimary);
        g.drawText (tip, (int) tx - 2, (int) ty - 2, 76, 15, juce::Justification::centred);
    }

    g.setColour (PnsTheme::kBorderSubtle);
    g.drawRect (px, py, pw, ph, 1.0f);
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
             m_atFloor[b] ? juce::String ("at floor") : juce::String() };
}

// THD as a percentage while it is readable that way, in dB once it is tiny.
static juce::String fmtThd (double pct, bool valid)
{
    if (! valid) return "---";
    if (pct >= 0.001) return juce::String (pct, pct < 0.1 ? 4 : 2) + " %";
    return juce::String (juce::roundToInt (20.0 * std::log10 (juce::jmax (pct / 100.0, 1.0e-15)))) + " dB";
}

void HarmonicsView::drawReadouts (juce::Graphics& g, juce::Rectangle<float> area)
{
    // A harmonic not 10 dB clear of the floor reads "<fl"; one past Nyquist "n/a".
    auto harmDbStr = [] (const pns::analysis::Harmonics& h, int k, int frames) -> juce::String {
        if (frames == 0)      return "---";
        if (! h.inBand[k])    return "n/a";
        if (h.amp[k] <= 0.0)  return "<fl";
        return juce::String (juce::roundToInt (20.0 * std::log10 (h.amp[k])));
    };

    const int lx = (int) area.getX() + PnsTheme::kPaddingSmall;
    const int rx = (int) area.getRight() - PnsTheme::kPaddingMid;
    int y = (int) area.getY() + PnsTheme::kPaddingLarge + 16;
    constexpr int rowH = 15;

    // Frosted panel — covers all readout content (THD, THD+N, harmonics, floor rows)
    {
        PnsTheme::drawFrostedPanel (g, juce::Rectangle<float> (
            (float) lx, (float) (y - PnsTheme::kPaddingSmall),
            (float) (rx - lx), (float) kPanelH));
    }

    // ── THD section ───────────────────────────────────────────────────────
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary);
    g.drawText ("DISTORTION (THD)", lx, y, rx - lx, 11, juce::Justification::centredLeft);
    y += 14;

    g.drawText ("Pre",  lx, y, 30, 12, juce::Justification::centredLeft);
    g.setFont (PnsTheme::fontReadout());
    g.setColour (PnsTheme::kTextPrimary);
    g.drawText (fmtThd (m_res.pre.thdPct, m_res.preFrames > 0), lx + 28, y - 1, rx - lx - 28, 14,
                juce::Justification::centredRight);
    y += rowH;

    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary);
    g.drawText ("Post", lx, y, 30, 12, juce::Justification::centredLeft);
    g.setFont (PnsTheme::fontReadout());
    g.setColour (PnsTheme::kColorPost);
    g.drawText (fmtThd (m_res.post.thdPct, m_res.frames > 0), lx + 28, y - 1, rx - lx - 28, 14,
                juce::Justification::centredRight);
    y += rowH + 4;

    // ── THD+N: Pre's reading is the floor (the tone and the measurement with
    // nothing in between); Post within 6 dB of it is marked (backlog #64).
    g.setColour (PnsTheme::kBorderSubtle);
    g.drawHorizontalLine (y, (float) lx, (float) rx);
    y += 6;
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary);
    g.drawText ("THD+N  (Pre is the floor)", lx, y, rx - lx, 11, juce::Justification::centredLeft);
    y += 14;
    const auto lab = thdnLabel();
    g.drawText ("Pre", lx, y, 30, 12, juce::Justification::centredLeft);
    g.setFont (PnsTheme::fontReadout());
    g.setColour (PnsTheme::kTextPrimary);
    g.drawText (lab.pre, lx + 28, y - 1, rx - lx - 28, 14, juce::Justification::centredRight);
    y += rowH;
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary);
    g.drawText ("Post", lx, y, 30, 12, juce::Justification::centredLeft);
    if (lab.mark.isNotEmpty())
    {
        g.setColour (PnsTheme::kTextSecondary.withAlpha (0.8f));
        g.drawText (lab.mark, lx + 30, y, 50, 12, juce::Justification::centredLeft);
    }
    g.setFont (PnsTheme::fontReadout());
    g.setColour (lab.mark.isNotEmpty() ? PnsTheme::kTextSecondary : PnsTheme::kColorPost);
    g.drawText (lab.post, lx + 80, y - 1, rx - lx - 80, 14, juce::Justification::centredRight);
    y += rowH + 4;

    // Divider
    g.setColour (PnsTheme::kBorderSubtle);
    g.drawHorizontalLine (y, (float) lx, (float) rx);
    y += 6;

    // ── HARMONICS (dBFS) ──────────────────────────────────────────────────
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary);
    g.drawText ("EACH HARMONIC (dBFS)", lx, y, rx - lx, 11, juce::Justification::centredLeft);
    y += 14;

    auto row = [&] (const juce::String& label, const juce::String& pre, const juce::String& post)
    {
        g.setFont (PnsTheme::fontLabel());
        g.setColour (PnsTheme::kTextSecondary);
        g.drawText (label, lx, y, 34, 12, juce::Justification::centredLeft);
        g.setColour (PnsTheme::kColorPreAvg);
        g.drawText (pre,  lx + 36, y, 34, 12, juce::Justification::centredLeft);
        g.setColour (PnsTheme::kTextSecondary);
        g.drawText ("/",  lx + 70, y, 8, 12, juce::Justification::centred);
        g.setColour (PnsTheme::kColorPost);
        g.drawText (post, lx + 80, y, 34, 12, juce::Justification::centredLeft);
        y += rowH;
    };

    for (int h = 1; h < kNumH; ++h)   // H2-H8
        row ("H" + juce::String (h + 1) + ":",
             harmDbStr (m_res.pre, h, m_res.preFrames), harmDbStr (m_res.post, h, m_res.frames));

    // Divider
    y += 2;
    g.setColour (PnsTheme::kBorderSubtle);
    g.drawHorizontalLine (y, (float) lx, (float) rx);
    y += 6;

    // ── Noise floor: the deepest level the harmonics above can be read to ──
    auto floorStr = [] (double db, int frames) {
        return frames > 0 ? juce::String (juce::roundToInt (db)) : juce::String ("---");
    };
    row ("Floor:", floorStr (m_res.pre.floorDb, m_res.preFrames), floorStr (m_res.post.floorDb, m_res.frames));
}

PnsTheme::Summary HarmonicsView::summary() const
{
    if (! m_toneActive && ! m_harmonicsPaused)
        return { "Turn on Test Tone  -  Pre plays a pure tone through your plugin." };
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
