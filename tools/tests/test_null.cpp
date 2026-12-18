// Null (difference) measurement in Post's engine.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "Engines/Null.h"

#include <complex>
#include <limits>
#include <random>

namespace
{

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

void feed (scope::NullEngine& e, const std::vector<float>& pre, const std::vector<float>& post,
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
    return v[(size_t) std::lround (hz * scope::NullEngine::kFftSize / scopetest::kSR)];
}
} // namespace

TEST_CASE ("Null: identical Pre and Post null below -90 dB")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000 * 2, 1);
    std::vector<float> diff;
    feed (e, x, x, 0, &diff);

    scope::NullEngine::Result r; e.getResult (r);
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
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000 * 2, 2);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = 0.5f * x[i];   // -6.02 dB
    std::vector<float> diff;
    feed (e, x, y, 0, &diff);

    scope::NullEngine::Result r; e.getResult (r);
    CHECK (r.gainDb == doctest::Approx (-6.0206).epsilon (1e-4));
    CHECK (r.nullDepthDb < -90.0);
    // The live difference uses the fitted gain once a frame is in.
    float tailMax = 0.0f;
    for (size_t i = diff.size() / 2; i < diff.size(); ++i) tailMax = juce::jmax (tailMax, std::abs (diff[i]));
    CHECK (tailMax < 1e-5f);
}

TEST_CASE ("Null: a polarity flip is matched, and reported")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000, 7);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = -x[i];
    feed (e, x, y);
    scope::NullEngine::Result r; e.getResult (r);
    CHECK (r.polarityInverted);
    CHECK (r.gainDb == doctest::Approx (0.0).epsilon (1e-6));
    CHECK (r.nullDepthDb < -90.0);
}

TEST_CASE ("Null: a known EQ gives its curve, |H - g|")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const Bell bell (1000.0, 1.0, 6.0, scopetest::kSR);
    const auto x = noise (48000 * 8, 3);
    const auto y = bell.run (x);
    feed (e, x, y);

    scope::NullEngine::Result r; e.getResult (r);
    REQUIRE (r.frames > 50);
    // A boost pulls the least-squares gain a little above 1.
    CHECK (r.gain > 1.0);
    CHECK (r.gain < 1.2);
    for (double hz : { 500.0, 700.0, 1000.0, 1400.0, 2000.0 })
    {
        const double want = 20.0 * std::log10 (std::abs (bell.at (hz, scopetest::kSR) - r.gain));
        INFO ("at " << hz << " Hz");
        CHECK (std::abs (binDb (r.relativeDb, hz) - want) < 0.5);
    }
    // An EQ does not null.
    CHECK (r.nullDepthDb > -30.0);
}

TEST_CASE ("Null: a change of alignment lag restarts the average")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000, 4);
    feed (e, x, x, 0);
    scope::NullEngine::Result r; e.getResult (r);
    const int before = r.frames;
    REQUIRE (before > 3);
    feed (e, x, x, 12);
    e.getResult (r);
    CHECK (r.alignLag == 12);
    scope::NullEngine fresh; fresh.prepare (scopetest::kSR);
    feed (fresh, x, x, 12);
    scope::NullEngine::Result f; fresh.getResult (f);
    CHECK (r.frames == f.frames);    // only frames taken at the new lag
    CHECK (r.nullDepthDb < -90.0);
}

TEST_CASE ("Null: a non-trivial gain nulls to the float floor, well below -90 dB")
{
    // A big gain too: Pre and Post share one FFT, and the louder one's
    // rounding must not land in the quieter one's spectrum.
    for (float g : { 0.7f, 0.01f, 100.0f, 1.0e-6f })
    {
        CAPTURE (g);
        scope::NullEngine e; e.prepare (scopetest::kSR);
        const auto x = noise (48000 * 2, 8);
        const auto y = scaled (x, g);   // float rounding: not an exact null
        feed (e, x, y);
        scope::NullEngine::Result r; e.getResult (r);
        CHECK (r.gain == doctest::Approx (g).epsilon (1e-5));
        CHECK (r.nullDepthDb < -120.0);
        CHECK (r.nullDepthDb > -190.0);    // a real floor, not the exact-zero -200
    }
}

