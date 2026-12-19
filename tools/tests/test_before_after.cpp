// Loudness-matched before/after: the short-term loudness meter, the match, and
// the monitor through Post's processor.
#include "doctest.h"
#include "Post/PostProcessor.h"
#include "Engines/Loudness.h"
#include "Engines/BeforeAfter.h"
#include "helpers.h"

#include <cmath>
#include <limits>
#include <functional>
#include <memory>
#include <random>
#include <vector>

// Approx below is relative: .scale (0.0), since the levels compared are
// far below doctest's default scale of 1.

namespace
{
// How far a matched level may sit from its target:
constexpr double kLevelTolDb    = 0.5;    // a level after matching, dB
constexpr double kLoudnessTolLu = 0.5;    // integrated loudness, LU
constexpr float  kHalfGainTolDb = 0.2f;   // a gain of a half, read as -6.02 dB

using P = PostProcessor;

std::vector<float> sine (size_t n, double hz, float amp, double sr = scopetest::kSR)
{
    std::vector<float> v (n);
    for (size_t i = 0; i < n; ++i) v[i] = amp * (float) std::sin (juce::MathConstants<double>::twoPi * hz * (double) i / sr);
    return v;
}

// Noise with most of its power in the lows, like music.
std::vector<float> programme (size_t n, unsigned seed, float amp = 0.5f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-amp, amp);
    const float a = std::exp (-juce::MathConstants<float>::twoPi * 1000.0f / (float) scopetest::kSR);
    std::vector<float> x (n);
    float y = 0.0f;
    for (auto& v : x) { y = a * y + (1.0f - a) * d (rng); v = 2.0f * y; }
    return x;
}

std::vector<float> scaled (const std::vector<float>& x, float g)
{
    std::vector<float> y (x);
    for (auto& v : y) v *= g;
    return y;
}

// y = x + k (x - x[-1]): a treble boost, louder in K-weighting than in level.
std::vector<float> trebleBoost (const std::vector<float>& x, float k)
{
    std::vector<float> y (x.size());
    float prev = 0.0f;
    for (size_t i = 0; i < x.size(); ++i) { y[i] = x[i] + k * (x[i] - prev); prev = x[i]; }
    return y;
}

double lufsOf (const std::vector<float>& x, size_t from, size_t to, double sr = scopetest::kSR)
{
    scope::ShortTermLoudness m;
    m.prepare (sr);
    m.push (x.data() + from, nullptr, (int) (to - from));
    return m.lufs();
}

float rmsOf (const std::vector<float>& v, size_t from, size_t to)
{
    double s = 0.0;
    for (size_t i = from; i < to; ++i) s += (double) v[i] * v[i];
    return (float) std::sqrt (s / (double) std::max<size_t> (1, to - from));
}
float maxStep (const std::vector<float>& v, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from + 1; i < to; ++i) m = std::max (m, std::abs (v[i] - v[i - 1]));
    return m;
}
float maxAbs (const std::vector<float>& v, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from; i < to; ++i) m = std::max (m, std::abs (v[i]));
    return m;
}

// Prepared with Match on (it starts off), as these tests are about the match.
std::unique_ptr<P> monitoringProcessor()
{
    auto p = std::make_unique<P>();
    p->prepareToPlay (scopetest::kSR, 512);
    p->setTestPreActive (true);
    p->setLoudnessMatchOn (true);
    return p;
}

// Stereo copies of pre/post through the processor in 512-sample blocks;
// `each(s)` runs before the block at sample s. Returns Post's output (L).
std::vector<float> run (P& p, const std::vector<float>& pre, const std::vector<float>& post,
                        const std::function<void (size_t)>& each = {})
{
    constexpr int blk = 512;
    std::vector<float> out (post.size(), 0.0f);
    for (size_t s = 0; s + blk <= post.size(); s += blk)
    {
        if (each) each (s);
        juce::AudioBuffer<float> a (2, blk), b (2, blk);
        for (int c = 0; c < 2; ++c) { a.copyFrom (c, 0, pre.data() + s, blk); b.copyFrom (c, 0, post.data() + s, blk); }
        p.injectProgramBlock (a, b);
        for (int i = 0; i < blk; ++i)
        {
            CHECK ((b.getSample (1, i) == b.getSample (0, i) || std::isnan (b.getSample (0, i))));   // Post's own NaN passes when idle
            out[s + (size_t) i] = b.getSample (0, i);
        }
    }
    return out;
}

// The first block boundary at or after `seconds`: switches take effect per block.
size_t blockAt (double seconds) { return ((size_t) (seconds * scopetest::kSR) + 511) / 512 * 512; }
const size_t kFade = (size_t) (scope::beforeafter::kFadeMs * 1e-3 * scopetest::kSR) + 1;
// The gain is within 1e-5 of its target after 12 time constants of kGainMs.
const size_t kSettle = (size_t) (12 * scope::beforeafter::kGainMs * 1e-3 * scopetest::kSR);
} // namespace

TEST_CASE ("Loudness: a full-scale 997 Hz sine reads -3.01 LUFS, at any common rate")
{
    // BS.1770-4's own check, one channel. The filters are designed per rate.
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
    {
        CAPTURE (sr);
        const auto x = sine ((size_t) (4 * sr), 997.0, 1.0f, sr);
        CHECK (std::abs (lufsOf (x, (size_t) sr, x.size(), sr) + 3.01) < 0.05);
        // -20 dB down reads 20 LU down.
        const auto q = scaled (x, 0.1f);
        CHECK (std::abs (lufsOf (q, (size_t) sr, q.size(), sr) + 23.01) < 0.05);
    }
}

TEST_CASE ("Loudness: K-weighting hears 30 Hz far quieter and 8 kHz louder than 1 kHz")
{
    const auto low = sine (48000 * 4, 30.0, 0.5f), mid = sine (48000 * 4, 1000.0, 0.5f), high = sine (48000 * 4, 8000.0, 0.5f);
    const double l = lufsOf (low, 48000, low.size()), m = lufsOf (mid, 48000, mid.size()), h = lufsOf (high, 48000, high.size());
    CHECK (l < m - 3.0);
    CHECK (h > m + 3.0);
    CHECK (h < m + 5.0);   // the shelf is +4 dB
}

