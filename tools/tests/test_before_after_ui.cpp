// Before/after in Scope's window: Before | After and Match in the title bar, on
// every tab. Lit is the side you hear; neither lit, the comparison is off. The
// match's dB beside Match, "measuring..." until there is one. The calm Compare
// frame whenever it changes what you hear, never the amber warning; the
// question line says what you hear in every state. Match is saved with the
// project and marks it changed; the side isn't, and closing the window stops
// it.

#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "post_ui.h"

#include <cmath>
#include <memory>
#include <random>
#include <vector>

namespace
{
using P = PostProcessor;
using E = PostUi;

// `match`: Match turned on, as most of these tests are about it; false
// leaves it as a new Scope starts.
std::unique_ptr<P> prepared (bool match = true)
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (scopetest::kSR, scopetest::kBlk);
    p->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    p->setTestPreActive (true);
    if (match) p->setLoudnessMatchOn (true);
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
    const float a = std::exp (-juce::MathConstants<float>::twoPi * 1000.0f / (float) scopetest::kSR);
    float y = 0.0f;
    const int blocks = (int) (seconds * scopetest::kSR / blk);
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

// Before/after changes what you hear: the Compare frame, never amber.
bool compareFrame (E& e) { return e.frameKind() == scope::text::Frame::compare; }
} // namespace

TEST_CASE ("Before/after UI: Before and After switch sides, and the lit side again stops comparing, on any tab")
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
        CHECK (compareFrame (*e));   // Before changes what you hear: the Compare frame
        CHECK_FALSE (e->replacingAudio());   // not the amber warning
        CHECK (e->headlineText().compare);
        CHECK_FALSE (e->headlineText().warn);
        CHECK (e->headlineText().question.contains ("Hearing before: silent"));

        click (e->afterButtonForTest());
        CHECK (p->isBeforeAfterOn());
        CHECK_FALSE (p->isHearingBefore());
        CHECK (lit (e->afterButtonForTest()));
        CHECK_FALSE (lit (e->beforeButtonForTest()));
        CHECK_FALSE (compareFrame (*e));   // After, nothing to turn down yet: what you'd hear anyway
        CHECK (e->frameKind() == scope::text::Frame::none);
        CHECK (e->headlineText().compare);   // still comparing: the line says so

        click (e->afterButtonForTest());   // the lit side again: off
        CHECK_FALSE (p->isBeforeAfterOn());
        CHECK_FALSE (lit (e->afterButtonForTest()));
        CHECK_FALSE (lit (e->beforeButtonForTest()));
        CHECK_FALSE (compareFrame (*e));
    }
}

TEST_CASE ("Before/after UI: until there is a match, the readout says measuring, and Before says it is silent")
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
    CHECK (compareFrame (*e));
}

TEST_CASE ("Before/after UI: the readout shows how much louder After is, and After turned down to match is framed")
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
        CHECK_FALSE (compareFrame (*e));   // After is the quieter: untouched
    }
    SUBCASE ("the plugin 6 dB louder: After is turned down, and that changes what you hear")
    {
        auto p = prepared();
        auto e = openPostUi (*p);
        play (*p, 2.0f);
        e->tickForTest();
        CHECK (e->matchTextForTest() == "+6.0 dB");
        click (e->afterButtonForTest());
        CHECK (compareFrame (*e));
        CHECK (e->headlineText().question.contains ("turned down 6.0 dB to before's loudness"));
        click (e->beforeButtonForTest());
        CHECK (e->headlineText().question.contains ("at the same loudness as after"));
        // Match off: After is the plain output, so no frame on After.
        click (e->matchButtonForTest());
        click (e->afterButtonForTest());
        CHECK_FALSE (compareFrame (*e));
        CHECK (e->matchTextForTest() == "+6.0 dB");   // still measured, shown dimmer
    }
}

