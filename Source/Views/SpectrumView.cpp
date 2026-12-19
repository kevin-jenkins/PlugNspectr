#include "SpectrumView.h"
#include "ChannelSilentText.h"

#include <algorithm>
#include <cmath>

// A marker's or the hover's frequency: kHz to one place, whole Hz below.
static juce::String markerHz (float f)
{
    return f >= 1000.0f ? juce::String (f / 1000.0f, 1) + " kHz" : juce::String (juce::roundToInt (f)) + " Hz";
}

// A curve (or dot) on the floor or the top, or on a zoom's edge, keeps half
// its width inside the well; past a zoomed edge the well clips it.
static float keepInWell (const scope::plot::Plot& plot, float db, float width)
{
    const auto& ya = plot.yAxis();
    const float y = plot.y (db);
    return db >= juce::jmin (ya.lo, ya.hi) && db <= juce::jmax (ya.lo, ya.hi) ? plot.yInWell (y, width) : y;
}

//==============================================================================
// SpectrumView
//==============================================================================
SpectrumView::SpectrumView (PostProcessor& p) : m_proc (p)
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
    m_toneBands = {};
    ++m_resetGen;   // the change pill's held sides start over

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
    m_options.place (getWidth() - ViewTheme::kPaddingMid, ViewTheme::kPaddingSmall);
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
    m_hasPreRef = mode != PostProcessor::ChanLR;

    // A different analysis channel is a different signal: start the averages
    // over instead of blending two channels' readings into one headline. The
    // processor has already dropped the old channel's spectra, and the long
    // averages restart from zero rather than from a frame of the old channel:
    // Pre and Post then build up together, so their ratio - all the headline
    // reads - is right from the first fresh frame.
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

    const auto step = m_activity.step (scope::ToneActivity::loudest (m_rawPost.data(), PostProcessor::kNumSpecBins));
    if (step.silenceReset) m_markers.clear();
    if (step.markersDue)   pickMarkers();
    if (m_activity.warmedUp()) m_markers.glide();
    m_markers.fade();
    readToneBands();
}

// The headline's bands for this frame, read only when the headline would
// show them: the edges' hysteresis moves once per frame, not per reading.
void SpectrumView::readToneBands()
{
    const double sr = m_proc.getSampleRate();
    if (m_proc.isChannelSilent() || ! m_activity.warmedUp() || sr <= 0.0) return;
    m_toneBands = scope::analysis::toneBands (m_curves.avgPre.data(), m_curves.avgPost.data(),
                                              m_hasPreRef ? m_curves.avgPreRef.data() : nullptr,
                                              PostProcessor::kNumSpecBins, sr / PostProcessor::kFftSize, &m_toneEdge);
}

// Spaced on screen, as the plot places the bins now.
void SpectrumView::pickMarkers()
{
    const double sr   = m_proc.getSampleRate();
    const float  binW = (sr > 0.0) ? (float) (sr / PostProcessor::kFftSize) : 1.0f;
    const auto   p    = plot();
    m_markers.pick (m_curves.avgPre, m_curves.avgPost, binW, kMinFreq, kMaxFreq,
                    [&] (int k) -> float { return p.x ((float) k * binW); });
}

void SpectrumView::paint (juce::Graphics& g)
{
    // The shared plot component maps both axes and draws the well and grid.
    const auto plot = this->plot();

    // ── Background, well and dotted grid (the shared plot component) ─────
    g.fillAll (m_style.background);
    plot.drawWell (g);
    drawGrid (g, plot);

    // ── Spectra ───────────────────────────────────────────────────────────
    const double sr = m_proc.getSampleRate();
    if (sr <= 0.0) { m_hoverPill = {}; m_zoom.drawNote (g, plot); return; }   // zoomed, still said

    const float binW = (float) (sr / PostProcessor::kFftSize);

    // Clip all curve drawing to the plot area so glow strokes don't bleed
    // into the frequency-label strip below or the margins around the plot.
    g.saveState();
    g.reduceClipRegion (plot.rect().toNearestInt());
    plot.clipToWell (g);   // the rounded well's corners; zoomed, past the ends too
    drawSpectra (g, plot, binW);
    if (m_showAvg)
        drawAverages (g, plot, binW);
    m_zoom.drawBand (g, plot);
    g.restoreState();   // end plot-area clip

    drawMarkers (g, plot, binW);
    const auto legendRect = drawLegend (g, plot);

    auto keepClear = m_markerBoxes;   // the zoom note keeps clear of the markers, under the hairline's tooltip
    keepClear.push_back (legendRect);
    m_zoom.drawNote (g, plot, keepClear);

    drawHover (g, plot, binW, legendRect);
}