TEST_CASE ("Null: a Post all but silent next to Pre still counts, as all residual")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000, 8);
    const auto y = scaled (x, 1.0e-39f);   // past what float can scale back up to Pre's level
    feed (e, x, y);
    scope::NullEngine::Result r; e.getResult (r);
    CHECK (r.frames > 3);
}

TEST_CASE ("Null: a block of missing Pre doesn't cap the null")
{
    const auto x = noise (48000 * 4, 9);
    const size_t gap = 94 * 512;   // one 512-sample block, about 1 s in
    auto pre = x;
    std::fill (pre.begin() + (long) gap, pre.begin() + (long) gap + 512, 0.0f);   // Pre missed it

    scope::NullEngine marked; marked.prepare (scopetest::kSR);
    feed (marked, pre, x, 0, nullptr, gap);
    scope::NullEngine::Result r; marked.getResult (r);
    REQUIRE (r.frames > 20);
    CHECK (r.nullDepthDb < -90.0);

    // The same gap not marked invalid does cap the null: the test is not vacuous.
    scope::NullEngine unmarked; unmarked.prepare (scopetest::kSR);
    feed (unmarked, pre, x);
    unmarked.getResult (r);
    CHECK (r.nullDepthDb > -60.0);
}

TEST_CASE ("Null: silence leaves the average and its levels alone")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000 * 2, 10);
    const auto y = scaled (x, 0.5f);
    feed (e, x, y);
    scope::NullEngine::Result before; e.getResult (before);
    const std::vector<float> quiet ((size_t) 48000 * 10, 0.0f);
    feed (e, quiet, quiet);
    scope::NullEngine::Result after; e.getResult (after);
    // Only the frames that straddle the stop count, and the one still being
    // transformed when `before` was read; ten seconds of silence add nothing.
    CHECK (after.frames <= before.frames + 3);
    CHECK (std::abs (after.postDbfs - before.postDbfs) < 1.0);
}

TEST_CASE ("Null: a Post tail after stop (Pre silent) doesn't wash out the null")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000 * 2, 15);
    feed (e, x, x);
    scope::NullEngine::Result before; e.getResult (before);
    REQUIRE (before.nullDepthDb < -90.0);
    // Ten seconds of stopped transport: Pre is silent, Post keeps a -60 dBFS noise tail.
    const std::vector<float> quiet ((size_t) 48000 * 10, 0.0f);
    const auto tail = noise (48000 * 10, 16, 0.001f);
    feed (e, quiet, tail);
    scope::NullEngine::Result after; e.getResult (after);
    CHECK (after.frames <= before.frames + 3);   // the straddling frames, and the one in flight
    CHECK (after.nullDepthDb < -60.0);   // only the straddling frames carry any tail
}

TEST_CASE ("Null: a change in the plugin shows within the averaging length")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    // 20 s at gain 0.5, then 25 s at 0.25: about 290 hops, 4.5 averaging lengths,
    // which leaves (1 - 1/64)^290, about 1 %, of the old gain in the fit.
    const auto x = noise (48000 * 45, 11);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = (i < (size_t) 48000 * 20 ? 0.5f : 0.25f) * x[i];
    feed (e, x, y);
    scope::NullEngine::Result r; e.getResult (r);
    CHECK (r.gain == doctest::Approx (0.2525).epsilon (0.01));
}

// A plugin that outputs one NaN or Inf: the frames holding it
// are left out, so the average and the listening gain carry on once it passes.
TEST_CASE ("Null: one non-finite Post sample doesn't poison the average")
{
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 1.0e20f })   // and a runaway level
    {
        INFO ("bad sample " << bad);
        scope::NullEngine e; e.prepare (scopetest::kSR);
        const auto x = noise (48000 * 4, 21);
        auto y = scaled (x, 0.5f);
        y[(size_t) 48000] = bad;
        feed (e, x, y);
        scope::NullEngine::Result r; e.getResult (r);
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
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000 * 4, 23);
    auto y = scaled (x, 0.5f);
    std::fill_n (y.begin() + 48000, 4096, 1.0e36f);
    std::vector<float> diff;
    feed (e, x, y, 0, &diff);
    bool allFinite = true;
    for (size_t i = (size_t) 48000 * 3; i < diff.size(); ++i) allFinite = allFinite && std::isfinite (diff[i]);
    CHECK (allFinite);
    scope::NullEngine::Result r; e.getResult (r);
    CHECK (r.signalPresent);
    CHECK (std::isfinite (r.gainDb));
}

