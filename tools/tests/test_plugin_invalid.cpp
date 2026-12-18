// The plugin under test putting out NaN or Inf: the averages hold at the last
// good measurement, and Post says so while it lasts.
#include "doctest.h"
#include "helpers.h"
#include "sweep_helpers.h"
#include "Engines/DriveFamily.h"
#include "Post/PostProcessor.h"
#include "Dsp/InvalidOutput.h"
#include "Engines/Analysis.h"

#include <array>

#include <cmath>
#include <limits>
#include <memory>
#include <vector>

namespace
{
using P = PostProcessor;
constexpr int    kBlk = 512;
const int kHold = (int) (scope::InvalidOutputWatch::kHoldSeconds * scopetest::kSR);
const uint32_t kHoldMs = (uint32_t) (scope::InvalidOutputWatch::kHoldSeconds * 1000.0);

// One block through the watch: a sine, with `bad` at sample `at` if at >= 0.
void pushBlock (scope::InvalidOutputWatch& w, uint32_t nowMs, int at = -1,
                float bad = std::numeric_limits<float>::quiet_NaN(), int channel = 0)
{
    std::vector<float> l (kBlk), r (kBlk);
    for (int i = 0; i < kBlk; ++i) l[(size_t) i] = r[(size_t) i] = 0.5f * (float) std::sin (0.05 * i);
    if (at >= 0) (channel == 0 ? l : r)[(size_t) at] = bad;
    const float* ch[] = { l.data(), r.data() };
    w.push (ch, 2, kBlk, [nowMs] { return nowMs; });
}
} // namespace

