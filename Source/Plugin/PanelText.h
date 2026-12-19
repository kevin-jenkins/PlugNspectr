/*
  ==============================================================================
    Biltroy Scope  -  PanelText.h

    What the small window says: for a Pre, whether it is linked and
    what it sends; for a Scope that hasn't found its place yet, or a third
    one, why. Pure functions of what the processor reports, tested without a
    window; the editor gathers the facts and draws the text.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "ScopeRole.h"

namespace scope
{
// What the small panel says, for the role on show.
// bar: the title bar's right-hand label. Pre only: linked, sending, level.
struct PanelText
{
    juce::String bar, title, detail, status;
    bool linked = false, sending = false;
    juce::String sendingText, levelValue;
};

struct PanelFacts
{
    Role shown = Role::Unknown;
    // Pre: another pair runs (this one idles), linked to a Post, sending a
    // test signal, the shown input level (dBFS), and what Show did.
    bool preIdle = false, linked = false, sending = false;
    // Auto moved it here from the role it arrived in: the host runs it first.
    bool moved = false;
    float levelDb = -100.0f;
    juce::String hint;
    // Not placed yet: a partner beats, both lean the same way, the order
    // was seen lately.
    bool partnerAlive = false, conflict = false, votedLately = false;
};

namespace panel
{
inline constexpr float kNoLevelDb = -90.0f;   // at or under it, the level shows as a dash
inline constexpr juce::uint32 kNoVotesMs = 2000;   // a partner, but no evidence of the order for this long

// Whether the order was seen lately: a vote (0: none yet) within kNoVotesMs
// of now, on the millisecond counter, which wraps.
inline bool votedLately (juce::uint32 nowMs, juce::uint32 lastVoteMs)
{
    return lastVoteMs != 0 && nowMs - lastVoteMs <= kNoVotesMs;
}

// The input level as shown: one decimal, a real minus sign; a dash for none.
inline juce::String levelText (float db)
{
    if (db <= kNoLevelDb) return juce::String::fromUTF8 ("\xe2\x80\x94");
    return juce::String (db, 1).replace ("-", juce::String::fromUTF8 ("\xe2\x88\x92"));
}

inline PanelText pre (const PanelFacts& f)
{
    PanelText t;
    t.bar = "BEFORE THE PLUGIN";
    if (f.preIdle)
    {
        t.title  = "Another Scope pair is running";
        t.detail = "Only one pair per project: this one passes your audio through untouched.";
    }
    else if (f.linked)
    {
        t.linked = true;
        t.title  = "Linked to the Scope after your plugin";
        t.detail = "Results show in that Scope's window. This one only taps the signal going in "
                   "and plays test signals when a TEST tab asks for them.";
    }
    else
    {
        t.title  = "No Scope after your plugin yet";
        t.detail = "Put a Biltroy Scope after the plugin you're testing, and play. "
                   "Its window shows the results.";
    }
    t.sending     = ! f.preIdle && f.sending;
    t.sendingText = t.sending ? "Test signal" : "Your audio";
    t.levelValue  = levelText (f.levelDb);
    t.status      = f.hint;
    if (t.status.isEmpty() && f.conflict)
        t.status = "Both Scopes look first in the chain: put both on one track around the plugin, or set the roles by hand.";
    else if (t.status.isEmpty() && f.moved)
        t.status = "Moved to Pre: the host runs this Scope before the other one.";
    return t;
}

inline PanelText idle()
{
    PanelText t;
    t.bar    = "NOT IN USE";
    t.title  = "Not in use";
    t.detail = "Another Biltroy Scope pair is already running: only one pair per project. This one passes audio through.";
    t.status = "Remove it. Its role switch has no effect while the pair runs.";
    return t;
}

inline PanelText finding (const PanelFacts& f)
{
    PanelText t;
    t.bar   = "FINDING ITS PLACE";
    t.title = "Finding its place in the chain...";
    if (! f.partnerAlive)
    {
        t.detail = "Put one Biltroy Scope before the plugin you're testing and one after it, and play.";
        t.status = "Only this Scope is running.";
    }
    else if (f.conflict)
    {
        t.detail = "Both Scopes look first in the chain: they seem to run side by side (different tracks?), not one after the other.";
        t.status = "Put both on the same track around the plugin, or set the roles by hand below.";
    }
    else if (! f.votedLately)
    {
        t.detail = "Found the other Scope. Press play: the order the host runs them in decides which is which.";
        t.status = "If this stays while playing, this host doesn't show the order: set the roles by hand below.";
    }
    else
    {
        t.detail = "Found the other Scope, and the host is playing.";
        t.status = "Listening for the order...";
    }
    return t;
}
} // namespace panel

inline PanelText panelText (const PanelFacts& f)
{
    switch (f.shown)
    {
        case Role::Pre:     return panel::pre (f);
        case Role::Idle:    return panel::idle();
        case Role::Post:
        case Role::Unknown: break;
    }
    return panel::finding (f);
}
} // namespace scope
