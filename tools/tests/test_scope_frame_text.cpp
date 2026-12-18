// What Scope's frame says (kevin-jenkins/biltroy-bench-backlog#148): the setup
// warning and its order, the headline's question line, and whether Scope is
// changing what you hear, from the facts alone, with no window.

#include "doctest.h"
#include "Frame/FrameText.h"

#include <limits>

namespace
{
using namespace scope::text;

const float kNone = std::numeric_limits<float>::quiet_NaN();

// Every setup problem at once: each case clears the ones ranked above it.
SetupFacts everyProblem()
{
    SetupFacts f;
    f.prepared = f.versionClash = f.secondPre = f.hostBlockTooLarge = f.pluginOutputInvalid = true;
    return f;
}

Monitor beforeAfter (bool before, float valid, float inForce)
{
    Monitor m;
    m.preActive = m.beforeAfterOn = m.matchOn = true;
    m.hearingBefore = before;
    m.match = matchFrom (valid, inForce);
    m.louder = nextLouder (Louder::neither, m.match);   // as a window that has just ticked
    return m;
}

HeadlineFacts facts (const Monitor& m)
{
    HeadlineFacts f;
    f.monitor = m;
    f.tabQuestion = "How hard it compresses";
    return f;
}

juce::String question (const Monitor& m) { return headline (facts (m)).question; }
} // namespace

TEST_CASE ("Scope frame text: the setup problem to fix first")
{
    auto f = everyProblem();
    CHECK (setupWarning (f) == PnsNames::kVersionClash);
    f.versionClash = false;
    CHECK (setupWarning (f) == PnsNames::kTwoPres);
    f.secondPre = false;
    CHECK (setupWarning (f) == "The host buffer is over 32768 samples, so part of each block isn't analyzed. Use a smaller buffer.");
    f.hostBlockTooLarge = false;
    CHECK (setupWarning (f) == PnsNames::kPluginOutputInvalid);
    f.pluginOutputInvalid = false;
    CHECK (setupWarning (f).isEmpty());
}

TEST_CASE ("Scope frame text: a version clash isn't told before the host gives a sample rate")
{
    auto f = everyProblem();
    f.prepared = false;
    CHECK (setupWarning (f) == PnsNames::kTwoPres);
}

TEST_CASE ("Scope frame text: the match to 0.1 dB, never -0.0, and none from NaN")
{
    CHECK (shownDb (1.26f) == doctest::Approx (1.3f));
    CHECK (shownDb (-0.04f) == 0.0f);
    CHECK_FALSE (std::signbit (shownDb (-0.04f)));
    const auto m = matchFrom (kNone, -2.04f);
    CHECK_FALSE (m.valid);
    CHECK (m.inForce);
    CHECK (m.validDb == 0.0f);
    CHECK (m.inForceDb == doctest::Approx (-2.0f));
    CHECK (m.drop());
    CHECK_FALSE (matchFrom (1.0f, 1.0f).drop());
}

