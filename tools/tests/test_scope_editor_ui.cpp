// Scope's editor: each role shows what it should, the view follows the role
// as it changes, and the panel and frame wear the Biltroy theme.

#include "doctest.h"
#include "Plugin/ScopeProcessor.h"
#include "Plugin/ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Theme/ScopeTheme.h"
#include "Post/Names.h"   // Post's names, Scope's build
#include "Post/ProjectChanged.h"
#include "BiltroyThemeTokens.h"
#include "view_rig.h"
#include "waits.h"

#include <cstring>
#include <memory>

using scope::Role;
using Setting = BiltroyScopeProcessor::RoleSetting;
using scopetest::ScopeRig;
using scopetest::rendersSomething;

TEST_CASE ("Scope UI: the Post role shows the window frame, with the role switch in its title bar")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Post);
    REQUIRE (e.frameForTest() != nullptr);
    CHECK (e.frameForTest()->isVisible());
    CHECK (e.getWidth()  >= 960);
    CHECK (e.getHeight() >= 600);
    CHECK (e.frameForTest()->getBounds() == e.getLocalBounds());
    CHECK (e.roleBoxForTest().isVisible());
    CHECK (e.roleBoxForTest().getSelectedId() == 3);
    CHECK (e.frameForTest()->layoutForTest().titleBar.contains (e.roleBoxForTest().getBounds()));
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: the Pre role shows the small Pre panel")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Pre);
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Pre);
    CHECK (e.frameForTest() == nullptr);
    CHECK (e.getWidth()  == BiltroyScopeEditor::kPanelW);
    CHECK (e.getHeight() == BiltroyScopeEditor::kPanelH);
    // Not linked, whatever else runs on this machine (the link is machine-wide).
    e.setPreStatusForTest (false, false, 0.0f);
    CHECK (e.panelText().bar == "BEFORE THE PLUGIN");
    CHECK (e.panelText().title == "No Scope after your plugin yet");
    CHECK (e.showMainButtonForTest().isVisible());
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: a lone instance shows the Pre panel, waiting for the Scope after the plugin")
{
    ScopeRig r;
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Pre);
    CHECK (e.frameForTest() == nullptr);
    CHECK (e.roleBoxForTest().getSelectedId() == 1);   // still Auto
    e.setPreStatusForTest (false, false, 0.0f);
    CHECK (e.panelText().bar == "BEFORE THE PLUGIN");
    CHECK (e.panelText().title == "No Scope after your plugin yet");
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: the view follows the role switch, both ways")
{
    ScopeRig r;
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Pre);   // alone: Pre for now

    e.roleBoxForTest().setSelectedId (3, juce::sendNotificationSync);   // Post
    CHECK (r.p.roleSetting() == Setting::Post);
    CHECK (e.shownRoleForTest() == Role::Post);
    CHECK (e.frameForTest() != nullptr);

    e.roleBoxForTest().setSelectedId (2, juce::sendNotificationSync);   // Pre
    CHECK (r.p.roleSetting() == Setting::Pre);
    CHECK (e.shownRoleForTest() == Role::Pre);
    CHECK (e.frameForTest() == nullptr);
    CHECK (e.getWidth() == BiltroyScopeEditor::kPanelW);

    // A setting changed elsewhere (a project load) shows on the next refresh.
    r.p.setRoleSetting (Setting::Post);
    e.refreshForTest();
    CHECK (e.shownRoleForTest() == Role::Post);
    CHECK (e.roleBoxForTest().getSelectedId() == 3);
}

TEST_CASE ("Scope UI: choosing a role tells the host the project changed")
{
    struct Watch : juce::AudioProcessorListener
    {
        int changes = 0;
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
        {
            if (d.nonParameterStateChanged) ++changes;
        }
    } watch;
    ScopeRig r;
    auto& e = r.open();
    r.p.addListener (&watch);
    // The role is saved with the project: a host that isn't told may close
    // it without asking, and the choice is lost.
    e.roleBoxForTest().setSelectedId (2, juce::sendNotificationSync);   // Pre
    CHECK (watch.changes == 1);
    e.roleBoxForTest().setSelectedId (1, juce::sendNotificationSync);   // Auto
    CHECK (watch.changes == 2);
    // A setting changed elsewhere (a project load) is not the user's edit.
    r.p.setRoleSetting (Setting::Post);
    e.refreshForTest();
    CHECK (watch.changes == 2);
    CHECK (e.roleBoxForTest().getSelectedId() == 3);
    r.p.removeListener (&watch);
}