TEST_CASE ("Before/after UI: Match is saved with the project and marks it changed; the side is not, and closing stops it")
{
    auto p = prepared (false);   // as a new Scope starts
    auto e = openPostUi (*p);
    int changed = 0;
    e->onProjectChanged = [&] { ++changed; };
    CHECK_FALSE (p->isLoudnessMatchOn());
    CHECK_FALSE (lit (e->matchButtonForTest()));   // off by default: the mix plays as it is

    click (e->beforeButtonForTest());
    CHECK (changed == 0);   // the side is for now, not the project
    click (e->matchButtonForTest());
    CHECK (p->isLoudnessMatchOn());
    CHECK (lit (e->matchButtonForTest()));
    CHECK (changed == 1);

    const auto saved = stateOf (*p);
    e.reset();
    CHECK_FALSE (p->isBeforeAfterOn());   // closed: you'd hear it with no frame to say so

    auto q = prepared (false);
    q->setStateInformation (saved.getData(), (int) saved.getSize());
    auto reopened = openPostUi (*q);
    CHECK (q->isLoudnessMatchOn());
    CHECK (lit (reopened->matchButtonForTest()));
    CHECK_FALSE (q->isBeforeAfterOn());
    CHECK_FALSE (lit (reopened->beforeButtonForTest()));

    // A project loaded into an open window shows its Match at the next tick.
    q->setLoudnessMatchOn (false);
    const auto off = stateOf (*q);
    click (reopened->matchButtonForTest());
    REQUIRE (q->isLoudnessMatchOn());
    q->setStateInformation (off.getData(), (int) off.getSize());
    reopened->tickForTest();
    CHECK_FALSE (lit (reopened->matchButtonForTest()));
}

TEST_CASE ("Before/after UI: an offline render or the difference playing is not before/after's frame")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    click (e->beforeButtonForTest());
    REQUIRE (compareFrame (*e));
    p->setNonRealtime (true);   // a bounce: the engine plays the track
    CHECK_FALSE (e->beforeAfterHeard());
    CHECK_FALSE (compareFrame (*e));
    p->setNonRealtime (false);
    CHECK (compareFrame (*e));
}

TEST_CASE ("Before/after UI: a project loaded into an open window stops the comparison, as it stops the difference")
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
    CHECK_FALSE (compareFrame (*e));
}

TEST_CASE ("Before/after UI: a click leaves the keyboard to the host, Tab still reaches the buttons")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    for (auto* b : { &e->beforeButtonForTest(), &e->afterButtonForTest(), &e->matchButtonForTest() })
    {
        CHECK_FALSE (b->getMouseClickGrabsKeyboardFocus());
        CHECK (b->getWantsKeyboardFocus());
    }
}

TEST_CASE ("Before/after UI: with no Pre sending, Before says it is silent")
{
    auto p = prepared();
    p->setTestPreActive (false);
    auto e = openPostUi (*p);
    click (e->matchButtonForTest());   // even unmatched: there is nothing to play
    click (e->beforeButtonForTest());
    CHECK (compareFrame (*e));
    CHECK (e->headlineText().question.contains ("Hearing before: silent"));
}

TEST_CASE ("Before/after UI: the question line follows the match as it arrives")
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

TEST_CASE ("Before/after UI: the difference playing, or the host bypassing Scope, is not before/after's frame")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    click (e->beforeButtonForTest());
    REQUIRE (compareFrame (*e));
    p->setNullActive (true);
    p->setNullListen (true);   // the difference wins in the engine
    CHECK_FALSE (e->beforeAfterHeard());
    p->setNullListen (false);
    p->setNullActive (false);
    REQUIRE (e->beforeAfterHeard());
    bool bypassed = true;
    e->hostBypassed = [&] { return bypassed; };
    CHECK_FALSE (compareFrame (*e));
    bypassed = false;
    CHECK (compareFrame (*e));
}

TEST_CASE ("Before/after UI: near 0 dB the readout, the headline and the frame agree: no -0.0, no frame for a turn too small to show")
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
    CHECK_FALSE (compareFrame (*e));
    click (e->beforeButtonForTest());
    CHECK (e->headlineText().question.contains ("at the same loudness as after"));
}

