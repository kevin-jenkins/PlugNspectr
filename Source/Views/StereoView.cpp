#include "StereoView.h"
#include "ViewCommon.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <cstring>

//==============================================================================
// StereoView
//==============================================================================
StereoView::StereoView (PostProcessor& p) : m_proc (p)
{
    m_zoom.fixY();
    m_options.setResetAction ("Clears the averages and the stereo-field trail.", [this] { reset(); });
    addAndMakeVisible (m_options);
    setInterceptsMouseClicks (true, false);
}

void StereoView::resized()
{
    m_options.place (getWidth() - ViewTheme::kPaddingMid, ViewTheme::kPaddingSmall);
}

void StereoView::reset()
{
    m_proc.resetStereo();
    m_gonio.clear();
    repaint();
}

void StereoView::consumeCapture (const CaptureChunk& cap)
{
    if (cap.n <= 0) return;
    // Keep at most a ring's worth (the processor's ring is the limit anyway).
    constexpr int kMaxPending = PostProcessor::kCaptureRingLen;
    const int n = juce::jmin (cap.n, kMaxPending);
    if (m_pendingN + n > kMaxPending)
    {
        const int drop = m_pendingN + n - kMaxPending;   // oldest first
        for (int ch = 0; ch < 4; ++ch)
            std::memmove (m_pending.getWritePointer (ch), m_pending.getReadPointer (ch) + drop,
                          (size_t) (m_pendingN - drop) * sizeof (float));
        m_pendingN -= drop;
    }
    if (m_pending.getNumSamples() < m_pendingN + n)
        m_pending.setSize (4, juce::jmax (m_pendingN + n, m_pending.getNumSamples() * 2), true, false, true);

    using P = PostProcessor;
    const int src = cap.n - n;
    m_pending.copyFrom (0, m_pendingN, cap.post, P::kCapL, src, n);
    m_pending.copyFrom (1, m_pendingN, cap.post, P::kCapR, src, n);
    m_pending.copyFrom (2, m_pendingN, cap.pre,  P::kCapL, src, n);
    m_pending.copyFrom (3, m_pendingN, cap.pre,  P::kCapR, src, n);
    m_pendingN += n;
}

void StereoView::update()
{
    m_proc.getStereo (m_st);

    m_smooth.apply (m_st.widthPre,  m_st.valid, m_dWidthPre);
    m_smooth.apply (m_st.widthPost, m_st.valid, m_dWidthPost);
    m_smooth.apply (m_st.corrPre,   m_st.valid, m_dCorrPre);
    m_smooth.apply (m_st.corrPost,  m_st.valid, m_dCorrPost);

    // The goniometer takes everything queued since the last update as one chunk.
    m_gonio.push (m_pending.getReadPointer (0), m_pending.getReadPointer (1),
                  m_pending.getReadPointer (2), m_pending.getReadPointer (3), m_pendingN);
    m_pendingN = 0;
}

float StereoView::freqToX (double hz, juce::Rectangle<float> plot) const
{
    const double t = std::log (juce::jlimit ((double) kLoHz, (double) kHiHz, hz) / kLoHz)
                   / std::log ((double) kHiHz / kLoHz);
    return plot.getX() + plot.getWidth() * (float) t;
}

// One stacked lane: log-frequency X, linear value Y, Pre dim under Post bright.
// Where a lane's low tag ("Mono", "Out of phase") is drawn, at its well's bottom left.
juce::Rectangle<int> StereoView::lowTagBox (juce::Rectangle<float> well)
{
    return { (int) well.getX() + 6, (int) well.getBottom() - 14, 140, 12 };
}

// The lane maps its own y (y, with an inset), and its x through the zoom
// (laneX): the plot draws the well, title, traces and cursor.
struct StereoView::LaneMap
{
    scope::plot::Plot lane;
    juce::Rectangle<float> plot;   // the lane's well
    bool zoomed;
    float vMin, vMax;
    // 2 px inset so a curve sitting exactly at vMin/vMax (a mono signal reads
    // correlation 1.0 and width at the floor) is drawn just inside the frame
    // instead of vanishing underneath it.
    static constexpr float kInset = 2.0f;
    float y (float v) const
    {
        const float t = juce::jlimit (0.0f, 1.0f, (v - vMin) / (vMax - vMin));
        return (plot.getBottom() - kInset) - t * (plot.getHeight() - 2.0f * kInset);
    }
    bool hasZero() const { return vMin < 0.0f && 0.0f < vMax; }
};

