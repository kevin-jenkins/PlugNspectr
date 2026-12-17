// Reference curves (kevin-jenkins/biltroy-bench-backlog#55), processor level:
// up to four named curves per TEST tab, kept by the processor and saved with
// the project; a state from before them loads with none, and no error.
#include "doctest.h"
#include "PluginProcessor.h"
#include "PnsReferences.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

using P = PlugNspectrPostProcessor;
namespace refs = pns::refs;

namespace
{
juce::MemoryBlock stateOf (P& p) { juce::MemoryBlock mb; p.getStateInformation (mb); return mb; }
void load (P& p, const juce::MemoryBlock& mb) { p.setStateInformation (mb.getData(), (int) mb.getSize()); }

refs::Curve curve (const juce::String& name, float base, size_t n = 8)
{
    refs::Curve c;
    c.name = name;
    c.settings.set ("fftSize", 4096);
    c.settings.set ("sampleRate", 48000.0);
    for (size_t i = 0; i < n; ++i)
    {
        c.series["a"].push_back (base + (float) i);
        c.series["b"].push_back (-base * (float) i);
    }
    return c;
}

const refs::Tab kTabs[] { refs::Tab::Eq, refs::Tab::Compression, refs::Tab::AttackRelease,
                          refs::Tab::Distortion, refs::Tab::Harmonics };
} // namespace

TEST_CASE ("References (#55): four named slots per tab, a fifth refused")
{
    refs::Store s;
    for (int i = 0; i < refs::Store::kMaxSlots; ++i)
        CHECK (s.add (refs::Tab::Eq, curve ({}, (float) i)));
    CHECK_FALSE (s.add (refs::Tab::Eq, curve ("Fifth", 9.0f)));
    CHECK (s.count (refs::Tab::Eq) == 4);
    CHECK (s.count (refs::Tab::Distortion) == 0);   // each tab its own
    // An unnamed curve gets the first free "Curve N".
    CHECK (s.slot (refs::Tab::Eq, 0)->name == "Curve 1");
    CHECK (s.slot (refs::Tab::Eq, 3)->name == "Curve 4");
    CHECK (s.remove (refs::Tab::Eq, 1));
    CHECK (s.add (refs::Tab::Eq, curve ({}, 5.0f)));
    CHECK (s.slot (refs::Tab::Eq, 3)->name == "Curve 2");   // the one freed
    // Saved after the removal, each slot keeps its own data (the saved form
    // is kept beside each curve, slot for slot).
    refs::Store back;
    back.fromTree (s.toTree());
    for (int i = 0; i < refs::Store::kMaxSlots; ++i)
        CHECK (*back.slot (refs::Tab::Eq, i)->get ("a") == *s.slot (refs::Tab::Eq, i)->get ("a"));
    CHECK_FALSE (s.remove (refs::Tab::Eq, 4));
    CHECK_FALSE (s.remove (refs::Tab::Eq, -1));

    refs::Curve empty;
    CHECK_FALSE (s.add (refs::Tab::Harmonics, empty));   // nothing measured: nothing kept
}

TEST_CASE ("References (#55): a name is trimmed, kept to its length, and never blank")
{
    refs::Store s;
    REQUIRE (s.add (refs::Tab::Compression, curve ("  Before\tthe fix\n", 1.0f)));
    CHECK (s.slot (refs::Tab::Compression, 0)->name == "Beforethe fix");
    CHECK (s.rename (refs::Tab::Compression, 0, "  After  "));
    CHECK (s.slot (refs::Tab::Compression, 0)->name == "After");
    CHECK_FALSE (s.rename (refs::Tab::Compression, 0, "   "));
    CHECK_FALSE (s.rename (refs::Tab::Compression, 0, "After"));   // no change: no revision, no host notice
    CHECK (s.slot (refs::Tab::Compression, 0)->name == "After");
    CHECK (s.rename (refs::Tab::Compression, 0, juce::String::repeatedString ("x", 80)));
    CHECK (s.slot (refs::Tab::Compression, 0)->name.length() == refs::Store::kMaxNameLen);
    CHECK_FALSE (s.rename (refs::Tab::Compression, 1, "Nobody"));
}

