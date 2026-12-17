// Before/after in Scope's window (kevin-jenkins/biltroy-bench-backlog#54):
// Before | After and Match in the title bar, on every tab. Lit is the side
// you hear; neither lit, the comparison is off. The match's dB beside Match,
// "measuring..." until there is one. Amber whenever it changes what you hear.
// Match is saved with the project and marks it changed; the side isn't, and
// closing the window stops it.

#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "post_ui.h"

#include <cmath>
#include <memory>
#include <random>
#include <vector>

namespace
{
using P = PlugNspectrPostProcessor;
using E = PostUi;

std::unique_ptr<P> prepared()
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (pnst::kSR, pnst::kBlk);
    p->prepareToPlay (pnst::kSR, pnst::kBlk);
    p->setTestPreActive (true);
    return p;
}
juce::MemoryBlock stateOf (P& p) { juce::MemoryBlock mb; p.getStateInformation (mb); return mb; }

// A click as the user makes it.
void click (juce::Button& b) { if (b.onClick) b.onClick(); }

// Music-like noise through Pre, and through the plugin at `gain` to Post:
// `seconds` of it, long enough for the 3 s match.
void play (P& p, float gain, double seconds = 4.0)
{
    constexpr int blk = 512;
    std::mt19937 rng (7);
    std::uniform_real_distribution<float> d (-0.5f, 0.5f);
    const float a = std::exp (-juce::MathConstants<float>::twoPi * 1000.0f / (float) pnst::kSR);
    float y = 0.0f;
    const int blocks = (int) (seconds * pnst::kSR / blk);
    for (int k = 0; k < blocks; ++k)
    {
        juce::AudioBuffer<float> pre (2, blk), post (2, blk);
        for (int i = 0; i < blk; ++i)
        {
            y = a * y + (1.0f - a) * d (rng);
            for (int c = 0; c < 2; ++c) { pre.setSample (c, i, 2.0f * y); post.setSample (c, i, 2.0f * y * gain); }
        }
        p.injectProgramBlock (pre, post);
    }
}

bool lit (juce::Button& b) { return b.getToggleState(); }
} // namespace

TEST_CASE ("Before/after UI (#54): Before and After switch sides, and the lit side again stops comparing, on any tab")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    for (const int tab : { (int) E::TabSpectrum, (int) E::TabLinear })
    {
        CAPTURE (tab);
        e->selectTabForTest (tab);
        CHECK_FALSE (p->isBeforeAfterOn());
        CHECK_FALSE (lit (e->beforeButtonForTest()));
        CHECK_FALSE (lit (e->afterButtonForTest()));

        click (e->beforeButtonForTest());
        CHECK (p->isBeforeAfterOn());
        CHECK (p->isHearingBefore());
        CHECK (lit (e->beforeButtonForTest()));
        CHECK_FALSE (lit (e->afterButtonForTest()));
        CHECK (e->replacingAudio());   // Before replaces what you hear: amber
        CHECK (e->headlineText().warn);
        CHECK (e->headlineText().question.contains ("Hearing before: silent"));

        click (e->afterButtonForTest());
        CHECK (p->isBeforeAfterOn());
        CHECK_FALSE (p->isHearingBefore());
        CHECK (lit (e->afterButtonForTest()));
        CHECK_FALSE (lit (e->beforeButtonForTest()));
        CHECK_FALSE (e->replacingAudio());   // After, nothing to turn down yet: what you'd hear anyway

        click (e->afterButtonForTest());   // the lit side again: off
        CHECK_FALSE (p->isBeforeAfterOn());
        CHECK_FALSE (lit (e->afterButtonForTest()));
        CHECK_FALSE (lit (e->beforeButtonForTest()));
        CHECK_FALSE (e->replacingAudio());
    }
}

TEST_CASE ("Before/after UI (#54): until there is a match, the readout says measuring, and Before says it is silent")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    e->tickForTest();
    CHECK (e->matchTextForTest() == juce::String::fromUTF8 ("measuring\xe2\x80\xa6"));
    click (e->beforeButtonForTest());
    CHECK (e->headlineText().question.contains ("until the loudness is measured"));
    // Match off: Before plays at its own level, and says so.
    click (e->matchButtonForTest());
    CHECK (e->headlineText().question.contains ("at its own level, not matched"));
    CHECK (e->replacingAudio());
}