TEST_CASE ("Loudness: stereo is the average of the channels, so mono and its stereo copy match")
{
    const auto x = programme (48000 * 4, 3);
    scope::ShortTermLoudness mono, stereo;
    mono.prepare (scopetest::kSR); stereo.prepare (scopetest::kSR);
    mono.push (x.data(), nullptr, (int) x.size());
    stereo.push (x.data(), x.data() + 0, (int) x.size());   // same pointer: one channel
    std::vector<float> copy (x);
    scope::ShortTermLoudness both; both.prepare (scopetest::kSR);
    both.push (x.data(), copy.data(), (int) x.size());
    CHECK (std::abs (both.lufs() - mono.lufs()) < 1e-9);
    CHECK (stereo.lufs() == mono.lufs());
}

TEST_CASE ("Before/after: off leaves Post alone, bit for bit")
{
    const auto x = programme (48000 * 4, 5), y = scaled (x, 0.5f);
    auto p = monitoringProcessor();
    p->setHearBefore (true);   // the side alone does nothing
    const auto out = run (*p, x, y);
    for (size_t i = 0; i < out.size() - 512; ++i) REQUIRE (out[i] == y[i]);
}

TEST_CASE ("Before/after: the match is Post's loudness minus Pre's, once 3 s of both are heard")
{
    const auto x = programme (48000 * 5, 7);
    SUBCASE ("a plain -6 dB gain")
    {
        auto p = monitoringProcessor();
        float db = 0.0f;
        run (*p, x, scaled (x, 0.5f), [&] (size_t s) { if (s < 48000 * 2) CHECK_FALSE (p->getLoudnessMatchDb (db)); });
        REQUIRE (p->getLoudnessMatchDb (db));
        CHECK (std::abs (db + 6.02f) < 0.05f);
    }
    SUBCASE ("a treble boost: louder by its K-weighted loudness, not its level")
    {
        const auto y = trebleBoost (x, 1.0f);
        auto p = monitoringProcessor();
        run (*p, x, y);
        float db = 0.0f;
        REQUIRE (p->getLoudnessMatchDb (db));
        const size_t n = x.size() - 512;   // the processor's last whole block
        const double want = lufsOf (y, n - 48000 * 3, n) - lufsOf (x, n - 48000 * 3, n);
        CHECK (want > 1.0);
        CHECK (std::abs (db - want) < kLevelTolDb);
    }
    SUBCASE ("through the plugin's latency, once aligned")
    {
        constexpr int lag = 2048;
        std::vector<float> y (x.size(), 0.0f);
        for (size_t i = lag; i < x.size(); ++i) y[i] = 0.25f * x[i - lag];
        auto p = monitoringProcessor();
        p->setAlignLag (lag);
        const size_t beforeAt = blockAt (4);
        const auto out = run (*p, x, y, [&] (size_t s) { p->setBeforeAfterOn (s >= beforeAt); p->setHearBefore (true); });
        float db = 0.0f;
        REQUIRE (p->getLoudnessMatchDb (db));
        CHECK (std::abs (db + 12.04f) < 0.05f);
        // Before is Pre delayed by the lag, sample for sample: x 0.25 = y.
        const size_t from = beforeAt + kFade + kSettle;
        for (size_t i = from; i < out.size() - 512; ++i) REQUIRE (std::abs (out[i] - y[i]) < 1e-4f);
    }
}

TEST_CASE ("Before/after: matched, both sides play at Post's loudness")
{
    // Post is a quieter treble boost: "after" is Post, "before" is Pre
    // turned down to Post's loudness (a different sound, so not Post).
    const auto x = programme (48000 * 6, 9), y = scaled (trebleBoost (x, 1.0f), 0.3f);
    auto p = monitoringProcessor();
    const size_t onAt = blockAt (4), beforeAt = blockAt (5);
    const auto out = run (*p, x, y, [&] (size_t s) {
        p->setBeforeAfterOn (s >= onAt);
        p->setHearBefore (s >= beforeAt);
    });
    // After: Post, untouched (Post is the quieter one).
    for (size_t i = onAt; i < beforeAt; ++i) REQUIRE (out[i] == y[i]);
    // Before: Pre, turned down by the match.
    const size_t from = beforeAt + kFade + kSettle, to = out.size() - 512;
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    REQUIRE (db < -3.0f);
    CHECK (std::abs (lufsOf (out, to - (int) scopetest::kSR, to) - lufsOf (y, to - (int) scopetest::kSR, to)) < kLoudnessTolLu);
    for (size_t i = from; i < to; ++i) REQUIRE (std::abs (out[i] - x[i] * std::pow (10.0f, db / 20.0f)) < 1e-4f);
}

TEST_CASE ("Before/after: when Post is louder, after is turned down and before is Pre as it was")
{
    const auto x = programme (48000 * 6, 11), y = scaled (x, 2.0f);
    auto p = monitoringProcessor();
    const size_t onAt = blockAt (4), beforeAt = blockAt (5);
    const auto out = run (*p, x, y, [&] (size_t s) {
        p->setBeforeAfterOn (s >= onAt);
        p->setHearBefore (s >= beforeAt);
    });
    const size_t a0 = onAt + kSettle;
    CHECK (rmsOf (out, a0, beforeAt) == doctest::Approx (rmsOf (x, a0, beforeAt)).epsilon (0.01).scale (0.0));
    const size_t b0 = beforeAt + kFade;
    for (size_t i = b0; i < out.size() - 512; ++i) REQUIRE (std::abs (out[i] - x[i]) < 1e-5f);   // post*g + (x - post*g)
}

TEST_CASE ("Before/after: with the match off, each side plays at its own level")
{
    const auto x = programme (48000 * 6, 13), y = scaled (x, 0.5f);
    auto p = monitoringProcessor();
    p->setLoudnessMatchOn (false);
    const size_t onAt = blockAt (4), beforeAt = blockAt (5);
    const auto out = run (*p, x, y, [&] (size_t s) {
        p->setBeforeAfterOn (s >= onAt);
        p->setHearBefore (s >= beforeAt);
    });
    for (size_t i = onAt; i < beforeAt; ++i) REQUIRE (out[i] == y[i]);
    for (size_t i = beforeAt + kFade; i < out.size() - 512; ++i) REQUIRE (std::abs (out[i] - x[i]) < 1e-6f);
}