TEST_CASE ("Plugin output: a NaN or Inf sets the warning, and it clears after the hold")
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    for (float bad : { nan, inf, -inf })
        for (int channel : { 0, 1 })
        {
            CAPTURE (bad);
            CAPTURE (channel);
            scope::InvalidOutputWatch w;
            w.prepare (scopetest::kSR);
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

TEST_CASE ("Plugin output: the warning clears when the host stops calling, not stuck on")
{
    scope::InvalidOutputWatch w;
    w.prepare (scopetest::kSR);
    const uint32_t t0 = 5000;
    pushBlock (w, t0, 0);
    // No more blocks (transport stopped, bypassed): wall-clock time clears it.
    CHECK (w.recent (t0 + kHoldMs - 1));
    CHECK_FALSE (w.recent (t0 + kHoldMs));
    // The millisecond counter wrapping round doesn't hold it on.
    scope::InvalidOutputWatch v;
    v.prepare (scopetest::kSR);
    pushBlock (v, 0xFFFFFF00u, 0);
    CHECK (v.recent (0xFFFFFF00u + 100u));
    CHECK_FALSE (v.recent (0xFFFFFF00u + kHoldMs + 10u));
}

TEST_CASE ("Plugin output: a plugin that keeps putting out NaN keeps the warning on")
{
    scope::InvalidOutputWatch w;
    w.prepare (scopetest::kSR);
    uint32_t t = 100;
    for (int k = 0; k < 400; ++k, t += 10)   // 4 s of blocks, every one with a NaN
    {
        pushBlock (w, t, k % kBlk);
        REQUIRE (w.recent (t));
    }
}

TEST_CASE ("Plugin output: a value too large for the analysis counts as invalid")
{
    scope::InvalidOutputWatch w;
    w.prepare (scopetest::kSR);
    pushBlock (w, 0, 10, 9.0e4f);   // +99 dBFS: absurd, but not yet counted
    CHECK_FALSE (w.recent (0));
    pushBlock (w, 0, 10, -2.0e5f);
    CHECK (w.recent (0));
}

TEST_CASE ("Plugin output: a host calling in blocks longer than the hold neither hides it nor makes it blink")
{
    // 32768 samples at 48 kHz is 683 ms, over kHoldSeconds.
    const int big = 32768;
    std::vector<float> l (big, 0.1f), r (big, 0.1f);
    const float* ch[] = { l.data(), r.data() };
    scope::InvalidOutputWatch w;
    w.prepare (scopetest::kSR);
    l[0] = std::numeric_limits<float>::quiet_NaN();   // at the block's very start
    uint32_t t = 1000;
    w.push (ch, 2, big, [t] { return t; });
    CHECK (w.recent (t));
    // Every block bad, 683 ms apart: on all the way between them.
    for (int k = 0; k < 4; ++k)
    {
        CHECK (w.recent (t + 682));
        t += 683;
        w.push (ch, 2, big, [t] { return t; });
        CHECK (w.recent (t));
    }
    // Good blocks after: on through the next one, off after two.
    l[0] = 0.1f;
    w.push (ch, 2, big, [t] { return t; });
    CHECK (w.recent (t + 683));
    w.push (ch, 2, big, [t] { return t; });
    CHECK_FALSE (w.recent (t + 1366));
}

TEST_CASE ("Plugin output: a reader whose clock is behind the audio thread's stamp sees it on")
{
    scope::InvalidOutputWatch w;
    w.prepare (scopetest::kSR);
    pushBlock (w, 2001, 0);
    CHECK (w.recent (2000));   // read its clock a moment before the block was stamped
}

TEST_CASE ("Plugin output: an old stamp is old however long ago, not on again after 25 days")
{
    scope::InvalidOutputWatch w;
    w.prepare (scopetest::kSR);
    pushBlock (w, 0, 0);   // and then the host never calls again (bypassed)
    CHECK_FALSE (w.recent (0x80000000u + 10u));
    CHECK_FALSE (w.recent (0xFFFFF000u));
    CHECK (w.recent (0xFFFFFF00u));   // a reader whose clock is a little behind the stamp
}

TEST_CASE ("Plugin output: gain reduction leaves out windows holding NaN or Inf")
{
    std::vector<float> pre (4096, 0.5f), post (4096, 0.25f);
    post[100] = std::numeric_limits<float>::quiet_NaN();
    post[3000] = std::numeric_limits<float>::infinity();
    const auto gr = scope::analysis::gainReduction (pre.data(), post.data(), 4096, 512);
    CHECK (gr.audible);
    CHECK (std::isfinite (gr.meanDb));
    CHECK (gr.meanDb == doctest::Approx (-6.02).epsilon (0.01));
}

TEST_CASE ("Plugin output: Post's processor reads the plugin's output before anything writes it")
{
    auto p = std::make_unique<PostProcessor>();
    p->prepareToPlay (scopetest::kSR, kBlk);
    p->setTestPreActive (true);
    auto run = [&] (int blocks, bool nan)
    {
        for (int b = 0; b < blocks; ++b)
        {
            juce::AudioBuffer<float> pre (2, kBlk), post (2, kBlk);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < kBlk; ++i)
                    pre.setSample (c, i, 0.25f * (float) std::sin (0.03 * i)), post.setSample (c, i, 0.25f * (float) std::sin (0.03 * i));
            if (nan) for (int i = 0; i < kBlk; ++i) post.setSample (1, i, std::numeric_limits<float>::quiet_NaN());   // the whole block, every channel's level
            p->injectProgramBlock (pre, post);
        }
    };
    static uint32_t now = 1000;
    p->setMsClockForTest ([] { return now; });   // wall-clock time stands still: only audio clears it
    run (20, false);
    CHECK_FALSE (p->pluginOutputInvalid());
    const auto before = p->getRms();
    const float inputDb = p->getPostInputDb();
    run (1, true);
    CHECK (p->pluginOutputInvalid());
    // Its levels hold rather than turn NaN (a view's smoothing would keep it).
    CHECK (std::isfinite (p->getRms().postDb));
    CHECK (p->getRms().postDb == before.postDb);
    CHECK (p->getPostInputDb() == inputDb);
    run (kHold / kBlk + 2, false);
    CHECK_FALSE (p->pluginOutputInvalid());

    // The host stops calling: wall-clock time clears it.
    run (1, true);
    REQUIRE (p->pluginOutputInvalid());
    now += 499;
    CHECK (p->pluginOutputInvalid());
    now += 1;
    CHECK_FALSE (p->pluginOutputInvalid());

    // The spectra hold, Pre's with Post's, through a NaN block and through
    // a blow-up, then move again once the plugin recovers.
    std::array<float, P::kNumSpecBins> sp {}, sq {}, sr {}, hp {}, hq {}, hr {};
    auto playMusic = [&] (int blocks, float postScale, bool nanPost, double phase)
    {
        for (int b = 0; b < blocks; ++b)
        {
            juce::AudioBuffer<float> pre (2, kBlk), post (2, kBlk);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < kBlk; ++i)
                {
                    const float x = 0.25f * (float) std::sin (phase * (b * kBlk + i));
                    pre.setSample (c, i, x);
                    post.setSample (c, i, nanPost && i == 5 ? std::numeric_limits<float>::quiet_NaN() : postScale * x);
                }
            p->injectProgramBlock (pre, post);
        }
    };
    for (int k = 0; k < 2; ++k)   // a NaN, then a blow-up still under Inf
    {
        CAPTURE (k);
        playMusic (kHold / kBlk + 8, 1.0f, false, 0.03);   // clean, and the hold long gone
        p->getToneSpectra (hp, hq, hr);
        if (k == 0) playMusic (40, 1.0f, true, 0.11);       // the music changes under NaN
        else        playMusic (40, 1.0e20f, false, 0.11);
        p->getToneSpectra (sp, sq, sr);
        CHECK (sp == hp);   // nothing moved: Pre held with Post
        CHECK (sq == hq);
        playMusic (kHold / kBlk + 8, 1.0f, false, 0.11);   // recovered: it moves again
        p->getToneSpectra (sp, sq, sr);
        CHECK (sq != hq);
    }

    // Pre's own NaN: Post's level still moves.
    {
        juce::AudioBuffer<float> pre (2, kBlk), post (2, kBlk);
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < kBlk; ++i)
                pre.setSample (c, i, std::numeric_limits<float>::quiet_NaN()), post.setSample (c, i, 0.01f);
        p->injectProgramBlock (pre, post);
        CHECK (p->getRms().postDb == doctest::Approx (-40.0).epsilon (0.01));
        CHECK (std::isfinite (p->getRms().preDb));
    }

    // A new session starts clear.
    run (1, true);
    REQUIRE (p->pluginOutputInvalid());
    p->prepareToPlay (scopetest::kSR, kBlk);
    CHECK_FALSE (p->pluginOutputInvalid());
}

