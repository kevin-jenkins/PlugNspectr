/*
  ==============================================================================
    Biltroy Scope  -  Frame/ScopeFrame.cpp
  ==============================================================================
*/

#include "ScopeFrame.h"
#include "../Theme/ScopeTheme.h"
#include "../Theme/ScopePlotStyle.h"
#include "ScopeAbout.h"
#include "../ScopeUserSettings.h"
#include "ScopeBrand.h"

namespace scope
{
namespace tk = biltroy::theme;
using theme::colour;
using theme::font;
using theme::textWidth;

namespace
{
const char* const kTabLabels[PostTabIds::TabCount] = {
    "Tone", "Dynamics", "Waveform", "Stereo", "Null",
    "Harmonics", "EQ curve", "Compression", "Attack/Rel", "Distortion" };

// Each tab's icon: a 24 x 24 stroke, as the design draws it.
const char* const kTabIcons[PostTabIds::TabCount] = {
    "M3 17l4-6 4 3 4-8 6 9",                                                  // Tone
    "M3 12h4l2-5 3 10 2-5h7",                                                 // Dynamics
    "M3 12c2-6 4-6 6 0s4 6 6 0 4-6 6 0",                                      // Waveform
    "M9 7a5 5 0 1 0 0 10a5 5 0 1 0 0-10M15 7a5 5 0 1 0 0 10a5 5 0 1 0 0-10",  // Stereo
    "M6 18L18 6M12 5a7 7 0 1 0 0 14a7 7 0 1 0 0-14",                          // Null
    "M5 20V6M10 20v-9M14 20v-6M18 20v-4",                                     // Harmonics
    "M3 15c4 0 5-6 9-6s5 6 9 6",                                              // EQ curve
    "M4 20L13 11L20 8",                                                       // Compression
    "M3 18h4l2-12h6l2 12h4",                                                  // Attack/Rel
    "M3 19c6 0 12-4 18-14" };                                                 // Distortion

void styleKnob (juce::Slider& s)
{
    s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    // Its colours are the look's own (ControlsLookAndFeel::drawRotarySlider).
    s.setRotaryParameters (ControlsLookAndFeel::kKnobStart, ControlsLookAndFeel::kKnobEnd, true);
}

} // namespace

//==============================================================================
ScopeFrame::ScopeFrame (PlugNspectrPostProcessor& p)
    : m_proc (p), m_content (p), m_cpu (p.cpuMeter()),
      m_infoBtn (std::make_unique<AboutButton>()),
      m_about (std::make_unique<ScopeAbout>())
{
    // In this order: it is the order the children stack and take focus in.
    addContent();
    addTabs();
    addKnobs();
    addMeasure();
    addChannelChoice();
    addBeforeAfter();
    wireEdits();
    addAboutButton();
    addSnapshotAndCpu();
    addAbout();

    syncChannelButtons();
    m_content.switchTab (0);
    updateSetupWarning();
    startTimerHz (60);
}

// The tabs' views, in the theme and the Scope look, and what they tell the frame.
void ScopeFrame::addContent()
{
    m_content.setLookAndFeel (&m_controlsLaf);
    m_content.setPlotStyle (theme::plotStyle (UserSettings::palette()));   // every tab in the theme, in the user's palette (#73)
    addAndMakeVisible (m_content);
    m_content.onTabChanged      = [this] { onTabChanged(); };
    m_content.onStimulusChanged = [this] { onStimulusChanged(); };
    m_content.onHeadlineChanged = [this] { repaint (0, 0, getWidth(), tk::size::plotTop); };
    m_content.onTestPanelChanged = [this] { refreshTestPanel(); };
}

void ScopeFrame::addTabs()
{
    for (int i = 0; i < TabCount; ++i)
    {
        auto* t = m_tabs.add (new FrameTab (kTabLabels[i], kTabIcons[i]));
        t->setTooltip (PostTabs::tabQuestion (i));
        t->onClick = [this, i] { m_content.switchTab (i); };
        t->onArrow = [this, i] (int step) { moveTabFocus (i, step); };
        addAndMakeVisible (t);
    }
}

// The TEST tab's knobs, shown by rebuildTestPanel.
void ScopeFrame::addKnobs()
{
    for (int j = 0; j < kKnobSlots; ++j)
    {
        auto& k = m_knobs[(size_t) j];
        styleKnob (k);
        k.setLookAndFeel (&m_controlsLaf);   // drawn by the theme, not JUCE's stock rotary
        addChildComponent (k);
        k.onDragStart = [this] { m_knobDragging = true; };
        k.onDragEnd   = [this]
        {
            m_knobDragging = false;
            if (std::exchange (m_editPending, false)) projectEdited();
        };
        k.onValueChange = [this, j]
        {
            if (auto* spec = knobSpec (j))
            {
                // A copy runs: a set may renew the panel, and with it the
                // function it is running in (WAVE does, #67).
                const auto set = spec->set;
                set (m_knobs[(size_t) j].getValue());
                // A tab may keep the value to its rules (a ramp's start under
                // its end): the arc shows what was kept, as the readout does.
                // The set may have renewed the panel (WAVE names Measure's
                // signal, #67): the knob is read again from the panel now.
                if (auto* now = knobSpec (j))
                    m_knobs[(size_t) j].setValue (now->get(), juce::dontSendNotification);
                repaint (m_layout.dock);
            }
        };
    }
}

// The dock's Measure stands in for each TEST view's own.
void ScopeFrame::addMeasure()
{
    m_content.setViewMeasureButtonsShown (false);
    m_measureBtn.setClickingTogglesState (false);
    m_measureBtn.setMouseClickGrabsKeyboardFocus (false);   // a stray Enter mustn't start a signal
    m_measureBtn.onClick = [this] { m_content.setMeasureActive (! m_content.measureActive()); };
    addAndMakeVisible (m_measureBtn);
}

// The channel Post analyses, for every tab; the test signals follow it.
void ScopeFrame::addChannelChoice()
{
    m_channel.onChoose = [this] (int mode)
    {
        m_proc.setChannelMode (mode);
        m_content.writeCmdBlock();
        if (onProjectChanged) onProjectChanged();   // saved with the project: the host should know
    };
    addAndMakeVisible (m_channel);
}

// Before | After (#54): hear everything between the two Scopes bypassed or
// engaged, matched in loudness. Lit is the side you hear; neither lit, the comparison is off,
// and clicking the lit side turns it off. Match is saved with the project.
void ScopeFrame::addBeforeAfter()
{
    m_beforeBtn.setConnectedEdges (juce::Button::ConnectedOnRight);
    m_afterBtn.setConnectedEdges (juce::Button::ConnectedOnLeft);
    // They span everything between the two Scopes: one plugin or a whole chain (#177).
    m_beforeBtn.setTooltip ("Hear the audio before everything between the two Scopes, as it enters the first: "
                            "one plugin or a whole chain, bypassed. Click again to stop comparing.");
    m_afterBtn.setTooltip ("Hear the audio after everything between the two Scopes, as it reaches this one; "
                           "with Match on, turned down if it's the louder. Click again to stop comparing.");
    m_matchBtn.setTooltip ("Turn the louder of Before and After down to the other's loudness, so you compare the sound, not the level");
    m_beforeBtn.onClick = [this] { chooseSide (true); };
    m_afterBtn.onClick  = [this] { chooseSide (false); };
    m_matchBtn.onClick  = [this]
    {
        m_proc.setLoudnessMatchOn (! m_proc.isLoudnessMatchOn());
        syncBeforeAfter();
        repaint();   // the readout's brightness, the question line, the amber frame
        projectEdited();   // saved with the project
    };
    for (auto* b : { &m_beforeBtn, &m_afterBtn, &m_matchBtn })
    {
        b->setLookAndFeel (&m_controlsLaf);
        b->setMouseClickGrabsKeyboardFocus (false);   // a click leaves Space and Enter to the host
        addAndMakeVisible (*b);
    }
    takeMatch();   // before the first paint, so it never shows a stale side
    syncBeforeAfter();
}

void ScopeFrame::takeMatch()
{
    m_match  = readMatch();
    m_louder = text::nextLouder (m_louder, m_match);
}

// A setting only the tabs keep (#137): saved now, and the host told.
// A knob tells once, as its drag ends, not on every step of it.
void ScopeFrame::wireEdits()
{
    m_content.onEdited = [this]
    {
        if (m_knobDragging) { m_editPending = true; return; }
        projectEdited();
    };
}

void ScopeFrame::addAboutButton()
{
    m_infoBtn->onClick = [this]
    {
        // The palette as saved now: another process's Scope may have changed it.
        applyPalette (UserSettings::paletteName());
        m_about->open (m_infoBtn->hasKeyboardFocus (false));
    };
    m_about->onClosed = [this] (bool byKeyboard)
    {
        // Back where it came from: the About button for a keyboard user, else
        // nowhere in Scope, so the host keeps its keys and no ring shows.
        if (byKeyboard && m_infoBtn->isShowing())
            m_infoBtn->grabKeyboardFocus();
        else if (auto* fc = juce::Component::getCurrentlyFocusedComponent(); fc != nullptr && (fc == this || isParentOf (fc)))
            fc->giveAwayKeyboardFocus();
    };
    addAndMakeVisible (*m_infoBtn);
}

// The snapshot menu (#58) and the plugin's processing cost (#72).
void ScopeFrame::addSnapshotAndCpu()
{
    m_snapBtn.onClick = [this]
    {
        juce::Component::SafePointer<ScopeFrame> safe (this);
        SnapshotButton::buildMenu()
            .showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&m_snapBtn),
                            [safe] (int id) { if (safe != nullptr) safe->chooseSnapshot (id); });
    };
    addAndMakeVisible (m_snapBtn);
    m_cpu.resetButton().setLookAndFeel (&m_controlsLaf);
    addAndMakeVisible (m_cpu);
}

