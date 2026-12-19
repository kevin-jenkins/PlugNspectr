#include "DynamicsView.h"
#include "ChannelSilentText.h"
#include "Post/Names.h"

#include <algorithm>
#include <cmath>
#include <set>

//==============================================================================
// DynamicsView
//==============================================================================
DynamicsView::DynamicsView (PostProcessor& p, Clock clock)
    : m_clock (std::move (clock)), m_proc (p)
{
    m_options.onEdited = [this] { if (onEdited) onEdited(); };
    m_options.addRow ("History", "How many seconds of audio the graphs show.",
                      { "6 s", "12 s" }, m_zoomSeconds == 6 ? 0 : 1,
                      [this] (int i) { m_zoomSeconds = (i == 0 ? 6 : 12); repaint(); });
    m_options.setResetAction ("Clears every reading and the history.", [this] { reset(); });
    addAndMakeVisible (m_options);

    setMouseCursor (juce::MouseCursor::NormalCursor);
}

void DynamicsView::resized()
{
    m_options.place (getWidth() - ViewTheme::kPaddingMid, ViewTheme::kPaddingSmall);
}

// This tick's capture: into the history, the waveform's columns and zoom
// when the tab shows, and the cut readings when it carried audio.
void DynamicsView::update (const CaptureChunk& cap)
{
    if (cap.n > 0)
        m_history.push (cap.pre.getReadPointer (0), cap.post.getReadPointer (0), cap.n, cap.elapsed);
    // The column scan is up to 576k samples a frame, waste on the other
    // tabs: the zoom's calibration begins when the tab is opened.
    if (isVisible()) scanWaveform (cap.n);
    // A tick that drained nothing is not a tick with no cut (GrStats.h).
    if (cap.n > 0) measureCut (cap);
}

void DynamicsView::scanWaveform (int samples)
{
    const double sr = m_proc.getSampleRate();
    const int displaySamples = (sr > 0.0)
        ? juce::jmin ((int) (sr * (double) m_zoomSeconds), scope::WaveHistory::kLen)
        : scope::WaveHistory::kLen;
    const float peak = m_history.envelope (displaySamples, m_lagSamples, m_env);
    m_scale.follow (peak, samples, sr);
}

// Gain reduction over this tick's stretch (CutWindow.h), Pre read back
// by the measured lag so both hold the same audio. The mean feeds the
// averages; the deepest window feeds "cut now", the lane and the peak hold,
// so a brief grab isn't missed. A stretch that reaches invalid output holds
// every reading where it was, the lane and its clock included.
void DynamicsView::measureCut (const CaptureChunk& cap)
{
    const double sr = m_proc.getSampleRate();
    const int W   = scope::cut::windowSamples (sr);
    const int len = scope::cut::measureLength (cap.n, W, m_lagSamples, scope::WaveHistory::kLen);
    scope::analysis::GainReduction measured;
    if (m_history.alignedCopy (len, m_lagSamples, m_alignPre, m_alignPost))
        measured = scope::analysis::gainReduction (m_alignPre.data(), m_alignPost.data(), len, W);

    const auto rms = m_proc.getRms();
    m_preConnected = rms.preValid;
    if (scope::cut::reachesInvalid (m_proc.captureInvalidEnd(), cap.endPos, len, m_lagSamples))
        return;

    scope::GrStats::Tick t;
    t.samples    = cap.n;
    t.sampleRate = sr;
    t.preValid   = rms.preValid;
    t.audible    = measured.audible && m_lagSettled;
    t.meanDb     = measured.meanDb;
    t.deepestDb  = t.audible ? measured.minDb : 0.0f;
    t.preDb      = rms.preDb;
    t.postDb     = rms.postDb;
    m_grStats.add (t, m_clock());
}

void DynamicsView::mouseDoubleClick (const juce::MouseEvent& e)
{
    // Double-clicking the readout chips is a shortcut for Start over.
    if (m_chipBounds.contains (e.getPosition()))
        reset();
}

