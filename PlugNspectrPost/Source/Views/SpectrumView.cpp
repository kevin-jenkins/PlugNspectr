#include "SpectrumView.h"
#include "ChannelSilentText.h"

#include <algorithm>
#include <cmath>

//==============================================================================
// SpectrumView
//==============================================================================
SpectrumView::SpectrumView (PlugNspectrPostProcessor& p) : m_proc (p)
{
    m_options.onEdited = [this] { if (onEdited) onEdited(); };
    m_options.addRow ("Smoothing", "How quickly the curves follow the music.",
                      { "Fast", "Medium", "Slow" }, 1,
                      [this] (int i) { setSmoothPreset (i == 0 ? SmoothPreset::Fast
                                                      : i == 1 ? SmoothPreset::Medium : SmoothPreset::Slow); });
    m_options.addRow ("Long-term average", "A steady line of the overall tone.",
                      { "Off", "On" }, m_showAvg ? 1 : 0,
                      [this] (int i) { m_showAvg = (i == 1); repaint(); });
    m_options.setResetAction ("Clears the averages and markers.", [this] { reset(); });
    addAndMakeVisible (m_options);

    setInterceptsMouseClicks (true, false);
}

// Clear the accumulated long-term state so the averaged Pre/Post comparison and
// the fluctuation markers reflect only post-tweak audio. Seeds the display /
// peak-hold / averages from the current spectrum so it reads correctly at once
// rather than climbing from silence.
void SpectrumView::reset()
{
    m_curves.seed (m_rawPre, m_rawPost, m_rawPreRef);
    m_toneEdge = {};
    ++m_resetGen;   // the change pill's held sides start over (#145)

    // Re-arm the fluctuation markers' warmup (mirrors the silence-reset path).
    m_activity.reset();
    m_markers.clear();
    repaint();
}

void SpectrumView::mouseMove (const juce::MouseEvent& e)
{
    const auto  pr = plot().rect();
    const float px = pr.getX(), py = pr.getY(), pw = pr.getWidth(), ph = pr.getHeight();
    const float mx = (float) e.x;
    const float my = (float) e.y;

    if (!m_mouseLocked)
    {
        const bool inPlot = mx >= px && mx <= px + pw && my >= py && my <= py + ph;
        if (inPlot != m_mouseInPlot || (inPlot && mx != m_mouseX))
        {
            m_mouseInPlot = inPlot;
            m_mouseX      = mx;
            repaint();
        }
    }
}

void SpectrumView::mouseExit (const juce::MouseEvent&)
{
    if (!m_mouseLocked && m_mouseInPlot)
    {
        m_mouseInPlot = false;
        repaint();
    }
}

void SpectrumView::mouseDown (const juce::MouseEvent& e)
{
    const auto  pr = plot().rect();
    const float px = pr.getX(), py = pr.getY(), pw = pr.getWidth(), ph = pr.getHeight();
    const float mx = (float) e.x;
    const float my = (float) e.y;

    m_zoom.down (e.position, plot());
    // The second press of a double-click is mouseDoubleClick's: it keeps
    // the first press's record, for that to undo.
    if (e.getNumberOfClicks() >= 2) return;
    m_lockBefore.reset();
    if (mx >= px && mx <= px + pw && my >= py && my <= py + ph)
    {
        m_lockBefore = std::make_pair (m_mouseLocked, m_mouseX);
        m_mouseLocked = !m_mouseLocked;
        m_mouseX      = mx;
        m_mouseInPlot = true;
        repaint();
    }
}

void SpectrumView::mouseDrag (const juce::MouseEvent& e)
{
    if (! m_zoom.drag (e.position)) return;
    if (m_zoom.started()) undoPress();   // a drag, not a click
    repaint();
}

void SpectrumView::undoPress()
{
    if (m_lockBefore) std::tie (m_mouseLocked, m_mouseX) = *m_lockBefore;
    m_lockBefore.reset();
}

void SpectrumView::mouseUp (const juce::MouseEvent& e)
{
    const auto before = plot();
    if (! m_zoom.up (e.position, before)) return;
    m_lockedX.keep (m_mouseX, m_mouseLocked, before, plot());
    repaint();
}

void SpectrumView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const auto before = plot();
    if (! m_zoom.wheel (e.position, w, before)) return;
    m_lockedX.keep (m_mouseX, m_mouseLocked, before, plot());
    repaint();
}

