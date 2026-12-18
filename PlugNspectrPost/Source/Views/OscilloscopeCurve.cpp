// The Waveform view's curve (kevin-jenkins/biltroy-bench-backlog#68): its
// controls, its points and how it is drawn and exported. The held moment it
// reads is the view's own (OscilloscopeView.cpp).

#include "../PnsNames.h"
#include "OscilloscopeView.h"

#include <algorithm>

namespace
{
const char* const kDisplayLabels[] { "Over time", "Out vs in" };
constexpr int kDisplayGroup = 0x7303;
} // namespace

// Over time | Out vs in, and the curve's trim.
void OscilloscopeView::addCurveControls()
{
    for (int i = 0; i < 2; ++i)
    {
        auto& b = m_displayBtn[(size_t) i];
        b.setButtonText (kDisplayLabels[i]);
        b.setClickingTogglesState (true);
        b.setRadioGroupId (kDisplayGroup, juce::dontSendNotification);
        b.setTooltip (i == 0 ? "The moment over time, going in and coming out"
                             : "Each sample out of your plugin against the one into it: its curve");
        b.setConnectedEdges (i == 0 ? juce::Button::ConnectedOnRight : juce::Button::ConnectedOnLeft);
        b.onClick = [this, i]
        {
            const auto d = i == 0 ? Display::Time : Display::Curve;
            if (! m_displayBtn[(size_t) i].getToggleState() || d == m_display) return;
            selectDisplay (d);
            if (onEdited) onEdited();
        };
        addAndMakeVisible (b);
    }
    addTrimSlider();
    m_points.reserve ((size_t) pns::waveshaper::kMaxPoints * 2);   // left's and right's
}

void OscilloscopeView::addTrimSlider()
{
    m_trimSlider.setRange (-pns::waveshaper::kMaxTrim, pns::waveshaper::kMaxTrim, 1.0);
    m_trimSlider.textFromValueFunction = [] (double v)
    {
        const int s = juce::roundToInt (v);
        return "Trim " + juce::String (s > 0 ? "+" : "") + juce::String (s);
    };
    m_trimSlider.valueFromTextFunction = [] (const juce::String& t)
    {
        return (double) t.retainCharacters ("-+0123456789").getIntValue();
    };
    m_trimSlider.setTextBoxStyle (juce::Slider::TextBoxLeft, false, kTrimTextW, kSegmentH);
    m_trimSlider.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    m_trimSlider.updateText();   // in the words above, from the start
    m_trimSlider.setTooltip ("Pairs each output sample with the input this many samples past your plugin's delay found. "
                             "The curve says when another trim pairs the moment thinner");
    m_trimSlider.onValueChange = [this]
    {
        const int t = juce::roundToInt (m_trimSlider.getValue());
        if (t == m_trim) return;
        setTrim (t);
        if (onEdited) onEdited();
    };
    addChildComponent (m_trimSlider);
}

void OscilloscopeView::selectDisplay (Display d)
{
    m_display = d;
    m_moment.rescanNow();   // the curve picks its moment its own way: look again now
    if (m_moment.hasMoment()) pairShown();
    syncButtons();
    resized();   // the curve's controls take the levels' place
    repaint();
}

void OscilloscopeView::setTrim (int samples)
{
    m_trim = juce::jlimit (-pns::waveshaper::kMaxTrim, pns::waveshaper::kMaxTrim, samples);
    if (m_moment.hasMoment()) pairShown();
    syncButtons();
    repaint();
}

// The window on show as pairs: left with left, then right with right, unless
// right repeats left (a mono track) and would only draw the same dots twice.
// Over time, nothing is paired: the curve's work is done when it is shown.
void OscilloscopeView::pairShown()
{
    using namespace pns::waveshaper;
    const int n = shownCount(), first = shownFirst();
    m_points.clear();
    auto at = [&] (Ch c) { return m_moment.held (c).data() + first; };
    if (m_display == Display::Curve && (int) m_moment.held (Ch::kPostR).size() >= first + n)
    {
        const bool sameAsLeft = std::equal (at (Ch::kPreL), at (Ch::kPreL) + n, at (Ch::kPreR))
                             && std::equal (at (Ch::kPostL), at (Ch::kPostL) + n, at (Ch::kPostR));
        appendPairs (at (Ch::kPreL), at (Ch::kPostL), n, m_trim, m_points);
        m_rightFrom = m_points.size();
        if (! sameAsLeft) appendPairs (at (Ch::kPreR), at (Ch::kPostR), n, m_trim, m_points);
        checkPairing (n, first, sameAsLeft);
    }
    m_curveRange = rangeFor (m_points);
    layoutDots();
}

// The trim that pairs this moment thinnest, both channels counted. Once per
// moment, window and trim: the refresh holds the same moment again and again.
void OscilloscopeView::checkPairing (int n, int first, bool leftOnly)
{
    using namespace pns::waveshaper;
    const PairingKey key { m_moment.heldAt(), first, n, m_trim, m_moment.heldLag() };
    if (key == m_checked) return;
    m_checked = key;
    auto at = [&] (Ch c) { return m_moment.held (c).data() + first; };
    auto reachOf = [&] (Ch c) { float r = 0.0f; for (int i = 0; i < n; ++i) r = std::max (r, std::abs (at (c)[i])); return r; };
    const float reachL = reachOf (Ch::kPreL), reachR = leftOnly ? 0.0f : reachOf (Ch::kPreR);
    m_thinnerTrim = thinnerTrim ([&] (int s)
    {
        Spread acc;
        addSpread (at (Ch::kPreL), at (Ch::kPostL), n, s, reachL, acc);
        if (! leftOnly) addSpread (at (Ch::kPreR), at (Ch::kPostR), n, s, reachR, acc);
        return spreadOf (acc);
    }, m_trim);
}

