// Reference curves on every TEST tab (kevin-jenkins/biltroy-bench-backlog#55):
// one shared control, the same place on each tab, four named slots that are
// stored, renamed and cleared there, and that come back with the project.

#include "doctest.h"
#include "Views/ReferenceSlots.h"
#include "Views/LinearView.h"
#include "Views/TransferView.h"
#include "Views/EnvelopeView.h"
#include "Views/ThdSweepView.h"
#include "Views/HarmonicsView.h"
#include "Frame/ScopeControls.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "PostTabs.h"
#include "BiltroyThemeTokens.h"

#include <cstring>
#include <memory>
#include "waits.h"

namespace
{
namespace refs = pns::refs;
using Look = scope::ControlsLookAndFeel;

refs::Curve someCurve (float v)
{
    refs::Curve c;
    c.series["x"] = { v, v + 1.0f };
    return c;
}

// A Post Scope with its editor open; the processor on the heap (two overflow
// the test thread's stack).
struct Rig
{
    scope::RoleShared shared;
    std::unique_ptr<BiltroyScopeProcessor> p = std::make_unique<BiltroyScopeProcessor>();
    std::unique_ptr<BiltroyScopeEditor> e;
    Rig()
    {
        std::memset ((void*) &shared, 0, sizeof (shared));
        p->attachRoleForTest (&shared);
        p->prepareToPlay (48000.0, 512);
        p->setRoleSetting (BiltroyScopeProcessor::RoleSetting::Post);
        open();
    }
    void open()
    {
        e.reset (dynamic_cast<BiltroyScopeEditor*> (p->createEditor()));
        REQUIRE (e != nullptr);
        REQUIRE (e->frameForTest() != nullptr);
    }
    scope::ScopeFrame& frame() { return *e->frameForTest(); }
    PostTabs& tabs() { return frame().contentForTest(); }
    refs::Store& store() { return p->postProcessor().references(); }

    // Each TEST tab: its id, its slots and its view.
    struct Tab { int id; refs::Tab tab; ReferenceSlots* slots; juce::Component* view; };
    std::vector<Tab> testTabs()
    {
        auto& t = tabs();
        return { { PostTabIds::TabLinear,    refs::Tab::Eq,            &t.linearView().slotsForTest(),    &t.linearView() },
                 { PostTabIds::TabTransfer,  refs::Tab::Compression,   &t.transferView().slotsForTest(),  &t.transferView() },
                 { PostTabIds::TabEnvelope,  refs::Tab::AttackRelease, &t.envelopeView().slotsForTest(),  &t.envelopeView() },
                 { PostTabIds::TabThd,       refs::Tab::Distortion,    &t.thdView().slotsForTest(),       &t.thdView() },
                 { PostTabIds::TabHarmonics, refs::Tab::Harmonics,     &t.harmonicsView().slotsForTest(), &t.harmonicsView() } };
    }
};
} // namespace

TEST_CASE ("References (#55): every TEST tab has the same Store, at the same place, in the window's look")
{
    Rig r;
    juce::Rectangle<int> first;
    for (auto& t : r.testTabs())
    {
        CAPTURE (refs::tabKey (t.tab));
        r.frame().tabForTest (t.id).onClick();
        REQUIRE (t.view->isVisible());
        CHECK (t.slots->store().count (t.tab) == 0);
        auto& store = t.slots->storeButtonForTest();
        REQUIRE (store.isVisible());
        CHECK (store.getButtonText() == ReferenceSlots::kStoreText);
        CHECK (Look::kindOf (store) == Look::Kind::Dashed);
        CHECK (dynamic_cast<Look*> (&store.getLookAndFeel()) != nullptr);
        CHECK (store.getHeight() == biltroy::theme::size::controlHeight);
        const auto at = t.view->getLocalArea (&store, store.getLocalBounds());
        CHECK (at.getRight() == t.view->getWidth() - 8);   // the row's right end
        if (first.isEmpty()) first = at;
        CHECK (at == first);   // it doesn't move from tab to tab
    }
}

