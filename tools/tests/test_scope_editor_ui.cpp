// Scope's editor: each role shows what it should, the view follows the role
// as it changes, and the panel and frame wear the Biltroy theme.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Frame/ScopeAbout.h"
#include "Frame/ScopeBrand.h"
#include "Frame/ScopeControls.h"
#include "Views/Plot.h"
#include "Views/ViewOptions.h"
#include "Theme/ScopeTheme.h"
#include "test_window.h"
#include "PnsNames.h"   // Post's names, Scope's build
#include "BiltroyThemeTokens.h"
#include "view_rig.h"

#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "waits.h"

using scope::Role;
using Setting = BiltroyScopeProcessor::RoleSetting;
using pnst::ScopeRig;
using pnst::rendersSomething;
using pnst::textWidth;
using pnst::countShownButtons;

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

TEST_CASE ("Scope UI: a lone instance says what to do")
{
    ScopeRig r;
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Unknown);
    CHECK (e.frameForTest() == nullptr);
    CHECK (e.panelText().title.startsWith ("Finding its place"));
    CHECK (e.panelText().status == "Only this Scope is running.");
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: the view follows the role switch, both ways")
{
    ScopeRig r;
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Unknown);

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
    // it without asking, and the choice is lost (#141).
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
    // does; the editor's timer can tick in between (#141).
    e.roleBoxForTest().setSelectedId (2, juce::sendNotificationAsync);   // Pre
    e.refreshForTest();
    pnst::pumpMessages (50);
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
    CHECK (juce::String (PnsNames::kProduct) == "Biltroy Scope");
    CHECK (juce::String (PnsNames::kSearching).contains ("Scope"));
    CHECK_FALSE (juce::String (PnsNames::kNeedsBoth).contains ("PlugNspectr"));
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
    a.prepareToPlay (48000.0, 512); b.prepareToPlay (48000.0, 512);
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

TEST_CASE ("Scope UI: Scope's own panel and frame wear the Biltroy theme (#92)")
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
