/*
  ==============================================================================
    Biltroy Scope  -  Frame/ScopeFrame.h

    Scope's window in the Post role (kevin-jenkins/biltroy-bench-backlog#93):
    the title bar, headline, toolbar and dock around the tabs, which PostTabs
    supplies. The frame only draws and forwards input; every measurement, test
    signal and saved setting stays in PostTabs and the Post processor.

    The dock's tabs, knobs and Test Tone, the channel choice and About are
    plain working versions here; their own issues restyle them.
  ==============================================================================
*/

#pragma once

#include "../ScopeUserSettings.h"
#include <JuceHeader.h>
#include "FrameLayout.h"
#include "ScopeChannelMenu.h"
#include "../../../PlugNspectrPost/Source/PostTabs.h"
#include "../../../PlugNspectrPost/Source/PlugNspectrTheme.h"
#include "ScopeControls.h"   // the tabs' own controls
#include "ScopeSnapshot.h"
#include "CpuReadout.h"

namespace scope
{
class AboutButton;
class ScopeAbout;

// A dock tab: the selected one sits on a lift with a short bar along its top.
// An icon over its name; arrow keys move between tabs, Enter or Space selects.
class FrameTab : public juce::Button
{
public:
    // `iconSvgPath`: a 24 x 24 SVG path, drawn as a stroke.
    FrameTab (const juce::String& label, const char* iconSvgPath);
    void setActive (bool on) { if (on != m_active) { m_active = on; repaint(); } }
    bool isActive() const noexcept { return m_active; }
    // The label's font: the design size times the scale the frame shares
    // across the dock, so every label shrinks alike in a narrow window.
    juce::Font labelFont() const;
    void setLabelScale (float s) { if (s != m_scale) { m_scale = s; repaint(); } }
    // Whether the label, in its bolder (selected) weight, fits at scale s.
    bool labelFitsAt (float s) const;
    // The largest scale at which every one of these tabs' labels fits.
    static float sharedLabelScale (const juce::Array<FrameTab*>& tabs);
    static constexpr int kLabelPad = 2;
    // The pad either side of the label: kLabelPad, or 1 px in a dock that
    // tightened its spacing for labels that don't fit (FrameLayout).
    void setLabelPad (int p) { if (p != m_labelPad) { m_labelPad = p; repaint(); } }
    int  labelPad() const noexcept { return m_labelPad; }
    static constexpr float kMinLabelHeight = 9.0f;
    static constexpr int   kLabelBreath = 8;   // air either side of a label, inside its padding
    int labelWidth() const;                    // the label's width at design size, selected weight
    void paintButton (juce::Graphics&, bool over, bool down) override;
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { repaint(); }
    void focusLost   (FocusChangeType) override { repaint(); }

