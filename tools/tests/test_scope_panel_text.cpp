// What Scope's small window says: for a Pre, whether it is linked and what it
// sends; for a Scope that hasn't found its place yet, or a third one, why. From
// the facts alone, no window.

#include "doctest.h"
#include "Plugin/PanelText.h"

namespace
{
using scope::PanelFacts;
using scope::Role;
using scope::panelText;

PanelFacts shown (Role r)
{
    PanelFacts f;
    f.shown = r;
    return f;
}
} // namespace

TEST_CASE ("Scope panel text: a Pre, linked or not, and one that idles beside another pair")
{
    auto f = shown (Role::Pre);
    f.hint = "Open the Scope after your plugin from your host: its window shows the results.";
    auto t = panelText (f);
    CHECK (t.bar == "BEFORE THE PLUGIN");
    CHECK (t.title == "No Scope after your plugin yet");
    CHECK_FALSE (t.linked);
    CHECK (t.status == f.hint);

    f.linked = true;
    t = panelText (f);
    CHECK (t.title == "Linked to the Scope after your plugin");
    CHECK (t.linked);

    f.preIdle = true;   // idle wins over linked: this pair passes audio through
    f.sending = true;
    t = panelText (f);
    CHECK (t.title == "Another Scope pair is running");
    CHECK (t.detail == "Only one pair per project: this one passes your audio through untouched.");
    CHECK_FALSE (t.linked);
    CHECK_FALSE (t.sending);   // an idle Pre sends nothing
    CHECK (t.sendingText == "Your audio");
}

TEST_CASE ("Scope panel text: a Pre moved by the order, or beside a Scope that also runs first, says so")
{
    auto f = shown (Role::Pre);
    f.moved = true;
    CHECK (panelText (f).status == "Moved to Pre: the host runs this Scope before the other one.");
    f.conflict = true;   // side by side wins: the move can't be trusted then
    CHECK (panelText (f).status.startsWith ("Both Scopes look first in the chain"));
    f.hint = "Open the Scope after your plugin from your host: its window shows the results.";
    CHECK (panelText (f).status == f.hint);   // what Show did, first
}

TEST_CASE ("Scope panel text: what a Pre sends, and its level")
{
    auto f = shown (Role::Pre);
    f.sending = true;
    f.levelDb = -12.34f;
    auto t = panelText (f);
    CHECK (t.sending);
    CHECK (t.sendingText == "Test signal");
    CHECK (t.levelValue == juce::String::fromUTF8 ("\xe2\x88\x92") + "12.3");
    f.levelDb = scope::panel::kNoLevelDb;   // at the floor: a dash
    CHECK (panelText (f).levelValue == juce::String::fromUTF8 ("\xe2\x80\x94"));
    f.levelDb = 3.0f;
    CHECK (panelText (f).levelValue == "3.0");
}

TEST_CASE ("Scope panel text: the order seen lately, up to kNoVotesMs, across the counter's wrap")
{
    using scope::panel::votedLately;
    using scope::panel::kNoVotesMs;
    CHECK_FALSE (votedLately (5000, 0));   // no vote yet
    CHECK (votedLately (5000, 5000));
    CHECK (votedLately (5000 + kNoVotesMs, 5000));
    CHECK_FALSE (votedLately (5001 + kNoVotesMs, 5000));
    CHECK (votedLately (100, 0xffffff00u));   // the counter wrapped 356 ms ago
}

TEST_CASE ("Scope panel text: a third Scope is not in use")
{
    const auto t = panelText (shown (Role::Idle));
    CHECK (t.bar == "NOT IN USE");
    CHECK (t.title == "Not in use");
    CHECK (t.status == "Remove it. Its role switch has no effect while the pair runs.");
}

TEST_CASE ("Scope panel text: finding its place, from alone to listening for the order")
{
    for (auto r : { Role::Unknown, Role::Post })
    {
        auto f = shown (r);
        auto t = panelText (f);
        CHECK (t.bar == "FINDING ITS PLACE");
        CHECK (t.status == "Only this Scope is running.");

        f.partnerAlive = true;
        f.conflict = true;
        f.votedLately = true;   // a conflict outranks the votes
        CHECK (panelText (f).detail.startsWith ("Both Scopes look first in the chain"));

        f.conflict = false;
        f.votedLately = false;
        CHECK (panelText (f).detail.startsWith ("Found the other Scope. Press play"));

        f.votedLately = true;
        t = panelText (f);
        CHECK (t.detail == "Found the other Scope, and the host is playing.");
        CHECK (t.status == "Listening for the order...");
    }
}