TEST_CASE ("Null: the listening gain re-fits after a non-finite Post sample")
{
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
    {
        INFO ("bad sample " << bad);
        scope::NullEngine e; e.prepare (scopetest::kSR);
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
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000, 12);
    feed (e, x, x);
    scope::NullEngine::Result r; e.getResult (r);
    REQUIRE (r.frames > 0);
    e.reset();   // no push after it: the audio thread hasn't taken it yet
    e.getResult (r);
    CHECK (r.frames == 0);
    CHECK_FALSE (r.signalPresent);
}

TEST_CASE ("Null: reset clears the average; no frames reads as no result")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000, 5);
    feed (e, x, x);
    e.reset();
    scope::NullEngine::Result r;
    feed (e, std::vector<float> (512, 0.0f), std::vector<float> (512, 0.0f));
    e.getResult (r);
    CHECK (r.frames == 0);
    CHECK (r.gain == 1.0);
    CHECK_FALSE (r.signalPresent);
    CHECK (r.relativeDb.size() == (size_t) scope::NullEngine::kNumBins);
}

TEST_CASE ("Null through the processor: uses the existing alignment lag")
{
    constexpr int lag = 37;
    const auto x = noise (48000 * 2, 6);
    std::vector<float> y (x.size(), 0.0f);
    for (size_t i = lag; i < x.size(); ++i) y[i] = x[i - lag];   // a plugin with 37 samples of delay

    auto run = [&] (int alignLag)
    {
        PostProcessor p;
        p.prepareToPlay (scopetest::kSR, 512);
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
        scope::NullEngine::Result r;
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
    PostProcessor p;
    p.prepareToPlay (scopetest::kSR, 512);
    p.setTestPreActive (true);
    p.setAlignLag (lag);
    p.setNullActive (true);
    p.setChannelMode (PostProcessor::ChanL);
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
    p.setChannelMode (PostProcessor::ChanR);   // the ring still holds 1000 samples of L
    half ((int) n / 2, (int) n / 2);

    scope::NullEngine::Result r;
    p.getNull (r);
    REQUIRE (r.frames > 5);
    CHECK (r.nullDepthDb < -90.0);
}


//==============================================================================
// What the difference holds: Deep, Shallow or Compressing.
namespace
{
// Noise whose level steps between loud and quiet every `stepSamples`, like
// music's phrases: a compressor's cut moves with it.
std::vector<float> steppedNoise (int n, unsigned seed, int stepSamples)
{
    auto v = noise (n, seed, 1.0f);
    for (size_t i = 0; i < v.size(); ++i)
        v[i] *= ((i / (size_t) stepSamples) % 2 == 0) ? 0.5f : 0.05f;
    return v;
}

// A feed-forward compressor: RMS detector (10 ms), hard knee, then make-up.
// releaseMs > 0: the cut also eases back over that time once the level
// falls, as a mix bus compressor's does. meanCutDb: its average cut over
// the audio, before make-up.
std::vector<float> compress (const std::vector<float>& x, double thresholdDb, double ratio, double& meanCutDb,
                             double makeupDb = 0.0, double releaseMs = 0.0, double sr = scopetest::kSR)
{
    std::vector<float> y (x.size());
    const double k = std::exp (-1.0 / (0.010 * sr));
    const double rel = releaseMs > 0.0 ? std::exp (-1.0 / (releaseMs * 0.001 * sr)) : 0.0;
    double ms = 0.0, cutSum = 0.0, held = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        ms = k * ms + (1.0 - k) * (double) x[i] * x[i];
        const double levelDb = 10.0 * std::log10 (juce::jmax (ms, 1e-12)) + 3.01;   // re a full-scale sine
        const double target = juce::jmax (0.0, levelDb - thresholdDb) * (1.0 - 1.0 / ratio);
        held = target >= held ? target : rel * held + (1.0 - rel) * target;
        const double cutDb = held;
        cutSum += cutDb;
        y[i] = (float) (x[i] * std::pow (10.0, (makeupDb - cutDb) / 20.0));
    }
    meanCutDb = cutSum / (double) x.size();
    return y;
}

// A second-order high-pass (RBJ), for a static cut in the lows.
std::vector<float> highPass (const std::vector<float>& x, double f0)
{
    const double w = 2.0 * juce::MathConstants<double>::pi * f0 / scopetest::kSR, al = std::sin (w) / (2.0 * 0.7071), c = std::cos (w);
    const double a0 = 1.0 + al, b0 = (1.0 + c) / 2.0 / a0, b1 = -(1.0 + c) / a0, b2 = b0, a1 = -2.0 * c / a0, a2 = (1.0 - al) / a0;
    std::vector<float> y (x.size());
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double o = b0 * x[i] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x[i]; y2 = y1; y1 = o; y[i] = (float) o;
    }
    return y;
}

