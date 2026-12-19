#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "ViewTheme.h"
#include "Post/PostProcessor.h"
#include "Engines/Analysis.h"
#include "Engines/CutWindow.h"
#include "Engines/GrStats.h"
#include "Engines/WaveHistory.h"
#include "Engines/WaveScale.h"
#include "ViewOptions.h"
#include "ViewCommon.h"
#include "Plot.h"
#include "Theme/ScopePlotStyle.h"

//==============================================================================
// Dynamics view — waveform comparison (top) + GR scrolling meter (bottom)
//==============================================================================

//==============================================================================
class DynamicsView : public juce::Component,
                     public scope::exporting::Source
{
public:
    // `clock`: ms, for the auto-restart's timing and the flashes (the real one unless a test gives its own).
    using Clock = std::function<double()>;
    explicit DynamicsView (PostProcessor& p,
                           Clock clock = [] { return juce::Time::getMillisecondCounterHiRes(); });
    void paint   (juce::Graphics& g) override;
    // Time to now: the level lane's Pre and Post peaks, and how much it turns down.
    scope::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  (const CaptureChunk& cap);
    void saveState (juce::ValueTree& v) const { m_options.saveState (v); }
    void loadState (const juce::ValueTree& v) { m_options.loadState (v); }
    ViewTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void reset   ();   // clear all accumulated readings and history (keeps the zoom)
    void resetReadings();   // clear the cut readings only (average, peak hold, now); keeps the waveform
    void openOptionsForTest() { m_options.setOpen (true); }
    void setPlotStyle (const scope::plot::PlotStyle& s) { m_style = s; repaint(); }
    // Test seam: a steady picture without audio. A Pre and a Post envelope
    // (Post squashed), a cut history from 0 to -4 dB, and the readouts, at
    // full scale so the clip lines show.
    void fillForTest()
    {
        m_preConnected = true;
        m_scale.setForTest (1.0f);
        m_env.scrollFrac = 0.0f;
        m_env.colsValid = kWaveCols;
        for (int c = 0; c < kWaveCols; ++c)
        {
            const float pre  = 0.25f + 0.55f * std::abs (std::sin ((float) c * 0.21f));
            const float post = juce::jmin (pre, 0.45f + 0.1f * (pre - 0.45f));
            m_env.preTop[(size_t) c]  = pre;  m_env.preBot[(size_t) c]  = -pre;
            m_env.postTop[(size_t) c] = post; m_env.postBot[(size_t) c] = -post;
        }
        auto& r = m_grStats.readingsForTest();
        for (int i = 0; i < kGrLen; ++i)
            r.lane[(size_t) i] = -4.0f * std::abs (std::sin ((float) i * 0.11f));
        r.lanePos = 0;
        r.peakHold = -4.0f;
        r.cutNow = -2.5f;
        r.preDb = -12.0f; r.postDb = -15.0f;
        repaint();
    }
    void setPreConnectedForTest (bool c) { m_preConnected = c; repaint(); }
    float avgGrForTest() const { return m_grStats.readings().average; }   // the 30 s average cut, dB
    float cutNowForTest() const { return m_grStats.readings().cutNow; }   // "Cut now", dB
    float waveScaleForTest() const { return m_scale.scale(); }
    juce::String edgeLabel() const;   // what the waveform's edges are labelled
    // Post-vs-Pre latency, measured once by the editor's LagTracker. Until it
    // has settled, gain reduction isn't recorded: unaligned transients would
    // read as cuts.
    void setLagSamples (int lag, bool settled)
    {
        m_lagSamples = juce::jlimit (0, scope::WaveHistory::kLen / 2, lag);
        m_lagSettled = settled;
    }

public:
    std::function<void()> onEdited;   // an option saved with the project changed
    ViewOptions& optionsForTest() { return m_options; }
private:
    static constexpr int kWaveCols = scope::WaveEnvelope::kCols;
    static constexpr int kGrLen = scope::GrStats::kLaneLen;

    Clock m_clock;
    scope::WaveHistory  m_history;   // the last 12 s of Pre and Post
    scope::WaveEnvelope m_env;       // its columns, as last scanned for the tab
    scope::WaveScale    m_scale;     // the waveform's vertical zoom
    scope::GrStats      m_grStats;   // the cut readings and the levels

    // How far Post lags Pre, in samples (set by the editor's LagTracker). Pre
    // is read back by this much before comparing levels; without it every
    // transient reads as a cut.
    int  m_lagSamples = 0;
    bool m_lagSettled = false;
    std::vector<float> m_alignPre, m_alignPost;   // delay-aligned copy of the newest audio

    // Zoom: visible window in seconds (6 / 12)
    int m_zoomSeconds = 12;

    ViewOptions      m_options;   // history length, start over

    double m_grFlashEnd       = 0.0;    // ms timestamp; 0 = not flashing
    bool   m_mouseOverReadout = false;
    juce::Rectangle<int> m_chipBounds;   // readout chips, laid out in drawWaveform

    void scanWaveform (int samples);         // the columns and the zoom, from the history
    void measureCut (const CaptureChunk&);   // the cut over this tick's audio, into m_grStats

    //──────────────────────────────────────────────────────────────────────────
    PostProcessor& m_proc;
    scope::plot::PlotStyle      m_style = scope::theme::plotStyle();
    bool                      m_preConnected     = false;

    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseMove        (const juce::MouseEvent&) override;
    void mouseExit        (const juce::MouseEvent&) override;

    void drawWaveform (juce::Graphics&, juce::Rectangle<float>);
    // drawWaveform's stages, over the plot it lays out.
    struct WaveArea;
    void drawLevelGuides  (juce::Graphics&, const scope::plot::Plot&, const WaveArea&) const;
    void drawEnvelope     (juce::Graphics&, const scope::plot::Plot&, const WaveArea&) const;
    void drawReadoutChips (juce::Graphics&, const WaveArea&);   // lays out m_chipBounds

    // drawEnvelope's parts.
    using ColumnYs = std::array<float, kWaveCols>;
    struct EnvelopeYs { ColumnYs preTop, preBot, postTop, postBot; };
    struct Columns;
    EnvelopeYs envelopeYs (const WaveArea&) const;
    static juce::Path topEdgePath (const Columns&, const ColumnYs& topY);
    static juce::Path closedPath  (const Columns&, const ColumnYs& topY, const ColumnYs& botY);
    void drawCompressionFill (juce::Graphics&, const Columns&, const EnvelopeYs&) const;

    // drawReadoutChips' parts.
    struct Chip { const char* label; juce::String value; juce::Colour col; };
    std::array<Chip, 4> readoutChips() const;
    void drawChip (juce::Graphics&, juce::Rectangle<float>, const Chip&, bool flashing) const;
    void drawReadoutNote (juce::Graphics&, juce::Rectangle<float> at) const;

    // The gain-reduction lane, and its stages.
    void drawGrMeter  (juce::Graphics&, juce::Rectangle<float>);
    struct GrArea;
    float grFloorDb() const;
    void drawGrGrid (juce::Graphics&, const scope::plot::Plot&, const GrArea&, float left, float marginL) const;
    void drawGrHistory (juce::Graphics&, const scope::plot::Plot&, const GrArea&) const;
    void drawNoPreOverlay (juce::Graphics&, const GrArea&) const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (DynamicsView)
};
