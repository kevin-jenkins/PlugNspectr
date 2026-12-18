// Scope's window frame: it fits at every size, its labels shrink to fit, and
// its size survives save and reopen.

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

//==============================================================================
// The window frame (kevin-jenkins/biltroy-bench-backlog#93)
namespace
{
// Every control on show in the Post window, in the window's coordinates.
std::vector<juce::Component*> shownControls (BiltroyScopeEditor& e)
{
    std::vector<juce::Component*> out { &e.roleBoxForTest() };
    for (auto* c : e.frameForTest()->getChildren())
        if (c->isVisible()) out.push_back (c);
    return out;
}
} // namespace

TEST_CASE ("Scope UI: the frame fits at 960 x 600, 1280 x 800 and 2560 x 1600: nothing overlaps or clips (#93)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();

    for (auto [w, h] : { std::pair { 960, 600 }, std::pair { 1280, 800 }, std::pair { 2560, 1600 } })
    {
        CAPTURE (w); CAPTURE (h);
        e.setSize (w, h);
        CHECK (f.getBounds() == e.getLocalBounds());
        for (int tab = 0; tab < PostTabIds::TabCount; ++tab)
        {
            CAPTURE (tab);
            f.contentForTest().switchTab (tab);

            // Each tab lives in the plot area, and nothing of its own reaches out of it.
            CHECK (f.contentForTest().getBounds() == f.layoutForTest().plot);
            // ...and draws its own controls in the Scope look (#125).
            for (auto* v : f.contentForTest().getChildren())
            {
                CHECK (dynamic_cast<scope::ControlsLookAndFeel*> (&v->getLookAndFeel()) != nullptr);
                if (! v->isVisible()) continue;
                CHECK (f.contentForTest().getLocalBounds().contains (v->getBounds()));
                for (auto* c : v->getChildren())
                    if (c->isVisible())
                    {
                        CAPTURE (c->getName());
                        CHECK (v->getLocalBounds().contains (c->getBounds()));
                    }
            }

            const auto controls = shownControls (e);
            for (size_t i = 0; i < controls.size(); ++i)
            {
                CAPTURE (controls[i]->getName());
                CHECK (e.getLocalBounds().contains (controls[i]->getBounds()));
                for (size_t j = i + 1; j < controls.size(); ++j)
                    CHECK_FALSE (controls[i]->getBounds().intersects (controls[j]->getBounds()));
            }

            // Every tab's name fits its tab, selected (bold) or not.
            float minLabel = 1000.0f, maxLabel = 0.0f;
            for (int i = 0; i < PostTabIds::TabCount; ++i)
            {
                auto& ft = f.tabForTest (i);
                CAPTURE (ft.getName());
                CHECK (textWidth (ft.labelFont(), ft.getName()) <= ft.getWidth() - 2 * ft.labelPad());
                CHECK (ft.labelPad() >= 1);
                // ...at (all but) its design size from 1280 up: "Compression" is a
                // pixel or two wider than the 74 px design tab. Only a narrower
                // window shrinks it further, and never to the floor.
                // Every label's design size is the tab style's pixel height,
                // bold or not (fonts turn points into pixels by their own metrics).
                const auto design = scope::theme::font (tk::font::tab);
                if (w >= tk::size::windowW) CHECK (ft.labelFont().getHeight() >= 0.9f * design.getHeight());
                else                        CHECK (ft.labelFont().getHeight() >= scope::FrameTab::kMinLabelHeight + 1.0f);
                // Tabs are sized from their labels, so even the smallest window keeps
                // every label close to its design size, whatever the platform's metrics.
                CHECK (ft.labelFont().getHeight() >= 0.8f * design.getHeight());
                minLabel = juce::jmin (minLabel, ft.labelFont().getHeight());
                maxLabel = juce::jmax (maxLabel, ft.labelFont().getHeight());
            }
            // ...and they shrink alike: one scale for the whole dock.
            CHECK (maxLabel - minLabel <= 0.01f);

            // The question line is drawn unscaled: it must fit its row.
            const auto t = f.headlineText();
            CHECK (textWidth (scope::theme::font (tk::font::question), t.question) <= f.layoutForTest().question.getWidth());
            CHECK (rendersSomething (e));
        }
    }
}

TEST_CASE ("Scope UI: at the smallest window, with three knob columns, every tab label fits at 75 % or more (#93, #67)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    e.setSize (tk::size::windowMinW, tk::size::windowMinH);
    juce::Array<scope::FrameTab*> tabs;
    for (int i = 0; i < PostTabIds::TabCount; ++i) tabs.add (&f.tabForTest (i));
    const float s = scope::FrameTab::sharedLabelScale (tabs);
    CHECK (s >= 0.75f);
    for (auto* t : tabs)
    {
        CAPTURE (t->getName());
        CHECK (t->labelFitsAt (s));
        CHECK (t->getWidth() >= scope::FrameTab::kIconSize);   // the icon, whole
    }
}