TEST_CASE ("Scope UI: a role picked from the menu survives a refresh before its change arrives")
{
    struct Watch : juce::AudioProcessorListener
    {
        int changes = 0;
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
        {
            if (d.nonParameterStateChanged) ++changes;
        }
    } watch;
    ScopeRig r;
    auto& e = r.open();
    r.p.addListener (&watch);
    // The popup sets its pick with an asynchronous change, as a host's menu
    // does; the editor's timer can tick in between.
    e.roleBoxForTest().setSelectedId (2, juce::sendNotificationAsync);   // Pre
    e.refreshForTest();
    scopetest::pumpMessages (50);
    CHECK (r.p.roleSetting() == Setting::Pre);
    CHECK (e.roleBoxForTest().getSelectedId() == 2);
    CHECK (watch.changes == 1);
    r.p.removeListener (&watch);
}

TEST_CASE ("Scope UI: leaving the Post role stops listening to the difference")
{
    // The frame's tabs turn listening off when they go away; leaving the Post
    // view must take it away, not just hide it.
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    r.p.postProcessor().setNullActive (true);
    r.p.postProcessor().setNullListen (true);
    r.p.setRoleSetting (Setting::Pre);
    e.refreshForTest();
    CHECK (e.frameForTest() == nullptr);
    CHECK_FALSE (r.p.postProcessor().isNullListening());
    CHECK_FALSE (r.p.postProcessor().isNullActive());
}

TEST_CASE ("Scope UI: Post's interface names Biltroy Scope, not PlugNspectr")
{
    CHECK (juce::String (Names::kProduct) == "Biltroy Scope");
    CHECK (juce::String (Names::kSearching).contains ("Scope"));
    CHECK_FALSE (juce::String (Names::kNeedsBoth).contains ("PlugNspectr"));
}

TEST_CASE ("Scope UI: a partner but nothing to tell the order by says to press play")
{
    // Two instances, the host calling both with a stamp that never moves
    // (stopped, no host time): no votes, so the panel asks for play rather
    // than claiming the order can't be told.
    scope::RoleShared shared;
    std::memset ((void*) &shared, 0, sizeof (shared));
    BiltroyScopeProcessor a, b;
    a.attachRoleForTest (&shared); b.attachRoleForTest (&shared);
    a.prepareToPlay (scopetest::kSR, 512); b.prepareToPlay (scopetest::kSR, 512);
    juce::MidiBuffer midi;
    const auto now = juce::Time::getMillisecondCounter();
    for (int i = 0; i < 20; ++i)
        for (auto* p : { &a, &b })
        {
            p->setBlockClockForTest (now, 0);
            juce::AudioBuffer<float> buf (2, 512);
            buf.clear();
            p->processBlock (buf, midi);
        }
    std::unique_ptr<BiltroyScopeEditor> e (dynamic_cast<BiltroyScopeEditor*> (b.createEditor()));
    REQUIRE (e != nullptr);
    CHECK (e->panelText().detail.contains ("Press play"));
}

TEST_CASE ("Scope UI: a partner the host stops calling for a few seconds is still found")
{
    // Cubase stops calling a plugin whose input is silent: the Scope before
    // the plugin goes quiet while the one after it still runs.
    scope::RoleShared shared;
    std::memset ((void*) &shared, 0, sizeof (shared));
    BiltroyScopeProcessor a, b;
    a.attachRoleForTest (&shared); b.attachRoleForTest (&shared);
    a.prepareToPlay (scopetest::kSR, 512); b.prepareToPlay (scopetest::kSR, 512);
    juce::MidiBuffer midi;
    const auto now = juce::Time::getMillisecondCounter();
    auto run = [&] (BiltroyScopeProcessor& p, uint32_t t)
    {
        p.setBlockClockForTest (t, 0);
        juce::AudioBuffer<float> buf (2, 512);
        buf.clear();
        p.processBlock (buf, midi);
    };
    for (int i = 0; i < 20; ++i) { run (a, now); run (b, now); }
    for (uint32_t t = 0; t < 8000; t += 11) run (b, now + t);
    std::unique_ptr<BiltroyScopeEditor> e (dynamic_cast<BiltroyScopeEditor*> (b.createEditor()));
    REQUIRE (e != nullptr);
    CHECK (e->shownRoleForTest() == Role::Unknown);   // not a second Pre beside it
    CHECK (e->panelText().title.startsWith ("Finding its place"));
    CHECK (e->panelText().status != "Only this Scope is running.");
}