    std::function<void (int step)> onArrow;   // -1 left, +1 right: the frame moves focus
    static constexpr int kIconSize = 22;
    static constexpr int kIconGap  = 2;        // between icon and label
    const juce::Path& iconForTest() const noexcept { return m_icon; }

private:
    juce::Font scaled (juce::Font f, float s) const;
    juce::Path m_icon;
    bool  m_active = false;
    float m_scale  = 1.0f;
    int   m_labelPad = kLabelPad;
};

// The TEST tabs' one way to start and stop a test signal: "Measure" with the
// signal's name under it and a play icon; while measuring it fills amber,
// reads "Measuring" and shows a stop icon.
class MeasureButton : public juce::Button
{
public:
    MeasureButton() : juce::Button ("Measure") {}
    void setSignal (const juce::String& s) { if (s != m_signal) { m_signal = s; repaint(); } }
    const juce::String& signal() const noexcept { return m_signal; }
    juce::String label() const { return getToggleState() ? "Measuring" : "Measure"; }
    // Amber only while the signal is heard (a Pre is there to play it), as
    // the frame. Asked for and not heard: "Measuring", without the amber.
    void setHeard (bool h) { if (h != m_heard) { m_heard = h; repaint(); } }
    bool isAmber() const   { return getToggleState() && m_heard; }
    void paintButton (juce::Graphics&, bool over, bool down) override;

private:
    juce::String m_signal;
    bool m_heard = true;
};

class ScopeFrame : public juce::Component,
                   public PostTabIds,
                   private juce::Timer,
                   private juce::ComponentListener,
                   private UserSettings::Listener
{
public:
    explicit ScopeFrame (PlugNspectrPostProcessor&);
    ~ScopeFrame() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

    // Applies the project's saved tab, tone, view settings and, the first
    // time only, its window size (through onSavedSize).
    void applyHostState();
    std::function<void (int w, int h)> onSavedSize;

    // About opens and closes: the editor hides its role switch, which sits
    // above the frame, so nothing is clickable over the modal.
    std::function<void (bool shown)> onAboutShown;

    // Where the editor puts its role switch, in this component's coordinates.
    juce::Rectangle<int> roleSlot() const { return m_layout.roleBox; }

    // What the headline says, for the tab on show (tests read it).
    // warn: Scope is changing what you hear (amber). setup: a setup problem to fix.
    struct HeadlineText { juce::String question, finding, subline, heroLabel, heroValue, heroUnit, status; bool warn = false, setup = false; };
    HeadlineText headlineText() const;
    // A test signal, Null's difference or the before/after monitor is
    // changing what you hear: the amber frame, the amber question line.
    bool replacingAudio() const;
    // Before/after (#54) is changing what you hear: Before plays (the plugin
    // bypassed, or silence until matched), or After is turned down to match.
    bool beforeAfterHeard() const;
    // Whether the host is bypassing Scope now (the editor reads it from the
    // Scope processor). Bypassed, the difference isn't heard.
    std::function<bool()> hostBypassed;
    // A setting saved with the project changed (the editor tells the host).
    std::function<void()> onProjectChanged;

    // Test seams.
    PostTabs&                    contentForTest()            { return m_content; }
    ControlsLookAndFeel&         controlsLookForTest()       { return m_controlsLaf; }
    const frame::Layout&         layoutForTest() const       { return m_layout; }
    FrameTab&                    tabForTest (int i)          { return *m_tabs[i]; }
    PostTabs::TestPanel&         testPanelForTest()          { return m_panel; }
    juce::Slider&                knobForTest (int slot)      { return m_knobs[(size_t) juce::jlimit (0, kKnobSlots - 1, slot)]; }
    MeasureButton&               measureButtonForTest()      { return m_measureBtn; }
    ChannelChip&                 channelChipForTest()        { return m_channel; }
    juce::TextButton&            beforeButtonForTest()       { return m_beforeBtn; }
    juce::TextButton&            afterButtonForTest()        { return m_afterBtn; }
    juce::TextButton&            matchButtonForTest()        { return m_matchBtn; }
    const juce::String&          matchTextForTest() const    { return m_matchText; }
    const juce::String&          shownQuestionForTest() const { return m_shownQuestion; }
    static float                 shownDbForTest (float db)   { return shownDb (db); }
    AboutButton&                 aboutButtonForTest()        { return *m_infoBtn; }
    ScopeAbout&                  aboutForTest()              { return *m_about; }
    void                         tickForTest()               { timerCallback(); }
    // How often a tick found the warning changed and repainted for it.
    int                          replacingChangesForTest() const { return m_replacingChanges; }
    void                         showAboutForTest (bool on);

    // The snapshot menu's actions on the active tab (#58); the menu asks for
    // the files. Each says whether it worked.
    juce::Image snapshotImage();                     // the graph, at snapshot::kScale
    pns::exporting::Table exportTable();             // the tab's numbers, named for the tab
    bool savePng (const juce::File&);
    bool exportCsv (const juce::File&);
    bool copyImage();
    void chooseSnapshot (int itemId);                // what a menu choice does
    std::function<bool (const juce::Image&)> imageToClipboard = snapshot::copyImage;   // a seam
    SnapshotButton&              snapshotButtonForTest()     { return m_snapBtn; }
    CpuReadout&                  cpuReadoutForTest()         { return m_cpu; }

private:
    void timerCallback() override;
    void userPaletteChanged() override { applyPalette (UserSettings::paletteName()); }
    void applyPalette (const juce::String& name);   // every tab, and About's choice
    void componentVisibilityChanged (juce::Component&) override;
    void onTabChanged();
    void onStimulusChanged();
    void moveTabFocus (int from, int step);
    const PostTabs::TestKnob* knobSpec (int slot) const;   // the knob in this slot, or none
    void syncKnobs();
    void rebuildTestPanel();   // the dock's knobs and signal, from the active tab's testPanel()
    void refreshTestPanel();   // the same tab's panel changed: rebuilt if its knobs did, else their values
    void syncChannelButtons();
    void chooseSide (bool before);   // Before or After clicked: on to that side, or off if it was on
    void syncBeforeAfter();          // the buttons, the readout and the question line, from the engine
    static float shownDb (float db); // the match to 0.1 dB, as shown
    struct Match
    {
        bool valid = false, inForce = false;   // a match now; one still applied
        float validDb = 0.0f, inForceDb = 0.0f;   // to 0.1 dB, 0 when there is none
        bool drop() const { return inForce && ! valid; }   // left behind: measuring again
    };
    Match match() const;
    void updateChannelEnable();
    void updateSetupWarning();
    void paintHeadline (juce::Graphics&);
    void paintToolbar (juce::Graphics&);
    void paintDock (juce::Graphics&);

    PlugNspectrPostProcessor& m_proc;
    ControlsLookAndFeel       m_controlsLaf;   // the tabs' own controls, in the Scope look (#125)
    FocusVisibility           m_focusCue { *this, m_controlsLaf };   // focus rings for the keyboard only
    PostTabs                  m_content;
    frame::Layout             m_layout;

    juce::OwnedArray<FrameTab> m_tabs;
    static constexpr int kKnobSlots = PostTabs::kMaxTestKnobs;
    std::array<juce::Slider, kKnobSlots> m_knobs;   // the TEST tab's knobs, right-aligned to Measure
    PostTabs::TestPanel       m_panel;              // what the active tab put in the dock
    MeasureButton             m_measureBtn;
    ChannelChip               m_channel;
    juce::TextButton          m_beforeBtn { "Before" }, m_afterBtn { "After" }, m_matchBtn { "Match" };   // #54
    juce::String              m_matchText;      // the readout beside Match
    juce::String              m_shownQuestion;  // the question line as last painted
    SnapshotButton            m_snapBtn;
    CpuReadout                m_cpu;            // the plugin's processing cost (#72)
    std::unique_ptr<juce::FileChooser> m_chooser;   // the open Save PNG or Export CSV dialog
    std::unique_ptr<AboutButton> m_infoBtn;
    std::unique_ptr<ScopeAbout>  m_about;

    juce::String m_setupWarning;   // a setup problem to fix, or empty
    bool         m_sizeApplied = false;
    int          m_tick = 0;
    bool         m_knobDragging = false, m_editPending = false;   // #137: one note per drag
    void         projectEdited();
    int          m_shownTab = -1;
    bool         m_wasReplacing = false;   // replacingAudio() at the last tick
    int          m_replacingChanges = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ScopeFrame)
};
} // namespace scope
