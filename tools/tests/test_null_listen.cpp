// Null view engine side: per-band null depth, the headline in words, a reset
// that forgets the gain, and listening to the difference through the processor.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "Engines/Null.h"
#include "Views/NullHeadline.h"

#include <limits>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <random>

namespace
{
using P = PostProcessor;

std::vector<float> noise (int n, unsigned seed, float amp = 0.25f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-amp, amp);
    std::vector<float> v ((size_t) n);
    for (auto& s : v) s = d (rng);
    return v;
}

void feed (scope::NullEngine& e, const std::vector<float>& pre, const std::vector<float>& post,
           std::vector<float>* diff = nullptr)
{
    constexpr int blk = 512;
    if (diff) diff->assign (post.size(), 0.0f);
    for (size_t i = 0; i + blk <= pre.size(); i += blk)
        e.push (pre.data() + i, post.data() + i, blk, 0, true, diff ? diff->data() + i : nullptr);
}

// One-pole high-pass-ish "treble boost": y = x + k * (x - x[-1]). Changes the
// highs a lot and the lows next to nothing.
std::vector<float> trebleBoost (const std::vector<float>& x, float k)
{
    std::vector<float> y (x.size());
    float prev = 0.0f;
    for (size_t i = 0; i < x.size(); ++i) { y[i] = x[i] + k * (x[i] - prev); prev = x[i]; }
    return y;
}

// Noise with most of its power in the lows, like music: one-pole low-pass at
// about 1 kHz. The fitted gain then follows the lows, as it does on programme.
std::vector<float> programme (int n, unsigned seed)
{
    auto x = noise (n, seed, 0.5f);
    const float a = std::exp (-juce::MathConstants<float>::twoPi * 1000.0f / (float) scopetest::kSR);
    float y = 0.0f;
    for (auto& v : x) { y = a * y + (1.0f - a) * v; v = y; }
    return x;
}

scope::NullEngine::Result resultOf (const std::vector<float>& x, const std::vector<float>& y)
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    feed (e, x, y);
    scope::NullEngine::Result r; e.getResult (r);
    return r;
}

// Run the processor on stereo copies of pre/post, in host-sized blocks, with
// listening switched by `listenAt(sampleIndex)`. Returns Post's output (L).
std::vector<float> runListen (P& p, const std::vector<float>& pre, const std::vector<float>& post,
                              const std::function<bool (size_t)>& listenAt, int blk = 512,
                              const std::function<void (size_t)>& before = {})
{
    std::vector<float> out (post.size(), 0.0f);
    for (size_t s = 0; s + (size_t) blk <= post.size(); s += (size_t) blk)
    {
        if (before) before (s);
        p.setNullListen (listenAt (s));
        juce::AudioBuffer<float> a (2, blk), b (2, blk);
        for (int c = 0; c < 2; ++c) { a.copyFrom (c, 0, pre.data() + s, blk); b.copyFrom (c, 0, post.data() + s, blk); }
        p.injectProgramBlock (a, b);
        for (int i = 0; i < blk; ++i)
        {
            CHECK (b.getSample (1, i) == b.getSample (0, i));   // the difference goes to every channel
            out[s + (size_t) i] = b.getSample (0, i);
        }
    }
    return out;
}

float maxStep (const std::vector<float>& v, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from + 1; i < to; ++i) m = juce::jmax (m, std::abs (v[i] - v[i - 1]));
    return m;
}
float maxAbs (const std::vector<float>& v, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from; i < to; ++i) m = juce::jmax (m, std::abs (v[i]));
    return m;
}
std::vector<float> sine (size_t n, double hz, float amp)
{
    std::vector<float> v (n);
    for (size_t i = 0; i < n; ++i) v[i] = amp * (float) std::sin (juce::MathConstants<double>::twoPi * hz * (double) i / scopetest::kSR);
    return v;
}
} // namespace

TEST_CASE ("Null bands: a treble boost leaves the lows nulled and the highs not")
{
    const auto x = programme (48000 * 2, 21);
    const auto r = resultOf (x, trebleBoost (x, 0.5f));
    REQUIRE (r.signalPresent);
    for (size_t b = 0; b < 3; ++b) CHECK (r.bandValid[b]);
    // Lows < Mids < Highs in what is left, and far apart at the ends.
    CHECK (r.bandDepthDb[0] < r.bandDepthDb[1]);
    CHECK (r.bandDepthDb[1] < r.bandDepthDb[2]);
    CHECK (r.bandDepthDb[2] - r.bandDepthDb[0] > 10.0);
    // The broadband figure sits between the best and the worst band.
    CHECK (r.nullDepthDb <= r.bandDepthDb[2] + 0.01);
    CHECK (r.nullDepthDb >= r.bandDepthDb[0] - 0.01);
}