// Clear just the cut readings: the auto-restart's, when the plugin's
// behaviour changes for good. The waveform history stays: it's still true.
void DynamicsView::resetReadings()
{
    m_grStats.resetReadings();
}

// Clear every accumulated reading and history so measurement starts over after a
// tweak to the plugin chain. The auto-zoom is intentionally left untouched — it
// already tracks the signal, and resetting it would just re-calibrate/flicker.
void DynamicsView::reset()
{
    m_history.clear();
    m_env.clear();
    m_grStats.reset();
    m_grFlashEnd = m_clock() + 200.0;   // a brief flash for feedback
    repaint();
}

void DynamicsView::mouseMove (const juce::MouseEvent& e)
{
    const bool over = m_chipBounds.contains (e.getPosition());
    if (over != m_mouseOverReadout)
    {
        m_mouseOverReadout = over;
        repaint();
    }
}

void DynamicsView::mouseExit (const juce::MouseEvent&)
{
    if (m_mouseOverReadout)
    {
        m_mouseOverReadout = false;
        repaint();
    }
}

// The waveform's top and bottom edges in dBFS, from the scale.
juce::String DynamicsView::edgeLabel() const
{
    const float edgeDb = 20.0f * std::log10 (juce::jmax (1.0f / m_scale.scale(), 1.0e-6f));
    return juce::String (juce::roundToInt (edgeDb)) + " dB";
}

//──────────────────────────────────────────────────────────────────────────────
// Where the waveform card's plot sits, and how an amplitude maps to y.
struct DynamicsView::WaveArea
{
    float left, marginL;     // the card's left edge, and the label column's width
    float px, py, pw, ph;    // the plot
    float midY, scale;       // the zero line; the smoothed auto-zoom, computed in update()
    float y (float a) const { return midY - juce::jlimit (-1.0f, 1.0f, a * scale) * ph * 0.5f; }
};

void DynamicsView::drawWaveform (juce::Graphics& g, juce::Rectangle<float> area)
{
    constexpr float kML = 42.0f, kMR = 12.0f, kMT = 20.0f, kMB = 18.0f;

    const float px = area.getX() + kML,  py = area.getY() + kMT;
    const float pw = area.getWidth()  - kML - kMR;
    const float ph = area.getHeight() - kMT - kMB;
    if (pw <= 0 || ph <= 0) return;

    const float midY = py + ph * 0.5f;

    const WaveArea wa { area.getX(), kML, px, py, pw, ph, midY, m_scale.scale() };

    scope::plot::PlotGeometry geo;
    geo.marginL = kML; geo.marginR = kMR; geo.marginT = kMT; geo.marginB = kMB;
    const scope::plot::Plot plot (m_style, geo, area, scope::plot::Axis::linear (0.0, 1.0),
                                scope::plot::Axis::linear (-1.0, 1.0));

    // ── Title ─────────────────────────────────────────────────────────────
    plot.drawTitle (g, area.withHeight (16.0f), "LEVEL OVER TIME", "pre vs post waveform");

    // ── Background ────────────────────────────────────────────────────────
    plot.drawWell (g);

    drawLevelGuides  (g, plot, wa);
    drawEnvelope     (g, plot, wa);
    drawReadoutChips (g, wa);
}

