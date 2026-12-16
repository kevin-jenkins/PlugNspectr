// Null tab against a phase-shifting plugin (kevin-jenkins/biltroy-bench-backlog#89),
// through the real editor's delay tracking: an EQ scatters each delay
// estimate around the true delay, and that scatter must not keep restarting
// the null or leave it lined up off the true delay. A real change of delay
// must still re-align.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <array>
#include <cstdlib>
#include <memory>
#include <random>

using P = PlugNspectrPostProcessor;
using E = PlugNspectrPostEditor;

namespace
{
constexpr int kLatency = 128;   // the plugin's own delay, as the render harness uses

// Transposed direct form II biquad, RBJ cookbook.
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float process (float x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }
    static Biquad peak (double sr, double f, double q, double db)
    {
        const double A = std::pow (10.0, db / 40.0), w = juce::MathConstants<double>::twoPi * f / sr;
        const double al = std::sin (w) / (2.0 * q), c = std::cos (w), a0 = 1.0 + al / A;
        return { (1.0 + al * A) / a0, -2.0 * c / a0, (1.0 - al * A) / a0, -2.0 * c / a0, (1.0 - al / A) / a0 };
    }
    static Biquad highShelf (double sr, double f, double db)
    {
        const double A = std::pow (10.0, db / 40.0), w = juce::MathConstants<double>::twoPi * f / sr;
        const double c = std::cos (w), al = std::sin (w) / 2.0 * std::sqrt (2.0), sA = 2.0 * std::sqrt (A) * al;
        const double a0 = (A + 1) - (A - 1) * c + sA;
        return { A * ((A + 1) + (A - 1) * c + sA) / a0, -2 * A * ((A - 1) + (A + 1) * c) / a0,
                 A * ((A + 1) + (A - 1) * c - sA) / a0, 2 * ((A - 1) - (A + 1) * c) / a0,
                 ((A + 1) - (A - 1) * c - sA) / a0 };
    }
    static Biquad highPass (double sr, double f)
    {
        const double w = juce::MathConstants<double>::twoPi * f / sr;
        const double c = std::cos (w), al = std::sin (w) / (2.0 * 0.7071), a0 = 1.0 + al;
        return { (1.0 + c) / 2.0 / a0, -(1.0 + c) / a0, (1.0 + c) / 2.0 / a0, -2.0 * c / a0, (1.0 - al) / a0 };
    }
};

// Music with movement, its energy in the low mids as in a mix: dull
// drum-like hits (decaying low-passed noise) on an uneven grid, a bass line
// and a chord that change with each hit.
std::vector<float> programme (int n, unsigned seed, double sr)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> u (-1.0f, 1.0f);
    std::uniform_int_distribution<int> gap ((int) (0.12 * sr), (int) (0.4 * sr));
    std::vector<float> x ((size_t) n);
    int next = 0;
    double env = 0.0, lp = 0.0, lpCoef = 0.1;
    std::array<double, 4> ph {}, hz { 55.0, 220.0, 277.0, 330.0 };
    const double decay = std::exp (-1.0 / (0.08 * sr));
    for (int i = 0; i < n; ++i)
    {
        if (i == next)
        {
            env = 0.5 + 0.5 * std::abs (u (rng));
            lpCoef = 1.0 - std::exp (-juce::MathConstants<double>::twoPi * (300.0 + 1500.0 * std::abs (u (rng))) / sr);
            const double root = 196.0 * std::pow (2.0, std::floor (std::abs (u (rng)) * 12.0) / 12.0);
            hz = { root * 0.5, root, root * 1.25, root * 1.5 };
            next = i + gap (rng);
        }
        env *= decay;
        lp += lpCoef * (u (rng) - lp);
        double tones = 0.0;
        for (size_t k = 0; k < hz.size(); ++k)
        {
            ph[k] += juce::MathConstants<double>::twoPi * hz[k] / sr;
            tones += 0.12 * std::sin (ph[k]);
        }
        x[(size_t) i] = (float) (0.4 * env * lp + (0.3 + 0.7 * env) * tones);
    }
    return x;
}

// The render harness's "eq": +5 dB shelf at 6 kHz, -4 dB bell at 350 Hz;
// optionally a 12 dB/oct high-pass at 80 Hz too, which scatters the delay
// estimates evenly over a few tenths of a millisecond.
std::vector<float> eq (const std::vector<float>& x, double sr, bool highPass = false)
{
    auto shelf = Biquad::highShelf (sr, 6000.0, 5.0);
    auto bell  = Biquad::peak (sr, 350.0, 1.0, -4.0);
    auto hp    = Biquad::highPass (sr, 80.0);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i)
    {
        const float v = bell.process (shelf.process (x[i]));
        y[i] = highPass ? hp.process (v) : v;
    }
    return y;
}

// Post = the EQ'd programme, delayed by `before` up to sample `at` and by
// `after` from there on (a plugin swapped for one with more latency).
std::vector<float> delayed (const std::vector<float>& y, int before, size_t at = SIZE_MAX, int after = 0)
{
    std::vector<float> out (y.size(), 0.0f);
    for (size_t i = 0; i < y.size(); ++i)
    {
        const int d = i < at ? before : after;
        if (i >= (size_t) d) out[i] = y[i - (size_t) d];
    }
    return out;
}

