// The Waveform tab in Scope (kevin-jenkins/biltroy-bench-backlog#103): the
// loudest moment of the last 2 seconds, going in and coming out, with the
// output's peak marked; the window's length, level matching and Freeze in the
// toolbar; drawn with the shared plot in Scope's plot style.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Theme/ScopePlotStyle.h"
#include "Theme/ScopeTheme.h"
#include "Views/OscilloscopeView.h"
#include "PnsNames.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include "waits.h"

namespace
{
using P = PlugNspectrPostProcessor;
using V = OscilloscopeView;
using Setting = BiltroyScopeProcessor::RoleSetting;
namespace tk = biltroy::theme;
constexpr double kSr = 48000.0;

struct ScopeRig
{
    scope::RoleShared shared;
    BiltroyScopeProcessor p;
    std::unique_ptr<BiltroyScopeEditor> e;

    ScopeRig()
    {
        std::memset ((void*) &shared, 0, sizeof (shared));
        p.attachRoleForTest (&shared);
        p.prepareToPlay (kSr, 512);
        p.setRoleSetting (Setting::Post);
    }
    V& open()
    {
        e.reset (dynamic_cast<BiltroyScopeEditor*> (p.createEditor()));
        REQUIRE (e != nullptr);
        REQUIRE (e->frameForTest() != nullptr);
        auto& tabs = e->frameForTest()->contentForTest();
        tabs.switchTab (PostTabs::TabOscilloscope);
        return tabs.oscilloscopeView();
    }
};

// A view on its own, fed audio as the editor's drain would.
struct ViewRig
{
    P p;
    std::unique_ptr<V> v;
    ViewRig()
    {
        p.setRateAndBufferSizeDetails (kSr, 512);
        p.prepareToPlay (kSr, 512);
        v = std::make_unique<V> (p);
        v->setPlotStyle (scope::theme::plotStyle());
        v->setSize (1264, 520);
        v->setVisible (true);              // as the tab on show
        v->setLagSamples (0, true);        // the delay known
    }
    // n samples of Pre and Post, in blocks.
    void feed (const std::vector<float>& pre, const std::vector<float>& post)
    {
        if (pre.empty()) return;
        for (size_t at = 0; at < pre.size(); at += 512)
        {
            const int n = (int) std::min<size_t> (512, pre.size() - at);
            CaptureChunk c;
            c.pre .setSize (1, n);
            c.post.setSize (1, n);
            c.pre .copyFrom (0, 0, pre.data()  + at, n);
            c.post.copyFrom (0, 0, post.data() + at, n);
            c.n = n;
            c.elapsed = (uint64_t) n;
            v->consumeCapture (c);
        }
    }
};

// A quiet 200 Hz tone with louder bursts where asked: Post is Pre, delayed.
struct Audio { std::vector<float> pre, post; };
Audio tone (int samples, int lag, std::initializer_list<std::pair<int, float>> bursts, float level = 0.1f)
{
    Audio a { std::vector<float> ((size_t) samples, 0.0f), std::vector<float> ((size_t) samples, 0.0f) };
    for (int i = 0; i < samples; ++i)
        a.pre[(size_t) i] = level * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 200.0 * i / kSr);
    for (const auto& [at, peak] : bursts)
        a.pre[(size_t) at] = peak;
    for (int i = lag; i < samples; ++i)
        a.post[(size_t) i] = a.pre[(size_t) (i - lag)];
    return a;
}

// A click as the user makes it: JUCE delivers it from the message loop.
void click (juce::Button& b)
{
    b.triggerClick();
    pnst::pumpMessages (20);
}

int argMaxAbs (const std::vector<float>& v)
{
    int at = 0;
    for (int i = 1; i < (int) v.size(); ++i)
        if (std::abs (v[(size_t) i]) > std::abs (v[(size_t) at])) at = i;
    return at;
}

bool closeTo (juce::Colour a, juce::Colour b, int tol = 2)
{
    return std::abs (a.getRed() - b.getRed()) <= tol && std::abs (a.getGreen() - b.getGreen()) <= tol
        && std::abs (a.getBlue() - b.getBlue()) <= tol;
}

// Nearer `to` than `from`, channel by channel: a line drawn over a background.
bool towards (juce::Colour c, juce::Colour to, juce::Colour from)
{
    auto d = [] (juce::Colour a, juce::Colour b)
    { return std::abs (a.getRed() - b.getRed()) + std::abs (a.getGreen() - b.getGreen()) + std::abs (a.getBlue() - b.getBlue()); };
    return d (c, to) < d (c, from);
}

int countNear (const juce::Image& img, juce::Colour c, juce::Rectangle<int> in, int tol = 2)
{
    int n = 0;
    for (int y = in.getY(); y < in.getBottom(); ++y)
        for (int x = in.getX(); x < in.getRight(); ++x)
            n += closeTo (img.getPixelAt (x, y), c, tol) ? 1 : 0;
    return n;
}

// One period of a sine, hard-clipped at `ceiling` in Post.
void clippedSnapshot (V& v, float ceiling)
{
    const int n = (int) (kSr * v.windowMs() / 1000.0);
    std::vector<float> pre ((size_t) n), post ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        pre[(size_t) i]  = 0.8f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 2.0 * i / n);
        post[(size_t) i] = juce::jlimit (-ceiling, ceiling, pre[(size_t) i]);
    }
    v.setSnapshotForTest (pre, post);
}
} // namespace

TEST_CASE ("Waveform (#103): the window centres on Post's loudest peak of the last 2 s, Pre lined up by the plugin's delay")
{
    ViewRig r;
    constexpr int kLag = 300;
    r.v->setLagSamples (kLag, true);
    const int total = (int) (kSr * 3.0);
    // A louder burst 2.5 s back is out of reach; the loudest within 2 s wins.
    const int old = (int) (kSr * 0.4), loud = (int) (kSr * 2.2), soft = (int) (kSr * 2.6);
    const auto a = tone (total, kLag, { { old, 0.95f }, { loud, 0.6f }, { soft, 0.4f } });
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());

    const auto pre = r.v->shownForTest (false), post = r.v->shownForTest (true);
    const int n = (int) (kSr * r.v->windowMs() / 1000.0);
    REQUIRE ((int) post.size() == n);
    // Post's burst sits in the middle, and Pre's, read kLag earlier, with it.
    CHECK (argMaxAbs (post) == n / 2);
    CHECK (post[(size_t) (n / 2)] == doctest::Approx (0.6f));
    CHECK (argMaxAbs (pre) == n / 2);
    CHECK (pre[(size_t) (n / 2)] == doctest::Approx (0.6f));
    // The headline's number is that peak.
    const auto s = r.v->summary();
    CHECK (s.heroLabel == "Output peak");
    CHECK (s.heroValue == juce::String (juce::Decibels::gainToDecibels (0.6f), 1));
}