// The clip lines, the center line and the edges' level labels.
void DynamicsView::drawLevelGuides (juce::Graphics& g, const scope::plot::Plot& plot, const WaveArea& wa) const
{
    const float px = wa.px, py = wa.py, pw = wa.pw, ph = wa.ph, midY = wa.midY;
    auto ampToY = [&] (float a) -> float { return wa.y (a); };

    // ── Clip lines ── only meaningful when not auto-zoomed (edges = ±1.0) ──
    {
        juce::Graphics::ScopedSaveState inWell (g);
        plot.clipToWell (g);
        if (wa.scale < 1.05f)
        {
            g.setColour (m_style.ceiling);
            g.drawHorizontalLine (plot.lineRow (ampToY ( 1.0f)), px, px + pw);
            g.drawHorizontalLine (plot.lineRow (ampToY (-1.0f)), px, px + pw);
        }

        // ── Center line ───────────────────────────────────────────────────
        g.setColour (m_style.zeroLine);
        g.drawHorizontalLine (juce::roundToInt (midY), px, px + pw);
    }

    // ── Y axis labels ─────────────────────────────────────────────────────
    // The top/bottom edges represent amplitude 1/scale — show it in dBFS so the
    // current auto-zoom level is legible (0 dB when not zoomed).
    const juce::String edgeLbl = edgeLabel();
    g.setFont (m_style.tickFont);
    g.setColour (m_style.tickLabel);
    g.drawText (edgeLbl, juce::roundToInt (wa.left), juce::roundToInt (py) - 6,
                juce::roundToInt (wa.marginL) - 4, 12, juce::Justification::centredRight);
    g.drawText ("0",  juce::roundToInt (wa.left), juce::roundToInt (midY) - 6,
                juce::roundToInt (wa.marginL) - 4, 12, juce::Justification::centredRight);
    g.drawText (edgeLbl, juce::roundToInt (wa.left), juce::roundToInt (py + ph) - 6,
                juce::roundToInt (wa.marginL) - 4, 12, juce::Justification::centredRight);
}

// The envelope's columns across the plot. Sub-column scroll: shifted left
// by how far the newest bin has filled, so the waveform glides
// continuously instead of jumping per column.
struct DynamicsView::Columns
{
    float px, pw, colW, scrollFrac;
    float cx   (int col) const { return px + ((float) col + 1.5f - scrollFrac) * colW; }   // a column's centre
    float left (int col) const { return px + ((float) col + 1.0f - scrollFrac) * colW; }
};

// The per-column amplitude envelope, mapped through the locked scale.
DynamicsView::EnvelopeYs DynamicsView::envelopeYs (const WaveArea& wa) const
{
    EnvelopeYs ys;
    for (int col = 0; col < kWaveCols; ++col)
    {
        ys.preTop [col] = wa.y (m_env.preTop [col]);
        ys.preBot [col] = wa.y (m_env.preBot [col]);
        ys.postTop[col] = wa.y (m_env.postTop[col]);
        ys.postBot[col] = wa.y (m_env.postBot[col]);
    }
    return ys;
}

// Top-edge-only open path for glow stroke
juce::Path DynamicsView::topEdgePath (const Columns& c, const ColumnYs& topY)
{
    juce::Path p;
    p.startNewSubPath (c.px, topY[0]);
    p.lineTo (c.cx (0), topY[0]);
    for (int i = 1; i < kWaveCols; ++i)
    {
        const float mx = (c.cx (i - 1) + c.cx (i)) * 0.5f;
        const float my = (topY[i - 1] + topY[i]) * 0.5f;
        p.quadraticTo (c.cx (i - 1), topY[i - 1], mx, my);
    }
    p.lineTo (c.cx (kWaveCols - 1), topY[kWaveCols - 1]);
    p.lineTo (c.px + c.pw, topY[kWaveCols - 1]);
    return p;
}

// The same top edge, then back along the bottom, closed.
juce::Path DynamicsView::closedPath (const Columns& c, const ColumnYs& topY, const ColumnYs& botY)
{
    juce::Path p = topEdgePath (c, topY);
    p.lineTo (c.px + c.pw, botY[kWaveCols - 1]);
    p.lineTo (c.cx (kWaveCols - 1), botY[kWaveCols - 1]);
    for (int i = kWaveCols - 2; i >= 0; --i)
    {
        const float mx = (c.cx (i) + c.cx (i + 1)) * 0.5f;
        const float my = (botY[i] + botY[i + 1]) * 0.5f;
        p.quadraticTo (c.cx (i + 1), botY[i + 1], mx, my);
    }
    p.lineTo (c.cx (0), botY[0]);
    p.lineTo (c.px, botY[0]);
    p.closeSubPath();
    return p;
}