// About, hidden until its button opens it: what this build is, the palette
// and the user's defaults.
void ScopeFrame::addAbout()
{
    addAboutInfo();
    addAboutDefaults();
    addUpdateCheck();
    addChildComponent (*m_about);
    m_about->addComponentListener (this);
}

void ScopeFrame::addAboutInfo()
{
    // The version is the build's, from the CMake project version: the one
    // place it is defined. A build with no plugin wrapper (the tests) says so.
#ifdef JucePlugin_VersionString
    const juce::String version (JucePlugin_VersionString);
#else
    const juce::String version ("dev");
#endif
    m_about->setInfo ({ version,
                        juce::AudioProcessor::getWrapperTypeDescription (m_proc.wrapperType),
                        juce::SystemStats::getOperatingSystemName() });
    applyPalette (UserSettings::paletteName());   // and About shows it
    // A palette picked: saved, and every open window (this one too) told; or,
    // if it can't be saved, this window's alone.
    m_about->onPaletteChosen = [this] (const juce::String& name)
    {
        if (UserSettings::setPaletteName (name)) return true;
        applyPalette (name);
        return false;
    };
    UserSettings::addListener (this);
    for (int i = 0; i < 2; ++i) m_about->paletteButton (i).setLookAndFeel (&m_controlsLaf);
}