float StereoView::laneX (const LaneMap& m, double hz) const { return m.zoomed ? m.lane.x (hz) : freqToX (hz, m.plot); }

void StereoView::drawLane (juce::Graphics& g, juce::Rectangle<float> area, const LaneSpec& spec,
                           const std::array<float, kBins>& pre,
                           const std::array<float, kBins>& post) const
{
    const auto lane = lanePlot (area, spec.vMin, spec.vMax);
    m_laneArea[spec.legend ? 0 : 1] = area;   // the upper lane carries the key
    if (! lane.isValid()) return;
    const LaneMap m { lane, lane.rect(), lane.zoomed(), spec.vMin, spec.vMax };

    {   // "PLAIN|technical" — plain name first, engineering term after it
        const juce::String t (spec.title);
        lane.drawTitle (g, area.withHeight (13.0f), t.upToFirstOccurrenceOf ("|", false, false),
                        t.fromFirstOccurrenceOf ("|", false, false));
    }
    if (spec.legend) drawLaneKey (g, area, m.plot);
    lane.drawWell (g);
    g.setFont (m_style.tickFont);
    drawCautionZone (g, m, spec);
    drawValueGrid (g, m, spec, area);
    drawLaneTags (g, m, spec);
    drawFreqGrid (g, m);

    const double sr  = m_proc.getSampleRate() > 0.0 ? m_proc.getSampleRate() : 48000.0;
    const double binW = sr / (double) PostProcessor::kFftSize;
    const auto pts = lanePoints (m, binW, pre, post);
    const bool haveBoth = pts.post.size() > 1;
    drawLaneCurves (g, m, spec, pts);
    // once, in the lower lane (the upper carries the key), over its low tag.
    if (! spec.legend)
        m_zoom.drawNote (g, lane, { lowTagBox (m.plot).toFloat() });
    if (haveBoth && m_cursor.x >= 0.0f)
        drawLaneCursor (g, m, spec, binW, pre, post);
}

// Pre/Post key. The readout panel colour-codes the two, but the graphs
// themselves never said which trace was which.
void StereoView::drawLaneKey (juce::Graphics& g, juce::Rectangle<float> area, juce::Rectangle<float> plot) const
{
    const int ly = (int) area.getY();
    int lx = (int) plot.getRight() - 92;
    auto key = [&] (juce::Colour c, const char* label, int w)
    {
        g.setColour (c);
        g.fillRect (lx, ly + 6, 11, 2);
        g.setFont (m_style.legendFont);
        g.setColour (m_style.legendText);
        g.drawText (label, lx + 15, ly, w, 13, juce::Justification::centredLeft);
        lx += 15 + w + 6;
    };
    key (m_style.pre.withAlpha (0.85f), "Pre",  22);
    key (m_style.post,                  "Post", 28);
}

// The half of the scale that means "look at this" — side-dominant for width,
// anti-phase for correlation. Drawn as a tinted region rather than left as a
// gridline crossing, so the risk is something you see instead of compute.
void StereoView::drawCautionZone (juce::Graphics& g, const LaneMap& m, const LaneSpec& spec) const
{
    if (! m.hasZero()) return;
    const auto& plot = m.plot;
    const float y0 = m.y (0.0f);
    const auto zone = spec.cautionAbove
        ? juce::Rectangle<float> (plot.getX(), plot.getY(), plot.getWidth(), y0 - plot.getY())
        : juce::Rectangle<float> (plot.getX(), y0, plot.getWidth(), plot.getBottom() - y0);
    juce::Graphics::ScopedSaveState inWell (g);
    m.lane.clipToWell (g);
    g.setColour (m_style.legendText.withAlpha (0.05f));
    g.fillRect (zone);
}

