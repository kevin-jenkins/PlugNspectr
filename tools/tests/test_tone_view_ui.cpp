// Tone view headline, driven end to end: processor fed with programme audio,
// SpectrumView updated as the editor's timer would. A plugin that makes Side
// content from a near-mono input mustn't read as a huge tone change.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "Views/SpectrumView.h"
#include "post_ui.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

using P = PostProcessor;

namespace
{
// Feed `seconds` of audio in 0.1 s blocks, updating the view at 30 Hz.
// Pre and Post: mono noise (L = R); `panPost` sends Post hard left instead.
juce::String headlineAfter (P& proc, SpectrumView& view, double seconds, bool panPost, unsigned seed,
                            float sideTrace = 0.0f)
{
    juce::AudioBuffer<float> pre (2, 4800), post (2, 4800);
    juce::Random rng ((juce::int64) seed);
    const int blocks = (int) (seconds * 10.0);
    for (int b = 0; b < blocks; ++b)
    {
        for (int i = 0; i < 4800; ++i)
        {
            const float x = 0.5f * (rng.nextFloat() - 0.5f);
            pre.setSample (0, i, x);  pre.setSample (1, i, x);
            // A faint, bursty difference between L and R, as a saturator or
            // console plugin in the chain can leave: one block in five.
            const float t = (b % 5 == 0) ? sideTrace * (rng.nextFloat() - 0.5f) : 0.0f;
            post.setSample (0, i, x + t); post.setSample (1, i, panPost ? 0.0f : x - t);
        }
        proc.injectProgramBlock (pre, post);
        for (int u = 0; u < 3; ++u) view.update();   // 0.1 s at 30 Hz
    }
    return view.summary().text;
}

// `seconds` of silence in and out, the view updated at 30 Hz.
void silenceFor (P& proc, SpectrumView& view, double seconds)
{
    juce::AudioBuffer<float> pre (2, 4800), post (2, 4800);
    pre.clear(); post.clear();
    for (int b = 0; b < (int) (seconds * 10.0); ++b)
    {
        proc.injectProgramBlock (pre, post);
        for (int u = 0; u < 3; ++u) view.update();
    }
}

std::unique_ptr<P> preparedProc()
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (scopetest::kSR, 4800);
    proc->prepareToPlay (scopetest::kSR, 4800);
    proc->setTestPreActive (true);
    return proc;
}
} // namespace

TEST_CASE ("Tone view: silence long enough to start over takes the markers away")
{
    auto proc = preparedProc();
    SpectrumView view (*proc);
    view.setSize (900, 500);
    headlineAfter (*proc, view, 6.0, true, 7);   // past the warm-up and a pick
    REQUIRE (view.markerCountForTest() > 0);
    silenceFor (*proc, view, 4.0);
    CHECK (view.markerCountForTest() == 0);
}

TEST_CASE ("Tone view: a plugin that changes nothing gets no peak markers")
{
    auto proc = preparedProc();
    SpectrumView view (*proc);
    view.setSize (900, 500);
    headlineAfter (*proc, view, 6.0, false, 7);   // Post the same as Pre, past the warm-up and a pick
    CHECK (view.markerCountForTest() == 0);
    // The same run with Post changed does get them: the pick ran.
    auto changed = preparedProc();
    SpectrumView seen (*changed);
    seen.setSize (900, 500);
    headlineAfter (*changed, seen, 6.0, true, 7);
    CHECK (seen.markerCountForTest() > 0);
}

TEST_CASE ("Tone view: a new channel starts the long average from zero, not from a frame")
{
    auto proc = preparedProc();
    SpectrumView view (*proc);
    headlineAfter (*proc, view, 2.0, false, 3);
    proc->setChannelMode (P::ChanL);
    headlineAfter (*proc, view, 0.1, false, 4);   // one block, three frames of the new channel
    REQUIRE (view.postSumForTest() > 0.0f);
    // Three frames from zero at kAvgDecay: about 1 % of the display curve.
    CHECK (view.avgPostSumForTest() < 0.05f * view.postSumForTest());
}

TEST_CASE ("Tone view: the export names the smoothing preset it was taken with")
{
    auto proc = preparedProc();
    SpectrumView view (*proc);
    using S = SpectrumView::SmoothPreset;
    for (auto [preset, name] : { std::pair { S::Fast, "Fast" }, std::pair { S::Medium, "Medium" }, std::pair { S::Slow, "Slow" } })
    {
        view.setSmoothPreset (preset);
        const auto t = view.exportTable();
        const auto it = std::find_if (t.settings.begin(), t.settings.end(),
                                      [] (const auto& kv) { return kv.first == "Smoothing"; });
        REQUIRE (it != t.settings.end());
        CHECK (it->second == juce::String (name));
    }
}