TEST_CASE ("Before/after UI: a match the plugin leaves behind keeps After turned down, framed, while it measures again")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    play (*p, 2.0f);   // 6 dB louder: After turned down 6 dB
    click (e->afterButtonForTest());
    e->tickForTest();
    REQUIRE (compareFrame (*e));
    // The plugin's trim pulled 30 dB down: the match is dropped, the old one still applied.
    play (*p, 2.0f * 0.0316f, 1.0);
    float valid = 0.0f, inForce = 0.0f;
    p->getMatchReadout (valid, inForce);
    REQUIRE (std::isnan (valid));
    REQUIRE_FALSE (std::isnan (inForce));
    e->tickForTest();
    CHECK (compareFrame (*e));   // After is still turned down: the frame stays
    CHECK (e->matchTextForTest() == juce::String::fromUTF8 ("measuring\xe2\x80\xa6"));
    CHECK (e->shownQuestionForTest().contains ("Hearing after: through everything between the Scopes"));
    CHECK (e->shownQuestionForTest().contains ("turned down 6.0 dB while the level between the Scopes changed: measuring again"));
    click (e->beforeButtonForTest());
    CHECK (e->headlineText().question.contains ("Hearing before: silent"));
    CHECK (e->headlineText().question.contains ("measuring again"));
}

TEST_CASE ("Before/after UI: the line says it compares everything between the Scopes and what you hear; only Before and After turned down are framed, never amber")
{
    namespace tk = biltroy::theme;
    using scope::text::Frame;
    const auto edge = [] (E& e) { return e.createComponentSnapshot (e.getLocalBounds()).getPixelAt (0, e.getHeight() / 2).getARGB(); };
    auto p = prepared();
    auto e = openPostUi (*p);
    play (*p, 2.0f);   // the plugin 6 dB louder
    e->tickForTest();
    REQUIRE (e->matchTextForTest() == "+6.0 dB");
    CHECK (edge (*e) != tk::colour::accent::compare);   // not comparing: no frame

    struct Case { bool before, match; const char* says; Frame frame; };
    const Case cases[] = {
        { true,  true,  "Hearing before: everything between the Scopes bypassed", Frame::compare },
        { false, true,  "Hearing after: through everything between the Scopes", Frame::compare },   // turned down 6 dB
        { true,  false, "Hearing before: everything between the Scopes bypassed", Frame::compare },
        { false, false, "Hearing after: through everything between the Scopes", Frame::none },      // the plain output
    };
    for (const auto& c : cases)
    {
        CAPTURE (c.before);
        CAPTURE (c.match);
        p->setLoudnessMatchOn (c.match);
        p->setHearBefore (c.before);
        p->setBeforeAfterOn (true);
        e->tickForTest();
        const auto t = e->headlineText();
        CHECK (t.question.startsWith (scope::text::bullet() + "Comparing"));
        CHECK (t.question.contains (c.says));
        CHECK (t.question.contains (c.match ? (c.before ? "at the same loudness as after" : "turned down 6.0 dB to before's loudness")
                                            : "at its own level, not matched"));
        CHECK (t.compare);
        CHECK_FALSE (t.warn);
        CHECK_FALSE (e->replacingAudio());
        CHECK (e->frameKind() == c.frame);
        const auto px = edge (*e);
        CHECK (px != tk::colour::accent::warning);
        if (c.frame == Frame::compare) CHECK (px == tk::colour::accent::compare);
        else                           CHECK (px != tk::colour::accent::compare);
    }

    // A test signal over before/after: amber, and its own line.
    p->setBeforeAfterOn (true);
    e->selectTabForTest (E::TabLinear);
    e->armMeasureForTest();
    e->tickForTest();
    REQUIRE (e->isStimulusActiveForTest());
    CHECK (e->frameKind() == Frame::warning);
    CHECK (e->headlineText().warn);
    CHECK (e->headlineText().question.contains ("Test signal playing"));
    CHECK (edge (*e) == tk::colour::accent::warning);

    // The tooltips say what the buttons span.
    CHECK (e->beforeButtonForTest().getTooltip().contains ("everything between the two Scopes"));
    CHECK (e->beforeButtonForTest().getTooltip().contains ("one plugin or a whole chain"));
    CHECK (e->afterButtonForTest().getTooltip().contains ("everything between the two Scopes"));
}