TEST_CASE ("Waveform (#103): silence keeps the last picture; Freeze holds it until let go")
{
    ViewRig r;
    const int second = (int) kSr;
    auto a = tone (second, 0, { { second / 2, 0.5f } });
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());
    const auto first = r.v->shownForTest (true);

    // Freeze, then a louder burst: the picture stays.
    click (r.v->freezeButtonForTest());
    CHECK (r.v->isFrozen());
    CHECK (r.v->freezeButtonForTest().getButtonText() == "Frozen");
    auto b = tone (second, 0, { { second / 2, 0.9f } });
    r.feed (b.pre, b.post);
    r.v->update();
    CHECK (r.v->shownForTest (true) == first);

    // Let go: the next tick takes the louder one.
    click (r.v->freezeButtonForTest());
    CHECK_FALSE (r.v->isFrozen());
    r.v->update();
    const auto now = r.v->shownForTest (true);
    REQUIRE (! now.empty());
    CHECK (now[(size_t) argMaxAbs (now)] == doctest::Approx (0.9f));

    // Two seconds of silence (under -54 dBFS): the picture stays.
    std::vector<float> quiet ((size_t) (2 * second), 0.001f);
    r.feed (quiet, quiet);
    click (r.v->freezeButtonForTest());   // freeze and let go: past the refresh interval
    click (r.v->freezeButtonForTest());
    r.v->update();
    CHECK (r.v->shownForTest (true) == now);
}

TEST_CASE ("Waveform (#103): the view looks again once a refresh of its own clock has passed")
{
    double nowMs = 1000.0;
    P p;
    p.setRateAndBufferSizeDetails (kSr, 512);
    p.prepareToPlay (kSr, 512);
    V v (p, [&] { return nowMs; });
    v.setSize (1264, 520);
    v.setVisible (true);
    v.setLagSamples (0, true);
    auto feed = [&] (float peak)
    {
        const auto a = tone ((int) kSr, 0, { { (int) kSr / 2, peak } });
        CaptureChunk c;
        c.pre .setSize (1, (int) kSr);
        c.post.setSize (1, (int) kSr);
        c.pre .copyFrom (0, 0, a.pre.data(),  (int) kSr);
        c.post.copyFrom (0, 0, a.post.data(), (int) kSr);
        c.n = (int) kSr;
        c.elapsed = (uint64_t) kSr;
        v.consumeCapture (c);
    };
    auto shownPeak = [&] { const auto s = v.shownForTest (true); return s.empty() ? 0.0f : s[(size_t) argMaxAbs (s)]; };

    feed (0.5f);
    v.update();
    REQUIRE (shownPeak() == doctest::Approx (0.5f));
    feed (0.7f);
    nowMs += pns::LoudestMoment::kRefreshMs - 1.0;
    v.update();
    CHECK (shownPeak() == doctest::Approx (0.5f));   // not yet
    nowMs += 1.0;
    v.update();
    CHECK (shownPeak() == doctest::Approx (0.7f));
}

#if ! JUCE_DEBUG   // the empty clock is a jassert in a debug build
TEST_CASE ("Waveform (#103): given no clock, the view runs on the real one instead of failing in its timer")
{
    P p;
    p.setRateAndBufferSizeDetails (kSr, 512);
    p.prepareToPlay (kSr, 512);
    V v (p, V::Clock {});
    v.setSize (1264, 520);
    v.setVisible (true);
    v.setLagSamples (0, true);
    const auto a = tone ((int) kSr, 0, { { (int) kSr / 2, 0.5f } });
    CaptureChunk c;
    c.pre .setSize (1, (int) kSr);
    c.post.setSize (1, (int) kSr);
    c.pre .copyFrom (0, 0, a.pre.data(),  (int) kSr);
    c.post.copyFrom (0, 0, a.post.data(), (int) kSr);
    c.n = (int) kSr;
    c.elapsed = (uint64_t) kSr;
    v.consumeCapture (c);
    CHECK_NOTHROW (v.update());
    CHECK (v.hasSnapshot());
}
#endif

TEST_CASE ("Waveform (#103): a new window length shows the same moment, frozen or not, after any silence")
{
    // Munger: freeze, stop, wait past the look-back, then zoom: the picture stayed.
    for (const bool frozen : { true, false })
    {
        CAPTURE (frozen);
        ViewRig r;
        auto a = tone ((int) kSr, 0, { { (int) kSr / 2, 0.5f } });
        r.feed (a.pre, a.post);
        r.v->update();
        REQUIRE (r.v->hasSnapshot());
        if (frozen) click (r.v->freezeButtonForTest());
        std::vector<float> quiet ((size_t) (3 * kSr), 0.0f);   // 3 s: past the look-back, and the ring
        r.feed (quiet, quiet);
        r.v->update();
        for (const int w : { 2, 0, 1 })
        {
            CAPTURE (w);
            click (r.v->windowButtonForTest (w));
            r.v->update();
            REQUIRE (r.v->hasSnapshot());
            const auto post = r.v->shownForTest (true);
            CHECK ((int) post.size() == (int) std::lround (kSr * V::kWindowsMs[w] / 1000.0));
            CHECK (post[(size_t) argMaxAbs (post)] == doctest::Approx (0.5f));
            CHECK (argMaxAbs (post) == (int) post.size() / 2);
            CHECK (r.v->summary().heroValue == juce::String (juce::Decibels::gainToDecibels (0.5f), 1));
        }
        CHECK (r.v->isFrozen() == frozen);
        CHECK (r.v->isHeldFromEarlier() == ! frozen);   // and it says it is from earlier
    }
}

TEST_CASE ("Waveform (#103): no picture until the plugin's delay is known, and none off the tab on show")
{
    ViewRig r;
    r.v->setLagSamples (0, false);
    auto a = tone ((int) kSr, 0, { { (int) kSr / 2, 0.5f } });
    r.feed (a.pre, a.post);
    r.v->update();
    CHECK_FALSE (r.v->hasSnapshot());
    CHECK (r.v->summary().text == "Lining up Pre and Post first");
    r.v->setLagSamples (0, true);
    r.v->setVisible (false);
    r.v->update();
    CHECK_FALSE (r.v->hasSnapshot());
    r.v->setVisible (true);
    r.v->update();
    CHECK (r.v->hasSnapshot());
}

TEST_CASE ("Waveform (#103): a new sample rate starts again: no moment cut at the wrong rate")
{
    ViewRig r;
    auto a = tone ((int) kSr, 0, { { (int) kSr / 2, 0.5f } });
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());
    r.p.setRateAndBufferSizeDetails (2 * kSr, 512);
    r.feed ({ 0.0f }, { 0.0f });
    CHECK_FALSE (r.v->hasSnapshot());
}

TEST_CASE ("Waveform (#103): audio lost to a stall goes in as silence, so Pre stays lined up with Post")
{
    ViewRig r;
    constexpr int kLag = 400, kBurst = 24000;
    r.v->setLagSamples (kLag, true);
    auto a = tone (2 * (int) kSr, kLag, { { kBurst, 0.6f } });   // Pre's burst at kBurst, Post's kLag later
    // A stall loses 200 samples between the two: they must still count.
    const size_t cut = kBurst + 100, resume = kBurst + 300;
    r.feed ({ a.pre.begin(), a.pre.begin() + (std::ptrdiff_t) cut }, { a.post.begin(), a.post.begin() + (std::ptrdiff_t) cut });
    CaptureChunk c;
    const int n = 512;
    c.pre.setSize (1, n); c.post.setSize (1, n);
    c.pre .copyFrom (0, 0, a.pre.data()  + resume, n);
    c.post.copyFrom (0, 0, a.post.data() + resume, n);
    c.n = n; c.elapsed = (uint64_t) n + (resume - cut);
    r.v->consumeCapture (c);
    r.feed ({ a.pre.begin() + (std::ptrdiff_t) (resume + n), a.pre.end() }, { a.post.begin() + (std::ptrdiff_t) (resume + n), a.post.end() });
    r.v->update();
    const auto pre = r.v->shownForTest (false), post = r.v->shownForTest (true);
    REQUIRE (! post.empty());
    CHECK (argMaxAbs (post) == (int) post.size() / 2);
    CHECK (argMaxAbs (pre)  == (int) pre.size() / 2);
}