// The user's defaults (#59): this window's settings, as the project would
// keep them, for every new Scope.
void ScopeFrame::addAboutDefaults()
{
    m_about->onSaveDefaults = [this]
    {
        // A project the host loaded that this window hasn't shown yet would be
        // saved in its place: not now (the next tick shows it).
        if (m_content.hostStateChanged()) return false;
        m_content.pushState (getWidth(), getHeight());
        juce::MemoryBlock state;
        m_proc.getStateInformation (state);
        return UserSettings::saveDefaults (state);
    };
    m_about->onResetDefaults = [] { return UserSettings::resetDefaults(); };
    for (auto* b : { &m_about->saveDefaultsButton(), &m_about->resetDefaultsButton() })
        b->setLookAndFeel (&m_controlsLaf);
}

// Is a newer Scope out (#172)? The process's check starts with the first
// window, at most once a day for the machine; About offers the new version
// and the About button wears a dot. The setting is the machine's.
void ScopeFrame::addUpdateCheck()
{
    m_about->setUpdateCheckOn (UserSettings::updateCheckOn());
    m_about->onUpdateCheckChosen = [this] (bool on)
    {
        if (! UserSettings::setUpdateCheckOn (on)) { refreshUpdate(); return false; }   // back to what's saved
        if (on) m_updates->restart();
        m_updates->settingChanged();   // every open window, this one too
        return true;
    };
    for (int i = 0; i < 2; ++i) m_about->updateCheckButton (i).setLookAndFeel (&m_controlsLaf);
    m_updates->addListener (this);
    m_updates->start();
    refreshUpdate();
}

void ScopeFrame::refreshUpdate()
{
    m_about->setUpdateCheckOn (UserSettings::updateCheckOn());
    const auto newer = UserSettings::updateCheckOn() ? update::newerThan (m_updates->newestVersion(), m_about->info().version)
                                                     : juce::String();
    m_about->setNewVersion (newer);
    m_infoBtn->setDot (newer.isNotEmpty());
}

