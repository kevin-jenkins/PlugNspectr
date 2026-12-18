#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsImd.h"
#include "Plot.h"
#include "PlotZoom.h"
#include "../../../BiltroyScope/Source/Theme/ScopePlotStyle.h"
#include "ToneShapeSegments.h"
#include "AveragingBadge.h"

//==============================================================================
// IMD view (backlog #65): the Harmonics tab's intermodulation modes. The twin
// tone's spectrum around its products, the tones alone beside what came
// through the plugin, on the shared plot; the IMD number and each product at
// its right. The measurement is the processor's (getImd, PnsImd.h): the view
// draws and forwards input only.
//==============================================================================
class ImdView : public juce::Component,
                public pns::exporting::Source
{
public:
    explicit ImdView (PlugNspectrPostProcessor& p);

    void paint   (juce::Graphics& g) override;
    // #58: frequency around the products, then Pre and Post's spectra as drawn.
    pns::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void setPlotStyle (const pns::plot::PlotStyle& s) { m_style = s; repaint(); }

    // Set by the tab: the twin tone shown (pns::ToneShape) and whether it plays.
    void setShape (uint32_t shape);
    void setToneActive (bool active);
    ToneShapeSegments& shapeSegments() noexcept { return m_shapeSeg; }

    // Test seams.
    void setResultForTest (const PlugNspectrPostProcessor::ImdResult& r) { m_res = r; repaint(); }
    juce::String imdTextForTest (bool post) const { return post ? postText() : preText(); }
    juce::String wellMessageForTest() const { return wellMessage(); }
    juce::StringArray productRowsForTest() const;
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    pns::plot::Axis freqAxisForTest() const { return plot().xAxis(); }
    pns::plot::Zoom& zoomForTest() noexcept { return m_zoom; }
    pns::plot::Axis levelAxisForTest() const { return plot().yAxis(); }
    static constexpr double kMinZoomDb = 10.0;   // the narrowest level zoom, as Harmonics' (#106)

    // Zoom (#57): drag, wheel, double-click to reset.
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
    const pns::imd::Standard& standard() const;
    bool hasResult() const { return m_toneActive || m_paused; }
    bool postRead() const  { return m_res.frames > 0 && m_res.post.valid; }
    bool toneFits() const;   // the standard can play at the sample rate

    // ── Layout: the title row (shape, title, badge), the plot, the readouts.
    static constexpr float kRowTop = 4.0f, kRowGap = 8.0f;
    static constexpr int   kRowH = 32, kPanelPad = 8, kRowStep = 14;
    juce::Rectangle<float> titleRow() const;
    juce::Rectangle<int>   panelBounds() const;
    pns::plot::Plot plot() const;
    pns::plot::Axis freqAxis() const;    // around the products the standard reads
    pns::plot::Axis levelAxis() const;   // dBFS, down past the lower floor

    // ── Drawing
    juce::Path spectrumPath (const pns::plot::Plot&, const std::vector<float>& db) const;
    void drawSpectra  (juce::Graphics&, const pns::plot::Plot&) const;
    void drawProducts (juce::Graphics&, const pns::plot::Plot&) const;
    void drawBadge    (juce::Graphics&) const;
    void drawReadouts (juce::Graphics&, const pns::plot::Plot&) const;
    void drawRow      (juce::Graphics&, int lx, int rx, int y, const juce::String& label,
                       const juce::String& value, juce::Colour) const;
    std::vector<pns::plot::Tick> freqTicks (const pns::plot::Axis&) const;
    juce::String wellMessage() const;
    juce::String postText() const;   // the panel's IMD rows
    juce::String preText() const;
    static juce::String productName (const pns::imd::Standard&, int index);

    PlugNspectrPostProcessor& m_proc;
    pns::plot::PlotStyle m_style = scope::theme::plotStyle();
    pns::plot::Zoom      m_zoom;
    ToneShapeSegments    m_shapeSeg;
    uint32_t m_shape = pns::ToneSmpte;
    bool     m_toneActive = false, m_paused = false;
    PlugNspectrPostProcessor::ImdResult m_res;
    uint32_t m_lastGen = 0xffffffffu;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ImdView)
};
