#include "../PnsNames.h"
#include "OscilloscopeView.h"
#include "ChannelSilentText.h"

#include <algorithm>
#include <cmath>
#include <limits>

// Where the plot sits under the toolbar, as on the TEST tabs.
pns::plot::PlotGeometry OscilloscopeView::geometry()
{
    pns::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 8.0f; geo.marginT = 22.0f; geo.marginB = 22.0f;
    geo.dottedGrid = false;
    geo.xLabelGap = 4.0f; geo.xLabelH = 14.0f; geo.xLabelW = 44.0f;
    geo.yLabelInset = 0.0f; geo.yLabelPad = 6.0f; geo.yLabelH = 14.0f;
    geo.zeroLabelBright = false;
    return geo;
}

namespace
{
const juce::String kMinus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));


// Saved under the keys the old settings pill used, so a project saved before
// keeps its choice: its 10 and 50 ms read as the nearest windows now.
const juce::Identifier kWindowKey ("opt_Zoom"), kLevelsKey ("opt_Levels");
const char* const kLevelValues[] { "Matched", "As played" };
// The display and the curve's trim (#68).
const juce::Identifier kDisplayKey ("opt_Display");
const char* const kDisplayValues[] { "Time", "Curve" };
} // namespace

//==============================================================================
OscilloscopeView::OscilloscopeView (PlugNspectrPostProcessor& p)
    : m_proc (p)
{
    for (int i = 0; i < kNumWindows; ++i)
    {
        auto& b = m_windowBtn[(size_t) i];
        b.setButtonText (juce::String (kWindowsMs[i]) + " ms");
        b.setClickingTogglesState (true);
        b.setRadioGroupId (0x7301, juce::dontSendNotification);
        b.setTooltip ("How much time fits across the plot, centered on the loudest peak");
        b.setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0)
                           | (i + 1 < kNumWindows ? juce::Button::ConnectedOnRight : 0));
        b.onClick = [this, i]
        {
            if (! m_windowBtn[(size_t) i].getToggleState() || i == m_window) return;
            selectWindow (i);
            if (onEdited) onEdited();
        };
        addAndMakeVisible (b);
    }
    const char* levels[] { "Level-matched", "As played" };
    for (int i = 0; i < 2; ++i)
    {
        auto& b = m_levelBtn[(size_t) i];
        b.setButtonText (levels[i]);
        b.setClickingTogglesState (true);
        b.setRadioGroupId (0x7302, juce::dontSendNotification);
        b.setTooltip (i == 0 ? "Post drawn at Pre's loudness, so only a change of shape shows"
                             : "Post drawn at the level it plays");
        b.setConnectedEdges (i == 0 ? juce::Button::ConnectedOnRight : juce::Button::ConnectedOnLeft);
        b.onClick = [this, i]
        {
            if (! m_levelBtn[(size_t) i].getToggleState() || (i == 0) == m_matchLevels) return;
            setMatchLevels (i == 0);
            if (onEdited) onEdited();
        };
        addAndMakeVisible (b);
    }
    m_freezeBtn.setTooltip ("Hold the picture to study it");
    m_freezeBtn.onClick = [this] { setFrozen (! m_frozen); };
    addAndMakeVisible (m_freezeBtn);
    addCurveControls();
    syncButtons();
}

void OscilloscopeView::syncButtons()
{
    for (int i = 0; i < kNumWindows; ++i)
        m_windowBtn[(size_t) i].setToggleState (i == m_window, juce::dontSendNotification);
    m_levelBtn[0].setToggleState (m_matchLevels,   juce::dontSendNotification);
    m_levelBtn[1].setToggleState (! m_matchLevels, juce::dontSendNotification);
    m_freezeBtn.setToggleState (m_frozen, juce::dontSendNotification);
    m_freezeBtn.setButtonText (m_frozen ? "Frozen" : "Freeze");
    const bool curve = m_display == Display::Curve;
    m_displayBtn[0].setToggleState (! curve, juce::dontSendNotification);
    m_displayBtn[1].setToggleState (curve,   juce::dontSendNotification);
    for (auto& b : m_levelBtn) b.setVisible (! curve);   // the curve is drawn as played
    m_trimSlider.setVisible (curve);
    m_trimSlider.setValue (m_trim, juce::dontSendNotification);
}