// The waveform: the per-column envelope built in update(), Pre ghosted
// behind Post, and the compression between them.
void DynamicsView::drawEnvelope (juce::Graphics& g, const scope::plot::Plot& plot, const WaveArea& wa) const
{
    if (m_env.colsValid <= 0) return;
    const Columns cols { wa.px, wa.pw, wa.pw / (float) kWaveCols, m_env.scrollFrac };
    const auto ys = envelopeYs (wa);

    // Clip to the plot so the partial (sub-column-shifted) edges don't
    // spill past the right border.
    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (juce::Rectangle<float> (wa.px, wa.py, wa.pw, wa.ph).toNearestInt());
    plot.clipToWell (g);

    // PRE: lavender at 35% opacity — ghosted behind POST
    g.setColour (m_style.pre.withAlpha ((uint8_t) 0x59));
    g.fillPath (closedPath (cols, ys.preTop, ys.preBot));

    // POST: teal at 85% opacity + glow outline on top edge
    g.setColour (m_style.post.withAlpha ((uint8_t) 0xD9));
    g.fillPath (closedPath (cols, ys.postTop, ys.postBot));
    plot.strokeLine (g, topEdgePath (cols, ys.postTop), m_style.post, 1.5f, m_style.glow);

    drawCompressionFill (g, cols, ys);
}

// Compression difference fill: subtle teal at 15% — aligned to the
// same sub-column scroll offset as the paths.
void DynamicsView::drawCompressionFill (juce::Graphics& g, const Columns& c, const EnvelopeYs& ys) const
{
    g.setColour (m_style.post.withAlpha ((uint8_t) 0x26));
    for (int col = 0; col < kWaveCols; ++col)
    {
        const float x = c.left (col);
        if (ys.postTop[col] > ys.preTop[col])
            g.fillRect (x, ys.preTop[col], c.colW, ys.postTop[col] - ys.preTop[col]);
        if (ys.preBot[col] > ys.postBot[col])
            g.fillRect (x, ys.postBot[col], c.colW, ys.preBot[col] - ys.postBot[col]);
    }
}

// The readout chips along the bottom of the card. The average cut is the
// headline number above the view, so the chips carry what it doesn't: the
// cut right now, and the loudness in and out.
std::array<DynamicsView::Chip, 4> DynamicsView::readoutChips() const
{
    auto dbStr = [] (float v) -> juce::String
    {
        return scope::GrStats::noLevel (v) ? juce::String ("---") : juce::String (v, 1) + " dB";
    };
    const auto& r = m_grStats.readings();
    const float delta = r.postDb - r.preDb;
    juce::String deltaStr = scope::GrStats::noLevel (r.preDb) ? juce::String ("---")
                          : ViewTheme::fmtDb (delta);
    return {{
        { "Cut now",  r.cutNow <= -0.1f ? juce::String (-r.cutNow, 1) + " dB" : juce::String ("0.0 dB"),
          m_style.gainChange },
        { "Loudness in",  dbStr (r.preDb),  m_style.panelText },
        { "Loudness out", dbStr (r.postDb), m_style.panelText },
        { "Change",   deltaStr, std::abs (delta) > 0.1f ? m_style.post : m_style.legendText },
    }};
}

void DynamicsView::drawChip (juce::Graphics& g, juce::Rectangle<float> r, const Chip& c, bool flashing) const
{
    g.setColour (m_style.chip);
    g.fillRoundedRectangle (r, m_style.chipRadius);
    g.setColour (m_style.chipBorder);
    g.drawRoundedRectangle (r.reduced (0.5f), m_style.chipRadius, 1.0f);
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawText (c.label, r.reduced (10.0f, 6.0f).withHeight (13.0f), juce::Justification::centredLeft);
    g.setFont (m_style.valueFont);
    g.setColour (flashing ? m_style.highlight : c.col);
    g.drawText (c.value, r.reduced (10.0f, 6.0f).withTrimmedTop (14.0f), juce::Justification::centredLeft);
}