TEST_CASE ("Null headline: identical Pre and Post say so, below -90 dB")
{
    const auto x = noise (48000 * 2, 22);
    const auto h = scope::nullHeadline (resultOf (x, x));
    REQUIRE (h.hasDepth);
    CHECK (h.depthDb < -90.0);
    CHECK (h.text.startsWith ("Nulls to -"));
    CHECK (h.text.contains ("Post is identical to Pre"));
    CHECK_FALSE (h.text.contains ("level match"));
}

TEST_CASE ("Null headline: names the level match and the polarity flip")
{
    const auto x = noise (48000 * 2, 23);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = -0.5f * x[i];
    const auto h = scope::nullHeadline (resultOf (x, y));
    CHECK (h.text.contains ("identical"));
    CHECK (h.text.contains ("-6.0 dB level match and a polarity flip"));
}

TEST_CASE ("Null headline: a real change says how much, and where most")
{
    const auto x = programme (48000 * 2, 24);
    const auto h = scope::nullHeadline (resultOf (x, trebleBoost (x, 2.0f)));
    REQUIRE (h.hasDepth);
    CHECK (h.depthDb > scope::kNullSubtleDb);
    CHECK (h.text.startsWith ("Nulls only to -"));
    CHECK (h.text.contains ("most in the Highs"));
}

TEST_CASE ("Null headline: no audio asks for some")
{
    scope::NullEngine::Result r;
    const auto h = scope::nullHeadline (r);
    CHECK_FALSE (h.hasDepth);
    CHECK (h.text.startsWith ("Play some audio"));
}

TEST_CASE ("Null: a new session forgets the gain and isn't live until its first fit; a reset keeps both")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000, 25);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = 0.25f * x[i];
    feed (e, x, y);
    REQUIRE (e.hasFit());

    // Start over (or a channel switch): the average restarts, listening goes on.
    e.reset();
    std::vector<float> d (512);
    CHECK (e.push (x.data(), y.data(), 512, 0, true, d.data()));
    CHECK (maxAbs (d, 0, 512) < 1e-5f);   // still the 0.25 gain

    // A new session with a different chain (unity gain): not live until it
    // fits, and the old 0.25 gain (which would play 75 % of Pre) is gone.
    e.startSession();
    bool anyLive = false;
    size_t i = 0;
    for (; i + 512 <= (size_t) scope::NullEngine::kFftSize - 512; i += 512)
    {
        anyLive |= e.push (x.data() + i, x.data() + i, 512, 0, true, d.data());
        CHECK (maxAbs (d, 0, 512) < 1e-6f);   // gain forgotten: x - 1.0 * x
    }
    CHECK_FALSE (anyLive);
    CHECK_FALSE (e.hasFit());
    for (; i + 512 <= x.size(); i += 512) e.push (x.data() + i, x.data() + i, 512, 0, true, d.data());
    CHECK (e.hasFit());
    CHECK (e.push (x.data(), x.data(), 512, 0, true, d.data()));
}

TEST_CASE ("Null listen through the processor: off leaves Post alone")
{
    P p;
    p.prepareToPlay (scopetest::kSR, 512);
    p.setTestPreActive (true);
    p.setNullActive (true);
    const auto x = noise (48000, 26), y = trebleBoost (x, 0.3f);
    const auto out = runListen (p, x, y, [] (size_t) { return false; });
    for (size_t i = 0; i < out.size() - 512; ++i) REQUIRE (out[i] == y[i]);
}

