// The Pre panel: whether it's linked, what it sends, the input level, and Show
// the main view.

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

TEST_CASE ("Scope UI: the Pre panel says whether it's linked, what it sends, and the input level (#99)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Pre);
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Pre);
    auto edge = [&e] { return e.createComponentSnapshot (e.getLocalBounds()).getPixelAt (1, e.getHeight() / 2).getARGB(); };

    // Not linked.
    e.setPreStatusForTest (false, false, 0.0f);
    auto t = e.panelText();
    CHECK (t.bar == "BEFORE THE PLUGIN");
    CHECK_FALSE (t.linked);
    CHECK (t.title == "No Scope after your plugin yet");
    CHECK (t.sendingText == "Your audio");
    CHECK (t.levelValue == juce::String::fromUTF8 ("\xe2\x80\x94"));   // silence: a dash
    CHECK (edge() != tk::colour::accent::warning);

    // Linked, your audio at -18 dBFS RMS.
    e.setPreStatusForTest (true, false, juce::Decibels::decibelsToGain (-18.4f));
    t = e.panelText();
    CHECK (t.linked);
    CHECK (t.title == "Linked to the Scope after your plugin");
    CHECK (t.levelValue == juce::String::fromUTF8 ("\xe2\x88\x92" "18.4"));
    CHECK_FALSE (t.sending);
    CHECK (edge() != tk::colour::accent::warning);

    // The level falls slowly, so a reading can be read; it rises at once.
    e.setPreStatusForTest (true, false, 0.0f);
    CHECK (e.panelText().levelValue == juce::String::fromUTF8 ("\xe2\x88\x92" "19.9"));
    e.setPreStatusForTest (true, false, juce::Decibels::decibelsToGain (-6.0f));
    CHECK (e.panelText().levelValue == juce::String::fromUTF8 ("\xe2\x88\x92" "6.0"));

    // Sending a test signal: says so, and the amber frame shows, as in the main view.
    e.setPreStatusForTest (true, true, 0.1f);
    t = e.panelText();
    CHECK (t.sending);
    CHECK (t.sendingText == "Test signal");
    CHECK (edge() == tk::colour::accent::warning);

    e.setPreStatusForTest (true, false, 0.1f);
    CHECK (edge() != tk::colour::accent::warning);
}

TEST_CASE ("Scope UI: Pre reports a test signal and the level of the audio coming in (#99)")
{
    PlugNspectrPreProcessor pre;
    pre.prepareToPlay (48000.0, 512);
    juce::AudioBuffer<float> b (2, 512);
    juce::MidiBuffer midi;
    auto fill = [&b] (float amp)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (ch, i, amp * std::sin (2.0f * juce::MathConstants<float>::pi * 1000.0f * (float) i / 48000.0f));
    };

    // The level is read over 50 ms windows: play a few blocks.
    auto play = [&] (float amp) { for (int i = 0; i < 6; ++i) { fill (amp); pre.processBlock (b, midi); } };

    pns::PNS_CmdBlock c {};
    pre.setTestCommand (c);
    play (0.5f);
    CHECK_FALSE (pre.isSendingTestSignal());
    CHECK (pre.takeInputLevel() == doctest::Approx (0.5f / std::sqrt (2.0f)).epsilon (0.02));
    CHECK (pre.takeInputLevel() == 0.0f);   // taken: reset

    // The level read is the audio coming in, before a test signal replaces it.
    c.measureActive = 1;
    pre.setTestCommand (c);
    play (0.1f);
    pre.takeInputLevel();   // a window that straddled the change
    play (0.1f);
    CHECK (pre.isSendingTestSignal());
    CHECK (pre.takeInputLevel() == doctest::Approx (0.1f / std::sqrt (2.0f)).epsilon (0.02));

    c.measureActive = 0;
    c.testToneActive = 1;
    pre.setTestCommand (c);
    pre.processBlock (b, midi);
    CHECK (pre.isSendingTestSignal());

    c.testToneActive = 0;
    pre.setTestCommand (c);
    pre.processBlock (b, midi);
    CHECK_FALSE (pre.isSendingTestSignal());

    // The sweep, ramp and step play with measureActive at 0: each counts, and
    // each replaces the audio (the output is no longer the input).
    for (uint32_t mode : { (uint32_t) pns::StimSweep, (uint32_t) pns::StimLevelRamp, (uint32_t) pns::StimLevelStep })
    {
        CAPTURE (mode);
        pns::PNS_CmdBlock d {};
        d.dynMeasureMode = mode;
        pre.setTestCommand (d);
        fill (0.5f);
        juce::AudioBuffer<float> in (b);
        pre.processBlock (b, midi);
        CHECK (pre.isSendingTestSignal());
        bool changed = false;
        for (int i = 0; i < b.getNumSamples() && ! changed; ++i)
            changed = b.getSample (0, i) != in.getSample (0, i);
        CHECK (changed);
    }

    // The reserved stepped sweep plays nothing: not sending.
    pns::PNS_CmdBlock d {};
    d.dynMeasureMode = pns::StimThdSweep;
    pre.setTestCommand (d);
    fill (0.5f);
    juce::AudioBuffer<float> in (b);
    pre.processBlock (b, midi);
    CHECK_FALSE (pre.isSendingTestSignal());
    CHECK (b.getSample (0, 100) == in.getSample (0, 100));
}

