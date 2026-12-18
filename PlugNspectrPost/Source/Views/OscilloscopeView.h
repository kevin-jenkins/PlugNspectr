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
#include "WaveshaperPlot.h"

#include <vector>

//==============================================================================
// Waveform view (kevin-jenkins/biltroy-bench-backlog#103): the loudest moment
// of the last 2 seconds, going in and coming out, with the output's peak
// marked. The toolbar sets the window's length and whether Post is drawn
// level-matched to Pre, and Freeze holds the picture. The same moment can be
// drawn as the plugin's curve instead (#68): out against in, sample by sample.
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

    // How the moment is drawn: over time, or (#68) out of the plugin against
    // into it, sample by sample, Pre read the plugin's delay plus `trim`
    // samples earlier.
    enum class Display { Time, Curve };
    Display display() const noexcept { return m_display; }
    int     trim() const noexcept    { return m_trim; }
    // The curve has points to draw: a moment held after the plugin's delay was
    // confirmed, with no gap in it, and an output to draw.
    bool    curveReady() const
    { return m_hasDisplay && m_heldForCurve && ! outputSilent() && m_points.size() > 1; }
    // The trim that pairs the moment on show thinnest (the trim in force if
    // none clearly does), and what the curve says about it (empty: nothing).
    int     thinnerTrimForTest() const noexcept { return m_thinnerTrim; }
    juce::String curveNote() const;
    juce::Rectangle<float> noteBoxForTest() const { return noteBox (curvePlot()); }
    const std::vector<pns::waveshaper::Point>& curvePoints() const noexcept { return m_points; }
    // What the curve's plot says instead of the curve (empty when it draws).
    juce::String curveMessage() const;
    // What the plot says with nothing to show: "Play some audio", or which
    // channel is silent on the track (#164).
    juce::String idleMessage() const;

    // Saved: the window's length, the level matching and the display. Freeze
    // is not: a reopened project has nothing held to show. Nor is the trim:
    // it corrects one delay found, and a reopened project finds it afresh.
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);

    // Post-vs-Pre latency (from the LagTracker): Pre is read this many samples
    // earlier so both traces show the same moment. Until the lag is known
    // (`aligned`: locked, or a kept one being confirmed), no new picture is
    // taken: an unaligned Pre reads as a change of shape. The curve (#68)
    // needs it `locked`, and only pairs audio heard since: a kept delay can be
    // a swapped plugin's, and audio from before a relock had the old one.
    // The delay found, look again at the next tick rather than wait a refresh.
    void setLagSamples (int lag, bool aligned) { setLagSamples (lag, aligned, aligned); }
    void setLagSamples (int lag, bool aligned, bool locked)
    {
        if (aligned && ! m_aligned) m_lastScanMs = 0.0;
        m_lag = juce::jmax (0, lag);
        m_aligned = aligned;
        if (locked && (! m_locked || m_lag != m_lockedLag))
        {
            if (m_lag != m_lockedLag && m_trim != 0) setTrim (0);   // it corrected the old delay
            m_lockedSince = m_totalWritten;
            m_lockedLag = m_lag;
            m_lastScanMs = 0.0;
        }
        m_locked = locked;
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
    static constexpr int   kLevelsW = 120 + 92;   // the levels' segments, or the curve's trim in their place
    static constexpr int   kDisplayW = 96;        // each of Over time | Out vs in
    static constexpr int   kTrimTextW = 72;       // the trim's "Trim +32"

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
    juce::TextButton& displayButtonForTest (int i) { return m_displayBtn[(size_t) i]; }
    juce::Slider&     trimSliderForTest()          { return m_trimSlider; }
    juce::Rectangle<float> curvePlotRectForTest() const { return curvePlot().rect(); }
    juce::Point<float> curveDotForTest (const pns::waveshaper::Point& pt) const
    { return pns::waveshaper::dotAt (curvePlot(), pt, m_curveRange); }
    float curveRangeForTest() const noexcept { return m_curveRange; }
    juce::String curveTitleTechForTest() const { return curveTitleTech(); }
    void rescanNowForTest() noexcept { m_lastScanMs = 0.0; }   // audio faster than real time: skip the refresh wait
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    juce::String titleTechForTest() const { return titleTech(); }
    juce::Rectangle<float> plotAreaForTest() const { return plot().area(); }
    pns::plot::Axis timeAxisForTest() const { return plot().xAxis(); }
    pns::plot::Zoom& zoomForTest() noexcept { return m_zoom; }

    // Zoom (#57): drag, wheel, double-click. Over time only: the curve's
    // axes are the signal's full scale.
    void mouseDown (const juce::MouseEvent& e) override        { if (zoomable()) m_zoom.down (e.position, plot()); }
    void mouseDrag (const juce::MouseEvent& e) override        { if (zoomable() && m_zoom.drag (e.position)) repaint(); }
    void mouseUp   (const juce::MouseEvent& e) override        { if (zoomable() && m_zoom.up (e.position, plot())) repaint(); }
    void mouseDoubleClick (const juce::MouseEvent& e) override { if (zoomable() && m_zoom.doubleClick (e.position, plot())) repaint(); }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (zoomable() && m_zoom.wheel (e.position, w, plot())) repaint();
    }
    bool zoomable() const noexcept { return m_display == Display::Time; }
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
    // The raw channels too, for the curve: Pre L, Pre R, Post L, Post R.
    enum RawChannel { kPreL, kPreR, kPostL, kPostR, kRawChannels };
    using Raw = std::array<float, kRawChannels>;
    std::array<std::vector<float>, kRawChannels> m_ringRaw;
    int      m_ringLen   = 0;
    double   m_ringRate  = 0.0;
    int      m_ringWrite = 0;
    int      m_ringAvail = 0;
    uint64_t m_totalWritten = 0;
    void resetRing (double sr);
    void push (float pre, float post, const Raw& raw);
    uint64_t oldest() const { return m_totalWritten - (uint64_t) m_ringAvail; }
    int  ringPos (uint64_t idx) const;   // idx in [oldest(), m_totalWritten)

    // The held moment: the longest window round the peak, so every window is
    // a slice of the same moment and a new one never needs the ring.
    std::vector<float> m_heldPre, m_heldPost;
    std::array<std::vector<float>, kRawChannels> m_heldRaw;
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

    // The curve (#68): the held moment's window as sample pairs, at the trim.
    Display m_display = Display::Time;
    int     m_trim = 0;
    bool     m_locked = false;        // the LagTracker's delay is confirmed
    int      m_lockedLag = 0;         // the delay it confirmed
    uint64_t m_lockedSince = 0;       // the ring's count when it did
    uint64_t m_gapEnd = 0;            // the ring's count just past the last stall's silence
    bool     m_heldForCurve = false;  // the held moment: locked, all of it heard since, no gap
    int      m_heldLag = 0;           // the delay the held moment was paired by
    // The moment's own check: the trim that pairs it thinnest, found once per
    // moment, window, trim and delay.
    struct PairingKey
    {
        uint64_t heldAt = ~0ull; int first = -1, n = -1, trim = 0, lag = -1;
        bool operator== (const PairingKey& o) const
        { return heldAt == o.heldAt && first == o.first && n == o.n && trim == o.trim && lag == o.lag; }
    };
    PairingKey m_checked;
    int      m_thinnerTrim = 0;
    void checkPairing (int n, int first, bool leftOnly);
    bool hasThinnerTrim() const noexcept { return curveReady() && m_thinnerTrim != m_trim; }
    juce::Rectangle<float> noteBox (const pns::plot::Plot& p) const;
    uint64_t curveFrom() const noexcept { return std::max (m_lockedSince, m_gapEnd); }
    std::vector<pns::waveshaper::Point> m_points;   // left's pairs, then right's
    size_t   m_rightFrom = 0;         // the first of right's (m_points.size(): none)
    float    m_curveRange = 1.0f;
    juce::RectangleList<float> m_dots;   // the points as drawn, kept between paints
    void layoutDots();            // m_dots for the points and the plot's size now
    juce::String curveTitleTech() const;
    std::array<juce::TextButton, 2> m_displayBtn;   // Over time, Out vs in
    juce::Slider m_trimSlider { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };
    void addCurveControls();
    void addTrimSlider();
    void selectDisplay (Display d);
    void setTrim (int samples);
    void pairShown();             // the curve's points, from the window on show
    juce::Rectangle<float> plotArea() const;
    static pns::plot::PlotGeometry geometry();   // where the plot sits under the toolbar
    pns::plot::Plot curvePlot() const;
    void paintCurve (juce::Graphics& g) const;
    pns::exporting::Table curveTable() const;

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