TEST_CASE ("References (#55): four slots fill, Store goes, and the menu renames and clears them")
{
    Rig r;
    auto& s = r.tabs().thdView().slotsForTest();
    for (int i = 0; i < refs::Store::kMaxSlots; ++i)
    {
        CHECK (s.storeButtonForTest().isVisible());
        REQUIRE (r.store().add (refs::Tab::Distortion, someCurve ((float) i)));
        s.refresh (true);
        CHECK (s.slotsButtonForTest().getButtonText() == "Stored " + juce::String (i + 1));
    }
    CHECK_FALSE (s.storeButtonForTest().isVisible());   // full
    CHECK (s.slotsButtonForTest().isVisible());
    CHECK (s.menu().getNumItems() == refs::Store::kMaxSlots + 1);   // a slot each, Clear all (the line between isn't counted)

    // Rename: the name selected in an editor; Return keeps, Escape doesn't,
    // a blank one is refused.
    s.choose (ReferenceSlots::kRename + 2);
    auto* ed = s.renameEditorForTest();
    REQUIRE (ed != nullptr);
    CHECK (ed->isVisible());
    CHECK (ed->getText() == "Curve 3");
    ed->setText ("Before the fix", false);
    ed->onReturnKey();
    CHECK (s.renameEditorForTest() == nullptr);
    CHECK (s.slots()[2].name == "Before the fix");

    s.beginRename (2);
    s.renameEditorForTest()->setText ("Lost", false);
    s.renameEditorForTest()->onEscapeKey();
    CHECK (s.slots()[2].name == "Before the fix");

    s.beginRename (0);
    s.renameEditorForTest()->setText ("   ", false);
    s.renameEditorForTest()->onFocusLost();   // leaving keeps, but not a blank name
    CHECK (s.slots()[0].name == "Curve 1");

    // Clear one: the rest close up, Store is back.
    s.choose (ReferenceSlots::kClear + 0);
    CHECK (s.slots().size() == 3u);
    CHECK (s.slots()[1].name == "Before the fix");
    CHECK (s.storeButtonForTest().isVisible());

    // A slot cleared under its open editor closes it.
    s.beginRename (2);
    r.store().remove (refs::Tab::Distortion, 2);
    s.refresh (true);
    CHECK (s.renameEditorForTest() == nullptr);

    s.choose (ReferenceSlots::kClearAll);
    CHECK (s.slots().empty());
    CHECK_FALSE (s.slotsButtonForTest().isVisible());
    CHECK (r.store().count (refs::Tab::Distortion) == 0);
}

TEST_CASE ("References (#55): each tab's four named curves come back with the project, editor closed and reopened")
{
    juce::MemoryBlock blob;
    std::map<int, juce::StringArray> names;
    {
        Rig r;
        for (auto& t : r.testTabs())
            for (int i = 0; i < refs::Store::kMaxSlots; ++i)
            {
                auto c = someCurve ((float) i);
                c.name = juce::String (refs::tabKey (t.tab)) + " take " + juce::String (i + 1);
                REQUIRE (r.store().add (t.tab, c));
                names[(int) t.tab].add (c.name);
            }
        r.e.reset();   // the editor closes
        r.p->getStateInformation (blob);
    }
    Rig back;
    back.e.reset();
    back.p->setStateInformation (blob.getData(), (int) blob.getSize());
    back.open();
    for (auto& t : back.testTabs())
    {
        CAPTURE (refs::tabKey (t.tab));
        back.frame().tabForTest (t.id).onClick();
        juce::StringArray got;
        for (const auto& c : t.slots->slots()) got.add (c.name);
        CHECK (got == names[(int) t.tab]);
        CHECK (t.slots->slotsButtonForTest().getButtonText() == "Stored 4");
        CHECK_FALSE (t.slots->storeButtonForTest().isVisible());
    }
}

TEST_CASE ("References (#55): a host load with the editor open shows the project's curves")
{
    juce::MemoryBlock blob;
    {
        Rig r;
        REQUIRE (r.store().add (refs::Tab::Eq, someCurve (1.0f)));
        r.p->getStateInformation (blob);
    }
    Rig r;
    r.frame().tabForTest (PostTabIds::TabLinear).onClick();
    auto& s = r.tabs().linearView().slotsForTest();
    CHECK (s.slots().empty());
    r.p->setStateInformation (blob.getData(), (int) blob.getSize());
    pnst::waitUntil ([&] { return ! s.slots().empty(); },   // the editor's timer picks it up
                     [] { pnst::pumpMessages (50); });
    CHECK (s.slots().size() == 1u);
}

