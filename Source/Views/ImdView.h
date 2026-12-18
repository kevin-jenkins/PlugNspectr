#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "ViewTheme.h"
#include "Post/PostProcessor.h"
#include "Engines/Imd.h"
#include "Plot.h"
#include "ViewCommon.h"
#include "PlotZoom.h"
#include "Theme/ScopePlotStyle.h"
#include "ToneShapeSegments.h"
#include "AveragingBadge.h"

//==============================================================================
// IMD view: the Harmonics tab's intermodulation modes. The twin
// tone's spectrum around its products, the tones alone beside what came
// through the plugin, on the shared plot; the IMD number and each product at
// its right. The measurement is the processor's (getImd, Imd.h): the view
// draws and forwards input only.
//==============================================================================
class ImdView : public juce::Component,
                public scope::exporting::Source
{
public:
    explicit ImdView (PostProcessor& p);

    void paint   (juce::Graphics& g) override;
    // frequency around the products, then Pre and Post's spectra as drawn.
    scope::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    ViewTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void setPlotStyle (const scope::plot::PlotStyle& s) { m_style = s; repaint(); }

    // Set by the tab: the twin tone shown (scope::ToneShape) and whether it plays.
    void setShape (uint32_t shape);
    void setToneActive (bool active);
    ToneShapeSegments& shapeSegments() noexcept { return m_shapeSeg; }

    // Test seams.
    void setResultForTest (const PostProcessor::ImdResult& r) { m_res = r; repaint(); }
    juce::String imdTextForTest (bool post) const { return post ? postText() : preText(); }
    juce::String wellMessageForTest() const { return wellMessage(); }
    juce::StringArray productRowsForTest() const;
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    scope::plot::Axis freqAxisForTest() const { return plot().xAxis(); }
    scope::plot::Zoom& zoomForTest() noexcept { return m_zoom; }
    scope::plot::Axis levelAxisForTest() const { return plot().yAxis(); }
    static constexpr double kMinZoomDb = 10.0;   // the narrowest level zoom, as Harmonics'

    // Zoom: drag, wheel, double-click to reset.
    void mouseDown (const juce::MouseEvent& e) override        { m_zoom.down (e.position, plot()); }
    void mouseDrag (const juce::MouseEvent& e) override        { if (m_zoom.drag (e.position)) repaint(); }
    void mouseUp   (const juce::MouseEvent& e) override        { if (m_zoom.up (e.position, plot())) repaint(); }
    void mouseDoubleClick (const juce::MouseEvent& e) override { if (m_zoom.doubleClick (e.position, plot())) repaint(); }
    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
    {
        if (m_zoom.wheel (e.position, w, plot())) repaint();
    }

    static constexpr int kReadoutW = 176;   // the readout column, right of the plot
    static constexpr const char* kPlotTitle = "Intermodulation";

private:
    const scope::imd::Standard& standard() const;
    bool hasResult() const { return m_toneActive || m_paused; }
    bool postRead() const  { return m_res.frames > 0 && m_res.post.valid; }
    bool toneFits() const;   // the standard can play at the sample rate

    // ── Layout: the title row (shape, title, badge), the plot, the readouts.
    static constexpr int   kPanelPad = 8, kRowStep = 14;
    juce::Rectangle<float> titleRow() const;
    juce::Rectangle<int>   panelBounds() const;
    scope::plot::Plot plot() const;
    scope::plot::Axis freqAxis() const;    // around the products the standard reads
    scope::plot::Axis levelAxis() const;   // dBFS, down past the lower floor

    // ── Drawing
    juce::Path spectrumPath (const scope::plot::Plot&, const std::vector<float>& db) const;
    void drawSpectra  (juce::Graphics&, const scope::plot::Plot&) const;
    void drawProducts (juce::Graphics&, const scope::plot::Plot&) const;
    void drawBadge    (juce::Graphics&) const;
    void drawReadouts (juce::Graphics&, const scope::plot::Plot&) const;
    void drawRow      (juce::Graphics&, int lx, int rx, int y, const juce::String& label,
                       const juce::String& value, juce::Colour) const;
    std::vector<scope::plot::Tick> freqTicks (const scope::plot::Axis&) const;
    juce::String wellMessage() const;
    juce::String postText() const;   // the panel's IMD rows
    juce::String preText() const;
    static juce::String productName (const scope::imd::Standard&, int index);

    PostProcessor& m_proc;
    scope::plot::PlotStyle m_style = scope::theme::plotStyle();
    scope::plot::Zoom      m_zoom;
    ToneShapeSegments    m_shapeSeg;
    uint32_t m_shape = scope::ToneSmpte;
    bool     m_toneActive = false, m_paused = false;
    PostProcessor::ImdResult m_res;
    uint32_t m_lastGen = 0xffffffffu;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ImdView)
};
