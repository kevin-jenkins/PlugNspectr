#include "DynamicsView.h"
#include "ChannelSilentText.h"
#include "../PnsNames.h"

#include <algorithm>
#include <cmath>
#include <set>

//==============================================================================
// DynamicsView
//==============================================================================
DynamicsView::DynamicsView (PlugNspectrPostProcessor& p, Clock clock)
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
    m_options.place (getWidth() - PnsTheme::kPaddingMid, PnsTheme::kPaddingSmall);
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
    // A tick that drained nothing is not a tick with no cut (PnsGrStats.h).
    if (cap.n > 0) measureCut (cap);
}

void DynamicsView::scanWaveform (int samples)
{
    const double sr = m_proc.getSampleRate();
    const int displaySamples = (sr > 0.0)
        ? juce::jmin ((int) (sr * (double) m_zoomSeconds), pns::WaveHistory::kLen)
        : pns::WaveHistory::kLen;
    const float peak = m_history.envelope (displaySamples, m_lagSamples, m_env);
    m_scale.follow (peak, samples, sr);
}

// Gain reduction over everything drained this tick (at least one ~30 ms
// window), Pre read back by the measured lag so both hold the same audio.
// The mean feeds the averages; the deepest window feeds "cut now", the lane
// and the peak hold, so a brief grab isn't missed.
void DynamicsView::measureCut (const CaptureChunk& cap)
{
    const double sr = m_proc.getSampleRate();
    const int W   = juce::jmax (64, juce::roundToInt (juce::jmax (1.0, sr) * 0.03));
    const int len = juce::jmin (juce::jmax (cap.n, W), pns::WaveHistory::kLen - m_lagSamples - 1);
    pns::analysis::GainReduction measured;
    if (m_history.alignedCopy (len, m_lagSamples, m_alignPre, m_alignPost))
        measured = pns::analysis::gainReduction (m_alignPre.data(), m_alignPost.data(), len, W);

    const auto rms = m_proc.getRms();
    m_preConnected = rms.preValid;

    // Samples the plugin put out as NaN, Inf or a runaway level are held
    // as silence, which would read as a full cut: while the window
    // reaches any (Pre read back by the lag too), every reading holds
    // where it was, the lane and its clock included (#138). By position
    // in the ring, not by the warning, so a late drain is caught too.
    const uint64_t reach = (uint64_t) len + (uint64_t) m_lagSamples;
    if (m_proc.captureInvalidEnd() > (cap.endPos > reach ? cap.endPos - reach : 0))
        return;

    pns::GrStats::Tick t;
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
void DynamicsView::drawWaveform (juce::Graphics& g, juce::Rectangle<float> area)
{
    constexpr float kML = 42.0f, kMR = 12.0f, kMT = 20.0f, kMB = 18.0f;

    const float px = area.getX() + kML,  py = area.getY() + kMT;
    const float pw = area.getWidth()  - kML - kMR;
    const float ph = area.getHeight() - kMT - kMB;
    if (pw <= 0 || ph <= 0) return;

    const float midY = py + ph * 0.5f;

    const float scale = m_scale.scale();   // smoothed auto-zoom, computed in update()
    auto ampToY = [&] (float a) -> float {
        return midY - juce::jlimit (-1.0f, 1.0f, a * scale) * ph * 0.5f;
    };

    pns::plot::PlotGeometry geo;
    geo.marginL = kML; geo.marginR = kMR; geo.marginT = kMT; geo.marginB = kMB;
    const pns::plot::Plot plot (m_style, geo, area, pns::plot::Axis::linear (0.0, 1.0),
                                pns::plot::Axis::linear (-1.0, 1.0));

    // ── Title ─────────────────────────────────────────────────────────────
    plot.drawTitle (g, area.withHeight (16.0f), "LEVEL OVER TIME", "pre vs post waveform");

    // ── Background ────────────────────────────────────────────────────────
    plot.drawWell (g);

    // ── Clip lines ── only meaningful when not auto-zoomed (edges = ±1.0) ──
    {
        juce::Graphics::ScopedSaveState inWell (g);
        plot.clipToWell (g);
        if (scale < 1.05f)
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
    g.drawText (edgeLbl, juce::roundToInt (area.getX()), juce::roundToInt (py) - 6,
                juce::roundToInt (kML) - 4, 12, juce::Justification::centredRight);
    g.drawText ("0",  juce::roundToInt (area.getX()), juce::roundToInt (midY) - 6,
                juce::roundToInt (kML) - 4, 12, juce::Justification::centredRight);
    g.drawText (edgeLbl, juce::roundToInt (area.getX()), juce::roundToInt (py + ph) - 6,
                juce::roundToInt (kML) - 4, 12, juce::Justification::centredRight);

    // ── Waveform paths — render the per-column envelope built in update() ──
    {
        if (m_env.colsValid > 0)
        {
            constexpr int kCols = kWaveCols;
            const float   colW  = pw / (float) kCols;

            // Map the per-column amplitude envelope through the locked scale.
            std::array<float, kCols> preTopY, preBotY, postTopY, postBotY;
            for (int col = 0; col < kCols; ++col)
            {
                preTopY [col] = ampToY (m_env.preTop [col]);
                preBotY [col] = ampToY (m_env.preBot [col]);
                postTopY[col] = ampToY (m_env.postTop[col]);
                postBotY[col] = ampToY (m_env.postBot[col]);
            }

            // Sub-column scroll: shift left by how far the newest bin has filled,
            // so the waveform glides continuously instead of jumping per column.
            auto cx = [&] (int col) -> float {
                return px + ((float) col + 1.5f - m_env.scrollFrac) * colW;
            };

            // Top-edge-only open path for glow stroke
            auto buildTopPath = [&] (const std::array<float, kCols>& topY) -> juce::Path
            {
                juce::Path p;
                p.startNewSubPath (px, topY[0]);
                p.lineTo (cx (0), topY[0]);
                for (int i = 1; i < kCols; ++i)
                {
                    const float mx = (cx (i - 1) + cx (i)) * 0.5f;
                    const float my = (topY[i - 1] + topY[i]) * 0.5f;
                    p.quadraticTo (cx (i - 1), topY[i - 1], mx, my);
                }
                p.lineTo (cx (kCols - 1), topY[kCols - 1]);
                p.lineTo (px + pw, topY[kCols - 1]);
                return p;
            };

            auto buildPath = [&] (const std::array<float, kCols>& topY,
                                  const std::array<float, kCols>& botY) -> juce::Path
            {
                juce::Path p;
                p.startNewSubPath (px, topY[0]);
                p.lineTo (cx (0), topY[0]);
                for (int i = 1; i < kCols; ++i)
                {
                    const float mx = (cx (i - 1) + cx (i)) * 0.5f;
                    const float my = (topY[i - 1] + topY[i]) * 0.5f;
                    p.quadraticTo (cx (i - 1), topY[i - 1], mx, my);
                }
                p.lineTo (cx (kCols - 1), topY[kCols - 1]);
                p.lineTo (px + pw, topY[kCols - 1]);
                p.lineTo (px + pw, botY[kCols - 1]);
                p.lineTo (cx (kCols - 1), botY[kCols - 1]);
                for (int i = kCols - 2; i >= 0; --i)
                {
                    const float mx = (cx (i) + cx (i + 1)) * 0.5f;
                    const float my = (botY[i] + botY[i + 1]) * 0.5f;
                    p.quadraticTo (cx (i + 1), botY[i + 1], mx, my);
                }
                p.lineTo (cx (0), botY[0]);
                p.lineTo (px, botY[0]);
                p.closeSubPath();
                return p;
            };

            // Clip to the plot so the partial (sub-column-shifted) edges don't
            // spill past the right border.
            juce::Graphics::ScopedSaveState clip (g);
            g.reduceClipRegion (juce::Rectangle<float> (px, py, pw, ph).toNearestInt());
            plot.clipToWell (g);

            // PRE: lavender at 35% opacity — ghosted behind POST
            g.setColour (m_style.pre.withAlpha ((uint8_t) 0x59));
            g.fillPath (buildPath (preTopY, preBotY));

            // POST: teal at 85% opacity + glow outline on top edge
            g.setColour (m_style.post.withAlpha ((uint8_t) 0xD9));
            g.fillPath (buildPath (postTopY, postBotY));
            plot.strokeLine (g, buildTopPath (postTopY), m_style.post, 1.5f, m_style.glow);

            // Compression difference fill: subtle teal at 15% — aligned to the
            // same sub-column scroll offset as the paths.
            g.setColour (m_style.post.withAlpha ((uint8_t) 0x26));
            for (int col = 0; col < kCols; ++col)
            {
                const float x = px + ((float) col + 1.0f - m_env.scrollFrac) * colW;
                if (postTopY[col] > preTopY[col])
                    g.fillRect (x, preTopY[col], colW, postTopY[col] - preTopY[col]);
                if (preBotY[col] > postBotY[col])
                    g.fillRect (x, postBotY[col], colW, preBotY[col] - postBotY[col]);
            }
        }
    }

    // ── Readout chips along the bottom of the card ───────────────────────
    //    The average cut is the headline number above the view, so the chips
    //    carry what it doesn't: the cut right now, and the loudness in / out.
    {
        auto dbStr = [] (float v) -> juce::String
        {
            return v <= -89.0f ? juce::String ("---") : juce::String (v, 1) + " dB";
        };
        const bool  flashing = (m_clock() < m_grFlashEnd);
        const float delta    = m_grStats.readings().postDb - m_grStats.readings().preDb;
        juce::String deltaStr = m_grStats.readings().preDb <= -89.0f ? juce::String ("---")
                              : (delta >= 0.0f ? "+" : "") + juce::String (delta, 1) + " dB";

        struct Chip { const char* label; juce::String value; juce::Colour col; };
        const Chip chips[] = {
            { "Cut now",  m_grStats.readings().cutNow <= -0.1f ? juce::String (-m_grStats.readings().cutNow, 1) + " dB" : juce::String ("0.0 dB"),
              m_style.gainChange },
            { "Loudness in",  dbStr (m_grStats.readings().preDb),  m_style.panelText },
            { "Loudness out", dbStr (m_grStats.readings().postDb), m_style.panelText },
            { "Change",   deltaStr, std::abs (delta) > 0.1f ? m_style.post : m_style.legendText },
        };

        constexpr float chipW = 116.0f, chipH = 44.0f, chipGap = 8.0f;
        float cx = px + 10.0f;
        const float cy = py + ph - chipH - 10.0f;
        for (const auto& c : chips)
        {
            const juce::Rectangle<float> r (cx, cy, chipW, chipH);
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
            cx += chipW + chipGap;
        }
        m_chipBounds = juce::Rectangle<float> (px + 10.0f, cy, cx - chipGap - (px + 10.0f), chipH).toNearestInt();

        if (m_clock() < m_grStats.restartNoteEnd())
        {
            g.setFont (m_style.legendFont);
            g.setColour (m_style.post);
            g.drawText ("Readings restarted - the plugin's behavior changed",
                        juce::roundToInt (cx + 4.0f), juce::roundToInt (cy), 320,
                        juce::roundToInt (chipH), juce::Justification::centredLeft);
        }
        else if (m_mouseOverReadout)
        {
            g.setFont (m_style.legendFont);
            g.setColour (m_style.tickLabel);
            g.drawText ("Double-click to start over", juce::roundToInt (cx + 4.0f), juce::roundToInt (cy),
                        160, juce::roundToInt (chipH), juce::Justification::centredLeft);
        }
    }
}

//──────────────────────────────────────────────────────────────────────────────
void DynamicsView::drawGrMeter (juce::Graphics& g, juce::Rectangle<float> area)
{
    constexpr float kML = 42.0f, kMR = 12.0f, kMT = 20.0f, kMB = 20.0f;
    // Scale to the deepest cut in view (history + peak hold) with headroom, on
    // round steps so the axis doesn't twitch: 1.4 dB of cut fills a 3 dB lane
    // instead of being a sliver at the top of a fixed 24 dB one.
    float deepest = -m_grStats.readings().peakHold;
    for (float v : m_grStats.readings().lane) deepest = juce::jmax (deepest, -v);
    const float kMinGr = deepest * 1.2f <= 3.0f ? -3.0f : deepest * 1.2f <= 6.0f ? -6.0f
                       : deepest * 1.2f <= 12.0f ? -12.0f : -24.0f;
    constexpr float kMaxGr = 0.0f;

    const float px = area.getX() + kML,  py = area.getY() + kMT;
    const float pw = area.getWidth()  - kML - kMR;
    const float ph = area.getHeight() - kMT - kMB;
    if (pw <= 0 || ph <= 0) return;

    auto grToY = [&] (float gr) -> float {
        return py + ph * (-juce::jlimit (kMinGr, kMaxGr, gr)) / (-kMinGr);
    };

    pns::plot::PlotGeometry geo;
    geo.marginL = kML; geo.marginR = kMR; geo.marginT = kMT; geo.marginB = kMB;
    const pns::plot::Plot plot (m_style, geo, area, pns::plot::Axis::linear (-3.0, 0.0),
                                pns::plot::Axis::linear (kMinGr, kMaxGr));

    plot.drawTitle (g, area.withHeight (16.0f), "HOW MUCH IT TURNS DOWN", "gain reduction, dB");

    plot.drawWell (g);
    g.setFont (m_style.tickFont);

    const int divs = kMinGr >= -6.0f ? 3 : 4;   // whole-dB steps: 1, 2, 3 or 6 dB
    for (int i = 0; i <= divs; ++i)
    {
        const float gr = kMinGr * (float) i / (float) divs;
        const float gy = grToY (gr);
        {
            juce::Graphics::ScopedSaveState inWell (g);
            plot.clipToWell (g);
            g.setColour (gr == 0.0f ? m_style.zeroLine : m_style.grid);
            g.drawHorizontalLine (plot.lineRow (gy), px, px + pw);
        }

        const juce::String lbl (juce::roundToInt (gr));
        g.setColour (m_style.tickLabel);
        g.drawText (lbl, juce::roundToInt (area.getX()),
                    juce::roundToInt (gy) - 6,
                    juce::roundToInt (kML) - 4, 12, juce::Justification::centredRight);
    }

    g.setColour (m_style.tickLabel);
    g.drawText ("-3s", juce::roundToInt (px), juce::roundToInt (py + ph) + 2,
                28, 12, juce::Justification::centredLeft);
    g.drawText ("0",   juce::roundToInt (px + pw) - 14, juce::roundToInt (py + ph) + 2,
                28, 12, juce::Justification::centredRight);

    // Filled GR history — vertical gradient (85% at top → 35% at bottom)
    const float zeroY = grToY (0.0f);
    juce::Path fillPath;
    fillPath.startNewSubPath (px, zeroY);
    for (int i = 0; i < kGrLen; ++i)
    {
        const int   idx = (m_grStats.readings().lanePos + i) % kGrLen;
        const float x   = px + pw * (float) i / (float) (kGrLen - 1);
        fillPath.lineTo (x, grToY (m_grStats.readings().lane[idx]));
    }
    fillPath.lineTo (px + pw, zeroY);
    fillPath.closeSubPath();
    juce::Graphics::ScopedSaveState inWell (g);
    plot.clipToWell (g);
    {
        juce::ColourGradient grad (m_style.gainChange.withAlpha (0.30f), px, py,
                                   m_style.gainChange.withAlpha (0.10f), px, py + ph,
                                   false);
        g.setGradientFill (grad);
        g.fillPath (fillPath);
    }

    // Outline curve — glow treatment
    juce::Path curvePath;
    for (int i = 0; i < kGrLen; ++i)
    {
        const int   idx = (m_grStats.readings().lanePos + i) % kGrLen;
        const float x   = px + pw * (float) i / (float) (kGrLen - 1);
        const float y   = grToY (m_grStats.readings().lane[idx]);
        if (i == 0) curvePath.startNewSubPath (x, y);
        else        curvePath.lineTo (x, y);
    }
    plot.strokeLine (g, curvePath, m_style.gainChange, 1.5f, m_style.glow);

    // "No Pre signal" overlay
    if (!m_preConnected)
    {
        g.setColour (m_style.scrim.withMultipliedAlpha (0xaa / 255.0f));
        g.fillRect (px, py, pw, ph);
        g.setFont (m_style.messageFont);
        g.setColour (m_style.legendText);
        g.drawText (juce::String::fromUTF8 (PnsNames::kNoPreSignal),
                    juce::roundToInt (px), juce::roundToInt (py + ph * 0.5f - 8),
                    juce::roundToInt (pw), 16, juce::Justification::centred);
    }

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

PnsTheme::Summary DynamicsView::summary() const
{
    if (m_proc.isChannelSilent())   // Side of a mono track, say (#164)
        return { pns::channelSilentText (m_proc.getChannelMode()) };
    if (m_grStats.readings().preDb <= -89.0f)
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
pns::exporting::Table DynamicsView::exportTable() const
{
    pns::exporting::Table t;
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
