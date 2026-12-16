// Linear-measurement engine: drive injectMeasurementBlock with known Pre/Post
// relationships and assert the measured transfer function (H1 = Sxy/Sxx).
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"

#include <array>
#include <memory>
#include <cmath>
#include <utility>
#include <vector>

using P = PlugNspectrPostProcessor;

namespace
{
constexpr int N   = P::kEqFftDefault;  // 16384
constexpr int blk = pnst::kBlk;        // 4800
const double  PI  = 3.14159265358979323846;

// A prepared, Pre-active processor (sample rate captured in prepareToPlay).
struct PreparedPost
{
    P proc;
    PreparedPost() { proc.prepareToPlay (pnst::kSR, blk); proc.setTestPreActive (true); }
};
} // namespace

TEST_CASE ("Linear: flat gain x0.5 -> -6.02 dB, 0 phase, coherence ~1")
{
    PreparedPost p;
    juce::Random rng (1);
    std::vector<float> pre ((size_t) blk), post ((size_t) blk);

    p.proc.resetMeasurement();
    for (int b = 0; b < 400; ++b)
    {
        for (int i = 0; i < blk; ++i)
        {
            pre[(size_t) i]  = rng.nextFloat() * 2.0f - 1.0f;
            post[(size_t) i] = pre[(size_t) i] * 0.5f;
        }
        p.proc.injectMeasurementBlock (pre.data(), post.data(), blk);
    }

    P::MeasResult r;
    p.proc.getMeasurement (r);
    const int k = pnst::binAt (1000.0, N);

    REQUIRE (r.frames > 0);
    INFO ("mag@1k=" << r.magDb[k] << "  phase@1k(deg)=" << pnst::radToDeg (r.phase[k])
                    << "  coh@1k=" << r.coh[k]);
    CHECK (std::abs (r.magDb[k] - (-6.02f)) < 0.3f);
    CHECK (std::abs (pnst::radToDeg (r.phase[k])) < 3.0);
    CHECK (r.coh[k] > 0.98f);
}

TEST_CASE ("Linear: pure 10-sample delay -> flat mag, latency=10, group delay ~0.208 ms")
{
    PreparedPost p;
    juce::Random rng (2);
    std::vector<float> pre ((size_t) blk), post ((size_t) blk);

    p.proc.resetMeasurement();
    constexpr int D = 10;
    std::array<float, D> hist {}; int hp = 0;
    for (int b = 0; b < 400; ++b)
    {
        for (int i = 0; i < blk; ++i)
        {
            const float x = rng.nextFloat() * 2.0f - 1.0f;
            post[(size_t) i]  = hist[(size_t) hp];   // x delayed by D
            hist[(size_t) hp] = x;
            hp = (hp + 1) % D;
            pre[(size_t) i] = x;
        }
        p.proc.injectMeasurementBlock (pre.data(), post.data(), blk);
    }

    P::MeasResult r;
    p.proc.getMeasurement (r);

    const int k1 = pnst::binAt (500.0, N), k2 = pnst::binAt (1500.0, N);
    const double f1 = (double) k1 * pnst::kSR / N, f2 = (double) k2 * pnst::kSR / N;
    const double gdMs = -(r.phase[k2] - r.phase[k1]) / (2.0 * PI * (f2 - f1)) * 1000.0;

    INFO ("mag@1k=" << r.magDb[pnst::binAt (1000.0, N)] << "  latency=" << r.latencySamples
                    << "  groupDelay(ms)=" << gdMs);
    CHECK (std::abs (r.magDb[pnst::binAt (1000.0, N)]) < 0.5f);   // flat magnitude
    CHECK (r.latencySamples == 10);
    CHECK (std::abs (gdMs - 0.2083) < 0.03);
}