void OscilloscopeView::selectWindow (int i)
{
    i = juce::jlimit (0, kNumWindows - 1, i);
    if (i != m_window)
    {
        m_window = i;
        if (m_hasDisplay) measureShown();   // the same moment, a longer or shorter slice of it
    }
    syncButtons();
    repaint();
}

void OscilloscopeView::setMatchLevels (bool on)
{
    m_matchLevels = on;
    syncButtons();
    repaint();
}

void OscilloscopeView::setFrozen (bool on)
{
    m_frozen = on;
    m_lastScanMs = 0.0;   // unfrozen, the next tick looks again
    syncButtons();
    repaint();
}

//──────────────────────────────────────────────────────────────────────────────
void OscilloscopeView::saveState (juce::ValueTree& v) const
{
    v.setProperty (kWindowKey, juce::String (windowMs()) + " ms", nullptr);
    v.setProperty (kLevelsKey, kLevelValues[m_matchLevels ? 0 : 1], nullptr);
    v.setProperty (kDisplayKey, kDisplayValues[m_display == Display::Curve ? 1 : 0], nullptr);
}

void OscilloscopeView::loadState (const juce::ValueTree& v)
{
    if (v.hasProperty (kWindowKey))
    {
        const int ms = v[kWindowKey].toString().getIntValue();
        int nearest = m_window, best = std::numeric_limits<int>::max();
        for (int i = 0; ms > 0 && i < kNumWindows; ++i)
            if (std::abs (kWindowsMs[i] - ms) < best) { best = std::abs (kWindowsMs[i] - ms); nearest = i; }
        selectWindow (nearest);
    }
    if (v.hasProperty (kLevelsKey))
        setMatchLevels (v[kLevelsKey].toString() != kLevelValues[1]);
    if (v.hasProperty (kDisplayKey))
        selectDisplay (v[kDisplayKey].toString() == kDisplayValues[1] ? Display::Curve : Display::Time);
}

//──────────────────────────────────────────────────────────────────────────────
juce::Rectangle<float> OscilloscopeView::titleRow() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (kRowTop).withHeight ((float) kRowH);
}

void OscilloscopeView::resized()
{
    // Right to left along the row: Freeze, the window's length, the levels.
    auto row = titleRow().toNearestInt();
    layoutDots();
    m_freezeBtn.setBounds (row.removeFromRight (kButtonW));
    row.removeFromRight (kGroupGap);
    for (int i = kNumWindows; --i >= 0;)
        m_windowBtn[(size_t) i].setBounds (row.removeFromRight (64).withSizeKeepingCentre (64, kSegmentH));
    row.removeFromRight (kGroupGap);
    // The levels, or in their place the curve's trim.
    const auto levels = row.removeFromRight (kLevelsW);
    auto lv = levels;
    m_levelBtn[1].setBounds (lv.removeFromRight (92).withSizeKeepingCentre (92, kSegmentH));
    m_levelBtn[0].setBounds (lv.removeFromRight (120).withSizeKeepingCentre (120, kSegmentH));
    m_trimSlider.setBounds (levels.withSizeKeepingCentre (levels.getWidth(), kSegmentH));
    row.removeFromRight (kGroupGap);
    for (int i = 2; --i >= 0;)
        m_displayBtn[(size_t) i].setBounds (row.removeFromRight (kDisplayW).withSizeKeepingCentre (kDisplayW, kSegmentH));
}

juce::Rectangle<float> OscilloscopeView::plotArea() const
{
    auto a = getLocalBounds().toFloat().reduced (8.0f, 0.0f);
    a.removeFromTop (kRowTop + (float) kRowH + kRowGap);
    a.removeFromBottom (8.0f);
    return a;
}

pns::plot::Plot OscilloscopeView::plot() const
{
    const float r = shownRange();
    return { m_style, geometry(), plotArea(),
             m_zoom.x (pns::plot::Axis::linear (0.0, (double) windowMs())), m_zoom.y (pns::plot::Axis::linear (-r, r)) };
}