TEST_CASE ("Before/after: switching sides, on and off never clicks")
{
    // Two sines a fifth apart and 6 dB apart: any jump between them is a click.
    const size_t n = 48000 * 8;
    const auto x = sine (n, 100.0, 0.5f), y = sine (n, 150.0, 0.25f);
    const float bound = 2.0f * (float) (juce::MathConstants<double>::twoPi * 150.0 / scopetest::kSR * 0.5);
    auto p = monitoringProcessor();
    const auto out = run (*p, x, y, [&] (size_t s) {
        const size_t blk = s / 512;
        p->setBeforeAfterOn (s >= 48000 * 4 && s < 48000 * 7);
        p->setHearBefore ((blk / 20) % 2 == 1);   // a switch every 20 blocks
        p->setLoudnessMatchOn (s < 48000 * 6);    // and the match turned off part way
    });
    CHECK (maxStep (out, 0, n - 512) < bound);
}

TEST_CASE ("Before/after: an offline render never plays it")
{
    const auto x = programme (48000 * 5, 15), y = scaled (x, 0.5f);
    auto p = monitoringProcessor();
    p->setNonRealtime (true);
    p->setBeforeAfterOn (true);
    p->setHearBefore (true);
    const auto out = run (*p, x, y);
    for (size_t i = 0; i < out.size() - 512; ++i) REQUIRE (out[i] == y[i]);
}

TEST_CASE ("Before/after: a bounce started while listening to Before is the track from its first sample")
{
    // No fade out of the monitor into an offline render: it would be printed.
    const auto x = programme (48000 * 5, 25), y = scaled (trebleBoost (x, 1.0f), 0.3f);
    auto p = monitoringProcessor();
    p->setBeforeAfterOn (true);
    p->setHearBefore (true);
    const size_t bounceAt = blockAt (4);
    const auto out = run (*p, x, y, [&] (size_t s) { p->setNonRealtime (s >= bounceAt); });
    REQUIRE (out[bounceAt - 1] != y[bounceAt - 1]);   // it was playing Before
    for (size_t i = bounceAt; i < out.size() - 512; ++i) REQUIRE (out[i] == y[i]);
}

TEST_CASE ("Before/after: listening to the difference wins")
{
    const auto x = programme (48000 * 4, 17), y = trebleBoost (x, 0.5f);
    auto ref = monitoringProcessor();
    ref->setNullActive (true);
    ref->setNullListen (true);
    const auto want = run (*ref, x, y);
    auto p = monitoringProcessor();
    p->setNullActive (true);
    p->setNullListen (true);
    p->setBeforeAfterOn (true);
    p->setHearBefore (true);
    const auto out = run (*p, x, y);
    for (size_t i = 0; i < out.size() - 512; ++i) REQUIRE (out[i] == want[i]);
}

TEST_CASE ("Before/after: a missed Pre block is silence, faded, never Post, and the match holds")
{
    constexpr int lag = 2048;
    const size_t n = 48000 * 6;
    const auto src = sine (n, 100.0, 0.5f);
    std::vector<float> y (n, 0.0f);
    for (size_t i = lag; i < n; ++i) y[i] = 0.5f * src[i - lag];
    auto p = monitoringProcessor();
    p->setAlignLag (lag);
    const size_t at = 48000 * 4 + 512 * 4;   // block-aligned, Before is on by then
    float dbBefore = 0.0f;
    const auto out = run (*p, src, y, [&] (size_t s) {
        p->setBeforeAfterOn (s >= 48000 * 4);
        p->setHearBefore (true);
        if (s == at) { REQUIRE (p->getLoudnessMatchDb (dbBefore)); p->missPreBlockForTest(); }
    });
    const float bound = 2.0f * (float) (juce::MathConstants<double>::twoPi * 100.0 / scopetest::kSR * 0.5);
    CHECK (maxStep (out, 48000 * 4, n - 512) < bound);
    CHECK (maxAbs (out, at + lag, at + lag + 512) == 0.0f);
    CHECK (rmsOf (out, at + lag + 512 + kFade, n - 512) > 0.1f);
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    CHECK (std::abs (db - dbBefore) < 0.05f);   // the stale block was left out of both meters
}

TEST_CASE ("Before/after: silence holds the match")
{
    // Pre stops; Post keeps a hiss far below BS.1770's -70 LUFS gate (a
    // plugin's noise floor). The match must not chase it to the limit.
    const auto x = programme (48000 * 4, 19);
    std::vector<float> pre (x), post = scaled (x, 0.5f);
    pre.resize (48000 * 8, 0.0f);
    post.resize (48000 * 8, 0.0f);
    std::mt19937 rng (4);
    std::uniform_real_distribution<float> hiss (-1e-5f, 1e-5f);
    for (size_t i = x.size(); i < post.size(); ++i) post[i] = hiss (rng);
    auto p = monitoringProcessor();
    run (*p, pre, post);
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    CHECK (std::abs (db + 6.02f) < 0.05f);
}

TEST_CASE ("Before/after: missed Pre blocks are left out of the match")
{
    // A lost stretch of Pre arrives as nothing at all (zeros, marked stale)
    // while Post plays on: measured, it would read Pre as quieter.
    const auto x = programme (48000 * 6, 23);
    auto pre = x;
    const auto post = scaled (x, 0.5f);
    const size_t from = blockAt (4.5), to = from + 512 * 40;
    for (size_t i = from; i < to; ++i) pre[i] = 0.0f;
    auto p = monitoringProcessor();
    run (*p, pre, post, [&] (size_t s) { if (s >= from && s < to) p->missPreBlockForTest(); });
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    CHECK (std::abs (db + 6.02f) < 0.05f);
}