TEST_CASE ("Waveform (#103): a one-sample click is drawn, at 100 ms in the smallest window")
{
    ViewRig r;
    r.v->setSize (944, 400);
    const int n = (int) (kSr * 0.1);
    std::vector<float> pre ((size_t) n, 0.0f), post ((size_t) n, 0.0f);
    // A few samples apart, so at least one falls inside a column, not on its edge.
    for (const int at : { n / 2 + 2, n / 2 + 103, n / 2 + 251 })
        post[(size_t) at] = pre[(size_t) at] = 0.9f;
    click (r.v->levelButtonForTest (1));
    r.v->setSnapshotForTest (pre, post);
    const auto st = scope::theme::plotStyle();
    const auto img = r.v->createComponentSnapshot (r.v->getLocalBounds());
    const auto pr = r.v->plotRectForTest().toNearestInt();
    const int top = juce::roundToInt (r.v->yForTest (0.85f));
    // Each click reaches its height: post-coloured pixels near the top, three separate times.
    int clicks = 0;
    bool inRun = false;
    for (int x = pr.getX(); x < pr.getRight(); ++x)
    {
        bool lit = false;
        for (int y = top - 3; y <= top + 3; ++y)
            lit = lit || towards (img.getPixelAt (x, y), st.post, st.well);
        if (lit && ! inRun) ++clicks;
        inRun = lit;
    }
    CHECK (clicks == 3);
}

TEST_CASE ("Waveform (#103): the plot draws in Scope's plot style, with the output's peak marked")
{
    ViewRig r;
    const auto st = scope::theme::plotStyle();
    clippedSnapshot (*r.v, 0.5f);
    click (r.v->levelButtonForTest (1));   // as played: the ceiling at its real height
    REQUIRE_FALSE (r.v->matchesLevels());
    const auto img = r.v->createComponentSnapshot (r.v->getLocalBounds());
    const auto pr = r.v->plotRectForTest().toNearestInt();

    CHECK (countNear (img, st.post, pr) > 200);
    CHECK (countNear (img, st.pre,  pr) > 50);
    // The dashed ceiling lines, at +-0.5, cross the whole well.
    for (const float s : { 1.0f, -1.0f })
    {
        const int y = (int) std::floor (r.v->yForTest (s * 0.5f));
        int dashes = 0;
        for (int x = pr.getX() + 4; x < pr.getRight() - 4; ++x)
            dashes += towards (img.getPixelAt (x, y), st.ceiling, st.well) ? 1 : 0;
        CAPTURE (s);
        CHECK (dashes > pr.getWidth() / 5);
    }
    // Nothing of the old 1.x look.
    CHECK (countNear (img, PnsTheme::kBgDark, img.getBounds(), 0) == 0);
    // No stray stroke between the two lines (a dashed path's sub-paths are not joined).
    // Traces held at +0.5, so nothing but a stray stroke could cross +-0.25.
    const int n = (int) (kSr * r.v->windowMs() / 1000.0);
    r.v->setSnapshotForTest (std::vector<float> ((size_t) n, 0.5f), std::vector<float> ((size_t) n, 0.5f));
    // (JUCE joins them for some dash phases only, so at several widths.)
    for (const int w : { 944, 1000, 1100, 1264, 1600, 2544 })
    {
        CAPTURE (w);
        r.v->setSize (w, 520);
        const auto flat = r.v->createComponentSnapshot (r.v->getLocalBounds());
        const auto wr = r.v->plotRectForTest().toNearestInt();
        int stray = 0;
        for (const float v : { 0.25f, -0.25f })
            for (int x = wr.getX() + 4; x < wr.getRight() - 4; ++x)
                for (int dy = -2; dy <= 2; ++dy)
                    stray += towards (flat.getPixelAt (x, juce::roundToInt (r.v->yForTest (v)) + dy), st.ceiling, st.well) ? 1 : 0;
        CHECK (stray == 0);
    }
}

TEST_CASE ("Waveform (#103): no grid line at the well's edges: its rounded corners stay round, nothing outside it")
{
    ViewRig r;
    const auto st = scope::theme::plotStyle();
    clippedSnapshot (*r.v, 0.5f);
    const auto img = r.v->createComponentSnapshot (r.v->getLocalBounds());
    const auto pr = r.v->plotRectForTest().toNearestInt();
    // Just outside the right and bottom edges: the window's background, all along.
    int off = 0;
    for (int y = pr.getY() + 12; y < pr.getBottom() - 12; ++y)
        off += img.getPixelAt (pr.getRight(), y) != st.background ? 1 : 0;
    for (int x = pr.getX() + 12; x < pr.getRight() - 12; ++x)
        off += img.getPixelAt (x, pr.getBottom()) != st.background ? 1 : 0;
    CHECK (off == 0);
    // The four corner pixels are cut by the rounding.
    for (auto c : { pr.getTopLeft(), pr.getTopRight() - juce::Point<int> (1, 0),
                    pr.getBottomLeft() - juce::Point<int> (0, 1), pr.getBottomRight() - juce::Point<int> (1, 1) })
    {
        CAPTURE (c.toString());
        CHECK (img.getPixelAt (c.x, c.y) == st.background);
    }
    // The edge ticks keep their labels: something is drawn left of the top edge.
    int label = 0;
    for (int y = pr.getY() - 7; y <= pr.getY() + 7; ++y)
        for (int x = pr.getX() - 30; x < pr.getX() - 4; ++x)
            label += img.getPixelAt (x, y) != st.background ? 1 : 0;
    CHECK (label > 0);
}

TEST_CASE ("Waveform (#103): level-matched, Post is drawn at Pre's loudness and so is its peak line")
{
    ViewRig r;
    clippedSnapshot (*r.v, 0.4f);
    REQUIRE (r.v->matchesLevels());
    const float g = r.v->postGainForTest();
    CHECK (g > 1.0f);
    click (r.v->levelButtonForTest (1));
    CHECK (r.v->postGainForTest() == 1.0f);
    // The number stays the real peak either way.
    CHECK (r.v->summary().heroValue == juce::String (juce::Decibels::gainToDecibels (0.4f), 1));
}

TEST_CASE ("Waveform (#103): the verdicts keep today's wording")
{
    ViewRig r;
    CHECK (r.v->summary().text == PnsNames::kOscIdle);
    clippedSnapshot (*r.v, 0.4f);
    CHECK (r.v->summary().text.startsWith ("Flat tops  -  hard clipping squares off the peaks"));
    clippedSnapshot (*r.v, 1.0f);   // no clipping under 1: the same shape, louder or not
    CHECK (r.v->summary().text.startsWith ("Shape unchanged"));
}