// Horizontal gridlines + labels; `steps` chosen per lane so values are round.
void StereoView::drawValueGrid (juce::Graphics& g, const LaneMap& m, const LaneSpec& spec,
                                juce::Rectangle<float> area) const
{
    constexpr float kML = 42.0f;
    const auto& plot = m.plot;
    const juce::String unit (spec.unit);
    for (int i = 0; i <= spec.steps; ++i)
    {
        const float v  = m.vMin + (m.vMax - m.vMin) * (float) i / (float) spec.steps;
        const float gy = m.y (v);
        {
            juce::Graphics::ScopedSaveState inWell (g);
            m.lane.clipToWell (g);   // the outer lines run into the rounded corners
            g.setColour (m_style.grid);
            g.drawHorizontalLine (juce::roundToInt (gy), plot.getX(), plot.getRight());
        }
        g.setColour (m_style.tickLabel);
        g.drawText (juce::String (v, (std::abs (m.vMax - m.vMin) <= 2.5f) ? 1 : 0) + unit,
                    (int) area.getX(), juce::roundToInt (gy) - 6, (int) kML - 5, 12,
                    juce::Justification::centredRight);
    }
    // Zero is the threshold that changes the meaning on both lanes, so it must not
    // look like every other gridline.
    if (m.hasZero())
    {
        g.setColour (m_style.threshold);
        g.drawHorizontalLine (juce::roundToInt (m.y (0.0f)), plot.getX(), plot.getRight());
    }
}

// Plain-language anchors, so the scale does not need the manual to decode.
// In the axis labels' colour: dim, but readable on the well.
void StereoView::drawLaneTags (juce::Graphics& g, const LaneMap& m, const LaneSpec& spec) const
{
    const auto& plot = m.plot;
    g.setFont (m_style.legendFont);
    g.setColour (m_style.tickLabel);
    g.drawText (spec.hiTag, (int) plot.getX() + 6, (int) plot.getY() + 2,
                140, 12, juce::Justification::centredLeft);
    g.drawText (spec.loTag, lowTagBox (plot), juce::Justification::centredLeft);
    if (spec.cautionTag != nullptr && m.hasZero())
    {
        const float y0 = m.y (0.0f);
        g.setColour (m_style.legendText);
        constexpr int kTagW = 170;   // wide enough for the longest tag, unclipped
        g.drawText (spec.cautionTag, (int) plot.getRight() - (kTagW + 6),
                    spec.cautionAbove ? (int) plot.getY() + 2 : (int) y0 + 3,
                    kTagW, 12, juce::Justification::centredRight);
    }
}

// Frequency gridlines; zoomed, round ones for the range shown. The labels
// keep the font the tags set.
void StereoView::drawFreqGrid (juce::Graphics& g, const LaneMap& m) const
{
    const auto& plot = m.plot;
    std::vector<scope::plot::Tick> gridHz;
    for (double f : { 50.0, 100.0, 500.0, 1000.0, 5000.0, 10000.0 })
        gridHz.push_back ({ f, f >= 1000.0 ? juce::String (f / 1000.0, 0) + "k" : juce::String ((int) f) });
    if (m.zoomed)
        gridHz = scope::plot::frequencyTicks (m.lane.xAxis(), plot.getWidth(), 36.0f);
    for (const auto& t : gridHz)
    {
        const float gx = laneX (m, t.value);
        g.setColour (m_style.grid);
        g.drawVerticalLine (juce::roundToInt (gx), plot.getY(), plot.getBottom());
        g.setColour (m_style.tickLabel);
        g.drawText (t.label,
                    juce::roundToInt (gx) - 14, (int) plot.getBottom() + 2, 28, 11,
                    juce::Justification::centred);
    }
}

// The visible points, collected once: both the curves and the delta
// polygon are built from the same screen coordinates.
StereoView::LanePoints StereoView::lanePoints (const LaneMap& m, double binW,
                                               const std::array<float, kBins>& pre,
                                               const std::array<float, kBins>& post) const
{
    LanePoints pts;
    pts.pre.reserve ((size_t) kBins);
    pts.post.reserve ((size_t) kBins);
    for (int k = 1; k < kBins; ++k)
    {
        if (! m_st.valid[(size_t) k]) continue;
        const double f = k * binW;
        if (f < kLoHz || f > kHiHz) continue;
        const float x = laneX (m, f);
        pts.pre .push_back ({ x, m.y (pre [(size_t) k]) });
        pts.post.push_back ({ x, m.y (post[(size_t) k]) });
    }
    return pts;
}

