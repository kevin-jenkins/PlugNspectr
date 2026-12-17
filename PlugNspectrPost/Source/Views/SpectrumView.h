#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "ViewOptions.h"
#include "Plot.h"
#include "../../../BiltroyScope/Source/Theme/ScopePlotStyle.h"
#include "PlotZoom.h"
#include <tuple>
#include <optional>

//==============================================================================
// Spectrum analyzer view
//==============================================================================
class SpectrumView : public juce::Component,
                     public pns::exporting::Source
{
public:
    explicit SpectrumView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // #58: Frequency, then Pre and Post as drawn (and their averages, when shown).
    pns::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    void saveState (juce::ValueTree& v) const { m_options.saveState (v); }
    void loadState (const juce::ValueTree& v) { m_options.loadState (v); }
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void reset   ();   // clear rolling averages, peak-hold, and fluctuation markers

    enum class SmoothPreset { Fast, Medium, Slow };
    void setSmoothPreset (SmoothPreset p);

    // The plot's look (the Biltroy theme's).
    void setPlotStyle (const pns::plot::PlotStyle& s) { m_style = s; repaint(); }

    // Test seam: known Pre, Post and average curves (magnitudes per bin), as
    // if they had been measured, so a render is the same every time.
    void fillForTest()
    {
        for (int k = 0; k < PlugNspectrPostProcessor::kNumSpecBins; ++k)
        {
            const float t = (float) k / (float) PlugNspectrPostProcessor::kNumSpecBins;
            m_pre[(size_t) k]     = 0.05f * (1.0f - t) + 0.002f;
            m_post[(size_t) k]    = 0.08f * (1.0f - t) * (1.0f + 0.5f * std::sin (40.0f * t)) + 0.001f;
            m_avgPre[(size_t) k]  = m_pre[(size_t) k] * 0.9f;
            m_avgPost[(size_t) k] = m_post[(size_t) k] * 0.9f;
        }
        repaint();
    }
    // Test seam: every curve flat at one magnitude (one past the axis's end
    // clamps to it).
    void fillFlatForTest (float mag)
    {
        m_pre.fill (mag); m_post.fill (mag); m_avgPre.fill (mag); m_avgPost.fill (mag);
        repaint();
    }
    // Test seam: the hairline locked at x.
    void setCursorForTest (float x) { m_mouseX = x; m_mouseLocked = true; repaint(); }
    bool lockedForTest() const noexcept { return m_mouseLocked; }
    pns::plot::Zoom& zoomForTest() noexcept { return m_zoom; }
    pns::plot::Axis freqAxisForTest() const { return plot().xAxis(); }
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    // What the hairline reads at a bin: the Pre and Post curves drawn there
    // (#145), in dB.
    struct HoverLevels { float preDb, postDb; };
    HoverLevels hoverLevels (int bin) const;
    // The change pill for a Pre and Post level (#145): its text, empty for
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
        m_pre.fill (preMag); m_avgPre.fill (preMag); m_post.fill (postMag); m_avgPost.fill (postMag);
        ++m_frameGen;   // a new frame, as update() reads one
        repaint();
    }
    // Test seam: the long-term average lines shown or hidden.
    void showAverageForTest (bool b) { m_showAvg = b; repaint(); }

    // Test seam: past the warm-up, with a cut marker near 1 kHz and a boost
    // marker near 5 kHz fully shown, so their stems, dots and pills draw.
    void addPeakMarkersForTest()
    {
        m_warmupN = kWarmupFrames;
        const float binsPerHz = (float) PlugNspectrPostProcessor::kFftSize / 48000.0f;
        for (auto [hz, boost] : { std::pair { 1000.0f, false }, std::pair { 5000.0f, true } })
        {
            const int bin = juce::roundToInt (hz * binsPerHz);
            m_peakMarkers.push_back ({ bin, (float) bin, 1.0f, true, 1.0f, boost });
        }
        repaint();
    }

public:
    std::function<void()> onEdited;   // an option saved with the project changed (#137)
    ViewOptions& optionsForTest() { return m_options; }
