#include "NullView.h"
#include "ChannelSilentText.h"
#include "NullHeadline.h"
#include "../PnsPowerColumns.h"

#include <cmath>

namespace
{
constexpr double kLoHz = 20.0, kHiHz = 20000.0;

float freqToX (double f, juce::Rectangle<float> r)
{
    const double t = std::log10 (juce::jlimit (kLoHz, kHiHz, f) / kLoHz) / std::log10 (kHiHz / kLoHz);
    return r.getX() + (float) t * r.getWidth();
}
double xToFreq (float x, juce::Rectangle<float> r)
{
    const double t = juce::jlimit (0.0, 1.0, (double) ((x - r.getX()) / r.getWidth()));
    return kLoHz * std::pow (kHiHz / kLoHz, t);
}
} // namespace

NullView::NullView (PlugNspectrPostProcessor& p) : m_proc (p)
{
    m_listenBtn.onClick = [this] { if (onListenChanged) onListenChanged(); repaint(); };
    addAndMakeVisible (m_listenBtn);

    m_resetBtn.setTooltip ("Restart the average, for example after changing the plugin's settings");
    m_resetBtn.onClick = [this] { m_proc.resetNull(); };
    addAndMakeVisible (m_resetBtn);
}

void NullView::resized()
{
    m_listenBtn.setBounds (getWidth() - 166, PnsTheme::kPaddingSmall, 154, PnsTheme::kButtonHeight);
    m_resetBtn .setBounds (getWidth() - 166 - 90, PnsTheme::kPaddingSmall, 84, PnsTheme::kButtonHeight);
}

void NullView::update()
{
    const auto noteWas = listenNote();
    m_proc.getNull (m_res);
    settleDepth();
    if (listenNote() != noteWas) repaint (noteArea());
}

juce::String NullView::listenNote() const
{
    return showing() ? pns::nullListenNote (m_shownDepth) : juce::String();
}

juce::Rectangle<int> NullView::noteArea() const
{
    const int left = PnsTheme::kPaddingSmall + 4;
    return { left, PnsTheme::kPaddingSmall, juce::jmax (0, m_resetBtn.getX() - 8 - left), PnsTheme::kButtonHeight };
}

juce::Rectangle<float> NullView::plotArea() const
{
    auto a = getLocalBounds().toFloat().reduced (8.0f);
    a.removeFromTop ((float) PnsTheme::kButtonHeight + 4.0f + 16.0f);
    constexpr float kML = 44.0f, kMR = 12.0f, kMB = 20.0f;
    return { a.getX() + kML, a.getY(), a.getWidth() - kML - kMR, a.getHeight() - kMB };
}

void NullView::mouseMove (const juce::MouseEvent& e) { if (m_cursor.move (e.position, plotArea().contains (e.position))) repaint(); }
void NullView::mouseExit (const juce::MouseEvent&)   { if (m_cursor.exit()) repaint(); }
void NullView::mouseDown (const juce::MouseEvent& e)
{
    m_zoom.down (e.position, nullPlot());
    // The second press of a double-click is mouseDoubleClick's.
    if (e.getNumberOfClicks() < 2 && m_cursor.down (e.position, plotArea().contains (e.position))) repaint();
}
void NullView::mouseDrag (const juce::MouseEvent& e)
{
    if (! m_zoom.drag (e.position)) return;
    if (m_zoom.started()) m_cursor.cancelDown();   // a drag, not a click
    repaint();
}
void NullView::mouseUp (const juce::MouseEvent& e)
{
    const auto before = nullPlot();
    if (! m_zoom.up (e.position, before)) return;
    m_lockedX.keep (m_cursor.x, m_cursor.locked, before, nullPlot());
    repaint();
}
void NullView::mouseDoubleClick (const juce::MouseEvent& e)
{
    m_cursor.cancelDown();   // its first press was no click: the lock stays as it was
    const auto before = nullPlot();
    if (m_zoom.doubleClick (e.position, before))
        m_lockedX.keep (m_cursor.x, m_cursor.locked, before, nullPlot());
    repaint();
}
void NullView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const auto before = nullPlot();
    if (! m_zoom.wheel (e.position, w, before)) return;
    m_lockedX.keep (m_cursor.x, m_cursor.locked, before, nullPlot());
    repaint();
}