// The traces, inside the well: the change between them filled, Pre dim
// under Post bright, and the zoom band.
void StereoView::drawLaneCurves (juce::Graphics& g, const LaneMap& m, const LaneSpec& spec, const LanePoints& pts) const
{
    auto toPath = [] (const std::vector<juce::Point<float>>& v)
    {
        juce::Path p;
        if (v.size() > 1)
        {
            p.startNewSubPath (v.front());
            for (size_t i = 1; i < v.size(); ++i) p.lineTo (v[i]);
        }
        return p;
    };

    juce::Graphics::ScopedSaveState clip (g);   // the curves' clip, closed before the cursor
    g.reduceClipRegion (m.plot.toNearestInt());
    m.lane.clipToWell (g);

    const juce::Path pPre  = toPath (pts.pre);
    const juce::Path pPost = toPath (pts.post);
    const bool haveBoth = pts.post.size() > 1;

    // Amber fill between the curves — the change the plugin made, same visual
    // language as the Spectrum tab's Pre/Post average difference.
    if (spec.fillDelta && haveBoth)
    {
        juce::Path band;
        band.startNewSubPath (pts.post.front());
        for (size_t i = 1; i < pts.post.size(); ++i) band.lineTo (pts.post[i]);
        for (size_t i = pts.pre.size(); i-- > 0; )   band.lineTo (pts.pre[i]);
        band.closeSubPath();
        g.setColour (m_style.post.withAlpha (0.10f));   // the change, in the Post colour
        g.fillPath (band);
    }

    if (pts.pre.size() > 1)
        m.lane.strokePre (g, pPre);
    if (haveBoth)
        m.lane.strokePost (g, pPost);
    m_zoom.drawBand (g, m.lane);
}

// Cursor readout: the line keeps to the well itself (drawCursorLine), and
// the dot and box are drawn whole over it. — frequency → value for both signals.
void StereoView::drawLaneCursor (juce::Graphics& g, const LaneMap& m, const LaneSpec& spec, double binW,
                                 const std::array<float, kBins>& pre,
                                 const std::array<float, kBins>& post) const
{
    const auto& plot = m.plot;
    const juce::String unit (spec.unit);
    const float cx = juce::jlimit (plot.getX(), plot.getRight(), m_cursor.x);
    const double t = (double) (cx - plot.getX()) / plot.getWidth();
    const double f = m.zoomed ? m.lane.xValueAt (cx) : (double) kLoHz * std::pow ((double) kHiHz / kLoHz, t);
    const int k = juce::jlimit (1, kBins - 1, (int) std::lround (f / binW));
    if (! m_st.valid[(size_t) k]) return;
    juce::StringArray rows;
    rows.add (ViewTheme::fmtHzCursor (f));
    rows.add ("Post " + juce::String (post[(size_t) k], 2) + unit);
    rows.add ("Pre  " + juce::String (pre [(size_t) k], 2) + unit);
    m.lane.drawCursorLine (g, cx, { { m.y (post[(size_t) k]), m_style.post } });
    m.lane.drawCursorBox (g, cx, plot.getY() + 6.0f, 104.0f, rows, m_cursor.locked, plot.getRight());
}