// The grid: zoomed, round ticks for the range shown.
void SpectrumView::drawGrid (juce::Graphics& g, const scope::plot::Plot& plot) const
{
    const float pw = plot.rect().getWidth();
    if (plot.xAxis().clamp)
        plot.drawXGrid (g, scope::plot::fixedTicks ({ 30, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 }, true));
    else
        plot.drawXGrid (g, scope::plot::frequencyTicks (plot.xAxis(), pw, 36.0f));
    if (plot.yAxis().clamp)
    {
        std::vector<scope::plot::Tick> dbTicks;
        for (double db : { +12.0, +6.0, 0.0, -6.0, -12.0, -24.0, -36.0, -48.0, -60.0, -72.0, -90.0 })
            dbTicks.push_back ({ db, scope::plot::valueLabel (db, 6.0, true) });
        plot.drawYGrid (g, dbTicks);
    }
    else
        plot.drawYGrid (g, scope::plot::linearTicks (plot.yAxis(), 8));
}

// Pre and Post as they are now: Post a subtle fill then its line, Pre a
// fainter fill and a thin ghosted line.
void SpectrumView::drawSpectra (juce::Graphics& g, const scope::plot::Plot& plot, float binW) const
{
    auto freqToX = [&] (float f) -> float { return plot.x (f); };
    auto keepIn  = [&] (float db, float width) -> float { return keepInWell (plot, db, width); };

    // Build paths for PRE and POST
    juce::Path prePath, postPath;
    bool preStarted = false, postStarted = false;

    for (int k = 1; k < PostProcessor::kNumSpecBins; ++k)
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
}