void DynamicsView::drawReadoutChips (juce::Graphics& g, const WaveArea& wa)
{
    const bool flashing = (m_clock() < m_grFlashEnd);
    constexpr float chipW = 116.0f, chipH = 44.0f, chipGap = 8.0f;
    const float left = wa.px + 10.0f;
    float cx = left;
    const float cy = wa.py + wa.ph - chipH - 10.0f;
    for (const auto& c : readoutChips())
    {
        drawChip (g, { cx, cy, chipW, chipH }, c, flashing);
        cx += chipW + chipGap;
    }
    m_chipBounds = juce::Rectangle<float> (left, cy, cx - chipGap - left, chipH).toNearestInt();
    drawReadoutNote (g, { cx + 4.0f, cy, 0.0f, chipH });
}

// Beside the chips: that the readings restarted, or (hovered) how to.
void DynamicsView::drawReadoutNote (juce::Graphics& g, juce::Rectangle<float> at) const
{
    if (m_clock() < m_grStats.restartNoteEnd())
    {
        g.setFont (m_style.legendFont);
        g.setColour (m_style.post);
        g.drawText ("Readings restarted - the plugin's behavior changed",
                    juce::roundToInt (at.getX()), juce::roundToInt (at.getY()), 320,
                    juce::roundToInt (at.getHeight()), juce::Justification::centredLeft);
    }
    else if (m_mouseOverReadout)
    {
        g.setFont (m_style.legendFont);
        g.setColour (m_style.tickLabel);
        g.drawText ("Double-click to start over", juce::roundToInt (at.getX()), juce::roundToInt (at.getY()),
                    160, juce::roundToInt (at.getHeight()), juce::Justification::centredLeft);
    }
}

//──────────────────────────────────────────────────────────────────────────────
// The gain-reduction lane: its plot, and the cut mapped down from 0 dB.
struct DynamicsView::GrArea
{
    float px, py, pw, ph;
    float minGr;   // the lane's floor, dB (negative)
    float y (float gr) const { return py + ph * (-juce::jlimit (minGr, 0.0f, gr)) / (-minGr); }
};

// Scale to the deepest cut in view (history + peak hold) with headroom, on
// round steps so the axis doesn't twitch: 1.4 dB of cut fills a 3 dB lane
// instead of being a sliver at the top of a fixed 24 dB one.
float DynamicsView::grFloorDb() const
{
    float deepest = -m_grStats.readings().peakHold;
    for (float v : m_grStats.readings().lane) deepest = juce::jmax (deepest, -v);
    return deepest * 1.2f <= 3.0f ? -3.0f : deepest * 1.2f <= 6.0f ? -6.0f
         : deepest * 1.2f <= 12.0f ? -12.0f : -24.0f;
}

void DynamicsView::drawGrMeter (juce::Graphics& g, juce::Rectangle<float> area)
{
    constexpr float kML = 42.0f, kMR = 12.0f, kMT = 20.0f, kMB = 20.0f;
    const float kMinGr = grFloorDb();
    constexpr float kMaxGr = 0.0f;
    const GrArea ga { area.getX() + kML, area.getY() + kMT, area.getWidth() - kML - kMR, area.getHeight() - kMT - kMB, kMinGr };
    if (ga.pw <= 0 || ga.ph <= 0) return;

    scope::plot::PlotGeometry geo;
    geo.marginL = kML; geo.marginR = kMR; geo.marginT = kMT; geo.marginB = kMB;
    const scope::plot::Plot plot (m_style, geo, area, scope::plot::Axis::linear (-3.0, 0.0),
                                scope::plot::Axis::linear (kMinGr, kMaxGr));

    plot.drawTitle (g, area.withHeight (16.0f), "HOW MUCH IT TURNS DOWN", "gain reduction, dB");
    plot.drawWell (g);
    drawGrGrid (g, plot, ga, area.getX(), kML);

    juce::Graphics::ScopedSaveState inWell (g);
    plot.clipToWell (g);
    drawGrHistory (g, plot, ga);
    if (! m_preConnected) drawNoPreOverlay (g, ga);
}