TEST_CASE ("Before/after: host bypass and back fades in again")
{
    const size_t n = 48000 * 6;
    const auto x = sine (n, 100.0, 0.5f), y = sine (n, 150.0, 0.25f);
    auto p = monitoringProcessor();
    p->setBeforeAfterOn (true);
    p->setHearBefore (true);
    const size_t from = 48000 * 4, to = from + 512 * 8;
    std::vector<float> out (n, 0.0f);
    juce::MidiBuffer m;
    for (size_t s = 0; s + 512 <= n; s += 512)
    {
        juce::AudioBuffer<float> a (2, 512), b (2, 512);
        for (int c = 0; c < 2; ++c) { a.copyFrom (c, 0, x.data() + s, 512); b.copyFrom (c, 0, y.data() + s, 512); }
        if (s >= from && s < to) p->processBlockBypassed (b, m);
        else                     p->injectProgramBlock (a, b);
        for (int i = 0; i < 512; ++i) out[s + (size_t) i] = b.getSample (0, i);
    }
    const float bound = 2.0f * (float) (juce::MathConstants<double>::twoPi * 150.0 / scopetest::kSR * 0.5);
    CHECK (maxStep (out, to - 1, n - 512) < bound);
    CHECK (std::abs (out[n - 600] - y[n - 600]) > 0.0f);   // it is back on Before
}

TEST_CASE ("Before/after: a new Scope starts with Match off, so the mix plays as it is")
{
    P fresh;
    CHECK_FALSE (fresh.isLoudnessMatchOn());
    fresh.prepareToPlay (scopetest::kSR, 512);
    CHECK_FALSE (fresh.isLoudnessMatchOn());
}

TEST_CASE ("Before/after: the match on/off is saved; a project without it loads with Match off")
{
    auto p = monitoringProcessor();
    p->setLoudnessMatchOn (false);
    p->setBeforeAfterOn (true);
    juce::MemoryBlock state;
    p->getStateInformation (state);
    auto q = monitoringProcessor();
    q->setStateInformation (state.getData(), (int) state.getSize());
    CHECK_FALSE (q->isLoudnessMatchOn());
    CHECK_FALSE (q->isBeforeAfterOn());   // listening is never restored

    // Loaded while hearing Before (a host or preset load): the comparison
    // stops and goes back to After, so Before never plays unmatched in a
    // project with the match off.
    auto h = monitoringProcessor();
    h->setBeforeAfterOn (true);
    h->setHearBefore (true);
    h->setStateInformation (state.getData(), (int) state.getSize());
    CHECK_FALSE (h->isBeforeAfterOn());
    CHECK_FALSE (h->isHearingBefore());

    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    REQUIRE (xml != nullptr);
    xml->removeAttribute ("loudnessMatch");
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);
    auto r = monitoringProcessor();
    r->setLoudnessMatchOn (true);
    r->setStateInformation (old.getData(), (int) old.getSize());
    CHECK_FALSE (r->isLoudnessMatchOn());

    // Saved on: it stays on.
    p->setLoudnessMatchOn (true);
    juce::MemoryBlock on;
    p->getStateInformation (on);
    auto t = monitoringProcessor();
    t->setStateInformation (on.getData(), (int) on.getSize());
    CHECK (t->isLoudnessMatchOn());
}

namespace
{
// `p`'s saved state, rewritten as an older build would have saved it.
juce::MemoryBlock savedAsVersion (P& p, int version)
{
    juce::MemoryBlock state;
    p.getStateInformation (state);
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    REQUIRE (xml != nullptr);
    xml->setAttribute ("version", version);
    juce::MemoryBlock out;
    juce::AudioProcessor::copyXmlToBinary (*xml, out);
    return out;
}
} // namespace

TEST_CASE ("Before/after: a project from before Match started off opens with it off")
{
    // 2.0.x saved Match on unless you turned it off, so its saved value
    // says nothing about a choice.
    auto p = monitoringProcessor();
    REQUIRE (p->isLoudnessMatchOn());
    for (const int version : { 1, 2 })
    {
        CAPTURE (version);
        const auto old = savedAsVersion (*p, version);
        auto q = monitoringProcessor();
        q->setStateInformation (old.getData(), (int) old.getSize());
        CHECK_FALSE (q->isLoudnessMatchOn());
    }
}

TEST_CASE ("Before/after: a project saved since keeps its Match, on or off")
{
    for (const bool on : { true, false })
    {
        CAPTURE (on);
        auto p = monitoringProcessor();
        p->setLoudnessMatchOn (on);
        juce::MemoryBlock state;
        p->getStateInformation (state);
        auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
        REQUIRE (xml != nullptr);
        CHECK (xml->getIntAttribute ("version") >= 3);
        auto q = monitoringProcessor();
        q->setLoudnessMatchOn (! on);
        q->setStateInformation (state.getData(), (int) state.getSize());
        CHECK (q->isLoudnessMatchOn() == on);
    }
}

namespace
{
// A sine Pre and the same sine 6 dB down through `lag`: Before and After
// differ only in level, so any step beyond the sine's own is a click.
struct SineCase
{
    size_t n = 48000 * 8;
    std::vector<float> pre, post;
    float bound;
    SineCase (int lag)
    {
        pre = sine (n, 100.0, 0.5f);
        post.assign (n, 0.0f);
        for (size_t i = (size_t) lag; i < n; ++i) post[i] = 0.5f * pre[i - (size_t) lag];
        bound = 2.0f * (float) (juce::MathConstants<double>::twoPi * 100.0 / scopetest::kSR * 0.5);
    }
};
}

TEST_CASE ("Before/after: a lag change while hearing Before waits for a fade, never jumps")
{
    // The editor's lag tracker moves the lag from 0 to the plugin's latency in
    // the first seconds, exactly when a user starts comparing.
    SineCase c (2048);
    auto p = monitoringProcessor();
    const size_t lockAt = blockAt (5);
    const auto out = run (*p, c.pre, c.post, [&] (size_t s) {
        p->setBeforeAfterOn (true);
        p->setHearBefore (true);
        p->setAlignLag (s >= lockAt ? 2048 : 0);
    });
    CHECK (maxStep (out, blockAt (4), c.n - 512) < c.bound);
    CHECK (rmsOf (out, c.n - 48000, c.n - 512) > 0.1f);   // and plays again after it
}