TEST_CASE ("Null listen through the processor: fades in and out without a click, and nulls")
{
    // A -6 dB plugin on a 100 Hz sine. A sine's own steps are tiny, so any
    // jump in the output is a click.
    const size_t n = 48000 * 2;
    const auto x = sine (n, 100.0, 0.5f);
    std::vector<float> y (n);
    for (size_t i = 0; i < n; ++i) y[i] = 0.5f * x[i];
    const float sineStep = (float) (juce::MathConstants<double>::twoPi * 100.0 / scopetest::kSR * 0.25);

    P p;
    p.prepareToPlay (scopetest::kSR, 512);
    p.setTestPreActive (true);
    p.setNullActive (true);
    // Listen from the very first block (before any fit), off again at 1.5 s.
    const size_t offAt = n * 3 / 4;
    const auto out = runListen (p, x, y, [&] (size_t s) { return s < offAt; });

    // No click anywhere: switching on before a fit fades Post out to silence,
    // the first fit fades the difference in, switching off fades Post back.
    CHECK (maxStep (out, 0, out.size() - 512) < 2.0f * sineStep);
    // Before the first fit (one 8192-sample frame), once Post has faded out:
    // silence, not Post and not post - 1.0 * pre.
    const size_t fade = (size_t) (P::kListenFadeMs * 1e-3 * scopetest::kSR) + 1;
    CHECK (maxAbs (out, fade, 8192) == 0.0f);
    // While listening with a fit, the -6 dB plugin nulls.
    CHECK (maxAbs (out, n / 2, offAt) < 1e-5f);
    // After switching off (plus the 10 ms fade), it is Post again.
    const size_t offBlock = (offAt + 511) / 512 * 512;   // listening is set per 512-sample block
    const size_t back = offBlock + fade;
    for (size_t i = back; i < n - 512; ++i) REQUIRE (out[i] == y[i]);
}

TEST_CASE ("Null: where Pre isn't real, the difference is silence, not Post")
{
    scope::NullEngine e; e.prepare (scopetest::kSR);
    const auto x = noise (48000, 27);
    feed (e, x, x);
    REQUIRE (e.hasFit());
    // A missed Pre block: aligned Pre is zero-filled, so post - g * pre would
    // be Post at full level. The block is marked invalid; it must be silent.
    std::vector<float> zero (512, 0.0f), diff (512, 1.0f);
    e.push (zero.data(), x.data(), 512, 0, false, diff.data());
    CHECK (maxAbs (diff, 0, diff.size()) == 0.0f);
    // Per sample: only the samples marked not real are silent.
    std::vector<uint8_t> real (512, 1);
    std::fill (real.begin() + 256, real.end(), (uint8_t) 0);
    std::vector<float> half (x.begin(), x.begin() + 512);
    std::fill (half.begin() + 256, half.end(), 0.0f);
    e.push (half.data(), x.data(), 512, 0, false, diff.data(), real.data());
    CHECK (maxAbs (diff, 0, 256) < 1e-5f);     // real: nulls
    CHECK (maxAbs (diff, 256, 512) == 0.0f);   // not real: silence, not Post
    // A lag change: the aligned Pre jumps, so the whole block is silence and
    // the gain isn't real for it.
    CHECK_FALSE (e.push (x.data(), x.data(), 512, 7, true, diff.data()));
    CHECK (maxAbs (diff, 0, diff.size()) == 0.0f);
}

TEST_CASE ("Null listen through the processor: only while the null is active")
{
    P p;
    p.prepareToPlay (scopetest::kSR, 512);
    p.setTestPreActive (true);
    p.setNullActive (false);
    const auto x = noise (48000, 28);
    const auto out = runListen (p, x, x, [] (size_t) { return true; });
    for (size_t i = 0; i < out.size() - 512; ++i) REQUIRE (out[i] == x[i]);
}

