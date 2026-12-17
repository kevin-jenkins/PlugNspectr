#include "../PnsNames.h"
#include "OscilloscopeView.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
// Where the plot sits under the toolbar, as on the TEST tabs.
pns::plot::PlotGeometry geometry()
{
    pns::plot::PlotGeometry geo;
    geo.marginL = 44.0f; geo.marginR = 8.0f; geo.marginT = 22.0f; geo.marginB = 22.0f;
    geo.dottedGrid = false;
    geo.xLabelGap = 4.0f; geo.xLabelH = 14.0f; geo.xLabelW = 44.0f;
    geo.yLabelInset = 0.0f; geo.yLabelPad = 6.0f; geo.yLabelH = 14.0f;
    geo.zeroLabelBright = false;
    return geo;
}

const juce::String kMinus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));

// An amplitude as the axis shows it: 1, 0.5, 0.25, 0.125, with a sign.
juce::String amplitudeText (float v)
{
    const juce::String t = juce::String (std::abs (v), 3).trimCharactersAtEnd ("0").trimCharactersAtEnd (".");
    return (v < 0.0f ? kMinus : juce::String()) + t;
}

// Saved under the keys the old settings pill used, so a project saved before
// keeps its choice: its 10 and 50 ms read as the nearest windows now.
const juce::Identifier kWindowKey ("opt_Zoom"), kLevelsKey ("opt_Levels");
const char* const kLevelValues[] { "Matched", "As played" };
} // namespace

//==============================================================================
OscilloscopeView::OscilloscopeView (PlugNspectrPostProcessor& p)
    : m_ringPre ((size_t) kRingLen, 0.0f), m_ringPost ((size_t) kRingLen, 0.0f),
      m_displayPre ((size_t) kMaxCapture, 0.0f), m_displayPost ((size_t) kMaxCapture, 0.0f),
      m_proc (p)
{
    for (int i = 0; i < kNumWindows; ++i)
    {
        auto& b = m_windowBtn[(size_t) i];
        b.setButtonText (juce::String (kWindowsMs[i]) + " ms");
        b.setClickingTogglesState (true);
        b.setRadioGroupId (0x7301, juce::dontSendNotification);
        b.setTooltip ("How much time fits across the plot, centred on the loudest peak");
        b.setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0)
                           | (i + 1 < kNumWindows ? juce::Button::ConnectedOnRight : 0));
        b.onClick = [this, i] { if (m_windowBtn[(size_t) i].getToggleState()) selectWindow (i); };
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
        b.onClick = [this, i] { if (m_levelBtn[(size_t) i].getToggleState()) setMatchLevels (i == 0); };
        addAndMakeVisible (b);
    }
    m_freezeBtn.setTooltip ("Hold the picture to study it");
    m_freezeBtn.onClick = [this] { setFrozen (! m_frozen); };
    addAndMakeVisible (m_freezeBtn);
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
}