// The cut's grid (whole-dB steps: 1, 2, 3 or 6 dB) and labels, and the
// time axis's ends.
void DynamicsView::drawGrGrid (juce::Graphics& g, const scope::plot::Plot& plot, const GrArea& ga,
                               float left, float marginL) const
{
    const float px = ga.px, py = ga.py, pw = ga.pw, ph = ga.ph;
    g.setFont (m_style.tickFont);
    const int divs = ga.minGr >= -6.0f ? 3 : 4;
    for (int i = 0; i <= divs; ++i)
    {
        const float gr = ga.minGr * (float) i / (float) divs;
        const float gy = ga.y (gr);
        {
            juce::Graphics::ScopedSaveState inWell (g);
            plot.clipToWell (g);
            g.setColour (gr == 0.0f ? m_style.zeroLine : m_style.grid);
            g.drawHorizontalLine (plot.lineRow (gy), px, px + pw);
        }

        const juce::String lbl (juce::roundToInt (gr));
        g.setColour (m_style.tickLabel);
        g.drawText (lbl, juce::roundToInt (left),
                    juce::roundToInt (gy) - 6,
                    juce::roundToInt (marginL) - 4, 12, juce::Justification::centredRight);
    }

    g.setColour (m_style.tickLabel);
    g.drawText ("-3s", juce::roundToInt (px), juce::roundToInt (py + ph) + 2,
                28, 12, juce::Justification::centredLeft);
    g.drawText ("0",   juce::roundToInt (px + pw) - 14, juce::roundToInt (py + ph) + 2,
                28, 12, juce::Justification::centredRight);
}

// The last three seconds of cut, filled (a vertical gradient, 30% at the
// top to 10% at the bottom) under a glowing outline. The caller clips to the well.
void DynamicsView::drawGrHistory (juce::Graphics& g, const scope::plot::Plot& plot, const GrArea& ga) const
{
    const float px = ga.px, py = ga.py, pw = ga.pw, ph = ga.ph;
    const auto& r = m_grStats.readings();
    auto laneX = [&] (int i) { return px + pw * (float) i / (float) (kGrLen - 1); };
    auto laneY = [&] (int i) { return ga.y (r.lane[(r.lanePos + i) % kGrLen]); };

    const float zeroY = ga.y (0.0f);
    juce::Path fillPath;
    fillPath.startNewSubPath (px, zeroY);
    for (int i = 0; i < kGrLen; ++i)
        fillPath.lineTo (laneX (i), laneY (i));
    fillPath.lineTo (px + pw, zeroY);
    fillPath.closeSubPath();
    {
        juce::ColourGradient grad (m_style.gainChange.withAlpha (0.30f), px, py,
                                   m_style.gainChange.withAlpha (0.10f), px, py + ph,
                                   false);
        g.setGradientFill (grad);
        g.fillPath (fillPath);
    }

    juce::Path curvePath;
    for (int i = 0; i < kGrLen; ++i)
    {
        if (i == 0) curvePath.startNewSubPath (laneX (i), laneY (i));
        else        curvePath.lineTo (laneX (i), laneY (i));
    }
    plot.strokeLine (g, curvePath, m_style.gainChange, 1.5f, m_style.glow);
}