void StereoView::drawGonio (juce::Graphics& g, juce::Rectangle<float> area) const
{
    // Square plot, centred.
    const float d = juce::jmin (area.getWidth(), area.getHeight() - 16.0f);
    const juce::Rectangle<float> sq =
        juce::Rectangle<float> (d, d).withCentre ({ area.getCentreX(),
                                                    area.getY() + 16.0f + (area.getHeight() - 16.0f) * 0.5f });
    scope::plot::PlotGeometry geo;
    geo.marginL = geo.marginR = geo.marginT = geo.marginB = 0.0f;

    const scope::plot::Plot gonio (m_style, geo, sq, scope::plot::Axis::linear (-1.0, 1.0),
                                 scope::plot::Axis::linear (-1.0, 1.0));

    gonio.drawTitle (g, area.withHeight (13.0f), "STEREO FIELD", "goniometer");
    gonio.drawWell (g);
    drawGonioGuides (g, gonio, sq);

    if (m_gonio.fill() < 2) return;

    juce::Graphics::ScopedSaveState clip (g);
    g.reduceClipRegion (sq.toNearestInt());
    gonio.clipToWell (g);

    // Post underneath, Pre ON TOP. Everywhere else in the plugin Pre is the
    // receding background, but here that fails: Pre is usually the narrower
    // signal, so its trace sits geometrically *inside* Post's and gets buried —
    // a mono Pre is a thin vertical line hidden within a widened Post blob. No
    // amount of alpha fixes occlusion. Drawing the reference over the result
    // keeps it readable while Post still reads as the dominant shape, since it
    // is the wider and heavier stroke.
    drawGonioTrail (g, sq, m_gonio.xPost(), m_gonio.yPost(), m_style.post.withAlpha (0.80f), 1.3f);
    drawGonioTrail (g, sq, m_gonio.xPre(),  m_gonio.yPre(),  m_style.pre .withAlpha (0.85f), 1.0f);
}

// Guides: vertical = mono, diagonals = hard L / hard R; and their names.
void StereoView::drawGonioGuides (juce::Graphics& g, const scope::plot::Plot& gonio, juce::Rectangle<float> sq) const
{
    const float cx = sq.getCentreX(), cy = sq.getCentreY();
    g.setColour (m_style.grid);
    {
        juce::Graphics::ScopedSaveState inWell (g);
        gonio.clipToWell (g);   // the diagonals run into the corners
        g.drawVerticalLine (juce::roundToInt (cx), sq.getY(), sq.getBottom());
        g.drawHorizontalLine (juce::roundToInt (cy), sq.getX(), sq.getRight());
        g.drawLine (sq.getX(), sq.getY(), sq.getRight(), sq.getBottom(), 0.5f);
        g.drawLine (sq.getX(), sq.getBottom(), sq.getRight(), sq.getY(), 0.5f);
    }
    g.setFont (m_style.tickFont);
    g.setColour (m_style.tickLabel);
    g.drawText ("M", (int) cx - 8, (int) sq.getY() + 2, 16, 11, juce::Justification::centred);
    g.drawText ("L", (int) sq.getX() + 2, (int) cy - 6, 12, 11, juce::Justification::centredLeft);
    g.drawText ("R", (int) sq.getRight() - 14, (int) cy - 6, 12, 11, juce::Justification::centredRight);
}

// Continuous Lissajous trace rather than a scatter of dots: the shape of the
// trajectory is what tells Pre and Post apart, and two line traces read far
// more clearly overlaid than two interleaved point clouds.
//
// This MUST walk the ring in time order, not array order. Once the buffer has
// filled, the oldest sample sits at pos — iterating 0..fill would join
// the newest point to the oldest and draw a bogus segment straight across the
// plot at the wrap. (Harmless for dots, which is why the old code got away
// with it.) One path stroked once is also far cheaper than per-sample fills.
void StereoView::drawGonioTrail (juce::Graphics& g, juce::Rectangle<float> sq,
                                 const std::array<float, kGonioPoints>& xs,
                                 const std::array<float, kGonioPoints>& ys,
                                 juce::Colour c, float thickness) const
{
    const int count = m_gonio.fill();
    if (count < 2) return;
    const int start = m_gonio.oldest();
    const float cx = sq.getCentreX(), cy = sq.getCentreY(), half = sq.getWidth() * 0.5f;

    juce::Path p;
    for (int k = 0; k < count; ++k)
    {
        const int i = (start + k) % kGonioPoints;
        // Clamp generously, NOT to the square's edge. At +/-1 an overshooting
        // sample lands exactly on the border, so consecutive ones draw a
        // segment along it and the trace appears to smear off the graph.
        // Overshoot instead and let the clip region cut it, so a loud
        // transient leaves the square cleanly.
        const float px = cx + juce::jlimit (-3.0f, 3.0f, xs[(size_t) i] * m_gonio.scale()) * half;
        const float py = cy - juce::jlimit (-3.0f, 3.0f, ys[(size_t) i] * m_gonio.scale()) * half;
        if (k == 0) p.startNewSubPath (px, py);
        else        p.lineTo (px, py);
    }
    g.setColour (c);
    g.strokePath (p, juce::PathStrokeType (thickness, juce::PathStrokeType::curved,
                                           juce::PathStrokeType::rounded));
}

