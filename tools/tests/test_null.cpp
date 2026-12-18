// Null (difference) measurement: kevin-jenkins/biltroy-bench-backlog#51.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsNull.h"

#include <complex>
#include <limits>
#include <random>

namespace
{
constexpr double kSr = 48000.0;

std::vector<float> noise (int n, unsigned seed, float amp = 0.25f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-amp, amp);
    std::vector<float> v ((size_t) n);
    for (auto& s : v) s = d (rng);
    return v;
}

// RBJ peaking EQ.
struct Bell
{
    double b0, b1, b2, a1, a2;
    Bell (double f0, double q, double gainDb, double sr)
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = 2.0 * juce::MathConstants<double>::pi * f0 / sr;
        const double al = std::sin (w) / (2.0 * q), a0 = 1.0 + al / A;
        b0 = (1.0 + al * A) / a0; b1 = -2.0 * std::cos (w) / a0; b2 = (1.0 - al * A) / a0;
        a1 = -2.0 * std::cos (w) / a0; a2 = (1.0 - al / A) / a0;
    }
    std::vector<float> run (const std::vector<float>& x) const
    {
        std::vector<float> y (x.size());
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (size_t i = 0; i < x.size(); ++i)
        {
            const double o = b0 * x[i] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x[i]; y2 = y1; y1 = o; y[i] = (float) o;
        }
        return y;
    }
    std::complex<double> at (double f, double sr) const
    {
        const auto z1 = std::polar (1.0, -2.0 * juce::MathConstants<double>::pi * f / sr), z2 = z1 * z1;
        return (b0 + b1 * z1 + b2 * z2) / (1.0 + a1 * z1 + a2 * z2);
    }
};

void feed (pns::NullEngine& e, const std::vector<float>& pre, const std::vector<float>& post,
           int lag = 0, std::vector<float>* diff = nullptr, size_t invalidBlockAt = SIZE_MAX)
{
    constexpr int blk = 512;
    if (diff) diff->assign (post.size(), 0.0f);
    for (size_t i = 0; i + blk <= pre.size(); i += blk)
        e.push (pre.data() + i, post.data() + i, blk, lag, i != invalidBlockAt, diff ? diff->data() + i : nullptr);
}

std::vector<float> scaled (const std::vector<float>& x, float g)
{
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = g * x[i];
    return y;
}

float binDb (const std::vector<float>& v, double hz)
{
    return v[(size_t) std::lround (hz * pns::NullEngine::kFftSize / kSr)];
}
} // namespace

TEST_CASE ("Null: identical Pre and Post null below -90 dB")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000 * 2, 1);
    std::vector<float> diff;
    feed (e, x, x, 0, &diff);

    pns::NullEngine::Result r; e.getResult (r);
    REQUIRE (r.frames > 10);
    CHECK (r.gain == doctest::Approx (1.0).epsilon (1e-9));
    CHECK (r.nullDepthDb < -90.0);
    CHECK (r.residualDbfs < -90.0);
    for (double hz : { 50.0, 1000.0, 10000.0, 19000.0 })
        CHECK (binDb (r.relativeDb, hz) < -90.0f);
    float diffMax = 0.0f;
    for (size_t i = diff.size() / 2; i < diff.size(); ++i) diffMax = juce::jmax (diffMax, std::abs (diff[i]));
    CHECK (diffMax < 1e-6f);
}

TEST_CASE ("Null: a pure gain change is matched and still nulls")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000 * 2, 2);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = 0.5f * x[i];   // -6.02 dB
    std::vector<float> diff;
    feed (e, x, y, 0, &diff);

    pns::NullEngine::Result r; e.getResult (r);
    CHECK (r.gainDb == doctest::Approx (-6.0206).epsilon (1e-4));
    CHECK (r.nullDepthDb < -90.0);
    // The live difference uses the fitted gain once a frame is in.
    float tailMax = 0.0f;
    for (size_t i = diff.size() / 2; i < diff.size(); ++i) tailMax = juce::jmax (tailMax, std::abs (diff[i]));
    CHECK (tailMax < 1e-5f);
}

TEST_CASE ("Null: a polarity flip is matched, and reported")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 7);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = -x[i];
    feed (e, x, y);
    pns::NullEngine::Result r; e.getResult (r);
    CHECK (r.polarityInverted);
    CHECK (r.gainDb == doctest::Approx (0.0).epsilon (1e-6));
    CHECK (r.nullDepthDb < -90.0);
}

