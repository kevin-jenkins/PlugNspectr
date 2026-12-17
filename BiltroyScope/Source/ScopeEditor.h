/*
  ==============================================================================
    Biltroy Scope  -  ScopeEditor.h

    Shows what the instance's role calls for, and switches when the role does:
      - Post: Scope's window frame around Post's tabs (ScopeFrame, #93), with
        the role switch in its title bar.
      - Pre: a small panel (#99): whether it is linked to the Scope after the
        plugin, what it sends on (your audio or a test signal), the input
        level, and a button that brings the main view forward. The amber
        frame shows while it sends a test signal.
      - Not known yet, or a third instance: the same small window, saying why.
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

    static constexpr int kPanelW = 440, kPanelH = 380;

    // What the small panel says, for the role on show (tests read it).
    // bar: the title bar's right-hand label. Pre only: linked, sending, level.
    struct PanelText
    {
        juce::String bar, title, detail, status;
        bool linked = false, sending = false;
        juce::String sendingText, levelValue;
    };
    // What the panel shows, as of the last tick.
    const PanelText& panelText() const { return m_panel; }

    // The Pre panel's "Show the main view".
    void showMainView();

    // The small window's regions.
    struct PanelLayout { juce::Rectangle<int> titleBar, logo, body, status, tiles, level, sendingTile, button, hint, role; };
    PanelLayout panelLayout() const;

    // Test seams.
    scope::Role shownRoleForTest() const       { return m_shown; }
    scope::ScopeFrame* frameForTest()           { return m_frame.get(); }
    juce::ComboBox& roleBoxForTest()            { return m_roleBox; }
    juce::Button&   showMainButtonForTest()     { return m_showMain; }
    // Pins what the Pre panel reads from Pre and the IPC: linked, sending,
    // and the input level (linear RMS).
    void setPreStatusForTest (bool linked, bool sending, float level)
    { m_testStatus = true; m_testLinked = linked; m_testSending = sending; m_testLevel = level; timerCallback(); }
    void refreshForTest()                       { timerCallback(); }

private:
    void timerCallback() override;
    void show (scope::Role role);
    void applySavedSize (int w, int h);
    void paintTitleBar (juce::Graphics&, const PanelText&) const;
    void paintPrePanel (juce::Graphics&, const PanelText&) const;
    void paintOverChildren (juce::Graphics&) override;
    bool preLinked() const;
    bool preSending() const;

    BiltroyScopeProcessor& m_proc;
    scope::Role m_shown = scope::Role::Unknown;
    bool        m_shownOnce = false;
    std::unique_ptr<scope::ScopeFrame> m_frame;
    juce::ComboBox m_roleBox;
    int         m_roleBoxSynced = 0;   // the setting's id the role menu last showed from the processor
    juce::TextButton m_showMain { "Show the main view" };
    juce::String m_showMainHint;          // what "Show the main view" did
    int   m_hintTicks = 0;                // ticks left before the hint goes
    static constexpr int kHintTicks = 15 * 6;   // six seconds at 15 Hz
    PanelText m_panel;
    PanelText computePanelText() const;
    float m_levelDb = -100.0f;            // shown input level, dBFS, with a slow fall
    bool  m_testStatus = false, m_testLinked = false, m_testSending = false;
    float m_testLevel = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BiltroyScopeEditor)
};
