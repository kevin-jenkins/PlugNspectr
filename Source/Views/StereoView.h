#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "ViewTheme.h"
#include "Post/PostProcessor.h"
#include "Engines/Analysis.h"
#include "Engines/GonioTrail.h"
#include "Dsp/OctaveSmooth.h"
#include "ViewOptions.h"
#include "ViewCommon.h"
#include "Plot.h"
#include "Theme/ScopePlotStyle.h"
#include "PlotZoom.h"

//==============================================================================
// Stereo view — what the plugin does to the stereo image. Two stacked lanes
// (width = Side/Mid in dB, and correlation) comparing Pre against Post, plus a
// 45°-rotated goniometer and the broadband readouts. Width says how much side
// energy there is; correlation says whether it is real decorrelation or a phase
// trick that collapses in mono.
//==============================================================================
class StereoView : public juce::Component,
                   public scope::exporting::Source
{
public:
    explicit StereoView (PostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // Frequency, then width and correlation, Pre and Post.
    scope::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    void consumeCapture (const CaptureChunk& cap);   // every tick; update() runs less often
    ViewTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void reset   ();   // clear the averages and the goniometer trail

    void setCursorForTest (int x) { m_cursor.lockAt (x); }
    void setPlotStyle (const scope::plot::PlotStyle& s) { m_style = s; repaint(); }
    // Test seam: a stereo track without audio. Post wider than Pre above
    // 1 kHz, its correlation dipping below zero there; readouts to match
    // (Post's phase and mono loss past their warning points); a goniometer
    // trail for each.
    void fillForTest()
    {
        const double binW = 48000.0 / (double) PostProcessor::kFftSize;
        for (int k = 1; k < kBins; ++k)
        {
            const double f = k * binW;
            const float  t = (float) juce::jlimit (0.0, 1.0, std::log10 (juce::jmax (f, 20.0) / 1000.0) / 1.3);
            m_st.valid[(size_t) k] = true;
            m_dWidthPre [(size_t) k] = -18.0f;
            m_dWidthPost[(size_t) k] = -18.0f + 14.0f * t;
            m_dCorrPre  [(size_t) k] = 0.8f;
            m_dCorrPost [(size_t) k] = 0.8f - 1.2f * t;
        }
        m_st.stereoSource = true;
        m_st.bbWidthPre = -18.0f; m_st.bbWidthPost = -9.0f;
        m_st.bbCorrPre  = 0.8f;   m_st.bbCorrPost  = -0.2f;
        m_st.monoLossPre = -0.5f; m_st.monoLossPost = -4.5f;
        m_gonio.fillForTest ([] (int i, float& xPost, float& yPost, float& xPre, float& yPre)
        {
            const float a = (float) i * 0.05f;
            xPre  = 0.05f * std::sin (a * 3.0f); yPre  = 0.4f  * std::sin (a);
            xPost = 0.25f * std::sin (a * 2.0f); yPost = 0.35f * std::cos (a);
        }, 1.0f);
        repaint();
    }
    void setStereoSourceForTest (bool stereo) { m_st.stereoSource = stereo; repaint(); }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp   (const juce::MouseEvent&) override;
    void mouseWheelMove   (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    scope::plot::Zoom& zoomForTest() noexcept { return m_zoom; }
    juce::Rectangle<float> laneAreaForTest (int i) const { return m_laneArea[(size_t) i]; }
    // What update() made of the processor and the capture, as drawn.
    const auto& gonioForTest() const noexcept { return m_gonio; }
    float widthForTest (bool post, int bin) const { return (post ? m_dWidthPost : m_dWidthPre)[(size_t) bin]; }
    float corrForTest  (bool post, int bin) const { return (post ? m_dCorrPost  : m_dCorrPre )[(size_t) bin]; }

private:
    static constexpr int kBins = PostProcessor::kNumSpecBins;
    static constexpr float kLoHz = 20.0f, kHiHz = 20000.0f;

    // Goniometer trail (GonioTrail.h): ~21 ms at 48 kHz. Short on purpose: as a continuous trace this is a
    // Lissajous, and a long trail turns dense material into a solid scribble.
    // Classic goniometers show a comparable window.
    static constexpr int kGonioPoints = 1024;
    scope::GonioTrail<kGonioPoints> m_gonio;
    // Raw L/R queued by consumeCapture() since the last update(): post L, post R,
    // pre L, pre R. update() processes it as one chunk, so the decimation and
    // the auto-gain behave as when update() drained the ring itself.
    juce::AudioBuffer<float> m_pending { 4, 0 };
    int                      m_pendingN = 0;

    HoverCursor m_cursor;
    // the lanes zoom in frequency, together; their value scales are
    // fixed (each end means something). The lanes' areas as last drawn.
    scope::plot::Zoom m_zoom;
    scope::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes
    mutable std::array<juce::Rectangle<float>, 2> m_laneArea;
    scope::plot::Plot lanePlot (juce::Rectangle<float> area, float vMin, float vMax) const;
    int laneAt (juce::Point<float>) const;
    int m_pressLane = -1;   // the lane a press started in

    // Display copies, smoothed over a fractional-octave window. The raw per-bin
    // estimates are far too jagged to compare by eye: the FFT is linearly spaced,
    // so an octave up at 10 kHz spans hundreds of bins and single-bin variance
    // swamps the shape. Smoothing is what makes the Pre/Post difference legible.
    static constexpr double kSmoothOctaves = 1.0 / 6.0;
    std::array<float, kBins> m_dWidthPre {}, m_dWidthPost {};
    std::array<float, kBins> m_dCorrPre  {}, m_dCorrPost  {};
    scope::OctaveSmoother<kBins> m_smooth { kSmoothOctaves };

    float freqToX (double hz, juce::Rectangle<float> plot) const;
    // Everything that differs between the two lanes, so drawLane stays one
    // function and the call sites read as a description of each lane.
    struct LaneSpec
    {
        const char* title;
        float       vMin, vMax;
        const char* unit;
        int         steps;         // gridline intervals (chosen so labels are round)
        bool        fillDelta;     // amber Pre->Post difference fill
        const char* loTag;         // plain-language label at the bottom of the scale
        const char* hiTag;         // ...and at the top
        bool        cautionAbove;  // shade the notable half: above 0 (width) or below it (corr)
        const char* cautionTag;    // what that shaded region means
        bool        legend;        // draw the Pre/Post key (once, on the upper lane)
    };
    static juce::Rectangle<int> lowTagBox (juce::Rectangle<float> well);
    void  drawLane (juce::Graphics& g, juce::Rectangle<float> area, const LaneSpec& spec,
                    const std::array<float, kBins>& pre,
                    const std::array<float, kBins>& post) const;
    void  drawGonio    (juce::Graphics& g, juce::Rectangle<float> area) const;
    // drawLane's stages, over the lane's mapping.
    struct LaneMap;
    struct LanePoints { std::vector<juce::Point<float>> pre, post; };
    float laneX (const LaneMap&, double hz) const;
    void  drawLaneKey (juce::Graphics&, juce::Rectangle<float> area, juce::Rectangle<float> plot) const;
    void  drawCautionZone (juce::Graphics&, const LaneMap&, const LaneSpec&) const;
    void  drawValueGrid (juce::Graphics&, const LaneMap&, const LaneSpec&, juce::Rectangle<float> area) const;
    void  drawLaneTags (juce::Graphics&, const LaneMap&, const LaneSpec&) const;
    void  drawFreqGrid (juce::Graphics&, const LaneMap&) const;
    LanePoints lanePoints (const LaneMap&, double binW, const std::array<float, kBins>& pre,
                           const std::array<float, kBins>& post) const;
    void  drawLaneCurves (juce::Graphics&, const LaneMap&, const LaneSpec&, const LanePoints&) const;
    void  drawLaneCursor (juce::Graphics&, const LaneMap&, const LaneSpec&, double binW,
                          const std::array<float, kBins>& pre, const std::array<float, kBins>& post) const;
    // drawGonio's stages.
    void  drawGonioGuides (juce::Graphics&, const scope::plot::Plot&, juce::Rectangle<float> sq) const;
    void  drawGonioTrail (juce::Graphics&, juce::Rectangle<float> sq,
                          const std::array<float, kGonioPoints>& xs, const std::array<float, kGonioPoints>& ys,
                          juce::Colour, float thickness) const;
    void  drawReadouts (juce::Graphics& g, juce::Rectangle<float> area) const;

    PostProcessor& m_proc;
    PostProcessor::StereoResult m_st;
    scope::plot::PlotStyle m_style = scope::theme::plotStyle();
    ViewOptions m_options;   // start over

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StereoView)
};