TEST_CASE ("Scope frame text: what changes what you hear")
{
    SUBCASE ("a test signal only with a Pre to play it")
    {
        Monitor m;
        m.stimulusActive = true;
        CHECK_FALSE (replacingAudio (m));
        m.preActive = true;
        CHECK (replacingAudio (m));
    }
    SUBCASE ("the difference only while the null runs, in real time, not bypassed")
    {
        Monitor m;
        m.nullListening = m.nullActive = true;
        CHECK (replacingAudio (m));
        m.nonRealtime = true;
        CHECK_FALSE (replacingAudio (m));
        m.nonRealtime = false;
        m.bypassed = true;
        CHECK_FALSE (replacingAudio (m));
        m.bypassed = false;
        m.nullActive = false;
        CHECK_FALSE (replacingAudio (m));
    }
    SUBCASE ("before always; after only when turned down by a match in force")
    {
        CHECK (beforeAfterHeard (beforeAfter (true, kNone, kNone)));
        CHECK (beforeAfterHeard (beforeAfter (false, 2.0f, 2.0f)));
        CHECK (beforeAfterHeard (beforeAfter (false, kNone, 2.0f)));   // dropped: still applied
        CHECK_FALSE (beforeAfterHeard (beforeAfter (false, -2.0f, -2.0f)));   // after the quieter: untouched
        CHECK_FALSE (beforeAfterHeard (beforeAfter (false, 0.04f, 0.04f)));   // 0.0 dB as shown
        auto off = beforeAfter (false, 2.0f, 2.0f);
        off.matchOn = false;
        CHECK_FALSE (beforeAfterHeard (off));
    }
    SUBCASE ("before/after: never offline, the difference wins, and a host bypass silences it")
    {
        auto m = beforeAfter (true, 1.0f, 1.0f);
        m.nonRealtime = true;
        CHECK_FALSE (beforeAfterHeard (m));
        m.nonRealtime = false;
        m.nullListening = m.nullActive = true;
        CHECK_FALSE (beforeAfterHeard (m));
        auto b = beforeAfter (true, 1.0f, 1.0f);
        b.bypassed = true;
        CHECK (beforeAfterHeard (b));
        CHECK_FALSE (replacingAudio (b));
    }
    SUBCASE ("the frame: amber for a test signal or the difference only; Compare while before/after changes what you hear (#178)")
    {
        CHECK (frameFor (beforeAfter (true, 1.0f, 1.0f)) == Frame::compare);       // Before
        CHECK (frameFor (beforeAfter (false, 2.0f, 2.0f)) == Frame::compare);      // After turned down
        CHECK (frameFor (beforeAfter (false, -2.0f, -2.0f)) == Frame::none);       // After the quieter: plain
        auto plain = beforeAfter (false, 2.0f, 2.0f);
        plain.matchOn = false;
        CHECK (frameFor (plain) == Frame::none);                                   // After, Match off: plain
        CHECK_FALSE (replacingAudio (beforeAfter (true, 1.0f, 1.0f)));             // never amber
        auto bypassed = beforeAfter (true, 1.0f, 1.0f);
        bypassed.bypassed = true;
        CHECK (frameFor (bypassed) == Frame::none);
        auto signal = beforeAfter (true, 1.0f, 1.0f);
        signal.stimulusActive = true;
        CHECK (frameFor (signal) == Frame::warning);                               // amber wins
        Monitor diff;
        diff.nullListening = diff.nullActive = true;
        CHECK (frameFor (diff) == Frame::warning);
        CHECK (frameFor (Monitor{}) == Frame::none);
    }
}