// The long-term averages (5-bin smoothed rolling average), with the gap
// between them filled.
void SpectrumView::drawAverages (juce::Graphics& g, const scope::plot::Plot& plot, float binW) const
{
    auto freqToX = [&] (float f) -> float { return plot.x (f); };
    auto keepIn  = [&] (float db, float width) -> float { return keepInWell (plot, db, width); };
    constexpr float kAvgStroke = 1.5f;

    std::vector<juce::Point<float>> postPts, prePts;
    postPts.reserve (PostProcessor::kNumSpecBins);
    prePts .reserve (PostProcessor::kNumSpecBins);

    auto collectAvg = [&] (
        const std::array<float, PostProcessor::kNumSpecBins>& avgBuf,
        std::vector<juce::Point<float>>& pts)
    {
        for (int k = 1; k < PostProcessor::kNumSpecBins; ++k)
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

namespace
{
constexpr float kMarkerLabelH = 16.0f;
constexpr float kMarkerStem   = 28.0f;
constexpr float kMarkerDotR   = 3.0f;
}

// The markers that can be drawn, left to right: each one's place, its dot
// on the Post average line, and its pill's label and width.
std::vector<SpectrumView::MarkerLayout> SpectrumView::markerLayout (const scope::plot::Plot& plot, float binW) const
{
    const juce::Font pillFont = m_style.legendFont;
    std::vector<MarkerLayout> layout;
    layout.reserve (m_markers.markers().size());

    for (auto& mk : m_markers.markers())
    {
        if (mk.displayBin < 1.0f) continue;
        const int dispBin = juce::roundToInt (mk.displayBin);
        if (dispBin < 1 || dispBin >= PostProcessor::kNumSpecBins) continue;
        const float displayFreq = mk.displayBin * binW;
        if (displayFreq < kMinFreq || displayFreq > kMaxFreq) continue;

        const float x = plot.x (displayFreq);

        // Dot Y: on the Post average line, smoothed as it is drawn
        const int cBin = juce::jlimit (1, PostProcessor::kNumSpecBins - 1, dispBin);
        const float dotY = keepInWell (plot, juce::jlimit (kMinDb, kMaxDb, magToDb (smoothedAvg (m_curves.avgPost, cBin))), 6.0f);   // whole, on the floor too
        if (plot.zoomed() && ! plot.contains ({ x, dotY })) continue;   // zoomed away from it

        juce::String lbl = markerHz (displayFreq);
        // Boost markers get a "↑" indicator and a slightly wider pill
        if (mk.isBoost)
            lbl += juce::String (juce::CharPointer_UTF8 (" \xe2\x86\x91"));
        // 1.x's fixed widths, wider only when the style's font needs it.
        const float markerPillW = juce::jmax (mk.isBoost ? 63.0f : 52.0f, ViewTheme::textWidth (pillFont, lbl) + 8.0f);
        layout.push_back ({ x, dotY, mk.alpha, markerPillW, lbl });
    }

    std::sort (layout.begin(), layout.end(),
               [] (const MarkerLayout& a, const MarkerLayout& b) { return a.x < b.x; });
    return layout;
}

// The fluctuation peak markers, once warmed up; each one's pill, stem and
// dot go in m_markerBoxes, which the zoomed note keeps clear of.
void SpectrumView::drawMarkers (juce::Graphics& g, const scope::plot::Plot& plot, float binW)
{
    m_markerBoxes.clear();
    if (! m_activity.warmedUp() || m_markers.markers().empty()) return;

    // Two-row stagger: row 0 = normal stem, row 1 = stem extended by 16px.
    // If a label would conflict in both rows, the marker is dropped entirely.
    float row0Right = -1e9f, row1Right = -1e9f;   // rightmost right-edge of placed labels
    for (auto& mk : markerLayout (plot, binW))
    {
        const float lLeft  = mk.x - mk.pillW * 0.5f;
        const float lRight = mk.x + mk.pillW * 0.5f;

        int row = -1;
        if (lLeft >= row0Right + 3.0f)      { row = 0; row0Right = lRight; }
        else if (lLeft >= row1Right + 3.0f) { row = 1; row1Right = lRight; }
        if (row < 0) continue;   // no valid row — drop
        m_markerBoxes.push_back (drawMarker (g, mk, row));
    }
}

// One marker: its stem, its dot and its pill. Returns what it covers.
juce::Rectangle<float> SpectrumView::drawMarker (juce::Graphics& g, const MarkerLayout& mk, int row) const
{
    constexpr float kRow1Extra = 16.0f;
    const juce::Colour kPillBg   = m_style.postAverage;
    const juce::Colour kPillText = m_style.well;   // the well's colour, cut out of the pill
    const float labelH = kMarkerLabelH, stemLen = kMarkerStem, dotR = kMarkerDotR;
    const float pw2      = mk.pillW;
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
    const auto covers = pill.getUnion ({ cx - dotR * 2.0f, dotY - dotR * 2.0f, dotR * 4.0f, dotR * 4.0f });
    g.setColour (kPillBg.withAlpha (alpha));
    g.fillRoundedRectangle (pill, 3.0f);
    g.setFont (m_style.legendFont);
    g.setColour (kPillText.withAlpha (alpha));
    g.drawText (mk.label, pill.toNearestInt(), juce::Justification::centred);
    return covers;
}

// The legend, top right; drawn before the hairline so its tooltip is on top.
juce::Rectangle<float> SpectrumView::drawLegend (juce::Graphics& g, const scope::plot::Plot& plot) const
{
    g.setFont (m_style.legendFont);
    constexpr float sw = 8.0f, sh = 8.0f, rowH = 13.0f;
    constexpr float kLegendW = 88.0f;
    constexpr float kCtrlBottom = (float) (ViewTheme::kPaddingSmall + ViewTheme::kButtonHeight);
    const int   legendRows  = m_showAvg ? 4 : 2;
    const float legendH     = (float) legendRows * rowH + (float) (ViewTheme::kPaddingSmall * 2);
    const float legendPanelR = (float) getWidth() - (float) ViewTheme::kPaddingMid;
    const float legendPanelT = kCtrlBottom + 8.0f;
    const float legendPanelL = legendPanelR - kLegendW;
    const juce::Rectangle<float> legendRect { legendPanelL, legendPanelT, kLegendW, legendH };
    plot.drawFrostedPanel (g, legendRect);

    {
        const float lx = legendPanelL + (float) ViewTheme::kPaddingSmall;
        const float ly = legendPanelT + (float) ViewTheme::kPaddingSmall;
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
    return legendRect;
}

namespace
{
// The hover tooltip's layout.
constexpr float kTipPad     = 6.0f;
constexpr float kTipLineH   = 12.0f;
constexpr float kTipLineGap = 13.0f;
constexpr float kPillPadX   = 8.0f;
constexpr float kPillPadY   = 2.0f;
}

// The frequency hairline and its tooltip, drawn last so they're on top.
void SpectrumView::drawHover (juce::Graphics& g, const scope::plot::Plot& plot, float binW, juce::Rectangle<float> legendRect)
{
    const float px = plot.rect().getX(), pw = plot.rect().getWidth();
    const bool showHair = (m_mouseInPlot || m_mouseLocked)
                          && m_mouseX >= px && m_mouseX <= px + pw;
    if (! showHair) { m_hoverPill = {}; m_pillKey = {}; return; }   // the next hover starts afresh

    const float hx = m_mouseX;
    drawHairline (g, plot, hx);

    // Find magnitude at hairline for PRE and POST
    const float hFreq = (float) plot.xValueAt (hx);
    const int   hBin  = juce::jlimit (1,
                            PostProcessor::kNumSpecBins - 1,
                            juce::roundToInt (hFreq / binW));
    const auto  levels = hoverLevels (hBin);

    // Intersection dots on each curve
    drawHoverDot (g, plot, hx, levels.postDb, m_style.post);
    drawHoverDot (g, plot, hx, levels.preDb,  m_style.pre);

    readHoverPill (hBin, levels);
    const auto text = hoverText (hFreq, levels);
    drawHoverTip (g, plot, tipBox (plot, hx, text, legendRect), text);
}

// Hairline — teal glow. In a rounded well it keeps inside it: clipped,
// and centred on the last column at the right edge.
void SpectrumView::drawHairline (juce::Graphics& g, const scope::plot::Plot& plot, float hx) const
{
    const float px = plot.rect().getX(), py = plot.rect().getY();
    const float pw = plot.rect().getWidth(), ph = plot.rect().getHeight();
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

void SpectrumView::drawHoverDot (juce::Graphics& g, const scope::plot::Plot& plot, float hx, float dotDb, juce::Colour colour) const
{
    const float py = plot.rect().getY(), ph = plot.rect().getHeight();
    const float cy = juce::jlimit (py, py + ph, keepInWell (plot, juce::jlimit (kMinDb, kMaxDb, dotDb), 10.0f));   // its glow whole too
    g.setColour (colour.withAlpha (0.30f));
    g.fillEllipse (hx - 5.0f, cy - 5.0f, 10.0f, 10.0f);
    g.setColour (colour);
    g.fillEllipse (hx - 3.0f, cy - 3.0f, 6.0f, 6.0f);
}

// The change pill: up (Post's colour) or down (the gain-change colour).
// Held for this place in this signal; read again on a new frame only,
// so repaints between frames don't count as readings.
void SpectrumView::readHoverPill (int hBin, const HoverLevels& levels)
{
    if (const PillKey key { hBin, m_showAvg, m_lastChannelMode, m_resetGen }; ! (key == m_pillKey))
    {
        m_pillKey = key; m_presence = {}; m_pillFrame = -1;
    }
    if (m_pillFrame != m_frameGen)
    {
        m_hoverPill = changePill (levels.preDb, levels.postDb, m_presence);
        m_pillFrame = m_frameGen;
    }
}

// The tooltip's lines: the frequency, Post and Pre, and the change pill.
SpectrumView::HoverText SpectrumView::hoverText (float hFreq, const HoverLevels& levels) const
{
    auto fmtDb = [] (float db, bool valid) -> juce::String {
        if (!valid) return "---";
        return ViewTheme::fmtDb (db);
    };
    const bool postValid = (levels.postDb > kValidFloorDb);
    const bool preValid  = (levels.preDb  > kValidFloorDb);
    const auto pill = m_hoverPill;
    HoverText t;
    t.freq  = markerHz (hFreq);
    t.post  = "Post: " + fmtDb (levels.postDb, postValid);
    t.pre   = "Pre:  " + fmtDb (levels.preDb,  preValid);
    t.delta = pill.text;
    t.pillColour = pill.up ? m_style.post : m_style.gainChange;
    return t;
}

float SpectrumView::tipTextWidth (const juce::String& s) const { return ViewTheme::textWidthExact (m_style.cursorFont, s); }

float SpectrumView::pillWidth (const HoverText& t) const
{
    return t.delta.isNotEmpty() ? tipTextWidth (t.delta) + kPillPadX * 2.0f : 0.0f;
}

// The tooltip's box. Position tooltip: try right of hairline, then left,
// then below legend.
SpectrumView::TipBox SpectrumView::tipBox (const scope::plot::Plot& plot, float hx, const HoverText& t,
                                           juce::Rectangle<float> legendRect) const
{
    const float px = plot.rect().getX(), py = plot.rect().getY(), pw = plot.rect().getWidth();
    const bool showPill = t.delta.isNotEmpty();
    const float freqLineW  = tipTextWidth (t.freq);
    const float postLineW  = tipTextWidth (t.post) + (showPill ? 6.0f + pillWidth (t) : 0.0f);
    const float preLineW   = tipTextWidth (t.pre);
    TipBox b;
    b.contentW = juce::jmax (freqLineW, postLineW, preLineW);
    b.w        = b.contentW + kTipPad * 2.0f;
    b.h        = kTipPad + kTipLineH + kTipLineGap + kTipLineH + kTipPad;

    const float tty0 = py + 6.0f;
    auto tooltipOverlapsLegend = [&] (float tx) {
        return juce::Rectangle<float> (tx, tty0, b.w, b.h)
                   .intersects (legendRect);
    };
    b.x = hx + 8.0f;
    if (b.x + b.w > px + pw || tooltipOverlapsLegend (b.x))
        b.x = hx - b.w - 8.0f;
    b.y = tty0;
    if (tooltipOverlapsLegend (b.x))
        b.y = legendRect.getBottom() + 4.0f;
    return b;
}

// Floating tooltip — freq + PRE + POST dB + delta pill
void SpectrumView::drawHoverTip (juce::Graphics& g, const scope::plot::Plot& plot, const TipBox& b, const HoverText& t) const
{
    plot.drawFrostedPanel (g, { b.x, b.y, b.w, b.h });

    g.setFont (m_style.cursorFont);
    auto line = [&] (const juce::String& s, float y)
    {
        g.drawText (s,
                    juce::roundToInt (b.x + kTipPad), juce::roundToInt (y),
                    juce::roundToInt (b.contentW), juce::roundToInt (kTipLineH),
                    juce::Justification::centredLeft);
    };

    // Frequency label
    g.setColour (m_style.cursorText);
    line (t.freq, b.y + kTipPad);

    // Post dB value
    const float postLineY = b.y + kTipPad + kTipLineGap;
    g.setColour (m_style.post);
    line (t.post, postLineY);

    // Delta pill — right of Post value, vertically centred on Post line
    if (t.delta.isNotEmpty())
        drawChangePill (g, t, b.x + kTipPad + tipTextWidth (t.post) + 6.0f, postLineY);

    // Pre dB value
    g.setColour (m_style.pre.withAlpha (0.9f));
    line (t.pre, postLineY + kTipLineGap);
}

void SpectrumView::drawChangePill (juce::Graphics& g, const HoverText& t, float pillX, float postLineY) const
{
    const float pillH = kTipLineH + kPillPadY * 2.0f;
    const float pillY = postLineY + (kTipLineH - pillH) * 0.5f;
    const juce::Rectangle<float> pillRect (pillX, pillY, pillWidth (t), pillH);
    const float pillRadius = pillH * 0.5f;

    g.setColour (t.pillColour.withAlpha (0.20f));
    g.fillRoundedRectangle (pillRect, pillRadius);
    g.setColour (t.pillColour.withAlpha (0.70f));
    g.drawRoundedRectangle (pillRect, pillRadius, 1.0f);
    g.setColour (t.pillColour);
    g.drawText (t.delta, pillRect.toNearestInt(), juce::Justification::centred);
}

ViewTheme::Summary SpectrumView::summary() const
{
    if (m_proc.isChannelSilent())   // Side of a mono track, say
        return { scope::channelSilentText (m_proc.getChannelMode()) };

    if (! m_activity.warmedUp())
        return { "Play some audio  -  this compares the tone going in with the tone coming out." };

    if (m_proc.getSampleRate() <= 0.0) return {};

    const auto& bands = m_toneBands;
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
            parts.add (juce::String (b.name) + " " + ViewTheme::fmtDb (b.changeDb));
        if (std::abs (b.changeDb) > std::abs (biggest)) biggest = b.changeDb;
    }

    // Bands where Pre had (next to) nothing in this channel: the plugin
    // created the content, so there is no tone to compare.
    // Only ever set off L+R (toneBands needs Pre's L+R to call a band added
    // or too quiet), so the mode here is Side, L or R.
    const int mode = m_lastChannelMode;
    const juce::String chan = mode == PostProcessor::ChanSide ? "Side"
                            : mode == PostProcessor::ChanL    ? "L" : "R";
    juce::String addedText;
    if (! added.isEmpty())
        addedText = mode == PostProcessor::ChanSide
                  ? "Creates Side content in " + added.joinIntoString (", ") + "  -  panning or widening"
                  : "Creates content on " + chan + " in " + added.joinIntoString (", ");

    // Hero: the biggest real change; blank when only added content is left.
    const juce::String hero = anyValid ? ViewTheme::fmtSigned (biggest) : juce::String();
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
scope::exporting::Table SpectrumView::exportTable() const
{
    scope::exporting::Table t;
    const double sr = m_proc.getSampleRate();
    if (sr <= 0.0) return t;
    const double binW = sr / PostProcessor::kFftSize;
    t.settings = { { "FFT size", juce::String (PostProcessor::kFftSize) },
                   { "Sample rate (Hz)", juce::String (sr, 0) },
                   { "Smoothing", smoothingName() } };
    t.xName = "Frequency (Hz)";
    std::vector<int> bins;
    for (int k = 1; k < PostProcessor::kNumSpecBins; ++k)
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
float SpectrumView::smoothedAvg (const std::array<float, PostProcessor::kNumSpecBins>& avg, int bin)
{
    float sum = 0.0f;
    int   cnt = 0;
    for (int j = bin - kAvgSmoothHalf; j <= bin + kAvgSmoothHalf; ++j)
        if (j >= 1 && j < PostProcessor::kNumSpecBins)
            { sum += avg[(size_t) j]; ++cnt; }
    return cnt > 0 ? sum / (float) cnt : avg[(size_t) bin];
}

SpectrumView::HoverLevels SpectrumView::hoverLevels (int bin) const
{
    bin = juce::jlimit (1, PostProcessor::kNumSpecBins - 1, bin);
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