TEST_CASE ("References (#55): every change moves the revision and tells the host")
{
    refs::Store s;
    int told = 0;
    s.onChanged = [&told] { ++told; };
    auto rev = s.revision();
    auto moved = [&] { const bool m = s.revision() != rev; rev = s.revision(); return m; };
    s.add (refs::Tab::Eq, curve ("A", 1.0f));    CHECK (moved());
    s.rename (refs::Tab::Eq, 0, "B");            CHECK (moved());
    s.remove (refs::Tab::Eq, 0);                 CHECK (moved());
    CHECK (told == 3);
    s.fromTree (s.toTree());                     CHECK (moved());   // a load redraws...
    CHECK (told == 3);                                              // ...but isn't an edit
    s.rename (refs::Tab::Eq, 0, "C");            CHECK_FALSE (moved());   // nothing to rename
}

TEST_CASE ("References (#55): every tab's curves survive the processor's state, names, settings and data alike")
{
    auto a = std::make_unique<P>();
    for (auto t : kTabs)
        for (int i = 0; i < refs::Store::kMaxSlots; ++i)
            REQUIRE (a->references().add (t, curve (juce::String (refs::tabKey (t)) + " " + juce::String (i), (float) i + 0.25f)));
    // Values a text format could lose: the extremes, a denormal; and ones the
    // saved form refuses (it would drop the curve), made finite as it's kept.
    auto odd = curve ("Odd", 0.0f, 6);
    const float inf = std::numeric_limits<float>::infinity(), big = std::numeric_limits<float>::max();
    odd.series["a"] = { big, -big, 1.0e-40f, std::numeric_limits<float>::quiet_NaN(), -inf, inf };
    a->references().remove (refs::Tab::Harmonics, 3);
    REQUIRE (a->references().add (refs::Tab::Harmonics, odd));
    CHECK (*a->references().slot (refs::Tab::Harmonics, 3)->get ("a") == std::vector<float> { big, -big, 1.0e-40f, 0.0f, -big, big });
    const auto blob = stateOf (*a);

    auto b = std::make_unique<P>();
    load (*b, blob);
    for (auto t : kTabs)
    {
        CAPTURE (refs::tabKey (t));
        const auto want = a->references().slots (t);
        const auto got  = b->references().slots (t);
        REQUIRE (got.size() == (size_t) refs::Store::kMaxSlots);
        for (size_t i = 0; i < got.size(); ++i)
        {
            CHECK (got[i].name == want[i].name);
            CHECK (got[i].settings == want[i].settings);
            REQUIRE (got[i].series.size() == want[i].series.size());
            for (const auto& [key, data] : want[i].series)
            {
                const auto* back = got[i].get (key);
                REQUIRE (back != nullptr);
                REQUIRE (back->size() == data.size());
                for (size_t k = 0; k < data.size(); ++k)
                    CHECK ((std::memcmp (&(*back)[k], &data[k], sizeof (float)) == 0));   // bit for bit
            }
        }
    }
    // And saved again, the same bytes.
    CHECK (stateOf (*b) == blob);
}

TEST_CASE ("References (#55): a state from before them (version 1, 1.3.0's) loads with none, and no error")
{
    auto p = std::make_unique<P>();
    p->references().add (refs::Tab::Eq, curve ("Kept from before", 1.0f));   // a live instance's
    juce::MemoryBlock mb;
    juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (
        "<PlugNspectrPostState version=\"1\" channelMode=\"0\" eqFftSize=\"32768\"><UI tab=\"distortion\"/></PlugNspectrPostState>"), mb);
    load (*p, mb);
    for (auto t : kTabs) CHECK (p->references().count (t) == 0);   // a project recall replaces them
    CHECK (p->getEqFftSize() == 32768);
    CHECK (p->getUiState()["tab"].toString() == "distortion");
}