TEST_CASE ("Before/after UI (#54): the readout shows how much louder After is, and After turned down to match is amber")
{
    SUBCASE ("the plugin 6 dB quieter: Before is turned down to After")
    {
        auto p = prepared();
        auto e = openPostUi (*p);
        play (*p, 0.5f);
        e->tickForTest();
        CHECK (e->matchTextForTest() == "-6.0 dB");
        click (e->beforeButtonForTest());
        CHECK (e->headlineText().question.contains ("turned down 6.0 dB to after's loudness"));
        click (e->afterButtonForTest());
        CHECK_FALSE (e->replacingAudio());   // After is the quieter: untouched
    }
    SUBCASE ("the plugin 6 dB louder: After is turned down, and that changes what you hear")
    {
        auto p = prepared();
        auto e = openPostUi (*p);
        play (*p, 2.0f);
        e->tickForTest();
        CHECK (e->matchTextForTest() == "+6.0 dB");
        click (e->afterButtonForTest());
        CHECK (e->replacingAudio());
        CHECK (e->headlineText().question.contains ("Hearing after, turned down 6.0 dB"));
        click (e->beforeButtonForTest());
        CHECK (e->headlineText().question.contains ("at the same loudness as after"));
        // Match off: After is the plugin as it is, so no amber on After.
        click (e->matchButtonForTest());
        click (e->afterButtonForTest());
        CHECK_FALSE (e->replacingAudio());
        CHECK (e->matchTextForTest() == "+6.0 dB");   // still measured, shown dimmer
    }
}

TEST_CASE ("Before/after UI (#54): Match is saved with the project and marks it changed; the side is not, and closing stops it")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    int changed = 0;
    e->onProjectChanged = [&] { ++changed; };
    CHECK (lit (e->matchButtonForTest()));   // on by default

    click (e->beforeButtonForTest());
    CHECK (changed == 0);   // the side is for now, not the project
    click (e->matchButtonForTest());
    CHECK_FALSE (p->isLoudnessMatchOn());
    CHECK_FALSE (lit (e->matchButtonForTest()));
    CHECK (changed == 1);

    const auto saved = stateOf (*p);
    e.reset();
    CHECK_FALSE (p->isBeforeAfterOn());   // closed: you'd hear it with no amber to say so

    auto q = prepared();
    q->setStateInformation (saved.getData(), (int) saved.getSize());
    auto reopened = openPostUi (*q);
    CHECK_FALSE (q->isLoudnessMatchOn());
    CHECK_FALSE (lit (reopened->matchButtonForTest()));
    CHECK_FALSE (q->isBeforeAfterOn());
    CHECK_FALSE (lit (reopened->beforeButtonForTest()));

    // A project loaded into an open window shows its Match at the next tick.
    q->setLoudnessMatchOn (true);
    const auto on = stateOf (*q);
    click (reopened->matchButtonForTest());
    REQUIRE_FALSE (q->isLoudnessMatchOn());
    q->setStateInformation (on.getData(), (int) on.getSize());
    reopened->tickForTest();
    CHECK (lit (reopened->matchButtonForTest()));
}

TEST_CASE ("Before/after UI (#54): an offline render or the difference playing is not before/after's amber")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    click (e->beforeButtonForTest());
    REQUIRE (e->replacingAudio());
    p->setNonRealtime (true);   // a bounce: the engine plays the track
    CHECK_FALSE (e->beforeAfterHeard());
    CHECK_FALSE (e->replacingAudio());
    p->setNonRealtime (false);
    CHECK (e->replacingAudio());
}

TEST_CASE ("Before/after UI (#54): a project loaded into an open window stops the comparison, as it stops the difference")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    p->setLoudnessMatchOn (false);
    const auto unmatched = stateOf (*p);
    p->setLoudnessMatchOn (true);
    click (e->beforeButtonForTest());
    REQUIRE (p->isBeforeAfterOn());
    p->setStateInformation (unmatched.getData(), (int) unmatched.getSize());
    e->tickForTest();
    CHECK_FALSE (p->isBeforeAfterOn());   // not Before at its own level, unasked
    CHECK_FALSE (lit (e->beforeButtonForTest()));
    CHECK_FALSE (lit (e->matchButtonForTest()));
    CHECK_FALSE (e->replacingAudio());
}