TEST_CASE ("Before/after: a channel change while hearing Before waits for a fade, never jumps")
{
    SineCase c (2048);
    auto p = monitoringProcessor();
    p->setAlignLag (2048);
    // Not on a zero crossing of the aligned sine (5 s - 2048 is one): there a
    // hard cut would hide.
    const size_t at = blockAt (5) + 512 * 3;
    const auto out = run (*p, c.pre, c.post, [&] (size_t s) {
        p->setBeforeAfterOn (true);
        p->setHearBefore (true);
        p->setChannelMode (s >= at ? P::ChanL : P::ChanLR);
    });
    CHECK (maxStep (out, blockAt (4), c.n - 512) < c.bound);
    CHECK (rmsOf (out, c.n - 48000, c.n - 512) > 0.1f);
}

TEST_CASE ("Before/after: matched, Before is silent until there is a match")
{
    // A -30 dB plugin and the monitors up to suit it: unmatched Pre would be
    // 30 dB louder than anything heard so far.
    const auto x = programme (48000 * 5, 27), y = scaled (x, 0.0316f);
    auto p = monitoringProcessor();
    p->setBeforeAfterOn (true);
    p->setHearBefore (true);
    float db = 0.0f;
    size_t valid = 0;
    const auto out = run (*p, x, y, [&] (size_t s) { if (valid == 0 && p->getLoudnessMatchDb (db)) valid = s; });
    REQUIRE (valid > 0);
    CHECK (maxAbs (out, kFade, valid - 512) == 0.0f);   // the block that found the match may fade in
    CHECK (rmsOf (out, valid + kFade + kSettle, out.size() - 512) == doctest::Approx (rmsOf (y, valid + kFade + kSettle, out.size() - 512)).epsilon (0.05).scale (0.0));
}

TEST_CASE ("Before/after: a difference too big to be the same sound is not matched, and Before stays silent")
{
    const auto x = programme (48000 * 5, 29), y = scaled (x, 0.003f);   // -50 dB
    auto p = monitoringProcessor();
    p->setBeforeAfterOn (true);
    p->setHearBefore (true);
    const auto out = run (*p, x, y);
    float db = 0.0f;
    CHECK_FALSE (p->getLoudnessMatchDb (db));
    CHECK (std::isnan (db));
    CHECK (maxAbs (out, kFade, out.size() - 512) == 0.0f);
}

TEST_CASE ("Before/after: a NaN from the plugin under test doesn't freeze the match")
{
    const size_t n = 48000 * 9;
    const auto x = programme (n, 31);
    std::vector<float> y (n);
    for (size_t i = 0; i < n; ++i) y[i] = x[i] * (i < 48000 * 5 ? 0.5f : 0.25f);
    y[48000] = std::numeric_limits<float>::quiet_NaN();
    y[48001] = std::numeric_limits<float>::infinity();
    auto p = monitoringProcessor();
    run (*p, x, y);
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    CHECK (std::abs (db + 12.04f) < 0.05f);
}

TEST_CASE ("Before/after: a plugin's tail after the music stops doesn't move the match")
{
    // A reverb-like plugin: 6 dB down, and a tail at -10 dB that rings for
    // 2 s once Pre stops.
    const size_t music = 48000 * 5, n = 48000 * 9;
    auto x = programme (music, 33);
    std::vector<float> pre (x), post = scaled (x, 0.5f);
    pre.resize (n, 0.0f);
    post.resize (n, 0.0f);
    std::mt19937 rng (6);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    const float tail = 0.5f * rmsOf (x, 0, music) * 0.316f * std::sqrt (3.0f);
    for (size_t i = music; i < n; ++i)
        post[i] = tail * d (rng) * std::exp (-(float) (i - music) / (float) (48000 * 2));
    auto p = monitoringProcessor();
    run (*p, pre, post);
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    CHECK (std::abs (db + 6.02f) < kHalfGainTolDb);
}

TEST_CASE ("Before/after: a mono Post hears stereo Pre as its mid, and matches it so")
{
    // Pre's channels are uncorrelated; a stereo-to-mono plugin sums them.
    const size_t n = 48000 * 6;
    const auto l = programme (n, 35), r = programme (n, 36);
    auto p = std::make_unique<P>();
    p->prepareToPlay (scopetest::kSR, 512);
    p->setTestPreActive (true);
    p->setLoudnessMatchOn (true);
    p->setBeforeAfterOn (true);
    p->setHearBefore (true);
    std::vector<float> out (n, 0.0f), mid (n);
    for (size_t i = 0; i < n; ++i) mid[i] = 0.5f * (l[i] + r[i]);
    for (size_t s = 0; s + 512 <= n; s += 512)
    {
        juce::AudioBuffer<float> a (2, 512), b (1, 512);
        a.copyFrom (0, 0, l.data() + s, 512);
        a.copyFrom (1, 0, r.data() + s, 512);
        for (int i = 0; i < 512; ++i) b.setSample (0, i, 0.5f * mid[s + (size_t) i]);
        p->injectProgramBlock (a, b);
        for (int i = 0; i < 512; ++i) out[s + (size_t) i] = b.getSample (0, i);
    }
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    CHECK (std::abs (db + 6.02f) < 0.05f);
    // Before is the mid, turned down to Post: Post itself.
    const size_t from = blockAt (4);
    CHECK (rmsOf (out, from, n - 512) == doctest::Approx (0.5f * rmsOf (mid, from, n - 512)).epsilon (0.01).scale (0.0));
}