TEST_CASE ("Scope UI: Show the main view brings the Scope after the plugin forward, or says how (#99)")
{
    ScopeRig pre;
    pre.p.setRoleSetting (Setting::Pre);
    auto& e = pre.open();
    REQUIRE (e.shownRoleForTest() == Role::Pre);

    // No Scope after the plugin in this process: the panel says what to do.
    CHECK (pre.p.postPartner() == nullptr);
    e.showMainButtonForTest().onClick();
    CHECK (e.panelText().status.contains ("from your host"));

    // A Scope after the plugin, its window closed: still only the host can open it.
    ScopeRig post;
    post.p.setRoleSetting (Setting::Post);
    CHECK (pre.p.postPartner() == &post.p);
    CHECK_FALSE (pre.p.showPostWindow());

    // Its window open: brought forward, and the panel says so (a host may
    // still keep it hidden, which nothing here can see).
    post.open();
    CHECK (pre.p.showPostWindow());
    e.showMainButtonForTest().onClick();
    CHECK (e.panelText().status.contains ("Brought"));
}

TEST_CASE ("Scope UI: the Show hint stays long enough to read, linked or not (#99)")
{
    ScopeRig pre;
    pre.p.setRoleSetting (Setting::Pre);
    auto& e = pre.open();
    e.setPreStatusForTest (true, false, 0.0f);   // linked, Post's window not in this process
    e.showMainButtonForTest().onClick();
    const auto hint = e.panelText().status;
    CHECK (hint.contains ("from your host"));
    for (int i = 0; i < 15 * 5; ++i)   // five seconds of ticks
        e.setPreStatusForTest (true, false, 0.0f);
    CHECK (e.panelText().status == hint);
    for (int i = 0; i < 15 * 2; ++i)
        e.setPreStatusForTest (true, false, 0.0f);
    CHECK (e.panelText().status.isEmpty());
}