// The view repaints at the editor's rate, the points change at most every
// refresh: they are placed once per change, not per paint.
void OscilloscopeView::layoutDots()
{
    m_dots.clear();
    const auto p = curvePlot();
    if (! p.isValid()) return;
    m_dots.ensureStorageAllocated ((int) m_points.size());
    for (const auto& pt : m_points)
    {
        const auto c = pns::waveshaper::dotAt (p, pt, m_curveRange);
        m_dots.addWithoutMerging ({ c.x - pns::waveshaper::kDot * 0.5f, c.y - pns::waveshaper::kDot * 0.5f,
                                    pns::waveshaper::kDot, pns::waveshaper::kDot });
    }
}

// The curve's square plot: the title's row kept, as over time.
pns::plot::Plot OscilloscopeView::curvePlot() const
{
    return pns::waveshaper::curvePlot (m_style, geometry(), plotArea(), m_curveRange);
}

// The curve, or why there is none.
void OscilloscopeView::paintCurve (juce::Graphics& g) const
{
    const pns::plot::Plot titleRow (m_style, geometry(), plotArea(), plot().xAxis(), plot().yAxis());
    if (! titleRow.isValid()) return;
    titleRow.drawTitle (g, "Waveform", curveTitleTech());
    const auto p = curvePlot();
    if (! p.isValid()) return;
    if (curveReady())
    {
        pns::waveshaper::drawCurve (g, p, m_style, geometry(), m_dots, m_curveRange);
        if (const auto note = curveNote(); note.isNotEmpty())
            pns::waveshaper::drawNote (g, m_style, noteBox (p), note);
        return;
    }
    p.drawWell (g);
    pns::waveshaper::drawMessage (g, p, m_style, curveMessage());
}

// With no confirmed delay a pair would set an output sample against the
// wrong input and draw a loop that isn't there; a silenced output has no curve.
juce::String OscilloscopeView::curveTitleTech() const
{
    return titleTech() + ": out against in, sample by sample";
}

// Another trim pairs the moment clearly thinner: said over the curve. At the
// delay found, with both causes, since the moment alone can't tell them
// apart; with a trim set, against that trim.
juce::String OscilloscopeView::curveNote() const
{
    if (! hasThinnerTrim()) return {};
    const int s = m_thinnerTrim;
    return juce::String (PnsNames::kCurveThinnerAt) + (s > 0 ? "+" : "") + juce::String (s)
         + (m_trim == 0 ? PnsNames::kCurveThinnerWhy : PnsNames::kCurveThinnerThanSet);
}

// The note's box: the well's corner that hides the fewest dots.
juce::Rectangle<float> OscilloscopeView::noteBox (const pns::plot::Plot& p) const
{
    std::array<juce::Rectangle<float>, 4> corners;
    for (size_t i = 0; i < corners.size(); ++i)
        corners[i] = pns::waveshaper::noteCorner (p, m_style, (int) i);
    auto hidden = [&] (const juce::Rectangle<float>& box)
    {
        return std::count_if (m_dots.begin(), m_dots.end(), [&] (const auto& d) { return box.intersects (d); });
    };
    return *std::min_element (corners.begin(), corners.end(),
                              [&] (const auto& a, const auto& b) { return hidden (a) < hidden (b); });
}

juce::String OscilloscopeView::curveMessage() const
{
    if (curveReady()) return {};
    if (m_proc.isChannelSilent()) return idleMessage();   // a silent channel can't line up or pair (#164)
    if (m_moment.hasMoment() && outputSilent()) return PnsNames::kCurveSilent;
    if (m_moment.hasMoment() && m_moment.heldForCurve() && m_points.empty()) return PnsNames::kCurveNoInput;   // every input sample zero
    if (! m_moment.hasAudio()) return idleMessage();
    if (! m_moment.locked()) return PnsNames::kCurveWaiting;
    return m_moment.hasMoment() ? juce::String (PnsNames::kCurveFound) : idleMessage();   // held from before the lock, or quiet
}

// The curve's points as drawn: into the plugin, then out of it, a column per
// channel (empty on the other channel's rows), with what made the pairing.
pns::exporting::Table OscilloscopeView::curveTable() const
{
    pns::exporting::Table t;
    t.settings = { { "Window (ms)", juce::String (windowMs()) },
                   { "Sample rate (Hz)", juce::String (m_moment.sampleRate(), 0) },
                   { "Plugin delay found (samples)", juce::String (m_moment.heldLag()) },
                   { "Pairs thinner at trim (samples)", hasThinnerTrim() ? juce::String (m_thinnerTrim) : juce::String() },
                   { "Trim (samples)", juce::String (m_trim) },
                   { "Samples per point", juce::String (pns::waveshaper::strideFor (shownCount())) } };
    t.xName = "Into your plugin";
    if (! curveReady()) return t;
    for (const auto& p : m_points) t.x.push_back (p.in);
    t.add ("Out of your plugin, left");
    t.add ("Out of your plugin, right");   // added both before either is filled: add() may move them
    for (size_t i = 0; i < m_points.size(); ++i) t.columns[i < m_rightFrom ? 0 : 1].values[i] = m_points[i].out;
    return t;
}