void StereoView::drawReadouts (juce::Graphics& g, juce::Rectangle<float> area) const
{
    g.setColour (m_style.readout);
    g.fillRoundedRectangle (area, m_style.panelRadius);
    g.setColour (m_style.readoutBorder);
    g.drawRoundedRectangle (area, m_style.panelRadius, 1.0f);

    const int lx = (int) area.getX() + 10;
    const int lw = (int) area.getWidth() - 20;
    int y = (int) area.getY() + 8;

    // A Post value past its limit is bold, in the warning colour, with the
    // limit in words right under it: a finding, not a colour cue.
    auto row = [&] (const juce::String& label, const juce::String& pre,
                    const juce::String& post, const char* limit)
    {
        const bool past = limit != nullptr;
        g.setFont (m_style.legendFont);
        g.setColour (m_style.legendText);
        g.drawText (label, lx, y, lw / 3, 14, juce::Justification::centredLeft);
        g.drawText (pre,  lx + lw / 3,     y, lw / 3, 14, juce::Justification::centredRight);
        g.setColour (past ? m_style.warn : m_style.post);
        if (past) g.setFont (m_style.legendFont.boldened());
        g.drawText (post, lx + lw * 2 / 3, y, lw / 3, 14, juce::Justification::centredRight);
        if (past)
        {
            g.setFont (m_style.legendFont);
            g.drawText (juce::String::fromUTF8 ("\xc2\xb7 ") + limit,
                        lx + lw / 3, y + 13, lw * 2 / 3, 12, juce::Justification::centredRight);
            y += 12;
        }
        y += 17;
    };

    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawText ("PRE",  lx + lw / 3,     y, lw / 3, 12, juce::Justification::centredRight);
    g.setColour (m_style.post);
    g.drawText ("POST", lx + lw * 2 / 3, y, lw / 3, 12, juce::Justification::centredRight);
    y += 16;

    auto dbStr = [] (float v) { return (v <= PostProcessor::kStereoFloorDb + 0.01f)
                                       ? juce::String ("mono") : juce::String (v, 1) + " dB"; };

    row ("Width", dbStr (m_st.bbWidthPre), dbStr (m_st.bbWidthPost), nullptr);
    row ("Phase", juce::String (m_st.bbCorrPre, 2), juce::String (m_st.bbCorrPost, 2),
         m_st.bbCorrPost < 0.0f ? "below 0" : nullptr);
    // Mono-sum loss: how much level disappears when summed. Flagged once it bites.
    row ("In mono", juce::String (m_st.monoLossPre, 1) + " dB",
                  juce::String (m_st.monoLossPost, 1) + " dB",
         m_st.monoLossPost < -3.0f ? "below -3 dB" : nullptr);
}

