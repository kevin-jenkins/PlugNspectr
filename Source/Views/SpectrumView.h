#pragma once

#include <JuceHeader.h>
#include <numeric>
#include "ExportTable.h"
#include "ViewTheme.h"
#include "Post/PostProcessor.h"
#include "Engines/Analysis.h"
#include "Engines/PeakMarkers.h"
#include "Engines/ToneActivity.h"
#include "Engines/ToneAverager.h"
#include "ViewOptions.h"
#include "Plot.h"
#include "Theme/ScopePlotStyle.h"
#include "PlotZoom.h"
#include <tuple>
#include <optional>

//==============================================================================
// Spectrum analyzer view
//==============================================================================
class SpectrumView : public juce::Component,
                     public scope::exporting::Source
{
public:
    explicit SpectrumView (PostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // Frequency, then Pre and Post as drawn (and their averages, when shown).
    scope::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    void saveState (juce::ValueTree& v) const { m_options.saveState (v); }
    void loadState (const juce::ValueTree& v) { m_options.loadState (v); }
    ViewTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void reset   ();   // clear rolling averages, peak-hold, and fluctuation markers

    enum class SmoothPreset { Fast, Medium, Slow };
    void setSmoothPreset (SmoothPreset p);

    // The plot's look (the Biltroy theme's).
    void setPlotStyle (const scope::plot::PlotStyle& s) { m_style = s; repaint(); }

    // Test seam: known Pre, Post and average curves (magnitudes per bin), as
    // if they had been measured, so a render is the same every time.
    void fillForTest()
    {
        auto& c = m_curves;
        for (int k = 0; k < PostProcessor::kNumSpecBins; ++k)
        {
            const float t = (float) k / (float) PostProcessor::kNumSpecBins;
            c.pre[(size_t) k]     = 0.05f * (1.0f - t) + 0.002f;
            c.post[(size_t) k]    = 0.08f * (1.0f - t) * (1.0f + 0.5f * std::sin (40.0f * t)) + 0.001f;
            c.avgPre[(size_t) k]  = c.pre[(size_t) k] * 0.9f;
            c.avgPost[(size_t) k] = c.post[(size_t) k] * 0.9f;
        }
        repaint();
    }
    // Test seams: the markers shown, and Post's long-term and display
    // averages summed over the bins.
    int   markerCountForTest() const { return (int) m_markers.markers().size(); }
    const std::vector<juce::Rectangle<float>>& markerBoxesForTest() const { return m_markerBoxes; }   // as last drawn
    float avgPostSumForTest() const  { return std::accumulate (m_curves.avgPost.begin(), m_curves.avgPost.end(), 0.0f); }
    float postSumForTest() const     { return std::accumulate (m_curves.post.begin(), m_curves.post.end(), 0.0f); }
    // Test seam: every curve flat at one magnitude (one past the axis's end
    // clamps to it).
    void fillFlatForTest (float mag)
    {
        m_curves.pre.fill (mag); m_curves.post.fill (mag); m_curves.avgPre.fill (mag); m_curves.avgPost.fill (mag);
        repaint();
    }
    // Test seam: the hairline locked at x.
    void setCursorForTest (float x) { m_mouseX = x; m_mouseLocked = true; repaint(); }
    bool lockedForTest() const noexcept { return m_mouseLocked; }
    scope::plot::Zoom& zoomForTest() noexcept { return m_zoom; }
    scope::plot::Axis freqAxisForTest() const { return plot().xAxis(); }
    const scope::analysis::ToneEdgeState& toneEdgeForTest() const noexcept { return m_toneEdge; }
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    // What the hairline reads at a bin: the Pre and Post curves drawn there,
    // in dB.
    struct HoverLevels { float preDb, postDb; };
    HoverLevels hoverLevels (int bin) const;
    // The change pill for a Pre and Post level: its text, empty for
    // no pill, and whether it reads up (Post's colour) or down.
    //   both sides present   the change, in dB
    //   only Post present    "added by your plugin"
    //   only Pre present     "removed by your plugin"
    //   neither              nothing
    // A side's height over the floor isn't a change the plugin made, so a
    // side near the floor gives no figure. A side is present once
    // kPresentMarginDb over the floor, and stays so until within half that
    // of it. `held` carries that between readings of one place in one
    // signal, a fresh one read at once; once read, a side changes only when
    // kHoldFrames readings running say so, so noise at the floor doesn't
    // make the words come and go. No arrow in it: the boost markers' up
    // arrow is the only one on the plot. Never a figure against a side its
    // row reads "---" for: held or not, at or under the floor it is gone.
    struct Presence { bool pre = false, post = false; int preRun = 0, postRun = 0; bool fresh = true; };
    struct Pill { juce::String text; bool up = false; };
    static Pill changePill (float preDb, float postDb, Presence& held);
    static constexpr float kValidFloorDb    = -90.0f;   // a level at or below this reads as silence
    static constexpr float kPresentMarginDb = 6.0f;     // how far over the floor a side must stand to count
    static constexpr int   kHoldFrames      = 15;       // half a second of the editor's 30 Hz frames
    static constexpr const char* kAddedText   = "added by your plugin";
    static constexpr const char* kRemovedText = "removed by your plugin";
    // Test seams: the pill as the hairline last drew it (empty with no
    // hairline), and every curve flat, Pre and Post at their own magnitudes.
    Pill hoverPillForTest() const { return m_hoverPill; }
    void fillLevelsForTest (float preMag, float postMag)
    {
        m_curves.pre.fill (preMag); m_curves.avgPre.fill (preMag); m_curves.post.fill (postMag); m_curves.avgPost.fill (postMag);
        ++m_frameGen;   // a new frame, as update() reads one
        repaint();
    }
    // Test seam: the long-term average lines shown or hidden.
    void showAverageForTest (bool b) { m_showAvg = b; repaint(); }

    // Test seam: past the warm-up, with a cut marker near 1 kHz and a boost
    // marker near 5 kHz fully shown, so their stems, dots and pills draw.
    void addPeakMarkersForTest()
    {
        m_activity.setWarmedUpForTest();
        const float binsPerHz = (float) PostProcessor::kFftSize / 48000.0f;
        for (auto [hz, boost] : { std::pair { 1000.0f, false }, std::pair { 5000.0f, true } })
        {
            const int bin = juce::roundToInt (hz * binsPerHz);
            m_markers.markersForTest().push_back ({ bin, (float) bin, 1.0f, true, 1.0f, boost });
        }
        repaint();
    }

public:
    std::function<void()> onEdited;   // an option saved with the project changed
    ViewOptions& optionsForTest() { return m_options; }
private:
    PostProcessor& m_proc;

    // Raw spectra from the processor
    std::array<float, PostProcessor::kNumSpecBins> m_rawPre  {};
    std::array<float, PostProcessor::kNumSpecBins> m_rawPost {};

    // The display curves and the long-term averages (ToneAverager.h).
    using Curves = scope::ToneAverager<PostProcessor::kNumSpecBins>;
    Curves m_curves;

    // Pre's L+R, raw and long-term averaged, while the channel is Side, L or R:
    // lets the headline say "content added" where Pre had nothing to compare.
    std::array<float, PostProcessor::kNumSpecBins> m_rawPreRef {};
    bool m_hasPreRef = false;
    int  m_lastChannelMode = -1;   // averages restart when the channel changes
    // Per band, the two "content added" edges (with hysteresis, so they don't flip as the average drifts).
    // Cleared with the averages. They move once per frame, in readToneBands(), never in summary().
    scope::analysis::ToneEdgeState m_toneEdge;
    // The headline's bands, read once per frame; summary() only reads them.
    std::array<scope::analysis::ToneBand, 3> m_toneBands {};
    void readToneBands();
    // Silence, the warm-up and the markers' cadence (ToneActivity.h).
    scope::ToneActivity m_activity;

    bool m_showAvg = true;
    // The long-term average lines are smoothed over this many bins each side.
    static constexpr int kAvgSmoothHalf = 2;
    // One bin of an average line, smoothed as it is drawn.
    static float smoothedAvg (const std::array<float, PostProcessor::kNumSpecBins>& avg, int bin);
    static float magToDb (float mag) { return 20.0f * std::log10 (juce::jmax (mag, 1.0e-6f)); }
    scope::plot::PlotStyle m_style = scope::theme::plotStyle();

    // The one place Tone's margins and axes live: drawing, clipping,
    // hit-testing and marker spacing all map through it.
    static constexpr float kMinFreq = 20.0f, kMaxFreq = 20000.0f;
    static constexpr float kMinDb   = -90.0f, kMaxDb   = +12.0f;
    scope::plot::Plot plot() const
    {
        return { m_style, scope::plot::PlotGeometry {}, getLocalBounds().toFloat(),
                 m_zoom.x (scope::plot::Axis::log (kMinFreq, kMaxFreq)), m_zoom.y (scope::plot::Axis::linear (kMinDb, kMaxDb)) };
    }
    // paint()'s stages, in the order it draws them.
    void drawGrid     (juce::Graphics& g, const scope::plot::Plot& plot) const;
    void drawSpectra  (juce::Graphics& g, const scope::plot::Plot& plot, float binW) const;
    void drawAverages (juce::Graphics& g, const scope::plot::Plot& plot, float binW) const;
    void drawMarkers  (juce::Graphics& g, const scope::plot::Plot& plot, float binW);
    juce::Rectangle<float> drawLegend (juce::Graphics& g, const scope::plot::Plot& plot) const;
    void drawHover    (juce::Graphics& g, const scope::plot::Plot& plot, float binW, juce::Rectangle<float> legendRect);
    // drawMarkers' parts.
    struct MarkerLayout { float x, dotY, alpha, pillW; juce::String label; };
    std::vector<MarkerLayout> markerLayout (const scope::plot::Plot&, float binW) const;
    juce::Rectangle<float> drawMarker (juce::Graphics&, const MarkerLayout&, int row) const;
    // drawHover's parts.
    struct HoverText { juce::String freq, post, pre, delta; juce::Colour pillColour; };
    struct TipBox { float x = 0, y = 0, w = 0, h = 0, contentW = 0; };
    void drawHairline (juce::Graphics&, const scope::plot::Plot&, float hx) const;
    void drawHoverDot (juce::Graphics&, const scope::plot::Plot&, float hx, float dotDb, juce::Colour) const;
    void readHoverPill (int hBin, const HoverLevels&);
    HoverText hoverText (float hFreq, const HoverLevels&) const;
    float tipTextWidth (const juce::String&) const;
    float pillWidth (const HoverText&) const;
    TipBox tipBox (const scope::plot::Plot&, float hx, const HoverText&, juce::Rectangle<float> legendRect) const;
    void drawHoverTip (juce::Graphics&, const scope::plot::Plot&, const TipBox&, const HoverText&) const;
    void drawChangePill (juce::Graphics&, const HoverText&, float pillX, float postLineY) const;
    scope::plot::Zoom m_zoom;
    std::vector<juce::Rectangle<float>> m_markerBoxes;   // the markers as last drawn (pill, stem, dot)
    scope::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes
    // The lock before the last press that took: a drag, or a double-click,
    // puts it back.
    std::optional<std::pair<bool, float>> m_lockBefore;
    void undoPress();

    ViewOptions      m_options;   // smoothing, long-term average, start over

    // Interactive hairline
    float m_mouseX     = -1.0f;   // x in component coords, -1 = not in plot
    bool  m_mouseLocked = false;   // true after click — hairline stays until next click
    bool  m_mouseInPlot = false;

    void mouseMove  (const juce::MouseEvent&) override;
    void mouseExit  (const juce::MouseEvent&) override;
    void mouseDown  (const juce::MouseEvent&) override;
    void mouseDrag  (const juce::MouseEvent&) override;
    void mouseUp    (const juce::MouseEvent&) override;
    void mouseWheelMove   (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;

    // ── Fluctuation markers (PeakMarkers.h) ────────────────────────────
    scope::PeakMarkers<PostProcessor::kNumSpecBins> m_markers;
    void pickMarkers();
    juce::String smoothingName() const;   // the export's Smoothing row

    // The change pill: its sides held between readings of one place
    // in one signal (the bin, the curves read, the channel, since a reset),
    // read again only on a new frame.
    struct PillKey
    {
        int bin = -1; bool avg = false; int channel = -1, resetGen = -1;
        bool operator== (const PillKey& o) const { return bin == o.bin && avg == o.avg && channel == o.channel && resetGen == o.resetGen; }
    };
    Presence m_presence;
    PillKey  m_pillKey;
    Pill     m_hoverPill;        // the pill as last drawn
    int      m_frameGen = 0;     // frames read by update()
    int      m_pillFrame = -1;   // the frame the pill was last read on
    int      m_resetGen = 0;     // reset()s, Start over and channel changes among them

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpectrumView)
};