TEST_CASE ("Before/after UI (#54): a click leaves the keyboard to the host, Tab still reaches the buttons")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    for (auto* b : { &e->beforeButtonForTest(), &e->afterButtonForTest(), &e->matchButtonForTest() })
    {
        CHECK_FALSE (b->getMouseClickGrabsKeyboardFocus());
        CHECK (b->getWantsKeyboardFocus());
    }
}

TEST_CASE ("Before/after UI (#54): with no Pre sending, Before says it is silent")
{
    auto p = prepared();
    p->setTestPreActive (false);
    auto e = openPostUi (*p);
    click (e->matchButtonForTest());   // even unmatched: there is nothing to play
    click (e->beforeButtonForTest());
    CHECK (e->replacingAudio());
    CHECK (e->headlineText().question.contains ("Hearing before: silent"));
}

TEST_CASE ("Before/after UI (#54): the question line follows the match as it arrives")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    click (e->beforeButtonForTest());
    e->tickForTest();
    CHECK (e->shownQuestionForTest().contains ("until the loudness is measured"));
    play (*p, 0.5f);
    e->tickForTest();
    CHECK (e->shownQuestionForTest().contains ("turned down 6.0 dB"));
}

TEST_CASE ("Before/after UI (#54): the difference playing, or the host bypassing Scope, is not before/after's amber")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    click (e->beforeButtonForTest());
    REQUIRE (e->replacingAudio());
    p->setNullActive (true);
    p->setNullListen (true);   // the difference wins in the engine
    CHECK_FALSE (e->beforeAfterHeard());
    p->setNullListen (false);
    p->setNullActive (false);
    REQUIRE (e->beforeAfterHeard());
    bool bypassed = true;
    e->hostBypassed = [&] { return bypassed; };
    CHECK_FALSE (e->replacingAudio());
    bypassed = false;
    CHECK (e->replacingAudio());
}

TEST_CASE ("Before/after UI (#54): near 0 dB the readout, the headline and the amber agree: no -0.0, no amber for a turn too small to show")
{
    CHECK (E::shownDbForTest (-0.04f) == 0.0f);
    CHECK_FALSE (std::signbit (E::shownDbForTest (-0.04f)));
    CHECK (E::shownDbForTest (0.04f) == 0.0f);
    CHECK (E::shownDbForTest (0.06f) == doctest::Approx (0.1f));
    CHECK (E::shownDbForTest (-6.04f) == doctest::Approx (-6.0f));
    // Through the window: the same programme both sides reads 0.0 dB, After untouched.
    auto p = prepared();
    auto e = openPostUi (*p);
    play (*p, 1.0f);
    e->tickForTest();
    CHECK (e->matchTextForTest() == "0.0 dB");
    click (e->afterButtonForTest());
    CHECK_FALSE (e->replacingAudio());
    click (e->beforeButtonForTest());
    CHECK (e->headlineText().question.contains ("at the same loudness as after"));
}

TEST_CASE ("Before/after UI (#54): a match the plugin leaves behind keeps After turned down, amber, while it measures again")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    play (*p, 2.0f);   // 6 dB louder: After turned down 6 dB
    click (e->afterButtonForTest());
    e->tickForTest();
    REQUIRE (e->replacingAudio());
    // The plugin's trim pulled 30 dB down: the match is dropped, the old one still applied.
    play (*p, 2.0f * 0.0316f, 1.0);
    float valid = 0.0f, inForce = 0.0f;
    p->getMatchReadout (valid, inForce);
    REQUIRE (std::isnan (valid));
    REQUIRE_FALSE (std::isnan (inForce));
    e->tickForTest();
    CHECK (e->replacingAudio());   // After is still turned down: amber stays
    CHECK (e->matchTextForTest() == juce::String::fromUTF8 ("measuring\xe2\x80\xa6"));
    CHECK (e->shownQuestionForTest().contains ("Hearing after, turned down 6.0 dB"));
    CHECK (e->shownQuestionForTest().contains ("your plugin's level changed: measuring again"));
    click (e->beforeButtonForTest());
    CHECK (e->headlineText().question.contains ("Hearing before: silent"));
    CHECK (e->headlineText().question.contains ("measuring again"));
}
