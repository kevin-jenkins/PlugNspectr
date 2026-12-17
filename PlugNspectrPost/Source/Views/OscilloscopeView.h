#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "ViewCommon.h"
#include "Plot.h"
#include "../../../BiltroyScope/Source/Theme/ScopePlotStyle.h"
#include "PlotZoom.h"

#include <vector>

//==============================================================================
// Waveform view (kevin-jenkins/biltroy-bench-backlog#103): the loudest moment
// of the last 2 seconds, going in and coming out, with the output's peak
// marked. The toolbar sets the window's length and whether Post is drawn
// level-matched to Pre, and Freeze holds the picture.
//==============================================================================
class OscilloscopeView : public juce::Component,
                         public pns::exporting::Source
{
public:
    explicit OscilloscopeView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // #58: The shown moment: time, then the samples into and out of the plugin.
    pns::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();   // the tab on show: a new picture at most every kRefreshMs
    void setPlotStyle (const pns::plot::PlotStyle& s) { m_style = s; repaint(); }

    // Saved: the window's length and the level matching. Freeze is not: a
    // reopened project has nothing held to show.
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);

    // Post-vs-Pre latency (from the LagTracker): Pre is read this many samples
    // earlier so both traces show the same moment. Until the lag is known
    // (`aligned`), no new picture is taken: an unaligned Pre reads as a
    // change of shape.
    // The delay found, look again at the next tick rather than wait a refresh.
    void setLagSamples (int lag, bool aligned)
    {
        if (aligned && ! m_aligned) m_lastScanMs = 0.0;
        m_lag = juce::jmax (0, lag);
        m_aligned = aligned;
    }
    void consumeCapture (const CaptureChunk& cap);   // every tick, whichever tab shows
    void setToneActive (bool on) { m_toneOn = on; }   // steers the headline's advice
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner

    // The window's lengths, shortest first, and the one a new window opens on.
    static constexpr int    kNumWindows = 3;
    static constexpr int    kWindowsMs[kNumWindows] { 5, 20, 100 };
    static constexpr int    kDefaultWindow = 1;
    static constexpr double kLookBackSeconds = 2.0;   // the loudest moment is looked for this far back
    static constexpr double kMaxLagSeconds = 0.25;    // the LagTracker's longest delay
    static constexpr double kRefreshMs = 250.0;       // how often the look-back is scanned
    static constexpr float  kSilentPeak = 0.002f;     // a peak at or under this (about -54 dBFS) is silence
    static constexpr float  kLoudInputPeak = 0.02f;   // an input this loud (-34 dBFS) silenced is worth showing

    // The toolbar, as the TEST tabs' row (TransferView's sizes).
    static constexpr int   kControlH = 32, kSegmentH = 28;
    static constexpr float kRowTop = 4.0f, kRowGap = 8.0f;
    static constexpr int   kRowH = kControlH, kButtonW = 78, kGroupGap = 10;

    int  windowMs() const noexcept      { return kWindowsMs[m_window]; }
    bool matchesLevels() const noexcept { return m_matchLevels; }
    bool isFrozen() const noexcept      { return m_frozen; }
    bool hasSnapshot() const noexcept   { return m_hasDisplay; }
    // The picture is older than the look-back: the audio since has been quiet.
    bool isHeldFromEarlier() const;

    // Test seams
    juce::TextButton& windowButtonForTest (int i) { return m_windowBtn[(size_t) i]; }
    juce::TextButton& levelButtonForTest (int i)  { return m_levelBtn[(size_t) i]; }
    juce::TextButton& freezeButtonForTest()       { return m_freezeBtn; }
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    juce::String titleTechForTest() const { return titleTech(); }
    juce::Rectangle<float> plotAreaForTest() const { return plot().area(); }
    pns::plot::Axis timeAxisForTest() const { return plot().xAxis(); }
    pns::plot::Zoom& zoomForTest() noexcept { return m_zoom; }

    // Zoom (#57): drag, wheel, double-click.
    void mouseDown (const juce::MouseEvent& e) override        { m_zoom.down (e.position, plot()); }
    void mouseDrag (const juce::MouseEvent& e) override        { if (m_zoom.drag (e.position)) repaint(); }
    void mouseUp   (const juce::MouseEvent& e) override        { if (m_zoom.up (e.position, plot())) repaint(); }
    void mouseDoubleClick (const juce::MouseEvent& e) override { if (m_zoom.doubleClick (e.position, plot())) repaint(); }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (m_zoom.wheel (e.position, w, plot())) repaint();
    }
    // A held moment without audio, Pre then Post, centred on its peak; the
    // window on show is its middle.
    void setSnapshotForTest (const std::vector<float>& pre, const std::vector<float>& post);
    // The y of an amplitude in the plot as drawn now (its range and Post's gain).
    float yForTest (float amplitude) const { return plot().y (amplitude); }
    float postGainForTest() const { return postGain(); }
    // The window on show: Pre's or Post's samples.
    std::vector<float> shownForTest (bool post) const;