//==============================================================================
// Edges with a plugin that does NOT null, so a hard step at any edge shows:
// Pre = 0.3 sin 100 Hz + 0.3 sin 150 Hz, the plugin doubles
// the 150 Hz part. The fitted gain is 1.5 (least squares over both tones),
// so the steady difference is -0.15 at 100 Hz and +0.15 at 150 Hz: rms 0.15.
namespace
{
struct EqCase
{
    size_t n = 48000 * 3;
    std::vector<float> pre, post;
    float stepBound = 0.0f;   // more than any step the signals themselves make
    EqCase (int latency = 0)
    {
        pre.resize (n); post.resize (n);
        for (size_t i = 0; i < n; ++i)
        {
            const double t = (double) i / scopetest::kSR;
            pre[i] = (float) (0.3 * std::sin (juce::MathConstants<double>::twoPi * 100.0 * t)
                            + 0.3 * std::sin (juce::MathConstants<double>::twoPi * 150.0 * t));
        }
        for (size_t i = 0; i < n; ++i)
        {
            const size_t j = i >= (size_t) latency ? i - (size_t) latency : 0;
            const double t = (double) j / scopetest::kSR;
            post[i] = i >= (size_t) latency
                    ? (float) (0.3 * std::sin (juce::MathConstants<double>::twoPi * 100.0 * t)
                             + 0.6 * std::sin (juce::MathConstants<double>::twoPi * 150.0 * t))
                    : 0.0f;
        }
        // Post's largest step is 0.9 * 2 pi * 150 / 48000 = 0.018; a 10 ms
        // fade of a 0.9 signal adds 0.9 / 480 = 0.002.
        stepBound = 0.03f;
    }
};

std::unique_ptr<P> listeningProcessor()
{
    auto p = std::make_unique<P>();
    p->prepareToPlay (scopetest::kSR, 512);
    p->setTestPreActive (true);
    p->setNullActive (true);
    return p;
}

float rmsOf (const std::vector<float>& v, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i) s += (double) v[i] * v[i];
    return (float) std::sqrt (s / (double) std::max<size_t> (1, to - from));
}
} // namespace

TEST_CASE ("Null listen edges: the first fit fades the difference in")
{
    EqCase c;
    auto p = listeningProcessor();
    const auto out = runListen (*p, c.pre, c.post, [] (size_t) { return true; });
    CHECK (maxStep (out, 0, c.n - 512) < c.stepBound);
    // And the difference does play.
    CHECK (rmsOf (out, c.n / 2, c.n - 512) == doctest::Approx (0.15).epsilon (0.05));
}

TEST_CASE ("Null listen edges: leaving the tab (null off) fades back to Post")
{
    EqCase c;
    auto p = listeningProcessor();
    const size_t at = 48000 * 3 / 2;
    const auto out = runListen (*p, c.pre, c.post, [] (size_t) { return true; }, 512,
                                [&] (size_t s) { if (s >= at) p->setNullActive (false); });
    CHECK (maxStep (out, 0, c.n - 512) < c.stepBound);
    for (size_t i = at + 512 + 481; i < c.n - 512; ++i) REQUIRE (out[i] == c.post[i]);
}

TEST_CASE ("Null listen edges: Start over and a channel switch don't click")
{
    EqCase c;
    for (int which = 0; which < 2; ++which)
    {
        CAPTURE (which);
        auto p = listeningProcessor();
        const size_t at = 48000 * 3 / 2;
        bool done = false;
        const auto out = runListen (*p, c.pre, c.post, [] (size_t) { return true; }, 512,
                                    [&] (size_t s)
                                    {
                                        if (s < at || done) return;
                                        done = true;
                                        if (which == 0) p->resetNull();
                                        else            p->setChannelMode (P::ChanL);   // L = R here: same signal
                                    });
        CHECK (maxStep (out, 0, c.n - 512) < c.stepBound);
        // Still playing the difference afterwards.
        CHECK (rmsOf (out, c.n - 48000 / 2, c.n - 512) == doctest::Approx (0.15).epsilon (0.05));
    }
}

TEST_CASE ("Null listen edges: a missed Pre block fades out ahead of it, and back in after")
{
    // The ring shows the gap `lag` samples before it plays: with 2048 samples
    // of latency the gate has a full fade before it, and only the missed
    // block itself is silent, not the real Pre ahead of it.
    for (int blk : { 512, 64 })
    {
        CAPTURE (blk);
        EqCase c (2048);
        auto p = listeningProcessor();
        p->setAlignLag (2048);
        const size_t at = 144 * 512;   // a multiple of both block sizes
        const auto out = runListen (*p, c.pre, c.post, [] (size_t) { return true; }, blk,
                                    [&] (size_t s) { if (s == at) p->missPreBlockForTest(); });
        CHECK (maxStep (out, 0, c.n - 512) < c.stepBound);
        // Playing up to a fade before the missed block plays (at + 2048)...
        CHECK (rmsOf (out, at, at + 2048 - 600) == doctest::Approx (0.15).epsilon (0.05));
        // ...silent on it...
        CHECK (maxAbs (out, at + 2048, at + 2048 + (size_t) blk) == 0.0f);
        // ...and back to the difference a fade after it.
        CHECK (rmsOf (out, at + 2048 + (size_t) blk + 600, at + 48000 / 4) == doctest::Approx (0.15).epsilon (0.05));
    }
}

