// Biltroy Scope's editor (backlog #77): each role renders what it should, and
// the view follows the role as it changes.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "PluginEditor.h"   // Post's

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