TEST_CASE ("Before/after: Before comes in at the match from its first sample, not gliding down to it")
{
    // A -30 dB plugin: Pre 30 dB louder, turned down by the match.
    const auto x = programme (48000 * 8, 37), y = scaled (x, 0.0316f);
    const size_t win = 48000 / 5;   // 200 ms
    auto loudness = [&] (const std::vector<float>& v, size_t from) { return 20.0 * std::log10 (rmsOf (v, from, from + win) + 1e-12); };
    SUBCASE ("Before chosen before there was a match")
    {
        auto p = monitoringProcessor();
        p->setBeforeAfterOn (true);
        p->setHearBefore (true);
        float db = 0.0f;
        size_t valid = 0;
        const auto out = run (*p, x, y, [&] (size_t s) { if (valid == 0 && p->getLoudnessMatchDb (db)) valid = s; });
        REQUIRE (valid > 0);
        CHECK (loudness (out, valid - 512) < loudness (y, valid - 512) + 1.0);
    }
    SUBCASE ("Before already chosen when before/after is turned on")
    {
        auto p = monitoringProcessor();
        p->setHearBefore (true);
        const size_t onAt = blockAt (5);
        const auto out = run (*p, x, y, [&] (size_t s) { p->setBeforeAfterOn (s >= onAt); });
        CHECK (loudness (out, onAt) < loudness (y, onAt) + 1.0);
    }
}

TEST_CASE ("Before/after: a match the plugin has left behind is dropped, and Before goes silent")
{
    // Matched at 0 dB, then the plugin's output trim is pulled down 50 dB
    // (or it mutes): the old match would play Pre 50 dB over Post.
    const size_t n = 48000 * 10, at = 48000 * 5;
    const auto x = programme (n, 39);
    for (float g : { 0.00316f, 0.0f })
    {
        CAPTURE (g);
        std::vector<float> y (x);
        for (size_t i = at; i < n; ++i) y[i] *= g;
        auto p = monitoringProcessor();
        const size_t beforeAt = blockAt (9);
        float db = 0.0f;
        const auto out = run (*p, x, y, [&] (size_t s) {
            if (s == blockAt (4.5)) CHECK (p->getLoudnessMatchDb (db));
            p->setBeforeAfterOn (s >= beforeAt);
            p->setHearBefore (true);
        });
        CHECK_FALSE (p->getLoudnessMatchDb (db));
        CHECK (maxAbs (out, beforeAt + kFade, n - 512) == 0.0f);
    }
}

TEST_CASE ("Before/after: a plugin's tail over Pre's own noise floor doesn't move the match")
{
    // As the tail test, but Pre ends in hiss at about -60 dBFS (tape, a
    // room), above the -70 LUFS gate, and the tail is a 2 s reverb (RT60:
    // 60 dB in 2 s), which outlasts the music in Pre's window and rings
    // above the hiss for a second more.
    const size_t music = 48000 * 5, n = 48000 * 9;
    const auto x = programme (music, 41);
    std::vector<float> pre (x), post = scaled (x, 0.5f);
    pre.resize (n, 0.0f);
    post.resize (n, 0.0f);
    std::mt19937 rng (8);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    const float tail = 0.5f * rmsOf (x, 0, music) * 0.316f * std::sqrt (3.0f);
    for (size_t i = music; i < n; ++i)
    {
        const float hiss = 0.0017f * d (rng);
        pre[i]  = hiss;
        post[i] = 0.5f * hiss + tail * d (rng) * std::exp (-(float) (i - music) / (2.0f * 48000.0f / 6.9f));
    }
    auto p = monitoringProcessor();
    run (*p, pre, post);
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    CHECK (std::abs (db + 6.02f) < kHalfGainTolDb);
}

TEST_CASE ("Before/after: music 30 dB quieter than the last is matched again after a while")
{
    // The noise-floor hold must not freeze the match for good.
    const size_t loud = 48000 * 5, n = 48000 * 45;
    const auto x = programme (n, 43);
    std::vector<float> pre (x), post (n);
    for (size_t i = loud; i < n; ++i) pre[i] *= 0.0316f;
    for (size_t i = 0; i < n; ++i) post[i] = pre[i] * (i < loud ? 0.5f : 0.25f);
    auto p = monitoringProcessor();
    run (*p, pre, post);
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    CHECK (std::abs (db + 12.04f) < 0.05f);
}

TEST_CASE ("Before/after: a match the plugin has just left is dropped within a second")
{
    // As above, but Before is pressed half a second after the trim is pulled
    // down 50 dB or 22 dB, and in a verse 25 dB under the chorus the match
    // was made on.
    // The verse has run 4 s when the trim is pulled: in its first 3 s, Pre's
    // window still holds the chorus and the drop is caught only once it
    // doesn't (a known limit).
    const size_t n = 48000 * 12, at = blockAt (8);
    for (float trim : { 0.00316f, 0.079f })
    for (float verse : { 1.0f, 0.056f })
    {
        CAPTURE (trim);
        CAPTURE (verse);
        auto x = programme (n, 45);
        for (size_t i = blockAt (4); i < n; ++i) x[i] *= verse;
        std::vector<float> y (x);
        for (size_t i = at; i < n; ++i) y[i] *= trim;
        auto p = monitoringProcessor();
        const size_t beforeAt = blockAt (9.5);   // dropped after 5 of Pre's loud segments: about 1 s
        const auto out = run (*p, x, y, [&] (size_t s) {
            p->setBeforeAfterOn (s >= beforeAt);
            p->setHearBefore (true);
        });
        // Never louder than Post: silent until the match is made again on
        // the new level (after Post has faded out).
        for (size_t w = beforeAt + kFade; w + 4800 < n - 512; w += 4800)
        {
            CAPTURE (w);
            REQUIRE (rmsOf (out, w, w + 4800) <= 1.12f * rmsOf (y, w, w + 4800) + 1e-6f);
        }
    }
}

TEST_CASE ("Before/after: dropping the match while Before plays fades out with no bump")
{
    // A -30 dB plugin that then mutes, heard on Before: Before fades out at
    // the match it had, never louder.
    const size_t n = 48000 * 8, mute = blockAt (6);
    const auto x = programme (n, 47);
    std::vector<float> y = scaled (x, 0.0316f);
    for (size_t i = mute; i < n; ++i) y[i] = 0.0f;
    auto p = monitoringProcessor();
    const auto out = run (*p, x, y, [&] (size_t s) {
        p->setBeforeAfterOn (s >= blockAt (4));
        p->setHearBefore (true);
    });
    float db = 0.0f;
    CHECK_FALSE (p->getLoudnessMatchDb (db));
    // Never above the matched Before, scaled sample by sample.
    const float g = 0.0316f;
    for (size_t i = mute; i < mute + 48000 * 3 / 2; ++i) REQUIRE (std::abs (out[i]) <= std::abs (x[i]) * g * 1.02f + 1e-6f);
    CHECK (maxAbs (out, mute + 48000 * 3 / 2, n - 512) == 0.0f);   // dropped after 5 loud segments of it
}