void StereoView::paint (juce::Graphics& g)
{
    auto b = getLocalBounds().toFloat().reduced (8.0f, 6.0f);

    // Right column: goniometer above the readouts. Left: the two stacked lanes.
    constexpr float kRightW = 250.0f, kGap = 8.0f;
    const float rightW = juce::jmin (kRightW, b.getWidth() * 0.34f);
    auto right = b.removeFromRight (rightW);
    b.removeFromRight (kGap);
    auto left = b;
    // Leave room for the reset button on the first lane's title row.
    left.removeFromTop (2.0f);

    // -40..+10 dB in 5 steps and -1..+1 in 4 give round axis labels.
    const float laneH = (left.getHeight() - kGap) * 0.5f;
    static constexpr LaneSpec kWidthLane {
        "STEREO WIDTH|side vs mid",
        PostProcessor::kStereoFloorDb, 10.0f, " dB", 5, true,
        // "SIDE" not "WIDE": the axis is the Side/Mid ratio, so the top of the
        // scale is side-dominant. "WIDE" also read as desirable while sitting
        // inside the amber caution zone, which argued against the shading.
        // No caution tag — the top label covers it, and the width curve rises
        // through the corner where one would sit.
        "MONO", "SIDE", true, nullptr, true
    };
    static constexpr LaneSpec kCorrLane {
        "MONO SAFETY|correlation",
        -1.0f, 1.0f, "", 4, false,
        "ANTI-PHASE", "IN PHASE", false, "CANCELS IN MONO", false
    };

    drawLane (g, left.removeFromTop (laneH), kWidthLane, m_dWidthPre, m_dWidthPost);
    left.removeFromTop (kGap);
    drawLane (g, left, kCorrLane, m_dCorrPre, m_dCorrPost);

    // Goniometer gets a square slot so it doesn't float in a tall column.
    auto gonio = right.removeFromTop (juce::jmin (right.getWidth() + 16.0f,
                                                  right.getHeight() - 110.0f));
    drawGonio (g, gonio);
    drawReadouts (g, right.removeFromTop (102.0f));   // the table, with room for two limits in words

    // Mono source: the curves are meaningless, so say so plainly.
    if (! m_st.stereoSource)
    {
        g.setColour (m_style.scrim.withMultipliedAlpha (0.72f));
        g.fillRect (getLocalBounds());
        g.setFont (m_style.messageFont);
        g.setColour (m_style.legendText);
        g.drawText ("Stereo analysis needs a stereo track",
                    getLocalBounds().reduced (20), juce::Justification::centred);
    }
}

void StereoView::mouseMove (const juce::MouseEvent& e)
{
    if (m_cursor.move (e.position, true)) repaint();
}

void StereoView::mouseExit (const juce::MouseEvent&)
{
    if (m_cursor.exit()) repaint();
}

void StereoView::mouseDown (const juce::MouseEvent& e)
{
    m_pressLane = laneAt (e.position);
    if (m_pressLane >= 0)
        m_zoom.down (e.position, lanePlot (m_laneArea[(size_t) m_pressLane], 0.0f, 1.0f));
    // The second press of a double-click is mouseDoubleClick's.
    if (e.getNumberOfClicks() < 2 && m_cursor.down (e.position, true)) repaint();
}

void StereoView::mouseDrag (const juce::MouseEvent& e)
{
    if (! m_zoom.drag (e.position)) return;
    if (m_zoom.started()) m_cursor.cancelDown();   // a drag, not a click
    repaint();
}

void StereoView::mouseUp (const juce::MouseEvent& e)
{
    const int i = std::exchange (m_pressLane, -1);   // the band is clipped to the lane it started in
    if (i < 0) return;
    const auto before = lanePlot (m_laneArea[0], 0.0f, 1.0f);   // the lanes share x: the cursor's
    if (! m_zoom.up (e.position, lanePlot (m_laneArea[(size_t) i], 0.0f, 1.0f))) return;
    m_lockedX.keep (m_cursor.x, m_cursor.locked, before, lanePlot (m_laneArea[0], 0.0f, 1.0f));
    repaint();
}

void StereoView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const int i = laneAt (e.position);
    if (i < 0) return;
    const auto before = lanePlot (m_laneArea[0], 0.0f, 1.0f);
    if (! m_zoom.wheel (e.position, w, lanePlot (m_laneArea[(size_t) i], 0.0f, 1.0f))) return;
    m_lockedX.keep (m_cursor.x, m_cursor.locked, before, lanePlot (m_laneArea[0], 0.0f, 1.0f));
    repaint();
}

void StereoView::mouseDoubleClick (const juce::MouseEvent& e)
{
    m_cursor.cancelDown();   // its first press was no click: the lock stays as it was
    const auto before = lanePlot (m_laneArea[0], 0.0f, 1.0f);
    if (const int i = laneAt (e.position); i >= 0 && m_zoom.doubleClick (e.position, lanePlot (m_laneArea[(size_t) i], 0.0f, 1.0f)))
        m_lockedX.keep (m_cursor.x, m_cursor.locked, before, lanePlot (m_laneArea[0], 0.0f, 1.0f));
    repaint();
}