struct Rig
{
    double sr;
    P p;
    std::unique_ptr<E> e;
    std::vector<int> lagChanges;   // every alignment lag the editor handed down, in order

    explicit Rig (double sampleRate) : sr (sampleRate)
    {
        p.setRateAndBufferSizeDetails (sr, pnst::kBlk);   // what a host sets before prepareToPlay
        p.prepareToPlay (sr, pnst::kBlk);
        p.setTestPreActive (true);
        e.reset (dynamic_cast<E*> (p.createEditor()));
        REQUIRE (e != nullptr);
        e->selectTabForTest (E::TabNull);
    }

    // One 60 Hz editor tick per 1/60 s of audio, as in a host playing in real time.
    void play (const std::vector<float>& pre, const std::vector<float>& post, size_t from, size_t to)
    {
        const int kTick = (int) (sr / 60.0);
        for (size_t i = from; i + kTick <= to; i += kTick)
        {
            juce::AudioBuffer<float> a (2, kTick), b (2, kTick);
            for (int c = 0; c < 2; ++c)
            {
                a.copyFrom (c, 0, pre.data()  + i, kTick);
                b.copyFrom (c, 0, post.data() + i, kTick);
            }
            p.injectProgramBlock (a, b);
            e->tickForTest();
            const int lag = p.getAlignLag();
            if (lagChanges.empty() || lagChanges.back() != lag) lagChanges.push_back (lag);
        }
    }

    pns::NullEngine::Result null() const { pns::NullEngine::Result r; p.getNull (r); return r; }

    size_t seconds (double s) const { return (size_t) (s * sr); }

    juce::String lagLog() const
    {
        juce::StringArray s;
        for (int l : lagChanges) s.add (juce::String (l));
        return s.joinIntoString (" -> ");
    }
};

} // namespace

TEST_CASE ("Null tab: an EQ'd programme reaches a null depth within a few seconds, and keeps it")
{
    // The scatter is a time, so it spans twice the samples at 96 kHz.
    double sr = 48000.0;
    bool highPass = false;
    SUBCASE ("48 kHz") { sr = 48000.0; }
    SUBCASE ("96 kHz") { sr = 96000.0; }
    SUBCASE ("48 kHz, with a high-pass") { highPass = true; }
    CAPTURE (sr);
    CAPTURE (highPass);

    Rig rig (sr);
    const auto x = programme ((int) rig.seconds (10.0), 89, sr);
    const auto y = delayed (eq (x, sr, highPass), kLatency);
    rig.play (x, y, 0, rig.seconds (5.0));
    INFO ("alignment lags: " << rig.lagLog());
    CHECK (rig.e->summaryForTest().heroLabel == "Null depth");

    // From then on the scatter doesn't keep restarting the average. One
    // restart is allowed: a first estimate that landed off the true delay
    // moves to the value the later estimates keep giving.
    int lastFrames = rig.null().frames, restarts = 0;
    for (double t = 5.0; t < 10.0; t += 0.5)
    {
        rig.play (x, y, rig.seconds (t), rig.seconds (t + 0.5));
        const int frames = rig.null().frames;
        if (frames < lastFrames) ++restarts;
        lastFrames = frames;
    }
    CHECK (restarts <= 1);
    const auto r = rig.null();
    CHECK (r.frames >= 20);
    if (highPass)   // the estimates themselves centre a few samples early here
        CHECK (std::abs (r.alignLag - kLatency) <= pns::analysis::LagHold (sr).nearSamples());
    else
        CHECK (r.alignLag == kLatency);   // lined up on the true delay, not near it
    CHECK (rig.e->summaryForTest().heroLabel == "Null depth");
}

TEST_CASE ("Null tab: a real change in the plugin's delay re-aligns within three seconds")
{
    constexpr double sr = 48000.0;
    constexpr int kNewLatency = kLatency + 480;   // swapped for a plugin with 10 ms of lookahead
    Rig rig (sr);
    const auto x = programme ((int) rig.seconds (12.0), 90, sr);
    const size_t swap = rig.seconds (5.0);
    const auto y = delayed (eq (x, sr), kLatency, swap, kNewLatency);

    rig.play (x, y, 0, swap);
    INFO ("alignment lags: " << rig.lagLog());
    REQUIRE (rig.p.getAlignLag() == kLatency);

    // An estimate needs 1.5 s of Post from after the swap, comes every
    // 0.5 s, and a jump is confirmed by two more: within three seconds
    // it is lined up within a few samples of the new delay...
    rig.play (x, y, swap, swap + rig.seconds (3.0));
    CHECK (std::abs (rig.p.getAlignLag() - kNewLatency) <= 4);

    // ...then exactly on it, and the null comes back there.
    rig.play (x, y, swap + rig.seconds (3.0), x.size());
    const auto r = rig.null();
    CHECK (r.frames >= 10);
    CHECK (r.alignLag == kNewLatency);
    CHECK (rig.e->summaryForTest().heroLabel == "Null depth");
}