TEST_CASE ("Tone view: Side of a mono signal says so, instead of asking for audio")
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (scopetest::kSR, 4800);
    proc->prepareToPlay (scopetest::kSR, 4800);
    proc->setTestPreActive (true);
    SpectrumView view (*proc);

    proc->setChannelMode (P::ChanSide);
    const auto text = headlineAfter (*proc, view, 3.0, false, 1);
    INFO (text);
    CHECK (text.startsWith ("Side is silent on this track"));
}

TEST_CASE ("Tone view: a panned mono source in Side reads as Side content created")
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (scopetest::kSR, 4800);
    proc->prepareToPlay (scopetest::kSR, 4800);
    proc->setTestPreActive (true);
    SpectrumView view (*proc);

    proc->setChannelMode (P::ChanSide);
    const auto text = headlineAfter (*proc, view, 5.0, true, 2);
    INFO (text);
    CHECK (text.startsWith ("Creates Side content"));
}

TEST_CASE ("Tone view: the bands' edges move with the frames, not with how often the headline is read")
{
    auto proc = preparedProc();
    SpectrumView view (*proc);
    proc->setChannelMode (P::ChanSide);

    // A panned mono source, the headline never asked for: the edges are
    // where the frames put them, before anything reads the summary.
    juce::AudioBuffer<float> pre (2, 4800), post (2, 4800);
    juce::Random rng (2);
    for (int b = 0; b < 50; ++b)
    {
        for (int i = 0; i < 4800; ++i)
        {
            const float x = 0.5f * (rng.nextFloat() - 0.5f);
            pre.setSample (0, i, x); pre.setSample (1, i, x);
            post.setSample (0, i, x); post.setSample (1, i, 0.0f);
        }
        proc->injectProgramBlock (pre, post);
        for (int u = 0; u < 3; ++u) view.update();
    }
    const auto edges = view.toneEdgeForTest();
    CHECK_FALSE (edges == scope::analysis::ToneEdgeState {});

    // Reading the headline, once or twice, moves nothing.
    const auto first = view.summary().text;
    CHECK (view.toneEdgeForTest() == edges);
    CHECK (view.summary().text == first);
    CHECK (view.toneEdgeForTest() == edges);
    CHECK (first.startsWith ("Creates Side content"));
}

TEST_CASE ("Tone view: L+R with the same signal in and out reads as no change")
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (scopetest::kSR, 4800);
    proc->prepareToPlay (scopetest::kSR, 4800);
    proc->setTestPreActive (true);
    SpectrumView view (*proc);

    const auto text = headlineAfter (*proc, view, 5.0, false, 3);
    INFO (text);
    CHECK (text.startsWith ("No real change"));
}

TEST_CASE ("Tone view: a faint, bursty trace on Side still reads as no Side content")
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (scopetest::kSR, 4800);
    proc->prepareToPlay (scopetest::kSR, 4800);
    proc->setTestPreActive (true);
    SpectrumView view (*proc);

    proc->setChannelMode (P::ChanSide);
    // Trace about 60 dB under the signal in the blocks that have it: above
    // the old -100 dB silence floor, far below anything audible as width.
    const auto text = headlineAfter (*proc, view, 4.0, false, 4, 5.0e-4f);
    INFO (text);
    CHECK (text.startsWith ("Side is silent on this track"));
}