TEST_CASE ("Scope UI: Scope's own panel and frame wear the Biltroy theme")
{
    namespace tk = biltroy::theme;
    {
        ScopeRig r;
        r.p.setRoleSetting (Setting::Pre);
        auto& e = r.open();
        const auto img = e.createComponentSnapshot (e.getLocalBounds());
        CHECK (img.getPixelAt (2, 2).getARGB() == tk::colour::surface::bar);   // the title bar
        CHECK (img.getPixelAt (2, tk::size::titleBar + 4).getARGB() == tk::colour::surface::window);
        // Inside the role switch, above its text: the control surface.
        const auto box = e.roleBoxForTest().getBounds();
        CHECK (img.getPixelAt (box.getCentreX(), box.getY() + 2).getARGB() == tk::colour::surface::control);
        // The title is drawn in the primary text colour: some pixel of it is exactly that.
        bool titleInk = false;
        for (int y = tk::size::titleBar + tk::size::panelPadding; y < tk::size::titleBar + tk::size::panelPadding + 34 && ! titleInk; ++y)
            for (int x = tk::size::panelPadding; x < e.getWidth() / 2 && ! titleInk; ++x)
                titleInk = img.getPixelAt (x, y).getARGB() == tk::colour::text::primary;
        CHECK (titleInk);
    }
    {
        ScopeRig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        const auto img = e.createComponentSnapshot (e.getLocalBounds());
        CHECK (img.getPixelAt (2, e.getHeight() - 3).getARGB() == tk::colour::surface::bar);
    }
}

// JUCE's AU wrapper ignores a change to state no parameter carries: only a
// program change has it tell the host (Logic, GarageBand) the state changed.
// VST3 acts on the non-parameter flag alone, and gets nothing more.
TEST_CASE ("Scope: on AU a project change is also reported as a program change, and only on AU")
{
    using P = juce::AudioProcessor;
    for (const auto w : { P::wrapperType_VST3, P::wrapperType_AAX, P::wrapperType_Standalone, P::wrapperType_Undefined })
    {
        CAPTURE ((int) w);
        CHECK (scope::projectChanged (w).nonParameterStateChanged);
        CHECK_FALSE (scope::projectChanged (w).programChanged);
    }
    CHECK (scope::projectChanged (P::wrapperType_AudioUnit).nonParameterStateChanged);
    CHECK (scope::projectChanged (P::wrapperType_AudioUnit).programChanged);
}

// Loaded as an AU, choosing a role reaches the host as a program change.
TEST_CASE ("Scope UI: loaded as an AU, choosing a role tells the host with a program change")
{
    struct Watch : juce::AudioProcessorListener
    {
        int changes = 0, programs = 0;
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
        {
            if (d.nonParameterStateChanged) ++changes;
            if (d.programChanged) ++programs;
        }
    } watch;
    // As JUCE's createPluginFilterOfType makes the plugin for a wrapper.
    struct LoadedAs
    {
        juce::AudioProcessor::WrapperType was = juce::PluginHostType::jucePlugInClientCurrentWrapperType;
        explicit LoadedAs (juce::AudioProcessor::WrapperType w)
        {
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = w;
            juce::AudioProcessor::setTypeOfNextNewPlugin (w);
        }
        ~LoadedAs()
        {
            juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_Undefined);
            juce::PluginHostType::jucePlugInClientCurrentWrapperType = was;
        }
    };
    std::unique_ptr<ScopeRig> r;
    {
        const LoadedAs au (juce::AudioProcessor::wrapperType_AudioUnit);   // read as the processor is made
        r = std::make_unique<ScopeRig>();
    }
    REQUIRE (r->p.wrapperType == juce::AudioProcessor::wrapperType_AudioUnit);
    auto& e = r->open();
    r->p.addListener (&watch);
    e.roleBoxForTest().setSelectedId (2, juce::sendNotificationSync);   // Pre
    CHECK (watch.changes == 1);
    CHECK (watch.programs == 1);
    // The AU wrapper then makes the current program the host's preset, saved
    // with the project: it has a name, the one the preset menu shows.
    CHECK (r->p.getProgramName (r->p.getCurrentProgram()) == "Untitled");
    r->p.removeListener (&watch);
}