TEST_CASE ("Waveform (#103): the toolbar is the TEST tabs' row, in the frame's look")
{
    ScopeRig r;
    auto& v = r.open();
    auto& laf = r.e->frameForTest()->controlsLookForTest();
    CHECK (V::kSegmentH == tk::size::segmentHeight);
    CHECK (V::kControlH == tk::size::controlHeight);
    std::vector<juce::TextButton*> segs;
    for (int i = 0; i < V::kNumWindows; ++i) segs.push_back (&v.windowButtonForTest (i));
    for (int i = 0; i < 2; ++i)              segs.push_back (&v.levelButtonForTest (i));
    const auto mid = v.freezeButtonForTest().getBounds().getCentreY();
    for (auto* b : segs)
    {
        CAPTURE (b->getButtonText());
        CHECK (&b->getLookAndFeel() == &laf);
        CHECK (b->getHeight() == tk::size::segmentHeight);
        CHECK (b->getBounds().getCentreY() == mid);
        CHECK (b->getRadioGroupId() != 0);
        // The label fits its segment, with room either side.
        const auto font = laf.getTextButtonFont (*b, b->getHeight());
        juce::GlyphArrangement ga;
        ga.addLineOfText (font, b->getButtonText(), 0.0f, 0.0f);
        CHECK (ga.getBoundingBox (0, -1, true).getWidth() + 12.0f <= (float) b->getWidth());
    }
    // The window's segments are one joined group, as are the levels'.
    for (int i = 0; i + 1 < V::kNumWindows; ++i)
        CHECK (v.windowButtonForTest (i).getRight() == v.windowButtonForTest (i + 1).getX());
    CHECK (v.levelButtonForTest (0).getRight() == v.levelButtonForTest (1).getX());
    CHECK (v.freezeButtonForTest().getHeight() == tk::size::controlHeight);

    // Freeze sits where Distortion's Store button does, and the plot starts at the same height.
    auto& c = r.e->frameForTest()->contentForTest();
    r.e->frameForTest()->tabForTest (PostTabIds::TabThd).onClick();
    // In the content's coordinates: Distortion's is its Store button, inside its slots control.
    auto inContent = [&c] (juce::Component& b) { return c.getLocalArea (&b, b.getLocalBounds()); };
    const auto distFreeze = inContent (c.thdView().freezeButtonForTest());
    const float distTop = c.thdView().plotRectForTest().getY();
    r.e->frameForTest()->tabForTest (PostTabIds::TabOscilloscope).onClick();
    // Same place at the row's right end; Distortion's says "+ Store curve", so it's wider.
    const auto waveFreeze = inContent (v.freezeButtonForTest());
    CHECK (waveFreeze.getRight() == distFreeze.getRight());
    CHECK (waveFreeze.getY() == distFreeze.getY());
    CHECK (waveFreeze.getHeight() == distFreeze.getHeight());
    CHECK (v.plotAreaForTest().getY() == distTop);
}

TEST_CASE ("Waveform (#103): the plot and toolbar fit the window at its smallest and largest")
{
    ScopeRig r;
    auto& v = r.open();
    clippedSnapshot (v, 0.5f);
    for (auto size : { juce::Point<int> (960, 600), juce::Point<int> (1280, 800), juce::Point<int> (2560, 1600) })
    {
        CAPTURE (size.x);
        r.e->setSize (size.x, size.y);
        const auto vb = v.getLocalBounds().toFloat();
        CHECK (vb.contains (v.plotRectForTest()));
        CHECK (v.plotRectForTest().getHeight() > 200.0f);
        // The toolbar doesn't run into the frame's delay note at the row's left.
        CHECK (v.levelButtonForTest (0).getX() > v.getWidth() / 3);
        for (auto* b : { &v.levelButtonForTest (0), &v.freezeButtonForTest() })
            CHECK (v.getLocalBounds().contains (b->getBounds()));
    }
}

TEST_CASE ("Waveform (#103): the window and level matching survive save and reopen; Freeze does not")
{
    juce::MemoryBlock blob;
    {
        ScopeRig a;
        auto& v = a.open();
        click (v.windowButtonForTest (0));
        click (v.levelButtonForTest (1));
        click (v.freezeButtonForTest());
        REQUIRE (v.windowMs() == 5);
        REQUIRE (v.isFrozen());
        a.e.reset();   // closing the editor hands its state to the processor
        a.p.getStateInformation (blob);
    }
    ScopeRig b;
    b.p.setStateInformation (blob.getData(), (int) blob.getSize());
    auto& v = b.open();
    CHECK (v.windowMs() == 5);
    CHECK_FALSE (v.matchesLevels());
    CHECK_FALSE (v.isFrozen());
    CHECK (v.windowButtonForTest (0).getToggleState());
    CHECK (v.levelButtonForTest (1).getToggleState());
}

TEST_CASE ("Waveform (#103): a project saved with the old settings pill keeps its choice")
{
    ViewRig r;
    juce::ValueTree t ("Waveform");
    t.setProperty ("opt_Zoom", "10 ms", nullptr);
    t.setProperty ("opt_Levels", "As played", nullptr);
    t.setProperty ("opt_Update", "Hold", nullptr);
    r.v->loadState (t);
    CHECK (r.v->windowMs() == 5);
    CHECK_FALSE (r.v->matchesLevels());
    CHECK_FALSE (r.v->isFrozen());
    t.setProperty ("opt_Zoom", "50 ms", nullptr);
    r.v->loadState (t);
    CHECK (r.v->windowMs() == 20);
    t.setProperty ("opt_Zoom", "nonsense", nullptr);
    r.v->loadState (t);
    CHECK (r.v->windowMs() == 20);
}

TEST_CASE ("Waveform (#103): render the Scope tab for a look (PNS_RENDER_DIR)")
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("PNS_RENDER_DIR", {});
    if (dir.isEmpty()) return;
    ScopeRig r;
    auto& v = r.open();
    r.e->setSize (1280, 800);
    clippedSnapshot (v, 0.5f);
    const auto img = r.e->createComponentSnapshot (r.e->getLocalBounds());
    juce::FileOutputStream out (juce::File (dir).getChildFile ("waveform.png"));
    if (out.openedOk()) { out.setPosition (0); out.truncate(); juce::PNGImageFormat().writeImageToStream (img, out); }
}


// A closed gate: Pre a 0.3 tone with its loudest burst (0.8) 1 s back, Post at zero.
Audio closedGate (int lag)
{
    auto a = tone ((int) (kSr * 3.0), lag, { { (int) (kSr * 2.0), 0.8f } }, 0.3f);
    std::fill (a.post.begin(), a.post.end(), 0.0f);
    return a;
}

void checkInputMoment (V& v)
{
    const auto pre = v.shownForTest (false), post = v.shownForTest (true);
    const int n = (int) (kSr * v.windowMs() / 1000.0);
    REQUIRE ((int) pre.size() == n);
    // Pre's burst in the middle, as Post's would be; Post flat at zero.
    CHECK (argMaxAbs (pre) == n / 2);
    CHECK (pre[(size_t) (n / 2)] == doctest::Approx (0.8f));
    CHECK (std::all_of (post.begin(), post.end(), [] (float x) { return x == 0.0f; }));
    // It says why there is no output trace, and what it shows instead.
    const auto s = v.summary();
    CHECK (s.text.startsWith ("Silent output  -  under -54 dBFS while the input peaks at -1.9 dBFS"));
    CHECK (s.heroLabel == "Output peak");
    CHECK (v.titleTechForTest().contains ("the output is silent"));
}

