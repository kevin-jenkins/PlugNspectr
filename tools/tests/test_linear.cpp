// Linear-measurement engine: drive injectMeasurementBlock with known Pre/Post
// relationships and assert the measured transfer function (H1 = Sxy/Sxx).
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"

#include <atomic>
#include <chrono>
#include <limits>
#include <thread>
#include <array>
#include <memory>
#include <cmath>
#include <utility>
#include <vector>

using P = PostProcessor;

namespace
{
constexpr int N   = P::kEqFftDefault;  // 16384
constexpr int blk = scopetest::kBlk;        // 4800
const double  PI  = 3.14159265358979323846;

// A prepared, Pre-active processor (sample rate captured in prepareToPlay).
struct PreparedPost
{
    P proc;
    PreparedPost() { proc.prepareToPlay (scopetest::kSR, blk); proc.setTestPreActive (true); }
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
    const int k = scopetest::binAt (1000.0, N);

    REQUIRE (r.frames > 0);
    INFO ("mag@1k=" << r.magDb[k] << "  phase@1k(deg)=" << scopetest::radToDeg (r.phase[k])
                    << "  coh@1k=" << r.coh[k]);
    CHECK (std::abs (r.magDb[k] - (-6.02f)) < 0.3f);
    CHECK (std::abs (scopetest::radToDeg (r.phase[k])) < 3.0);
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

    const int k1 = scopetest::binAt (500.0, N), k2 = scopetest::binAt (1500.0, N);
    const double f1 = (double) k1 * scopetest::kSR / N, f2 = (double) k2 * scopetest::kSR / N;
    const double gdMs = -(r.phase[k2] - r.phase[k1]) / (2.0 * PI * (f2 - f1)) * 1000.0;

    INFO ("mag@1k=" << r.magDb[scopetest::binAt (1000.0, N)] << "  latency=" << r.latencySamples
                    << "  groupDelay(ms)=" << gdMs);
    CHECK (std::abs (r.magDb[scopetest::binAt (1000.0, N)]) < 0.5f);   // flat magnitude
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
    const float  a  = (float) (1.0 - std::exp (-2.0 * PI * fc / scopetest::kSR));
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
    const int kc = scopetest::binAt (1000.0, N), k4 = scopetest::binAt (4000.0, N);

    INFO ("mag@1k=" << r.magDb[kc] << "  phase@1k(deg)=" << scopetest::radToDeg (r.phase[kc])
                    << "  mag@4k=" << r.magDb[k4]);
    CHECK (std::abs (r.magDb[kc] - (-3.0f)) < 0.6f);
    CHECK (std::abs (scopetest::radToDeg (r.phase[kc]) - (-45.0)) < 6.0);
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
        proc->prepareToPlay (scopetest::kSR, blk);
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
            // The live path hands each frame to the EQ worker and drops one
            // that arrives while the last is still being processed. Real
            // time leaves the worker the frame's duration; this loop does
            // not, so wait for it, or which frames get averaged depends on
            // the scheduler (and the result read below may miss the last).
            REQUIRE (proc->waitForEqWorkerForTest (scopetest::kWorkerWaitMs));
        }
        P::MeasResult r;
        proc->getMeasurement (r);
        return r;
    };

    const int k = scopetest::binAt (1000.0, N);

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

// The EQ Curve's noise level. A dynamic EQ changes shape with level, so a new
// level restarts the average instead of mixing two levels into one curve.
// Blocks Pre played before it took the new level, and the aligned Pre's tail at
// the old level, stay out.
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

    explicit LevelRig (int ch, int alignLag = kDelay) : channels (ch)
    {
        proc->prepareToPlay (scopetest::kSR, blk);
        proc->setTestPreActive (true);
        proc->setAlignLag (alignLag);
        proc->setNoiseLevelDb (scope::kNoiseLevelDefaultDb);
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
        REQUIRE (proc->waitForEqWorkerForTest (scopetest::kWorkerWaitMs));
    }

    std::pair<int, float> mono()
    {
        P::MeasResult r;
        proc->getMeasurement (r);
        return { r.frames, r.frames > 0 ? r.magDb[(size_t) scopetest::binAt (1000.0, N)] : 0.0f };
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
    rig.play (60, scope::kNoiseLevelDefaultDb, 0.1f);
    REQUIRE (rig.mono().first > 0);
    CHECK (rig.mono().second == doctest::Approx (-20.0).epsilon (0.01));

    rig.proc->setNoiseLevelDb (kNew);
    CHECK (rig.mono().first == 0);

    // Pre hasn't taken the new level yet: those blocks are not averaged.
    rig.play (20, scope::kNoiseLevelDefaultDb, 0.1f);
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
    rig.play (60, scope::kNoiseLevelDefaultDb, 0.1f);
    REQUIRE (rig.stereoFrames() > 0);
    rig.proc->setNoiseLevelDb (-24.0);
    CHECK (rig.stereoFrames() == 0);
    rig.play (20, scope::kNoiseLevelDefaultDb, 0.1f);
    CHECK (rig.stereoFrames() == 0);
    rig.play (10, -24.0, 0.5f);
    CHECK (rig.stereoFrames() > 0);
}