ScopeFrame::~ScopeFrame()
{
    m_chooser.reset();   // a Save dialog still open closes first, while everything it might repaint is here
    m_content.onEdited = nullptr;
    stopTimer();
    // Unseen, the monitor would go on changing what you hear with no amber
    // to say so: it stops with the window, as the test signals do (#54).
    m_proc.setBeforeAfterOn (false);
    for (auto* b : { &m_beforeBtn, &m_afterBtn, &m_matchBtn, &m_cpu.resetButton() }) b->setLookAndFeel (nullptr);
    for (auto& k : m_knobs) k.setLookAndFeel (nullptr);
    UserSettings::removeListener (this);
    m_updates->removeListener (this);
    for (int i = 0; i < 2; ++i) m_about->updateCheckButton (i).setLookAndFeel (nullptr);
    m_about->removeComponentListener (this);
    // The window's size goes with the tabs' state; PostTabs stops every test
    // signal, the null and the gates as it goes.
    m_content.pushState (getWidth(), getHeight());
    m_content.setLookAndFeel (nullptr);
    // No callback may reach the controls once they start going away.
    m_content.onTabChanged = m_content.onStimulusChanged = m_content.onHeadlineChanged = nullptr;
    m_content.onTestPanelChanged = nullptr;
}

void ScopeFrame::componentVisibilityChanged (juce::Component& c)
{
    if (&c != m_about.get()) return;
    // Under the scrim, the rest of Scope is out of the screen reader's way too.
    const bool shown = m_about->isVisible();
    for (auto* child : getChildren())
        if (child != m_about.get())
            child->setAccessible (! shown);
    if (onAboutShown) onAboutShown (shown);
}

void ScopeFrame::showAboutForTest (bool on)
{
    if (on) m_infoBtn->onClick();
    else    m_about->close();
}

//==============================================================================
// Snapshot (#58): the same for every tab; each gives its view and its table.
juce::Image ScopeFrame::snapshotImage()
{
    return snapshot::capture (m_content.activeView(), colour (tk::colour::surface::window));
}

pns::exporting::Table ScopeFrame::exportTable()
{
    const auto* src = m_content.activeExport();
    if (src == nullptr) return {};
    auto t = src->exportTable();
    t.tab = kTabLabels[juce::jlimit (0, TabCount - 1, m_content.activeTab())];
    return t;
}

bool ScopeFrame::savePng (const juce::File& f)
{
    const auto img = snapshotImage();
    if (! img.isValid()) return false;
    juce::MemoryOutputStream png;
    return juce::PNGImageFormat().writeImageToStream (img, png) && f.replaceWithData (png.getData(), png.getDataSize());
}

bool ScopeFrame::exportCsv (const juce::File& f)
{
    const auto t = exportTable();
    return ! t.empty() && f.replaceWithText (pns::exporting::toCsv (t), false, false, "\r\n");
}

bool ScopeFrame::copyImage()
{
    return imageToClipboard != nullptr && imageToClipboard (snapshotImage());
}

void ScopeFrame::chooseSnapshot (int itemId)
{
    auto tell = [this] (const juce::String& what)   // over the plugin's window, even one the host keeps on top
    {
        juce::NativeMessageBox::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Biltroy Scope", what, this);
    };
    if (itemId == snapshot::kCopyImage)
    {
        if (! copyImage()) tell ("The image couldn't be copied: the clipboard is busy or doesn't take images here.");
        return;
    }
    if (itemId != snapshot::kSavePng && itemId != snapshot::kExportCsv) return;

    const bool png = itemId == snapshot::kSavePng;
    const juce::String tab = kTabLabels[juce::jlimit (0, TabCount - 1, m_content.activeTab())];
    if (! png && exportTable().empty())
    {
        tell ("This tab has no numbers to export yet.");
        return;
    }
    const auto start = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                           .getChildFile (snapshot::fileName (tab, png ? ".png" : ".csv", juce::Time::getCurrentTime()));
    juce::Component::SafePointer<ScopeFrame> safe (this);
    m_chooser = std::make_unique<juce::FileChooser> (png ? "Save PNG" : "Export CSV", start, png ? "*.png" : "*.csv");
    m_chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                | juce::FileBrowserComponent::warnAboutOverwriting,
                            [safe, png] (const juce::FileChooser& fc)
                            {
                                if (safe == nullptr) return;
                                const auto f = fc.getResult();
                                if (f == juce::File()) return;
                                if (png ? safe->savePng (f) : safe->exportCsv (f)) return;
                                const auto why = ! png && safe->exportTable().empty()
                                                   ? juce::String ("The tab's numbers were cleared before they could be saved.")
                                                   : f.getFileName() + " couldn't be written: it may be open in another app, or the folder read-only.";
                                juce::NativeMessageBox::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Biltroy Scope",
                                                                             why, safe.getComponent());
                            });
}