TEST_CASE ("Null: a known EQ gives its curve, |H - g|")
{
    pns::NullEngine e; e.prepare (kSr);
    const Bell bell (1000.0, 1.0, 6.0, kSr);
    const auto x = noise (48000 * 8, 3);
    const auto y = bell.run (x);
    feed (e, x, y);

    pns::NullEngine::Result r; e.getResult (r);
    REQUIRE (r.frames > 50);
    // A boost pulls the least-squares gain a little above 1.
    CHECK (r.gain > 1.0);
    CHECK (r.gain < 1.2);
    for (double hz : { 500.0, 700.0, 1000.0, 1400.0, 2000.0 })
    {
        const double want = 20.0 * std::log10 (std::abs (bell.at (hz, kSr) - r.gain));
        INFO ("at " << hz << " Hz");
        CHECK (std::abs (binDb (r.relativeDb, hz) - want) < 0.5);
    }
    // An EQ does not null.
    CHECK (r.nullDepthDb > -30.0);
}

TEST_CASE ("Null: a change of alignment lag restarts the average")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 4);
    feed (e, x, x, 0);
    pns::NullEngine::Result r; e.getResult (r);
    const int before = r.frames;
    REQUIRE (before > 3);
    feed (e, x, x, 12);
    e.getResult (r);
    CHECK (r.alignLag == 12);
    pns::NullEngine fresh; fresh.prepare (kSr);
    feed (fresh, x, x, 12);
    pns::NullEngine::Result f; fresh.getResult (f);
    CHECK (r.frames == f.frames);    // only frames taken at the new lag
    CHECK (r.nullDepthDb < -90.0);
}

TEST_CASE ("Null: a non-trivial gain nulls to the float floor, well below -90 dB")
{
    // A big gain too: Pre and Post share one FFT (#163), and the louder one's
    // rounding must not land in the quieter one's spectrum.
    for (float g : { 0.7f, 0.01f, 100.0f, 1.0e-6f })
    {
        CAPTURE (g);
        pns::NullEngine e; e.prepare (kSr);
        const auto x = noise (48000 * 2, 8);
        const auto y = scaled (x, g);   // float rounding: not an exact null
        feed (e, x, y);
        pns::NullEngine::Result r; e.getResult (r);
        CHECK (r.gain == doctest::Approx (g).epsilon (1e-5));
        CHECK (r.nullDepthDb < -120.0);
        CHECK (r.nullDepthDb > -190.0);    // a real floor, not the exact-zero -200
    }
}

TEST_CASE ("Null: a Post all but silent next to Pre still counts, as all residual (#163)")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 8);
    const auto y = scaled (x, 1.0e-39f);   // past what float can scale back up to Pre's level
    feed (e, x, y);
    pns::NullEngine::Result r; e.getResult (r);
    CHECK (r.frames > 3);
}

TEST_CASE ("Null: a block of missing Pre doesn't cap the null")
{
    const auto x = noise (48000 * 4, 9);
    const size_t gap = 94 * 512;   // one 512-sample block, about 1 s in
    auto pre = x;
    std::fill (pre.begin() + (long) gap, pre.begin() + (long) gap + 512, 0.0f);   // Pre missed it

    pns::NullEngine marked; marked.prepare (kSr);
    feed (marked, pre, x, 0, nullptr, gap);
    pns::NullEngine::Result r; marked.getResult (r);
    REQUIRE (r.frames > 20);
    CHECK (r.nullDepthDb < -90.0);

    // The same gap not marked invalid does cap the null: the test is not vacuous.
    pns::NullEngine unmarked; unmarked.prepare (kSr);
    feed (unmarked, pre, x);
    unmarked.getResult (r);
    CHECK (r.nullDepthDb > -60.0);
}

TEST_CASE ("Null: silence leaves the average and its levels alone")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000 * 2, 10);
    const auto y = scaled (x, 0.5f);
    feed (e, x, y);
    pns::NullEngine::Result before; e.getResult (before);
    const std::vector<float> quiet ((size_t) 48000 * 10, 0.0f);
    feed (e, quiet, quiet);
    pns::NullEngine::Result after; e.getResult (after);
    // Only the frames that straddle the stop count, and the one still being
    // transformed when `before` was read (#163); ten seconds of silence add nothing.
    CHECK (after.frames <= before.frames + 3);
    CHECK (std::abs (after.postDbfs - before.postDbfs) < 1.0);
}