// The next update() looks again: past the refresh interval.
void nextTick (V& v)
{
    click (v.freezeButtonForTest());
    click (v.freezeButtonForTest());
}

TEST_CASE ("Waveform (#135): a plugin that silences a loud input shows the input's loudest moment, and says the output is silent")
{
    ViewRig r;
    constexpr int kLag = 300;
    r.v->setLagSamples (kLag, true);
    const auto a = closedGate (kLag);
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());
    checkInputMoment (*r.v);
}

TEST_CASE ("Waveform (#135): silent from the start, so no delay is ever found: the input's moment all the same")
{
    ViewRig r;
    r.v->setLagSamples (0, false);   // a mute: the delay can't be found
    const auto a = closedGate (0);
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());
    checkInputMoment (*r.v);
}

TEST_CASE ("Waveform (#135): with audio out and the delay unknown, it still waits for the delay")
{
    ViewRig r;
    r.v->setLagSamples (0, false);
    const auto b = tone ((int) (kSr * 3.0), 0, { { (int) (kSr * 2.0), 0.8f } });
    r.feed (b.pre, b.post);
    r.v->update();
    CHECK_FALSE (r.v->hasSnapshot());
    CHECK (r.v->summary().text == "Lining up Pre and Post first");
}

TEST_CASE ("Waveform (#135): the gate closing replaces a loud picture; a quiet input turned down a little keeps it")
{
    ViewRig r;
    const int second = (int) kSr;
    const auto a = tone (second, 0, { { second / 2, 0.5f } });
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());
    const auto first = r.v->shownForTest (true);

    // A -50 dBFS input, Post 4 dB down (under the silence level): not a
    // silenced loud input, so the last picture stays.
    std::vector<float> in ((size_t) (2 * second), 0.003f), out ((size_t) (2 * second), 0.0019f);
    r.feed (in, out);
    nextTick (*r.v);
    r.v->update();
    CHECK (r.v->shownForTest (true) == first);
    CHECK_FALSE (r.v->summary().text.startsWith ("Silent output"));

    // The gate closes on a loud input: its moment replaces the picture.
    const auto g = closedGate (0);
    r.feed (g.pre, g.post);
    nextTick (*r.v);
    r.v->update();
    checkInputMoment (*r.v);
}

// One block through the processor at `level` on both raw channels.
void rawOutput (P& p, float level)
{
    p.setTestPreActive (true);
    juce::AudioBuffer<float> pre (2, 4800), post (2, 4800);
    for (int i = 0; i < 4800; ++i)
        for (int c = 0; c < 2; ++c) { pre.setSample (c, i, level); post.setSample (c, i, level); }
    p.injectProgramBlock (pre, post);
}

TEST_CASE ("Waveform (#135): an empty analysis channel while the plugin plays is not a silent output, gaps and all")
{
    ViewRig r;
    const auto a = closedGate (0);
    r.feed (a.pre, a.post);
    // The plugin's output has audio on its raw channels (Side of mono music is empty).
    rawOutput (r.p, 0.25f);
    REQUIRE (r.p.getPostInputDb() > -30.0f);
    r.v->update();
    CHECK_FALSE (r.v->hasSnapshot());
    CHECK_FALSE (r.v->summary().text.startsWith ("Silent output"));
    // A gap between notes: the last block is silent, but the output played
    // within the look-back, so it still isn't a silent output.
    rawOutput (r.p, 0.0f);
    REQUIRE (r.p.getPostInputDb() < -100.0f);
    nextTick (*r.v);
    r.v->update();
    CHECK_FALSE (r.v->hasSnapshot());
}

TEST_CASE ("Waveform (#135): unmuted before the delay is found, the silent moment gives way to lining up")
{
    ViewRig r;
    r.v->setLagSamples (0, false);
    const auto a = closedGate (0);
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());
    // The plugin plays again; the delay isn't known yet.
    const auto b = tone ((int) (kSr * 3.0), 0, { { (int) (kSr * 2.0), 0.8f } });
    r.feed (b.pre, b.post);
    nextTick (*r.v);
    r.v->update();
    CHECK_FALSE (r.v->hasSnapshot());
    CHECK (r.v->summary().text == "Lining up Pre and Post first");
}

TEST_CASE ("Waveform (#135): a silenced output's residue is drawn as played, not matched to the input's loudness")
{
    ViewRig r;
    auto a = closedGate (0);
    for (size_t i = 0; i < a.post.size(); ++i) a.post[i] = (i % 2 == 0 ? 0.0005f : -0.0005f);   // -66 dBFS
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());
    REQUIRE (r.v->matchesLevels());
    CHECK (r.v->summary().text.startsWith ("Silent output"));
    CHECK (r.v->postGainForTest() == 1.0f);
}

TEST_CASE ("Waveform (#138): a runaway level from the plugin is not the peak, and diagnoses no clipping")
{
    ViewRig r;
    const int total = (int) (kSr * 3.0);
    auto a = tone (total, 0, { { (int) (kSr * 2.2), 0.6f } });
    a.post[(size_t) (kSr * 2.5)] = 1.0e6f;   // the plugin runs away for a sample
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());
    const auto post = r.v->shownForTest (true);
    CHECK (post[(size_t) argMaxAbs (post)] == doctest::Approx (0.6f));
    const auto s = r.v->summary();
    CHECK (s.heroValue == juce::String (juce::Decibels::gainToDecibels (0.6f), 1));
    CHECK_FALSE (s.text.containsIgnoreCase ("clipping"));
}

// The curve (#68): out of the plugin against into it, sample by sample, Pre
// lined up by the plugin's delay from the existing alignment.
namespace
{
// A 200 Hz tone through f, the output `lag` samples late.
Audio shaped (int samples, int lag, float level, float (*f) (float))
{
    Audio a { std::vector<float> ((size_t) samples, 0.0f), std::vector<float> ((size_t) samples, 0.0f) };
    for (int i = 0; i < samples; ++i)
        a.pre[(size_t) i] = level * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 200.0 * i / kSr);
    for (int i = lag; i < samples; ++i)
        a.post[(size_t) i] = f (a.pre[(size_t) (i - lag)]);
    return a;
}
float unity (float x) { return x; }
float saturate (float x) { return std::tanh (3.0f * x); }

double worstFrom (const std::vector<pns::waveshaper::Point>& pts, float (*f) (float))
{
    double worst = 0.0;
    for (const auto& p : pts) worst = std::max (worst, (double) std::abs (p.out - f (p.in)));
    return worst;
}

void showCurve (V& v) { click (v.displayButtonForTest (1)); }

// A gate closed on a loud input: the output silent throughout.
Audio closedGateCurve()
{
    auto a = shaped ((int) (kSr * 1.0), 0, 0.5f, unity);
    std::fill (a.post.begin(), a.post.end(), 0.0f);
    return a;
}
} // namespace

TEST_CASE ("Waveform curve (#68): a tanh saturator draws tanh within 1 %, paired by the plugin's delay")
{
    ViewRig r;
    constexpr int kLag = 300;
    r.v->setLagSamples (kLag, true);   // as the LagTracker reports it
    const auto a = shaped ((int) (kSr * 1.0), kLag, 0.8f, saturate);
    r.feed (a.pre, a.post);
    r.v->update();
    showCurve (*r.v);
    REQUIRE (r.v->display() == V::Display::Curve);
    REQUIRE (r.v->curveReady());
    CHECK (r.v->curveMessage().isEmpty());
    const double fullScale = std::tanh (3.0 * 0.8);
    CHECK (worstFrom (r.v->curvePoints(), saturate) / fullScale <= 0.01);
}

