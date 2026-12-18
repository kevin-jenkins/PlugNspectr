#include "../PnsNames.h"
#include "ImdView.h"
#include "ViewCommon.h"

#include <cmath>

namespace
{
// The legend's names, as the Harmonics view's: Pre's capture is the tones alone.
const char* const kPreName  = "Tones alone";
const char* const kPostName = "Through your plugin";

constexpr float kAxisFloorDb = -200.0f, kAxisTopFloorDb = -100.0f, kAxisDefaultDb = -160.0f;
constexpr int   kSmpteSpan = pns::imd::kSmpteOrders + 1;   // the plot's half-width, in low-tone steps

// IMD as a percentage while it reads that way, in dB once it is tiny.
juce::String fmtRatio (double ratio)
{
    const double pct = 100.0 * ratio;
    if (pct >= 0.001) return juce::String (pct, pct < 0.1 ? 4 : 2) + " %";
    return juce::String (juce::roundToInt (20.0 * std::log10 (juce::jmax (ratio, 1.0e-15)))) + " dB";
}

float ampDb (double a) { return (float) (20.0 * std::log10 (juce::jmax (a, 1.0e-15))); }
} // namespace

//==============================================================================
ImdView::ImdView (PlugNspectrPostProcessor& p) : m_proc (p)
{
    m_zoom.setMinSpanY (kMinZoomDb);
    addAndMakeVisible (m_shapeSeg);
    m_shapeSeg.setShape (m_shape);
}

const pns::imd::Standard& ImdView::standard() const
{
    const auto* s = pns::imd::standardFor (m_shape);
    return s != nullptr ? *s : pns::imd::kSmpte;
}

void ImdView::setShape (uint32_t shape)
{
    if (pns::imd::standardFor (shape) == nullptr) return;   // the sine is the Harmonics view's
    m_shapeSeg.setShape (shape);
    if (shape == m_shape) return;
    m_shape  = shape;
    m_zoom.reset();  // another standard's range
    m_res    = {};   // another standard's reading is no reading of this one
    m_paused = false;
    m_lastGen = 0xffffffffu;
    repaint();
}

void ImdView::setToneActive (bool active)
{
    m_toneActive = active;
    m_paused     = ! active && m_res.frames > 0;   // off: hold the last reading
    if (active) { m_res = {}; m_lastGen = 0xffffffffu; }
    repaint();
}

void ImdView::update()
{
    if (! m_toneActive) return;
    // The read runs two 32k-point FFTs: only when a new frame was averaged.
    const uint32_t gen = m_proc.harmonicsGeneration();
    if (gen == m_lastGen) return;
    m_lastGen = gen;
    m_proc.getImd (m_res);
    repaint();
}

//──────────────────────────────────────────────────────────────────────────────
juce::Rectangle<float> ImdView::titleRow() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (kRowTop).withHeight ((float) kRowH);
}

juce::Rectangle<int> ImdView::panelBounds() const
{
    const int top = juce::roundToInt (kRowTop + (float) kRowH + kRowGap);
    const int rows = 6 + pns::imd::kMaxProducts;
    return { getWidth() - kReadoutW, top, kReadoutW - kPanelPad, juce::jmin (rows * kRowStep + 24, getHeight() - top) };
}

void ImdView::resized()
{
    m_shapeSeg.setBounds (titleRow().toNearestInt().withWidth (m_shapeSeg.preferredWidth()));
}

pns::plot::Axis ImdView::freqAxis() const
{
    const auto& s = standard();
    const double f1 = m_res.tone.valid ? m_res.tone.lowHz  : s.lowHz;
    const double f2 = m_res.tone.valid ? m_res.tone.highHz : s.highHz;
    if (s.method == pns::imd::Method::Difference)
        return pns::plot::Axis::linear (0.0, pns::imd::topProductHz (s, f1, f2) + (f2 - f1));
    return pns::plot::Axis::linear (f2 - kSmpteSpan * f1, f2 + kSmpteSpan * f1);
}

pns::plot::Axis ImdView::levelAxis() const
{
    float lowest = 0.0f;
    bool any = false;
    for (const auto* r : { &m_res.pre, &m_res.post })
        if (r->valid) { lowest = juce::jmin (lowest, (float) r->floorDb); any = true; }
    const float lo = any ? juce::jlimit (kAxisFloorDb, kAxisTopFloorDb, std::floor ((lowest - 10.0f) / 20.0f) * 20.0f)
                         : kAxisDefaultDb;
    return pns::plot::Axis::linear (lo, 0.0);
}