TEST_CASE ("Null: a Post tail after stop (Pre silent) doesn't wash out the null")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000 * 2, 15);
    feed (e, x, x);
    pns::NullEngine::Result before; e.getResult (before);
    REQUIRE (before.nullDepthDb < -90.0);
    // Ten seconds of stopped transport: Pre is silent, Post keeps a -60 dBFS noise tail.
    const std::vector<float> quiet ((size_t) 48000 * 10, 0.0f);
    const auto tail = noise (48000 * 10, 16, 0.001f);
    feed (e, quiet, tail);
    pns::NullEngine::Result after; e.getResult (after);
    CHECK (after.frames <= before.frames + 3);   // the straddling frames, and the one in flight (#163)
    CHECK (after.nullDepthDb < -60.0);   // only the straddling frames carry any tail
}

TEST_CASE ("Null: a change in the plugin shows within the averaging length")
{
    pns::NullEngine e; e.prepare (kSr);
    // 20 s at gain 0.5, then 25 s at 0.25: about 290 hops, 4.5 averaging lengths,
    // which leaves (1 - 1/64)^290, about 1 %, of the old gain in the fit.
    const auto x = noise (48000 * 45, 11);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = (i < (size_t) 48000 * 20 ? 0.5f : 0.25f) * x[i];
    feed (e, x, y);
    pns::NullEngine::Result r; e.getResult (r);
    CHECK (r.gain == doctest::Approx (0.2525).epsilon (0.01));
}

// A plugin that outputs one NaN or Inf (backlog #138): the frames holding it
// are left out, so the average and the listening gain carry on once it passes.
TEST_CASE ("Null: one non-finite Post sample doesn't poison the average")
{
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 1.0e20f })   // and a runaway level
    {
        INFO ("bad sample " << bad);
        pns::NullEngine e; e.prepare (kSr);
        const auto x = noise (48000 * 4, 21);
        auto y = scaled (x, 0.5f);
        y[(size_t) 48000] = bad;
        feed (e, x, y);
        pns::NullEngine::Result r; e.getResult (r);
        CHECK (r.frames > 0);
        // A poisoned average reads as no signal (NaN fails every > 0 test),
        // and its null depth as the floor: both checked, not just the depth.
        CHECK (r.signalPresent);
        CHECK (std::isfinite (r.nullDepthDb));
        CHECK (r.gainDb == doctest::Approx (-6.0206).epsilon (1e-4));
        CHECK (r.nullDepthDb < -90.0);
        for (float v : r.residualDb) REQUIRE (std::isfinite (v));
    }
}

TEST_CASE ("Null: a finite Post level too large for the FFT doesn't poison the engine")
{
    // 1e36 passes a time-domain finiteness test (its square sums fine in
    // double), but a frame of it overflows the float FFT's bins to Inf. The
    // frames that only touch the run are finite, if absurd, and take their
    // time to average out: what must hold is that nothing goes NaN for good.
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000 * 4, 23);
    auto y = scaled (x, 0.5f);
    std::fill_n (y.begin() + 48000, 4096, 1.0e36f);
    std::vector<float> diff;
    feed (e, x, y, 0, &diff);
    bool allFinite = true;
    for (size_t i = (size_t) 48000 * 3; i < diff.size(); ++i) allFinite = allFinite && std::isfinite (diff[i]);
    CHECK (allFinite);
    pns::NullEngine::Result r; e.getResult (r);
    CHECK (r.signalPresent);
    CHECK (std::isfinite (r.gainDb));
}

TEST_CASE ("Null: the listening gain re-fits after a non-finite Post sample")
{
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
    {
        INFO ("bad sample " << bad);
        pns::NullEngine e; e.prepare (kSr);
        // Gain 0.5 with one bad sample, then the plugin changes to 0.25 at 2 s.
        // The live difference (what Listen plays to the host) must stay finite
        // and follow: by 4 s the fast fit (4 frames) has all but forgotten 0.5.
        const auto x = noise (48000 * 5, 22);
        std::vector<float> y (x.size());
        for (size_t i = 0; i < x.size(); ++i) y[i] = (i < (size_t) 48000 * 2 ? 0.5f : 0.25f) * x[i];
        y[(size_t) 48000] = bad;
        std::vector<float> diff;
        feed (e, x, y, 0, &diff);
        double diffPow = 0.0, changePow = 0.0;
        bool allFinite = true;
        for (size_t i = (size_t) 48000 * 4; i < diff.size(); ++i)
        {
            allFinite = allFinite && std::isfinite (diff[i]);
            diffPow   += (double) diff[i] * diff[i];
            changePow += 0.0625 * (double) x[i] * x[i];   // (0.5 - 0.25)^2: no re-fit at all
        }
        CHECK (allFinite);
        CHECK (diffPow < 1e-4 * changePow);   // within 1 % of the new gain
        CHECK (e.hasFit());
    }
}

