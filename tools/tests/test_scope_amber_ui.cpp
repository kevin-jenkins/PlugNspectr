// The amber warning: the frame round the window shows exactly while a test
// signal or the difference replaces your audio.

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

TEST_CASE ("Scope UI: a test signal puts the amber frame round the window and the question line (#93)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    r.p.postProcessor().setTestPreActive (true);   // a Pre is there to play it
    f.contentForTest().switchTab (PostTabIds::TabHarmonics);

    auto edge = [&e] { return e.createComponentSnapshot (e.getLocalBounds()).getPixelAt (1, e.getHeight() / 2).getARGB(); };
    CHECK (edge() != tk::colour::accent::warning);
    CHECK_FALSE (f.headlineText().warn);

    f.measureButtonForTest().triggerClick();
    pnst::pumpMessages (50);
    REQUIRE (f.contentForTest().isStimulusActive());
    CHECK (f.measureButtonForTest().getToggleState());
    CHECK (edge() == tk::colour::accent::warning);
    CHECK (f.headlineText().warn);
    CHECK (f.headlineText().question.contains ("Test signal playing"));
    CHECK (f.headlineText().question.contains ("your audio is replaced until you stop or leave this tab"));

    f.measureButtonForTest().triggerClick();
    pnst::pumpMessages (50);
    CHECK_FALSE (f.contentForTest().isStimulusActive());
    CHECK (edge() != tk::colour::accent::warning);
}

namespace
{
juce::uint32 edgeOf (juce::Component& e)
{
    return e.createComponentSnapshot (e.getLocalBounds()).getPixelAt (1, e.getHeight() / 2).getARGB();
}
} // namespace

TEST_CASE ("Scope UI: Null's Listen to difference shows the amber warning, and only while it's heard (#95)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& c = f.contentForTest();
    auto& post = r.p.postProcessor();

    f.tabForTest (PostTabIds::TabNull).onClick();
    c.setNullLagLockedForTest (true);
    f.tickForTest();
    CHECK_FALSE (f.replacingAudio());
    CHECK_FALSE (f.headlineText().warn);
    CHECK (edgeOf (e) != tk::colour::accent::warning);

    c.nullView().setListenForTest (true);
    f.tickForTest();
    REQUIRE (post.isNullListening());
    REQUIRE (post.isNullActive());
    CHECK (f.replacingAudio());
    CHECK (f.headlineText().warn);
    CHECK (f.headlineText().question.contains ("Listening to the difference"));
    CHECK (edgeOf (e) == tk::colour::accent::warning);

    // The host bypassing Scope: the difference isn't heard, so no warning.
    juce::AudioBuffer<float> b (2, 512);
    juce::MidiBuffer midi;
    b.clear();
    r.p.processBlockBypassed (b, midi);
    f.tickForTest();
    CHECK_FALSE (f.replacingAudio());
    CHECK (edgeOf (e) != tk::colour::accent::warning);
    r.p.processBlock (b, midi);
    f.tickForTest();
    CHECK (f.replacingAudio());

    // An offline bounce plays the track, not the difference.
    post.setNonRealtime (true);
    CHECK_FALSE (f.replacingAudio());
    post.setNonRealtime (false);

    // Gone within one frame of stopping.
    c.nullView().setListenForTest (false);
    f.tickForTest();
    CHECK_FALSE (post.isNullListening());
    CHECK_FALSE (f.replacingAudio());
    CHECK_FALSE (f.headlineText().warn);
    CHECK (edgeOf (e) != tk::colour::accent::warning);
}