TEST_CASE ("Plugin output: the capture ring writes NaN and Inf as silence, and finite samples as they are")
{
    auto p = std::make_unique<PostProcessor>();
    p->prepareToPlay (scopetest::kSR, kBlk);
    juce::AudioBuffer<float> pre (3, 8), post (3, 8);
    for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 8; ++i) { pre.setSample (c, i, 0.1f * (float) i); post.setSample (c, i, 0.2f * (float) i); }
    post.setSample (0, 2, std::numeric_limits<float>::quiet_NaN());
    post.setSample (1, 3, std::numeric_limits<float>::infinity());
    pre .setSample (2, 4, -std::numeric_limits<float>::infinity());
    post.setSample (2, 5, 1.0e20f);   // finite: drawn as it is
    p->injectTestCapture (pre, post, -12.0f, -12.0f);
    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;
    REQUIRE (p->readCaptureSince (pos, outPre, outPost) == 8);
    CHECK (outPost.getSample (0, 2) == 0.0f);
    CHECK (outPost.getSample (1, 3) == 0.0f);
    CHECK (outPre .getSample (2, 4) == 0.0f);
    CHECK (outPost.getSample (2, 5) == 1.0e20f);
    CHECK (outPost.getSample (0, 1) == doctest::Approx (0.2f));
    CHECK (outPre .getSample (2, 7) == doctest::Approx (0.7f));
    CHECK (p->captureInvalidEnd() == 6);   // just past the 1e20 at 5, the last bad one
    p->injectTestCapture (pre, post, -12.0f, -12.0f);
    CHECK (p->captureInvalidEnd() == 14);
    juce::AudioBuffer<float> good (3, 8);
    good.clear();
    p->injectTestCapture (good, good, -12.0f, -12.0f);
    CHECK (p->captureInvalidEnd() == 14);  // clean samples leave it where it was
}

TEST_CASE ("Plugin output: through the THD sweep, a cycle holding NaN or a runaway level is never filed")
{
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), 1.0e20f })
    {
        CAPTURE (bad);
        auto p = scopetest::sweepPost (0);
        p->setDriveFamilyOn (true);
        auto playOne = [&] (bool spoil)
        {
            p->setSweepLength (0);
            const float db = p->withSweepCommand ({}).testToneLevelDb;
            auto feed = scopetest::feedFor (0);
            feed.amp = std::pow (10.0, db / 20.0);
            feed.device = [spoil, bad] (int at, double x) { return spoil && at == 5000 ? (double) bad : x; };
            feed.run (*p, feed.plan.cycleSamples + scopetest::kBlk);
            p->analyseSweepPendingForTest();
            return db;
        };
        CHECK (playOne (false) == -30.0f);
        scope::DriveFamilyResult r;
        p->getDriveFamily (r);
        REQUIRE (r.validCount() == 1);
        // The plugin spoils the next cycle: not filed, and the level is asked for again.
        CHECK (playOne (true) == -18.0f);
        p->getDriveFamily (r);
        CHECK (r.validCount() == 1);
        CHECK (p->withSweepCommand ({}).testToneLevelDb == -18.0f);
        CHECK (playOne (false) == -18.0f);
        p->getDriveFamily (r);
        CHECK (r.validCount() == 2);
    }
}