// Music-like: the stepped noise through a low shelf, so the lows hold most
// of the power, as in a mix.
std::vector<float> bassHeavy (int n, unsigned seed)
{
    return Bell (80.0, 0.5, 15.0, scopetest::kSR).run (steppedNoise (n, seed, 12000));
}

// A dense, steady mix: a pad that never stops under a hit on every beat
// (120 bpm), as a loop is. Its level moves only within each beat, so a
// compressor on it moves the level less than on music with phrases.
std::vector<float> denseLoop (int n, unsigned seed, double sr = scopetest::kSR)
{
    auto pad = Bell (200.0, 0.5, 9.0, sr).run (noise (n, seed, 0.12f));
    const auto hits = noise (n, seed + 1, 1.0f);
    const int beat = (int) (sr / 2.0);
    for (int i = 0; i < n; ++i)
        pad[(size_t) i] += hits[(size_t) i] * 0.6f * (float) std::exp (-(double) (i % beat) / sr * 9.0);
    return pad;
}

// A feedback delay, 30 % wet, 50 ms: its tail spills from loud phrases into
// quiet ones.
std::vector<float> delayed (const std::vector<float>& x, float feedback, double sr = scopetest::kSR)
{
    std::vector<float> wet (x.size(), 0.0f), y (x.size());
    const size_t d = (size_t) (0.050 * sr);
    for (size_t i = 0; i < x.size(); ++i)
    {
        wet[i] = x[i] + (i >= d ? feedback * wet[i - d] : 0.0f);
        y[i] = 0.7f * x[i] + 0.3f * wet[i];
    }
    return y;
}

scope::NullEngine::Result measure (const std::vector<float>& pre, const std::vector<float>& post, double sr = scopetest::kSR)
{
    scope::NullEngine e; e.prepare (sr);
    feed (e, pre, post);
    scope::NullEngine::Result r;
    e.getResult (r);
    return r;
}

constexpr int kLen = 48000 * 8;

// The case the Null tab would show over the run, read as its view reads it
// every 0.1 s: the first reading shown at the edges, later ones settled.
struct Shown
{
    bool everCompressing = false;
    scope::NullEngine::Depth last = scope::NullEngine::Depth::Deep;
};
Shown shownOver (const std::vector<float>& pre, const std::vector<float>& post)
{
    using E = scope::NullEngine;
    E e; e.prepare (scopetest::kSR);
    Shown out;
    bool shown = false;
    constexpr int chunk = 4608;   // 9 blocks of 512: ~0.1 s
    for (size_t at = 0; at + chunk <= pre.size(); at += chunk)
    {
        const std::vector<float> a (pre.begin() + (std::ptrdiff_t) at, pre.begin() + (std::ptrdiff_t) (at + chunk)),
                                 b (post.begin() + (std::ptrdiff_t) at, post.begin() + (std::ptrdiff_t) (at + chunk));
        feed (e, a, b);
        E::Result r;
        e.getResult (r);
        if (r.frames == 0 || ! r.signalPresent) { shown = false; continue; }
        out.last = shown ? E::settle (out.last, r.nullDepthDb, r.movingLevelDb, r.rideFrames)
                         : E::depthOf (r.nullDepthDb, r.movingLevelDb, r.rideFrames);
        shown = true;
        out.everCompressing = out.everCompressing || out.last == E::Depth::Compressing;
    }
    return out;
}
} // namespace

