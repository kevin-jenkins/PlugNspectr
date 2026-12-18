#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsSweepDistortion.h"
#include "ViewOptions.h"
#include "ViewCommon.h"
#include "../PnsState.h"
#include "Plot.h"
#include "PlotZoom.h"
#include "ReferenceSlots.h"
#include "../../../BiltroyScope/Source/Theme/ScopePlotStyle.h"

#include <array>
#include <vector>

//==============================================================================
// Distortion tab: THD against frequency, from the exponential sweep (backlog
// #61), over the measurement's own floor, on the shared plot component in the
// style it is given (backlog #110). The cursor reads THD, H2 and H3 at any
// frequency. Measure has Pre play the sweep at the tone level; each capture
// is analysed off the message thread by the processor and drawn here. The
// view draws and forwards input only.
//==============================================================================
class ThdSweepView : public juce::Component,
                     public pns::exporting::Source,
                     public MeasureControl
{
public:
    explicit ThdSweepView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // #58: Frequency, then THD through the plugin and the floor (and stored curves).
    pns::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();                    // timer: a new result, progress, the processor's state
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void setPlotStyle (const pns::plot::PlotStyle& s);

    // Its own sweep: while the EQ curve's family by level has the sweep
    // (#62), this tab's Measure is off, and turning it on takes the sweep back.
    bool isMeasureActive() const override { return m_proc.isSweepMeasuring() && ! m_proc.isDriveFamilyOn(); }
    std::function<void()> onMeasureChanged;
    // Scope's dock Measure drives this in place of the view's own button:
    // the same path as a click on it, and the view's button hidden.
    void setMeasure (bool on) override { if (on == isMeasureActive()) return;
                                         m_measureBtn.setToggleState (on, juce::dontSendNotification);
                                         if (m_measureBtn.onClick) m_measureBtn.onClick(); }
    void setOwnMeasureShown (bool on) { m_measureBtn.setVisible (on); resized(); }
    bool disarm();

    // Saved state: none of its own now; the stored THD curves are the
    // processor's reference store's (#55).
    bool hasFrozen() const { return m_slots.any(); }
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp   (const juce::MouseEvent&) override;
    void mouseWheelMove   (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    pns::plot::Zoom& zoomForTest() noexcept { return m_zoom; }

    // Tests.
    void freezeForTest();
    void setCursorForTest (int x) { m_cursor.lockAt (x); }
    void clickMeasureForTest()           { click (m_measureBtn); }
    void clickLengthForTest (int index)  { click (m_lengthBtn[(size_t) index]); }
    juce::TextButton& lengthButtonForTest (int index) { return m_lengthBtn[(size_t) index]; }
    juce::TextButton& freezeButtonForTest()           { return m_slots.storeButtonForTest(); }
    ReferenceSlots& slotsForTest()                    { return m_slots; }
    const pns::SweepDistortion& resultForTest() const { return m_dist; }
    // The first stored curve's points and name.
    std::vector<float> frozenHzForTest() const  { const auto s = stored(); return s.empty() ? std::vector<float>() : s[0].hz; }
    std::vector<float> frozenThdForTest() const { const auto s = stored(); return s.empty() ? std::vector<float>() : s[0].thd; }
    juce::String statusForTest() const { return statusText(); }
    juce::Rectangle<float> statusRectForTest() const { return statusRect (plot()); }
    juce::String frozenLabelForTest() const { return frozenLabel(); }
    juce::String thdNameForTest (int i) const { return thdName (i); }
    juce::StringArray readoutForTest (int i) const { return readoutRows (i); }
    double axisTopHzForTest() const { return plot().xAxis().hi; }
    pns::plot::Axis freqAxisForTest() const { return plot().xAxis(); }
    const HoverCursor& cursorForTest() const noexcept { return m_cursor; }
    int cursorPointForTest() const { return pointAt (plot().xValueAt (m_cursor.x)); }   // the reading the cursor shows
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    pns::plot::Axis levelAxisForTest() const { return plot().yAxis(); }
    juce::Path frozenPathForTest() const
    {
        const auto s = stored();
        if (s.empty()) return {};
        const std::vector<double> hz (s[0].hz.begin(), s[0].hz.end());
        return curve (plot(), hz, s[0].thd, {});
    }
    // A result to draw without a capture.
    void setResultForTest (const pns::SweepDistortion& d) { m_dist = d; repaint(); }
    juce::String plotTitleForTest() const { return kPlotTitle; }
    std::vector<pns::plot::LegendItem> legendForTest() const { return legend(); }

    static constexpr const char* kPlotTitle = "Distortion by frequency";
    static constexpr const char* kPlotTech  = "THD, dB below the tone";
    static constexpr float kSpanDb = 80.0f;   // the level axis: four decades of %
    // The controls' heights, Scope's size.controlHeight and size.segmentHeight
    // (1.x builds without the theme tokens; a Scope test holds them equal).
    static constexpr int kControlH = TitleRow::kHeight, kSegmentH = TitleRow::kSegmentH;

private:
    // The row above the plot (title, controls) and the gaps round it.
    static constexpr int   kSegW = 48, kButtonW = 78, kGroupGap = 10;
    static constexpr float kLegendClear = 28.0f;   // the cursor box starts under the legend
    // The plot: 20 Hz to fs/4 across (20 kHz at most), the level in dB below
    // the tone, kSpanDb tall and topped 20 dB above the highest reading.
    pns::plot::Plot plot() const;
    juce::Rectangle<float> titleRow() const;
    double rateShown() const;
    void drawCurves  (juce::Graphics&, const pns::plot::Plot&) const;
    void drawCursor  (juce::Graphics&, const pns::plot::Plot&) const;
    void drawStatus  (juce::Graphics&, const pns::plot::Plot&) const;
    juce::Rectangle<float> statusRect (const pns::plot::Plot&) const;
    std::vector<pns::plot::LegendItem> legend() const;
    int  pointAt (double hz) const;   // the result's point nearest hz
    juce::String statusText() const;
    juce::String frozenLabel() const;
    juce::String thdName (int i) const;
    juce::StringArray readoutRows (int i) const;
    std::vector<uint8_t> thdShown() const;
    std::vector<uint8_t> floorShown() const;
    // The last capture held mostly noise: Post isn't hearing Pre's sweep.
    bool notHearingPre() const { return m_proc.sweepStatus() == pns::SweepStatus::NotHearingPre; }
    juce::Path curve (const pns::plot::Plot&, const std::vector<double>& hz, const std::vector<float>& pct,
                      const std::vector<uint8_t>& ok) const;
    // The stored THD curves as the view draws them: where each was read, its
    // values, its name and its slot's dash pattern.
    struct Stored { std::vector<float> hz, thd; juce::String name; int dash = 0; };
    std::vector<Stored> stored() const;
    static bool drawable (const pns::refs::Curve& c)   // this tab's shape: two or more points, each a level
    {
        const auto* hz = c.get ("hz");
        const auto* thd = c.get ("thd");
        return hz != nullptr && thd != nullptr && hz->size() >= 2 && hz->size() == thd->size();
    }
    std::optional<pns::refs::Curve> captureCurve() const;
    void syncButtons();
    void selectLength (int index);
    // A click as the user makes it (toggle, then onClick), now: triggerClick
    // only posts one.
    static void click (juce::TextButton& b)
    {
        if (b.getClickingTogglesState())
            b.setToggleState (b.getRadioGroupId() != 0 || ! b.getToggleState(), juce::dontSendNotification);
        if (b.onClick) b.onClick();
    }

    PlugNspectrPostProcessor& m_proc;
    pns::plot::PlotStyle m_style = scope::theme::plotStyle();
    pns::SweepDistortion m_dist;
    uint32_t m_gen = 0;
    float    m_progress = 0.0f;
    bool     m_running = false;
    HoverCursor m_cursor;
    pns::plot::Zoom m_zoom;   // #57
    pns::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes

    juce::TextButton m_measureBtn { "Measure" };
    ReferenceSlots   m_slots;   // the stored curves (#55)
    std::array<juce::TextButton, pns::sweep::kNumLengths> m_lengthBtn;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ThdSweepView)
};