// How many of the curve's dots the note's box covers.
long hiddenByNote (const OscilloscopeView& v)
{
    const auto box = v.noteBoxForTest();
    long n = 0;
    for (const auto& p : v.curvePoints()) n += box.contains (v.curveDotForTest (p)) ? 1 : 0;
    return n;
}

TEST_CASE ("Waveform curve (#68): the delay comes from the alignment, checked on the moment itself")
{
    constexpr int kLag = 300;
    const auto a = shaped ((int) (kSr * 1.0), kLag, 0.8f, saturate);
    SUBCASE ("found 10 samples off (the plugin's delay changed since): paired as found, and it says where it pairs thinner")
    {
        ViewRig r;
        r.v->setLagSamples (kLag - 10, true);
        r.feed (a.pre, a.post);
        r.v->update();
        showCurve (*r.v);
        REQUIRE (r.v->curveReady());
        CHECK (worstFrom (r.v->curvePoints(), saturate) / std::tanh (3.0 * 0.8) > 0.01);   // the pairing isn't moved
        CHECK (r.v->thinnerTrimForTest() == 10);
        CHECK (r.v->curveNote().contains ("trim +10"));
        CHECK (r.v->curveNote().endsWith (PnsNames::kCurveThinnerWhy));
        CHECK (hiddenByNote (*r.v) == 0);   // in a corner the curve doesn't cross
        // Trimmed there, the curve is the saturator's and the note goes.
        r.v->trimSliderForTest().setValue (10.0, juce::sendNotificationSync);
        CHECK (worstFrom (r.v->curvePoints(), saturate) / std::tanh (3.0 * 0.8) <= 0.01);
        CHECK (r.v->curveNote().isEmpty());
    }
    SUBCASE ("found past the check's reach: paired as found, and nothing suggested")
    {
        // Noise, not a tone: a tone repeats, and a period's shift pairs it just as well.
        ViewRig r;
        Audio b { std::vector<float> (a.pre.size()), std::vector<float> (a.pre.size(), 0.0f) };
        unsigned seed = 5u;
        for (auto& x : b.pre) { seed = seed * 1664525u + 1013904223u; x = 0.6f * ((float) ((seed >> 8) & 0xffff) / 32768.0f - 1.0f); }
        for (size_t i = (size_t) kLag; i < b.pre.size(); ++i) b.post[i] = saturate (b.pre[i - (size_t) kLag]);
        r.v->setLagSamples (0, true);
        r.feed (b.pre, b.post);
        r.v->update();
        showCurve (*r.v);
        CHECK (r.v->thinnerTrimForTest() == 0);
        CHECK (r.v->curveNote().isEmpty());
    }
    SUBCASE ("a plugin that flips polarity is checked the same, and drawn falling")
    {
        ViewRig r;
        Audio b = a;
        for (auto& y : b.post) y = -y;
        r.v->setLagSamples (kLag - 7, true);
        r.feed (b.pre, b.post);
        r.v->update();
        showCurve (*r.v);
        REQUIRE (r.v->curveReady());
        CHECK (r.v->thinnerTrimForTest() == 7);
        CHECK (hiddenByNote (*r.v) == 0);   // a falling curve: the other corners
        // A trim set two short of it: the note weighs it against the trim, not the plugin.
        r.v->trimSliderForTest().setValue (5.0, juce::sendNotificationSync);
        CHECK (r.v->thinnerTrimForTest() == 7);
        CHECK (r.v->curveNote() == juce::String (PnsNames::kCurveThinnerAt) + "+7" + PnsNames::kCurveThinnerThanSet);
        r.v->trimSliderForTest().setValue (7.0, juce::sendNotificationSync);
        CHECK (worstFrom (r.v->curvePoints(), [] (float x) { return -std::tanh (3.0f * x); }) / std::tanh (3.0 * 0.8) <= 0.01);
    }
}

TEST_CASE ("Waveform curve (#68): a filter's loop is drawn as a loop, with nothing suggested")
{
    ViewRig r;
    constexpr int kLag = 64;
    Audio b { std::vector<float> ((size_t) kSr), std::vector<float> ((size_t) kSr, 0.0f) };
    unsigned seed = 9u;
    for (auto& x : b.pre) { seed = seed * 1664525u + 1013904223u; x = 0.6f * ((float) ((seed >> 8) & 0xffff) / 32768.0f - 1.0f); }
    float y = 0.0f;
    for (size_t i = (size_t) kLag; i < b.pre.size(); ++i) b.post[i] = y += 0.2f * (b.pre[i - (size_t) kLag] - y);
    r.v->setLagSamples (kLag, true);
    r.feed (b.pre, b.post);
    r.v->update();
    showCurve (*r.v);
    REQUIRE (r.v->curveReady());
    CHECK (r.v->thinnerTrimForTest() == 0);
    CHECK (r.v->curveNote().isEmpty());
    CHECK (worstFrom (r.v->curvePoints(), unity) > 0.1);   // spread, as memory draws
}

TEST_CASE ("Waveform curve (#68): a plugin that changes nothing draws a straight 45-degree line")
{
    ViewRig r;
    constexpr int kLag = 64;
    r.v->setLagSamples (kLag, true);
    const auto a = shaped ((int) (kSr * 1.0), kLag, 0.8f, unity);
    r.feed (a.pre, a.post);
    r.v->update();
    showCurve (*r.v);
    REQUIRE (r.v->curveReady());
    // The plot is square, so equal steps in and out are equal in pixels.
    const auto pr = r.v->curvePlotRectForTest();
    CHECK (pr.getWidth() == doctest::Approx (pr.getHeight()).epsilon (0.01));
    CHECK (pr.getWidth() > 200.0f);
    const auto lo = r.v->curveDotForTest ({ -0.5f, -0.5f }), hi = r.v->curveDotForTest ({ 0.5f, 0.5f });
    CHECK (std::abs (hi.x - lo.x) == doctest::Approx (std::abs (hi.y - lo.y)).epsilon (0.01));
    // Every point on that line.
    for (const auto& p : r.v->curvePoints()) CHECK (p.out == doctest::Approx (p.in).epsilon (1.0e-6));
    // And it is drawn: Post's colour along the diagonal of the image.
    juce::Image img (juce::Image::RGB, r.v->getWidth(), r.v->getHeight(), true);
    {
        juce::Graphics g (img);
        r.v->paintEntireComponent (g, false);
    }
    const auto post = scope::theme::plotStyle().post;
    int onLine = 0;
    for (float s = -0.7f; s <= 0.7f; s += 0.1f)
    {
        const auto c = r.v->curveDotForTest ({ s, s });
        onLine += countNear (img, post, juce::Rectangle<int> ((int) c.x - 2, (int) c.y - 2, 5, 5), 40) > 0 ? 1 : 0;
    }
    CHECK (onLine >= 13);
}