TEST_CASE ("Null depth: a compressor at about 8 dB of gain reduction reads Compressing, with make-up or not")
{
    using D = scope::NullEngine::Depth;
    const auto x = bassHeavy (kLen, 41);
    double meanCut = 0.0;
    const auto y = compress (x, -26.0, 3.5, meanCut);
    REQUIRE (meanCut > 6.0);
    REQUIRE (meanCut < 12.0);
    const auto r = measure (x, y);
    REQUIRE (r.signalPresent);
    CHECK (r.nullDepthDb > -scope::NullEngine::kShallowNullDb);
    CHECK (r.movingLevelDb >= scope::NullEngine::kMovingLevelDb);
    CHECK (r.depth == D::Compressing);

    // Make-up gain moves the level up as a whole: the cut still moves.
    const auto made = measure (x, compress (x, -26.0, 3.5, meanCut, 8.0));
    CHECK (made.depth == D::Compressing);
}

TEST_CASE ("Null depth: a bus compressor on a dense loop reads Compressing")
{
    // Its level moves only within each beat and its release smooths the cut,
    // so it moves less than one on music with phrases: about 1.8 dB, where an
    // edge at 2 dB would call it a static change.
    using D = scope::NullEngine::Depth;
    const auto x = denseLoop (kLen, 61);
    double meanCut = 0.0;
    const auto r = measure (x, compress (x, -26.0, 3.5, meanCut, 0.0, 250.0));
    REQUIRE (meanCut > 6.0);
    CHECK (r.nullDepthDb > -scope::NullEngine::kShallowNullDb);
    CHECK (r.movingLevelDb >= scope::NullEngine::kMovingLevelDb);
    CHECK (r.movingLevelDb < 2.0);   // the case this edge is set for
    CHECK (r.depth == D::Compressing);
}

TEST_CASE ("Null depth: a gate that shuts now and then reads Compressing")
{
    // Phrases of 1.2 s at full level, then 0.25 s 6 dB down, which the gate
    // (10 ms detector, 1 ms open, 50 ms close) shuts. A few readings in
    // each cycle depart by the cap; the rest by nothing.
    using D = scope::NullEngine::Depth;
    auto x = noise (kLen, 71, 1.0f);
    const int cycle = (int) (1.45 * scopetest::kSR), quiet = (int) (0.25 * scopetest::kSR);
    for (int i = 0; i < kLen; ++i) x[(size_t) i] *= (i % cycle) >= cycle - quiet ? 0.25f : 0.5f;
    x = Bell (80.0, 0.5, 15.0, scopetest::kSR).run (x);
    std::vector<float> y (x.size());
    const double det = std::exp (-1.0 / (0.010 * scopetest::kSR)), open = std::exp (-1.0 / (0.001 * scopetest::kSR)), shut = std::exp (-1.0 / (0.050 * scopetest::kSR));
    double power = 0.0;
    for (const float v : x) power += (double) v * v;
    const double threshold = 0.5 * power / (double) x.size();   // about 3 dB under the phrases, 3 dB over the quiet
    double ms = 0.0, g = 1.0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        ms = det * ms + (1.0 - det) * (double) x[i] * x[i];
        const double target = ms > threshold ? 1.0 : 0.0;
        const double c = target > g ? open : shut;
        g = c * g + (1.0 - c) * target;
        y[i] = (float) (g * x[i]);
    }
    const auto r = measure (x, y);
    CHECK (r.nullDepthDb > -scope::NullEngine::kShallowNullDb);
    CHECK (r.movingLevelDb >= scope::NullEngine::kMovingLevelDb);
    CHECK (r.depth == D::Compressing);
}

