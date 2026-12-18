/*
  ==============================================================================
    Biltroy Scope  -  Frame/FrameText.h

    What the frame's headline and setup warning say, and whether Scope is
    changing what you hear, as pure functions of what the processor and the
    tabs report. The frame gathers the facts and draws; the wording and its
    order of precedence live here, where they are tested without a window.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include <cmath>
#include "../Theme/ScopeTheme.h"
#include "../../../PlugNspectrPost/Source/PnsNames.h"
#include "../../../PlugNspectrPost/Source/SharedMemoryBlock.h"

namespace scope::text
{
// The loudness match as shown, to 0.1 dB, so the readout, the headline and
// the amber agree: under 0.05 dB is 0.0, never "-0.0".
inline float shownDb (float db)
{
    const float r = std::round (db * 10.0f) / 10.0f;
    return r == 0.0f ? 0.0f : r;
}

// The loudness match (#54) from one read, to 0.1 dB.
struct Match
{
    bool valid = false, inForce = false;        // a match now; one still applied
    float validDb = 0.0f, inForceDb = 0.0f;     // to 0.1 dB, 0 when there is none
    float inForceRawDb = 0.0f;                  // unrounded, for the hysteresis (#179)
    bool drop() const { return inForce && ! valid; }   // left behind: measuring again
};

// The processor's readout (NaN: none) as a Match.
inline Match matchFrom (float valid, float inForce)
{
    Match m;
    m.valid   = ! std::isnan (valid);
    m.inForce = ! std::isnan (inForce);
    m.validDb   = m.valid   ? shownDb (valid)   : 0.0f;
    m.inForceDb = m.inForce ? shownDb (inForce) : 0.0f;
    m.inForceRawDb = m.inForce ? inForce : 0.0f;
    return m;
}

// A setup problem the processor reports. `prepared`: the host has given a
// sample rate (before that, a version clash can't be told yet).
struct SetupFacts
{
    bool prepared = false, versionClash = false, secondPre = false;
    bool hostBlockTooLarge = false, pluginOutputInvalid = false;
};

// The setup problem to fix first, or empty. A version clash first: nothing
// else can work until it is fixed.
inline juce::String setupWarning (const SetupFacts& f)
{
    if (f.prepared && f.versionClash) return PnsNames::kVersionClash;
    if (f.secondPre)                  return PnsNames::kTwoPres;
    if (f.hostBlockTooLarge)
        return "The host buffer is over " + juce::String (pns::kMaxSamples)
             + " samples, so part of each block isn't analyzed. Use a smaller buffer.";
    if (f.pluginOutputInvalid)        return PnsNames::kPluginOutputInvalid;
    return {};
}

// Which side the match turns down, as the window shows it (#179). The
// short-term match wobbles by a tenth of a dB or so; were the window to follow
// its sign, After's frame and the line would flicker when the two sides are
// about as loud. So a side counts as the louder only once the unrounded match
// is kLouderOnDb or more, and stays it while the match is more than
// kLouderOffDb: a band of 0.2 dB, twice the wobble. kLouderOffDb is no lower
// than where shownDb() rounds to 0.0, so the line never says "turned down
// 0.0 dB". Between, the two are
// about as loud: "the same loudness". The engine still applies the match
// itself, a turn far below what anyone hears.
enum class Louder { neither, after, before };
inline constexpr float kLouderOnDb  = 0.25f;   // unrounded: shown as 0.2 or 0.3
inline constexpr float kLouderOffDb = 0.05f;   // unrounded: above it, shown as 0.1 or more
static_assert (kLouderOffDb >= 0.05f, "a held side is shown as at least 0.1 dB");
static_assert (kLouderOnDb - kLouderOffDb >= 0.199f, "a band of twice the 0.1 dB wobble");

// The next tick's louder side, from the last and the match in force
// (Post minus Pre: above 0, After is the louder).
inline Louder nextLouder (Louder was, const Match& m)
{
    if (! m.inForce) return Louder::neither;
    const float raw = m.inForceRawDb;
    if (raw >=  kLouderOnDb) return Louder::after;
    if (raw <= -kLouderOnDb) return Louder::before;
    if (was == Louder::after  && raw >  kLouderOffDb) return Louder::after;
    if (was == Louder::before && raw < -kLouderOffDb) return Louder::before;
    return Louder::neither;
}

// What may be changing what you hear, as the engine reports it.
struct Monitor
{
    bool stimulusActive = false;   // a test signal asked for
    bool preActive = false;        // a Pre is there to play it
    bool nullListening = false, nullActive = false;   // Null's difference asked for; the null running
    bool nonRealtime = false;      // an offline render
    bool bypassed = false;         // the host bypasses Scope
    bool beforeAfterOn = false, hearingBefore = false, matchOn = false;   // #54
    Match match;
    Louder louder = Louder::neither;   // nextLouder(), held by the window from tick to tick
};

// Before/after (#54) is changing what you hear, as the engine plays it: never
// offline, and the difference wins. Before always; After only when it is the
// louder (#179), by the match in force (a dropped one still turns it down
// while a new one is measured).
inline bool beforeAfterHeard (const Monitor& m)
{
    if (! m.beforeAfterOn || m.nonRealtime || (m.nullListening && m.nullActive))
        return false;
    if (m.hearingBefore) return true;
    if (! m.matchOn || ! m.match.inForce) return false;
    // A dropped match still turns After down while a new one is measured:
    // say so whatever the latch, or the line hides why (#179).
    return m.louder == Louder::after || (m.match.drop() && m.match.inForceDb > 0.0f);
}

// Null's difference is what you hear: asked for, on its tab, in real time,
// the host not bypassing Scope. Null's Solo button fills amber on it (#166).
inline bool differenceHeard (const Monitor& m)
{
    return m.nullListening && m.nullActive && ! m.nonRealtime && ! m.bypassed;
}

// What is heard, not only what was asked for: a test signal plays only while
// a Pre is there to play it, and the difference only while the null runs, in
// real time, with the host not bypassing Scope. These replace your audio:
// amber (#178). Before/after is a choice to listen, not a hazard: it has its
// own calmer frame (frameFor).
inline bool replacingAudio (const Monitor& m)
{
    const bool signal = m.stimulusActive && m.preActive;
    return signal || differenceHeard (m);
}

// Before/after is on and plays (#177): in real time, the difference not
// taking over, the host not bypassing Scope. The question line then says
// which side you hear, whether or not it differs from the plain output.
inline bool comparing (const Monitor& m)
{
    return m.beforeAfterOn && ! m.nonRealtime && ! (m.nullListening && m.nullActive) && ! m.bypassed;
}

// The window's frame (#178). Amber while a test signal or the difference
// replaces your audio. The calmer Compare while before/after changes what
// you hear (Before, or After turned down to match), so it can't be left on
// by accident. After at its own level is the plain output: no frame.
enum class Frame { none, compare, warning };
inline Frame frameFor (const Monitor& m)
{
    if (replacingAudio (m)) return Frame::warning;
    if (beforeAfterHeard (m) && ! m.bypassed) return Frame::compare;
    return Frame::none;
}

// The showing tab's verdict: a sentence (its clauses split by "  -  ") and
// the one number that answers its question, empty while there is none.
struct Verdict
{
    juce::String text, heroLabel, heroValue, heroUnit;
};

struct HeadlineFacts
{
    juce::String setupWarning;     // from setupWarning(), or empty
    Monitor monitor;
    bool isTest = false;           // a TEST tab is showing
    juce::String tabQuestion;      // the showing tab's question
    Verdict verdict;               // the showing tab's verdict and its number
    juce::String delayNote;        // the plugin's delay, once a Pre is found
};

// What the headline says. warn: a test signal or the difference replaces
// what you hear (amber). compare: before/after is on (#177). setup: a setup
// problem to fix.
struct Headline
{
    juce::String question, finding, subline, heroLabel, heroValue, heroUnit, status;
    bool warn = false, compare = false, setup = false;
};

inline const juce::String& bullet()
{
    static const juce::String b = juce::String::fromUTF8 ("\xe2\x97\x8f  ");
    return b;
}

// Before/after's own line (#177): that it compares, which side you hear,
// what that side is (it spans everything between the two Scopes, one plugin
// or a whole chain), and at what level.
inline juce::String beforeAfterLine (const Monitor& h)
{
    const auto& dot = theme::separatorDot();
    const auto& m = h.match;
    const auto head = bullet() + "Comparing" + dot;
    const juce::String again ("the level between the Scopes changed: measuring again");
    const juce::String unmatched ("at its own level, not matched");
    if (! h.hearingBefore)
    {
        const auto after = head + "Hearing after: through everything between the Scopes" + dot;
        if (! h.matchOn) return after + unmatched;
        if (beforeAfterHeard (h))
            return after + "turned down " + juce::String (m.inForceDb, 1) + " dB "
                 + (m.drop() ? "while " + again : juce::String ("to before's loudness"));
        if (! m.valid) return after + "at its own level until the loudness is measured";
        // Matched, not turned down: about as loud as before, or the quieter.
        return after + (h.louder == Louder::before ? juce::String ("at its own level, the quieter side")
                                                   : juce::String ("at the same loudness as before"));
    }
    const auto before = head + "Hearing before: ";
    if (! h.preActive)
        return before + "silent" + dot + "the first Scope isn't sending";
    const auto bypassed = before + "everything between the Scopes bypassed" + dot;
    if (! h.matchOn)
        return bypassed + unmatched;
    if (! m.valid)
        return before + "silent" + dot + (m.drop() ? again : juce::String ("until the loudness is measured"));
    const auto dB = juce::String (std::abs (m.validDb), 1) + " dB";
    return bypassed + (h.louder == Louder::before ? "turned down " + dB + " to after's loudness"
                                                  : juce::String ("at the same loudness as after"));
}

// The line while a test signal or the difference replaces what you hear.
inline juce::String replacingLine (const Monitor& h)
{
    return bullet() + (h.stimulusActive && h.preActive ? "Test signal playing" : "Listening to the difference")
         + theme::separatorDot() + "your audio is replaced until you stop or leave this tab";
}

// The question line, and whether it warns or asks for a fix.
inline void putQuestion (Headline& t, const HeadlineFacts& f)
{
    const auto& dot = theme::separatorDot();
    if (f.setupWarning.isNotEmpty())
    {
        // First: it explains why a signal asked for may not play. Not amber:
        // amber only ever means Scope is changing what you hear (the frame
        // still says so while it does).
        t.question = bullet() + "Check your setup" + dot + f.setupWarning;
        t.setup = true;
    }
    else if (replacingAudio (f.monitor))
    {
        t.question = replacingLine (f.monitor);
        t.warn = true;
    }
    else if (comparing (f.monitor))
    {
        t.question = beforeAfterLine (f.monitor);
        t.compare = true;
    }
    else
        t.question = juce::String (f.isTest ? "TEST" : "LISTEN") + dot + f.tabQuestion;
}

// The verdict's first clause is the finding; the rest supports it.
inline void putVerdict (Headline& t, const Verdict& s)
{
    const juce::String sep ("  -  ");
    t.finding   = s.text.upToFirstOccurrenceOf (sep, false, false);
    t.subline   = s.text.fromFirstOccurrenceOf (sep, false, false).replace (sep, theme::separatorDot());
    t.heroLabel = s.heroLabel.toUpperCase();
    t.heroValue = s.heroValue;
    t.heroUnit  = s.heroUnit;
}

inline Headline headline (const HeadlineFacts& f)
{
    Headline t;
    putQuestion (t, f);
    putVerdict (t, f.verdict);
    t.status = f.monitor.preActive ? f.delayNote : juce::String (PnsNames::kSearching);
    return t;
}
} // namespace scope::text