//──────────────────────────────────────────────────────────────────────────────
void OscilloscopeView::resetRing (double sr)
{
    m_ringRate = sr;
    m_ringLen  = (int) std::ceil (sr * (kLookBackSeconds + kWindowsMs[kNumWindows - 1] / 1000.0 + kMaxLagSeconds)) + 1024;
    m_ringPre .assign ((size_t) m_ringLen, 0.0f);
    m_ringPost.assign ((size_t) m_ringLen, 0.0f);
    m_ringWrite = 0;
    m_ringAvail = 0;
    m_totalWritten = 0;
    m_hasDisplay = false;   // a moment at another rate would be cut and labelled wrong
    m_heldPre.clear();
    m_heldPost.clear();
    for (auto& r : m_ringRaw) r.assign ((size_t) m_ringLen, 0.0f);
    for (auto& h : m_heldRaw) h.clear();
    m_points.clear();
    m_lockedSince = m_gapEnd = 0;
    m_heldForCurve = false;
    m_checked = {};   // the count starts again: an old moment's index can recur
}

void OscilloscopeView::push (float pre, float post, const Raw& raw)
{
    m_ringPre [(size_t) m_ringWrite] = pre;
    m_ringPost[(size_t) m_ringWrite] = post;
    for (int c = 0; c < kRawChannels; ++c) m_ringRaw[(size_t) c][(size_t) m_ringWrite] = raw[(size_t) c];
    if (++m_ringWrite == m_ringLen) m_ringWrite = 0;
    if (m_ringAvail < m_ringLen) ++m_ringAvail;
    ++m_totalWritten;
}

int OscilloscopeView::ringPos (uint64_t idx) const
{
    const int back = (int) (m_totalWritten - idx);   // 1 .. m_ringAvail
    const int pos  = m_ringWrite - back;
    return pos < 0 ? pos + m_ringLen : pos;
}

// Every sample goes into the ring, so the windows and the look-back mean what
// they say whatever the host's buffer size. Audio lost to a stall goes in as
// silence, so Pre and Post stay in step.
void OscilloscopeView::consumeCapture (const CaptureChunk& cap)
{
    const double sr = m_proc.getSampleRate();
    if (sr > 0.0 && sr != m_ringRate) resetRing (sr);
    if (m_ringLen == 0 || cap.n <= 0) return;

    if (cap.elapsed > (uint64_t) cap.n)
        for (uint64_t k = 0, gap = juce::jmin<uint64_t> (cap.elapsed - (uint64_t) cap.n, (uint64_t) m_ringLen); k < gap; ++k)
        {
            push (0.0f, 0.0f, {});
            m_gapEnd = m_totalWritten;   // the curve pairs nothing across the silence put in
        }

    const float* prePtr  = cap.pre .getNumChannels() > 0 ? cap.pre .getReadPointer (0) : nullptr;
    const float* postPtr = cap.post.getNumChannels() > 0 ? cap.post.getReadPointer (0) : nullptr;
    // The raw pair (a chunk of the analysis channel alone: it stands for both).
    auto rawOf = [] (const juce::AudioBuffer<float>& b, int ch)
    {
        const int c = b.getNumChannels() > ch ? ch : 0;
        return b.getNumChannels() > 0 ? b.getReadPointer (c) : nullptr;
    };
    const std::array<const float*, kRawChannels> rawPtr {
        rawOf (cap.pre, PlugNspectrPostProcessor::kCapL),  rawOf (cap.pre, PlugNspectrPostProcessor::kCapR),
        rawOf (cap.post, PlugNspectrPostProcessor::kCapL), rawOf (cap.post, PlugNspectrPostProcessor::kCapR) };
    // A runaway level from the plugin is kept as silence: the window would
    // centre on it and diagnose clipping that isn't there (#138). The ring
    // already writes NaN and Inf as silence.
    auto keep = [] (const float* p, int i) { return p != nullptr && ! pns::InvalidOutputWatch::invalid (p[i]) ? p[i] : 0.0f; };
    for (int i = 0; i < cap.n; ++i)
        push (keep (prePtr, i), keep (postPtr, i),
              { keep (rawPtr[0], i), keep (rawPtr[1], i), keep (rawPtr[2], i), keep (rawPtr[3], i) });
}

