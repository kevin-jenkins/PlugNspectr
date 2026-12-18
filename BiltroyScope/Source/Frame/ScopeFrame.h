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
#include "../ScopeUpdateCheck.h"
#include <JuceHeader.h>
#include "FrameLayout.h"
#include "ScopeChannelMenu.h"
#include "../../../PlugNspectrPost/Source/PostTabs.h"
#include "../../../PlugNspectrPost/Source/PlugNspectrTheme.h"
#include "ScopeControls.h"   // the tabs' own controls
#include "ScopeSnapshot.h"
#include "CpuReadout.h"
#include "FrameTab.h"
#include "MeasureButton.h"
#include "FrameText.h"

namespace scope
{
class AboutButton;
class ScopeAbout;

class ScopeFrame : public juce::Component,
                   public PostTabIds,
                   private juce::Timer,
                   private juce::ComponentListener,
                   private UserSettings::Listener,
                   private update::Checker::Listener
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
    // warn: a test signal or the difference replaces what you hear (amber).
    // compare: before/after is on. setup: a setup problem to fix.
    using HeadlineText = text::Headline;
    HeadlineText headlineText() const;
    // A test signal or Null's difference replaces what you hear: the amber
    // frame, the amber question line (#178).
    bool replacingAudio() const;
    // The window's frame: amber, the calmer Compare while before/after
    // changes what you hear, or none (#178).
    text::Frame frameKind() const;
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
    static float                 shownDbForTest (float db)   { return text::shownDb (db); }
    AboutButton&                 aboutButtonForTest()        { return *m_infoBtn; }
    ScopeAbout&                  aboutForTest()              { return *m_about; }
    void                         tickForTest()               { timerCallback(); }
    // How often a tick found the frame changed and repainted for it.
    int                          frameChangesForTest() const { return m_frameChanges; }
    void                         showAboutForTest (bool on);
    // The update check's answer shown again, as when the check ends (#172).
    void                         refreshUpdateForTest()      { refreshUpdate(); }
    update::Checker&             updateCheckerForTest()      { return *m_updates; }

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
    // The constructor's stages, in the order the children stack and take focus.
    void addContent();
    void addTabs();
    void addKnobs();
    void addMeasure();
    void addChannelChoice();
    void addBeforeAfter();
    void wireEdits();
    void addAboutButton();
    void addSnapshotAndCpu();
    void addAbout();
    void addAboutInfo();
    void addAboutDefaults();
    void addUpdateCheck();
    void refreshUpdate();   // About's link and the button's dot, from the check
    void updateCheckFinished() override { refreshUpdate(); }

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
    // As the last tick read it (#179): the frame, the line and the readout
    // all describe the match the louder side was decided from.
    text::Match match() const { return m_match; }
    text::Match readMatch() const;   // now, from one read (a drop is never seen half-published)
    void        takeMatch();         // reads the match and moves the louder side, once a tick
    text::Monitor monitor() const;   // what may be changing what you hear, as the engine reports it
    void updateChannelEnable();
    void updateSetupWarning();
    void paintTitleBar (juce::Graphics&);
    void paintHeadline (juce::Graphics&, const HeadlineText&);
    void paintToolbar (juce::Graphics&, const HeadlineText&);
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
    juce::SharedResourcePointer<update::Checker> m_updates;   // the process's one check (#172)

    juce::String m_setupWarning;   // a setup problem to fix, or empty
    bool         m_sizeApplied = false;
    int          m_tick = 0;
    bool         m_knobDragging = false, m_editPending = false;   // #137: one note per drag
    void         projectEdited();
    int          m_shownTab = -1;
    text::Frame  m_wasFrame = text::Frame::none;   // frameKind() at the last tick
    text::Louder m_louder = text::Louder::neither; // the louder side, with hysteresis (#179)
    text::Match  m_match;                          // the match it was decided from
    int          m_frameChanges = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ScopeFrame)
};
} // namespace scope