void OscilloscopeView::selectWindow (int i)
{
    i = juce::jlimit (0, kNumWindows - 1, i);
    if (i != m_window)
    {
        m_window     = i;
        m_hasDisplay = false;   // a new window needs a fresh snapshot, frozen or not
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
    m_lastCaptureMs = 0.0;   // unfrozen, the next tick takes a new picture
    syncButtons();
    repaint();
}

//──────────────────────────────────────────────────────────────────────────────
void OscilloscopeView::saveState (juce::ValueTree& v) const
{
    v.setProperty (kWindowKey, juce::String (windowMs()) + " ms", nullptr);
    v.setProperty (kLevelsKey, kLevelValues[m_matchLevels ? 0 : 1], nullptr);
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
    m_freezeBtn.setBounds (row.removeFromRight (kButtonW));
    row.removeFromRight (kGroupGap);
    for (int i = kNumWindows; --i >= 0;)
        m_windowBtn[(size_t) i].setBounds (row.removeFromRight (64).withSizeKeepingCentre (64, kSegmentH));
    row.removeFromRight (kGroupGap);
    m_levelBtn[1].setBounds (row.removeFromRight (92).withSizeKeepingCentre (92, kSegmentH));
    m_levelBtn[0].setBounds (row.removeFromRight (120).withSizeKeepingCentre (120, kSegmentH));
}

pns::plot::Plot OscilloscopeView::plot() const
{
    auto a = getLocalBounds().toFloat().reduced (8.0f, 0.0f);
    a.removeFromTop (kRowTop + (float) kRowH + kRowGap);
    a.removeFromBottom (8.0f);
    const float r = shownRange();
    return { m_style, geometry(), a,
             pns::plot::Axis::linear (0.0, (double) windowMs()), pns::plot::Axis::linear (-r, r) };
}

//──────────────────────────────────────────────────────────────────────────────
float OscilloscopeView::ringGet (const std::vector<float>& buf, uint64_t idx) const
{
    const uint64_t oldest = m_totalWritten - (uint64_t) m_ringAvail;
    if (idx < oldest || idx >= m_totalWritten) return 0.0f;
    const int offset = (int) (idx - oldest);
    const int pos    = ((m_ringWrite - m_ringAvail + offset) % kRingLen + kRingLen) % kRingLen;
    return buf[(size_t) pos];
}

// Every sample goes into the ring, so the windows and the look-back mean what
// they say whatever the host's buffer size.
void OscilloscopeView::consumeCapture (const CaptureChunk& cap)
{
    const int n = cap.n;
    if (n <= 0) return;
    const float* prePtr  = cap.pre .getReadPointer (0);
    const float* postPtr = cap.post.getReadPointer (0);

    for (int i = 0; i < n; ++i)
    {
        m_ringPre [(size_t) m_ringWrite] = prePtr  ? prePtr [i] : 0.0f;
        m_ringPost[(size_t) m_ringWrite] = postPtr ? postPtr[i] : 0.0f;
        m_ringWrite = (m_ringWrite + 1) % kRingLen;
        if (m_ringAvail < kRingLen) ++m_ringAvail;
    }
    m_totalWritten += (uint64_t) n;
}

void OscilloscopeView::takeSnapshot (uint64_t peakAt, int count)
{
    const uint64_t first = peakAt - (uint64_t) (count / 2);
    for (int s = 0; s < count; ++s)
    {
        m_displayPre [(size_t) s] = ringGet (m_ringPre,  first + (uint64_t) s - (uint64_t) m_lag);
        m_displayPost[(size_t) s] = ringGet (m_ringPost, first + (uint64_t) s);
    }
    m_displayCount = count;
    m_hasDisplay   = true;
    m_shapePre  = pns::analysis::measureShape (m_displayPre .data(), m_displayCount);
    m_shapePost = pns::analysis::measureShape (m_displayPost.data(), m_displayCount);
}

// A new picture, at most every kRefreshMs: the window centred on Post's
// loudest sample of the last kLookBackSeconds, Pre read m_lag earlier.
void OscilloscopeView::update()
{
    const double sr = m_proc.getSampleRate();
    if (sr <= 0.0 || m_ringAvail == 0) return;

    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    if (m_frozen && m_hasDisplay) return;
    if (m_hasDisplay && nowMs - m_lastCaptureMs < kRefreshMs) return;

    const int count = juce::jmin ((int) (sr * windowMs() / 1000.0), kMaxCapture);
    if (count <= 1) return;
    const int before = count / 2, after = count - before;

    // A peak needs a whole window round it, and Pre's copy of it in the ring.
    if (m_totalWritten < (uint64_t) after) return;
    const uint64_t oldest = m_totalWritten - (uint64_t) m_ringAvail;
    const uint64_t back   = (uint64_t) (sr * kLookBackSeconds);
    uint64_t lo = oldest + (uint64_t) before + (uint64_t) m_lag;
    if (m_totalWritten > back) lo = std::max (lo, m_totalWritten - back);
    const uint64_t hi = m_totalWritten - (uint64_t) after;   // the last index with a whole window after it
    if (lo > hi) return;

    uint64_t peakAt = lo;
    float    peak   = -1.0f;
    for (uint64_t i = lo; i <= hi; ++i)
    {
        const float v = std::abs (ringGet (m_ringPost, i));
        if (v > peak) { peak = v; peakAt = i; }
    }
    // Silence (under about -54 dBFS) keeps the last picture.
    if (peak <= 0.002f) return;

    takeSnapshot (peakAt, count);
    m_lastCaptureMs = nowMs;
}

void OscilloscopeView::setSnapshotForTest (const std::vector<float>& pre, const std::vector<float>& post)
{
    const int n = juce::jmin ((int) pre.size(), (int) post.size(), kMaxCapture);
    std::copy (pre.begin(),  pre.begin()  + n, m_displayPre.begin());
    std::copy (post.begin(), post.begin() + n, m_displayPost.begin());
    m_displayCount = n;
    m_hasDisplay   = n > 1;
    m_shapePre  = pns::analysis::measureShape (m_displayPre .data(), n);
    m_shapePost = pns::analysis::measureShape (m_displayPost.data(), n);
    repaint();
}

//──────────────────────────────────────────────────────────────────────────────
// Post's display gain: matched to Pre's loudness (RMS), or 1 = as played.
// Bounded to ±24 dB so a near-silent output isn't blown up into noise.
float OscilloscopeView::postGain() const
{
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
    const auto p = plot();
    if (! p.isValid()) return;

    const float range = shownRange(), gain = postGain();
    const auto  pr = p.rect();
    const juce::String title = "Waveform", tech = "the loudest moment of the last 2 s";
    p.drawTitle (g, title, tech);
    p.drawWell (g);

    // Ticks at the well's edges get their labels but no line: a line there
    // would square off the rounded corners, or fall just outside the well.
    std::vector<pns::plot::Tick> yLines, yEdges, xLines, xEdges;
    for (const float v : { range, range * 0.5f, 0.0f, -range * 0.5f, -range })
        (std::abs (v) == range ? yEdges : yLines).push_back ({ (double) v, amplitudeText (v) });
    const int ms = windowMs();
    for (int i = 0; i <= 5; ++i)
    {
        const double t = ms * i / 5.0;
        (i == 0 || i == 5 ? xEdges : xLines).push_back ({ t, juce::String (t, t == std::floor (t) ? 0 : 1) + " ms" });
    }
    p.drawYGrid (g, yLines);
    p.drawXGrid (g, xLines);
    auto labelsOnly = m_style;
    labelsOnly.grid = juce::Colours::transparentBlack;
    const pns::plot::Plot edges (labelsOnly, geometry(), p.area(), p.xAxis(), p.yAxis());
    edges.drawYGrid (g, yEdges);
    edges.drawXGrid (g, xEdges);

    std::vector<pns::plot::LegendItem> legend;
    if (m_hasDisplay && m_displayCount > 1)
    {
        {
            juce::Graphics::ScopedSaveState clip (g);
            p.clipToWell (g);

            // The output's peak, at its height as drawn: the ceiling it reached.
            const float ceilY = juce::jmin (m_shapePost.peak * gain, range);
            // One path per line (a dashed stroke joins a path's sub-paths),
            // each on a pixel row's centre so it draws crisp.
            for (const float s : { 1.0f, -1.0f })
            {
                const float y = std::floor (p.y (s * ceilY)) + 0.5f;
                juce::Path ceiling;
                ceiling.startNewSubPath (pr.getX(), y);
                ceiling.lineTo (pr.getRight(), y);
                p.strokeReference (g, ceiling, m_style.ceiling);
            }

            const int pts = juce::jmin (m_displayCount, juce::jmax (2, (int) pr.getWidth()));
            auto trace = [&] (const std::vector<float>& buf, float k)
            {
                juce::Path path;
                const float step = (float) (m_displayCount - 1) / (float) (pts - 1);
                for (int i = 0; i < pts; ++i)
                {
                    const float f = (float) i * step;
                    const int   a = (int) f, b = juce::jmin (a + 1, m_displayCount - 1);
                    const float v = (buf[(size_t) a] + (f - (float) a) * (buf[(size_t) b] - buf[(size_t) a])) * k;
                    const float x = pr.getX() + pr.getWidth() * (float) i / (float) (pts - 1);
                    const float y = p.y (juce::jlimit (-range, range, v));
                    if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
                }
                return path;
            };
            p.strokePre  (g, trace (m_displayPre, 1.0f));
            p.strokePost (g, trace (m_displayPost, gain));
        }

        const float peakDb = juce::Decibels::gainToDecibels (m_shapePost.peak, -90.0f);
        legend.push_back ({ "Into your plugin", m_style.pre });
        legend.push_back ({ "Output peak " + juce::String (peakDb, 1).replace ("-", kMinus) + " dBFS",
                            m_style.ceiling, true });
        legend.push_back ({ m_matchLevels && std::abs (gain - 1.0f) > 0.01f ? "Out of your plugin (level-matched)"
                                                                             : "Out of your plugin", m_style.post });
    }
    else
    {
        g.setFont (m_style.legendFont.withHeight (m_style.legendFont.getHeight() + 2.0f));
        g.setColour (m_style.legendText);
        g.drawText (PnsNames::kOscIdle, pr.toNearestInt(), juce::Justification::centred);
    }
    p.drawOutline (g);

    if (! legend.empty())
    {
        auto textW = [] (const juce::Font& font, const juce::String& t)
        {
            juce::GlyphArrangement ga;
            ga.addLineOfText (font, t, 0.0f, 0.0f);
            return ga.getBoundingBox (0, -1, true).getWidth();
        };
        // drawTitle's layout: 2 px in, the plain name, 8 px, the technical term.
        const float titleRight = p.area().getX() + 2.0f + textW (m_style.titleFont, title.toUpperCase())
                               + 8.0f + textW (m_style.titleTechFont, tech);
        const juce::Rectangle<float> header (pr.getX(), p.area().getY(), pr.getWidth(), 14.0f);
        if (p.legendWidth (legend) + 16.0f <= header.getRight() - titleRight) p.drawLegend (g, legend, header);
        else                                                                  p.drawLegend (g, legend);
    }
}

PnsTheme::Summary OscilloscopeView::summary() const
{
    if (! m_hasDisplay)
        return { PnsNames::kOscIdle };

    const juce::String outPk (juce::Decibels::gainToDecibels (m_shapePost.peak, -90.0f), 1);
    // With music, a snapshot is a few random milliseconds; a steady tone makes
    // any change to the shape unmistakable, so say so until the tone is on.
    const juce::String advice = m_toneOn ? juce::String()
        : juce::String (PnsNames::kOscToneTip);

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