// Hold the longest window round Post's sample at peakAt, Pre read m_lag earlier.
void OscilloscopeView::hold (uint64_t peakAt, int count)
{
    m_heldPre .resize ((size_t) count);
    m_heldPost.resize ((size_t) count);
    for (auto& h : m_heldRaw) h.resize ((size_t) count);
    const uint64_t first = peakAt - (uint64_t) (count / 2);
    for (int s = 0; s < count; ++s)
    {
        const int pre = ringPos (first + (uint64_t) s - (uint64_t) m_lag), post = ringPos (first + (uint64_t) s);
        m_heldPre [(size_t) s] = m_ringPre [(size_t) pre];
        m_heldPost[(size_t) s] = m_ringPost[(size_t) post];
        for (int c = 0; c < kRawChannels; ++c)
            m_heldRaw[(size_t) c][(size_t) s] = m_ringRaw[(size_t) c][(size_t) (c < kPostL ? pre : post)];
    }
    m_heldAt     = peakAt;
    m_hasDisplay = true;
    // For the curve: locked, and Pre's first sample heard since the lock and any gap.
    m_heldForCurve = m_locked && first >= curveFrom() + (uint64_t) m_lag;
    m_heldLag = m_lag;
    measureShown();
}

int OscilloscopeView::shownCount() const
{
    const int held = (int) m_heldPost.size();
    if (m_ringRate <= 0.0) return held;   // a test's moment: all of it is the window
    return juce::jlimit (0, held, (int) std::lround (m_ringRate * windowMs() / 1000.0));
}

void OscilloscopeView::measureShown()
{
    const int n = shownCount(), first = shownFirst();
    m_shapePre  = pns::analysis::measureShape (m_heldPre .data() + first, n);
    m_shapePost = pns::analysis::measureShape (m_heldPost.data() + first, n);
    pairShown();
}

std::vector<float> OscilloscopeView::shownForTest (bool post) const
{
    if (! m_hasDisplay) return {};
    const auto& b = post ? m_heldPost : m_heldPre;
    return { b.begin() + shownFirst(), b.begin() + shownFirst() + shownCount() };
}

bool OscilloscopeView::isHeldFromEarlier() const
{
    return m_hasDisplay && m_ringRate > 0.0 && ! m_frozen
        && m_totalWritten - m_heldAt > (uint64_t) (m_ringRate * kLookBackSeconds);
}

// On the tab on show, every kRefreshMs: the longest window centred on Post's
// loudest sample of the last kLookBackSeconds, once the plugin's delay is
// known. A plugin that silences a loud input (a closed gate, a mute) shows
// Pre's loudest moment instead, delay known or not: with no output there is
// no delay to find. Otherwise silence keeps the last picture.
void OscilloscopeView::update()
{
    if (! isVisible() || m_ringAvail == 0) return;
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    noteRawOutput (nowMs);
    if (m_frozen && m_hasDisplay) return;
    if (nowMs - m_lastScanMs < kRefreshMs) return;
    m_lastScanMs = nowMs;

    const double sr = m_ringRate;
    const int count = (int) std::lround (sr * kWindowsMs[kNumWindows - 1] / 1000.0);
    const int before = count / 2, after = count - before;
    const int lag = m_aligned ? juce::jmin (m_lag, (int) (sr * kMaxLagSeconds)) : 0;

    // A peak needs a whole window round it, and Pre's copy of it in the ring.
    if (m_totalWritten < (uint64_t) after) return;
    const uint64_t back = (uint64_t) (sr * kLookBackSeconds);
    uint64_t lo = oldest() + (uint64_t) before + (uint64_t) lag;
    if (m_totalWritten > back) lo = std::max (lo, m_totalWritten - back);
    if (m_display == Display::Curve && m_locked)   // the curve's moment: heard since the lock, past any gap
        lo = std::max (lo, curveFrom() + (uint64_t) before + (uint64_t) lag);
    const uint64_t hi = m_totalWritten - (uint64_t) after;   // the last index with a whole window after it
    if (lo > hi) return;

    auto peak = loudest (m_ringPost, lo, hi, 0);
    bool fromInput = false;
    if (peak.level <= kSilentPeak && rawOutputSilent (nowMs))
    {
        const auto in = loudest (m_ringPre, lo, hi, lag);
        if (in.level >= kLoudInputPeak) { peak = in; fromInput = true; }
    }
    if (peak.level <= kSilentPeak) return;
    if (! m_aligned && ! fromInput)   // the output has audio: wait for its delay
    {
        if (outputSilent()) m_hasDisplay = false;   // the silent moment no longer says what plays
        return;
    }

    m_lag = lag;
    hold (peak.at, count);
}