TEST_CASE ("Linear: a level outside -48..0 dBFS is clamped as Pre clamps it")
{
    LevelRig rig (1);
    rig.play (60, scope::kNoiseLevelDefaultDb, 0.5f);
    REQUIRE (rig.mono().first > 0);
    rig.proc->setNoiseLevelDb (-100.0);
    rig.play (20, -48.0, 0.5f);   // what Pre plays for -100
    CHECK (rig.mono().first > 0);
}

// Alignment may not remove all of the chain's delay (the lag not locked yet,
// or held while it moves); the EQ measures what is left, up to a frame. So the
// wait after a level change is the alignment lag plus a frame.
TEST_CASE ("Linear: after a new noise level, a frame more passes before averaging")
{
    LevelRig rig (1, 0);
    rig.play (60, scope::kNoiseLevelDefaultDb, 0.5f);
    rig.proc->setNoiseLevelDb (-30.0);
    rig.play (5, -30.0, 0.5f);          // 24000 samples: under two 16k frames
    CHECK (rig.mono().first == 0);
    rig.play (10, -30.0, 0.5f);
    CHECK (rig.mono().first > 0);
}

// The window closing (or Measure pausing) stops the noise with a default
// command; the curve measured at the level asked for stays.
TEST_CASE ("Linear: stopping the noise keeps the curve and its level")
{
    LevelRig rig (1);
    rig.proc->setNoiseLevelDb (-30.0);
    rig.play (60, -30.0, 0.5f);
    const int frames = rig.mono().first;
    REQUIRE (frames > 0);
    rig.proc->postCommand (scope::CmdBlock {});   // everything off, default level
    CHECK (rig.mono().first == frames);
    rig.play (20, -30.0, 0.5f);                     // the noise back at the same level: no restart
    CHECK (rig.mono().first > frames);
}

TEST_CASE ("Noise level match: what waits and what doesn't")
{
    constexpr double kAsked = -30.0;
    SUBCASE ("at the start nothing waits: there was no other level")
    {
        scope::NoiseLevelMatch m;
        CHECK (m.accept (true, kAsked, kAsked, 10000, 100));
    }
    SUBCASE ("a pause in the noise doesn't wait again")
    {
        scope::NoiseLevelMatch m;
        CHECK (m.accept (false, scope::kNoNoiseDb, kAsked, 10000, 100));
        CHECK (m.accept (true, kAsked, kAsked, 10000, 100));
    }
    SUBCASE ("another level waits the settle, read again every block")
    {
        scope::NoiseLevelMatch m;
        CHECK (! m.accept (true, -12.0, kAsked, 300, 100));
        CHECK (! m.accept (true, kAsked, kAsked, 300, 100));   // 0 heard
        CHECK (! m.accept (true, kAsked, kAsked, 300, 100));   // 100
        CHECK (! m.accept (true, kAsked, kAsked, 300, 100));   // 200
        CHECK (! m.accept (true, kAsked, kAsked, 500, 100));   // 300, but the settle grew
        CHECK (! m.accept (true, kAsked, kAsked, 500, 100));   // 400
        CHECK (m.accept (true, kAsked, kAsked, 500, 100));     // 500
    }
    SUBCASE ("a new level asked for waits even if Pre already plays it")
    {
        scope::NoiseLevelMatch m;
        CHECK (! m.accept (true, kAsked, kAsked, 100, 100, true));
        CHECK (m.accept (true, kAsked, kAsked, 100, 100));
    }
}

// A NaN or Inf from the plugin: its frame is left out of the average,
// which otherwise stays NaN for good (decay * NaN is NaN).
TEST_CASE ("Linear: a non-finite Post sample doesn't poison the average")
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
        if (b == 100) post[7] = std::numeric_limits<float>::quiet_NaN();
        if (b == 200) post[7] = std::numeric_limits<float>::infinity();
        if (b == 300) post[7] = 1.0e20f;   // a runaway level, finite
        p.proc.injectMeasurementBlock (pre.data(), post.data(), blk);
    }

    P::MeasResult r;
    p.proc.getMeasurement (r);
    const int k = scopetest::binAt (1000.0, N);
    REQUIRE (r.frames > 0);
    INFO ("mag@1k=" << r.magDb[k] << "  coh@1k=" << r.coh[k]);
    CHECK (std::abs (r.magDb[k] - (-6.02f)) < 0.3f);
    CHECK (r.coh[k] > 0.98f);
}

namespace
{
// Two channels of independent noise through the live path, Post = Pre / 2.
void programBlock (P& proc, juce::Random& rng)
{
    juce::AudioBuffer<float> pre (2, blk), post (2, blk);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < blk; ++i)
        {
            const float x = rng.nextFloat() * 2.0f - 1.0f;
            pre.setSample (c, i, x);
            post.setSample (c, i, 0.5f * x);
        }
    proc.injectProgramBlock (pre, post);
}
} // namespace

