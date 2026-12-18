// The channel chip and menu: each channel reaches Post's analysis and the test
// signals, and survives save and reopen.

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

TEST_CASE ("Scope UI: each channel in the menu reaches Post's analysis and the test signals (#97)")
{
    using P = PlugNspectrPostProcessor;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& chip = f.channelChipForTest();
    CHECK (chip.text() == "Stereo");   // the default
    CHECK (r.p.postProcessor().getChannelMode() == P::ChanLR);

    const auto& cs = scope::channelChoices();
    const char* labels[] = { "Stereo", "Left", "Right", "Side" };
    const int   modes[]  = { P::ChanLR, P::ChanL, P::ChanR, P::ChanSide };
    for (int i = 0; i < 4; ++i)
    {
        CAPTURE (i);
        CHECK (juce::String (cs[(size_t) i].label) == labels[i]);
        CHECK (cs[(size_t) i].mode == modes[i]);
        CHECK (juce::String (cs[(size_t) i].description).isNotEmpty());
    }

    // Each choice, picked from the menu, reaches Post and shows on the chip;
    // the menu then checks it, and only it.
    for (int i : { 3, 1, 2, 0 })
    {
        CAPTURE (i);
        chip.choose (i + 1);
        CHECK (r.p.postProcessor().getChannelMode() == modes[i]);
        CHECK (chip.text() == labels[i]);
        auto menu = chip.buildMenu();
        int n = 0;
        for (juce::PopupMenu::MenuItemIterator it (menu); it.next();)
        {
            auto& item = it.getItem();
            CHECK (item.itemID == n + 1);
            CHECK (item.text.startsWith (juce::String (labels[n]) + ": "));
            CHECK (item.isTicked == (n == i));
            CHECK (item.customComponent != nullptr);
            ++n;
        }
        CHECK (n == 4);
    }

    // A dismissed menu changes nothing.
    chip.choose (2);
    chip.choose (0);
    CHECK (r.p.postProcessor().getChannelMode() == P::ChanL);
}

TEST_CASE ("Scope UI: the test signals follow the channel (#97)")
{
    using P = PlugNspectrPostProcessor;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    f.measureButtonForTest().onClick();
    f.channelChipForTest().choose (4);   // Side
    CHECK (r.p.postProcessor().getChannelMode() == P::ChanSide);
    CHECK (r.p.postProcessor().lastCommandForTest().stimRouting == pns::StimSide);
    f.channelChipForTest().choose (2);   // Left
    CHECK (r.p.postProcessor().lastCommandForTest().stimRouting == pns::StimLeft);
}

TEST_CASE ("Scope UI: where one channel makes no sense the chip reads Both channels and takes no input (#97)")
{
    using P = PlugNspectrPostProcessor;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    auto& chip = f.channelChipForTest();
    chip.choose (2);   // Left

    f.tabForTest (PostTabIds::TabStereo).onClick();
    CHECK_FALSE (chip.applies());
    CHECK_FALSE (chip.isEnabled());
    CHECK (chip.text() == "Both channels");
    chip.clicked();   // takes no input: no menu
    CHECK_FALSE (chip.isMenuOpen());
    CHECK (r.p.postProcessor().getChannelMode() == P::ChanL);   // the choice is kept, not reset

    // Back on a tab where it applies, the choice is still there.
    f.tabForTest (PostTabIds::TabSpectrum).onClick();
    CHECK (chip.applies());
    CHECK (chip.isEnabled());
    CHECK (chip.text() == "Left");

    // EQ curve: one curve, it applies; two curves, it doesn't, within a tick.
    f.tabForTest (PostTabIds::TabLinear).onClick();
    auto& lin = f.contentForTest().linearView();
    lin.setCurvesForTest (LinearView::CurvesOne);
    f.tickForTest();
    CHECK (chip.applies());
    lin.setCurvesForTest (LinearView::CurvesLR);
    f.tickForTest();
    CHECK_FALSE (chip.applies());
    CHECK (chip.text() == "Both channels");
}

TEST_CASE ("Scope UI: the channel chip is a menu button for keyboard and screen reader (#97)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& chip = e.frameForTest()->channelChipForTest();
    CHECK (chip.getWantsKeyboardFocus());
    CHECK_FALSE (chip.getMouseClickGrabsKeyboardFocus());
    // JUCE hands out handlers only to a window on screen; make the chip's own.
    auto handler = chip.createAccessibilityHandler();
    auto* h = handler.get();
    REQUIRE (h != nullptr);
    CHECK (h->getActions().contains (juce::AccessibilityActionType::showMenu));
    CHECK (h->getRole() == juce::AccessibilityRole::button);
    CHECK (h->getCurrentState().isExpandable());
    CHECK (h->getCurrentState().isCollapsed());
    CHECK (h->getTitle() == "Channel: Stereo");
    chip.choose (4);
    CHECK (h->getTitle() == "Channel: Side");
}