OscilloscopeView::Peak OscilloscopeView::loudest (const std::vector<float>& ring, uint64_t lo, uint64_t hi, int offset) const
{
    Peak peak { lo, -1.0f };
    int pos = ringPos (lo - (uint64_t) offset);
    for (uint64_t i = lo; i <= hi; ++i)
    {
        const float v = std::abs (ring[(size_t) pos]);
        if (v > peak.level) peak = { i, v };
        if (++pos == m_ringLen) pos = 0;
    }
    return peak;
}

bool OscilloscopeView::outputSilent() const
{
    return m_hasDisplay && m_shapePost.peak <= kSilentPeak && m_shapePre.peak >= kLoudInputPeak;
}

// The analysed channel can be empty while the plugin plays (Side of mono, one
// side of a hard pan): the processor's level of every raw output channel tells.
// It is one block's, so a tick that heard it holds it for the look-back.
void OscilloscopeView::noteRawOutput (double nowMs)
{
    if (m_proc.getPostInputDb() > juce::Decibels::gainToDecibels (kSilentPeak)) m_rawLoudMs = nowMs;
}

juce::String OscilloscopeView::titleTech() const
{
    if (isHeldFromEarlier()) return "the last loud moment, held: quiet since";
    if (outputSilent())      return "the input's loudest moment of the last 2 s: the output is silent";
    return "the loudest moment of the last 2 s";
}

void OscilloscopeView::setSnapshotForTest (const std::vector<float>& pre, const std::vector<float>& post)
{
    const size_t n = std::min (pre.size(), post.size());
    m_heldPre .assign (pre.begin(),  pre.begin()  + (std::ptrdiff_t) n);
    m_heldPost.assign (post.begin(), post.begin() + (std::ptrdiff_t) n);
    m_ringRate = 0.0;   // no ring: the moment given is the window
    m_heldAt   = m_totalWritten;
    m_hasDisplay = n > 1;
    m_heldRaw = { m_heldPre, m_heldPre, m_heldPost, m_heldPost };
    m_heldForCurve = true;   // a test's moment comes lined up
    m_checked = {};
    m_heldLag = m_lag;
    if (m_hasDisplay) measureShown();
    repaint();
}

//──────────────────────────────────────────────────────────────────────────────
// Post's display gain: matched to Pre's loudness (RMS), or 1 = as played.
// Bounded to ±24 dB so a near-silent output isn't blown up into noise.
float OscilloscopeView::postGain() const
{
    if (outputSilent()) return 1.0f;   // a silenced output's residue isn't blown up to the input's loudness
    return (m_matchLevels && m_shapePost.rms > 1.0e-6f && m_shapePre.rms > 1.0e-6f)
         ? juce::jlimit (1.0f / 16.0f, 16.0f, m_shapePre.rms / m_shapePost.rms) : 1.0f;
}

// The smallest of 1 / 0.5 / 0.25 / 0.125 that fits both traces, so quiet
// material still fills the height.
float OscilloscopeView::shownRange() const
{
    const float tallest = juce::jmax (m_shapePre.peak, m_shapePost.peak * postGain());
    float range = 1.0f;
    while (range > 0.125f && tallest > 0.0f && tallest < range * 0.45f) range *= 0.5f;
    return range;
}

void OscilloscopeView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    if (m_display == Display::Curve) { paintCurve (g); return; }
    const auto p = plot();
    if (! p.isValid()) return;

    const float range = shownRange();
    const juce::String title = "Waveform";
    const juce::String tech  = titleTech();
    p.drawTitle (g, title, tech);
    p.drawWell (g);
    drawGrid (g, p, range);

    if ((m_hasDisplay ? shownCount() : 0) > 1)
    {
        drawTraces (g, p, range);
        m_zoom.drawBand (g, p);
        drawHeaderLegend (g, p, legendItems(), title, tech);
    }
    else
    {
        g.setFont (m_style.legendFont.withHeight (m_style.legendFont.getHeight() + 2.0f));
        g.setColour (m_style.legendText);
        g.drawText (idleMessage(), p.rect().toNearestInt(), juce::Justification::centred);
    }
}