//==============================================================================
void ScopeFrame::applyHostState()
{
    const auto size = m_content.applyHostState();
    // A load is a fresh session, as it is for the difference: the comparison
    // stops, or a project with Match off would play Before at its own level (#54).
    m_proc.setBeforeAfterOn (false);
    syncBeforeAfter();
    m_editPending = false;   // a drag's edit from before the load is gone with it
    syncChannelButtons();
    rebuildTestPanel();   // the EQ curve may have come back by level, with its own knobs
    // The window size only when the window opens: a preset load must not
    // resize an open window.
    if (! m_sizeApplied && size.has_value() && onSavedSize)
        onSavedSize (size->width, size->height);
    m_sizeApplied = true;
    updateChannelEnable();
    m_content.writeCmdBlock();
    repaint();
}

void ScopeFrame::applyPalette (const juce::String& name)
{
    const auto* p = UserSettings::find (name);
    if (p == nullptr) return;
    m_content.setPlotStyle (theme::plotStyle (*p));
    m_about->setPaletteName (name);
    m_content.repaint();
}

void ScopeFrame::timerCallback()
{
    takeMatch();   // first: this tick's frame and line read it (#179)
    if (m_content.hostStateChanged()) applyHostState();
    if (m_tick % 6 == 0) m_content.pushState (getWidth(), getHeight());   // a host save is at most 0.1 s behind
    if (m_tick % 12 == 0) updateSetupWarning();
    if (m_tick % 6 == 0) m_cpu.update (m_proc.isPreActive());   // ten times a second
    m_content.tick();
    updateChannelEnable();
    syncBeforeAfter();   // a project load may have changed Match
    // The frame follows what plays within a tick, whatever started or
    // stopped it (a view's own button, the transport, a project load).
    const auto frameNow = frameKind();
    if (frameNow != m_wasFrame)
    {
        m_wasFrame = frameNow;
        ++m_frameChanges;
        repaint();
    }
    // Measure's fill follows its tab's signal the same way.
    if (m_measureBtn.getToggleState() != m_content.measureActive())
        m_measureBtn.setToggleState (m_content.measureActive(), juce::dontSendNotification);
    m_measureBtn.setHeard (m_proc.isPreActive());
    m_content.nullView().setListenHeard (text::differenceHeard (monitor()));   // Solo's amber
    ++m_tick;
}

void ScopeFrame::updateSetupWarning()
{
    text::SetupFacts f;
    f.prepared            = m_proc.getSampleRate() > 0.0;
    f.versionClash        = f.prepared && m_proc.isVersionClash();   // probed only once prepared
    f.secondPre           = m_proc.isSecondPreActive();
    f.hostBlockTooLarge   = m_proc.isHostBlockTooLarge();
    f.pluginOutputInvalid = m_proc.pluginOutputInvalid();
    const auto warning = text::setupWarning (f);
    if (warning != m_setupWarning)
    {
        m_setupWarning = warning;
        repaint (0, 0, getWidth(), tk::size::plotTop);
    }
}

void ScopeFrame::syncChannelButtons()
{
    m_channel.setMode (m_proc.getChannelMode());
}

void ScopeFrame::updateChannelEnable()
{
    // Checked every tick too: EQ curve's curve mode changes inside its tab.
    m_channel.setApplies (m_content.channelChoiceApplies());
}

void ScopeFrame::onTabChanged()
{
    const int index = m_content.activeTab();
    for (int i = 0; i < TabCount; ++i)
        m_tabs[i]->setActive (i == index);
    // Leaving a tab with a test signal (a TEST tab, or Waveform's wave)
    // stops it, as the headline says: none comes back by itself when the tab
    // shows again.
    if (m_shownTab != index && PostTabs::hasTestSignal (m_shownTab))
        m_content.stopMeasure (m_shownTab);
    m_shownTab = index;
    rebuildTestPanel();
    // Nothing on the other LISTEN tabs starts or stops a test signal, so none plays there.
    if (! PostTabs::hasTestSignal (index) && m_content.toneActive())
        m_content.setToneActive (false);
    onStimulusChanged();
}