TEST_CASE ("Null depth: a hard clipper is never shown as Compressing, though its first readings swing")
{
    // Memoryless: what it does to a frame depends on that frame alone, but
    // the first readings, against an average of a few frames, swing over the
    // edge. Called on the full average, it never shows.
    using D = scope::NullEngine::Depth;
    for (const unsigned seed : { 81u, 82u, 83u })
    {
        CAPTURE (seed);
        const auto x = bassHeavy (kLen, seed);
        std::vector<float> y (x.size());
        for (size_t i = 0; i < x.size(); ++i) y[i] = juce::jlimit (-0.25f, 0.25f, x[i]);
        const auto s = shownOver (x, y);
        CHECK_FALSE (s.everCompressing);
        CHECK (s.last == D::Shallow);
    }
}

TEST_CASE ("Null depth: a dropout is let go soon, and one after the first seconds never shows")
{
    // 400 ms of silence from the plugin is a few readings at the cap. Early
    // in a run, before the average is whole, those few weigh enough to show
    // for a few seconds; the cap that would keep them out entirely would
    // also hide a gate (above). Later, they never show.
    using D = scope::NullEngine::Depth;
    const auto x = bassHeavy (kLen * 3 / 2, 44);
    for (const int at : { 1, 2, 3, 4, 6 })
    {
        CAPTURE (at);
        auto y = highPass (x, 150.0);
        std::fill (y.begin() + 48000 * at, y.begin() + 48000 * at + 19200, 0.0f);   // 400 ms
        const auto s = shownOver (x, y);
        if (at >= 3) CHECK_FALSE (s.everCompressing);
        CHECK (s.last == D::Shallow);   // let go by 12 s
    }
}

TEST_CASE ("Null depth: a 3 dB EQ bell reads Deep")
{
    using D = scope::NullEngine::Depth;
    const auto x = bassHeavy (kLen, 42);
    const auto r = measure (x, Bell (1000.0, 2.0, 3.0, scopetest::kSR).run (x));
    REQUIRE (r.signalPresent);
    CHECK (r.nullDepthDb <= -scope::NullEngine::kShallowNullDb);
    CHECK (r.depth == D::Deep);
}

TEST_CASE ("Null depth: heavy static EQ and trims read Shallow, boost or cut")
{
    // None of these moves the level: the null is shallow, and each frame is
    // what the plugin's fixed response predicts.
    using D = scope::NullEngine::Depth;
    const auto x = bassHeavy (kLen, 43);
    for (const auto& [name, y] : { std::pair { std::string ("+12 dB bell"), Bell (2000.0, 0.7, 12.0, scopetest::kSR).run (x) },
                                   std::pair { std::string ("-12 dB low bell, trimmed 6 dB"), scaled (Bell (150.0, 0.5, -12.0, scopetest::kSR).run (x), 0.5f) },
                                   std::pair { std::string ("150 Hz high-pass"), highPass (x, 150.0) } })
    {
        CAPTURE (name);
        const auto r = measure (x, y);
        REQUIRE (r.signalPresent);
        CHECK (r.nullDepthDb > -scope::NullEngine::kShallowNullDb);
        CHECK (r.movingLevelDb < scope::NullEngine::kMovingLevelDb);
        CHECK (r.depth == D::Shallow);
    }
}

TEST_CASE ("Null depth: a compressor deep enough to null reads Deep")
{
    using D = scope::NullEngine::Depth;
    const auto x = bassHeavy (kLen, 44);
    double meanCut = 0.0;
    const auto r = measure (x, compress (x, -9.0, 1.5, meanCut));
    CHECK (r.nullDepthDb <= -scope::NullEngine::kShallowNullDb);
    CHECK (r.depth == D::Deep);
}

TEST_CASE ("Null depth: the thresholds decide at their edges")
{
    using E = scope::NullEngine;
    using D = E::Depth;
    const double shallow = -E::kShallowNullDb + 0.1;
    CHECK (E::depthOf (-E::kShallowNullDb, 10.0, E::kMinRideFrames) == D::Deep);
    CHECK (E::depthOf (shallow, 0.0, E::kMinRideFrames) == D::Shallow);
    CHECK (E::depthOf (shallow, E::kMovingLevelDb - 0.01, E::kMinRideFrames) == D::Shallow);
    CHECK (E::depthOf (shallow, E::kMovingLevelDb, E::kMinRideFrames) == D::Compressing);
    // Too few frames read to tell: not called moving yet.
    CHECK (E::depthOf (shallow, 10.0, E::kMinRideFrames - 1) == D::Shallow);
}