// The audio thread never waits for the EQ worker or a reader: with
// every lock they take held elsewhere, the live path keeps running, both EQ
// engines measuring.
TEST_CASE ("Linear: the audio thread never waits on the EQ engines' locks")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (scopetest::kSR, blk);
    proc->setTestPreActive (true);
    proc->setLinearMeasuring (true);
    proc->setStereoMeasuring (true);
    juce::Random rng (11);

    std::atomic<bool> held { false }, release { false };
    std::thread reader ([&]
    {
        const juce::ScopedLock a (proc->eqWorkLockForTest()), b (proc->measLockForTest()), c (proc->mimoLockForTest());
        held = true;
        while (! release) std::this_thread::yield();
    });
    while (! held) std::this_thread::yield();
    std::atomic<bool> done { false };
    std::thread audio ([&]
    {
        for (int b = 0; b < 20; ++b) programBlock (*proc, rng);   // several frames of each engine
        done = true;
    });
    // Blocked on the held lock it would never finish, so the guard is only a
    // guard: on a busy machine the thread may take seconds to be scheduled.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (scopetest::kWorkerWaitMs);
    while (! done && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    CHECK (done.load());
    release = true;
    audio.join();
    reader.join();
    CHECK (proc->eqFramesElsewhereForTest() == 0);   // no FFT ran on the audio thread

    // Let go, the engines measure what the live path hands them.
    for (int b = 0; b < 20; ++b) { programBlock (*proc, rng); REQUIRE (proc->waitForEqWorkerForTest (scopetest::kWorkerWaitMs)); }
    P::MeasResult r;
    proc->getMeasurement (r);
    CHECK (r.frames > 0);
}

// The audio thread, the EQ worker and a UI reading, resizing and resetting,
// all at once for seconds. Every reading is one moment's: its bins
// match its FFT size, its rate is the one prepared, and wherever it has
// averaged it reads Post = Pre / 2.
TEST_CASE ("Linear: a reader racing the live path and resizes never sees a torn reading")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (scopetest::kSR, blk);
    proc->setTestPreActive (true);
    proc->setLinearMeasuring (true);
    proc->setStereoMeasuring (true);
    std::atomic<bool> stop { false };
    std::thread audio ([&]
    {
        juce::Random rng (12);
        while (! stop) programBlock (*proc, rng);
    });
    int reads = 0, bad = 0, withData = 0, withStereo = 0;
    const int k = scopetest::binAt (1000.0, N);
    // Three seconds of racing, and on until the engines have published enough
    // to check, however slowly a busy machine runs the worker.
    const auto start = std::chrono::steady_clock::now();
    const auto end = start + std::chrono::seconds (3), cap = start + std::chrono::milliseconds (scopetest::kWorkerWaitMs);
    while (std::chrono::steady_clock::now() < cap
           && (std::chrono::steady_clock::now() < end || withData <= 10 || withStereo <= 10))
    {
        if (reads % 40 == 39)  proc->setEqFftSize (proc->getEqFftSize() == N ? 2 * N : N);
        if (reads % 25 == 24)  proc->resetMeasurement();
        if (reads % 25 == 12)  proc->resetStereoMeasurement();
        P::MeasResult r;
        proc->getMeasurement (r);
        P::StereoMeasResult sr;
        proc->getStereoMeasurement (sr, false);
        ++reads;
        if (r.fftSize != N && r.fftSize != 2 * N) ++bad;
        if ((int) r.magDb.size() != r.fftSize / 2 + 1) ++bad;
        if (r.sampleRate != scopetest::kSR || sr.sampleRate != scopetest::kSR) ++bad;
        if ((int) sr.magDb[0].size() != sr.fftSize / 2 + 1 || (int) sr.magDb[1].size() != sr.fftSize / 2 + 1) ++bad;
        if (sr.frames > 1)   // one frame's 2x2 input matrix is singular: H needs two
        {
            ++withStereo;
            const int kk = k * sr.fftSize / N;
            for (int c = 0; c < 2; ++c)
                if (std::abs (sr.magDb[c][(size_t) kk] - (-6.02f)) > 0.5f) ++bad;
        }
        if (r.frames > 0)
        {
            ++withData;
            const int kk = k * r.fftSize / N;
            if (std::abs (r.magDb[(size_t) kk] - (-6.02f)) > 0.5f) ++bad;
        }
        std::this_thread::sleep_for (std::chrono::milliseconds (2));
    }
    stop = true;
    audio.join();
    INFO ("reads " << reads << ", with data " << withData << ", stereo " << withStereo);
    CHECK (bad == 0);
    CHECK (withData > 10);
    CHECK (withStereo > 10);
}

// A resize landing while resetStereoMeasurement sizes its new accumulator:
// what it swaps in is the new size, or the worker would write past it.
TEST_CASE ("Linear: a stereo reset racing a resize sizes its accumulator for the new FFT")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (scopetest::kSR, blk);
    REQUIRE (proc->getEqFftSize() == N);
    proc->setMimoResetPauseForTest ([&] { if (proc->getEqFftSize() == N) proc->setEqFftSize (2 * N); });
    proc->resetStereoMeasurement();
    proc->setMimoResetPauseForTest ({});
    CHECK (proc->mimoBinsForTest() == 2 * N / 2 + 1);
}
