// Null view engine side (kevin-jenkins/biltroy-bench-backlog#53): per-band
// null depth, the headline in words, a reset that forgets the gain, and
// listening to the difference through the processor.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsNull.h"

#include <cmath>
#include <functional>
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
                              const std::function<bool (size_t)>& listenAt, int blk = 512)
{
    std::vector<float> out (post.size(), 0.0f);
    for (size_t s = 0; s + (size_t) blk <= post.size(); s += (size_t) blk)
    {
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

TEST_CASE ("Null: a reset forgets the gain; the difference is silent until the next fit")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 25);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = 0.25f * x[i];
    feed (e, x, y);
    REQUIRE (e.hasFit());

    // A new session with a different chain (unity gain). Before its first
    // frame, the old 0.25 gain would play 75 % of Pre; it must be silence.
    e.reset();
    std::vector<float> diff;
    std::vector<float> head (x.begin(), x.begin() + pns::NullEngine::kFftSize - 512);
    feed (e, head, head, &diff);
    CHECK_FALSE (e.hasFit());
    CHECK (maxAbs (diff, 0, diff.size()) == 0.0f);

    // Once it fits, the difference is the new chain's null, from its first sample.
    feed (e, x, x, &diff);
    CHECK (e.hasFit());
    CHECK (maxAbs (diff, 0, diff.size()) < 1e-6f);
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
    e.push (zero.data(), x.data(), 512, 0, false, diff.data());
    CHECK (maxAbs (diff, 0, diff.size()) == 0.0f);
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