void SpectrumView::mouseDoubleClick (const juce::MouseEvent& e)
{
    undoPress();   // its first press was no click: the lock stays as it was
    const auto before = plot();
    if (m_zoom.doubleClick (e.position, before))
        m_lockedX.keep (m_mouseX, m_mouseLocked, before, plot());
    repaint();
}

void SpectrumView::resized()
{
    m_options.place (getWidth() - PnsTheme::kPaddingMid, PnsTheme::kPaddingSmall);
}

void SpectrumView::setSmoothPreset (SmoothPreset p)
{
    switch (p)
    {
        case SmoothPreset::Fast:   m_curves.decay = Curves::kFastDecay;   break;
        case SmoothPreset::Medium: m_curves.decay = Curves::kMediumDecay; break;
        case SmoothPreset::Slow:   m_curves.decay = Curves::kSlowDecay;   break;
    }
}

// The preset the display averages are at, by name.
juce::String SpectrumView::smoothingName() const
{
    return m_curves.decay == Curves::kFastDecay   ? "Fast"
         : m_curves.decay == Curves::kMediumDecay ? "Medium" : "Slow";
}

void SpectrumView::update()
{
    const int mode = m_proc.getToneSpectra (m_rawPre, m_rawPost, m_rawPreRef);
    ++m_frameGen;
    m_hasPreRef = mode != PlugNspectrPostProcessor::ChanLR;

    // A different analysis channel is a different signal: start the averages
    // over instead of blending two channels' readings into one headline. The
    // processor has already dropped the old channel's spectra, and the long
    // averages restart from zero rather than from a frame of the old channel:
    // Pre and Post then build up together, so their ratio - all the headline
    // reads - is right from the first fresh frame (#29).
    if (mode != m_lastChannelMode)
    {
        if (m_lastChannelMode >= 0)
        {
            reset();
            m_curves.clearAverages();
            m_toneEdge = {};
        }
        m_lastChannelMode = mode;
    }

    m_curves.add (m_rawPre, m_rawPost, m_rawPreRef, m_hasPreRef);

    const auto step = m_activity.step (pns::ToneActivity::loudest (m_rawPost.data(), PlugNspectrPostProcessor::kNumSpecBins));
    if (step.silenceReset) m_markers.clear();
    if (step.markersDue)   pickMarkers();
    if (m_activity.warmedUp()) m_markers.glide();
    m_markers.fade();
}

// Spaced on screen, as the plot places the bins now.
void SpectrumView::pickMarkers()
{
    const double sr   = m_proc.getSampleRate();
    const float  binW = (sr > 0.0) ? (float) (sr / PlugNspectrPostProcessor::kFftSize) : 1.0f;
    const auto   p    = plot();
    m_markers.pick (m_curves.avgPre, m_curves.avgPost, binW, kMinFreq, kMaxFreq,
                    [&] (int k) -> float { return p.x ((float) k * binW); });
}