// The hairline reads the curves that are drawn: with the long-term
// average shown, the average lines as smoothed for drawing, not one raw
// bin of the average; with it hidden, the live curves.
TEST_CASE ("Tone view: the hairline reads the curves that are drawn")
{
    P proc;
    SpectrumView v (proc);
    v.fillForTest();
    const int bin = 300;   // where the test Post curve wiggles, so smoothing shows
    auto db = [] (float m) { return 20.0f * std::log10 (std::max (m, 1.0e-6f)); };
    auto live = [] (int k, bool post)
    {
        const float t = (float) k / (float) P::kNumSpecBins;
        return post ? 0.08f * (1.0f - t) * (1.0f + 0.5f * std::sin (40.0f * t)) + 0.001f
                    : 0.05f * (1.0f - t) + 0.002f;
    };
    auto avgLine = [&] (int k, bool post)
    {
        float sum = 0.0f;
        for (int j = k - 2; j <= k + 2; ++j) sum += 0.9f * live (j, post);
        return sum / 5.0f;
    };

    v.showAverageForTest (true);
    auto r = v.hoverLevels (bin);
    CHECK (r.postDb == doctest::Approx (db (avgLine (bin, true))).epsilon (1.0e-5));
    CHECK (r.preDb  == doctest::Approx (db (avgLine (bin, false))).epsilon (1.0e-5));
    CHECK (std::abs (r.postDb - db (0.9f * live (bin, true))) > 0.001f);   // not the raw bin

    v.showAverageForTest (false);
    r = v.hoverLevels (bin);
    CHECK (r.postDb == doctest::Approx (db (live (bin, true))).epsilon (1.0e-5));
    CHECK (r.preDb  == doctest::Approx (db (live (bin, false))).epsilon (1.0e-5));
}

// The change pill: a change in dB only where both sides stand over
// the floor; in words where one side is missing; never an arrow, which is
// the boost markers' mark.
TEST_CASE ("Tone view: the change pill says added or removed in words, with no figure and no arrow")
{
    auto pill = [] (float pre, float post) { SpectrumView::Presence held; return SpectrumView::changePill (pre, post, held); };
    CHECK (pill (-100.0f, -20.0f).text == "added by your plugin");
    CHECK (pill (-100.0f, -20.0f).up);
    CHECK (pill (-20.0f, -100.0f).text == "removed by your plugin");
    CHECK_FALSE (pill (-20.0f, -100.0f).up);
    CHECK (pill (-90.0f, -20.0f).text == "added by your plugin");   // the floor itself reads as silence
    CHECK (pill (-100.0f, -100.0f).text.isEmpty());
    CHECK (pill (-20.0f, -14.0f).text == "+6.0 dB");
    CHECK (pill (-20.0f, -14.0f).up);
    CHECK (pill (-20.0f, -26.0f).text == "-6.0 dB");
    CHECK_FALSE (pill (-20.0f, -26.0f).up);
    CHECK (pill (-20.0f, -20.05f).text.isEmpty());   // within the 0.1 dB dead band
    CHECK (pill (-20.0f, -19.5f).text == "+0.5 dB");

    // Never an arrow, whatever the levels.
    const juce::String up = juce::CharPointer_UTF8 ("\xe2\x86\x91"), down = juce::CharPointer_UTF8 ("\xe2\x86\x93");
    for (float pre = -120.0f; pre <= 0.0f; pre += 2.5f)
        for (float post = -120.0f; post <= 0.0f; post += 2.5f)
        {
            const auto t = pill (pre, post).text;
            CHECK_FALSE ((t.contains (up) || t.contains (down)));
        }
}

TEST_CASE ("Tone view: a side near the floor gives no figure, and words only once the other is clearly over it")
{
    constexpr float floorDb = SpectrumView::kValidFloorDb, margin = SpectrumView::kPresentMarginDb;
    auto pill = [] (float pre, float post) { SpectrumView::Presence held; return SpectrumView::changePill (pre, post, held); };
    // Pre a little over the floor, Post loud: not "+50 dB", Pre's height isn't a change.
    CHECK (pill (floorDb + 2.0f, -40.0f).text == "added by your plugin");
    CHECK (pill (-40.0f, floorDb + 2.0f).text == "removed by your plugin");
    // The side that's there only just over the floor: nothing.
    CHECK (pill (-120.0f, floorDb + 0.5f * margin).text.isEmpty());
    CHECK (pill (-120.0f, floorDb + margin - 0.1f).text.isEmpty());
    CHECK (pill (-120.0f, floorDb + margin + 0.1f).text == "added by your plugin");
    // Both just over the floor: nothing, not a change between two noise floors.
    CHECK (pill (floorDb + 2.0f, floorDb + 4.0f).text.isEmpty());
}