// The test-signal panel belongs to the TEST tabs alone, the same on each:
// the tab's own knobs, then Measure at the far right. Hidden rather than
// greyed: a dimmed control still asks to be touched.
void ScopeFrame::rebuildTestPanel()
{
    const int index = m_content.activeTab();
    const bool isTest = PostTabs::hasTestSignal (index);   // the TEST tabs, and Waveform's test wave
    m_panel = m_content.testPanel (index);
    jassert ((int) m_panel.knobs.size() <= kKnobSlots);
    for (int j = 0; j < kKnobSlots; ++j)
    {
        auto& k = m_knobs[(size_t) j];
        if (auto* spec = knobSpec (j))
        {
            k.setNormalisableRange (spec->range);
            k.setTitle (spec->label);
            k.setVisible (isTest);
        }
        else
            k.setVisible (false);
    }
    syncKnobs();
    m_measureBtn.setVisible (isTest);
    m_measureBtn.setSignal (m_panel.signal);
}

// A knob being turned keeps its range: only another set of knobs (or signal)
// rebuilds the dock.
void ScopeFrame::refreshTestPanel()
{
    const auto now = m_content.testPanel (m_content.activeTab());
    bool same = now.signal == m_panel.signal && now.knobs.size() == m_panel.knobs.size();
    for (size_t i = 0; same && i < now.knobs.size(); ++i)
        same = now.knobs[i].label == m_panel.knobs[i].label;
    if (same) { m_panel = now; syncKnobs(); }
    else      { rebuildTestPanel(); repaint(); }
}

bool ScopeFrame::replacingAudio() const   { return text::replacingAudio (monitor()); }
text::Frame ScopeFrame::frameKind() const { return text::frameFor (monitor()); }
bool ScopeFrame::beforeAfterHeard() const { return text::beforeAfterHeard (monitor()); }

text::Match ScopeFrame::readMatch() const
{
    float valid = 0.0f, inForce = 0.0f;
    m_proc.getMatchReadout (valid, inForce);
    return text::matchFrom (valid, inForce);
}

text::Monitor ScopeFrame::monitor() const
{
    text::Monitor m;
    m.stimulusActive = m_content.isStimulusActive();
    m.preActive      = m_proc.isPreActive();
    m.nullListening  = m_proc.isNullListening();
    m.nullActive     = m_proc.isNullActive();
    m.nonRealtime    = m_proc.isNonRealtime();
    m.bypassed       = hostBypassed && hostBypassed();
    m.beforeAfterOn  = m_proc.isBeforeAfterOn();
    m.hearingBefore  = m_proc.isHearingBefore();
    m.matchOn        = m_proc.isLoudnessMatchOn();
    m.match          = match();
    m.louder         = m_louder;
    return m;
}

void ScopeFrame::chooseSide (bool before)
{
    if (m_proc.isBeforeAfterOn() && m_proc.isHearingBefore() == before)
        m_proc.setBeforeAfterOn (false);
    else
    {
        m_proc.setHearBefore (before);
        m_proc.setBeforeAfterOn (true);
    }
    syncBeforeAfter();
    repaint();   // the question line and the frame, now
}

void ScopeFrame::syncBeforeAfter()
{
    const bool on = m_proc.isBeforeAfterOn(), before = m_proc.isHearingBefore();
    m_beforeBtn.setToggleState (on && before, juce::dontSendNotification);
    m_afterBtn.setToggleState (on && ! before, juce::dontSendNotification);
    m_matchBtn.setToggleState (m_proc.isLoudnessMatchOn(), juce::dontSendNotification);
    const auto m = match();
    const float db = m.validDb;
    // A drop measures again: the headline says why, the readout has no room.
    const auto text = m.valid ? (db > 0.0f ? "+" : "") + juce::String (db, 1) + " dB"
                              : juce::String::fromUTF8 ("measuring\xe2\x80\xa6");
    if (text != m_matchText)
    {
        m_matchText = text;
        repaint (m_layout.matchDb);
    }
    // The question line follows the match as it comes, moves and goes.
    const auto question = headlineText().question;
    if (question != m_shownQuestion)
    {
        m_shownQuestion = question;
        repaint (0, 0, getWidth(), tk::size::plotTop);
    }
}

const PostTabs::TestKnob* ScopeFrame::knobSpec (int slot) const
{
    // Knobs fill the slots from the right, so the last sits beside Measure.
    const int i = slot - (kKnobSlots - (int) m_panel.knobs.size());
    return (i >= 0 && i < (int) m_panel.knobs.size()) ? &m_panel.knobs[(size_t) i] : nullptr;
}

void ScopeFrame::syncKnobs()
{
    for (int j = 0; j < kKnobSlots; ++j)
        if (auto* spec = knobSpec (j))
            m_knobs[(size_t) j].setValue (spec->get(), juce::dontSendNotification);
}