TEST_CASE ("Scope UI: Null's Solo difference: its label and icon, amber while heard, off when the tab is left (#166)")
{
    namespace tk = biltroy::theme;
    using Icon = scope::SoloButton::Icon;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& c = f.contentForTest();
    auto& post = r.p.postProcessor();
    auto& solo = c.nullView().soloButtonForTest();
    auto fillOf = [&solo] { return solo.createComponentSnapshot (solo.getLocalBounds()).getPixelAt (solo.getWidth() / 2, 3).getARGB(); };

    f.tabForTest (PostTabIds::TabNull).onClick();
    c.setNullLagLockedForTest (true);
    f.tickForTest();
    CHECK ((solo.isVisible() && c.nullView().isVisible()));
    CHECK (solo.label() == "Solo difference");
    CHECK (solo.icon() == Icon::Headphones);
    CHECK (solo.getTooltip() == "Hear only what the plugin changes: Post minus Pre, matched in delay and level.");
    CHECK_FALSE (solo.isAmber());
    CHECK (fillOf() != tk::colour::accent::warning);
    CHECK (countShownButtons (e, "Listen to difference") == 0);

    c.nullView().setListenForTest (true);
    f.tickForTest();
    REQUIRE (post.isNullListening());
    CHECK (solo.label() == "Soloing difference");
    CHECK (solo.icon() == Icon::Stop);
    CHECK (solo.isAmber());
    CHECK (fillOf() == tk::colour::accent::warning);

    // Hovered while amber: the outline still shows it.
    {
        auto edgeWhen = [&solo] (bool over)
        {
            juce::Image img (juce::Image::ARGB, solo.getWidth(), solo.getHeight(), true);
            {
                juce::Graphics g (img);   // drawn once the context closes
                solo.paintButton (g, over, false);
            }
            return img.getPixelAt (solo.getWidth() / 2, 0).getARGB();   // the top edge: the ends are round
        };
        CHECK (edgeWhen (true) != edgeWhen (false));
    }

    // The host bypassing Scope: still on, but nothing is soloed, so neither
    // amber nor "Soloing".
    juce::AudioBuffer<float> b (2, 512);
    juce::MidiBuffer midi;
    b.clear();
    r.p.processBlockBypassed (b, midi);
    f.tickForTest();
    CHECK (solo.getToggleState());
    CHECK (solo.label() == "Solo difference");
    CHECK (solo.icon() == Icon::Headphones);
    CHECK_FALSE (solo.isAmber());
    CHECK (fillOf() != tk::colour::accent::warning);
    r.p.processBlock (b, midi);
    f.tickForTest();
    CHECK (solo.isAmber());
    CHECK (solo.label() == "Soloing difference");

    // An offline render plays the track, not the difference.
    post.setNonRealtime (true);
    f.tickForTest();
    CHECK (solo.label() == "Solo difference");
    CHECK_FALSE (solo.isAmber());
    post.setNonRealtime (false);
    f.tickForTest();
    CHECK (solo.isAmber());

    // Leaving the tab turns it off and puts the label back.
    f.tabForTest (PostTabIds::TabSpectrum).onClick();
    f.tickForTest();
    CHECK_FALSE (post.isNullListening());
    CHECK (solo.label() == "Solo difference");
    CHECK (solo.icon() == Icon::Headphones);
    CHECK_FALSE (solo.isAmber());
    f.tabForTest (PostTabIds::TabNull).onClick();
    f.tickForTest();
    CHECK (fillOf() != tk::colour::accent::warning);
}

TEST_CASE ("Scope UI: the tick finds the warning changed and repaints, whatever changed it (#95)")
{
    // A stop that goes round the views (the processor directly, Pre going
    // away) is caught by the frame's own tick: nothing else would repaint.
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    auto& post = r.p.postProcessor();

    f.tabForTest (PostTabIds::TabNull).onClick();
    f.contentForTest().setNullLagLockedForTest (true);
    f.contentForTest().nullView().setListenForTest (true);
    f.tickForTest();
    REQUIRE (f.replacingAudio());
    const int before = f.frameChangesForTest();
    f.contentForTest().setNullLagLockedForTest (false);   // the lag is lost: no view callback reaches the frame
    f.tickForTest();
    CHECK_FALSE (f.replacingAudio());
    CHECK (f.frameChangesForTest() == before + 1);
    f.tickForTest();
    CHECK (f.frameChangesForTest() == before + 1);   // only on a change

    // A test signal whose Pre goes away stops being heard: the tick sees it.
    post.setTestPreActive (true);
    f.tabForTest (PostTabIds::TabLinear).onClick();
    f.measureButtonForTest().onClick();
    f.tickForTest();
    REQUIRE (f.replacingAudio());
    CHECK (f.measureButtonForTest().isAmber());
    const int mid = f.frameChangesForTest();
    post.setTestPreActive (false);
    post.setTestPreAbsent (true);   // not the machine's: a real Pre may be running
    f.tickForTest();
    CHECK_FALSE (f.replacingAudio());
    CHECK (f.frameChangesForTest() == mid + 1);
    // Measure still reads Measuring (it was asked for) but isn't amber.
    CHECK (f.measureButtonForTest().getToggleState());
    CHECK_FALSE (f.measureButtonForTest().isAmber());
}

