// Null view engine side (kevin-jenkins/biltroy-bench-backlog#53): per-band
// null depth, the headline in words, a reset that forgets the gain, and
// listening to the difference through the processor.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsNull.h"

#include <cmath>
#include <functional>
#include <memory>
#include <random>

namespace
{
constexpr double kSr = 48000.0;
using P = PlugNspectrPostProcessor;

std::vector<float> noise (int n, unsigned seed, float amp = 0.25f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-amp, amp);
    std::vector<float> v ((size_t) n);
    for (auto& s : v) s = d (rng);
    return v;
}

void feed (pns::NullEngine& e, const std::vector<float>& pre, const std::vector<float>& post,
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
    const float a = std::exp (-juce::MathConstants<float>::twoPi * 1000.0f / (float) kSr);
    float y = 0.0f;
    for (auto& v : x) { y = a * y + (1.0f - a) * v; v = y; }
    return x;
}

pns::NullEngine::Result resultOf (const std::vector<float>& x, const std::vector<float>& y)
{
    pns::NullEngine e; e.prepare (kSr);
    feed (e, x, y);
    pns::NullEngine::Result r; e.getResult (r);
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
    for (size_t i = 0; i < n; ++i) v[i] = amp * (float) std::sin (juce::MathConstants<double>::twoPi * hz * (double) i / kSr);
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
    const auto h = pns::nullHeadline (resultOf (x, x));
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
    const auto h = pns::nullHeadline (resultOf (x, y));
    CHECK (h.text.contains ("identical"));
    CHECK (h.text.contains ("-6.0 dB level match and a polarity flip"));
}

TEST_CASE ("Null headline: a real change says how much, and where most")
{
    const auto x = programme (48000 * 2, 24);
    const auto h = pns::nullHeadline (resultOf (x, trebleBoost (x, 2.0f)));
    REQUIRE (h.hasDepth);
    CHECK (h.depthDb > pns::kNullSubtleDb);
    CHECK (h.text.startsWith ("Nulls only to -"));
    CHECK (h.text.contains ("most in the Highs"));
}

TEST_CASE ("Null headline: no audio asks for some")
{
    pns::NullEngine::Result r;
    const auto h = pns::nullHeadline (r);
    CHECK_FALSE (h.hasDepth);
    CHECK (h.text.startsWith ("Play some audio"));
}

TEST_CASE ("Null: a new session forgets the gain and isn't live until its first fit; a reset keeps both")
{
    pns::NullEngine e; e.prepare (kSr);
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
    for (; i + 512 <= (size_t) pns::NullEngine::kFftSize - 512; i += 512)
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
    p.prepareToPlay (kSr, 512);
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
    const float sineStep = (float) (juce::MathConstants<double>::twoPi * 100.0 / kSr * 0.25);

    P p;
    p.prepareToPlay (kSr, 512);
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
    const size_t fade = (size_t) (P::kListenFadeMs * 1e-3 * kSr) + 1;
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
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 27);
    feed (e, x, x);
    REQUIRE (e.hasFit());
    // A missed Pre block: aligned Pre is zero-filled, so post - g * pre would
    // be Post at full level. The block is marked invalid; it must be silent.
    std::vector<float> zero (512, 0.0f), diff (512, 1.0f);
    CHECK_FALSE (e.push (zero.data(), x.data(), 512, 0, false, diff.data()));
    CHECK (maxAbs (diff, 0, diff.size()) == 0.0f);
    // A lag change: the aligned Pre jumps, so the block isn't live either.
    CHECK_FALSE (e.push (x.data(), x.data(), 512, 7, true, diff.data()));
}

TEST_CASE ("Null listen through the processor: only while the null is active")
{
    P p;
    p.prepareToPlay (kSr, 512);
    p.setTestPreActive (true);
    p.setNullActive (false);
    const auto x = noise (48000, 28);
    const auto out = runListen (p, x, x, [] (size_t) { return true; });
    for (size_t i = 0; i < out.size() - 512; ++i) REQUIRE (out[i] == x[i]);
}

//==============================================================================
// Edges with a plugin that does NOT null, so a hard step at any edge shows
// (PR #73 review): Pre = 0.3 sin 100 Hz + 0.3 sin 150 Hz, the plugin doubles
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
            const double t = (double) i / kSr;
            pre[i] = (float) (0.3 * std::sin (juce::MathConstants<double>::twoPi * 100.0 * t)
                            + 0.3 * std::sin (juce::MathConstants<double>::twoPi * 150.0 * t));
        }
        for (size_t i = 0; i < n; ++i)
        {
            const size_t j = i >= (size_t) latency ? i - (size_t) latency : 0;
            const double t = (double) j / kSr;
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
    p->prepareToPlay (kSr, 512);
    p->setTestPreActive (true);
    p->setNullActive (true);
    return p;
}

float rmsOf (const std::vector<float>& v, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i) s += (double) v[i] * v[i];
    return (float) std::sqrt (s / (double) juce::jmax<size_t> (1, to - from));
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