TEST_CASE ("Null listen edges: a lag increase after a missed Pre block never plays the zeros as real Pre")
{
    // A missed block leaves zeros in the ring. Once the read position has
    // passed them, a larger lag reads back over them: they must still count
    // as missing, or post - g * 0 plays raw Post.
    for (int dl : { 2560, 3072 })
    {
        CAPTURE (dl);
        EqCase c;
        auto pre = c.pre;
        const size_t at = 180 * 512, change = at + 1024;
        std::fill (pre.begin() + (long) at, pre.begin() + (long) at + 512, 0.0f);   // Pre never arrived
        auto p = listeningProcessor();
        const auto out = runListen (*p, pre, c.post, [] (size_t) { return true; }, 512,
                                    [&] (size_t s)
                                    {
                                        if (s == at)     p->missPreBlockForTest();
                                        if (s == change) p->setAlignLag (dl);
                                    });
        // Where the new lag reads the missed block: silence, not Post. (Away
        // from it the output may touch Post's level: the lag is wrong for
        // this plugin, so the difference is large and the cap holds it to
        // Post's own envelope.)
        CHECK (maxAbs (out, at + (size_t) dl, at + (size_t) dl + 512) == 0.0f);
        CHECK (maxStep (out, change, change + 8192) < c.stepBound);
    }
}

TEST_CASE ("Null listen edges: with no latency a missed Pre block is silence, never Post, and fades back in")
{
    for (int blk : { 512, 64 })
    {
        CAPTURE (blk);
        EqCase c;
        auto p = listeningProcessor();
        const size_t at = 144 * 512;   // a multiple of both block sizes
        const auto out = runListen (*p, c.pre, c.post, [] (size_t) { return true; }, blk,
                                    [&] (size_t s) { if (s == at) p->missPreBlockForTest(); });
        // The cut can't be seen coming (accepted), but it is to silence...
        CHECK (maxAbs (out, at, at + (size_t) blk) == 0.0f);
        // ...and every other edge, the way back included, is smooth.
        CHECK (maxStep (out, 0, at - 1) < c.stepBound);
        CHECK (maxStep (out, at + (size_t) blk - 1, c.n - 512) < c.stepBound);
        CHECK (rmsOf (out, at + (size_t) blk + 600, at + 48000 / 4) == doctest::Approx (0.15).epsilon (0.05));
    }
}

TEST_CASE ("Null listen edges: a re-prepare while listening starts over from Post, and plays again")
{
    // A re-prepare forgets the gain: the next block must be Post (fading to
    // the difference once the new session fits), never Post minus an
    // unscaled Pre. And it restarts the ring's timeline, so a stale mark not
    // yet read (a missed Pre block within `lag` of it) must go too, or it
    // lands on the new timeline as a phantom gap.
    for (int lag : { 0, 2048 })
    {
        CAPTURE (lag);
        EqCase c (lag);
        auto p = listeningProcessor();
        p->setAlignLag (lag);
        const size_t prep = 80 * 512;
        float postPeak = 0.0f;
        for (float v : c.post) postPeak = juce::jmax (postPeak, std::abs (v));
        const auto out = runListen (*p, c.pre, c.post, [] (size_t) { return true; }, 512,
                                    [&] (size_t s)
                                    {
                                        if (s == prep - 512) p->missPreBlockForTest();
                                        if (s == prep)       p->prepareToPlay (scopetest::kSR, 512);
                                    });
        REQUIRE (std::abs (c.post[prep] - (c.post[prep] - c.pre[prep])) > 0.1f);
        CHECK (std::abs (out[prep] - c.post[prep]) < 0.01f);
        CHECK (maxStep (out, prep, c.n - 512) < c.stepBound);
        CHECK (maxAbs (out, prep, c.n - 512) <= postPeak * 1.0001f);
        // Where the old mark would land on the new timeline (positions
        // prep - 512 .. prep - 1, read `lag` later), it plays.
        const size_t ghost = prep + (prep - 512) + (size_t) lag;
        CHECK (maxAbs (out, ghost, ghost + 512) > 0.1f);   // a sine of 0.15 rms, not silence
        CHECK (rmsOf (out, c.n - 48000 / 2, c.n - 512) == doctest::Approx (0.15).epsilon (0.05));
    }
}

