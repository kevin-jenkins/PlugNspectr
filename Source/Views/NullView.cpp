#include "NullView.h"
#include "ChannelSilentText.h"
#include "NullHeadline.h"
#include "Dsp/PowerColumns.h"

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

NullView::NullView (PostProcessor& p) : m_proc (p)
{
    m_listenBtn.onClick = [this] { if (onListenChanged) onListenChanged(); repaint(); };
    addAndMakeVisible (m_listenBtn);

    m_resetBtn.setTooltip ("Restart the average, for example after changing the plugin's settings");
    m_resetBtn.onClick = [this] { m_proc.resetNull(); };
    addAndMakeVisible (m_resetBtn);
}

void NullView::resized()
{
    m_listenBtn.setBounds (getWidth() - 166, ViewTheme::kPaddingSmall, 154, ViewTheme::kButtonHeight);
    m_resetBtn .setBounds (getWidth() - 166 - 90, ViewTheme::kPaddingSmall, 84, ViewTheme::kButtonHeight);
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
    return showing() ? scope::nullListenNote (m_shownDepth) : juce::String();
}

juce::Rectangle<int> NullView::noteArea() const
{
    const int left = ViewTheme::kPaddingSmall + 4;
    return { left, ViewTheme::kPaddingSmall, juce::jmax (0, m_resetBtn.getX() - 8 - left), ViewTheme::kButtonHeight };
}

juce::Rectangle<float> NullView::plotArea() const
{
    auto a = getLocalBounds().toFloat().reduced (8.0f);
    a.removeFromTop ((float) ViewTheme::kButtonHeight + 4.0f + 16.0f);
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
scope::plot::Plot NullView::nullPlot() const
{
    const auto plot = plotArea();
    scope::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 0.0f; geo.marginT = 0.0f; geo.marginB = 20.0f;
    return { m_style, geo, { plot.getX() - 44.0f, plot.getY(), plot.getWidth() + 44.0f, plot.getHeight() + 20.0f },
             m_zoom.x (scope::plot::Axis::frequency()), m_zoom.y (scope::plot::Axis::linear (kBottomDb, kTopDb)) };
}

// The view maps its own x (log frequency) and y (Y below); the plot draws
// the well, title, trace and cursor. Zoomed, the plot's axes map both, unclamped.
NullView::Mapping NullView::mapping() const
{
    const auto plot = plotArea();
    const auto well = nullPlot();
    return { plot, well, well.zoomed() };
}

float NullView::Mapping::y (float db) const
{
    return zoomed ? well.y (db)
                  : plot.getY() + plot.getHeight() * (kTopDb - juce::jlimit (kBottomDb, kTopDb, db)) / (kTopDb - kBottomDb);
}

float NullView::Mapping::x (double f) const { return zoomed ? well.x (f) : freqToX (f, plot); }

// The trace and its cursor dot: half the stroke inside the well, so a
// perfect null (at the floor) or a level past the top is drawn whole.
float NullView::Mapping::inside (float atY, float r) const
{
    r = juce::jmin (r, 0.5f * plot.getHeight());
    return juce::jlimit (plot.getY() + r, plot.getBottom() - r, atY);
}

void NullView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    const auto plot = plotArea();
    if (plot.getWidth() <= 0.0f || plot.getHeight() <= 0.0f) return;
    const auto m = mapping();
    drawFrame (g, m);
    if (m.zoomed) drawZoomedGrid (g, m);
    else          drawFixedGrid (g, m);
    if (! showing()) { drawEmpty (g, m); return; }
    drawTrace (g, m);
    m_zoom.drawNote (g, m.well);   // under the cursor's box
    drawCursor (g, m);
}

// The title, the well, and the note on listening.
void NullView::drawFrame (juce::Graphics& g, const Mapping& m) const
{
    const float px = m.plot.getX(), py = m.plot.getY(), pw = m.plot.getWidth();
    // The curve is the difference left after matching delay AND gain: say so,
    // since the fitted gain comes from the music.
    m.well.drawTitle (g, { px - 40.0f, py - 16.0f, pw + 40.0f, 13.0f },
                      "What the plugin changed",
                      "Post minus Pre after matching delay and level (|H - g|), dB relative to Pre");
    m.well.drawWell (g);
    if (const auto note = listenNote(); note.isNotEmpty())
    {
        g.setFont (m_style.messageFont);
        g.setColour (m_style.legendText);
        g.drawFittedText (note, noteArea(), juce::Justification::centredLeft, 2);
    }
    g.setFont (m_style.tickFont);
}

// Zoomed: round ticks for the range shown.
void NullView::drawZoomedGrid (juce::Graphics& g, const Mapping& m) const
{
    m.well.drawYGrid (g, scope::plot::linearTicks (m.well.yAxis(), 6));
    m.well.drawXGrid (g, scope::plot::frequencyTicks (m.well.xAxis(), m.plot.getWidth(), 36.0f));
}