// Amplitude ticks: ±range, its halves and 0, the edges labelled but unlined (a
// line there would square off the well's rounded corners). Zoomed (#57),
// round steps for the range shown, none on an edge, labelled to the step
// (3 decimals would repeat at the narrowest zoom) in amplitudeText's style.
OscilloscopeView::Ticks OscilloscopeView::amplitudeTicks (const pns::plot::Plot& p, float range)
{
    Ticks t;
    if (p.yAxis().clamp)
    {
        for (const float v : { range, range * 0.5f, 0.0f, -range * 0.5f, -range })
            (std::abs (v) == range ? t.edges : t.lines).push_back ({ (double) v, pns::waveshaper::amplitudeLabel (v) });
        return t;
    }
    const auto k = pns::plot::linearTicks (p.yAxis(), 6);
    const double step = k.size() >= 2 ? k[1].value - k[0].value : 1.0;
    for (const auto& tick : k)
    {
        auto s = pns::plot::valueLabel (std::abs (tick.value), step);
        if (s.containsChar ('.')) s = s.trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
        t.lines.push_back ({ tick.value, (tick.value < 0.0 && s != "0" ? kMinus : juce::String()) + s });
    }
    return t;
}

// Time ticks: fifths of the window, the ends unlined; zoomed, round steps.
OscilloscopeView::Ticks OscilloscopeView::timeTicks (const pns::plot::Plot& p) const
{
    Ticks t;
    if (! p.xAxis().clamp)
    {
        for (const auto& tick : pns::plot::linearTicks (p.xAxis(), 6)) t.lines.push_back ({ tick.value, tick.label + " ms" });
        return t;
    }
    const int ms = windowMs();
    for (int i = 0; i <= 5; ++i)
    {
        const double v = ms * i / 5.0;
        (i == 0 || i == 5 ? t.edges : t.lines).push_back ({ v, juce::String (v, v == std::floor (v) ? 0 : 1) + " ms" });
    }
    return t;
}

void OscilloscopeView::drawGrid (juce::Graphics& g, const pns::plot::Plot& p, float range) const
{
    const auto y = amplitudeTicks (p, range), x = timeTicks (p);
    p.drawYGrid (g, y.lines);
    p.drawXGrid (g, x.lines);
    auto labelsOnly = m_style;
    labelsOnly.grid = juce::Colours::transparentBlack;
    const pns::plot::Plot edges (labelsOnly, geometry(), p.area(), p.xAxis(), p.yAxis());
    edges.drawYGrid (g, y.edges);
    edges.drawXGrid (g, x.edges);
}

// In the well: the output's peak lines, then Pre's trace and Post's.
void OscilloscopeView::drawTraces (juce::Graphics& g, const pns::plot::Plot& p, float range) const
{
    juce::Graphics::ScopedSaveState clip (g);
    p.clipToWell (g);
    const float gain = postGain();
    drawCeiling (g, p, juce::jmin (m_shapePost.peak * gain, range));
    p.strokePre  (g, tracePath (p, m_heldPre, 1.0f, range));
    p.strokePost (g, tracePath (p, m_heldPost, gain, range));
}

// The output's peak, at its height as drawn: the ceiling it reached. One path
// per line (a dashed stroke joins a path's sub-paths), each on a pixel row's
// centre so it draws crisp.
void OscilloscopeView::drawCeiling (juce::Graphics& g, const pns::plot::Plot& p, float ceilY) const
{
    const auto pr = p.rect();
    for (const float s : { 1.0f, -1.0f })
    {
        const float y = std::floor (p.y (s * ceilY)) + 0.5f;
        juce::Path ceiling;
        ceiling.startNewSubPath (pr.getX(), y);
        ceiling.lineTo (pr.getRight(), y);
        p.strokeReference (g, ceiling, m_style.ceiling);
    }
}