void SpectrumView::paint (juce::Graphics& g)
{
    // The shared plot component maps both axes and draws the well and grid.
    const auto  plot = this->plot();
    const float px = plot.rect().getX(), py = plot.rect().getY();
    const float pw = plot.rect().getWidth(), ph = plot.rect().getHeight();
    auto freqToX = [&] (float f) -> float  { return plot.x (f); };
    auto xToFreq = [&] (float x) -> float  { return (float) plot.xValueAt (x); };
    auto dbToY   = [&] (float db) -> float { return plot.y (db); };
    // A curve (or dot) on the floor or the top, or on a zoom's edge, keeps half
    // its width inside the well (#153); past a zoomed edge the well clips it.
    auto keepIn  = [&] (float db, float width) -> float
    {
        const auto& ya = plot.yAxis();
        const float y = dbToY (db);
        return db >= juce::jmin (ya.lo, ya.hi) && db <= juce::jmax (ya.lo, ya.hi) ? plot.yInWell (y, width) : y;
    };

    // ── Background, well and dotted grid (the shared plot component) ─────
    g.fillAll (m_style.background);
    plot.drawWell (g);
    // Zoomed (#57), round ticks for the range shown.
    if (plot.xAxis().clamp)
        plot.drawXGrid (g, pns::plot::fixedTicks ({ 30, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 }, true));
    else
        plot.drawXGrid (g, pns::plot::frequencyTicks (plot.xAxis(), pw, 36.0f));
    if (plot.yAxis().clamp)
    {
        std::vector<pns::plot::Tick> dbTicks;
        for (double db : { +12.0, +6.0, 0.0, -6.0, -12.0, -24.0, -36.0, -48.0, -60.0, -72.0, -90.0 })
            dbTicks.push_back ({ db, pns::plot::valueLabel (db, 6.0, true) });
        plot.drawYGrid (g, dbTicks);
    }
    else
        plot.drawYGrid (g, pns::plot::linearTicks (plot.yAxis(), 8));

    // ── Spectra ───────────────────────────────────────────────────────────
    const double sr = m_proc.getSampleRate();
    if (sr <= 0.0) { m_hoverPill = {}; m_zoom.drawNote (g, plot); return; }   // #161: zoomed, still said

    const float binW = (float) (sr / PlugNspectrPostProcessor::kFftSize);

    // Build paths for PRE and POST
    juce::Path prePath, postPath;
    bool preStarted = false, postStarted = false;

    for (int k = 1; k < PlugNspectrPostProcessor::kNumSpecBins; ++k)
    {
        const float freq = (float) k * binW;
        if (freq < kMinFreq) continue;
        if (freq > kMaxFreq) break;

        const float x = freqToX (freq);

        {
            const float db = juce::jlimit (kMinDb, kMaxDb, magToDb (m_curves.post[k]));
            const float y  = keepIn (db, m_style.postStroke);
            if (!postStarted) { postPath.startNewSubPath (x, y); postStarted = true; }
            else               postPath.lineTo (x, y);
        }
        {
            const float db = juce::jlimit (kMinDb, kMaxDb, magToDb (m_curves.pre[k]));
            const float y  = keepIn (db, m_style.preStroke);
            if (!preStarted) { prePath.startNewSubPath (x, y); preStarted = true; }
            else              prePath.lineTo (x, y);
        }
    }

    // Clip all curve drawing to the plot area so glow strokes don't bleed
    // into the frequency-label strip below or the margins around the plot.
    g.saveState();
    g.reduceClipRegion (juce::Rectangle<float> (px, py, pw, ph).toNearestInt());
    plot.clipToWell (g);   // the rounded well's corners (#153); zoomed (#57), past the ends too

    // POST: subtle fill then its line; PRE: a fainter fill and a thin ghosted line
    if (postStarted)
    {
        plot.fillUnder (g, postPath, m_style.post, m_style.postFillAlpha);
        plot.strokePost (g, postPath);
    }
    if (preStarted)
    {
        plot.fillUnder (g, prePath, m_style.pre, m_style.preFillAlpha);
        plot.strokePre (g, prePath);
    }

    // ── Average EQ curves (5-bin smoothed rolling average) ────────────────
    if (m_showAvg)
    {
        constexpr float kAvgStroke = 1.5f;

        std::vector<juce::Point<float>> postPts, prePts;
        postPts.reserve (PlugNspectrPostProcessor::kNumSpecBins);
        prePts .reserve (PlugNspectrPostProcessor::kNumSpecBins);

        auto collectAvg = [&] (
            const std::array<float, PlugNspectrPostProcessor::kNumSpecBins>& avgBuf,
            std::vector<juce::Point<float>>& pts)
        {
            for (int k = 1; k < PlugNspectrPostProcessor::kNumSpecBins; ++k)
            {
                const float freq = (float) k * binW;
                if (freq < kMinFreq) continue;
                if (freq > kMaxFreq) break;
                const float db = magToDb (smoothedAvg (avgBuf, k));
                pts.push_back ({ freqToX (freq),
                                 keepIn (juce::jlimit (kMinDb, kMaxDb, db), kAvgStroke) });
            }
        };

        collectAvg (m_curves.avgPost, postPts);
        collectAvg (m_curves.avgPre,  prePts);

        // Fill region between post and pre averages (amber 15% opacity)
        if (!postPts.empty() && !prePts.empty())
        {
            juce::Path fillPath;
            fillPath.startNewSubPath (postPts.front());
            for (size_t i = 1; i < postPts.size(); ++i)
                fillPath.lineTo (postPts[i]);
            fillPath.lineTo (prePts.back());
            for (int i = (int) prePts.size() - 2; i >= 0; --i)
                fillPath.lineTo (prePts[(size_t) i]);
            fillPath.closeSubPath();
            g.setColour (m_style.postAverage.withAlpha (0.08f));
            g.fillPath (fillPath);
        }

        auto drawAvgLine = [&] (const std::vector<juce::Point<float>>& pts,
                                juce::Colour colour)
        {
            if (pts.empty()) return;
            juce::Path avgPath;
            avgPath.startNewSubPath (pts.front());
            for (size_t i = 1; i < pts.size(); ++i)
                avgPath.lineTo (pts[i]);
            g.setColour (colour.withAlpha (m_style.averageAlpha));
            g.strokePath (avgPath, juce::PathStrokeType (kAvgStroke));
        };

        drawAvgLine (prePts,  m_style.preAverage);
        drawAvgLine (postPts, m_style.postAverage);
    }

    m_zoom.drawBand (g, plot);
    g.restoreState();   // end plot-area clip

    // ── Fluctuation peak markers — only after warmup ─────────────────────
    m_markerBoxes.clear();   // each one's pill, stem and dot, as drawn: the zoomed note keeps clear
    if (m_activity.warmedUp() && !m_markers.markers().empty())
    {
        constexpr float labelH    = 16.0f;
        constexpr float stemLen   = 28.0f;
        constexpr float dotR      = 3.0f;
        const juce::Colour kPillBg   = m_style.postAverage;
        const juce::Colour kPillText = m_style.well;   // the well's colour, cut out of the pill
        const juce::Font   pillFont  = m_style.legendFont;

        struct LayoutMk { float x, dotY, alpha, pillW; juce::String label; };
        std::vector<LayoutMk> layout;
        layout.reserve (m_markers.markers().size());

        for (auto& mk : m_markers.markers())
        {
            if (mk.displayBin < 1.0f) continue;
            const int dispBin = juce::roundToInt (mk.displayBin);
            if (dispBin < 1 || dispBin >= PlugNspectrPostProcessor::kNumSpecBins) continue;
            const float displayFreq = mk.displayBin * binW;
            if (displayFreq < kMinFreq || displayFreq > kMaxFreq) continue;

            const float x = freqToX (displayFreq);

            // Dot Y: on the Post average line, smoothed as it is drawn
            const int cBin = juce::jlimit (1, PlugNspectrPostProcessor::kNumSpecBins - 1, dispBin);
            const float dotY = keepIn (juce::jlimit (kMinDb, kMaxDb, magToDb (smoothedAvg (m_curves.avgPost, cBin))), 6.0f);   // whole, on the floor too
            if (plot.zoomed() && ! plot.contains ({ x, dotY })) continue;   // zoomed away from it (#57)

            juce::String lbl = (displayFreq >= 1000.0f)
                ? juce::String (displayFreq / 1000.0f, 1) + " kHz"
                : juce::String (juce::roundToInt (displayFreq)) + " Hz";
            // Boost markers get a "↑" indicator and a slightly wider pill
            if (mk.isBoost)
                lbl += juce::String (juce::CharPointer_UTF8 (" \xe2\x86\x91"));
            // 1.x's fixed widths, wider only when the style's font needs it.
            juce::GlyphArrangement ga;
            ga.addLineOfText (pillFont, lbl, 0.0f, 0.0f);
            const float markerPillW = juce::jmax (mk.isBoost ? 63.0f : 52.0f,
                                                  std::ceil (ga.getBoundingBox (0, -1, true).getWidth()) + 8.0f);
            layout.push_back ({ x, dotY, mk.alpha, markerPillW, lbl });
        }

        std::sort (layout.begin(), layout.end(),
                   [] (const LayoutMk& a, const LayoutMk& b) { return a.x < b.x; });

        // Two-row stagger: row 0 = normal stem, row 1 = stem extended by 16px.
        // If a label would conflict in both rows, the marker is dropped entirely.
        constexpr float kRow1Extra = 16.0f;
        float row0Right = -1e9f, row1Right = -1e9f;   // rightmost right-edge of placed labels

        for (auto& mk : layout)
        {
            const float pw2    = mk.pillW;
            const float lLeft  = mk.x - pw2 * 0.5f;
            const float lRight = mk.x + pw2 * 0.5f;

            int row = -1;
            if (lLeft >= row0Right + 3.0f)      { row = 0; row0Right = lRight; }
            else if (lLeft >= row1Right + 3.0f) { row = 1; row1Right = lRight; }
            if (row < 0) continue;   // no valid row — drop

            const float alpha    = mk.alpha;
            const float cx       = mk.x;
            const float dotY     = mk.dotY;
            const float extraLen = (row == 1) ? kRow1Extra : 0.0f;
            const float labelTop = dotY - stemLen - extraLen - labelH;

            // Stem — straight vertical from dot to label bottom
            g.setColour (kPillBg.withAlpha (0.6f * alpha));
            g.drawLine (cx, dotY - dotR, cx, labelTop + labelH, 1.0f);

            // Dot — soft outer glow + bright core
            g.setColour (kPillBg.withAlpha (0.30f * alpha));
            g.fillEllipse (cx - dotR * 2.0f, dotY - dotR * 2.0f, dotR * 4.0f, dotR * 4.0f);
            g.setColour (kPillBg.withAlpha (alpha));
            g.fillEllipse (cx - dotR, dotY - dotR, dotR * 2.0f, dotR * 2.0f);

            // Pill label
            const juce::Rectangle<float> pill (cx - pw2 * 0.5f, labelTop, pw2, labelH);
            m_markerBoxes.push_back (pill.getUnion ({ cx - dotR * 2.0f, dotY - dotR * 2.0f, dotR * 4.0f, dotR * 4.0f }));
            g.setColour (kPillBg.withAlpha (alpha));
            g.fillRoundedRectangle (pill, 3.0f);
            g.setFont (pillFont);
            g.setColour (kPillText.withAlpha (alpha));
            g.drawText (mk.label, pill.toNearestInt(), juce::Justification::centred);
        }
    }

    // ── Legend — drawn before hairline so tooltip renders on top ─────────
    g.setFont (m_style.legendFont);
    constexpr float sw = 8.0f, sh = 8.0f, rowH = 13.0f;
    constexpr float kLegendW = 88.0f;
    constexpr float kCtrlBottom = (float) (PnsTheme::kPaddingSmall + PnsTheme::kButtonHeight);
    const int   legendRows  = m_showAvg ? 4 : 2;
    const float legendH     = (float) legendRows * rowH + (float) (PnsTheme::kPaddingSmall * 2);
    const float legendPanelR = (float) getWidth() - (float) PnsTheme::kPaddingMid;
    const float legendPanelT = kCtrlBottom + 8.0f;
    const float legendPanelL = legendPanelR - kLegendW;
    const juce::Rectangle<float> legendRect { legendPanelL, legendPanelT, kLegendW, legendH };
    plot.drawFrostedPanel (g, legendRect);

    {
        const float lx = legendPanelL + (float) PnsTheme::kPaddingSmall;
        const float ly = legendPanelT + (float) PnsTheme::kPaddingSmall;
        auto drawLegendRow = [&] (float row, juce::Colour swatch, const char* label)
        {
            const float ry = ly + row * rowH;
            g.setColour (swatch);
            g.fillRect (lx, ry, sw, sh);
            g.setColour (m_style.legendText);
            g.drawText (label,
                        juce::roundToInt (lx + sw + 4), juce::roundToInt (ry - 1),
                        60, 11, juce::Justification::centredLeft);
        };
        drawLegendRow (0.0f, m_style.pre,  "Pre");    // the curves' own colours
        drawLegendRow (1.0f, m_style.post, "Post");
        if (m_showAvg)
        {
            drawLegendRow (2.0f, m_style.preAverage,  "Pre Avg");
            drawLegendRow (3.0f, m_style.postAverage, "Post Avg");
        }
    }

    auto keepClear = m_markerBoxes;   // #161, under the hairline's tooltip
    keepClear.push_back (legendRect);
    m_zoom.drawNote (g, plot, keepClear);

    // ── Interactive frequency hairline — drawn last so it's always on top ─
    const bool showHair = (m_mouseInPlot || m_mouseLocked)
                          && m_mouseX >= px && m_mouseX <= px + pw;
    if (! showHair) { m_hoverPill = {}; m_pillKey = {}; }   // the next hover starts afresh
    if (showHair)
    {
        const float hx = m_mouseX;

        // Hairline — teal glow. In a rounded well it keeps inside it: clipped,
        // and centred on the last column at the right edge (#133).
        {
            juce::Graphics::ScopedSaveState inWell (g);
            plot.clipToWell (g);
            const float lx = juce::jmin (hx, px + pw - 0.5f);
            juce::Path hairLine;
            hairLine.startNewSubPath (lx, py);
            hairLine.lineTo          (lx, py + ph);
            g.setColour (m_style.post.withAlpha (0.18f));
            g.strokePath (hairLine, juce::PathStrokeType (5.0f));
            g.setColour (m_style.post.withAlpha (0.55f));
            g.strokePath (hairLine, juce::PathStrokeType (1.0f));
        }

        // Find magnitude at hairline for PRE and POST
        const float hFreq = xToFreq (hx);
        const int   hBin  = juce::jlimit (1,
                                PlugNspectrPostProcessor::kNumSpecBins - 1,
                                juce::roundToInt (hFreq / binW));

        const auto  levels = hoverLevels (hBin);
        const float preDb  = levels.preDb, postDb = levels.postDb;

        // Intersection dots on each curve
        auto drawDot = [&] (float dotDb, juce::Colour colour)
        {
            const float cy = juce::jlimit (py, py + ph, keepIn (juce::jlimit (kMinDb, kMaxDb, dotDb), 10.0f));   // its glow whole too
            g.setColour (colour.withAlpha (0.30f));
            g.fillEllipse (hx - 5.0f, cy - 5.0f, 10.0f, 10.0f);
            g.setColour (colour);
            g.fillEllipse (hx - 3.0f, cy - 3.0f, 6.0f, 6.0f);
        };
        drawDot (postDb, m_style.post);
        drawDot (preDb,  m_style.pre);

        // Floating tooltip — freq + PRE + POST dB + delta pill
        juce::String freqStr;
        if (hFreq >= 1000.0f)
            freqStr = juce::String (hFreq / 1000.0f, 1) + " kHz";
        else
            freqStr = juce::String (juce::roundToInt (hFreq)) + " Hz";

        const bool postValid = (postDb > kValidFloorDb);
        const bool preValid  = (preDb  > kValidFloorDb);

        auto fmtDb = [] (float db, bool valid) -> juce::String {
            if (!valid) return "---";
            return (db >= 0.0f ? "+" : "") + juce::String (db, 1) + " dB";
        };

        const juce::Font ttFont  = m_style.cursorFont;
        constexpr float ttPad    = 6.0f;
        constexpr float lineH    = 12.0f;
        constexpr float lineGap  = 13.0f;
        constexpr float pillPadX = 8.0f;
        constexpr float pillPadY = 2.0f;
        const float pillH        = lineH + pillPadY * 2.0f;

        auto strW = [&] (const juce::String& s) -> float {
            juce::GlyphArrangement ga;
            ga.addLineOfText (ttFont, s, 0.0f, 0.0f);
            return ga.getBoundingBox (0, -1, true).getWidth();
        };

        // The change pill: up (Post's colour) or down (the gain-change colour).
        // Held for this place in this signal; read again on a new frame only,
        // so repaints between frames don't count as readings.
        if (const PillKey key { hBin, m_showAvg, m_lastChannelMode, m_resetGen }; ! (key == m_pillKey))
        {
            m_pillKey = key; m_presence = {}; m_pillFrame = -1;
        }
        if (m_pillFrame != m_frameGen)
        {
            m_hoverPill = changePill (preDb, postDb, m_presence);
            m_pillFrame = m_frameGen;
        }
        const auto         pill       = m_hoverPill;
        const juce::String deltaStr   = pill.text;
        const bool         showPill   = deltaStr.isNotEmpty();
        const juce::Colour pillColour = pill.up ? m_style.post : m_style.gainChange;
        const float        pillW      = showPill ? strW (deltaStr) + pillPadX * 2.0f : 0.0f;

        const juce::String postLine = "Post: " + fmtDb (postDb, postValid);
        const juce::String preLine  = "Pre:  " + fmtDb (preDb,  preValid);
        const float freqLineW  = strW (freqStr);
        const float postLineW  = strW (postLine) + (showPill ? 6.0f + pillW : 0.0f);
        const float preLineW   = strW (preLine);
        const float contentW   = juce::jmax (freqLineW, postLineW, preLineW);
        const float ttW        = contentW + ttPad * 2.0f;
        const float ttH        = ttPad + lineH + lineGap + lineH + ttPad;

        // Position tooltip: try right of hairline, then left, then below legend
        const float tty0 = py + 6.0f;
        auto tooltipOverlapsLegend = [&] (float tx) {
            return juce::Rectangle<float> (tx, tty0, ttW, ttH)
                       .intersects (legendRect);
        };
        float ttx = hx + 8.0f;
        if (ttx + ttW > px + pw || tooltipOverlapsLegend (ttx))
            ttx = hx - ttW - 8.0f;
        float tty = tty0;
        if (tooltipOverlapsLegend (ttx))
            tty = legendRect.getBottom() + 4.0f;

        plot.drawFrostedPanel (g, { ttx, tty, ttW, ttH });

        g.setFont (ttFont);

        // Frequency label
        g.setColour (m_style.cursorText);
        g.drawText (freqStr,
                    juce::roundToInt (ttx + ttPad), juce::roundToInt (tty + ttPad),
                    juce::roundToInt (contentW), juce::roundToInt (lineH),
                    juce::Justification::centredLeft);

        // Post dB value
        const float postLineY = tty + ttPad + lineGap;
        g.setColour (m_style.post);
        g.drawText (postLine,
                    juce::roundToInt (ttx + ttPad), juce::roundToInt (postLineY),
                    juce::roundToInt (contentW), juce::roundToInt (lineH),
                    juce::Justification::centredLeft);

        // Delta pill — right of Post value, vertically centred on Post line
        if (showPill)
        {
            const float postTextW = strW (postLine);
            const float pillX     = ttx + ttPad + postTextW + 6.0f;
            const float pillY     = postLineY + (lineH - pillH) * 0.5f;
            const juce::Rectangle<float> pillRect (pillX, pillY, pillW, pillH);
            const float pillRadius = pillH * 0.5f;

            g.setColour (pillColour.withAlpha (0.20f));
            g.fillRoundedRectangle (pillRect, pillRadius);
            g.setColour (pillColour.withAlpha (0.70f));
            g.drawRoundedRectangle (pillRect, pillRadius, 1.0f);
            g.setColour (pillColour);
            g.drawText (deltaStr, pillRect.toNearestInt(), juce::Justification::centred);
        }

        // Pre dB value
        g.setColour (m_style.pre.withAlpha (0.9f));
        g.drawText (preLine,
                    juce::roundToInt (ttx + ttPad), juce::roundToInt (postLineY + lineGap),
                    juce::roundToInt (contentW), juce::roundToInt (lineH),
                    juce::Justification::centredLeft);
    }
}

