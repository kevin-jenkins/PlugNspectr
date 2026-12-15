// Tone view headline, driven end to end: processor fed with programme audio,
// SpectrumView updated as the editor's timer would (#29 and its follow-up).
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "Views/SpectrumView.h"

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