public:
    std::function<void()> onEdited;   // the window or levels changed by a click (#137)
private:
    pns::plot::Zoom m_zoom;
    // The ring: the look-back, plus the longest window, plus the longest lag,
    // at the host's rate. A new rate starts it again.
    std::vector<float> m_ringPre, m_ringPost;
    int      m_ringLen   = 0;
    double   m_ringRate  = 0.0;
    int      m_ringWrite = 0;
    int      m_ringAvail = 0;
    uint64_t m_totalWritten = 0;
    void resetRing (double sr);
    void push (float pre, float post);
    uint64_t oldest() const { return m_totalWritten - (uint64_t) m_ringAvail; }
    int  ringPos (uint64_t idx) const;   // idx in [oldest(), m_totalWritten)

    // The held moment: the longest window round the peak, so every window is
    // a slice of the same moment and a new one never needs the ring.
    std::vector<float> m_heldPre, m_heldPost;
    uint64_t m_heldAt = 0;        // the peak's index in the ring's count
    bool     m_hasDisplay = false;
    int  shownCount() const;      // the window's samples within the held moment
    int  shownFirst() const { return ((int) m_heldPost.size() - shownCount()) / 2; }
    void measureShown();          // the shapes of the window on show

    int    m_window = kDefaultWindow;
    bool   m_frozen = false;
    double m_lastScanMs = 0.0;
    int    m_lag = 0;
    bool   m_aligned = false;
    bool   m_toneOn = false;

    // Level matching: Post is drawn scaled to Pre's loudness so only the shape
    // difference is left to see. Off shows the real levels.
    bool m_matchLevels = true;

    // Shape of the window on show, behind the headline's verdict (PnsAnalysis.h).
    pns::analysis::Shape m_shapePre, m_shapePost;

    std::array<juce::TextButton, kNumWindows> m_windowBtn;
    std::array<juce::TextButton, 2>           m_levelBtn;   // Level-matched, As played
    juce::TextButton                          m_freezeBtn { "Freeze" };

    void selectWindow (int i);
    void setMatchLevels (bool on);
    void setFrozen (bool on);
    void syncButtons();
    void hold (uint64_t peakAt, int count);
    struct Peak { uint64_t at = 0; float level = -1.0f; };
    // The loudest sample of a ring over Post's indices lo..hi, read `offset`
    // earlier (Pre: the plugin's delay).
    Peak loudest (const std::vector<float>& ring, uint64_t lo, uint64_t hi, int offset) const;
    bool outputSilent() const;   // the moment on show: a loud Pre, Post under the silence level
    // The plugin's output on every channel, not just the one analysed, has
    // been silent for the look-back: the processor's last-block level, held
    // at each tick it was loud.
    bool rawOutputSilent (double nowMs) const { return nowMs - m_rawLoudMs > kLookBackSeconds * 1000.0; }
    void noteRawOutput (double nowMs);
    double m_rawLoudMs = -1.0e9;   // when the raw output was last heard
    juce::String titleTech() const;

    // paint()'s stages.
    struct Ticks { std::vector<pns::plot::Tick> lines, edges; };   // edges: labelled, no line
    static Ticks amplitudeTicks (const pns::plot::Plot& p, float range);
    Ticks timeTicks (const pns::plot::Plot& p) const;
    void drawGrid (juce::Graphics& g, const pns::plot::Plot& p, float range) const;
    void drawTraces (juce::Graphics& g, const pns::plot::Plot& p, float range) const;
    void drawCeiling (juce::Graphics& g, const pns::plot::Plot& p, float ceilY) const;
    juce::Path tracePath (const pns::plot::Plot& p, const std::vector<float>& held, float k, float range) const;
    std::vector<pns::plot::LegendItem> legendItems() const;
    void drawHeaderLegend (juce::Graphics& g, const pns::plot::Plot& p, const std::vector<pns::plot::LegendItem>& legend,
                           const juce::String& title, const juce::String& tech) const;

    float postGain() const;      // Post's display gain: matched to Pre's RMS, or 1
    float shownRange() const;    // the vertical range: 1, 0.5, 0.25 or 0.125
    juce::Rectangle<float> titleRow() const;
    pns::plot::Plot plot() const;

    PlugNspectrPostProcessor& m_proc;
    pns::plot::PlotStyle      m_style = scope::theme::plotStyle();
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OscilloscopeView)
};
