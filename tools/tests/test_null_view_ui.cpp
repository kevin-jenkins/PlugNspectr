// Null tab, through the real editor: the null runs only while its tab shows,
// Post plays the difference only with Listen on AND the plugin's delay known,
// and nothing is left playing when the tab or the window goes away.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "post_ui.h"
#include "Views/NullHeadline.h"
#include "Theme/ScopePlotStyle.h"
#include "Theme/ScopeTheme.h"

#include <memory>

using P = PostProcessor;
using E = PostUi;

namespace
{
std::unique_ptr<E> openEditor (P& p) { return openPostUi (p); }
} // namespace

TEST_CASE ("Null tab: active only while showing; Listen needs the delay locked")
{
    P p;
    p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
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
    p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto e = openEditor (p);
    e->selectTabForTest (E::TabNull);

    scope::NullEngine::Result r;
    r.frames = 64; r.signalPresent = true; r.nullDepthDb = -132.4;
    e->setNullResultForTest (r);
    e->setNullLagLockedForTest (true);
    const auto s = e->summaryForTest();
    CHECK (s.text == "Nulls to -132 dB  -  Post is identical to Pre");
    CHECK (s.heroLabel == "Null depth");
    CHECK (s.heroValue == "-132");
    CHECK (s.heroUnit == "dB");
}

TEST_CASE ("Null tab: saved and restored by name")
{
    auto a = std::make_unique<P>();
    a->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    {
        auto e = openEditor (*a);
        e->selectTabForTest (E::TabNull);
    }
    juce::MemoryBlock mb;
    a->getStateInformation (mb);

    P b;
    b.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    b.setStateInformation (mb.getData(), (int) mb.getSize());
    auto e = openEditor (b);
    CHECK (e->activeTabForTest() == E::TabNull);
    CHECK (b.isNullActive());
    CHECK_FALSE (b.isNullListening());   // never restored playing the difference
}

//==============================================================================
// Under the headline: why the difference holds most of the song.
namespace
{
scope::NullEngine::Result shownResult (double depthDb, double movingDb)
{
    scope::NullEngine::Result r;
    r.frames = 64; r.signalPresent = true; r.nullDepthDb = depthDb;
    r.movingLevelDb = movingDb; r.rideFrames = 64;
    r.depth = scope::NullEngine::depthOf (depthDb, movingDb, r.rideFrames);
    r.relativeDb.assign ((size_t) scope::NullEngine::kNumBins, -40.0f);
    r.residualDb.assign ((size_t) scope::NullEngine::kNumBins, -60.0f);
    return r;
}

juce::Image noteSnapshot (NullView& v)
{
    return v.createComponentSnapshot (v.noteAreaForTest());
}

bool sameImage (const juce::Image& a, const juce::Image& b)
{
    if (a.getBounds() != b.getBounds()) return false;
    for (int y = 0; y < a.getHeight(); ++y)
        for (int x = 0; x < a.getWidth(); ++x)
            if (a.getPixelAt (x, y) != b.getPixelAt (x, y)) return false;
    return true;
}
} // namespace

TEST_CASE ("Null tab: a shallow null says, under the headline, that most of the song comes through")
{
    using D = scope::NullEngine::Depth;
    P p;
    p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto e = openEditor (p);
    e->selectTabForTest (E::TabNull);
    e->setNullLagLockedForTest (true);
    auto& v = e->content().nullView();

    e->setNullResultForTest (shownResult (-45.0, 0.0));
    CHECK (v.listenNote().isEmpty());
    const auto deep = noteSnapshot (v);

    e->setNullResultForTest (shownResult (-8.0, 5.0));
    CHECK (v.listenNote() == "This plugin keeps changing the level, so most of the song is in the difference, not just what it adds.");
    CHECK_FALSE (sameImage (noteSnapshot (v), deep));   // drawn, not only computed

    e->setNullResultForTest (shownResult (-12.0, 0.0));
    CHECK (v.listenNote() == "The plugin changes a lot here, so most of the song comes through in the difference.");
    CHECK_FALSE (sameImage (noteSnapshot (v), deep));

    // Not while the delay is unknown: the headline asks for it instead.
    e->setNullLagLockedForTest (false);
    CHECK (v.listenNote().isEmpty());
}