TEST_CASE ("Linear: one-pole LP at fc=1k -> -3 dB / -45 deg at fc, ~-12 dB at 4k")
{
    PreparedPost p;
    juce::Random rng (3);
    std::vector<float> pre ((size_t) blk), post ((size_t) blk);

    p.proc.resetMeasurement();
    const double fc = 1000.0;
    const float  a  = (float) (1.0 - std::exp (-2.0 * PI * fc / pnst::kSR));
    float y = 0.0f;
    for (int b = 0; b < 400; ++b)
    {
        for (int i = 0; i < blk; ++i)
        {
            const float x = rng.nextFloat() * 2.0f - 1.0f;
            y += a * (x - y);
            pre[(size_t) i] = x; post[(size_t) i] = y;
        }
        p.proc.injectMeasurementBlock (pre.data(), post.data(), blk);
    }

    P::MeasResult r;
    p.proc.getMeasurement (r);
    const int kc = pnst::binAt (1000.0, N), k4 = pnst::binAt (4000.0, N);

    INFO ("mag@1k=" << r.magDb[kc] << "  phase@1k(deg)=" << pnst::radToDeg (r.phase[kc])
                    << "  mag@4k=" << r.magDb[k4]);
    CHECK (std::abs (r.magDb[kc] - (-3.0f)) < 0.6f);
    CHECK (std::abs (pnst::radToDeg (r.phase[kc]) - (-45.0)) < 6.0);
    CHECK (std::abs (r.magDb[k4] - (-12.0f)) < 1.5f);
}

// A chain delay beyond half the FFT frame used to collapse the EQ curve: Pre
// and Post frames barely overlapped. With the delay supplied (setAlignLag, as
// the editor does from LagTracker), Pre is delayed to match.
TEST_CASE ("Linear: 10000-sample chain delay measures cleanly once aligned")
{
    auto measure = [] (int alignLag)
    {
        auto proc = std::make_unique<P>();
        proc->prepareToPlay (pnst::kSR, blk);
        proc->setTestPreActive (true);
        proc->setLinearMeasuring (true);
        proc->setAlignLag (alignLag);

        constexpr int kDelay = 10000;   // beyond half the 16k frame
        juce::Random rng (3);
        std::vector<float> hist ((size_t) kDelay, 0.0f);   // the "plugin": a pure delay
        juce::AudioBuffer<float> pre (1, blk), post (1, blk);
        for (int b = 0; b < 200; ++b)
        {
            for (int i = 0; i < blk; ++i)
            {
                const float x = rng.nextFloat() * 2.0f - 1.0f;
                pre.setSample (0, i, x);
                post.setSample (0, i, hist[(size_t) ((b * blk + i) % kDelay)]);
                hist[(size_t) ((b * blk + i) % kDelay)] = x;
            }
            proc->injectProgramBlock (pre, post);
        }
        P::MeasResult r;
        proc->getMeasurement (r);
        return r;
    };

    const int k = pnst::binAt (1000.0, N);

    const auto unaligned = measure (0);
    INFO ("unaligned coh@1k=" << unaligned.coh[k]);
    CHECK (unaligned.coh[k] < 0.5f);

    const auto aligned = measure (10000);
    INFO ("aligned mag@1k=" << aligned.magDb[k] << " coh@1k=" << aligned.coh[k]
          << " latency=" << aligned.latencySamples << "+" << aligned.alignSamples);
    CHECK (aligned.coh[k] > 0.98f);
    CHECK (std::abs (aligned.magDb[k]) < 0.3f);
    CHECK (aligned.latencySamples + aligned.alignSamples == 10000);
}

// The EQ Curve's noise level (kevin-jenkins/biltroy-bench-backlog#56). A
// dynamic EQ changes shape with level, so a new level restarts the average
// instead of mixing two levels into one curve. Blocks Pre played before it
// took the new level, and the aligned Pre's tail at the old level, stay out.
namespace
{
// A plugin that is a pure delay with a gain that depends on the level it was
// fed at: what a level-dependent EQ looks like at one frequency.
struct LevelRig
{
    static constexpr int kDelay = 8000;
    std::unique_ptr<P> proc = std::make_unique<P>();
    juce::Random rng { 56 };
    std::vector<float> hist = std::vector<float> ((size_t) kDelay, 0.0f);
    int64_t written = 0;
    int channels;

