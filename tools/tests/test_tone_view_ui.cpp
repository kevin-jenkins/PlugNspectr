// Tone view headline, driven end to end: processor fed with programme audio,
// SpectrumView updated as the editor's timer would (#29 and its follow-up).
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "Views/SpectrumView.h"
#include "post_ui.h"

#include <algorithm>
#include <cmath>
#include <memory>

using P = PlugNspectrPostProcessor;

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
} // namespace

TEST_CASE ("Tone view: Side of a mono signal says so, instead of asking for audio")
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (pnst::kSR, 4800);
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);
    SpectrumView view (*proc);

    proc->setChannelMode (P::ChanSide);
    const auto text = headlineAfter (*proc, view, 3.0, false, 1);
    INFO (text);
    CHECK (text.startsWith ("No Side content"));
}

TEST_CASE ("Tone view: a panned mono source in Side reads as Side content created")
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (pnst::kSR, 4800);
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);
    SpectrumView view (*proc);

    proc->setChannelMode (P::ChanSide);
    const auto text = headlineAfter (*proc, view, 5.0, true, 2);
    INFO (text);
    CHECK (text.startsWith ("Creates Side content"));
}

TEST_CASE ("Tone view: L+R with the same signal in and out reads as no change")
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (pnst::kSR, 4800);
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);
    SpectrumView view (*proc);

    const auto text = headlineAfter (*proc, view, 5.0, false, 3);
    INFO (text);
    CHECK (text.startsWith ("No real change"));
}

TEST_CASE ("Tone view: a faint, bursty trace on Side still reads as no Side content")
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (pnst::kSR, 4800);
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);
    SpectrumView view (*proc);

    proc->setChannelMode (P::ChanSide);
    // Trace about 60 dB under the signal in the blocks that have it: above
    // the old -100 dB silence floor, far below anything audible as width.
    const auto text = headlineAfter (*proc, view, 4.0, false, 4, 5.0e-4f);
    INFO (text);
    CHECK (text.startsWith ("No Side content"));
}

// The hairline reads the curves that are drawn (#145): with the long-term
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

// The change pill (#145): a change in dB only where both sides stand over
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
    SpectrumView::Presence held;
    auto read = [&held] (float post) { return SpectrumView::changePill (-120.0f, post, held).text; };
    // Rising: on only once clearly over the floor.
    CHECK (read (floorDb + 0.6f * margin).isEmpty());
    CHECK (read (floorDb + 0.9f * margin).isEmpty());
    CHECK (read (floorDb + 1.2f * margin) == "added by your plugin");
    // Noise in the band between: held on.
    for (float f : { 0.9f, 0.6f, 0.95f, 0.55f, 1.1f, 0.7f })
    {
        CAPTURE (f);
        CHECK (read (floorDb + f * margin) == "added by your plugin");
    }
    // Down to within half the margin: off, and held off through the band.
    CHECK (read (floorDb + 0.4f * margin).isEmpty());
    for (float f : { 0.6f, 0.9f, 0.55f, 0.95f })
    {
        CAPTURE (f);
        CHECK (read (floorDb + f * margin).isEmpty());
    }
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
        p.setRateAndBufferSizeDetails (48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        e = openPostUi (p);
        e->selectTabForTest (PostUi::TabSpectrum);
    }
    SpectrumView& view() { return e->content().spectrumView(); }
    SpectrumView::Pill read (float preDb, float postDb)
    {
        auto& v = view();
        v.fillLevelsForTest (magAt (preDb), magAt (postDb));
        v.setCursorForTest (v.plotRectForTest().getCentreX());
        e->createComponentSnapshot (e->getLocalBounds());   // drawn as the window draws it
        return v.hoverPillForTest();
    }
};
} // namespace

TEST_CASE ("Tone tab in Scope's window: the hairline's pill reads added, removed, a change, or nothing")
{
    ToneRig r;
    CHECK (r.read (-120.0f, -20.0f).text == "added by your plugin");
    CHECK (r.read (-20.0f, -120.0f).text == "removed by your plugin");
    CHECK (r.read (-30.0f, -24.0f).text == "+6.0 dB");
    CHECK (r.read (-120.0f, -88.0f).text.isEmpty());          // only just over the floor
    CHECK (r.read (-88.0f, -30.0f).text == "added by your plugin");   // no "+58 dB" over a noise floor
}

TEST_CASE ("Tone tab in Scope's window: a level wavering at the floor keeps the pill steady")
{
    ToneRig r;
    CHECK (r.read (-120.0f, -80.0f).text == "added by your plugin");
    for (float post : { -86.0f, -84.5f, -86.5f, -85.0f })
    {
        CAPTURE (post);
        CHECK (r.read (-120.0f, post).text == "added by your plugin");
    }
    CHECK (r.read (-120.0f, -88.0f).text.isEmpty());
    for (float post : { -86.0f, -84.5f, -86.5f })
    {
        CAPTURE (post);
        CHECK (r.read (-120.0f, post).text.isEmpty());
    }
}

TEST_CASE ("Tone tab in Scope's window: the hairline's pill carries no arrow beside a boost marker's")
{
    ToneRig r;
    r.view().addPeakMarkersForTest();   // a boost marker near 5 kHz: "5.0 kHz" and its up arrow
    const juce::String up = juce::CharPointer_UTF8 ("\xe2\x86\x91");
    for (auto [pre, post] : { std::pair { -120.0f, -20.0f }, std::pair { -20.0f, -120.0f }, std::pair { -30.0f, -10.0f } })
    {
        const auto pill = r.read (pre, post);
        CAPTURE (pill.text);
        CHECK (pill.text.isNotEmpty());
        CHECK_FALSE (pill.text.contains (up));
        CHECK_FALSE (pill.text.contains (juce::CharPointer_UTF8 ("\xe2\x86\x93")));
    }
}