namespace
{
// Speech-like Pre: 1 s phrases and 0.5 s gaps over room noise at about
// -60 dBFS. Through a gate: Post is the phrases at `gain`, and silence in
// the gaps.
struct GatedCase
{
    size_t n = 48000 * 10;
    std::vector<float> pre, post;
    std::vector<uint8_t> phrase;
    GatedCase (float gain)
    {
        const auto x = programme (n, 49);
        std::mt19937 rng (10);
        std::uniform_real_distribution<float> d (-0.0017f, 0.0017f);
        pre.resize (n); post.resize (n); phrase.resize (n);
        for (size_t i = 0; i < n; ++i)
        {
            phrase[i] = (i % 72000) < 48000;
            pre[i]  = (phrase[i] ? x[i] : 0.0f) + d (rng);
            post[i] = phrase[i] ? gain * pre[i] : 0.0f;
        }
    }
};
}

TEST_CASE ("Before/after: through a gate, Before keeps every phrase onset and the match")
{
    GatedCase c (0.5f);
    auto p = monitoringProcessor();
    const auto out = run (*p, c.pre, c.post, [&] (size_t s) {
        p->setBeforeAfterOn (s >= blockAt (4));
        p->setHearBefore (true);
    });
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    const float g = std::pow (10.0f, db / 20.0f);
    // Every phrase from 5 s on, from its first 100 ms: Pre at the match.
    for (size_t start = 72000 * 4; start + 48000 < c.n - 512; start += 72000)
    {
        CAPTURE (start);
        CHECK (rmsOf (out, start, start + 4800) == doctest::Approx (g * rmsOf (c.pre, start, start + 4800)).epsilon (0.02).scale (0.0));
    }
}

TEST_CASE ("Before/after: through a gate with make-up gain, After holds its level in every phrase")
{
    // Post the louder side: After is turned down by the match, and must not
    // bounce back up in the gaps.
    GatedCase c (2.0f);
    auto p = monitoringProcessor();
    const auto out = run (*p, c.pre, c.post, [&] (size_t s) {
        p->setBeforeAfterOn (s >= blockAt (4));
        p->setHearBefore (false);
    });
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    REQUIRE (db > 3.0f);
    const float g = std::pow (10.0f, -db / 20.0f);
    for (size_t start = 72000 * 4; start + 48000 < c.n - 512; start += 72000)
    {
        CAPTURE (start);
        CHECK (rmsOf (out, start, start + 4800) == doctest::Approx (g * rmsOf (c.post, start, start + 4800)).epsilon (0.02).scale (0.0));
    }
}

TEST_CASE ("Before/after: when a match is dropped, After keeps its level until there is a new one")
{
    // Post 6 dB louder, so After is turned down 6 dB; then the plugin's trim
    // is pulled down 25 dB, which drops the match. After must not jump back
    // up by 6 dB while the new match is made.
    const size_t n = 48000 * 10, at = blockAt (6);
    const auto x = programme (n, 51);
    std::vector<float> y = scaled (x, 2.0f);
    for (size_t i = at; i < n; ++i) y[i] *= 0.056f;
    auto p = monitoringProcessor();
    const auto out = run (*p, x, y, [&] (size_t s) {
        p->setBeforeAfterOn (s >= blockAt (4));
        p->setHearBefore (false);
    });
    for (size_t w = at; w + 4800 < blockAt (8.9); w += 4800)
    {
        CAPTURE (w);
        CHECK (rmsOf (out, w, w + 4800) == doctest::Approx (0.5f * rmsOf (y, w, w + 4800)).epsilon (0.02).scale (0.0));
    }
}

TEST_CASE ("Before/after: a gate that takes out the bleed between drum hits leaves Before playing")
{
    // Hits of 150 ms and between them bleed 15 dB under (within 20 dB of the
    // window: Pre counts as playing). The gate passes the hits and takes the
    // bleed out, so Post is far under the match between hits, for over a
    // second at a slow backbeat.
    for (size_t every : { (size_t) 24000, (size_t) 48000, (size_t) 64000 })   // 500 ms, 1 s, 1.33 s
    {
    CAPTURE (every);
    const size_t n = 48000 * 12;
    const auto x = programme (n, 53);
    std::vector<float> pre (n), post (n);
    for (size_t i = 0; i < n; ++i)
    {
        const bool hit = (i % every) < 7200;
        pre[i]  = hit ? x[i] : 0.18f * x[i];
        post[i] = hit ? 0.5f * x[i] : 0.0f;
    }
    auto p = monitoringProcessor();
    const auto out = run (*p, pre, post, [&] (size_t s) {
        p->setBeforeAfterOn (s >= blockAt (4));
        p->setHearBefore (true);
    });
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    const float g = std::pow (10.0f, db / 20.0f);
    for (size_t w = blockAt (4.5); w + every < n - 512; w += every)
    {
        CAPTURE (w);
        CHECK (rmsOf (out, w, w + every) == doctest::Approx (g * rmsOf (pre, w, w + every)).epsilon (0.02).scale (0.0));
    }
    }
}

TEST_CASE ("Before/after: a tom gate with 2 s of bleed between fills leaves Before playing")
{
    // A 1 s fill every 3 s and bleed 15 dB under in between, gated out.
    // Longer gaps drop the match (a known limit): from the signals alone, a
    // gate shut for over 3 s can't be told from a trim pulled right down.
    const size_t n = 48000 * 30, every = 48000 * 3;
    const auto x = programme (n, 55);
    std::vector<float> pre (n), post (n);
    for (size_t i = 0; i < n; ++i)
    {
        const bool fill = (i % every) < 48000;
        pre[i]  = fill ? x[i] : 0.18f * x[i];
        post[i] = fill ? 0.5f * x[i] : 0.0f;
    }
    auto p = monitoringProcessor();
    const auto out = run (*p, pre, post, [&] (size_t s) {
        p->setBeforeAfterOn (s >= blockAt (8));
        p->setHearBefore (true);
    });
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    const float g = std::pow (10.0f, db / 20.0f);
    // The bleed between fills is heard on Before, at the match.
    for (size_t w = blockAt (10); w + 48000 < n - 512; w += 48000)
    {
        CAPTURE (w);
        CHECK (rmsOf (out, w, w + 48000) == doctest::Approx (g * rmsOf (pre, w, w + 48000)).epsilon (0.02).scale (0.0));
    }
}