// One side's window on show, scaled by k. Each sample where it falls; with
// more samples than pixels, each column's lowest and highest in the order they
// come, so a one-sample click is drawn and nothing aliases. Zoomed in time
// (#57): the samples in view, and one past each end. On the well's top or
// bottom (full scale, or a zoom's edge) a trace keeps half its stroke inside
// (#153); past a zoomed edge it runs on and the well clips it. Never past
// ±range: not an Inf sample either.
juce::Path OscilloscopeView::tracePath (const pns::plot::Plot& p, const std::vector<float>& held, float k, float range) const
{
    const int n = shownCount();
    const float* buf = held.data() + shownFirst();
    const auto pr = p.rect();
    const int cols = juce::jmax (2, (int) pr.getWidth());
    const bool zx = ! p.xAxis().clamp;
    const double perMs = (double) (n - 1) / (double) windowMs();
    const int i0 = zx ? juce::jlimit (0, n - 1, (int) std::floor (juce::jmin (p.xAxis().lo, p.xAxis().hi) * perMs)) : 0;
    const int i1 = zx ? juce::jlimit (0, n - 1, (int) std::ceil  (juce::jmax (p.xAxis().lo, p.xAxis().hi) * perMs)) : n - 1;
    const int m  = i1 - i0 + 1;
    const float inset = juce::jmax (m_style.preStroke, m_style.postStroke);
    const float ylo = (float) juce::jmin (p.yAxis().lo, p.yAxis().hi), yhi = (float) juce::jmax (p.yAxis().lo, p.yAxis().hi);

    juce::Path path;
    bool started = false;   // (a lone start point still reads as an empty path)
    auto add = [&] (int i)
    {
        const float x = zx ? p.x ((double) i / perMs)
                           : pr.getX() + pr.getWidth() * (float) i / (float) (n - 1);
        const float a = juce::jlimit (-range, range, buf[i] * k);
        const float y = a >= ylo && a <= yhi ? p.yInWell (p.y (a), inset) : p.y (a);
        if (! started) { path.startNewSubPath (x, y); started = true; }
        else             path.lineTo (x, y);
    };
    if (m <= cols)
    {
        for (int i = i0; i <= i1; ++i) add (i);
        return path;
    }
    for (int c = 0; c < cols; ++c)
    {
        const int a = i0 + (int) ((int64_t) c * m / cols), b = i0 + (int) ((int64_t) (c + 1) * m / cols);
        int lo = a, hi = a;
        for (int i = a + 1; i < b; ++i)
        {
            if (buf[i] < buf[lo]) lo = i;
            if (buf[i] > buf[hi]) hi = i;
        }
        add (std::min (lo, hi));
        if (lo != hi) add (std::max (lo, hi));
    }
    return path;
}

// Level-matched, the peak line is drawn where Post is (scaled), so it says so.
std::vector<pns::plot::LegendItem> OscilloscopeView::legendItems() const
{
    const float gain = postGain();
    const float peakDb = juce::Decibels::gainToDecibels (m_shapePost.peak, -90.0f);
    const bool scaled = std::abs (gain - 1.0f) > 0.01f;
    return { { "Into your plugin", m_style.pre },
             { "Output peak " + juce::String (peakDb, 1).replace ("-", kMinus) + " dBFS"
                   + (scaled ? ", level-matched" : ""), m_style.ceiling, true },
             { scaled ? "Out of your plugin (level-matched)" : "Out of your plugin", m_style.post } };
}

// In the title's row when it fits right of the title (drawTitle's layout:
// 2 px in, the plain name, 8 px, the technical term), else where the plot puts it.
void OscilloscopeView::drawHeaderLegend (juce::Graphics& g, const pns::plot::Plot& p,
                                         const std::vector<pns::plot::LegendItem>& legend,
                                         const juce::String& title, const juce::String& tech) const
{
    auto textW = [] (const juce::Font& font, const juce::String& t)
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (font, t, 0.0f, 0.0f);
        return ga.getBoundingBox (0, -1, true).getWidth();
    };
    const auto pr = p.rect();
    const float titleRight = p.area().getX() + 2.0f + textW (m_style.titleFont, title.toUpperCase())
                           + 8.0f + textW (m_style.titleTechFont, tech);
    const juce::Rectangle<float> header (pr.getX(), p.area().getY(), pr.getWidth(), 14.0f);
    if (p.legendWidth (legend) + 16.0f <= header.getRight() - titleRight) p.drawLegend (g, legend, header);
    else                                                                  p.drawLegend (g, legend);
}

