// Null tab (kevin-jenkins/biltroy-bench-backlog#53), through the real editor:
// the null runs only while its tab shows, Post plays the difference only with
// Listen on AND the plugin's delay known, and nothing is left playing when
// the tab or the window goes away.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <memory>

using P = PlugNspectrPostProcessor;
using E = PlugNspectrPostEditor;

namespace
{
std::unique_ptr<E> openEditor (P& p)
{
    std::unique_ptr<E> e (dynamic_cast<E*> (p.createEditor()));
    REQUIRE (e != nullptr);
    return e;
}
} // namespace

TEST_CASE ("Null tab: active only while showing; Listen needs the delay locked")
{
    P p;
    p.prepareToPlay (pnst::kSR, pnst::kBlk);
    auto e = openEditor (p);

    CHECK_FALSE (p.isNullActive());
    e->selectTabForTest (E::TabNull);
    CHECK (p.isNullActive());

    // Before the delay is known Listen can't be turned on, and the headline says why.
    e->setNullLagLockedForTest (false);
    e->setNullListenForTest (true);
    CHECK_FALSE (p.isNullListening());
    CHECK (e->summaryForTest().text.startsWith ("Finding the plugin's delay"));
    // ...and it doesn't start by itself when the delay locks.
    e->setNullLagLockedForTest (true);
    CHECK_FALSE (p.isNullListening());

    // Once locked, pressing it plays.
    e->setNullListenForTest (true);
    CHECK (p.isNullListening());
    // Losing the lock stops it, and it stays off when the lock comes back.
    e->setNullLagLockedForTest (false);
    CHECK_FALSE (p.isNullListening());
    e->setNullLagLockedForTest (true);
    CHECK_FALSE (p.isNullListening());
    e->setNullListenForTest (true);
    CHECK (p.isNullListening());

    // Leaving the tab stops listening and the null; coming back doesn't
    // resume playing the difference by itself.
    e->selectTabForTest (E::TabSpectrum);
    CHECK_FALSE (p.isNullListening());
    CHECK_FALSE (p.isNullActive());
    e->selectTabForTest (E::TabNull);
    CHECK (p.isNullActive());
    CHECK_FALSE (p.isNullListening());

    // Closing the window turns everything off.
    e->setNullListenForTest (true);
    REQUIRE (p.isNullListening());
    e.reset();
    CHECK_FALSE (p.isNullListening());
    CHECK_FALSE (p.isNullActive());
}

TEST_CASE ("Null tab: the headline states an identical null in words and as the hero number")
{
    P p;
    p.prepareToPlay (pnst::kSR, pnst::kBlk);
    auto e = openEditor (p);
    e->selectTabForTest (E::TabNull);

    pns::NullEngine::Result r;
    r.frames = 64; r.signalPresent = true; r.nullDepthDb = -132.4;
    e->setNullResultForTest (r);
    e->setNullLagLockedForTest (true);
    const auto s = e->summaryForTest();
    CHECK (s.text == "Nulls to -132 dB  -  Post is identical to Pre");
    CHECK (s.heroLabel == "Null depth");
    CHECK (s.heroValue == "-132");
    CHECK (s.heroUnit == "dB");
}

TEST_CASE ("Null tab: ten dock tabs still fit beside the tone controls at the minimum width")
{
    P p;
    p.prepareToPlay (pnst::kSR, pnst::kBlk);
    auto e = openEditor (p);
    e->setSize (960, 600);
    for (int i = 1; i < E::TabCount; ++i)
        CHECK (e->dockTabBoundsForTest (i).getX() >= e->dockTabBoundsForTest (i - 1).getRight());
    CHECK (e->dockTabBoundsForTest (E::TabCount - 1).getRight() <= e->toneControlsLeftForTest());
    // And the longest label fits its tab within the label's allowed squeeze
    // (DockTab draws it fitted, inset 2 px each side).
    juce::GlyphArrangement ga;
    ga.addLineOfText (PnsTheme::fontLabel(), "Compression", 0.0f, 0.0f);
    const float w = ga.getBoundingBox (0, -1, true).getWidth();
    CHECK (w * DockTab::kLabelMinScale <= (float) e->dockTabBoundsForTest (E::TabTransfer).getWidth() - 4.0f);
}

TEST_CASE ("Null tab: saved and restored by name")
{
    auto a = std::make_unique<P>();
    a->prepareToPlay (pnst::kSR, pnst::kBlk);
    {
        auto e = openEditor (*a);
        e->selectTabForTest (E::TabNull);
    }
    juce::MemoryBlock mb;
    a->getStateInformation (mb);

    P b;
    b.prepareToPlay (pnst::kSR, pnst::kBlk);
    b.setStateInformation (mb.getData(), (int) mb.getSize());
    auto e = openEditor (b);
    CHECK (e->activeTabForTest() == E::TabNull);
    CHECK (b.isNullActive());
    CHECK_FALSE (b.isNullListening());   // never restored playing the difference
}