TEST_CASE ("Scope frame text: the question line")
{
    const auto& dot = scope::theme::separatorDot();
    SUBCASE ("a setup problem first, not amber")
    {
        auto f = facts (beforeAfter (true, 1.0f, 1.0f));
        f.setupWarning = PnsNames::kTwoPres;
        const auto t = headline (f);
        CHECK (t.question == bullet() + "Check your setup" + dot + PnsNames::kTwoPres);
        CHECK (t.setup);
        CHECK_FALSE (t.warn);
    }
    SUBCASE ("the tab's question, LISTEN or TEST")
    {
        auto f = facts ({});
        CHECK (headline (f).question == "LISTEN" + dot + "How hard it compresses");
        f.isTest = true;
        CHECK (headline (f).question == "TEST" + dot + "How hard it compresses");
        CHECK_FALSE (headline (f).warn);
    }
    SUBCASE ("a test signal or the difference replaces your audio, in amber")
    {
        Monitor m;
        m.stimulusActive = m.preActive = true;
        const auto t = headline (facts (m));
        CHECK (t.question == bullet() + "Test signal playing" + dot + "your audio is replaced until you stop or leave this tab");
        CHECK (t.warn);
        Monitor d;
        d.nullListening = d.nullActive = true;
        CHECK (question (d) == bullet() + "Listening to the difference" + dot + "your audio is replaced until you stop or leave this tab");
    }
    SUBCASE ("before/after says it compares, which side, what it spans, and at what level (#177)")
    {
        const auto head = bullet() + "Comparing" + dot;
        const auto before = head + "Hearing before: everything between the Scopes bypassed" + dot;
        const auto after  = head + "Hearing after: through everything between the Scopes" + dot;
        const juce::String again ("the level between the Scopes changed: measuring again");
        CHECK (question (beforeAfter (false, 2.04f, 2.04f)) == after + "turned down 2.0 dB to before's loudness");
        CHECK (question (beforeAfter (false, kNone, 2.0f)) == after + "turned down 2.0 dB while " + again);
        CHECK (question (beforeAfter (false, -2.0f, -2.0f)) == after + "at its own level, the quieter side");
        CHECK (question (beforeAfter (false, 0.04f, 0.04f)) == after + "at the same loudness as before");
        CHECK (question (beforeAfter (false, kNone, kNone)) == after + "at its own level until the loudness is measured");
        auto afterUnmatched = beforeAfter (false, 2.0f, 2.0f);
        afterUnmatched.matchOn = false;
        CHECK (question (afterUnmatched) == after + "at its own level, not matched");
        CHECK (question (beforeAfter (true, -1.5f, -1.5f)) == before + "turned down 1.5 dB to after's loudness");
        CHECK (question (beforeAfter (true, 1.5f, 1.5f)) == before + "at the same loudness as after");
        CHECK (question (beforeAfter (true, kNone, kNone)) == head + "Hearing before: silent" + dot + "until the loudness is measured");
        CHECK (question (beforeAfter (true, kNone, 1.0f)) == head + "Hearing before: silent" + dot + again);
        auto noPre = beforeAfter (true, 1.0f, 1.0f);
        noPre.preActive = false;
        CHECK (question (noPre) == head + "Hearing before: silent" + dot + "the first Scope isn't sending");
        auto unmatched = beforeAfter (true, 1.0f, 1.0f);
        unmatched.matchOn = false;
        CHECK (question (unmatched) == before + "at its own level, not matched");
        // Comparing, never the warning.
        for (const bool b : { true, false })
        {
            const auto t = headline (facts (beforeAfter (b, 1.0f, 1.0f)));
            CHECK (t.compare);
            CHECK_FALSE (t.warn);
        }
    }
    SUBCASE ("not comparing offline, under the difference, or with Scope bypassed: the tab's own line")
    {
        auto m = beforeAfter (true, 1.0f, 1.0f);
        m.nonRealtime = true;
        CHECK_FALSE (headline (facts (m)).compare);
        CHECK (question (m) == "LISTEN" + dot + "How hard it compresses");
        auto b = beforeAfter (true, 1.0f, 1.0f);
        b.bypassed = true;
        CHECK_FALSE (headline (facts (b)).compare);
        auto off = beforeAfter (true, 1.0f, 1.0f);
        off.beforeAfterOn = false;
        CHECK_FALSE (headline (facts (off)).compare);
    }
    SUBCASE ("a test signal outranks before/after in the line")
    {
        auto m = beforeAfter (true, 1.0f, 1.0f);
        m.stimulusActive = true;
        CHECK (question (m).contains ("Test signal playing"));
    }
}

TEST_CASE ("Scope frame text: the verdict splits into finding and subline, and the status waits for a Pre")
{
    auto f = facts ({});
    f.verdict = { "Compresses hard  -  4 dB of cut  -  fast attack", "Cut", "4.2", "dB" };
    f.delayNote = "Plugin delay 64 samples";
    auto t = headline (f);
    CHECK (t.finding == "Compresses hard");
    CHECK (t.subline == "4 dB of cut" + scope::theme::separatorDot() + "fast attack");
    CHECK (t.heroLabel == "CUT");
    CHECK (t.heroValue == "4.2");
    CHECK (t.heroUnit == "dB");
    CHECK (t.status == PnsNames::kSearching);
    f.monitor.preActive = true;
    CHECK (headline (f).status == "Plugin delay 64 samples");
}