void ScopeFrame::moveTabFocus (int from, int step)
{
    const int to = juce::jlimit (0, TabCount - 1, from + step);
    if (to != from) m_tabs[to]->grabKeyboardFocus();
}

void ScopeFrame::onStimulusChanged()
{
    m_measureBtn.setToggleState (m_content.measureActive(), juce::dontSendNotification);
    updateChannelEnable();
    repaint();   // the question line and the frame
}

//==============================================================================
ScopeFrame::HeadlineText ScopeFrame::headlineText() const
{
    text::HeadlineFacts f;
    f.setupWarning = m_setupWarning;
    f.monitor      = monitor();
    f.isTest       = m_content.activeTab() >= kFirstMeasTab;
    f.tabQuestion  = PostTabs::tabQuestion (m_content.activeTab());
    const auto& s  = m_content.summary();
    f.verdict      = { s.text, s.heroLabel, s.heroValue, s.heroUnit };
    f.delayNote    = m_content.delayNote();
    return text::headline (f);
}

void ScopeFrame::paint (juce::Graphics& g)
{
    g.fillAll (colour (tk::colour::surface::window));
    paintTitleBar (g);
    const auto headline = headlineText();
    paintHeadline (g, headline);
    paintToolbar (g, headline);
    paintDock (g);
}

// The monogram and "Scope", then the match beside its toggle (#54): how much
// louder After is, measured whether or not it is applied; dimmer while Match
// is off.
void ScopeFrame::paintTitleBar (juce::Graphics& g)
{
    brand::drawTitleBar (g, m_layout.titleBar, m_layout.logo, (float) tk::size::logoMark);
    g.setColour (colour (tk::colour::text::secondary).withMultipliedAlpha (m_proc.isLoudnessMatchOn() ? 1.0f : 0.5f));
    g.setFont (font (tk::font::control));
    g.drawText (m_matchText, m_layout.matchDb, juce::Justification::centredLeft, false);
}

void ScopeFrame::paintHeadline (juce::Graphics& g, const HeadlineText& t)
{
    const auto& L = m_layout;

    g.setFont (font (tk::font::question));
    const auto questionInk = t.warn    ? tk::colour::accent::warning
                           : t.compare ? tk::colour::accent::compare
                           : t.setup   ? tk::colour::text::primary
                                       : tk::colour::text::secondary;
    g.setColour (colour (questionInk));
    g.drawText (t.question, L.question, juce::Justification::centredLeft, true);

    g.setFont (font (tk::font::headline));
    g.setColour (colour (tk::colour::text::primary));   // a finding that warns says so in words, not amber
    g.drawFittedText (t.finding, L.finding, juce::Justification::centredLeft, 1, 0.8f);

    g.setFont (font (tk::font::subline));
    g.setColour (colour (tk::colour::text::secondary));
    g.drawText (t.subline, L.subline, juce::Justification::centredLeft, true);

    if (t.heroValue.isNotEmpty())
    {
        g.setFont (font (tk::font::heroLabel));
        g.setColour (colour (tk::colour::text::secondary));
        g.drawText (t.heroLabel, L.heroLabel, juce::Justification::centredRight, true);

        // The number and its unit, right-aligned together on one baseline.
        const auto fv = font (tk::font::hero);
        const auto fu = font (tk::font::heroUnit);
        const int  wu = t.heroUnit.isEmpty() ? 0 : textWidth (fu, t.heroUnit) + tk::size::gapSmall;
        auto value = L.heroValue;
        const auto unit = value.removeFromRight (wu);
        g.setFont (fu);
        g.drawText (t.heroUnit, unit.withTrimmedLeft (tk::size::gapSmall).withTrimmedBottom (10),
                    juce::Justification::bottomLeft, true);
        g.setFont (fv);
        g.setColour (colour (tk::colour::text::primary));
        g.drawFittedText (t.heroValue, value, juce::Justification::bottomRight, 1, 0.6f);
    }
}

void ScopeFrame::paintToolbar (juce::Graphics& g, const HeadlineText& t)
{
    g.setFont (font (tk::font::legend));
    g.setColour (colour (tk::colour::text::secondary));
    g.drawText (t.status, m_layout.status, juce::Justification::centredLeft, true);
}