// Whole range: a line every 30 dB and at the decades' 1, 2 and 5.
void NullView::drawFixedGrid (juce::Graphics& g, const Mapping& m) const
{
    const float px = m.plot.getX(), py = m.plot.getY(), pw = m.plot.getWidth(), ph = m.plot.getHeight();
    for (float v = 0.0f; v >= kBottomDb; v -= 30.0f)
    {
        const float gy = m.y (v);
        {
            juce::Graphics::ScopedSaveState inWell (g);
            m.well.clipToWell (g);
            g.setColour (v == 0.0f ? m_style.zeroLine : m_style.grid);
            g.drawHorizontalLine (m.well.lineRow (gy), px, px + pw);
        }
        g.setColour (m_style.tickLabel);
        g.drawText (juce::String (juce::roundToInt (v)), (int) px - 44, juce::roundToInt (gy) - 6, 40, 12,
                    juce::Justification::centredRight);
    }
    for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
    {
        const float gx = freqToX (f, m.plot);
        {
            juce::Graphics::ScopedSaveState inWell (g);
            m.well.clipToWell (g);
            g.setColour (m_style.grid);
            g.drawVerticalLine (m.well.lineCol (gx), py, py + ph);   // 20 kHz is the right edge
        }
        g.setColour (m_style.tickLabel);
        // 20 Hz starts at the well's edge rather than centring on it, clear of
        // the -150 dB label beside the same corner.
        const bool first = f == kLoHz;
        g.drawText (f >= 1000.0 ? juce::String (juce::roundToInt (f / 1000.0)) + "k" : juce::String ((int) f),
                    juce::roundToInt (gx) - (first ? 0 : 14), juce::roundToInt (py + ph) + 1, 28, 11,
                    first ? juce::Justification::centredLeft : juce::Justification::centred);
    }
}

// Nothing to show yet: say why, in the well.
void NullView::drawEmpty (juce::Graphics& g, const Mapping& m) const
{
    g.setFont (m_style.messageFont);
    g.setColour (m_style.legendText);
    g.drawText (summary().text, m.plot.reduced (20.0f).toNearestInt(), juce::Justification::centred);
    m_zoom.drawNote (g, m.well);   // zoomed with nothing to show yet, still said
}

// Thousands of bins onto a few hundred pixels, a point per pixel column.
void NullView::drawTrace (juce::Graphics& g, const Mapping& m) const
{
    const float px = m.plot.getX();
    const auto& v = m_res.relativeDb;
    const double binHz = m_res.sampleRate / scope::NullEngine::kFftSize;
    auto traceY = [&] (float db) { return m.zoomed ? m.y (db) : m.inside (m.y (db), 0.5f * m_style.postStroke); };
    juce::Path path;
    bool started = false;
    for (const auto& c : scope::powerColumns (v, binHz, kLoHz, juce::jmin (kHiHz, 0.5 * m_res.sampleRate),
                                            [&] (double f) { return (int) std::floor (m.x (f) - px); }))
    {
        const float x = px + (float) c.column + 0.5f, y = traceY (c.db);
        if (! started) { path.startNewSubPath (x, y); started = true; } else path.lineTo (x, y);
    }
    juce::Graphics::ScopedSaveState inWell (g);
    m.well.clipToWell (g);
    m.well.strokePost (g, path);   // the style's Post width and glow
    m_zoom.drawBand (g, m.well);
}

// The readout is at the mouse; the line is drawn where the well shows it
// (its last column at the right edge), clipped to the well. The dot and
// the box are drawn whole over it, the dot kept its radius inside.
void NullView::drawCursor (juce::Graphics& g, const Mapping& m) const
{
    const auto& v = m_res.relativeDb;
    if (m_cursor.x < 0.0f || v.size() < 2) return;
    const float px = m.plot.getX(), py = m.plot.getY(), pw = m.plot.getWidth();
    const double binHz = m_res.sampleRate / scope::NullEngine::kFftSize;
    const float mx = juce::jlimit (px, px + pw, m_cursor.x);
    const double f = m.zoomed ? m.well.xValueAt (mx) : xToFreq (mx, m.plot);
    const size_t k = (size_t) juce::jlimit (1, (int) v.size() - 1, (int) std::lround (f / binHz));
    const float cx = (float) m.well.lineCol (mx);
    {
        juce::Graphics::ScopedSaveState inWell (g);
        m.well.clipToWell (g);
        m.well.drawCursorLine (g, cx, {});
    }
    m.well.drawCursorDots (g, cx, { { m.inside (m.y (v[k]), 3.0f), m_style.post } });
    juce::StringArray rows;
    rows.add (ViewTheme::fmtHz (f));
    rows.add (juce::String (v[k], 1) + " dB");
    m.well.drawCursorBox (g, cx, py + 6.0f, 104.0f, rows, m_cursor.locked, px + pw);
}

ViewTheme::Summary NullView::summary() const
{
    if (m_proc.isChannelSilent())   // Side of a mono track, say
        return { scope::channelSilentText (m_proc.getChannelMode()) };
    if (! m_lagLocked)
        return { "Finding the plugin's delay  -  play music with some movement; the null needs Pre and Post lined up" };
    const auto h = scope::nullHeadline (m_res);
    if (! h.hasDepth) return { h.text };
    return { h.text, false, "Null depth", juce::String (juce::roundToInt (h.depthDb)), "dB" };
}

//==============================================================================
scope::exporting::Table NullView::exportTable() const
{
    scope::exporting::Table t;
    t.settings = { { "FFT size", juce::String (scope::NullEngine::kFftSize) },
                   { "Sample rate (Hz)", juce::String (m_res.sampleRate, 0) },
                   { "Frames", juce::String (m_res.frames) },
                   { "Gain fitted (dB)", juce::String (m_res.gainDb, 2) },
                   { "Polarity inverted", m_res.polarityInverted ? "yes" : "no" },
                   { "Null depth (dB)", juce::String (m_res.nullDepthDb, 1) } };
    t.xName = "Frequency (Hz)";
    if (! showing() || m_res.sampleRate <= 0.0) return t;
    const double binHz = m_res.sampleRate / scope::NullEngine::kFftSize, top = juce::jmin (20000.0, 0.5 * m_res.sampleRate);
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
