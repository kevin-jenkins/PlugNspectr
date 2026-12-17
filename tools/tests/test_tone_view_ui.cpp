// Tone view headline, driven end to end: processor fed with programme audio,
// SpectrumView updated as the editor's timer would (#29 and its follow-up).
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "Views/SpectrumView.h"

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

// With one side under the floor the pill shows no dB figure (#145): Post's
// height above the floor isn't a change the plugin made.
TEST_CASE ("Tone view: the change pill shows no figure when one side is silent")
{
    const juce::String up   = juce::CharPointer_UTF8 ("\xe2\x86\x91");
    const juce::String down = juce::CharPointer_UTF8 ("\xe2\x86\x93");
    auto pill = [] (float pre, float post) { return SpectrumView::changePill (pre, post); };
    CHECK (pill (-100.0f, -20.0f).text == up);
    CHECK (pill (-100.0f, -20.0f).up);
    CHECK (pill (-20.0f, -100.0f).text == down);
    CHECK_FALSE (pill (-20.0f, -100.0f).up);
    CHECK (pill (-90.0f, -20.0f).text == up);   // the floor itself reads as silence
    CHECK (pill (-100.0f, -100.0f).text.isEmpty());
    CHECK (pill (-20.0f, -14.0f).text == "+6.0 dB");
    CHECK (pill (-20.0f, -14.0f).up);
    CHECK (pill (-20.0f, -26.0f).text == "-6.0 dB");
    CHECK_FALSE (pill (-20.0f, -26.0f).up);
    CHECK (pill (-20.0f, -20.05f).text.isEmpty());   // within the 0.1 dB dead band
    CHECK (pill (-20.0f, -19.5f).text == "+0.5 dB");
}
