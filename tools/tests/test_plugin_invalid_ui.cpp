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

#include "Views/DynamicsView.h"

TEST_CASE ("Plugin output UI (#138): Dynamics' average cut and scale hold while the plugin puts out NaN or a runaway level")
{
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), 1.0e20f })
    {
        CAPTURE (bad);
        auto p = prepared();
        static uint32_t now = 1000;
        p->setMsClockForTest ([] { return now; });
        auto v = std::make_unique<DynamicsView> (*p);
        v->setSize (1000, 600);
        v->setVisible (true);   // the scale is worked out only while the tab shows
        v->setLagSamples (0, true);
        uint64_t pos = 0;
        int k = 0;
        // Programme at 0.5 (a steady 6 dB cut), or with Post all bad.
        auto play = [&] (int blocks, bool spoil)
        {
            constexpr int blk = 512;
            for (int b = 0; b < blocks; ++b, ++k)
            {
                juce::AudioBuffer<float> pre (2, blk), post (2, blk);
                for (int c = 0; c < 2; ++c)
                    for (int i = 0; i < blk; ++i)
                    {
                        const float x = 0.4f * (float) std::sin (0.031 * (k * blk + i)) * (0.6f + 0.4f * (float) std::sin (0.0007 * (k * blk + i)));
                        pre.setSample (c, i, x);
                        post.setSample (c, i, spoil ? bad : 0.5f * x);
                    }
                p->injectProgramBlock (pre, post);
                CaptureChunk cap;
                cap.n = p->readCaptureSince (pos, cap.pre, cap.post);
                cap.elapsed = (uint64_t) cap.n;
                if (cap.n > 0) v->update (cap);
            }
        };
        play ((int) (5.0 * pnst::kSR / 512), false);
        const float avg = v->avgGrForTest(), scale = v->waveScaleForTest();
        REQUIRE (avg == doctest::Approx (-6.02f).epsilon (0.05));
        play ((int) (2.0 * pnst::kSR / 512), true);   // two seconds of it
        CHECK (v->avgGrForTest() == doctest::Approx (avg).epsilon (0.01));
        CHECK (v->waveScaleForTest() == scale);
    }
}

TEST_CASE ("Plugin output UI (#138): a runaway level while Dynamics calibrates its scale doesn't set it")
{
    // The same programme with and without half a second of 1e20 early in the
    // two seconds of calibration: the scale it locks to is the same.
    auto lockedScale = [] (bool spoil)
    {
        auto p = prepared();
        static uint32_t now;
        now = 5000;
        p->setMsClockForTest ([] { return now; });
        auto v = std::make_unique<DynamicsView> (*p);
        v->setSize (1000, 600);
        v->setVisible (true);   // the scale is worked out only while the tab shows
        v->setLagSamples (0, true);
        uint64_t pos = 0;
        constexpr int blk = 512;
        const int blocks = (int) (5.0 * pnst::kSR / blk), bad0 = blocks / 20, bad1 = bad0 + (int) (0.5 * pnst::kSR / blk);
        for (int k = 0; k < blocks; ++k)
        {
            juce::AudioBuffer<float> pre (2, blk), post (2, blk);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < blk; ++i)
                {
                    const float x = 0.4f * (float) std::sin (0.031 * (k * blk + i));
                    pre.setSample (c, i, x);
                    post.setSample (c, i, spoil && k >= bad0 && k < bad1 ? 1.0e20f : 0.5f * x);
                }
            p->injectProgramBlock (pre, post);
            now += (uint32_t) (1000 * blk / pnst::kSR) + 1;
            CaptureChunk cap;
            cap.n = p->readCaptureSince (pos, cap.pre, cap.post);
            cap.elapsed = (uint64_t) cap.n;
            if (cap.n > 0) v->update (cap);
        }
        return v->waveScaleForTest();
    };
    const float clean = lockedScale (false);
    REQUIRE (clean > 1.2f);   // 0.65 / 0.4: room above the 1.0 floor
    CHECK (lockedScale (true) == doctest::Approx (clean).epsilon (0.02));
}