// A lane's plot; the value range only matters to drawing (the zoom leaves it).
scope::plot::Plot StereoView::lanePlot (juce::Rectangle<float> area, float vMin, float vMax) const
{
    scope::plot::PlotGeometry geo;
    geo.marginL = 42.0f; geo.marginR = 10.0f; geo.marginT = 16.0f; geo.marginB = 16.0f;
    return { m_style, geo, area, m_zoom.x (scope::plot::Axis::frequency()), scope::plot::Axis::linear (vMin, vMax) };
}

int StereoView::laneAt (juce::Point<float> p) const
{
    for (int i = 0; i < 2; ++i)
        if (! m_laneArea[(size_t) i].isEmpty() && m_laneArea[(size_t) i].contains (p)) return i;
    return -1;
}

ViewTheme::Summary StereoView::summary() const
{
    if (! m_st.stereoSource)
        return { "This track is mono  -  there is no stereo image to compare." };

    const float floor = PostProcessor::kStereoFloorDb + 0.01f;
    juce::String s, hero;
    const bool preMono = m_st.bbWidthPre <= floor, postMono = m_st.bbWidthPost <= floor;
    if (preMono && postMono)
        s = "Both sides identical (mono)";
    else if (preMono)                 // no side at all going in: a dB difference to the floor means nothing
        s = "Turns a mono signal into stereo";
    else if (postMono)
        s = "Collapses the stereo image to mono";
    else
    {
        const float d = m_st.bbWidthPost - m_st.bbWidthPre;
        hero = ViewTheme::fmtSigned (d);
        s = std::abs (d) < 1.0f ? juce::String ("Stereo width unchanged")
          : juce::String (d > 0.0f ? "Wider by " : "Narrower by ") + juce::String (std::abs (d), 1) + " dB";
    }

    const float monoDrop = m_st.monoLossPre - m_st.monoLossPost;   // extra dB lost when summed
    if (m_st.bbCorrPost < 0.0f || (m_st.monoLossPost < -3.0f && monoDrop > 1.0f))
        return { s + "  -  careful: loses " + juce::String (-m_st.monoLossPost, 1)
                   + " dB when played in mono", true, "Width change", hero, hero.isEmpty() ? "" : "dB" };
    return { s + "  -  safe in mono", false, "Width change", hero, hero.isEmpty() ? "" : "dB" };
}

//==============================================================================
scope::exporting::Table StereoView::exportTable() const
{
    scope::exporting::Table t;
    const double sr = m_proc.getSampleRate() > 0.0 ? m_proc.getSampleRate() : 48000.0;
    const double binW = sr / PostProcessor::kFftSize;
    t.settings = { { "Sample rate (Hz)", juce::String (sr, 0) },
                   { "Stereo source", m_st.stereoSource ? "yes" : "no" },
                   { "Broadband width Pre / Post (dB)", juce::String (m_st.bbWidthPre, 1) + " / " + juce::String (m_st.bbWidthPost, 1) },
                   { "Broadband correlation Pre / Post", juce::String (m_st.bbCorrPre, 2) + " / " + juce::String (m_st.bbCorrPost, 2) } };
    t.xName = "Frequency (Hz)";
    if (! m_st.stereoSource) return t;   // a mono track: drawn as a note, not curves
    std::vector<int> bins;
    for (int k = 1; k < kBins; ++k)
    {
        const double f = k * binW;
        if (f < kLoHz || f > kHiHz) continue;
        bins.push_back (k);
        t.x.push_back (f);
    }
    auto column = [&] (const juce::String& name, const std::array<float, kBins>& a)
    {
        auto& c = t.add (name).values;
        for (size_t i = 0; i < bins.size(); ++i)
            if (m_st.valid[(size_t) bins[i]]) c[i] = a[(size_t) bins[i]];
    };
    column ("Pre width (dB)",     m_dWidthPre);
    column ("Post width (dB)",    m_dWidthPost);
    column ("Pre correlation",    m_dCorrPre);
    column ("Post correlation",   m_dCorrPost);
    return t;
}
