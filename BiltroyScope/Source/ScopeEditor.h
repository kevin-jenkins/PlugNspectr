/*
  ==============================================================================
    Biltroy Scope  -  ScopeEditor.h

    Shows what the instance's role calls for, and switches when the role does:
      - Post: Scope's window frame around Post's tabs (ScopeFrame, #93), with
        the role switch in its title bar.
      - Pre: a small "Sending to Scope" panel.
      - Not known yet, or a third instance: the same small panel, saying why.
    Every view has the role switch (Auto / Pre / Post), for routings the
    detection can't see.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "ScopeProcessor.h"

namespace scope { class ScopeFrame; }

class BiltroyScopeEditor : public juce::AudioProcessorEditor,
                           private juce::Timer
{
public:
    explicit BiltroyScopeEditor (BiltroyScopeProcessor&);
    ~BiltroyScopeEditor() override;

    void paint   (juce::Graphics&) override;
    void resized () override;

    static constexpr int kPanelW = 440, kPanelH = 230;

    // What the small panel says, for the role on show (tests read it).
    struct PanelText { juce::String title, detail, status; };
    PanelText panelText() const;

    // Test seams.
    scope::Role shownRoleForTest() const       { return m_shown; }
    scope::ScopeFrame* frameForTest()           { return m_frame.get(); }
    juce::ComboBox& roleBoxForTest()            { return m_roleBox; }
    void refreshForTest()                       { timerCallback(); }

private:
    void timerCallback() override;
    void show (scope::Role role);
    void applySavedSize (int w, int h);

    BiltroyScopeProcessor& m_proc;
    scope::Role m_shown = scope::Role::Unknown;
    bool        m_shownOnce = false;
    std::unique_ptr<scope::ScopeFrame> m_frame;
    juce::ComboBox m_roleBox;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BiltroyScopeEditor)
};