TEST_CASE ("Scope frame text: a side is the louder from kLouderOnDb, until the match is back to kLouderOffDb (#179)")
{
    static_assert (kLouderOnDb - kLouderOffDb >= 0.2f, "a band of twice the 0.1 dB wobble");
    auto at = [] (float db) { return matchFrom (db, db); };
    SUBCASE ("the thresholds, both ways, on the unrounded match")
    {
        CHECK (nextLouder (Louder::neither, at (0.24f)) == Louder::neither);   // shown 0.2: not yet
        CHECK (nextLouder (Louder::neither, at (0.25f)) == Louder::after);
        CHECK (nextLouder (Louder::after,   at (0.06f)) == Louder::after);     // shown 0.1: held
        CHECK (nextLouder (Louder::after,   at (0.04f)) == Louder::neither);   // shown 0.0: level
        CHECK (nextLouder (Louder::neither, at (-0.25f)) == Louder::before);
        CHECK (nextLouder (Louder::before,  at (-0.06f)) == Louder::before);
        CHECK (nextLouder (Louder::before,  at (-0.04f)) == Louder::neither);
        CHECK (nextLouder (Louder::after,   at (-0.3f)) == Louder::before);    // straight over
        CHECK (nextLouder (Louder::after,   matchFrom (kNone, kNone)) == Louder::neither);  // no match
        CHECK (nextLouder (Louder::after,   matchFrom (kNone, 0.1f)) == Louder::after);     // a dropped one in force
    }
    SUBCASE ("held, the line never says turned down 0.0 dB")
    {
        for (float db = 0.3f; db > -0.01f; db -= 0.01f)
        {
            CAPTURE (db);
            auto m = beforeAfter (false, db, db);
            m.louder = nextLouder (Louder::after, m.match);
            CHECK (! question (m).contains ("turned down 0.0"));
        }
    }
    SUBCASE ("a match that wobbles keeps the frame and the line steady, on either side")
    {
        // Each a tick's unrounded match, as the short-term loudness moves it:
        // shown, the first crosses 0.0 and 0.2 both, and the last 0.1 and 0.3.
        const float aboutLevel[]  = { 0.04f, 0.16f, -0.12f, 0.2f, 0.0f, 0.24f, 0.03f, -0.1f };
        const float afterLouder[] = { 0.3f, 0.1f, 0.24f, 0.06f, 0.16f, 0.26f, 0.07f, 0.2f };
        struct Run { const float* dbs; bool before; Frame frame; const char* says; };
        const Run runs[] = {
            { aboutLevel,  false, Frame::none,    "at the same loudness as before" },
            { aboutLevel,  true,  Frame::compare, "at the same loudness as after" },
            { afterLouder, false, Frame::compare, "turned down" },
        };
        for (const auto& r : runs)
        {
            CAPTURE (r.before);
            auto m = beforeAfter (r.before, 1.0f, 1.0f);
            m.louder = Louder::neither;
            for (int i = 0; i < 8; ++i)
            {
                CAPTURE (i);
                m.match  = at (r.dbs[i]);
                m.louder = nextLouder (m.louder, m.match);
                CHECK (frameFor (m) == r.frame);
                CHECK (question (m).contains (r.says));
            }
        }
    }
    SUBCASE ("a dropped match near 0 dB still says After is turned down while it measures again")
    {
        auto m = beforeAfter (false, kNone, 0.1f);
        m.louder = Louder::neither;   // it never reached kLouderOnDb
        CHECK (frameFor (m) == Frame::compare);
        CHECK (question (m).contains ("turned down 0.1 dB while the level between the Scopes changed"));
    }
}