TEST_CASE ("Null listen edges: a lag change fades out and in, and a wrong lag is never louder than Post")
{
    EqCase c;
    auto p = listeningProcessor();
    const size_t at = 48000;
    float postPeak = 0.0f;
    for (float v : c.post) postPeak = juce::jmax (postPeak, std::abs (v));
    const auto out = runListen (*p, c.pre, c.post, [] (size_t) { return true; }, 512,
                                [&] (size_t s) { if (s >= at) p->setAlignLag (160); });   // a wrong lag
    CHECK (maxStep (out, 0, c.n - 512) < c.stepBound);
    CHECK (maxAbs (out, 0, c.n - 512) <= postPeak * 1.0001f);
}

TEST_CASE ("Null listen edges: a polarity flip in the plugin is capped at Post and re-fits fast")
{
    EqCase c;
    const size_t at = 48000;
    auto flipped = c.post;
    for (size_t i = at; i < c.n; ++i) flipped[i] = -flipped[i];
    auto p = listeningProcessor();
    const auto out = runListen (*p, c.pre, flipped, [] (size_t) { return true; });
    float postPeak = 0.0f;
    for (float v : flipped) postPeak = juce::jmax (postPeak, std::abs (v));
    // Never louder than Post, even right after the flip (2x Post uncapped).
    CHECK (maxAbs (out, 0, c.n - 512) <= postPeak * 1.0001f);
    // Within 0.6 s it is the flipped plugin's own difference again (g = -1.5): rms 0.15.
    CHECK (rmsOf (out, at + 48000 * 6 / 10, c.n - 512) == doctest::Approx (0.15).epsilon (0.05));
}

TEST_CASE ("Null listen edges: an offline render never plays the difference")
{
    EqCase c;
    auto p = listeningProcessor();
    p->setNonRealtime (true);
    const auto out = runListen (*p, c.pre, c.post, [] (size_t) { return true; });
    for (size_t i = 0; i < c.n - 512; ++i) REQUIRE (out[i] == c.post[i]);
}

TEST_CASE ("Null listen edges: host bypass and back fades in again")
{
    EqCase c;
    auto p = listeningProcessor();
    // Block-aligned; at `to` Post and the difference differ by about 0.5, so
    // a jump between them can't hide (at some instants the two are equal).
    const size_t from = 48128, to = 50176;
    std::vector<float> out (c.n, 0.0f);
    juce::MidiBuffer m;
    for (size_t s = 0; s + 512 <= c.n; s += 512)
    {
        p->setNullListen (true);
        juce::AudioBuffer<float> a (2, 512), b (2, 512);
        for (int ch = 0; ch < 2; ++ch) { a.copyFrom (ch, 0, c.pre.data() + s, 512); b.copyFrom (ch, 0, c.post.data() + s, 512); }
        if (s >= from && s < to) p->processBlockBypassed (b, m);
        else                     p->injectProgramBlock (a, b);
        for (int i = 0; i < 512; ++i) out[s + (size_t) i] = b.getSample (0, i);
    }
    // Into the bypass the host jumps to dry Post (its own business); coming
    // back must fade, not jump.
    REQUIRE (std::abs (c.post[to] - out[to + 2000]) > 0.0f);   // it does go back to the difference
    CHECK (maxStep (out, to - 1, c.n - 512) < c.stepBound);
}

// A NaN or Inf from the plugin while listening: nothing non-finite is
// played to the host, and the cap still holds afterwards. One Inf used to
// leave the cap's envelope at Inf for good, so a later polarity flip played
// at twice Post.
TEST_CASE ("Null listen edges: a non-finite Post sample plays nothing non-finite, and the cap still holds")
{
    EqCase c;
    auto post = c.post;
    float postPeak = 0.0f;
    for (float v : post) postPeak = juce::jmax (postPeak, std::abs (v));
    const size_t flipAt = 96000;
    for (size_t i = flipAt; i < c.n; ++i) post[i] = -post[i];
    post[24000] = std::numeric_limits<float>::infinity();
    post[36000] = std::numeric_limits<float>::quiet_NaN();
    auto p = listeningProcessor();
    const auto out = runListen (*p, c.pre, post, [] (size_t) { return true; });
    size_t bad = 0;
    for (float v : out) if (! std::isfinite (v)) ++bad;
    CHECK (bad == 0);
    CHECK (maxAbs (out, flipAt, c.n - 512) <= postPeak * 1.0001f);
}