TEST_CASE ("References (#55): storing, renaming and clearing a curve tell the host the project changed")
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
    Rig r;
    r.p->addListener (&watch);   // Scope, the processor the host sees
    auto& s = r.tabs().thdView().slotsForTest();
    s.capture = [] { return std::optional<refs::Curve> (someCurve (1.0f)); };
    s.storeForTest();
    CHECK (watch.changes == 1);
    s.beginRename (0);
    s.renameEditorForTest()->setText ("Mine", false);
    s.renameEditorForTest()->onReturnKey();
    CHECK (watch.changes == 2);
    s.choose (ReferenceSlots::kClear + 0);
    CHECK (watch.changes == 3);

    // Looking around is not an edit: another tab, the editor's view state
    // pushed (as it is every tick) leave the project as it was.
    for (const auto& t : r.testTabs()) r.tabs().switchTab (t.id);
    r.tabs().pushState (900, 600);
    r.tabs().pushState (1000, 700);
    CHECK (watch.changes == 3);
    r.p->removeListener (&watch);
}

TEST_CASE ("References (#55): a host load while the menu or a rename is open leaves the new project's curves alone")
{
    // The project the host loads: two curves on Distortion.
    juce::MemoryBlock blob;
    {
        Rig other;
        other.store().add (refs::Tab::Distortion, [] { auto c = someCurve (1.0f); c.name = "Theirs A"; return c; }());
        other.store().add (refs::Tab::Distortion, [] { auto c = someCurve (2.0f); c.name = "Theirs B"; return c; }());
        other.p->getStateInformation (blob);
    }
    Rig r;
    auto& s = r.tabs().thdView().slotsForTest();
    r.store().add (refs::Tab::Distortion, someCurve (5.0f));
    r.store().add (refs::Tab::Distortion, someCurve (6.0f));
    s.refresh (true);

    // The menu opened on the old slots; the choice lands after the load.
    const auto rev = r.store().revision();
    r.p->setStateInformation (blob.getData(), (int) blob.getSize());
    s.chooseAt (ReferenceSlots::kClear + 1, rev);
    CHECK (r.store().count (refs::Tab::Distortion) == 2);

    // A rename begun before a load, committed before the view has seen it.
    s.beginRename (0);
    s.renameEditorForTest()->setText ("Mine", false);
    r.p->setStateInformation (blob.getData(), (int) blob.getSize());
    s.renameEditorForTest()->onReturnKey();
    CHECK (r.store().slot (refs::Tab::Distortion, 0)->name == "Theirs A");

    // ...or once it has: the editor closes, the name typed goes.
    s.refresh (true);
    s.beginRename (1);
    r.p->setStateInformation (blob.getData(), (int) blob.getSize());
    s.refresh (true);
    CHECK (s.renameEditorForTest() == nullptr);
    CHECK (r.store().slot (refs::Tab::Distortion, 1)->name == "Theirs B");
}

TEST_CASE ("References (#55): a slot a tab can't draw is counted and can be cleared, but isn't named in the legend")
{
    Rig r;
    auto& v = r.tabs().thdView();
    REQUIRE (r.store().add (refs::Tab::Distortion, someCurve (1.0f)));   // not a THD curve
    v.slotsForTest().refresh (true);
    CHECK (v.slotsForTest().slotsButtonForTest().getButtonText() == "Stored 1");
    for (const auto& i : v.legendForTest()) CHECK_FALSE (i.dashed);
    v.slotsForTest().choose (ReferenceSlots::kClearAll);
    CHECK (r.store().count (refs::Tab::Distortion) == 0);
}

TEST_CASE ("References (#55): storing a curve while a name is being typed keeps the name")
{
    Rig r;
    auto& s = r.tabs().thdView().slotsForTest();
    s.capture = [] { return std::optional<refs::Curve> (someCurve (1.0f)); };
    s.storeForTest();
    s.beginRename (0);
    s.renameEditorForTest()->setText ("Mine", false);
    s.storeForTest();
    CHECK (r.store().slot (refs::Tab::Distortion, 0)->name == "Mine");
    CHECK (r.store().count (refs::Tab::Distortion) == 2);
}
