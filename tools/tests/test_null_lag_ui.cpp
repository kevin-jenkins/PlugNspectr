// Null tab against a phase-shifting plugin (kevin-jenkins/biltroy-bench-backlog#89),
// through the real editor's delay tracking: an EQ scatters each delay
// estimate around the true delay, and that scatter must not keep restarting
// the null or leave it lined up off the true delay. A real change of delay
// must still re-align.
#include "doctest.h"
#include "helpers.h"
#include "programme.h"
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
    const auto x = pnst::programme ((int) rig.seconds (10.0), 89, sr);
    const auto y = delayed (pnst::eq (x, sr, highPass), kLatency);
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
    const auto x = pnst::programme ((int) rig.seconds (12.0), 90, sr);
    const size_t swap = rig.seconds (5.0);
    const auto y = delayed (pnst::eq (x, sr), kLatency, swap, kNewLatency);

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