juce::String OscilloscopeView::idleMessage() const
{
    return m_proc.isChannelSilent() ? pns::channelSilentText (m_proc.getChannelMode())
                                    : juce::String (PnsNames::kOscIdle);
}

PnsTheme::Summary OscilloscopeView::summary() const
{
    if (m_proc.isChannelSilent())   // Side of a mono track, say (#164)
        return { idleMessage() };
    if (! m_hasDisplay)   // audio, but the delay not yet known: say what it waits for
        return { m_ringAvail > 0 && ! m_aligned ? juce::String ("Lining up Pre and Post first")
                                                : idleMessage() };

    const juce::String outPk (juce::Decibels::gainToDecibels (m_shapePost.peak, -90.0f), 1);
    // With music, a snapshot is a few random milliseconds; a steady tone makes
    // any change to the shape unmistakable, so say so until the tone is on.
    const juce::String advice = m_toneOn ? juce::String()
        : juce::String (PnsNames::kOscToneTip);

    if (outputSilent())
        return { "Silent output  -  under " + juce::String (juce::roundToInt (juce::Decibels::gainToDecibels (kSilentPeak)))
                     + " dBFS while the input peaks at "
                     + juce::String (juce::Decibels::gainToDecibels (m_shapePre.peak), 1) + " dBFS" + advice,
                 false, "Output peak", outPk, "dBFS" };

    if (m_shapePost.peak >= 0.999f)
        return { "Hitting 0 dBFS  -  the tops are being cut off (clipping)" + advice, true,
                 "Output peak", outPk, "dBFS" };

    using pns::analysis::ShapeChange;
    const float levelDb = (m_shapePre.rms > 1.0e-6f && m_shapePost.rms > 1.0e-6f)
                        ? 20.0f * std::log10 (m_shapePost.rms / m_shapePre.rms) : 0.0f;
    juce::String head;
    switch (pns::analysis::classifyShape (m_shapePre, m_shapePost))
    {
        case ShapeChange::HardClip: head = "Flat tops  -  hard clipping squares off the peaks"; break;
        case ShapeChange::Rounded:  head = "Rounds off the peaks  -  soft clipping or saturation"; break;
        case ShapeChange::Sharper:  head = "Sharper peaks than the input  -  adds edges or transients"; break;
        case ShapeChange::Unchanged:
            head = std::abs (levelDb) >= 0.5f
                 ? "Shape unchanged  -  just " + juce::String (std::abs (levelDb), 1) + " dB "
                   + (levelDb < 0.0f ? "quieter" : "louder")
                 : juce::String ("Shape unchanged");
            break;
    }

    return { head + advice, false, "Output peak", outPk, "dBFS" };
}

//==============================================================================
pns::exporting::Table OscilloscopeView::exportTable() const
{
    if (m_display == Display::Curve) return curveTable();
    pns::exporting::Table t;
    const int n = shownCount(), first = shownFirst();
    t.settings = { { "Window (ms)", juce::String (windowMs()) },
                   { "Sample rate (Hz)", juce::String (m_ringRate, 0) },
                   { "Output level-matched", matchesLevels() ? "yes" : "no" },
                   { "Output gain shown", juce::String (postGain(), 4) } };
    t.xName = "Time (ms)";
    if (! m_hasDisplay || n < 2 || first < 0 || first + n > (int) m_heldPost.size() || first + n > (int) m_heldPre.size())
        return t;
    for (int i = 0; i < n; ++i) t.x.push_back ((double) i / (n - 1) * windowMs());
    auto& pre = t.add ("Into your plugin").values;
    for (int i = 0; i < n; ++i) pre[(size_t) i] = m_heldPre[(size_t) (first + i)];
    auto& out = t.add ("Out of your plugin").values;   // as drawn: level-matched when asked
    const float g = postGain();
    for (int i = 0; i < n; ++i) out[(size_t) i] = m_heldPost[(size_t) (first + i)] * g;
    return t;
}