TEST_CASE ("Tone view: noise at the floor doesn't make the words come and go")
{
    constexpr float floorDb = SpectrumView::kValidFloorDb, margin = SpectrumView::kPresentMarginDb;
    constexpr int hold = SpectrumView::kHoldFrames;
    const juce::String added = "added by your plugin";
    {
        // A first reading counts at once: in the band between, not there.
        SpectrumView::Presence held;
        CHECK (SpectrumView::changePill (-120.0f, floorDb + 0.9f * margin, held).text.isEmpty());
    }
    SpectrumView::Presence held;
    auto read = [&held] (float postF) { return SpectrumView::changePill (-120.0f, -90.0f + postF * 6.0f, held).text; };
    CHECK (read (1.2f) == added);
    // Noise in the band between, and a frame or two under it: held on.
    for (float f : { 0.9f, 0.6f, 0.3f, 0.95f, 0.2f, 0.1f, 0.55f, 1.1f, 0.7f })
    {
        CAPTURE (f);
        CHECK (read (f) == added);
    }
    // Under it for kHoldFrames frames running: off.
    for (int i = 1; i < hold; ++i) CHECK (read (0.3f) == added);
    CHECK (read (0.3f).isEmpty());
    // Held off through the band, and through a frame or two over it (a
    // frame clearly under starting the count again).
    for (float f : { 0.6f, 0.9f, 1.3f, 0.4f, 0.55f, 1.5f, 0.4f, 0.95f })
    {
        CAPTURE (f);
        CHECK (read (f).isEmpty());
    }
    // Over it for kHoldFrames frames running: on again.
    for (int i = 1; i < hold; ++i) CHECK (read (1.3f).isEmpty());
    CHECK (read (1.3f) == added);
    juce::ignoreUnused (floorDb, margin);
}

TEST_CASE ("Tone view: a side wavering across the floor settles, and never puts a figure against a \"---\"")
{
    constexpr int hold = SpectrumView::kHoldFrames;
    // Pre held there, then wavering across the floor frame by frame (fast
    // smoothing over noise): gone at its first dip under the floor, and kept
    // gone; never a figure, never back and forth.
    SpectrumView::Presence held;
    CHECK (SpectrumView::changePill (-40.0f, -30.0f, held).text == "+10.0 dB");
    CHECK (SpectrumView::changePill (-91.0f, -30.0f, held).text == "added by your plugin");
    for (int i = 0; i < 4 * hold; ++i)
    {
        CAPTURE (i);
        const float pre = (i % 3 == 0) ? -91.0f : (i % 3 == 1 ? -85.0f : -83.5f);
        CHECK (SpectrumView::changePill (pre, -30.0f, held).text == "added by your plugin");
    }
    // Wavering between under half the margin and the band between: that
    // goes once kHoldFrames dips are counted, the band frames not resetting it.
    SpectrumView::Presence held2;
    CHECK (SpectrumView::changePill (-40.0f, -30.0f, held2).text == "+10.0 dB");
    juce::String last;
    for (int i = 0; i < 2 * hold; ++i)
        last = SpectrumView::changePill (i % 2 == 0 ? -88.0f : -86.0f, -30.0f, held2).text;
    CHECK (last == "added by your plugin");
}

TEST_CASE ("Tone view: a level that isn't a number gives no figure")
{
    SpectrumView::Presence held;
    CHECK (SpectrumView::changePill (-30.0f, -24.0f, held).text == "+6.0 dB");
    CHECK (SpectrumView::changePill (-30.0f, std::numeric_limits<float>::quiet_NaN(), held).text.isEmpty());
}

namespace
{
float magAt (float db) { return std::pow (10.0f, db / 20.0f); }

// Scope's window on the Tone tab, both curves flat, the hairline locked in
// the middle of the well; `read` draws the window and returns the pill drawn.
struct ToneRig
{
    P p;
    std::unique_ptr<PostUi> e;
    ToneRig()
    {
        p.setRateAndBufferSizeDetails (scopetest::kSR, 512);
        p.prepareToPlay (scopetest::kSR, 512);
        e = openPostUi (p);
        e->selectTabForTest (PostUi::TabSpectrum);
    }
    SpectrumView& view() { return e->content().spectrumView(); }
    // A new frame at these levels, read at the hairline: at `at` across the
    // well (the same place frame after frame by default).
    SpectrumView::Pill read (float preDb, float postDb, float at = 0.5f)
    {
        auto& v = view();
        v.fillLevelsForTest (magAt (preDb), magAt (postDb));
        const auto r = v.plotRectForTest();
        v.setCursorForTest (r.getX() + at * r.getWidth());
        e->createComponentSnapshot (e->getLocalBounds());   // drawn as the window draws it
        return v.hoverPillForTest();
    }
};
} // namespace