private:
    PlugNspectrPostProcessor& m_proc;

    // Raw spectra from the processor
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_rawPre  {};
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_rawPost {};

    // EMA-smoothed display buffers
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_pre  {};
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_post {};

    // Peak-hold buffers
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_peakPre  {};
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_peakPost {};

    static constexpr float kPeakDecay = 0.995f;

    float m_decay = 0.85f;

    // Long-term rolling averages — PRE and POST (slow EMA, ~300-frame time constant)
    // Approximated as decay = (300-1)/300 ≈ 0.9967 per frame.
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_avgPre  {};
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_avgPost {};
    static constexpr float kAvgDecay = 299.0f / 300.0f;

    // Pre's L+R, raw and long-term averaged, while the channel is Side, L or R:
    // lets the headline say "content added" where Pre had nothing to compare.
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_rawPreRef {};
    std::array<float, PlugNspectrPostProcessor::kNumSpecBins> m_avgPreRef {};
    bool m_hasPreRef = false;
    int  m_lastChannelMode = -1;   // averages restart when the channel changes
    // Per band, the two "content added" edges (with hysteresis: backlog #52).
    // Cleared with the averages.
    // Mutable: summary() is const and is where the bands are read.
    mutable pns::analysis::ToneEdgeState m_toneEdge;
    // Frames in a row where the chosen channel (Side, L or R) is silent while
    // Post has audio: the channel is empty here, not the song (#29 follow-up).
    // Judged against Post's own level, smoothed, so a faint trace or a blip
    // from a plugin in the chain doesn't keep the channel from reading empty.
    int   m_emptyChannelN = 0;
    float m_chanPowAvg = 0.0f, m_inPowAvg = 0.0f;   // linear power, smoothed
    static constexpr int   kEmptyChannelFrames = 30;      // 1 s at 30 Hz
    static constexpr float kAudioPresentDb     = -70.0f;  // Post has audio
    static constexpr float kEmptyBelowInputDb  = 50.0f;   // channel this far under it is empty
    static constexpr float kLevelSmoothing     = 0.9f;    // per update: about 0.3 s

    bool m_showAvg = true;
    // The long-term average lines are smoothed over this many bins each side.
    static constexpr int kAvgSmoothHalf = 2;
    // One bin of an average line, smoothed as it is drawn.
    static float smoothedAvg (const std::array<float, PlugNspectrPostProcessor::kNumSpecBins>& avg, int bin);
    static float magToDb (float mag) { return 20.0f * std::log10 (juce::jmax (mag, 1.0e-6f)); }
    pns::plot::PlotStyle m_style = scope::theme::plotStyle();

    // The one place Tone's margins and axes live: drawing, clipping,
    // hit-testing and marker spacing all map through it.
    static constexpr float kMinFreq = 20.0f, kMaxFreq = 20000.0f;
    static constexpr float kMinDb   = -90.0f, kMaxDb   = +12.0f;
    pns::plot::Plot plot() const
    {
        return { m_style, pns::plot::PlotGeometry {}, getLocalBounds().toFloat(),
                 m_zoom.x (pns::plot::Axis::log (kMinFreq, kMaxFreq)), m_zoom.y (pns::plot::Axis::linear (kMinDb, kMaxDb)) };
    }
    pns::plot::Zoom m_zoom;   // #57
    pns::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes
    // The lock before the last press that took: a drag, or a double-click,
    // puts it back (#57).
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

    // ── Fluctuation markers ────────────────────────────────────────────────
    static constexpr int   kMarkerUpdateFrames = 150;           // 5 s update cadence at 30 fps
    static constexpr int   kWarmupFrames       = 90;            // 3 s warmup — nothing shown until elapsed
    static constexpr int   kSilenceFrames      = 90;            // 3 s silence triggers full warmup reset
    static constexpr int   kNumPeakMarkers     = 5;
    static constexpr float kMarkerFadeInRate   = 1.0f / 15.0f;  // 0.5 s fade-in at 30 fps
    static constexpr float kMarkerFadeOutRate  = 1.0f / 30.0f;  // 1 s fade-out at 30 fps
    static constexpr float kLerpRate           = 0.05f;         // ~2 s exponential lerp to new position
    static constexpr float kScoreHysteresis    = 1.20f;         // new bin needs 20% higher score to displace
    // Screen-space spacing: 80 px general; 40 px below 100 Hz (log scale compresses low end)
    static constexpr float kMinPixelSpacing    = 80.0f;
    static constexpr float kMinPixelSpacingLo  = 40.0f;         // used when freq < 100 Hz

    int m_markerN  = 0;  // frame counter for 5-second recalc cadence
    int m_warmupN  = 0;  // non-silent frames accumulated; gates display until kWarmupFrames
    int m_silenceN = 0;  // consecutive silent frames; triggers reset at kSilenceFrames

    struct PeakMarkerState
    {
        int   bin;         // target bin (from selection)
        float displayBin;  // current rendered position (lerps toward bin each frame)
        float alpha;
        bool  fadingIn;
        float score;       // deviation score at bin — used for 20% hysteresis
        bool  isBoost;     // true when Post has signal but Pre dropped out (plugin adding content)
    };
    std::vector<PeakMarkerState>       m_peakMarkers;
    // The change pill (#145): its sides held between readings of one place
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
    std::array<int,   kNumPeakMarkers> m_topBins   { -1,-1,-1,-1,-1 };
    std::array<float, kNumPeakMarkers> m_topScores {  0.f, 0.f, 0.f, 0.f, 0.f };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpectrumView)
};