pns::plot::Plot ImdView::plot() const
{
    auto area = getLocalBounds().toFloat().reduced (8.0f, 0.0f);
    area.removeFromTop (kRowTop + (float) kRowH + kRowGap);
    area.removeFromRight ((float) kReadoutW - 8.0f);
    pns::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 12.0f; geo.marginT = 0.0f; geo.marginB = 22.0f;
    geo.zeroLabelBright = false;
    return { m_style, geo, area, m_zoom.x (freqAxis()), m_zoom.y (levelAxis()) };
}

// SMPTE: the high tone and its offsets in steps of the low tone. CCIF: kHz.
std::vector<pns::plot::Tick> ImdView::freqTicks (const pns::plot::Axis& a) const
{
    std::vector<pns::plot::Tick> ticks;
    const auto& s = standard();
    if (! a.clamp)   // zoomed (#57): round ones for the range shown, labelled to their step
        return pns::plot::frequencyTicks (a, plot().rect().getWidth(), 36.0f);
    if (s.method == pns::imd::Method::Difference)
    {
        for (const auto& t : pns::plot::linearTicks (a, 8))
            ticks.push_back ({ t.value, pns::plot::frequencyLabel (t.value) });
        return ticks;
    }
    const double f2 = 0.5 * (a.lo + a.hi), f1 = (a.hi - a.lo) / (2.0 * kSmpteSpan);
    for (int k = -kSmpteSpan + 1; k < kSmpteSpan; ++k)
        ticks.push_back ({ f2 + k * f1, k == 0 ? pns::plot::frequencyLabel (f2)
                                               : (k > 0 ? "+" : "") + juce::String (juce::roundToInt (k * f1)) });
    return ticks;
}

//──────────────────────────────────────────────────────────────────────────────
// The spectrum across the plot, one point per pixel column: the loudest bin
// in it, so a product a column wide is never skipped.
juce::Path ImdView::spectrumPath (const pns::plot::Plot& p, const std::vector<float>& db) const
{
    juce::Path path;
    if (db.empty() || m_res.fftSize <= 0 || m_res.sampleRate <= 0.0) return path;
    const double binW = m_res.sampleRate / m_res.fftSize;
    const auto& xa = p.xAxis();
    const int k0 = juce::jmax (1, (int) std::ceil (xa.lo / binW));
    const int k1 = juce::jmin ((int) db.size() - 1, (int) std::floor (xa.hi / binW));
    int col = -1;
    float peak = -1000.0f;
    bool started = false;   // (a path holding only its start still reads isEmpty())
    auto flush = [&]
    {
        if (col < 0) return;
        const auto& ya = p.yAxis();   // zoomed, unclamped: the well clips it
        const juce::Point<float> pt ((float) col, p.y (ya.clamp ? juce::jlimit ((float) ya.lo, 0.0f, peak) : peak));
        if (started) path.lineTo (pt); else path.startNewSubPath (pt);
        started = true;
    };
    for (int k = k0; k <= k1; ++k)
    {
        const int c = (int) std::floor (p.x (k * binW));
        if (c != col) { flush(); col = c; peak = -1000.0f; }
        peak = juce::jmax (peak, db[(size_t) k]);
    }
    flush();
    return path;
}

void ImdView::drawSpectra (juce::Graphics& g, const pns::plot::Plot& p) const
{
    juce::Graphics::ScopedSaveState clip (g);
    p.clipToWell (g);
    if (m_res.preFrames > 0) p.strokePre  (g, spectrumPath (p, m_res.specPreDb));
    if (m_res.frames > 0)    p.strokePost (g, spectrumPath (p, m_res.specPostDb));
}

// A dot on each product the plugin made that stands over the floor.
void ImdView::drawProducts (juce::Graphics& g, const pns::plot::Plot& p) const
{
    if (! postRead()) return;
    g.setColour (m_style.warn);
    for (int i = 0; i < m_res.post.numProducts; ++i)
    {
        const auto& pr = m_res.post.products[(size_t) i];
        if (pr.amp <= 0.0) continue;
        const float x = p.x (pr.hz), y = p.y (ampDb (pr.amp));
        if (p.contains ({ x, y })) g.fillEllipse (x - 3.5f, y - 3.5f, 7.0f, 7.0f);
    }
}