TEST_CASE ("Null: a pending reset reads as empty")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 12);
    feed (e, x, x);
    pns::NullEngine::Result r; e.getResult (r);
    REQUIRE (r.frames > 0);
    e.reset();   // no push after it: the audio thread hasn't taken it yet
    e.getResult (r);
    CHECK (r.frames == 0);
    CHECK_FALSE (r.signalPresent);
}

TEST_CASE ("Null: reset clears the average; no frames reads as no result")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 5);
    feed (e, x, x);
    e.reset();
    pns::NullEngine::Result r;
    feed (e, std::vector<float> (512, 0.0f), std::vector<float> (512, 0.0f));
    e.getResult (r);
    CHECK (r.frames == 0);
    CHECK (r.gain == 1.0);
    CHECK_FALSE (r.signalPresent);
    CHECK (r.relativeDb.size() == (size_t) pns::NullEngine::kNumBins);
}

TEST_CASE ("Null through the processor: uses the existing alignment lag")
{
    constexpr int lag = 37;
    const auto x = noise (48000 * 2, 6);
    std::vector<float> y (x.size(), 0.0f);
    for (size_t i = lag; i < x.size(); ++i) y[i] = x[i - lag];   // a plugin with 37 samples of delay

    auto run = [&] (int alignLag)
    {
        PlugNspectrPostProcessor p;
        p.prepareToPlay (kSr, 512);
        p.setTestPreActive (true);
        p.setAlignLag (alignLag);
        p.setNullActive (true);
        juce::AudioBuffer<float> pre (2, (int) x.size()), post (2, (int) x.size());
        for (int c = 0; c < 2; ++c)
        {
            pre.copyFrom  (c, 0, x.data(), (int) x.size());
            post.copyFrom (c, 0, y.data(), (int) y.size());
        }
        p.injectProgramBlock (pre, post);
        pns::NullEngine::Result r;
        p.getNull (r);
        return r;
    };

    const auto aligned = run (lag);
    REQUIRE (aligned.frames > 5);
    CHECK (aligned.alignLag == lag);
    // Aligned Pre is exactly Post here, leading zeros included.
    CHECK (aligned.nullDepthDb < -90.0);

    const auto wrong = run (0);
    CHECK (wrong.nullDepthDb > -10.0);
}

TEST_CASE ("Null through the processor: a channel switch doesn't let the old channel's Pre in")
{
    constexpr int lag = 1000;
    const auto l = noise (48000 * 4, 13), rch = noise (48000 * 4, 14);
    const size_t n = l.size();
    PlugNspectrPostProcessor p;
    p.prepareToPlay (kSr, 512);
    p.setTestPreActive (true);
    p.setAlignLag (lag);
    p.setNullActive (true);
    p.setChannelMode (PlugNspectrPostProcessor::ChanL);
    juce::AudioBuffer<float> pre (2, (int) n), post (2, (int) n);
    pre.copyFrom (0, 0, l.data(), (int) n);
    pre.copyFrom (1, 0, rch.data(), (int) n);
    post.clear();
    for (int c = 0; c < 2; ++c)
        post.copyFrom (c, lag, pre, c, 0, (int) n - lag);   // a plugin with 1000 samples of delay

    auto half = [&] (int start, int len)
    {
        juce::AudioBuffer<float> a (2, len), b (2, len);
        for (int c = 0; c < 2; ++c) { a.copyFrom (c, 0, pre, c, start, len); b.copyFrom (c, 0, post, c, start, len); }
        p.injectProgramBlock (a, b);
    };
    half (0, (int) n / 2);
    p.setChannelMode (PlugNspectrPostProcessor::ChanR);   // the ring still holds 1000 samples of L
    half ((int) n / 2, (int) n / 2);

    pns::NullEngine::Result r;
    p.getNull (r);
    REQUIRE (r.frames > 5);
    CHECK (r.nullDepthDb < -90.0);
}