TEST_CASE ("Tone tab in Scope's window: the hairline's pill reads added, removed, a change, or nothing")
{
    // Each at its own place on the plot: a first reading there.
    ToneRig r;
    CHECK (r.read (-120.0f, -20.0f, 0.2f).text == "added by your plugin");
    CHECK (r.read (-20.0f, -120.0f, 0.3f).text == "removed by your plugin");
    CHECK (r.read (-30.0f, -24.0f, 0.4f).text == "+6.0 dB");
    CHECK (r.read (-120.0f, -88.0f, 0.5f).text.isEmpty());          // only just over the floor
    CHECK (r.read (-88.0f, -30.0f, 0.6f).text == "added by your plugin");   // no "+58 dB" over a noise floor
}

TEST_CASE ("Tone tab in Scope's window: an input that stops leaves no figure against it while the tail plays on")
{
    // Locked on a change; the input stops, Post's tail carries on. Pre's row
    // reads "---" at once, so the pill gives no figure against it, held or not.
    ToneRig r;
    CHECK (r.read (-40.0f, -30.0f).text == "+10.0 dB");
    for (float pre : { -95.0f, -107.0f, -120.0f })
    {
        CAPTURE (pre);
        CHECK (r.read (pre, -30.0f).text == "added by your plugin");
    }
    // Both gone at once (the plugin's output stops too): nothing.
    CHECK (r.read (-40.0f, -30.0f, 0.7f).text == "+10.0 dB");
    CHECK (r.read (-120.0f, -120.0f, 0.7f).text.isEmpty());
}

TEST_CASE ("Tone tab in Scope's window: what one place read isn't carried to another, or to the other curves")
{
    ToneRig r;
    // Both present where the hairline was; Pre in the band between where it goes.
    CHECK (r.read (-30.0f, -24.0f, 0.3f).text == "+6.0 dB");
    CHECK (r.read (-86.0f, -30.0f, 0.7f).text == "added by your plugin");   // not "+56.0 dB"
    // Back, and the averages hidden: the live curves are another reading.
    CHECK (r.read (-30.0f, -24.0f, 0.3f).text == "+6.0 dB");
    r.view().showAverageForTest (false);
    CHECK (r.read (-86.0f, -30.0f, 0.3f).text == "added by your plugin");
}

TEST_CASE ("Tone tab in Scope's window: a level wavering at the floor keeps the pill steady")
{
    // Frame after frame at one place.
    ToneRig r;
    CHECK (r.read (-120.0f, -80.0f).text == "added by your plugin");
    for (float post : { -86.0f, -84.5f, -88.0f, -83.0f, -86.5f, -89.0f, -82.0f, -85.0f })
    {
        CAPTURE (post);
        CHECK (r.read (-120.0f, post).text == "added by your plugin");
    }
    for (int i = 1; i < SpectrumView::kHoldFrames; ++i) CHECK (r.read (-120.0f, -88.0f).text == "added by your plugin");
    CHECK (r.read (-120.0f, -88.0f).text.isEmpty());
    for (float post : { -86.0f, -84.5f, -80.0f, -86.5f, -82.0f })
    {
        CAPTURE (post);
        CHECK (r.read (-120.0f, post).text.isEmpty());
    }
    // On again, then one frame under the floor: repaints with no new frame
    // aren't readings, so they don't count it out.
    for (int i = 0; i < SpectrumView::kHoldFrames; ++i) r.read (-120.0f, -80.0f);
    CHECK (r.view().hoverPillForTest().text == "added by your plugin");
    CHECK (r.read (-120.0f, -88.0f).text == "added by your plugin");
    for (int i = 0; i < 3 * SpectrumView::kHoldFrames; ++i) r.e->createComponentSnapshot (r.e->getLocalBounds());
    CHECK (r.view().hoverPillForTest().text == "added by your plugin");
}

TEST_CASE ("Tone tab in Scope's window: the hairline's pill carries no arrow beside a boost marker's")
{
    ToneRig r;
    r.view().addPeakMarkersForTest();   // a boost marker near 5 kHz: "5.0 kHz" and its up arrow
    const juce::String up = juce::CharPointer_UTF8 ("\xe2\x86\x91");
    float at = 0.2f;   // each at its own place: a first reading there
    for (auto [pre, post] : { std::pair { -120.0f, -20.0f }, std::pair { -20.0f, -120.0f }, std::pair { -30.0f, -10.0f } })
    {
        const auto pill = r.read (pre, post, at += 0.2f);
        CAPTURE (pill.text);
        CHECK (pill.text.isNotEmpty());
        CHECK_FALSE (pill.text.contains (up));
        CHECK_FALSE (pill.text.contains (juce::CharPointer_UTF8 ("\xe2\x86\x93")));
    }
}
