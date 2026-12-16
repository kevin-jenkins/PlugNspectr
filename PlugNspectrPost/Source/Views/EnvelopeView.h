#pragma once

#include <JuceHeader.h>
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "ViewOptions.h"
#include "ViewCommon.h"

//==============================================================================
// Envelope view — measured attack/release (gain reduction vs time)
//==============================================================================
class EnvelopeView : public juce::Component
{
public:
    explicit EnvelopeView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    void resized ()                   override;
    void update  ();
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner

    bool isMeasureActive() const { return m_measureActive; }
    std::function<void()> onMeasureChanged;
    // Scope's dock Measure drives this in place of the view's own button:
    // the same path as a click on it, and the view's button hidden.
    void setMeasure (bool on)         { if (on == isMeasureActive()) return;
                                        m_measureBtn.setToggleState (on, juce::dontSendNotification);
                                        if (m_measureBtn.onClick) m_measureBtn.onClick(); }
    void setOwnMeasureShown (bool on) { m_measureBtn.setVisible (on); }
    void setCursorForTest (int x) { m_cursor.lockAt (x); }
    bool disarm() { if (! m_measureActive) return false;
                    m_measureActive = false;
                    m_measureBtn.setToggleState (false, juce::dontSendNotification);
                    repaint(); return true; }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    static constexpr int kBins = PlugNspectrPostProcessor::kEnvBins;
    HoverCursor m_cursor;

    PlugNspectrPostProcessor& m_proc;
    PlugNspectrPostProcessor::EnvResult m_env;
    float m_grHi = 6.0f;   // auto-scaled GR range top

    juce::TextButton m_measureBtn { "Measure" };
    bool m_measureActive = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EnvelopeView)
};