PnsTheme::Summary SpectrumView::summary() const
{
    if (m_proc.isChannelSilent())   // Side of a mono track, say (#164)
        return { pns::channelSilentText (m_proc.getChannelMode()) };

    if (! m_activity.warmedUp())
        return { "Play some audio  -  this compares the tone going in with the tone coming out." };

    const double sr = m_proc.getSampleRate();
    if (sr <= 0.0) return {};
    const double binW = sr / PlugNspectrPostProcessor::kFftSize;

    const auto bands = pns::analysis::toneBands (m_curves.avgPre.data(), m_curves.avgPost.data(),
                                                 m_hasPreRef ? m_curves.avgPreRef.data() : nullptr,
                                                 PlugNspectrPostProcessor::kNumSpecBins, binW, &m_toneEdge);
    juce::StringArray parts, added, quiet;
    float biggest = 0.0f;
    bool  anyValid = false;
    for (const auto& b : bands)
    {
        if (b.contentAdded) { added.add (b.name); continue; }
        if (b.tooQuiet)     { quiet.add (b.name); continue; }
        if (! b.valid) continue;
        anyValid = true;
        if (std::abs (b.changeDb) >= 1.0f)
            parts.add (juce::String (b.name) + " " + PnsTheme::fmtDb (b.changeDb));
        if (std::abs (b.changeDb) > std::abs (biggest)) biggest = b.changeDb;
    }

    // Bands where Pre had (next to) nothing in this channel: the plugin
    // created the content, so there is no tone to compare (#29).
    // Only ever set off L+R (toneBands needs Pre's L+R to call a band added
    // or too quiet), so the mode here is Side, L or R.
    const int mode = m_lastChannelMode;
    const juce::String chan = mode == PlugNspectrPostProcessor::ChanSide ? "Side"
                            : mode == PlugNspectrPostProcessor::ChanL    ? "L" : "R";
    juce::String addedText;
    if (! added.isEmpty())
        addedText = mode == PlugNspectrPostProcessor::ChanSide
                  ? "Creates Side content in " + added.joinIntoString (", ") + "  -  panning or widening"
                  : "Creates content on " + chan + " in " + added.joinIntoString (", ");

    // Hero: the biggest real change; blank when only added content is left.
    const juce::String hero = anyValid ? (biggest >= 0.0f ? "+" : "") + juce::String (biggest, 1)
                                       : juce::String();
    const juce::String unit = anyValid ? "dB" : "";

    if (parts.isEmpty())
    {
        if (addedText.isNotEmpty())
            return { addedText, false, "Biggest change", hero, unit };
        if (! anyValid && ! quiet.isEmpty())
            return { "Too little " + chan + " going in to compare  -  " + quiet.joinIntoString (", "),
                     false, "Biggest change", hero, unit };
        return { "No real change to the tone  -  every band within 1 dB", false, "Biggest change", hero, unit };
    }
    juce::String text = "Tone change:  " + parts.joinIntoString (",  ");
    if (addedText.isNotEmpty())
        text << ";  " << addedText.substring (0, 1).toLowerCase() << addedText.substring (1);
    return { text, false, "Biggest change", hero, unit };
}