TEST_CASE ("Waveform curve (#68): until the plugin's delay is confirmed it says so, and draws nothing")
{
    ViewRig r;
    r.v->setLagSamples (0, false);
    const auto a = shaped ((int) (kSr * 2.0), 300, 0.8f, saturate);
    const std::vector<float> pre1 (a.pre.begin(), a.pre.begin() + (std::ptrdiff_t) kSr), post1 (a.post.begin(), a.post.begin() + (std::ptrdiff_t) kSr);
    const std::vector<float> pre2 (a.pre.begin() + (std::ptrdiff_t) kSr, a.pre.end()), post2 (a.post.begin() + (std::ptrdiff_t) kSr, a.post.end());
    r.feed (pre1, post1);
    r.v->update();
    showCurve (*r.v);
    CHECK_FALSE (r.v->curveReady());
    CHECK (r.v->curveMessage() == PnsNames::kCurveWaiting);
    // A kept delay being confirmed (a reopened window): the time view uses it, the curve doesn't.
    r.v->setLagSamples (300, true, false);
    r.v->update();
    CHECK (r.v->hasSnapshot());
    CHECK_FALSE (r.v->curveReady());
    CHECK (r.v->curveMessage() == PnsNames::kCurveWaiting);
    // Confirmed: audio heard before then isn't paired with it...
    r.v->setLagSamples (300, true, true);
    r.v->update();
    CHECK_FALSE (r.v->curveReady());
    // ...audio heard since is.
    r.feed (pre2, post2);
    r.v->rescanNowForTest();
    r.v->update();
    CHECK (r.v->curveReady());
    CHECK (r.v->curveMessage().isEmpty());
}

TEST_CASE ("Waveform curve (#68): a silenced output says so, as the time view and the headline do")
{
    ViewRig r;
    r.v->setLagSamples (0, false);   // a mute: the delay can't be found
    showCurve (*r.v);
    const auto a = closedGateCurve();
    r.feed (a.pre, a.post);
    r.v->update();
    REQUIRE (r.v->hasSnapshot());
    CHECK_FALSE (r.v->curveReady());
    CHECK (r.v->curveMessage() == PnsNames::kCurveSilent);
}

TEST_CASE ("Waveform curve (#68): output past full scale widens the axes instead of drawing a clip")
{
    ViewRig r;
    constexpr int kLag = 64;
    const auto a = shaped ((int) (kSr * 1.0), kLag, 0.7f, [] (float x) { return 2.0f * x; });   // +6 dB, clean
    r.v->setLagSamples (kLag, true);
    r.feed (a.pre, a.post);
    r.v->update();
    showCurve (*r.v);
    REQUIRE (r.v->curveReady());
    CHECK (r.v->curveRangeForTest() == 2.0f);
    // 1.4 out is drawn above 1.0 out, inside the plot: not pinned to its edge.
    const auto top = r.v->curveDotForTest ({ 0.7f, 1.4f }), unit = r.v->curveDotForTest ({ 0.5f, 1.0f });
    CHECK (top.y < unit.y - 20.0f);
    CHECK (r.v->curvePlotRectForTest().contains (top));
}

TEST_CASE ("Waveform curve (#68): nothing is paired across audio lost to a stall")
{
    ViewRig r;
    constexpr int kLag = 300;
    r.v->setLagSamples (kLag, true);
    showCurve (*r.v);
    auto a = shaped ((int) (kSr * 1.0), kLag, 0.5f, saturate);
    // The loudest moment right before the stall: its window would reach the silence put in.
    a.pre[(size_t) (a.pre.size() - 1 - kLag)] = 0.9f;
    a.post[a.post.size() - 1] = saturate (0.9f);
    r.feed (a.pre, a.post);
    CaptureChunk gap;   // 0.1 s lost, then this chunk
    gap.pre.setSize (1, 512);
    gap.post.setSize (1, 512);
    gap.pre.clear();
    gap.post.clear();
    gap.n = 512;
    gap.elapsed = 512 + 4800;
    r.v->consumeCapture (gap);
    const auto b = shaped ((int) (kSr * 0.5), kLag, 0.5f, saturate);
    r.feed (b.pre, b.post);
    r.v->rescanNowForTest();
    r.v->update();
    REQUIRE (r.v->curveReady());
    CHECK (worstFrom (r.v->curvePoints(), saturate) < 0.01);
}

TEST_CASE ("Waveform curve (#68): before any audio it asks for some, as over time")
{
    ViewRig r;
    showCurve (*r.v);
    CHECK (r.v->curveMessage() == PnsNames::kOscIdle);
}

TEST_CASE ("Waveform curve (#68): the trim moves the pairing, and the window chosen sets the samples")
{
    ViewRig r;
    constexpr int kLag = 300;
    r.v->setLagSamples (kLag - 3, true);   // a delay found 3 samples short
    const auto a = shaped ((int) (kSr * 1.0), kLag, 0.8f, unity);
    r.feed (a.pre, a.post);
    r.v->update();
    showCurve (*r.v);
    REQUIRE (r.v->curveReady());
    CHECK (worstFrom (r.v->curvePoints(), unity) > 0.01);
    r.v->trimSliderForTest().setValue (3.0, juce::sendNotificationSync);   // as a click on its buttons does
    CHECK (r.v->trim() == 3);
    CHECK (worstFrom (r.v->curvePoints(), unity) < 1.0e-5);
    // A shorter window: fewer samples paired.
    const auto longer = r.v->curvePoints().size();
    click (r.v->windowButtonForTest (0));
    CHECK (r.v->curvePoints().size() < longer);
}

TEST_CASE ("Waveform curve (#68): the toolbar swaps the levels for the trim, in the same row and look")
{
    ScopeRig r;
    auto& v = r.open();
    auto& laf = r.e->frameForTest()->controlsLookForTest();
    for (auto size : { juce::Point<int> (960, 600), juce::Point<int> (1280, 800) })
    {
        CAPTURE (size.x);
        r.e->setSize (size.x, size.y);
        const auto mid = v.freezeButtonForTest().getBounds().getCentreY();
        for (int i = 0; i < 2; ++i)
        {
            auto& b = v.displayButtonForTest (i);
            CAPTURE (b.getButtonText());
            CHECK (&b.getLookAndFeel() == &laf);
            CHECK (b.getHeight() == tk::size::segmentHeight);
            CHECK (b.getBounds().getCentreY() == mid);
            CHECK (v.getLocalBounds().contains (b.getBounds()));
            CHECK (b.getX() >= 0);
            const auto font = laf.getTextButtonFont (b, b.getHeight());
            juce::GlyphArrangement ga;
            ga.addLineOfText (font, b.getButtonText(), 0.0f, 0.0f);
            CHECK (ga.getBoundingBox (0, -1, true).getWidth() + 12.0f <= (float) b.getWidth());
        }
        CHECK (v.displayButtonForTest (0).getRight() == v.displayButtonForTest (1).getX());
        CHECK (v.displayButtonForTest (1).getRight() < v.levelButtonForTest (0).getX());
    }
    CHECK (v.levelButtonForTest (0).isVisible());
    CHECK_FALSE (v.trimSliderForTest().isVisible());
    showCurve (v);
    CHECK_FALSE (v.levelButtonForTest (0).isVisible());
    CHECK (v.trimSliderForTest().isVisible());
    CHECK (v.trimSliderForTest().getBounds().getCentreY() == v.freezeButtonForTest().getBounds().getCentreY());
    click (v.displayButtonForTest (0));
    CHECK (v.display() == V::Display::Time);
    CHECK (v.levelButtonForTest (0).isVisible());
}

