#pragma once

#include <JuceHeader.h>
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "ViewOptions.h"
#include "ViewCommon.h"
#include "../PnsState.h"

//==============================================================================
// Transfer view — measured dynamics transfer curve (output level vs input level)
//==============================================================================
class TransferView : public juce::Component
{
public:
    explicit TransferView (PlugNspectrPostProcessor& p);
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
    void freezeForTest();
    // Saved state: the frozen reference, if any.
    bool hasFrozen() const { return m_hasFrozen; }
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);
    void setCursorForTest (int x) { m_cursor.lockAt (x); }
    bool disarm() { if (! m_measureActive) return false;
                    m_measureActive = false;
                    m_measureBtn.setToggleState (false, juce::dontSendNotification);
                    repaint(); return true; }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    static constexpr int kBins = PlugNspectrPostProcessor::kDynBins;
    void doFreeze();
    HoverCursor m_cursor;

    PlugNspectrPostProcessor& m_proc;
    PlugNspectrPostProcessor::DynResult m_dyn;

    bool m_hasFrozen = false;
    std::array<float, kBins> m_frozenOut {};
    std::array<bool,  kBins> m_frozenValid {};

    juce::TextButton m_measureBtn { "Measure" };
    juce::TextButton m_freezeBtn  { "Freeze"  };
    bool m_measureActive = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransferView)
};