TEST_CASE ("Null tab: the note holds its case while the reading sits on an edge")
{
    using NE = scope::NullEngine;
    P p;
    p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto e = openEditor (p);
    e->selectTabForTest (E::TabNull);
    auto& v = e->content().nullView();
    const auto compressing = scope::nullListenNote (NE::Depth::Compressing);
    const auto shallow     = scope::nullListenNote (NE::Depth::Shallow);
    const double justUnder = NE::kMovingLevelDb - 0.5 * NE::kMoveHysteresisDb;

    e->setNullResultForTest (shownResult (-8.0, 5.0));
    REQUIRE (v.listenNote() == compressing);
    e->setNullResultForTest (shownResult (-8.0, justUnder));   // just under the edge: held
    CHECK (v.listenNote() == compressing);
    e->setNullResultForTest (shownResult (-8.0, 0.0));         // well under: let go
    CHECK (v.listenNote() == shallow);
    e->setNullResultForTest (shownResult (-8.0, justUnder));   // under the edge: not entered
    CHECK (v.listenNote() == shallow);
    e->setNullResultForTest (shownResult (-8.0, NE::kMovingLevelDb));   // at the edge itself: entered
    CHECK (v.listenNote() == compressing);

    // Deep is entered at the edge the headline uses, so the note never
    // says the song is in the difference under a headline that says the
    // change is small; once deep, a null back just over the edge holds.
    e->setNullResultForTest (shownResult (-NE::kShallowNullDb, 0.0));
    CHECK (v.listenNote().isEmpty());
    e->setNullResultForTest (shownResult (-NE::kShallowNullDb + 0.5 * NE::kDepthHysteresisDb, 0.0));
    CHECK (v.listenNote().isEmpty());
    e->setNullResultForTest (shownResult (-NE::kShallowNullDb + 2.0 * NE::kDepthHysteresisDb, 0.0));
    CHECK (v.listenNote() == shallow);
}

TEST_CASE ("Null tab: the first reading shown is read at the edges, not held from before")
{
    using NE = scope::NullEngine;
    P p;
    p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto e = openEditor (p);
    e->selectTabForTest (E::TabNull);
    auto& v = e->content().nullView();
    // Deep shown, then nothing shown (Start over, the delay lost), then a
    // null just over the deep edge: the note shows, not a deep held over.
    e->setNullResultForTest (shownResult (-40.0, 0.0));
    REQUIRE (v.listenNote().isEmpty());
    e->setNullLagLockedForTest (false);
    e->tickForTest(); e->tickForTest();
    e->setNullResultForTest (shownResult (-NE::kShallowNullDb + 0.5 * NE::kDepthHysteresisDb, 0.0));
    CHECK (v.listenNote() == scope::nullListenNote (NE::Depth::Shallow));
}

TEST_CASE ("Null tab: the listen note fits on one line beside the buttons, at the default and the smallest size")
{
    using D = scope::NullEngine::Depth;
    namespace tk = biltroy::theme;
    P p;
    p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto e = openEditor (p);
    e->selectTabForTest (E::TabNull);
    auto& v = e->content().nullView();
    const auto font = scope::theme::plotStyle().messageFont;
    for (auto [w, h] : { std::pair { 1280, 800 }, std::pair { tk::size::windowMinW, tk::size::windowMinH } })
    {
        e->setSize (w, h);
        for (auto d : { D::Compressing, D::Shallow })
        {
            CAPTURE (w);
            CAPTURE ((int) d);
            const auto area = v.noteAreaForTest();
            CHECK (area.getRight() <= v.soloButtonForTest().getX());
            CHECK (scope::theme::textWidth (font, scope::nullListenNote (d)) <= area.getWidth());
        }
    }
}

namespace
{
// Mono program through `plugin`, into the processor as Pre and Post, then
// frame ticks so the Null view reads the engine.
template <typename Plugin>
void playThrough (P& p, E& e, Plugin&& plugin, int seconds)
{
    juce::Random rnd (31);
    const int blk = 512, step = 12000;
    for (int s = 0; s + blk <= seconds * (int) scopetest::kSR; s += blk)
    {
        juce::AudioBuffer<float> a (2, blk), b (2, blk);
        for (int i = 0; i < blk; ++i)
        {
            const float amp = ((s + i) / step) % 2 == 0 ? 0.5f : 0.05f;   // loud and quiet phrases
            const float x = amp * (rnd.nextFloat() * 2.0f - 1.0f), y = plugin (x);
            for (int c = 0; c < 2; ++c) { a.setSample (c, i, x); b.setSample (c, i, y); }
        }
        p.injectProgramBlock (a, b);
    }
    e.tickForTest();   // the views update every second tick
    e.tickForTest();
}
} // namespace

TEST_CASE ("Null tab: music through a compressor or a static EQ shows the right note, from the engine")
{
    P p;
    p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    p.setTestPreActive (true);
    auto e = openEditor (p);
    e->selectTabForTest (E::TabNull);
    e->setNullLagLockedForTest (true);
    auto& v = e->content().nullView();

    // 3.5:1 from -26 dB, 10 ms RMS detector, with 6 dB of make-up.
    double ms = 0.0;
    const double k = std::exp (-1.0 / (0.010 * scopetest::kSR));
    playThrough (p, *e, [&] (float x)
    {
        ms = k * ms + (1.0 - k) * (double) x * x;
        const double cut = juce::jmax (0.0, 10.0 * std::log10 (ms + 1e-12) + 3.01 + 26.0) * (1.0 - 1.0 / 3.5);
        return (float) (x * std::pow (10.0, (6.0 - cut) / 20.0));
    }, 8);
    CHECK (v.listenNote() == scope::nullListenNote (scope::NullEngine::Depth::Compressing));

    // Start over, and a heavy static high-pass instead.
    p.resetNull();
    auto hp = scopetest::Biquad::highPass (scopetest::kSR, 400.0, 0.7071);
    playThrough (p, *e, [&] (float x) { return (float) hp.process (x); }, 8);
    CHECK (v.listenNote() == scope::nullListenNote (scope::NullEngine::Depth::Shallow));
}
