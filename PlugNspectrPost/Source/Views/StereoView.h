#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "ViewOptions.h"
#include "ViewCommon.h"
#include "Plot.h"
#include "../../../BiltroyScope/Source/Theme/ScopePlotStyle.h"
#include "PlotZoom.h"

//==============================================================================
// Stereo view — what the plugin does to the stereo image. Two stacked lanes
// (width = Side/Mid in dB, and correlation) comparing Pre against Post, plus a
// 45°-rotated goniometer and the broadband readouts. Width says how much side
// energy there is; correlation says whether it is real decorrelation or a phase
// trick that collapses in mono.
//==============================================================================
class StereoView : public juce::Component,
                   public pns::exporting::Source
{
public:
    explicit StereoView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // #58: Frequency, then width and correlation, Pre and Post.
    pns::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    void consumeCapture (const CaptureChunk& cap);   // every tick; update() runs less often
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void reset   ();   // clear the averages and the goniometer trail

    void setCursorForTest (int x) { m_cursor.lockAt (x); }
    void setPlotStyle (const pns::plot::PlotStyle& s) { m_style = s; repaint(); }
    // Test seam: a stereo track without audio. Post wider than Pre above
    // 1 kHz, its correlation dipping below zero there; readouts to match
    // (Post's phase and mono loss past their warning points); a goniometer
    // trail for each.
    void fillForTest()
    {
        const double binW = 48000.0 / (double) PlugNspectrPostProcessor::kFftSize;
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
        for (int i = 0; i < kGonioPoints; ++i)
        {
            const float a = (float) i * 0.05f;
            m_gxPre [(size_t) i] = 0.05f * std::sin (a * 3.0f); m_gyPre [(size_t) i] = 0.4f * std::sin (a);
            m_gxPost[(size_t) i] = 0.25f * std::sin (a * 2.0f); m_gyPost[(size_t) i] = 0.35f * std::cos (a);
        }
        m_gonioFill = kGonioPoints; m_gonioPos = 0; m_gonioScale = 1.0f;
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
    pns::plot::Zoom& zoomForTest() noexcept { return m_zoom; }
    juce::Rectangle<float> laneAreaForTest (int i) const { return m_laneArea[(size_t) i]; }

private:
    static constexpr int kBins = PlugNspectrPostProcessor::kNumSpecBins;
    static constexpr float kLoHz = 20.0f, kHiHz = 20000.0f;

    // Goniometer trail — a ring of rotated L/R points (X = (L-R)/√2, Y = (L+R)/√2,
    // so mono draws a vertical line, the convention engineers expect).
    // ~21 ms at 48 kHz. Short on purpose: as a continuous trace this is a
    // Lissajous, and a long trail turns dense material into a solid scribble.
    // Classic goniometers show a comparable window.
    static constexpr int kGonioPoints = 1024;
    std::array<float, kGonioPoints> m_gxPost {}, m_gyPost {};
    std::array<float, kGonioPoints> m_gxPre  {}, m_gyPre  {};
    int      m_gonioPos  = 0;
    int      m_gonioFill = 0;
    // Raw L/R queued by consumeCapture() since the last update(): post L, post R,
    // pre L, pre R. update() processes it as one chunk, so the decimation and
    // the auto-gain behave as when update() drained the ring itself.
    juce::AudioBuffer<float> m_pending { 4, 0 };
    int                      m_pendingN = 0;
    float    m_gonioScale = 2.0f;   // smoothed auto-gain so quiet material still reads
    float    m_gonioPeak  = 0.0f;   // decaying peak envelope the gain tracks

    HoverCursor m_cursor;
    // #57: the lanes zoom in frequency, together; their value scales are
    // fixed (each end means something). The lanes' areas as last drawn.
    pns::plot::Zoom m_zoom;
    pns::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes
    mutable std::array<juce::Rectangle<float>, 2> m_laneArea;
    pns::plot::Plot lanePlot (juce::Rectangle<float> area, float vMin, float vMax) const;
    int laneAt (juce::Point<float>) const;
    int m_pressLane = -1;   // the lane a press started in

    // Display copies, smoothed over a fractional-octave window. The raw per-bin
    // estimates are far too jagged to compare by eye: the FFT is linearly spaced,
    // so an octave up at 10 kHz spans hundreds of bins and single-bin variance
    // swamps the shape. Smoothing is what makes the Pre/Post difference legible.
    static constexpr double kSmoothOctaves = 1.0 / 6.0;
    std::array<float, kBins> m_dWidthPre {}, m_dWidthPost {};
    std::array<float, kBins> m_dCorrPre  {}, m_dCorrPost  {};
    std::array<double, kBins + 1> m_cumV {}, m_cumN {};   // prefix sums, O(bins)
    void smoothOctave (const std::array<float, kBins>& in, std::array<float, kBins>& out);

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
    void  drawLane (juce::Graphics& g, juce::Rectangle<float> area, const LaneSpec& spec,
                    const std::array<float, kBins>& pre,
                    const std::array<float, kBins>& post) const;
    void  drawGonio    (juce::Graphics& g, juce::Rectangle<float> area) const;
    void  drawReadouts (juce::Graphics& g, juce::Rectangle<float> area) const;

    PlugNspectrPostProcessor& m_proc;
    PlugNspectrPostProcessor::StereoResult m_st;
    pns::plot::PlotStyle m_style = scope::theme::plotStyle();
    ViewOptions m_options;   // start over

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StereoView)
};