TEST_CASE ("Null depth: the first second isn't called compressing")
{
    // A compressor, but only ~1 s of it: the minimum readings hold the call
    // back, so one transient can't set it.
    using D = scope::NullEngine::Depth;
    const auto x = bassHeavy (48000, 47);
    double meanCut = 0.0;
    const auto r = measure (x, compress (x, -26.0, 3.5, meanCut));
    CHECK (r.rideFrames < scope::NullEngine::kMinRideFrames);
    CHECK (r.depth != D::Compressing);
}

TEST_CASE ("Null depth: a muted stretch counts as a big move, not an endless one")
{
    // Post muted for the last half: each muted frame counts the cap at
    // most (uncapped, it reads the floor's 200 dB).
    const auto x = bassHeavy (kLen, 46);
    auto y = x;
    std::fill (y.begin() + kLen / 2, y.end(), 0.0f);
    const auto r = measure (x, y);
    REQUIRE (r.signalPresent);
    CHECK (r.movingLevelDb > scope::NullEngine::kMovingLevelDb);
    CHECK (r.movingLevelDb <= scope::NullEngine::kMaxFrameMoveDb);
}

TEST_CASE ("Null depth: a fade over a plugin's noise floor isn't read as a moving level")
{
    // A static EQ whose Post carries a noise floor of its own (-60 dBFS), on
    // music that fades out over the second half: deep in the fade the noise
    // floor, not the music, sets Post's level. Those frames are left out,
    // so it still reads Shallow.
    using D = scope::NullEngine::Depth;
    auto x = bassHeavy (kLen, 48);
    for (size_t i = (size_t) kLen / 2; i < x.size(); ++i)
    {
        const double t = (double) (i - (size_t) kLen / 2) / (double) (kLen / 2);   // 0..1 over the fade
        x[i] *= (float) std::pow (10.0, -90.0 * t / 20.0);
    }
    auto y = highPass (x, 150.0);
    const auto hiss = noise (kLen, 49, 1.0e-3f);
    for (size_t i = 0; i < y.size(); ++i) y[i] += hiss[i];
    const auto r = measure (x, y);
    CHECK (r.movingLevelDb < scope::NullEngine::kMovingLevelDb);
    CHECK (r.depth == D::Shallow);
}

TEST_CASE ("Null depth: one dropout doesn't make a static EQ read Compressing")
{
    // 400 ms of silence from the plugin (a preset change, a flushed buffer):
    // a few frames at the cap, too few to carry the average.
    using D = scope::NullEngine::Depth;
    const auto x = bassHeavy (kLen, 50);
    auto y = highPass (x, 150.0);
    std::fill (y.begin() + 48000 * 4, y.begin() + 48000 * 4 + 19200, 0.0f);
    for (int seconds : { 5, 8 })   // just after it, and later
    {
        CAPTURE (seconds);
        const std::vector<float> xs (x.begin(), x.begin() + 48000 * seconds), ys (y.begin(), y.begin() + 48000 * seconds);
        const auto r = measure (xs, ys);
        CHECK (r.movingLevelDb < scope::NullEngine::kMovingLevelDb);
        CHECK (r.depth == D::Shallow);
    }
}

TEST_CASE ("Null depth: a delay's tail isn't read as a moving level")
{
    // A feedback delay, 30 % wet, 50 ms, feedback 0.6: after a loud phrase
    // its tail spills into the quiet one, which no frame's own Pre predicts.
    // That stays well under the edge; the null is shallow.
    using D = scope::NullEngine::Depth;
    const auto x = bassHeavy (kLen, 51);
    const auto r = measure (x, delayed (x, 0.6f));
    CHECK (r.movingLevelDb < scope::NullEngine::kMovingLevelDb);
    CHECK (r.depth == D::Shallow);
}

