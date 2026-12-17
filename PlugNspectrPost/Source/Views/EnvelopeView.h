#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "ViewOptions.h"
#include "ViewCommon.h"
#include "Plot.h"
#include "PlotZoom.h"
#include "ReferenceSlots.h"
#include "../../../BiltroyScope/Source/Theme/ScopePlotStyle.h"

#include <array>
#include <cmath>
#include <optional>
#include <vector>

//==============================================================================
// Envelope view: how fast the plugin's gain follows a step in level. Pre
// steps the level up at 0 ms and back down at 500 ms; the plugin's gain
// over that second is drawn on the shared plot component, in the style it is
// given (kevin-jenkins/biltroy-bench-backlog#109), as a cut in dB below 0,
// with where it reached 90 % of the cut marked. The view draws and forwards
// input only.
//==============================================================================
class EnvelopeView : public juce::Component,
                     public pns::exporting::Source
{
public:
    explicit EnvelopeView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // #58: Time from the step, then the gain reduction (and stored curves).
    pns::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void setPlotStyle (const pns::plot::PlotStyle& s) { m_style = s; repaint(); }

    bool isMeasureActive() const { return m_measureActive; }
    std::function<void()> onMeasureChanged;
    // Scope's dock Measure drives this in place of the view's own button:
    // the same path as a click on it, and the view's button hidden.
    void setMeasure (bool on)         { if (on == isMeasureActive()) return;
                                        m_measureBtn.setToggleState (on, juce::dontSendNotification);
                                        if (m_measureBtn.onClick) m_measureBtn.onClick(); }
    void setOwnMeasureShown (bool on) { m_measureBtn.setVisible (on); resized(); }
    void setCursorForTest (int x) { m_cursor.lockAt (x); repaint(); }
    bool disarm() { if (! m_measureActive) return false;
                    m_measureActive = false;
                    m_measureBtn.setToggleState (false, juce::dontSendNotification);
                    repaint(); return true; }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp   (const juce::MouseEvent&) override;
    void mouseWheelMove   (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    pns::plot::Zoom& zoomForTest() noexcept { return m_zoom; }

    // Test seams.
    void setResultForTest (const PlugNspectrPostProcessor::EnvResult& r) { m_env = r; rescale(); repaint(); }
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    juce::Rectangle<float> stepDownNameBoxForTest() const;
    juce::Rectangle<float> attackLabelBoxForTest() const { return attackLabelBox (plot()); }
    juce::Rectangle<float> legendBoxForTest() const      { return plot().legendBounds (legend()); }
    pns::plot::Axis gainAxisForTest() const { return plot().yAxis(); }
    juce::StringArray readoutForTest (float ms) const { return readoutRows (ms); }
    std::vector<pns::plot::Tick> gainTicksForTest() const { return gainTicks(); }
    juce::Path curveForTest() const { return curve (plot()); }
    std::optional<float> dotGrForTest (float ms) const { return grAt (ms, true); }
    std::vector<pns::plot::LegendItem> legendForTest() const { return legend(); }
    ReferenceSlots& slotsForTest() { return m_slots; }
    void storeForTest() { m_slots.storeForTest(); }
    bool hasStored() const { return m_slots.any(); }
    juce::String attackLabelForTest() const { return attackLabel(); }
    juce::String messageForTest() const { return wellMessage(); }

    static constexpr const char* kPlotTitle = "Gain over time";
    static constexpr const char* kPlotTech  = "dB, by ms from the step up";
    static constexpr const char* kStepUp    = "Level steps up";
    static constexpr const char* kStepDown  = "Level steps back down";

private:
    static constexpr int kBins = PlugNspectrPostProcessor::kEnvBins;
    static constexpr float kCycleMs = 1000.0f, kStepDownMs = 500.0f;
    static constexpr float kRowTop = 4.0f, kRowGap = 8.0f;
    // The title row is the controls' height on every tab (Measure, in 1.x, a
    // plain button; the stored curves'), so the title and the plot stay put
    // from tab to tab.
    static constexpr int   kRowH = 32, kButtonW = 78;
    HoverCursor m_cursor;
    pns::plot::Zoom m_zoom;   // #57
    pns::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes

    // What the summary reads: the most gain reduction while the level is up,
    // the bin it first reached 90 % of that, and the bin (after the step
    // down) it was back to 10 % of where it started; -1 where not reached.
    struct Times { int nValid = 0; float peak = 0.0f; int att = 0; int rel = -1; };
    Times times() const;
    static float binMs (int b) { return (float) b / (float) kBins * kCycleMs; }

    juce::Rectangle<float> titleRow() const;
    pns::plot::Plot plot() const;
    void rescale();
    int  validBins() const;
    std::vector<pns::plot::LegendItem> legend() const;
    // A bin read and a number (the engine stores only finite ones).
    bool readable (int b) const { return m_env.valid[(size_t) b] && std::isfinite (m_env.grDb[(size_t) b]); }
    std::optional<float> grAt (float ms, bool onAxis) const;
    juce::StringArray readoutRows (float ms) const;
    std::vector<pns::plot::Tick> gainTicks() const;
    juce::Path curve (const pns::plot::Plot&) const;
    juce::Path curve (const pns::plot::Plot&, const float* grDb, const float* valid) const;
    // The stored gain curves (#55): series "gr", the cut per bin, and
    // "valid", 1 where it was read.
    std::optional<pns::refs::Curve> captureCurve() const;
    void drawStored (juce::Graphics&, const pns::plot::Plot&) const;
    juce::String attackLabel() const;   // "Attack 8 ms": where it reached 90 % of the cut
    juce::String wellMessage() const;   // nothing measured: what Measure does
    void drawStep   (juce::Graphics&, const pns::plot::Plot&, float ms, const char* name) const;
    // Where a step's name goes: right of its mark, or left of it, or under
    // the legend, whichever first keeps clear of the legend; empty when the
    // mark is zoomed out of view (#57).
    juce::Rectangle<float> stepNameBox (const pns::plot::Plot&, float ms, const char* name) const;
    // "Attack 8 ms" beside its dot; empty with no attack read or the dot
    // zoomed out of view.
    juce::Rectangle<float> attackLabelBox (const pns::plot::Plot&) const;
    void drawCurve  (juce::Graphics&, const pns::plot::Plot&) const;
    void drawAttack (juce::Graphics&, const pns::plot::Plot&) const;
    void drawCursor (juce::Graphics&, const pns::plot::Plot&) const;

    PlugNspectrPostProcessor& m_proc;
    PlugNspectrPostProcessor::EnvResult m_env;
    struct Range { float span, step; };   // the axis: -span to +step, ticks every step
    static const std::array<Range, 15>& ranges();
    Range m_range { 6.0f, 2.0f };

    pns::plot::PlotStyle m_style = scope::theme::plotStyle();
    juce::TextButton m_measureBtn { "Measure" };
    ReferenceSlots   m_slots;   // the stored curves (#55)
    bool m_measureActive = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EnvelopeView)
};