TEST_CASE ("Before/after: a limiter flattening one loud hit doesn't drop the match")
{
    // A 100 ms hit 26 dB over the music, which a limiter holds at the music's
    // level: one of Pre's loud segments with Post far under the match, which
    // a trim never gives alone.
    const size_t n = 48000 * 8, hit = 48000 * 5;   // on a 100 ms segment of the meter
    const auto x = programme (n, 57);
    std::vector<float> pre (x), post = scaled (x, 0.5f);
    for (size_t i = hit; i < hit + 4800; ++i) pre[i] *= 20.0f;
    auto p = monitoringProcessor();
    const auto out = run (*p, pre, post, [&] (size_t s) {
        p->setBeforeAfterOn (s >= blockAt (4));
        p->setHearBefore (true);
    });
    float db = 0.0f;
    REQUIRE (p->getLoudnessMatchDb (db));
    const size_t from = blockAt (5.3), to = blockAt (7.5);
    CHECK (rmsOf (out, from, to) == doctest::Approx (std::pow (10.0f, db / 20.0f) * rmsOf (pre, from, to)).epsilon (0.02).scale (0.0));
}

TEST_CASE ("Before/after: the match in force is the valid one, or after a drop the last one")
{
    // Matched at -6 dB, then the plugin's trim is pulled down 50 dB: the
    // match is dropped, but the gains still use -6 dB, and the readout says so.
    const size_t n = 48000 * 10, at = 48000 * 5;
    const auto x = programme (n, 59);
    std::vector<float> y = scaled (x, 0.5f);
    for (size_t i = at; i < n; ++i) y[i] *= 0.00316f;
    auto p = monitoringProcessor();
    float valid = 0.0f, inForce = 0.0f, matched = 0.0f;
    run (*p, x, y, [&] (size_t s) {
        if (s == blockAt (1))
        {
            // Nothing yet: neither.
            CHECK_FALSE (p->getLoudnessMatchDb (valid));
            CHECK_FALSE (p->getMatchInForceDb (inForce));
            p->getMatchReadout (valid, inForce);
            CHECK (std::isnan (valid));
            CHECK (std::isnan (inForce));
        }
        if (s == blockAt (4.5))
        {
            REQUIRE (p->getLoudnessMatchDb (matched));
            CHECK (matched == doctest::Approx (-6.02).epsilon (0.01).scale (0.0));
            REQUIRE (p->getMatchInForceDb (inForce));
            CHECK (inForce == matched);
        }
    });
    // Dropped: no valid match, the last one in force, and one read agrees.
    CHECK_FALSE (p->getLoudnessMatchDb (valid));
    REQUIRE (p->getMatchInForceDb (inForce));
    CHECK (inForce == matched);
    p->getMatchReadout (valid, inForce);
    CHECK (std::isnan (valid));
    CHECK (inForce == matched);

    // A new session forgets it.
    p->prepareToPlay (scopetest::kSR, 512);
    CHECK_FALSE (p->getMatchInForceDb (inForce));
    CHECK_FALSE (p->getLoudnessMatchDb (valid));
}

TEST_CASE ("Before/after: play after a stop starts a new match, and After isn't turned down by the old one")
{
    // Post 18 dB over Pre for 5 s, matched; the transport stops for 2 s; then
    // play resumes with the plugin at unity.
    const size_t n = 48000 * 12, stopAt = blockAt (5), playAt = blockAt (7);
    const auto x = programme (n, 23);
    std::vector<float> pre (x), post (x);
    for (size_t i = 0; i < n; ++i)
    {
        if (i < stopAt)                    post[i] = 7.943f * x[i];   // +18 dB
        else if (i < playAt) pre[i] = post[i] = 0.0f;
    }
    auto p = monitoringProcessor();
    p->setBeforeAfterOn (true);   // hearing After, matched
    float matchAtStop = 0.0f;
    const auto out = run (*p, pre, post, [&] (size_t s) {
        if (s == stopAt) REQUIRE (p->getLoudnessMatchDb (matchAtStop));
        p->setTestTransportPlaying (s < stopAt || s >= playAt);
    });
    CHECK (matchAtStop == doctest::Approx (18.0f).epsilon (0.02));
    // Before the stop, After is turned down by the match.
    CHECK (rmsOf (out, stopAt - 48000, stopAt) == doctest::Approx (rmsOf (x, stopAt - 48000, stopAt)).epsilon (0.03).scale (0.0));
    // From the first moments of play, After is the plugin's output as it is.
    const size_t a0 = playAt + 512, a1 = playAt + 4800;   // the first 100 ms, past the first block
    CHECK (rmsOf (out, a0, a1) == doctest::Approx (rmsOf (post, a0, a1)).epsilon (0.01).scale (0.0));
    // And what Dynamics reads as Post's level is the plugin's output, not the monitor's.
    CHECK (std::abs (p->getRms().postDb - 20.0f * std::log10 (rmsOf (post, n - 512, n))) < 0.1f);
}

TEST_CASE ("Before/after: one stopped block, as at a loop, keeps the match")
{
    const size_t n = 48000 * 8, blip = blockAt (5);
    const auto x = programme (n, 29);
    const auto post = scaled (x, 7.943f);   // +18 dB
    auto p = monitoringProcessor();
    p->setBeforeAfterOn (true);
    float before = 0.0f;
    run (*p, x, post, [&] (size_t s) {
        if (s == blip) REQUIRE (p->getLoudnessMatchDb (before));
        p->setTestTransportPlaying (s != blip);
    });
    float after = 0.0f;
    CHECK (p->getLoudnessMatchDb (after));
    CHECK (after == doctest::Approx (before).epsilon (0.02));
}