TEST_CASE ("Null depth: the moving level reads the same at 96 kHz as at 48 kHz")
{
    // A frame is a fixed number of points, half as long at 96 kHz; a
    // reading spans the same time, so the edges mean the same at any rate.
    using D = scope::NullEngine::Depth;
    for (const double sr : { 48000.0, 96000.0 })
    {
        CAPTURE (sr);
        const int n = (int) (8.0 * sr);
        double meanCut = 0.0;
        const auto loop = denseLoop (n, 61, sr);
        const auto c = measure (loop, compress (loop, -26.0, 3.5, meanCut, 0.0, 250.0, sr), sr);
        CHECK (c.movingLevelDb == doctest::Approx (1.8).epsilon (0.15));
        CHECK (c.depth == D::Compressing);

        auto phrases = noise (n, 51, 1.0f);
        const size_t step = (size_t) (0.25 * sr);
        for (size_t i = 0; i < phrases.size(); ++i) phrases[i] *= ((i / step) % 2 == 0) ? 0.5f : 0.05f;
        phrases = Bell (80.0, 0.5, 15.0, sr).run (phrases);
        const auto d = measure (phrases, delayed (phrases, 0.6f, sr), sr);
        CHECK (d.movingLevelDb < 0.9 * scope::NullEngine::kMovingLevelDb);
        CHECK (d.depth == D::Shallow);
    }
}

TEST_CASE ("Null depth: a case is entered at its edge and held until the reading is its hysteresis back")
{
    using E = scope::NullEngine;
    using D = E::Depth;
    const int n = E::kMinRideFrames;
    const double edge = -E::kShallowNullDb, h = E::kDepthHysteresisDb;
    // Deep is entered at the edge (where the headline says the change is
    // small) and held until the null is a hysteresis over it.
    CHECK (E::settle (D::Shallow, edge + 0.01, 0.0, n) == D::Shallow);
    CHECK (E::settle (D::Shallow, edge, 0.0, n) == D::Deep);
    CHECK (E::settle (D::Deep, edge + h - 0.01, 0.0, n) == D::Deep);
    CHECK (E::settle (D::Deep, edge + h + 0.01, 0.0, n) == D::Shallow);
    // Compressing likewise, on the moving level: entered at kMovingLevelDb.
    const double shallow = edge + 5.0, m = E::kMovingLevelDb, mh = E::kMoveHysteresisDb;
    CHECK (E::settle (D::Shallow, shallow, m - 0.01, n) == D::Shallow);
    CHECK (E::settle (D::Shallow, shallow, m, n) == D::Compressing);
    CHECK (E::settle (D::Compressing, shallow, m - mh + 0.01, n) == D::Compressing);
    CHECK (E::settle (D::Compressing, shallow, m - mh - 0.01, n) == D::Shallow);
    CHECK (E::settle (D::Compressing, shallow, 10.0, n - 1) == D::Shallow);
}

TEST_CASE ("Null depth: Start over forgets the moving level")
{
    using D = scope::NullEngine::Depth;
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = bassHeavy (kLen, 45);
    double meanCut = 0.0;
    feed (e, x, compress (x, -26.0, 3.5, meanCut));
    scope::NullEngine::Result r;
    e.getResult (r);
    REQUIRE (r.depth == D::Compressing);

    e.reset();
    feed (e, x, highPass (x, 150.0));   // another plugin now: a static EQ
    e.getResult (r);
    CHECK (r.movingLevelDb < scope::NullEngine::kMovingLevelDb);
    CHECK (r.depth == D::Shallow);

    // The count starts again too: a second after Start over is too soon to
    // call, whatever came before.
    feed (e, x, compress (x, -26.0, 3.5, meanCut));
    e.getResult (r);
    REQUIRE (r.depth == D::Compressing);
    e.reset();
    const std::vector<float> second (x.begin(), x.begin() + 48000);
    feed (e, second, highPass (second, 150.0));
    e.getResult (r);
    CHECK (r.rideFrames < scope::NullEngine::kMinRideFrames);
    CHECK (r.depth == D::Shallow);
}