// The well is plotArea() itself; its area, for the wheel on the labels, takes
// in the labels' gutters left and below.
pns::plot::Plot NullView::nullPlot() const
{
    const auto plot = plotArea();
    pns::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 0.0f; geo.marginT = 0.0f; geo.marginB = 20.0f;
    return { m_style, geo, { plot.getX() - 44.0f, plot.getY(), plot.getWidth() + 44.0f, plot.getHeight() + 20.0f },
             m_zoom.x (pns::plot::Axis::frequency()), m_zoom.y (pns::plot::Axis::linear (kBottomDb, kTopDb)) };
}

void NullView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    const auto plot = plotArea();
    if (plot.getWidth() <= 0.0f || plot.getHeight() <= 0.0f) return;
    // The view maps its own x (log frequency) and y (Y below); the plot draws
    // the well, title, trace and cursor.
    const auto well = nullPlot();
    const bool zoomed = well.zoomed();   // #57: zoomed, the plot's axes map both, unclamped
    const float px = plot.getX(), py = plot.getY(), pw = plot.getWidth(), ph = plot.getHeight();
    auto Y = [&] (float db) { return zoomed ? well.y (db)
                                            : py + ph * (kTopDb - juce::jlimit (kBottomDb, kTopDb, db)) / (kTopDb - kBottomDb); };
    auto X = [&] (double f) { return zoomed ? well.x (f) : freqToX (f, plot); };
    // The trace and its cursor dot: half the stroke inside the well, so a
    // perfect null (at the floor) or a level past the top is drawn whole.
    auto inside = [&] (float y, float r) { r = juce::jmin (r, 0.5f * ph); return juce::jlimit (py + r, py + ph - r, y); };
    auto traceY = [&] (float db) { return zoomed ? Y (db) : inside (Y (db), 0.5f * m_style.postStroke); };

    // The curve is the difference left after matching delay AND gain: say so,
    // since the fitted gain comes from the music (#53).
    well.drawTitle (g, { px - 40.0f, py - 16.0f, pw + 40.0f, 13.0f },
                    "What the plugin changed",
                    "Post minus Pre after matching delay and level (|H - g|), dB relative to Pre");
    well.drawWell (g);
    if (const auto note = listenNote(); note.isNotEmpty())
    {
        g.setFont (m_style.messageFont);
        g.setColour (m_style.legendText);
        g.drawFittedText (note, noteArea(), juce::Justification::centredLeft, 2);
    }
    g.setFont (m_style.tickFont);

    if (zoomed)   // round ticks for the range shown
    {
        well.drawYGrid (g, pns::plot::linearTicks (well.yAxis(), 6));
        well.drawXGrid (g, pns::plot::frequencyTicks (well.xAxis(), pw, 36.0f));
    }
    else for (float v = 0.0f; v >= kBottomDb; v -= 30.0f)
    {
        const float gy = Y (v);
        {
            juce::Graphics::ScopedSaveState inWell (g);
            well.clipToWell (g);
            g.setColour (v == 0.0f ? m_style.zeroLine : m_style.grid);
            g.drawHorizontalLine (well.lineRow (gy), px, px + pw);
        }
        g.setColour (m_style.tickLabel);
        g.drawText (juce::String (juce::roundToInt (v)), (int) px - 44, juce::roundToInt (gy) - 6, 40, 12,
                    juce::Justification::centredRight);
    }
    if (! zoomed) for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
    {
        const float gx = freqToX (f, plot);
        {
            juce::Graphics::ScopedSaveState inWell (g);
            well.clipToWell (g);
            g.setColour (m_style.grid);
            g.drawVerticalLine (well.lineCol (gx), py, py + ph);   // 20 kHz is the right edge
        }
        g.setColour (m_style.tickLabel);
        // 20 Hz starts at the well's edge rather than centring on it, clear of
        // the -150 dB label beside the same corner.
        const bool first = f == kLoHz;
        g.drawText (f >= 1000.0 ? juce::String (juce::roundToInt (f / 1000.0)) + "k" : juce::String ((int) f),
                    juce::roundToInt (gx) - (first ? 0 : 14), juce::roundToInt (py + ph) + 1, 28, 11,
                    first ? juce::Justification::centredLeft : juce::Justification::centred);
    }

    if (! showing())
    {
        g.setFont (m_style.messageFont);
        g.setColour (m_style.legendText);
        g.drawText (summary().text, plot.reduced (20.0f).toNearestInt(), juce::Justification::centred);
        m_zoom.drawNote (g, well);   // #161: zoomed with nothing to show yet, still said
        return;
    }

    // Thousands of bins onto a few hundred pixels, a point per pixel column.
    const auto& v = m_res.relativeDb;
    const double binHz = m_res.sampleRate / pns::NullEngine::kFftSize;
    juce::Path path;
    bool started = false;
    for (const auto& c : pns::powerColumns (v, binHz, kLoHz, juce::jmin (kHiHz, 0.5 * m_res.sampleRate),
                                            [&] (double f) { return (int) std::floor (X (f) - px); }))
    {
        const float x = px + (float) c.column + 0.5f, y = traceY (c.db);
        if (! started) { path.startNewSubPath (x, y); started = true; } else path.lineTo (x, y);
    }
    {
        juce::Graphics::ScopedSaveState inWell (g);
        well.clipToWell (g);
        well.strokePost (g, path);   // the style's Post width and glow
        m_zoom.drawBand (g, well);
    }
    m_zoom.drawNote (g, well);   // under the cursor's box (#161)
    if (m_cursor.x < 0.0f || v.size() < 2) return;

    // The readout is at the mouse; the line is drawn where the well shows it
    // (its last column at the right edge), clipped to the well. The dot and
    // the box are drawn whole over it, the dot kept its radius inside.
    const float mx = juce::jlimit (px, px + pw, m_cursor.x);
    const double f = zoomed ? well.xValueAt (mx) : xToFreq (mx, plot);
    const size_t k = (size_t) juce::jlimit (1, (int) v.size() - 1, (int) std::lround (f / binHz));
    const float cx = (float) well.lineCol (mx);
    {
        juce::Graphics::ScopedSaveState inWell (g);
        well.clipToWell (g);
        well.drawCursorLine (g, cx, {});
    }
    well.drawCursorDots (g, cx, { { inside (Y (v[k]), 3.0f), m_style.post } });
    juce::StringArray rows;
    rows.add (PnsTheme::fmtHz (f));
    rows.add (juce::String (v[k], 1) + " dB");
    well.drawCursorBox (g, cx, py + 6.0f, 104.0f, rows, m_cursor.locked, px + pw);
}