TEST_CASE ("References (#55): a damaged curve is left out, the rest load")
{
    refs::Store s;
    s.add (refs::Tab::Distortion, curve ("Good", 1.0f));
    auto tree = s.toTree();
    auto tab = tree.getChild (0);
    auto bad = tab.getChild (0).createCopy();
    bad.setProperty ("name", "Bad", nullptr);
    bad.getChildWithName ("Series").setProperty ("data", "not floats", nullptr);
    tab.appendChild (bad, nullptr);
    juce::ValueTree noData ("Curve");
    noData.setProperty ("name", "Empty", nullptr);
    tab.appendChild (noData, nullptr);
    juce::ValueTree unknown ("Tab");
    unknown.setProperty ("key", "SomeFutureTab", nullptr);
    unknown.appendChild (tab.getChild (0).createCopy(), nullptr);
    tree.appendChild (unknown, nullptr);
    for (int i = 0; i < 6; ++i) tab.appendChild (tab.getChild (0).createCopy(), nullptr);   // more than fit

    refs::Store back;
    back.fromTree (tree);
    CHECK (back.count (refs::Tab::Distortion) == refs::Store::kMaxSlots);
    CHECK (back.slot (refs::Tab::Distortion, 0)->name == "Good");
    for (const auto& c : back.slots (refs::Tab::Distortion)) CHECK (c.name != "Bad");
    for (auto t : kTabs) if (t != refs::Tab::Distortion) CHECK (back.count (t) == 0);
}

TEST_CASE ("References (#55): an old project's frozen curves may come in once, also after a save without the editor")
{
    juce::MemoryBlock v1;
    juce::AudioProcessor::copyXmlToBinary (*juce::parseXML (
        "<PlugNspectrPostState version=\"1\"><UI><Distortion frozen=\"1\"/></UI></PlugNspectrPostState>"), v1);
    auto p = std::make_unique<P>();
    load (*p, v1);
    // Saved and reopened before the editor ever loaded it: still allowed.
    const auto again = stateOf (*p);
    auto q = std::make_unique<P>();
    load (*q, again);
    q->references().beginApply (q->stateGeneration());   // as the editor does
    CHECK (q->references().takeLegacy (refs::Tab::Distortion));
    CHECK_FALSE (q->references().takeLegacy (refs::Tab::Distortion));   // once
    // Taken, it isn't saved as pending any more.
    auto r = std::make_unique<P>();
    load (*r, stateOf (*q));
    r->references().beginApply (r->stateGeneration());
    CHECK_FALSE (r->references().takeLegacy (refs::Tab::Distortion));
    CHECK (r->references().takeLegacy (refs::Tab::Eq));   // the others still are

    // A current state allows none.
    auto s = std::make_unique<P>();
    load (*s, stateOf (*std::make_unique<P>()));
    s->references().beginApply (s->stateGeneration());
    for (auto t : kTabs) CHECK_FALSE (s->references().takeLegacy (t));
}

TEST_CASE ("References (#55): an old project's permission belongs to its own load, not one the editor is still applying")
{
    refs::Store s;
    s.beginApply (1);        // the editor is applying load 1...
    s.allowLegacy (2);       // ...when load 2, a version-1 project, comes in
    CHECK_FALSE (s.takeLegacy (refs::Tab::Eq));   // load 1's tree can't take load 2's permission
    s.closeLegacy (1);       // load 1 done: load 2's permission stays
    s.beginApply (2);
    CHECK (s.takeLegacy (refs::Tab::Eq));
    s.closeLegacy (2);
    CHECK_FALSE (s.takeLegacy (refs::Tab::Compression));
}

TEST_CASE ("References (#55): a clear or rename checked against a revision acts only on the slots as they were then")
{
    refs::Store s;
    refs::Curve c; c.series["a"] = { 1.0f };
    REQUIRE (s.add (refs::Tab::Eq, c));
    const auto seen = s.revision();
    refs::Store other;
    REQUIRE (other.add (refs::Tab::Eq, c));
    s.fromTree (other.toTree());   // a load swaps the slots
    CHECK_FALSE (s.remove (refs::Tab::Eq, 0, seen));
    CHECK_FALSE (s.rename (refs::Tab::Eq, 0, "Mine", seen));
    CHECK_FALSE (s.removeAll (refs::Tab::Eq, seen));
    CHECK (s.count (refs::Tab::Eq) == 1);
    CHECK (s.rename (refs::Tab::Eq, 0, "Mine", s.revision()));
}