// "No Pre signal" over the lane.
void DynamicsView::drawNoPreOverlay (juce::Graphics& g, const GrArea& ga) const
{
    const float px = ga.px, py = ga.py, pw = ga.pw, ph = ga.ph;
    g.setColour (m_style.scrim.withMultipliedAlpha (0xaa / 255.0f));
    g.fillRect (px, py, pw, ph);
    g.setFont (m_style.messageFont);
    g.setColour (m_style.legendText);
    g.drawText (juce::String::fromUTF8 (Names::kNoPreSignal),
                juce::roundToInt (px), juce::roundToInt (py + ph * 0.5f - 8),
                juce::roundToInt (pw), 16, juce::Justification::centred);
}

//──────────────────────────────────────────────────────────────────────────────
void DynamicsView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);

    const float H      = (float) getHeight();
    const float W      = (float) getWidth();
    const float splitY = H * 0.55f;
    const float gap    = 6.0f;

    drawWaveform (g, { 0.0f, 0.0f, W, splitY });
    drawGrMeter  (g, { 0.0f, splitY + gap, W, H - splitY - gap });
}

ViewTheme::Summary DynamicsView::summary() const
{
    if (m_proc.isChannelSilent())   // Side of a mono track, say
        return { scope::channelSilentText (m_proc.getChannelMode()) };
    if (scope::GrStats::noLevel (m_grStats.readings().preDb))
        return { "Play some audio  -  this shows how much the plugin turns the level down." };

    juce::String s;
    // GR is measured as "how much quieter Post is than Pre", so a compressor
    // with matching make-up gain looks like no cut. Say what was measured.
    if (m_grStats.readings().average > -0.5f && m_grStats.readings().peakHold > -1.0f)
        s = "No drop in level measured  -  make-up gain can hide compression; the Compression test shows it";
    else
        s = "Turning down about " + juce::String (-m_grStats.readings().average, 1) + " dB on average, up to "
          + juce::String (-m_grStats.readings().peakHold, 1) + " dB on peaks";

    const float delta = m_grStats.readings().postDb - m_grStats.readings().preDb;
    if (std::abs (delta) >= 0.5f)
        s << "  -  output is " << juce::String (std::abs (delta), 1) << " dB "
          << (delta > 0.0f ? "louder" : "quieter");
    return { s, false, "Average cut", juce::String (juce::jmax (0.0f, -m_grStats.readings().average), 1), "dB" };
}

//==============================================================================
scope::exporting::Table DynamicsView::exportTable() const
{
    scope::exporting::Table t;
    t.settings = { { "Window (s)", juce::String (m_zoomSeconds) },
                   { "Sample rate (Hz)", juce::String (m_proc.getSampleRate(), 0) } };
    t.xName = "Time (s, 0 = now)";
    if (m_env.colsValid <= 0) return t;   // nothing heard yet
    {
        // Each column where it's drawn; one still scrolling in, past now, isn't shown yet.
        std::vector<double> xs;
        std::vector<int> cols;
        for (int c = kWaveCols - m_env.colsValid; c < kWaveCols; ++c)
        {
            const double s = ((c + 1.5 - m_env.scrollFrac) / kWaveCols - 1.0) * m_zoomSeconds;
            if (s <= 0.0) { xs.push_back (s); cols.push_back (c); }
        }
        auto lane = [&] (const juce::String& name, const std::array<float, kWaveCols>& a)
        {
            std::vector<double> v;
            for (int c : cols) v.push_back (a[(size_t) c]);
            t.addOn (name, xs, v);
        };
        lane ("Pre peak up (FS)",    m_env.preTop);
        lane ("Pre peak down (FS)",  m_env.preBot);
        lane ("Post peak up (FS)",   m_env.postTop);
        lane ("Post peak down (FS)", m_env.postBot);
    }
    std::vector<double> gx, gv;
    for (int i = 0; i < kGrLen; ++i)
    {
        gx.push_back (-3.0 + 3.0 * i / (kGrLen - 1));
        gv.push_back (m_grStats.readings().lane[(size_t) ((m_grStats.readings().lanePos + i) % kGrLen)]);
    }
    t.addOn ("Turned down (dB)", gx, gv);
    return t;
}
