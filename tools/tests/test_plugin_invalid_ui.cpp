// The plugin under test putting out NaN or Inf (kevin-jenkins/biltroy-bench-backlog#138):
// Scope's headline says so on every tab while it lasts, as a setup problem,
// so a curve held at the last good measurement isn't taken for a live one.

#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsNames.h"
#include "post_ui.h"

#include <cmath>
#include <limits>
#include <memory>

namespace
{
using P = PlugNspectrPostProcessor;
using E = PostUi;

std::unique_ptr<P> prepared()
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (pnst::kSR, pnst::kBlk);
    p->prepareToPlay (pnst::kSR, pnst::kBlk);
    p->setTestPreActive (true);
    return p;
}

// `blocks` of a sine through Pre and the plugin, with a NaN in each of
// Post's blocks when `nan`.
void play (P& p, int blocks, bool nan)
{
    constexpr int blk = 512;
    for (int b = 0; b < blocks; ++b)
    {
        juce::AudioBuffer<float> pre (2, blk), post (2, blk);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < blk; ++i)
            {
                const float x = 0.25f * (float) std::sin (0.03 * (b * blk + i));
                pre.setSample (c, i, x);
                post.setSample (c, i, x);
            }
        if (nan) post.setSample (0, 100, std::numeric_limits<float>::quiet_NaN());
        p.injectProgramBlock (pre, post);
    }
}

// A quarter of a second of the window's frames: the setup warning is read
// every 12 of them.
void ticks (E& e) { for (int k = 0; k < 15; ++k) e.tickForTest(); }

bool warned (E& e)
{
    const auto t = e.headlineText();
    return t.setup && t.question.contains (PnsNames::kPluginOutputInvalid);
}
} // namespace

TEST_CASE ("Plugin output UI (#138): the headline says the plugin is outputting NaN or Inf, on every tab, and clears when it stops")
{
    auto p = prepared();
    static uint32_t now = 1000;
    p->setMsClockForTest ([] { return now; });   // the frame's ticks take what time they take
    auto e = openPostUi (*p);
    play (*p, 20, false);
    ticks (*e);
    CHECK_FALSE (warned (*e));

    play (*p, 1, true);
    for (int tab = 0; tab < (int) E::TabCount; ++tab)
    {
        CAPTURE (tab);
        e->selectTabForTest (tab);
        ticks (*e);
        CHECK (warned (*e));
        CHECK_FALSE (e->headlineText().warn);   // a setup problem, not amber
    }

    // The plugin recovers: half a second of good audio and it clears itself.
    play (*p, (int) (pns::InvalidOutputWatch::kHoldSeconds * pnst::kSR / 512) + 2, false);
    ticks (*e);
    CHECK_FALSE (warned (*e));
    CHECK_FALSE (e->headlineText().setup);
}