TEST_CASE ("Waveform curve (#68): the display survives save and reopen; the trim, for one delay found, doesn't")
{
    juce::MemoryBlock blob;
    {
        ScopeRig a;
        auto& v = a.open();
        showCurve (v);
        v.trimSliderForTest().setValue (-5.0, juce::sendNotificationSync);
        REQUIRE (v.trim() == -5);
        a.e.reset();
        a.p.getStateInformation (blob);
    }
    ScopeRig b;
    b.p.setStateInformation (blob.getData(), (int) blob.getSize());
    auto& v = b.open();
    CHECK (v.display() == V::Display::Curve);
    CHECK (v.displayButtonForTest (1).getToggleState());
    CHECK (v.trim() == 0);
    CHECK (v.trimSliderForTest().getValue() == 0.0);
}

TEST_CASE ("Waveform curve (#68): a new delay found clears the trim set for the old one")
{
    ViewRig r;
    r.v->setLagSamples (297, true);
    showCurve (*r.v);
    r.v->trimSliderForTest().setValue (3.0, juce::sendNotificationSync);
    REQUIRE (r.v->trim() == 3);
    r.v->setLagSamples (297, true, false);   // an estimate disagreed for a moment...
    r.v->setLagSamples (297, true, true);    // ...and agrees again: the same delay, trim kept
    CHECK (r.v->trim() == 3);
    r.v->setLagSamples (300, true, true);    // the plugin's delay changed
    CHECK (r.v->trim() == 0);
    CHECK (r.v->trimSliderForTest().getValue() == 0.0);
}

TEST_CASE ("Waveform curve (#68): a moment held over time, then shown as the curve, isn't paired across a stall")
{
    ViewRig r;
    constexpr int kLag = 300;
    r.v->setLagSamples (kLag, true);
    auto a = shaped ((int) (kSr * 1.0), kLag, 0.5f, saturate);
    a.pre[(size_t) (a.pre.size() - 1 - kLag)] = 0.9f;   // the loudest moment right before the stall
    a.post[a.post.size() - 1] = saturate (0.9f);
    r.feed (a.pre, a.post);
    CaptureChunk gap;
    gap.pre.setSize (1, 512);
    gap.post.setSize (1, 512);
    gap.pre.clear();
    gap.post.clear();
    gap.n = 512;
    gap.elapsed = 512 + 4800;
    r.v->consumeCapture (gap);
    const auto b = shaped ((int) (kSr * 0.5), kLag, 0.5f, saturate);
    r.feed (b.pre, b.post);
    r.v->update();                                  // over time: the loudest moment, across the stall
    click (r.v->freezeButtonForTest());             // held as it is
    showCurve (*r.v);
    CHECK_FALSE (r.v->curveReady());
    CHECK (r.v->curveMessage() == PnsNames::kCurveFound);
}

TEST_CASE ("Waveform curve (#68): the title says when the moment is held from earlier, as over time")
{
    ViewRig r;
    r.v->setLagSamples (300, true);
    const auto a = shaped ((int) (kSr * 1.0), 300, 0.8f, saturate);
    r.feed (a.pre, a.post);
    r.v->update();
    showCurve (*r.v);
    REQUIRE (r.v->curveReady());
    CHECK (r.v->curveTitleTechForTest().startsWith (r.v->titleTechForTest()));
    const std::vector<float> quiet ((size_t) (kSr * 2.5), 0.0f);
    r.feed (quiet, quiet);
    REQUIRE (r.v->isHeldFromEarlier());
    CHECK (r.v->curveTitleTechForTest().contains ("held: quiet since"));
}

TEST_CASE ("Waveform curve (#68): no input to pair says so")
{
    ViewRig r;
    r.v->setLagSamples (0, true);
    const std::vector<float> none ((size_t) kSr, 0.0f);
    const auto a = shaped ((int) kSr, 0, 0.5f, unity);
    r.feed (none, a.post);   // Pre's blocks never came: zeros
    r.v->update();
    showCurve (*r.v);
    CHECK_FALSE (r.v->curveReady());
    CHECK (r.v->curveMessage() == PnsNames::kCurveNoInput);
}

TEST_CASE ("Waveform curve (#68): a delay found with nothing heard since says so")
{
    ViewRig r;
    r.v->setLagSamples (0, false);
    const auto a = shaped ((int) kSr, 0, 0.5f, unity);
    const std::vector<float> quietPre ((size_t) kSr, 0.0f);
    r.feed (a.pre, a.post);
    r.v->update();   // the delay unknown, the output playing: nothing held yet
    showCurve (*r.v);
    CHECK (r.v->curveMessage() == PnsNames::kCurveWaiting);
    r.v->setLagSamples (0, true);   // found
    r.v->update();                  // the moment before it isn't the curve's
    r.feed (quietPre, quietPre);    // and nothing since
    r.v->rescanNowForTest();
    r.v->update();
    CHECK_FALSE (r.v->curveReady());
    CHECK (r.v->curveMessage() == PnsNames::kOscIdle);
}

TEST_CASE ("Waveform curve (#68): zoom stays with the time display; the curve exports its pairs")
{
    ViewRig r;
    constexpr int kLag = 300;
    r.v->setLagSamples (kLag, true);
    const auto a = shaped ((int) (kSr * 1.0), kLag, 0.8f, saturate);
    r.feed (a.pre, a.post);
    r.v->update();
    showCurve (*r.v);
    REQUIRE (r.v->curveReady());
    CHECK_FALSE (r.v->zoomable());
    const auto t = r.v->exportTable();
    CHECK (t.xName == "Into your plugin");
    REQUIRE (t.columns.size() == 2);
    CHECK (t.columns[0].name == "Out of your plugin, left");
    CHECK (t.columns[1].name == "Out of your plugin, right");
    CHECK (t.x.size() == r.v->curvePoints().size());
    CHECK (t.columns[0].values[0] == doctest::Approx (r.v->curvePoints()[0].out));
    // A mono track: right repeats left, so it isn't drawn or written twice.
    CHECK (std::isnan (t.columns[1].values[0]));
    // What made the pairing, so the table can be checked against the audio.
    auto setting = [&] (const char* name)
    {
        for (const auto& s : t.settings) if (s.first == name) return s.second;
        return juce::String();
    };
    CHECK (setting ("Plugin delay found (samples)") == "300");
    CHECK (setting ("Pairs thinner at trim (samples)").isEmpty());   // nothing thinner: no finding
    CHECK (setting ("Trim (samples)") == "0");
    CHECK (setting ("Samples per point") == "1");
}

TEST_CASE ("Waveform curve (#68): render a saturator's curve for a look (PNS_RENDER_DIR)")
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("PNS_RENDER_DIR", {});
    if (dir.isEmpty()) return;
    ViewRig r;
    r.v->setLagSamples (300, true);
    const auto a = shaped ((int) (kSr * 1.0), 300, 0.8f, saturate);
    r.feed (a.pre, a.post);
    r.v->update();
    showCurve (*r.v);
    const auto img = r.v->createComponentSnapshot (r.v->getLocalBounds());
    juce::FileOutputStream out (juce::File (dir).getChildFile ("waveform-curve.png"));
    if (out.openedOk()) { out.setPosition (0); out.truncate(); juce::PNGImageFormat().writeImageToStream (img, out); }
}