    explicit LevelRig (int ch) : channels (ch)
    {
        proc->prepareToPlay (pnst::kSR, blk);
        proc->setTestPreActive (true);
        proc->setAlignLag (kDelay);
        proc->setNoiseLevelDb (pns::kNoiseLevelDefaultDb);
        if (ch == 1) proc->setLinearMeasuring (true);
        else         proc->setStereoMeasuring (true);
    }

    // `blocks` blocks of noise at `levelDb`, as Pre reports it, through the
    // plugin at `gain`. Both channels get the same noise and gain.
    void play (int blocks, double levelDb, float gain)
    {
        const float amp = (float) std::pow (10.0, levelDb / 20.0);
        juce::AudioBuffer<float> pre (channels, blk), post (channels, blk);
        P::PreStimulus stim;
        stim.noiseLevelDb = levelDb;
        for (int b = 0; b < blocks; ++b)
        {
            for (int i = 0; i < blk; ++i, ++written)
            {
                const float x = amp * (rng.nextFloat() * 2.0f - 1.0f);
                float& slot = hist[(size_t) (written % kDelay)];
                for (int c = 0; c < channels; ++c) { pre.setSample (c, i, x); post.setSample (c, i, slot); }
                slot = gain * x;
            }
            proc->injectProgramBlock (pre, post, stim);
        }
        REQUIRE (proc->waitForEqWorkerForTest (5000));
    }

    std::pair<int, float> mono()
    {
        P::MeasResult r;
        proc->getMeasurement (r);
        return { r.frames, r.frames > 0 ? r.magDb[(size_t) pnst::binAt (1000.0, N)] : 0.0f };
    }
    int stereoFrames()
    {
        P::StereoMeasResult r;
        proc->getStereoMeasurement (r, false);
        return r.frames;
    }
};
} // namespace

TEST_CASE ("Linear: a new noise level restarts the EQ average")
{
    constexpr double kNew = -30.0;
    LevelRig rig (1);
    rig.play (60, pns::kNoiseLevelDefaultDb, 0.1f);
    REQUIRE (rig.mono().first > 0);
    CHECK (rig.mono().second == doctest::Approx (-20.0).epsilon (0.01));

    rig.proc->setNoiseLevelDb (kNew);
    CHECK (rig.mono().first == 0);

    // Pre hasn't taken the new level yet: those blocks are not averaged.
    rig.play (20, pns::kNoiseLevelDefaultDb, 0.1f);
    CHECK (rig.mono().first == 0);

    // At the new level, the first frames read the new gain alone: the
    // aligned Pre's last kDelay samples at the old level are skipped.
    rig.play (10, kNew, 0.5f);
    const auto [frames, magDb] = rig.mono();
    INFO ("frames " << frames << ", mag at 1 kHz " << magDb << " dB");
    CHECK (frames > 0);
    CHECK (magDb == doctest::Approx (-6.02).epsilon (0.02));

    // The same level again is no change.
    rig.proc->setNoiseLevelDb (kNew);
    CHECK (rig.mono().first == frames);
}

TEST_CASE ("Linear: a new noise level restarts the two-curve EQ average too")
{
    LevelRig rig (2);
    rig.play (60, pns::kNoiseLevelDefaultDb, 0.1f);
    REQUIRE (rig.stereoFrames() > 0);
    rig.proc->setNoiseLevelDb (-24.0);
    CHECK (rig.stereoFrames() == 0);
    rig.play (20, pns::kNoiseLevelDefaultDb, 0.1f);
    CHECK (rig.stereoFrames() == 0);
    rig.play (10, -24.0, 0.5f);
    CHECK (rig.stereoFrames() > 0);
}

TEST_CASE ("Linear: a level outside -48..0 dBFS is clamped as Pre clamps it")
{
    LevelRig rig (1);
    rig.play (60, pns::kNoiseLevelDefaultDb, 0.5f);
    REQUIRE (rig.mono().first > 0);
    rig.proc->setNoiseLevelDb (-100.0);
    rig.play (20, -48.0, 0.5f);   // what Pre plays for -100
    CHECK (rig.mono().first > 0);
}