TEST_CASE ("Scope UI: a dock too narrow for its labels shrinks every label by one scale (#93)")
{
    namespace tk = biltroy::theme;
    // Platform-independent: tabs far narrower than any window gives them, so
    // labels shrink on every platform, not only where fonts run wide.
    const char* names[] = { "Tone", "Dynamics", "Waveform", "Stereo", "Null",
                            "Harmonics", "EQ curve", "Compression", "Attack/Rel", "Distortion" };
    juce::OwnedArray<scope::FrameTab> owned;
    juce::Array<scope::FrameTab*> tabs;
    for (auto* n : names)
    {
        auto* t = owned.add (new scope::FrameTab (n, "M3 12h18"));
        t->setBounds (0, 0, 60, 30);
        tabs.add (t);
    }
    tabs[3]->setActive (true);
    const float s = scope::FrameTab::sharedLabelScale (tabs);
    CHECK (s < 1.0f);
    for (auto* t : tabs) t->setLabelScale (s);

    const float h = tabs[0]->labelFont().getHeight();
    CHECK (h < scope::theme::font (tk::font::tab).getHeight());
    for (auto* t : tabs)
    {
        CAPTURE (t->getName());
        CHECK (t->labelFont().getHeight() == doctest::Approx (h));
        CHECK (t->labelFitsAt (s));   // "Tone" fits easily, yet wears the shared size
    }
    // The longest label sets the scale: just a touch larger and it clips.
    CHECK_FALSE (tabs[7]->labelFitsAt (s * 1.05f));

    // A label's width is measured in the font it's drawn in, so the layout's
    // sums hold on every platform (on macOS the bold face's own size is not
    // the size labels are drawn at).
    for (auto* t : tabs)
    {
        t->setLabelScale (1.0f);
        t->setActive (true);
        CHECK (t->labelWidth() == textWidth (t->labelFont(), t->getName()));
        t->setActive (false);
    }
}

TEST_CASE ("Scope UI: painting leaves the title bar where the layout put it (#148)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    const auto bar = f.layoutForTest().titleBar;
    REQUIRE (bar.getHeight() == biltroy::theme::size::titleBar);
    for (int i = 0; i < 3; ++i)
        (void) f.createComponentSnapshot (f.getLocalBounds());
    CHECK (f.layoutForTest().titleBar == bar);
}

TEST_CASE ("Scope UI: the window size survives save and reopen (#93)")
{
    juce::MemoryBlock saved;
    {
        ScopeRig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        e.setSize (960, 600);   // CI runners are 1024 x 768: a size every display restores exactly
        r.close();   // closing the window hands its size to the project
        r.p.getStateInformation (saved);
    }
    ScopeRig r;
    r.p.setStateInformation (saved.getData(), (int) saved.getSize());
    auto& e = r.open();
    CHECK (e.shownRoleForTest() == Role::Post);
    CHECK (e.getWidth()  == 960);
    CHECK (e.getHeight() == 600);
    REQUIRE (e.frameForTest() != nullptr);
    CHECK (e.frameForTest()->getBounds() == e.getLocalBounds());

    // A project or preset load while the window is open keeps the window's size.
    e.setSize (1000, 640);
    r.p.setStateInformation (saved.getData(), (int) saved.getSize());
    e.frameForTest()->tickForTest();
    CHECK (e.getWidth()  == 1000);
    CHECK (e.getHeight() == 640);
}

TEST_CASE ("Scope UI: a Scope switched to Post at runtime opens at the project's window size (#93)")
{
    juce::MemoryBlock saved;
    {
        ScopeRig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        e.setSize (960, 600);
        r.close();
        r.p.setRoleSetting (Setting::Auto);
        r.p.getStateInformation (saved);
    }
    ScopeRig r;
    r.p.setStateInformation (saved.getData(), (int) saved.getSize());
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Unknown);
    e.roleBoxForTest().setSelectedId (3, juce::sendNotificationSync);   // Post
    REQUIRE (e.frameForTest() != nullptr);
    CHECK (e.getWidth()  == 960);
    CHECK (e.getHeight() == 600);
}

TEST_CASE ("Scope UI: nothing is clickable over About: the role switch hides while it shows (#93)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    CHECK (e.roleBoxForTest().isVisible());
    e.frameForTest()->showAboutForTest (true);
    pnst::pumpMessages (50);
    CHECK_FALSE (e.roleBoxForTest().isVisible());
    e.frameForTest()->showAboutForTest (false);
    CHECK (e.roleBoxForTest().isVisible());

    // Leaving Post with About open brings the switch back on the small panel.
    e.frameForTest()->showAboutForTest (true);
    pnst::pumpMessages (50);
    r.p.setRoleSetting (Setting::Pre);
    e.refreshForTest();
    CHECK (e.roleBoxForTest().isVisible());
}