void ImdView::drawBadge (juce::Graphics& g) const
{
    if (! hasResult()) return;
    const juce::String badge = pns::view::averagingBadge (m_paused, m_res.frames);
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    const auto row = titleRow();
    g.drawText (badge, row.withLeft (row.getRight() - 160.0f), juce::Justification::centredRight, false);
}

//──────────────────────────────────────────────────────────────────────────────
// Post: its IMD, or under the floor (the tones alone) when it can't be told from it.
juce::String ImdView::postText() const
{
    if (! postRead()) return "---";
    return m_res.postAtFloor() ? "< " + fmtRatio (m_res.floorRatio()) : fmtRatio (m_res.post.ratio);
}

// Pre, the tones alone: what it reads, or under its floor with no product over it.
juce::String ImdView::preText() const
{
    const auto& r = m_res.pre;
    if (m_res.preFrames == 0 || ! r.valid) return "---";
    return r.noProducts() ? "< " + fmtRatio (r.floorRatio) : fmtRatio (r.ratio);
}

// "f2-60", "f2+120" (SMPTE); "d2 1k", "d3 18k" (CCIF).
juce::String ImdView::productName (const pns::imd::Standard& s, int index)
{
    if (s.method == pns::imd::Method::Difference)
        return index == 0 ? "d2" : "d3";
    const int k = index / 2 + 1;
    return juce::String ("f2") + (index % 2 == 0 ? "-" : "+") + juce::String (juce::roundToInt (k * s.lowHz));
}

// Each product the plugin made, in dB under the tone(s) IMD is taken against.
juce::StringArray ImdView::productRowsForTest() const
{
    juce::StringArray rows;
    const auto& s = standard();
    const auto& r = m_res.post;
    const double ref = s.method == pns::imd::Method::Difference ? r.lowAmp + r.highAmp : r.highAmp;
    for (int i = 0; i < r.numProducts; ++i)
    {
        const auto& pr = r.products[(size_t) i];
        const auto value = ! postRead() ? juce::String ("---")
                         : pr.amp <= 0.0 ? juce::String ("<fl")
                                         : juce::String (juce::roundToInt (ampDb (pr.amp) - ampDb (ref))) + " dB";
        rows.add (productName (s, i) + "|" + value);
    }
    return rows;
}

void ImdView::drawRow (juce::Graphics& g, int lx, int rx, int y, const juce::String& label,
                       const juce::String& value, juce::Colour colour) const
{
    g.setFont (m_style.legendFont);
    g.setColour (m_style.legendText);
    g.drawText (label, lx, y, rx - lx, 12, juce::Justification::centredLeft);
    g.setFont (m_style.legendFont.boldened());
    g.setColour (colour);
    g.drawText (value, lx, y - 1, rx - lx, 14, juce::Justification::centredRight);
}

void ImdView::drawReadouts (juce::Graphics& g, const pns::plot::Plot& p) const
{
    const auto panel = panelBounds();
    p.drawFrostedPanel (g, panel.toFloat());
    const int lx = panel.getX() + kPanelPad, rx = panel.getRight() - kPanelPad;
    int y = panel.getY() + 8;
    drawRow (g, lx, rx, y, juce::String ("IMD  ") + standard().name, {}, m_style.panelText);
    y += kRowStep;
    drawRow (g, lx, rx, y, "Post", postText(), m_style.post);   // as the Harmonics panel's rows
    y += kRowStep;
    drawRow (g, lx, rx, y, "Pre", preText(), m_style.panelText);
    y += kRowStep + 4;
    g.setColour (m_style.panelBorder);
    g.drawHorizontalLine (y, (float) lx, (float) rx);
    y += 6;
    for (const auto& row : productRowsForTest())
    {
        drawRow (g, lx, rx, y, row.upToFirstOccurrenceOf ("|", false, false),
                 row.fromFirstOccurrenceOf ("|", false, false), m_style.panelText);
        y += kRowStep;
    }
    const auto floorText = postRead() ? juce::String (juce::roundToInt (m_res.post.floorDb)) + " dBFS" : juce::String ("---");
    drawRow (g, lx, rx, y + 4, "Floor", floorText, m_style.panelText);
}

//──────────────────────────────────────────────────────────────────────────────
// The standard can play at this rate (CCIF can't below 44.1 kHz).
bool ImdView::toneFits() const
{
    const double sr = m_res.sampleRate > 0.0 ? m_res.sampleRate : m_proc.getSampleRate();
    return sr <= 0.0 || pns::imd::twinTone (standard(), sr).valid;
}