PnsTheme::Summary NullView::summary() const
{
    if (m_proc.isChannelSilent())   // Side of a mono track, say (#164)
        return { pns::channelSilentText (m_proc.getChannelMode()) };
    if (! m_lagLocked)
        return { "Finding the plugin's delay  -  play music with some movement; the null needs Pre and Post lined up" };
    const auto h = pns::nullHeadline (m_res);
    if (! h.hasDepth) return { h.text };
    return { h.text, false, "Null depth", juce::String (juce::roundToInt (h.depthDb)), "dB" };
}

//==============================================================================
pns::exporting::Table NullView::exportTable() const
{
    pns::exporting::Table t;
    t.settings = { { "FFT size", juce::String (pns::NullEngine::kFftSize) },
                   { "Sample rate (Hz)", juce::String (m_res.sampleRate, 0) },
                   { "Frames", juce::String (m_res.frames) },
                   { "Gain fitted (dB)", juce::String (m_res.gainDb, 2) },
                   { "Polarity inverted", m_res.polarityInverted ? "yes" : "no" },
                   { "Null depth (dB)", juce::String (m_res.nullDepthDb, 1) } };
    t.xName = "Frequency (Hz)";
    if (! showing() || m_res.sampleRate <= 0.0) return t;
    const double binHz = m_res.sampleRate / pns::NullEngine::kFftSize, top = juce::jmin (20000.0, 0.5 * m_res.sampleRate);
    std::vector<double> vs;
    for (size_t k = 1; k < m_res.relativeDb.size(); ++k)
    {
        const double f = (double) k * binHz;
        if (f < 20.0) continue;
        if (f > top) break;
        t.x.push_back (f);
        vs.push_back (m_res.relativeDb[k]);
    }
    t.add ("Changed (dB re Pre)").values = vs;
    return t;
}