TEST_CASE ("Scope UI: the channel survives save and reopen, and reads Post's saved channel (#97)")
{
    using P = PlugNspectrPostProcessor;
    juce::MemoryBlock saved;
    {
        ScopeRig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        e.frameForTest()->channelChipForTest().choose (3);   // Right
        r.close();
        r.p.getStateInformation (saved);
    }
    {
        ScopeRig r;
        r.p.setStateInformation (saved.getData(), (int) saved.getSize());
        auto& e = r.open();
        CHECK (r.p.postProcessor().getChannelMode() == P::ChanR);
        CHECK (e.frameForTest()->channelChipForTest().text() == "Right");
    }
    // Post's own state with each channel: the attribute Post saves inside
    // Scope's state (a 1.x project can't open in Scope, which is a
    // different plugin, so this pins Post's parser, nothing more).
    for (int mode : { (int) P::ChanL, (int) P::ChanSide })
    {
        CAPTURE (mode);
        ScopeRig r;
        r.p.setRoleSetting (Setting::Post);
        juce::XmlElement x ("PlugNspectrPostState");
        x.setAttribute ("version", 1);
        x.setAttribute ("channelMode", mode);
        juce::MemoryBlock b;
        juce::AudioProcessor::copyXmlToBinary (x, b);
        r.p.postProcessor().setStateInformation (b.getData(), (int) b.getSize());
        auto& e = r.open();
        CHECK (r.p.postProcessor().getChannelMode() == mode);
        CHECK (e.frameForTest()->channelChipForTest().text() == scope::channelChoiceFor (mode).label);
    }
}

TEST_CASE ("Scope UI: the channel menu opens, starts on the current channel, and goes with the chip (#97)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& chip = e.frameForTest()->channelChipForTest();
    e.setVisible (true);
    e.addToDesktop (0);

    chip.choose (3);   // Right
    juce::PopupMenu::dismissAllActiveMenus();
    pnst::pumpMessages (50);
    // Visible desktop windows other than the editor: the menu, when it's up.
    auto visibleMenus = [&e]
    {
        int n = 0;
        auto& d = juce::Desktop::getInstance();
        for (int i = 0; i < d.getNumComponents(); ++i)
            if (auto* c = d.getComponent (i); c != nullptr && c != &e && c->isVisible())
                ++n;
        return n;
    };
    const int baseline = visibleMenus();
    CHECK (chip.keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));   // the keyboard opens it
    CHECK (chip.isMenuOpen());
    // Pressing again while it's open opens no second menu.
    chip.clicked();
    CHECK (chip.isMenuOpen());
    auto h = chip.createAccessibilityHandler();
    CHECK (h->getCurrentState().isExpanded());
    h.reset();   // it refers to the chip, which goes before the end

    // Each item says what it does, for a screen reader.
    auto m = chip.buildMenu();
    for (juce::PopupMenu::MenuItemIterator it (m); it.next();)
        CHECK (it.getItem().text.contains (": "));

    // The menu is up (a window of its own); taking the window away closes
    // it, taking the chip's look off it first, so nothing draws with a look
    // that's gone.
    REQUIRE (visibleMenus() > baseline);
    e.removeFromDesktop();
    r.close();
    // At once, not on the menu's own timer: by then it has drawn with a
    // look that's gone.
    CHECK (visibleMenus() == baseline);
    pnst::pumpMessages (100);
    CHECK_FALSE (juce::PopupMenu::dismissAllActiveMenus());
}

TEST_CASE ("Scope UI: a menu left open while the tab stops using one channel chooses nothing (#97)")
{
    using P = PlugNspectrPostProcessor;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    auto& chip = f.channelChipForTest();
    REQUIRE (chip.applies());
    const int before = r.p.postProcessor().getChannelMode();
    f.tabForTest (PostTabIds::TabStereo).onClick();
    f.tickForTest();
    REQUIRE_FALSE (chip.applies());
    chip.choose (2);   // the menu's answer arrives late
    CHECK (r.p.postProcessor().getChannelMode() == before);
    CHECK (chip.text() == "Both channels");
    (void) P::ChanL;
}

TEST_CASE ("Scope UI: choosing a channel tells the host the project changed (#97)")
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
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    r.p.addListener (&watch);
    e.frameForTest()->channelChipForTest().choose (2);
    CHECK (watch.changes == 1);
    r.p.removeListener (&watch);
}