TEST_CASE ("Scope UI: the amber warning follows what plays, whatever stops it (#95)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    r.p.postProcessor().setTestPreActive (true);

    for (int i = PostTabIds::kFirstMeasTab; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        f.measureButtonForTest().onClick();
        f.tickForTest();
        CHECK (f.headlineText().warn);
        CHECK (f.measureButtonForTest().isAmber());
        CHECK (edgeOf (e) == tk::colour::accent::warning);
        // Stopped from outside the dock (the transport, a project load).
        f.contentForTest().disarmAllStimuli();
        f.tickForTest();
        CHECK_FALSE (f.headlineText().warn);
        CHECK_FALSE (f.measureButtonForTest().getToggleState());
        CHECK (edgeOf (e) != tk::colour::accent::warning);
    }
}

TEST_CASE ("Scope UI: a test signal with no Pre to play it isn't amber (#95)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    r.p.postProcessor().setTestPreAbsent (true);   // no Pre, even if one runs on this machine
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    f.measureButtonForTest().onClick();
    f.tickForTest();
    REQUIRE (f.contentForTest().isStimulusActive());   // asked for
    CHECK_FALSE (f.replacingAudio());                  // not heard: no Pre
    CHECK_FALSE (f.headlineText().warn);
    CHECK_FALSE (f.measureButtonForTest().isAmber());
    CHECK (edgeOf (e) != tk::colour::accent::warning);
}

TEST_CASE ("Scope UI: the warning stays over About while the audio is replaced (#95)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    r.p.postProcessor().setTestPreActive (true);
    f.tabForTest (PostTabIds::TabLinear).onClick();
    f.measureButtonForTest().onClick();
    f.tickForTest();
    f.showAboutForTest (true);
    pnst::pumpMessages (50);
    CHECK (edgeOf (e) == tk::colour::accent::warning);
    f.showAboutForTest (false);
}

TEST_CASE ("Scope UI: with nothing playing, no amber shows anywhere (#95)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    // Every tab, every pixel: nothing plays, so nothing Scope draws is amber.
    for (int i = 0; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        f.tickForTest();
        CHECK_FALSE (f.replacingAudio());
        CHECK_FALSE (f.headlineText().warn);
        const auto img = f.createComponentSnapshot (f.getLocalBounds());
        int amber = 0;
        for (int y = 0; y < img.getHeight(); ++y)
            for (int x = 0; x < img.getWidth(); ++x)
                if (img.getPixelAt (x, y).getARGB() == tk::colour::accent::warning) ++amber;
        CHECK (amber == 0);
    }
}

TEST_CASE ("Scope UI: a reopened window shows the warning exactly when audio is replaced (#95)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& post = r.p.postProcessor();
    post.setTestPreActive (true);
    {
        auto& e = r.open();
        auto& f = *e.frameForTest();
        f.tabForTest (PostTabIds::TabNull).onClick();
        f.contentForTest().setNullLagLockedForTest (true);
        f.contentForTest().nullView().setListenForTest (true);
        REQUIRE (post.isNullListening());
        f.tabForTest (PostTabIds::TabLinear).onClick();   // leaving Null stops listening, as the line says
        CHECK_FALSE (post.isNullListening());
        f.measureButtonForTest().onClick();
        f.tickForTest();
        REQUIRE (f.replacingAudio());

        // A host that hides the window without closing it: still warning when shown again.
        e.setVisible (false);
        e.setVisible (true);
        f.tickForTest();
        CHECK (f.replacingAudio());
        CHECK (edgeOf (e) == tk::colour::accent::warning);
    }
    // Closing the window stops every test signal and the difference (as 1.x
    // does: nothing may play with no window to stop it), so a reopened window
    // has nothing to warn about, and says so.
    r.close();
    CHECK_FALSE (post.isNullListening());
    auto& e = r.open();
    auto& f = *e.frameForTest();
    f.tickForTest();
    CHECK_FALSE (f.contentForTest().isStimulusActive());
    CHECK_FALSE (f.replacingAudio());
    CHECK_FALSE (f.headlineText().warn);
    CHECK (edgeOf (e) != tk::colour::accent::warning);
}