TEST_CASE ("Scope UI: Pre's level doesn't depend on the host's buffer size, and a runaway sample can't stick (#99)")
{
    auto levelAt = [] (int block)
    {
        PlugNspectrPreProcessor pre;
        pre.setRateAndBufferSizeDetails (48000.0, block);
        pre.prepareToPlay (48000.0, block);
        pns::PNS_CmdBlock c {};
        pre.setTestCommand (c);
        juce::AudioBuffer<float> b (2, block);
        juce::MidiBuffer midi;
        int t = 0;
        for (int n = 0; n < 48000 / 4; n += block)   // a quarter second of a full-scale 50 Hz sine
        {
            for (int i = 0; i < block; ++i, ++t)
                for (int ch = 0; ch < 2; ++ch)
                    b.setSample (ch, i, std::sin (2.0f * juce::MathConstants<float>::pi * 50.0f * (float) t / 48000.0f));
            pre.processBlock (b, midi);
        }
        return juce::Decibels::gainToDecibels (pre.takeInputLevel());
    };
    const float small = levelAt (32), large = levelAt (512);
    CHECK (small == doctest::Approx (-3.01f).epsilon (0.1));
    CHECK (std::abs (small - large) < 0.3f);

    PlugNspectrPreProcessor pre;
    pre.setRateAndBufferSizeDetails (48000.0, 512);
    pre.prepareToPlay (48000.0, 512);
    pns::PNS_CmdBlock c {};
    pre.setTestCommand (c);
    juce::AudioBuffer<float> b (2, 4096);
    juce::MidiBuffer midi;
    b.clear();
    b.setSample (0, 10, std::numeric_limits<float>::infinity());
    pre.processBlock (b, midi);
    const float l = pre.takeInputLevel();
    CHECK (std::isfinite (l));
    CHECK (l == PlugNspectrPreProcessor::kMaxInputLevel);
}

TEST_CASE ("Scope UI: a host bypassing the Pre Scope: your audio passes, nothing is sent, the level still reads (#99)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Pre);
    auto& e = r.open();
    REQUIRE (e.shownRoleForTest() == Role::Pre);
    auto& pre = r.p.preProcessor();
    pns::PNS_CmdBlock c {};
    c.measureActive = 1;
    pre.setTestCommand (c);
    juce::AudioBuffer<float> b (2, 512);
    juce::MidiBuffer midi;
    auto fill = [&b] { for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < 512; ++i) b.setSample (ch, i, 0.25f); };
    for (int i = 0; i < 6; ++i) { fill(); r.p.processBlock (b, midi); }
    REQUIRE (pre.isSendingTestSignal());
    pre.takeInputLevel();

    for (int i = 0; i < 6; ++i) { fill(); r.p.processBlockBypassed (b, midi); }
    CHECK_FALSE (pre.isSendingTestSignal());
    CHECK (b.getSample (0, 100) == 0.25f);   // passed through
    CHECK (pre.takeInputLevel() == doctest::Approx (0.25f).epsilon (0.01));

    // Stopped by the host: nothing is being sent.
    for (int i = 0; i < 6; ++i) { fill(); r.p.processBlock (b, midi); }
    REQUIRE (pre.isSendingTestSignal());
    r.p.releaseResources();
    CHECK_FALSE (pre.isSendingTestSignal());
}

TEST_CASE ("Scope UI: a reopened Pre window doesn't show a level from while it was closed (#99)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Pre);
    r.p.preProcessor().setRateAndBufferSizeDetails (48000.0, 512);
    pns::PNS_CmdBlock c {};
    r.p.preProcessor().setTestCommand (c);
    juce::AudioBuffer<float> b (2, 4096);
    juce::MidiBuffer midi;
    for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < 4096; ++i) b.setSample (ch, i, 0.9f);
    r.p.preProcessor().processBlock (b, midi);   // loud, with no window open
    auto& e = r.open();
    e.setPreStatusForTest (true, false, 0.0f);
    CHECK (e.panelText().levelValue == juce::String::fromUTF8 ("\xe2\x80\x94"));
}

TEST_CASE ("Scope UI: with two Scopes after a plugin in one process, Show picks the linked one (#99)")
{
    ScopeRig pre, other, linked;
    pre.p.setRoleSetting (Setting::Pre);
    other.p.setRoleSetting (Setting::Post);
    linked.p.setRoleSetting (Setting::Post);
    other.p.postProcessor().setTestPreAbsent (true);
    linked.p.postProcessor().setTestPreActive (true);
    CHECK (pre.p.postPartner() == &linked.p);
}
