#pragma once

#include <JuceHeader.h>
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsSweepDistortion.h"
#include "ViewOptions.h"
#include "ViewCommon.h"
#include "../PnsState.h"

#include <array>
#include <vector>

//==============================================================================
// Distortion tab: THD and its H2 and H3 against frequency, from the
// exponential sweep (backlog #61). Measure has Pre play the sweep at the
// header's tone level; each capture is analysed off the message thread by
// the processor and drawn here. The view draws and forwards input only.
//==============================================================================
class ThdSweepView : public juce::Component
{
public:
    explicit ThdSweepView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    void resized ()                   override;
    void update  ();                    // timer: a new result, progress, the processor's state
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner

    bool isMeasureActive() const { return m_proc.isSweepMeasuring(); }
    std::function<void()> onMeasureChanged;
    // Scope's dock Measure drives this in place of the view's own button:
    // the same path as a click on it, and the view's button hidden.
    void setMeasure (bool on)         { if (on == isMeasureActive()) return;
                                        m_measureBtn.setToggleState (on, juce::dontSendNotification);
                                        if (m_measureBtn.onClick) m_measureBtn.onClick(); }
    void setOwnMeasureShown (bool on) { m_measureBtn.setVisible (on); }
    bool disarm();

    // Saved state: the frozen THD curve, if any.
    bool hasFrozen() const { return m_hasFrozen; }
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

    // Tests.
    void freezeForTest();
    void setCursorForTest (int x) { m_cursor.lockAt (x); }
    void clickMeasureForTest()           { click (m_measureBtn); }
    void clickLengthForTest (int index)  { click (m_lengthBtn[(size_t) index]); }
    const pns::SweepDistortion& resultForTest() const { return m_dist; }
    const std::vector<float>& frozenHzForTest() const  { return m_frozenHz; }
    const std::vector<float>& frozenThdForTest() const { return m_frozenThd; }
    juce::String statusForTest() const { return statusText(); }
    juce::String frozenLabelForTest() const { return frozenLabel(); }
    juce::String thdNameForTest (int i) const { return thdName (i); }
    juce::StringArray readoutForTest (int i) const { return readoutRows (i); }
    double axisTopHzForTest() const { return axes().hiHz; }
    juce::Path frozenPathForTest() const
    {
        const std::vector<double> hz (m_frozenHz.begin(), m_frozenHz.end());
        return curve (axes(), hz, m_frozenThd, {});
    }

private:
    // The plot's frame, and its axes for the result shown.
    struct Axes
    {
        juce::Rectangle<float> plot;
        double loHz = 20.0, hiHz = 12000.0;
        float  yLo = -3.0f, yHi = 0.0f;   // log10 of %
        float x (double f) const;
        float y (float pct) const;
    };
    Axes axes() const;
    double rateShown() const;
    void drawGrid    (juce::Graphics&, const Axes&) const;
    void drawCurves  (juce::Graphics&, const Axes&) const;
    void drawLegend  (juce::Graphics&, const Axes&) const;
    void drawCursor  (juce::Graphics&, const Axes&) const;
    void drawStatus  (juce::Graphics&, const Axes&) const;
    juce::String statusText() const;
    juce::String frozenLabel() const;
    juce::String thdName (int i) const;
    juce::StringArray readoutRows (int i) const;
    std::vector<uint8_t> thdShown() const;
    std::vector<uint8_t> floorShown() const;
    // The last capture held mostly noise: Post isn't hearing Pre's sweep.
    bool notHearingPre() const { return m_proc.sweepStatus() == pns::SweepStatus::NotHearingPre; }
    juce::Path curve (const Axes&, const std::vector<double>& hz, const std::vector<float>& pct,
                      const std::vector<uint8_t>& ok) const;
    void doFreeze();
    void syncButtons();
    void selectLength (int index);
    void showFreeze();
    // A click as the user makes it (toggle, then onClick), now: triggerClick
    // only posts one.
    static void click (juce::TextButton& b)
    {
        if (b.getClickingTogglesState())
            b.setToggleState (b.getRadioGroupId() != 0 || ! b.getToggleState(), juce::dontSendNotification);
        if (b.onClick) b.onClick();
    }

    PlugNspectrPostProcessor& m_proc;
    pns::SweepDistortion m_dist;
    uint32_t m_gen = 0;
    float    m_progress = 0.0f;
    bool     m_running = false;
    HoverCursor m_cursor;

    bool m_hasFrozen = false;
    std::vector<float> m_frozenHz, m_frozenThd;   // the THD curve, where it was read
    bool m_frozenLegacy = false;                  // converted from 1.3.0's stepped sweep

    juce::TextButton m_measureBtn { "Measure" };
    juce::TextButton m_freezeBtn  { "Freeze"  };
    std::array<juce::TextButton, pns::sweep::kNumLengths> m_lengthBtn;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ThdSweepView)
};