//==============================================================================
pns::exporting::Table SpectrumView::exportTable() const
{
    pns::exporting::Table t;
    const double sr = m_proc.getSampleRate();
    if (sr <= 0.0) return t;
    const double binW = sr / PlugNspectrPostProcessor::kFftSize;
    t.settings = { { "FFT size", juce::String (PlugNspectrPostProcessor::kFftSize) },
                   { "Sample rate (Hz)", juce::String (sr, 0) },
                   { "Smoothing", smoothingName() } };
    t.xName = "Frequency (Hz)";
    std::vector<int> bins;
    for (int k = 1; k < PlugNspectrPostProcessor::kNumSpecBins; ++k)
    {
        const double f = k * binW;
        if (f < kMinFreq) continue;
        if (f > kMaxFreq) break;
        bins.push_back (k);
        t.x.push_back (f);
    }
    auto db = [] (float m) { return (double) juce::jlimit (kMinDb, kMaxDb, 20.0f * std::log10 (juce::jmax (m, 1.0e-6f))); };
    auto column = [&] (const juce::String& name, auto&& value)
    {
        auto& c = t.add (name).values;
        for (size_t i = 0; i < bins.size(); ++i) c[i] = value (bins[i]);
    };
    column ("Pre (dB)",  [&] (int k) { return db (m_curves.pre [(size_t) k]); });
    column ("Post (dB)", [&] (int k) { return db (m_curves.post[(size_t) k]); });
    if (m_showAvg)
    {
        auto avg = [&] (const auto& buf, int k) { return db (smoothedAvg (buf, k)); };   // as drawn
        column ("Pre average (dB)",  [&] (int k) { return avg (m_curves.avgPre,  k); });
        column ("Post average (dB)", [&] (int k) { return avg (m_curves.avgPost, k); });
    }
    return t;
}