juce::String ImdView::wellMessage() const
{
    if (! toneFits())
        return juce::String (standard().name) + " needs a sample rate of 44.1 kHz or more: its highest product is past Nyquist";
    if (! hasResult())
        return juce::String (PnsNames::kStartTone) + " - Pre plays two tones (" + standard().signal + ") through your plugin";
    if (m_res.frames > 0 && ! m_res.post.valid)
        return "The two tones aren't coming through your plugin clearly - there is nothing to measure against";
    return {};
}

PnsTheme::Summary ImdView::summary() const
{
    const juce::String name = standard().name;
    if (! toneFits())
        return { "Can't measure  -  " + name + " needs a sample rate of 44.1 kHz or more" };
    if (! hasResult())
        return { juce::String (PnsNames::kStartToneNow) + "  -  Pre plays two tones through your plugin." };
    if (m_res.frames == 0)
        return { "Measuring...  the first reading takes about a second." };
    const auto& r = m_res.post;
    if (! r.valid)
        return { "Can't measure  -  the two tones aren't coming through your plugin clearly" };
    if (m_res.postAtFloor())
    {
        const auto hero = heroThd ((float) (100.0 * m_res.floorRatio()));
        return { "Clean  -  no intermodulation above the floor (" + name + ")", false, "IMD", "<" + hero.value, hero.unit };
    }
    const auto hero = heroThd ((float) r.pct());
    return { "Adds " + postText() + " intermodulation (" + name + ")", false, "IMD", hero.value, hero.unit };
}

void ImdView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    const auto p = plot();
    if (! p.isValid()) return;
    auto title = titleRow();
    title.removeFromLeft ((float) (m_shapeSeg.preferredWidth() + ToneShapeSegments::kGapAfter));
    p.drawTitle (g, title, kPlotTitle, juce::String (standard().name) + "  " + standard().signal + ", dBFS");
    p.drawWell (g);
    p.drawYGrid (g, pns::plot::linearTicks (p.yAxis(), 8));
    p.drawXGrid (g, freqTicks (p.xAxis()));
    if (const auto msg = wellMessage(); msg.isNotEmpty())
    {
        g.setFont (m_style.messageFont);
        g.setColour (m_style.legendText);
        g.drawFittedText (msg, p.rect().reduced (20.0f).toNearestInt(), juce::Justification::centred, 2);
        if (! hasResult() || m_res.frames == 0 || ! toneFits())
        {
            m_zoom.drawNote (g, p);   // #161: zoomed with nothing to show yet, still said
            drawBadge (g);
            return;
        }
    }
    drawSpectra (g, p);
    drawProducts (g, p);
    const std::vector<pns::plot::LegendItem> legend { { kPreName, m_style.pre }, { kPostName, m_style.post } };
    p.drawLegend (g, legend);
    m_zoom.drawNote (g, p, { p.legendBounds (legend) });   // #161
    drawBadge (g);
    drawReadouts (g, p);
}

//==============================================================================
pns::exporting::Table ImdView::exportTable() const
{
    pns::exporting::Table t;
    t.settings = { { "Standard", juce::String (standard().name) + " (" + standard().signal + ")" },
                   { "Sample rate (Hz)", juce::String (m_res.sampleRate, 0) },
                   { "FFT size", juce::String (m_res.fftSize) },
                   { "Frames", juce::String (m_res.frames) } };
    t.xName = "Frequency (Hz)";
    if (! hasResult() || m_res.frames == 0 || ! toneFits() || m_res.fftSize <= 0 || m_res.sampleRate <= 0.0) return t;
    const auto p = plot();
    const double binW = m_res.sampleRate / m_res.fftSize, lo = p.yAxis().lo;
    const int k0 = juce::jmax (1, (int) std::ceil (p.xAxis().lo / binW));
    const int k1 = (int) std::floor (p.xAxis().hi / binW);
    for (int k = k0; k <= k1; ++k) t.x.push_back (k * binW);
    auto side = [&] (const juce::String& name, const std::vector<float>& db, bool read)
    {
        auto& c = t.add (name).values;
        if (! read) return;
        for (int k = k0; k <= k1 && k < (int) db.size(); ++k)
            c[(size_t) (k - k0)] = juce::jlimit (lo, 0.0, (double) db[(size_t) k]);   // as drawn: floored at the axis
    };
    side ("Pre (dBFS)",  m_res.specPreDb,  m_res.preFrames > 0);
    side ("Post (dBFS)", m_res.specPostDb, m_res.frames > 0);
    return t;
}
