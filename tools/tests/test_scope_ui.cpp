// Biltroy Scope's editor (backlog #77): each role renders what it should, and
// the view follows the role as it changes.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "PluginEditor.h"   // Post's
#include "BiltroyThemeTokens.h"

#include <cstring>
#include <memory>

using scope::Role;
using Setting = BiltroyScopeProcessor::RoleSetting;

namespace
{
struct Rig
{
    scope::RoleShared shared;
    BiltroyScopeProcessor p;
    std::unique_ptr<BiltroyScopeEditor> e;

    Rig()
    {
        std::memset ((void*) &shared, 0, sizeof (shared));
        p.attachRoleForTest (&shared);
        p.prepareToPlay (48000.0, 512);
    }
    BiltroyScopeEditor& open()
    {
        e.reset (dynamic_cast<BiltroyScopeEditor*> (p.createEditor()));
        REQUIRE (e != nullptr);
        return *e;
    }
};

// Paints the whole editor, as a host would, and checks it isn't blank.
bool rendersSomething (juce::Component& c)
{
    const auto img = c.createComponentSnapshot (c.getLocalBounds());
    juce::Colour first = img.getPixelAt (0, 0);
    for (int y = 0; y < img.getHeight(); y += 7)
        for (int x = 0; x < img.getWidth(); x += 7)
            if (img.getPixelAt (x, y) != first) return true;
    return false;
}
} // namespace

TEST_CASE ("Scope UI: the Post role shows Post's full interface, with the role switch")
{
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Post);
    REQUIRE (e.postEditorForTest() != nullptr);
    CHECK (e.postEditorForTest()->isVisible());
    CHECK (e.getWidth()  >= 960);
    CHECK (e.getHeight() >= 600 + BiltroyScopeEditor::kStripHeight);
    CHECK (e.postEditorForTest()->getHeight() == e.getHeight() - BiltroyScopeEditor::kStripHeight);
    CHECK (e.roleBoxForTest().isVisible());
    CHECK (e.roleBoxForTest().getSelectedId() == 3);
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: the Pre role shows the small 'Sending to Scope' panel")
{
    Rig r;
    r.p.setRoleSetting (Setting::Pre);
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Pre);
    CHECK (e.postEditorForTest() == nullptr);
    CHECK (e.getWidth()  == BiltroyScopeEditor::kPanelW);
    CHECK (e.getHeight() == BiltroyScopeEditor::kPanelH);
    CHECK (e.panelText().title.startsWith ("Sending to Scope"));
    CHECK (e.panelText().status.startsWith ("Waiting for a Scope after the plugin"));
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: a lone instance says what to do")
{
    Rig r;
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Unknown);
    CHECK (e.postEditorForTest() == nullptr);
    CHECK (e.panelText().title.startsWith ("Finding its place"));
    CHECK (e.panelText().status == "Only this Scope is running.");
    CHECK (rendersSomething (e));
}

TEST_CASE ("Scope UI: the view follows the role switch, both ways")
{
    Rig r;
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Unknown);

    e.roleBoxForTest().setSelectedId (3, juce::sendNotificationSync);   // Post
    CHECK (r.p.roleSetting() == Setting::Post);
    CHECK (e.shownRoleForTest() == Role::Post);
    CHECK (e.postEditorForTest() != nullptr);

    e.roleBoxForTest().setSelectedId (2, juce::sendNotificationSync);   // Pre
    CHECK (r.p.roleSetting() == Setting::Pre);
    CHECK (e.shownRoleForTest() == Role::Pre);
    CHECK (e.postEditorForTest() == nullptr);
    CHECK (e.getWidth() == BiltroyScopeEditor::kPanelW);

    // A setting changed elsewhere (a project load) shows on the next refresh.
    r.p.setRoleSetting (Setting::Post);
    e.refreshForTest();
    CHECK (e.shownRoleForTest() == Role::Post);
    CHECK (e.roleBoxForTest().getSelectedId() == 3);
}

TEST_CASE ("Scope UI: leaving the Post role stops listening to the difference")
{
    // Post's editor turns listening off when it goes away; leaving the Post
    // view must take it away, not just hide it.
    Rig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.postEditorForTest() != nullptr);
    r.p.setRoleSetting (Setting::Pre);
    e.refreshForTest();
    CHECK (e.postEditorForTest() == nullptr);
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

TEST_CASE ("Scope UI: Scope's own panel and role strip wear the Biltroy theme (#92)")
{
    namespace tk = biltroy::theme;
    {
        Rig r;
        r.p.setRoleSetting (Setting::Pre);
        auto& e = r.open();
        const auto img = e.createComponentSnapshot (e.getLocalBounds());
        CHECK (img.getPixelAt (2, 2).getARGB() == tk::colour::surface::window);
        // Inside the role switch, above its text: the control surface.
        const auto box = e.roleBoxForTest().getBounds();
        CHECK (img.getPixelAt (box.getCentreX(), box.getY() + 2).getARGB() == tk::colour::surface::control);
        // The title is drawn in the primary text colour: some pixel of it is exactly that.
        bool titleInk = false;
        for (int y = tk::size::panelPadding; y < tk::size::panelPadding + 34 && ! titleInk; ++y)
            for (int x = tk::size::panelPadding; x < e.getWidth() / 2 && ! titleInk; ++x)
                titleInk = img.getPixelAt (x, y).getARGB() == tk::colour::text::primary;
        CHECK (titleInk);
    }
    {
        Rig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        const auto img = e.createComponentSnapshot (e.getLocalBounds());
        CHECK (img.getPixelAt (2, e.getHeight() - 3).getARGB() == tk::colour::surface::bar);
    }
}