void ScopeFrame::paintDock (juce::Graphics& g)
{
    const auto& L = m_layout;
    g.setColour (colour (tk::colour::surface::bar));
    g.fillRect (L.dock);
    g.setColour (colour (tk::colour::surface::hairline));
    g.fillRect (L.dock.withHeight (tk::size::hairline));
    g.fillRect (L.dockDividerX, L.tabs.getY() + 8, tk::size::hairline, L.tabs.getHeight() - 16);

    // Each knob's name and value, beside it.
    auto readout = [&] (const juce::Slider& s, juce::Rectangle<int> col, const juce::String& name, const juce::String& value)
    {
        if (! s.isVisible()) return;
        auto text = col.withTrimmedLeft (tk::size::knob + tk::size::gapSmall).withSizeKeepingCentre (
                        col.getWidth() - tk::size::knob - tk::size::gapSmall, 32);
        g.setFont (font (tk::font::knobLabel));
        g.setColour (colour (tk::colour::text::secondary));
        g.drawText (name, text.removeFromTop (14), juce::Justification::bottomLeft, true);
        g.setFont (font (tk::font::knobValue));
        g.setColour (colour (tk::colour::text::primary));
        g.drawText (value, text, juce::Justification::centredLeft, true);
    };
    for (int j = 0; j < kKnobSlots; ++j)
        if (auto* spec = knobSpec (j))
            readout (m_knobs[(size_t) j], L.knob[(size_t) j], spec->label, spec->text (spec->get()));
}

void ScopeFrame::paintOverChildren (juce::Graphics& g)
{
    // The amber frame: a test signal or the difference is replacing the audio.
    // The calmer Compare frame: before/after changes what you hear (#178).
    // Over About too: what you hear is still changed while it shows.
    switch (frameKind())
    {
        case text::Frame::warning:
            g.setColour (colour (tk::colour::accent::warning));
            g.drawRect (getLocalBounds(), tk::size::warningFrame);
            break;
        case text::Frame::compare:
            g.setColour (colour (tk::colour::accent::compare));
            g.drawRect (getLocalBounds(), tk::size::compareFrame);
            break;
        case text::Frame::none:
            break;
    }
}

void ScopeFrame::resized()
{
    // Each tab asks for its label's width at design size, in the bolder
    // (selected) weight so it fits either way; the layout shares the row out.
    frame::TabNeeds needs;
    needs.pad = 2 * FrameTab::kLabelPad;
    needs.air = FrameTab::kLabelBreath;
    for (int i = 0; i < TabCount; ++i)
        needs.text[(size_t) i] = m_tabs[i]->labelWidth();
    m_layout = frame::layoutFor (getWidth(), getHeight(), &needs);
    const auto& L = m_layout;

    m_content.setBounds (L.plot);
    for (int i = 0; i < TabCount; ++i)
    {
        m_tabs[i]->setBounds (L.tab[(size_t) i]);
        m_tabs[i]->setLabelPad (L.dockTight ? frame::kTightTabPad / 2 : FrameTab::kLabelPad);
    }

    // One label scale for the whole dock, so labels shrink alike.
    juce::Array<FrameTab*> tabs;
    for (int i = 0; i < TabCount; ++i)
        tabs.add (m_tabs[i]);
    const float scale = FrameTab::sharedLabelScale (tabs);
    for (int i = 0; i < TabCount; ++i)
        m_tabs[i]->setLabelScale (scale);

    auto knobIn = [] (juce::Rectangle<int> col)
    {
        return col.withWidth (tk::size::knob).withSizeKeepingCentre (tk::size::knob, tk::size::knob);
    };
    for (int j = 0; j < kKnobSlots; ++j)
        m_knobs[(size_t) j].setBounds (knobIn (L.knob[(size_t) j]));
    m_measureBtn.setBounds (L.measure);

    m_channel.setBounds (L.channels);
    m_beforeBtn.setBounds (L.before);
    m_afterBtn.setBounds (L.after);
    m_matchBtn.setBounds (L.match);

    m_infoBtn->setBounds (L.about);
    m_snapBtn.setBounds (L.snapshot);
    m_cpu.setBounds (L.cpu);
    m_about->setBounds (getLocalBounds());
}
} // namespace scope

// A setting only the tabs keep changed (#137): saved now and the host told,
// unless the host has just loaded a state this window hasn't taken yet (the
// next tick shows that state, and your change with it is gone). A push that
// finds nothing new still tells: a tick's own push may have saved the change
// during a drag.
void scope::ScopeFrame::projectEdited()
{
    m_content.pushState (getWidth(), getHeight());
    if (! m_content.hostStateChanged() && onProjectChanged) onProjectChanged();
}