TEST_CASE ("Before/after UI: the tick repaints for the Compare frame when the match turns After down, and when it stops, with nothing clicked")
{
    using scope::text::Frame;
    auto p = prepared();
    auto e = openPostUi (*p);
    click (e->afterButtonForTest());   // After, Match on, nothing measured yet: the plain output
    e->tickForTest();
    REQUIRE (e->frameKind() == Frame::none);
    const int before = e->frameChangesForTest();
    play (*p, 2.0f);   // the match arrives: After is the louder, turned down
    e->tickForTest();
    REQUIRE (e->frameKind() == Frame::compare);
    CHECK (e->frameChangesForTest() == before + 1);   // the whole window, for the frame
    e->tickForTest();
    CHECK (e->frameChangesForTest() == before + 1);   // once
    p->setLoudnessMatchOn (false);   // a project's Match, off: After plain again
    e->tickForTest();
    CHECK (e->frameKind() == Frame::none);
    CHECK (e->frameChangesForTest() == before + 2);
}

TEST_CASE ("Before/after UI: a match that wobbles around 0 dB doesn't make After's frame or line flicker")
{
    using scope::text::Frame;
    auto p = prepared();
    auto e = openPostUi (*p);
    auto set = [&] (float db) { p->setMatchReadoutForTest (db, db); e->tickForTest(); };
    // Shown, it crosses 0.0 and 0.2 both: about as loud, all the way.
    const float wobble[] = { 0.04f, 0.16f, -0.12f, 0.2f, 0.0f, 0.24f, 0.03f, 0.16f, -0.1f, 0.12f };
    SUBCASE ("After")
    {
        click (e->afterButtonForTest());
        set (wobble[0]);
        const auto line = e->shownQuestionForTest();
        const int changes = e->frameChangesForTest();
        CHECK (line.contains ("at the same loudness as before"));
        for (const float db : wobble)
        {
            CAPTURE (db);
            set (db);
            CHECK (e->frameKind() == Frame::none);
            CHECK (e->shownQuestionForTest() == line);
        }
        CHECK (e->frameChangesForTest() == changes);   // not one repaint for a frame
        // A real turn down still shows, and holds through a wobble above 0.
        set (1.0f);
        CHECK (e->frameKind() == Frame::compare);
        const int held = e->frameChangesForTest();
        for (const float db : { 0.1f, 0.24f, 0.06f, 0.16f })
        {
            CAPTURE (db);
            set (db);
            CHECK (e->frameKind() == Frame::compare);
            CHECK (e->shownQuestionForTest().contains ("turned down"));
        }
        CHECK (e->frameChangesForTest() == held);
        set (0.0f);   // level again: no frame
        CHECK (e->frameKind() == Frame::none);
    }
    SUBCASE ("Before")
    {
        click (e->beforeButtonForTest());
        set (-wobble[0]);
        const auto line = e->shownQuestionForTest();
        CHECK (line.contains ("at the same loudness as after"));
        for (const float db : wobble)
        {
            CAPTURE (db);
            set (-db);
            CHECK (e->frameKind() == Frame::compare);   // Before always
            CHECK (e->shownQuestionForTest() == line);
        }
    }
    SUBCASE ("the window reads the match from its last tick, not between ticks")
    {
        click (e->afterButtonForTest());
        set (1.0f);
        p->setMatchReadoutForTest (0.0f, 0.0f);   // published, not yet ticked
        CHECK (e->frameKind() == Frame::compare);
        CHECK (e->shownQuestionForTest().contains ("turned down 1.0 dB"));
        CHECK (e->headlineText().question.contains ("turned down 1.0 dB"));   // what a paint now shows
    }
}
