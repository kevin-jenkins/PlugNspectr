// The plugin under test putting out NaN or Inf (kevin-jenkins/biltroy-bench-backlog#138):
// the averages hold at the last good measurement, and Post says so while it
// lasts.
#include "doctest.h"
#include "PluginProcessor.h"
#include "PnsInvalidOutput.h"

#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace
{
constexpr double kSr = 48000.0;
constexpr int    kBlk = 512;
const int kHold = (int) (pns::InvalidOutputWatch::kHoldSeconds * kSr);
const uint32_t kHoldMs = (uint32_t) (pns::InvalidOutputWatch::kHoldSeconds * 1000.0);

// One block through the watch: a sine, with `bad` at sample `at` if at >= 0.
void pushBlock (pns::InvalidOutputWatch& w, uint32_t nowMs, int at = -1,
                float bad = std::numeric_limits<float>::quiet_NaN(), int channel = 0)
{
    std::vector<float> l (kBlk), r (kBlk);
    for (int i = 0; i < kBlk; ++i) l[(size_t) i] = r[(size_t) i] = 0.5f * (float) std::sin (0.05 * i);
    if (at >= 0) (channel == 0 ? l : r)[(size_t) at] = bad;
    const float* ch[] = { l.data(), r.data() };
    w.push (ch, 2, kBlk, [nowMs] { return nowMs; });
}
} // namespace

TEST_CASE ("Plugin output (#138): a NaN or Inf sets the warning, and it clears after the hold")
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (float bad : { nan, inf, -inf })
        for (int channel : { 0, 1 })
        {
            CAPTURE (bad);
            CAPTURE (channel);
            pns::InvalidOutputWatch w;
            w.prepare (kSr);
            const uint32_t t0 = 1000;
            pushBlock (w, t0);
            CHECK_FALSE (w.recent (t0));

            pushBlock (w, t0, 300, bad, channel);   // one sample, anywhere in a block
            CHECK (w.recent (t0));

            // Good audio: still set just short of the hold, clear at it.
            int played = 0;
            while (played + kBlk < kHold) { pushBlock (w, t0); played += kBlk; }
            CHECK (w.recent (t0));
            pushBlock (w, t0);
            CHECK_FALSE (w.recent (t0));
        }
}

TEST_CASE ("Plugin output (#138): the warning clears when the host stops calling, not stuck on")
{
    pns::InvalidOutputWatch w;
    w.prepare (kSr);
    const uint32_t t0 = 5000;
    pushBlock (w, t0, 0);
    // No more blocks (transport stopped, bypassed): wall-clock time clears it.
    CHECK (w.recent (t0 + kHoldMs - 1));
    CHECK_FALSE (w.recent (t0 + kHoldMs));
    // The millisecond counter wrapping round doesn't hold it on.
    pns::InvalidOutputWatch v;
    v.prepare (kSr);
    pushBlock (v, 0xFFFFFF00u, 0);
    CHECK (v.recent (0xFFFFFF00u + 100u));
    CHECK_FALSE (v.recent (0xFFFFFF00u + kHoldMs + 10u));
}

TEST_CASE ("Plugin output (#138): a plugin that keeps putting out NaN keeps the warning on")
{
    pns::InvalidOutputWatch w;
    w.prepare (kSr);
    uint32_t t = 100;
    for (int k = 0; k < 400; ++k, t += 10)   // 4 s of blocks, every one with a NaN
    {
        pushBlock (w, t, k % kBlk);
        REQUIRE (w.recent (t));
    }
}

TEST_CASE ("Plugin output (#138): Post's processor reads the plugin's output before anything writes it")
{
    auto p = std::make_unique<PlugNspectrPostProcessor>();
    p->prepareToPlay (kSr, kBlk);
    p->setTestPreActive (true);
    auto run = [&] (int blocks, bool nan)
    {
        for (int b = 0; b < blocks; ++b)
        {
            juce::AudioBuffer<float> pre (2, kBlk), post (2, kBlk);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < kBlk; ++i)
                    pre.setSample (c, i, 0.25f * (float) std::sin (0.03 * i)), post.setSample (c, i, 0.25f * (float) std::sin (0.03 * i));
            if (nan) post.setSample (1, 7, std::numeric_limits<float>::quiet_NaN());
            p->injectProgramBlock (pre, post);
        }
    };
    run (20, false);
    CHECK_FALSE (p->pluginOutputInvalid());
    run (1, true);
    CHECK (p->pluginOutputInvalid());
    run (kHold / kBlk + 2, false);
    CHECK_FALSE (p->pluginOutputInvalid());

    // A new session starts clear.
    run (1, true);
    REQUIRE (p->pluginOutputInvalid());
    p->prepareToPlay (kSr, kBlk);
    CHECK_FALSE (p->pluginOutputInvalid());
}
