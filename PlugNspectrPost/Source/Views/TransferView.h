#pragma once

#include <JuceHeader.h>
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "../PnsTransferFit.h"
#include "ViewOptions.h"
#include "ViewCommon.h"
#include "../PnsState.h"
#include "Plot.h"
#include "PlotZoom.h"
#include "ReferenceSlots.h"
#include "ExportTable.h"
#include "../../../BiltroyScope/Source/Theme/ScopePlotStyle.h"

#include <array>
#include <vector>

//==============================================================================
// Transfer view — measured dynamics transfer curve (output level vs input level)
// (kevin-jenkins/biltroy-bench-backlog#108): level in vs out beside the gain
// change, over the range the ramp plays, with
// the way up and the way down in two colours and the threshold marked.
//==============================================================================
class TransferView : public juce::Component,
                     public pns::exporting::Source,
                     public MeasureControl
{
public:
    explicit TransferView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    void resized ()                   override;
    void update  ();
    // Input level, then each curve drawn (live and stored): its output and gain (#58).
    pns::exporting::Table exportTable() const override;
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner

    bool isMeasureActive() const override { return m_measureActive; }
    std::function<void()> onMeasureChanged;
    // Scope's dock Measure drives this in place of the view's own button:
    // the same path as a click on it, and the view's button hidden.
    void setMeasure (bool on) override { if (on == isMeasureActive()) return;
                                         m_measureBtn.setToggleState (on, juce::dontSendNotification);
                                         if (m_measureBtn.onClick) m_measureBtn.onClick(); }
    void setOwnMeasureShown (bool on) { m_measureBtn.setVisible (on); resized(); }
    void freezeForTest();
    // Saved state: the ramp settings. The stored curves are the processor's
    // reference store's (#55).
    bool hasFrozen() const { return m_slots.any(); }
    ReferenceSlots& slotsForTest() { return m_slots; }
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);
    void setCursorForTest (int x) { m_cursor.lockAt (x); }
    void setMeasureForTest (bool on) { if (on == m_measureActive) return;
                                       m_measureBtn.setToggleState (on, juce::dontSendNotification);
                                       m_measureBtn.onClick(); }
    bool disarm() { if (! m_measureActive) return false;
                    m_measureActive = false;
                    m_measureBtn.setToggleState (false, juce::dontSendNotification);
                    repaint(); return true; }

    // The plot's look (the Biltroy theme's).
    void setPlotStyle (const pns::plot::PlotStyle& s) { m_style = s; repaint(); }
    // Two plots side by side over the ramp's range, under the TEST tabs' row
    // (#119): the controls at the heights of the frame's look (#125), the row
    // where every TEST tab has it, so nothing moves between tabs.
    static constexpr int   kControlH = TitleRow::kHeight, kSegmentH = TitleRow::kSegmentH;   // a test holds these to the theme's
    static constexpr int   kButtonW = 78, kGroupGap = 10;

    // The ramp Pre plays (#69): a tone from startDb up to endDb (peak dBFS)
    // over `seconds`, then back to the start, at once or ramping down as long
    // when `back`. Kept to what Pre plays: -100..0 dBFS at least 1 dB apart
    // (an upside-down range is not a ramp: the default levels), 100 Hz..10 kHz,
    // 1..60 s. New settings go to Pre through onRampChanged; the curves are
    // read over the ramp they were measured with until Measure sends them.
    struct Ramp
    {
        double startDb = -60.0, endDb = 0.0, toneHz = 1000.0, seconds = 6.0;
        bool   back = false;
        bool operator== (const Ramp& o) const
        { return startDb == o.startDb && endDb == o.endDb && toneHz == o.toneHz && seconds == o.seconds && back == o.back; }
        bool operator!= (const Ramp& o) const { return ! (*this == o); }
    };
    static constexpr double kRampMinDb = -100.0, kRampMaxDb = 0.0, kRampMinSpanDb = 1.0;
    static constexpr double kRampMinHz = 100.0, kRampMaxHz = 10000.0;
    static constexpr double kRampMinSeconds = 1.0, kRampMaxSeconds = 60.0;
    // The toolbar's speeds: Fast is today's ramp, Slow lets a slow
    // release keep up.
    static constexpr double kFastRampSeconds = 6.0, kSlowRampSeconds = 20.0;
    static Ramp sanitize (Ramp r);
    const Ramp& ramp() const noexcept { return m_ramp; }
    void setRamp (const Ramp& r);
    std::function<void()> onRampChanged;

    // Test seams: the curves as if measured, and where the plots are.
    // setTransferForTest's curves read as measured with the current ramp.
    void setTransferForTest (const PlugNspectrPostProcessor::TransferResult& t)
    { m_tr = t; m_curveRamp = { m_ramp.startDb, m_ramp.endDb }; repaint(); }
    pns::TransferFit fitForTest() const { return fit(); }
    juce::Rectangle<float> levelPlotRectForTest() const;
    juce::Rectangle<float> levelPlotAreaForTest() const { return levelPlot().area(); }   // Scope: the plot with its title
    juce::Rectangle<float> gainPlotRectForTest() const;
    juce::Range<float> inputRangeForTest() const { const auto r = inRange(); return { r.lo, r.hi }; }
    struct AxisForTest { float lo, hi, step; };
    AxisForTest gainAxisForTest() const { const auto r = gainRange(); return { r.lo, r.hi, r.step }; }
    float cursorInputDbForTest() const;
    // The toolbar: the way back (0 up only, 1 up and down) and the
    // speed (0 slow, 1 fast; -1 for a length neither names).
    bool rampControlsShownForTest() const { return m_wayBtn[0].isVisible(); }
    int  wayForTest() const   { return m_wayBtn[1].getToggleState() ? 1 : m_wayBtn[0].getToggleState() ? 0 : -1; }
    int  speedForTest() const { return m_speedBtn[1].getToggleState() ? 1 : m_speedBtn[0].getToggleState() ? 0 : -1; }
    void clickWayForTest (int i)   { m_wayBtn[(size_t) i].onClick(); }
    void clickSpeedForTest (int i) { m_speedBtn[(size_t) i].onClick(); }
    std::vector<juce::TextButton*> rampButtonsForTest() { return { &m_wayBtn[0], &m_wayBtn[1], &m_speedBtn[0], &m_speedBtn[1] }; }
    std::vector<juce::TextButton*> toolbarButtonsForTest() { std::vector<juce::TextButton*> v { &m_slots.storeButtonForTest() };
                                                             if (m_measureBtn.isVisible()) v.push_back (&m_measureBtn);
                                                             return v; }
    std::vector<pns::plot::LegendItem> legendForTest() const { return legendItems (shownSeries()); }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp   (const juce::MouseEvent&) override;
    void mouseWheelMove   (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    pns::plot::Zoom& zoomForTest (int plot) noexcept { return m_zoom[(size_t) plot]; }   // 0 level, 1 gain
    pns::plot::Axis inAxisForTest() const   { return levelPlot().xAxis(); }
    pns::plot::Axis gainLevelAxisForTest() const { return gainPlot().yAxis(); }

private:
    using Engine = pns::TransferEngine;
    static constexpr int   kBins = Engine::kBins;
    // The stored curves, as the view draws them: every window's curve, its
    // valid bins, and its slot's dash pattern.
    struct Stored { std::array<float, kBins> out {}; std::array<bool, kBins> valid {}; int dash = 0; };
    std::vector<Stored> stored() const;
    static bool drawable (const pns::refs::Curve& c)   // this tab's shape: a level and a flag per bin
    {
        const auto* out = c.get ("out");
        const auto* valid = c.get ("valid");
        return out != nullptr && valid != nullptr && out->size() == (size_t) kBins && valid->size() == (size_t) kBins;
    }
    bool storable() const;
    std::optional<pns::refs::Curve> captureCurve() const;
    pns::TransferFit fit() const;
    bool cursorInPlot (juce::Point<float>) const;

    // The two plots and what they show.
    struct Range { float lo, hi, step; };   // ticks at the step's multiples
    std::pair<double, double> shownRampDb() const;   // the curves' ramp, or (none yet) the settings'
    Range inRange() const;                  // the RMS levels the ramp fills, out to 5 dB
    Range gainRange() const;                // the gain change's, from what is measured
    struct Series { Engine::Curve curve; juce::Colour colour; juce::String name, shortName; };
    std::vector<Series> shownSeries() const;
    std::vector<pns::plot::LegendItem> legendItems (const std::vector<Series>&) const;
    float cursorInputDb() const;            // the input level under the cursor, on the nearer plot
    pns::plot::Plot levelPlot() const;
    pns::plot::Plot gainPlot() const;
    void paintScope (juce::Graphics&);

    pns::plot::PlotStyle m_style = scope::theme::plotStyle();
    HoverCursor m_cursor;
    // #57, Scope's look only: level in vs out and the gain change, the input
    // level shared.
    pns::plot::ZoomGroup<2> m_zoom;
    pns::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes
    pns::plot::Plot scopePlot (int i) const { return i == 0 ? levelPlot() : gainPlot(); }
    void keepCursor (const pns::plot::Plot& lpBefore, const pns::plot::Plot& gpBefore);

    PlugNspectrPostProcessor& m_proc;
    PlugNspectrPostProcessor::TransferResult m_tr;
    std::pair<double, double> m_curveRamp { -60.0, 0.0 };   // the ramp m_tr was measured with
    Ramp m_ramp;

    juce::TextButton m_measureBtn { "Measure" };
    ReferenceSlots   m_slots;   // the stored curves (#55)
    // Scope's toolbar: the ramp's way back and its speed, as segments.
    std::array<juce::TextButton, 2> m_wayBtn, m_speedBtn;
    void syncRampButtons();
    juce::Rectangle<float> titleRow() const;   // Scope's row above the plots
    bool m_measureActive = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransferView)
};