//==============================================================================
float SpectrumView::smoothedAvg (const std::array<float, PlugNspectrPostProcessor::kNumSpecBins>& avg, int bin)
{
    float sum = 0.0f;
    int   cnt = 0;
    for (int j = bin - kAvgSmoothHalf; j <= bin + kAvgSmoothHalf; ++j)
        if (j >= 1 && j < PlugNspectrPostProcessor::kNumSpecBins)
            { sum += avg[(size_t) j]; ++cnt; }
    return cnt > 0 ? sum / (float) cnt : avg[(size_t) bin];
}

SpectrumView::HoverLevels SpectrumView::hoverLevels (int bin) const
{
    bin = juce::jlimit (1, PlugNspectrPostProcessor::kNumSpecBins - 1, bin);
    if (m_showAvg)   // the dots sit on the average lines, as drawn
        return { magToDb (smoothedAvg (m_curves.avgPre, bin)), magToDb (smoothedAvg (m_curves.avgPost, bin)) };
    return { magToDb (m_curves.pre[(size_t) bin]), magToDb (m_curves.post[(size_t) bin]) };
}

SpectrumView::Pill SpectrumView::changePill (float preDb, float postDb, Presence& held)
{
    // A reading at or under the floor (its row reads "---"; an input that
    // stops, say, while the tail plays on) is gone at once: the pill never
    // puts a figure against it. Over the margin counts toward present, under
    // half of it toward gone, kHoldFrames running to change; between the two
    // counts toward neither, so a side wavering there neither flips nor
    // stays held for ever.
    auto hold = [fresh = held.fresh] (bool& present, int& run, float db)
    {
        if (! std::isfinite (db) || db <= kValidFloorDb) { present = false; run = 0; return; }
        const bool on = db > kValidFloorDb + kPresentMarginDb, off = db <= kValidFloorDb + 0.5f * kPresentMarginDb;
        if (fresh)              { present = on; run = 0; return; }
        if (! on && ! off)      return;
        if (on == present)      run = 0;
        else if (++run >= kHoldFrames) { present = on; run = 0; }
    };
    hold (held.pre, held.preRun, preDb);
    hold (held.post, held.postRun, postDb);
    held.fresh = false;
    if (! std::isfinite (preDb) || ! std::isfinite (postDb)) return {};   // nothing to read
    const bool pre = held.pre, post = held.post;
    if (pre && post)
    {
        const float deltaDb = postDb - preDb;
        if (std::abs (deltaDb) <= 0.1f) return {};
        return { (deltaDb > 0.0f ? "+" : "") + juce::String (deltaDb, 1) + " dB", deltaDb > 0.0f };
    }
    if (post) return { kAddedText, true };     // content Pre didn't have
    if (pre)  return { kRemovedText, false };  // content Post lost
    return {};
}
