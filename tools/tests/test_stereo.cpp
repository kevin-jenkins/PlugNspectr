// Stereo image engine — width (Side/Mid, dB) and correlation per band, plus the
// broadband correlation / mono-loss readouts. Driven through injectStereoBlock so
// no IPC or editor is involved. Cases are closed-form: mono, anti-phase,
// uncorrelated, a known Mid/Side ratio, and a band-limited widener.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"

#include <atomic>
#include <chrono>
#include <limits>
#include <thread>
#include <cmath>
#include <random>
#include <vector>

using P = PostProcessor;

namespace
{
constexpr double PI = 3.14159265358979323846;

// Feed the engine the same L/R pair as both Pre and Post for enough blocks that
// the exponential averages settle.
void drive (P& proc, const std::vector<float>& l, const std::vector<float>& r, int blocks = 40)
{
    const int n = (int) l.size();
    for (int b = 0; b < blocks; ++b)
        proc.injectStereoBlock (l.data(), r.data(), l.data(), r.data(), n);
}

// Bin index for a frequency, matching the engine's linear FFT bin spacing.
int binOf (double hz)
{
    const double binW = scopetest::kSR / (double) P::kFftSize;
    return juce::jlimit (0, P::kNumSpecBins - 1, (int) std::lround (hz / binW));
}

std::vector<float> sine (double hz, double amp, int n, double phase = 0.0)
{
    std::vector<float> v ((size_t) n);
    const double inc = 2.0 * PI * hz / scopetest::kSR;
    for (int i = 0; i < n; ++i) v[(size_t) i] = (float) (amp * std::sin (inc * i + phase));
    return v;
}
} // namespace

TEST_CASE ("Stereo: mono source — correlation +1, width at floor")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);

    const auto l = sine (1000.0, 0.5, scopetest::kBlk);
    drive (proc, l, l);                            // R == L

    P::StereoResult r;
    proc.getStereo (r);
    const int b = binOf (1000.0);

    INFO ("corr=" << r.corrPost[(size_t) b] << " width=" << r.widthPost[(size_t) b]
                  << " bbCorr=" << r.bbCorrPost << " monoLoss=" << r.monoLossPost);
    CHECK (r.corrPost[(size_t) b] > 0.99f);        // perfectly correlated
    CHECK (r.widthPost[(size_t) b] == P::kStereoFloorDb);   // no side energy at all
    CHECK (r.bbCorrPost > 0.99f);
    CHECK (std::abs (r.monoLossPost) < 0.2f);      // mono-safe: nothing lost summing
}

TEST_CASE ("Stereo: anti-phase — correlation -1 and mono collapse")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);

    const auto l = sine (1000.0, 0.5, scopetest::kBlk);
    std::vector<float> r_ (l.size());
    for (size_t i = 0; i < l.size(); ++i) r_[i] = -l[i];   // R == -L
    drive (proc, l, r_);

    P::StereoResult r;
    proc.getStereo (r);
    const int b = binOf (1000.0);

    INFO ("corr=" << r.corrPost[(size_t) b] << " bbCorr=" << r.bbCorrPost
                  << " monoLoss=" << r.monoLossPost);
    CHECK (r.corrPost[(size_t) b] < -0.99f);
    CHECK (r.bbCorrPost < -0.99f);
    CHECK (r.monoLossPost < -30.0f);               // sums to (near) silence in mono
}

TEST_CASE ("Stereo: uncorrelated noise — correlation ~0, width ~0 dB")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);

    std::mt19937 rngL (1234), rngR (9876);
    std::uniform_real_distribution<float> d (-0.3f, 0.3f);
    std::vector<float> l ((size_t) scopetest::kBlk), r_ ((size_t) scopetest::kBlk);

    // Fresh independent noise every block so the averages see many realisations.
    for (int b = 0; b < 200; ++b)
    {
        for (int i = 0; i < scopetest::kBlk; ++i) { l[(size_t) i] = d (rngL); r_[(size_t) i] = d (rngR); }
        proc.injectStereoBlock (l.data(), r_.data(), l.data(), r_.data(), scopetest::kBlk);
    }

    P::StereoResult r;
    proc.getStereo (r);

    // Average the mid-band bins — a single bin of a noise estimate is noisy.
    double wSum = 0.0, cSum = 0.0; int cnt = 0;
    for (int b = binOf (500.0); b <= binOf (5000.0); ++b)
    { wSum += r.widthPost[(size_t) b]; cSum += r.corrPost[(size_t) b]; ++cnt; }
    const double wAvg = wSum / cnt, cAvg = cSum / cnt;

    INFO ("width avg=" << wAvg << " corr avg=" << cAvg << " bbCorr=" << r.bbCorrPost);
    CHECK (std::abs (cAvg) < 0.15);       // decorrelated
    CHECK (std::abs (wAvg) < 2.0);        // equal mid and side energy → ~0 dB
    CHECK (std::abs (r.bbCorrPost) < 0.15);
}

TEST_CASE ("Stereo: known Mid/Side ratio reads the expected width")
{
    // L = m + s, R = m - s  =>  Mid = m, Side = s, width = 20·log10(s/m).
    // s/m = 0.5 → -6.02 dB.
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);

    const double m = 0.4, s = 0.2;
    const auto mid  = sine (1000.0, m, scopetest::kBlk);
    // Side at a different frequency would land in another bin, so use the same
    // tone with a 90° offset: still Mid/Side separable per bin by power.
    const auto side = sine (1000.0, s, scopetest::kBlk, PI * 0.5);

    std::vector<float> l ((size_t) scopetest::kBlk), r_ ((size_t) scopetest::kBlk);
    for (int i = 0; i < scopetest::kBlk; ++i)
    {
        l [(size_t) i] = mid[(size_t) i] + side[(size_t) i];
        r_[(size_t) i] = mid[(size_t) i] - side[(size_t) i];
    }
    drive (proc, l, r_);

    P::StereoResult r;
    proc.getStereo (r);
    const int b = binOf (1000.0);
    const float expected = (float) (20.0 * std::log10 (s / m));   // -6.02 dB

    INFO ("width=" << r.widthPost[(size_t) b] << " expected=" << expected);
    CHECK (std::abs (r.widthPost[(size_t) b] - expected) < 1.0f);
}

TEST_CASE ("Stereo: band-limited widener — width rises only above the corner")
{
    // Side energy only on the high tone: narrow at 200 Hz, wide at 5 kHz.
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);

    const auto lowMid  = sine (200.0,  0.4, scopetest::kBlk);          // mono content
    const auto highMid = sine (5000.0, 0.3, scopetest::kBlk);
    const auto highSide = sine (5000.0, 0.3, scopetest::kBlk, PI * 0.5);   // equal side → ~0 dB

    std::vector<float> l ((size_t) scopetest::kBlk), r_ ((size_t) scopetest::kBlk);
    for (int i = 0; i < scopetest::kBlk; ++i)
    {
        const float lo = lowMid[(size_t) i];
        l [(size_t) i] = lo + highMid[(size_t) i] + highSide[(size_t) i];
        r_[(size_t) i] = lo + highMid[(size_t) i] - highSide[(size_t) i];
    }
    drive (proc, l, r_);

    P::StereoResult r;
    proc.getStereo (r);
    const float wLow  = r.widthPost[(size_t) binOf (200.0)];
    const float wHigh = r.widthPost[(size_t) binOf (5000.0)];

    INFO ("width @200=" << wLow << " @5k=" << wHigh);
    CHECK (wLow  < -20.0f);               // low band is mono
    CHECK (wHigh > -3.0f);                // high band is wide
    CHECK (wHigh > wLow + 15.0f);         // and clearly separated
}

// A NaN or Inf from the plugin: the stereo averages, per band and
// broadband, leave it out instead of staying NaN for good. Post is
// anti-phase, so a poisoned average shows: the readouts fall back to +1.
TEST_CASE ("Stereo: a non-finite Post sample doesn't poison the readouts")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    const auto l = sine (1000.0, 0.5, scopetest::kBlk);
    const auto inv = sine (1000.0, -0.5, scopetest::kBlk);
    for (int b = 0; b < 40; ++b)
    {
        auto postL = l;
        if (b == 10) postL[5] = std::numeric_limits<float>::quiet_NaN();
        if (b == 20) postL[5] = std::numeric_limits<float>::infinity();
        if (b == 30) postL[5] = 1.0e20f;   // a runaway level, finite
        proc.injectStereoBlock (l.data(), l.data(), postL.data(), inv.data(), scopetest::kBlk);
    }
    P::StereoResult r;
    proc.getStereo (r);
    const int b = binOf (1000.0);
    INFO ("corr=" << r.corrPost[(size_t) b] << " bbCorr=" << r.bbCorrPost);
    CHECK (r.corrPost[(size_t) b] < -0.99f);
    CHECK (r.bbCorrPost < -0.99f);
}

// The audio thread never waits for a reader: with the lock held by a
// reader, frames keep accumulating; they are published by the first frame
// after it lets go, none lost.
TEST_CASE ("Stereo: the audio thread never waits for a reader holding the lock")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    const auto l = sine (1000.0, 0.5, P::kFftSize), r = sine (1000.0, 0.25, P::kFftSize);
    proc.injectStereoBlock (l.data(), r.data(), l.data(), r.data(), P::kFftSize);
    REQUIRE (proc.stereoFramesPublishedForTest() == 1);

    std::atomic<bool> held { false }, release { false };
    std::thread reader ([&]
    {
        const juce::ScopedLock sl (proc.stereoLockForTest());
        held = true;
        while (! release) std::this_thread::yield();
    });
    while (! held) std::this_thread::yield();
    std::atomic<bool> done { false };
    std::thread audio ([&]
    {
        for (int i = 0; i < 8; ++i) proc.injectStereoBlock (l.data(), r.data(), l.data(), r.data(), P::kFftSize);
        done = true;
    });
    // Blocked on the held lock it would never finish, so the guard is only a
    // guard: on a busy machine the thread may take seconds to be scheduled.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (scopetest::kWorkerWaitMs);
    while (! done && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    CHECK (done.load());   // eight frames finished while the reader held the lock
    release = true;
    audio.join();
    reader.join();
    CHECK (proc.stereoFramesPublishedForTest() == 1);   // none published under the reader
    proc.injectStereoBlock (l.data(), r.data(), l.data(), r.data(), P::kFftSize);
    CHECK (proc.stereoFramesPublishedForTest() == 10);   // the next one brings all of them
}

// A reset landing while the audio thread is finishing a frame: the
// sums it is about to publish began before the reset, so they aren't.
TEST_CASE ("Stereo: sums begun before a reset are never published after it")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    const auto l = sine (1000.0, 0.5, P::kFftSize), r = sine (1000.0, 0.25, P::kFftSize);
    for (int i = 0; i < 3; ++i) proc.injectStereoBlock (l.data(), r.data(), l.data(), r.data(), P::kFftSize);
    proc.setStereoBeforePublishForTest ([&] { proc.resetStereo(); });
    proc.injectStereoBlock (l.data(), r.data(), l.data(), r.data(), P::kFftSize);
    proc.setStereoBeforePublishForTest ({});
    CHECK (proc.stereoFramesPublishedForTest() == 0);   // the reset's, not the four frames before it
    proc.injectStereoBlock (l.data(), r.data(), l.data(), r.data(), P::kFftSize);
    CHECK (proc.stereoFramesPublishedForTest() == 1);   // counted from the reset
}

// A reset in the middle of a frame: the next frame is all audio from
// after it. Loud and wide before, silent after: the first frame published
// after the reset holds no energy, so no bin reads valid.
TEST_CASE ("Stereo: a reset forgets the half-filled frame")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    const int half = P::kFftSize / 2;
    const auto l = sine (1000.0, 0.5, half), r = sine (1000.0, -0.5, half);
    const std::vector<float> quiet ((size_t) P::kFftSize, 0.0f);
    proc.injectStereoBlock (l.data(), r.data(), l.data(), r.data(), half);
    proc.resetStereo();
    proc.injectStereoBlock (quiet.data(), quiet.data(), quiet.data(), quiet.data(), P::kFftSize);
    REQUIRE (proc.stereoFramesPublishedForTest() == 1);
    P::StereoResult res;
    proc.getStereo (res);
    int valid = 0;
    for (bool v : res.valid) valid += v ? 1 : 0;
    CHECK (valid == 0);
}

// An audio-thread writer, a UI reader and resets hammering the engine for
// seconds. R is always half of L, at a level that changes block to
// block: a consistent snapshot reads correlation +1 and a width of
// 20 log10 (1/3) dB everywhere; one mixed from two moments doesn't.
TEST_CASE ("Stereo: a reader racing the writer and resets never sees a torn snapshot")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    const double widthDb = 20.0 * std::log10 (1.0 / 3.0);   // side (1 - g) / mid (1 + g) with g = 1/2
    std::atomic<bool> stop { false };
    std::thread audio ([&]
    {
        std::mt19937 rng (5);
        std::vector<float> l (512), r (512);
        int b = 0;
        while (! stop)
        {
            const double amp = 0.05 + 0.9 * ((rng() % 1000) / 1000.0);
            for (int i = 0; i < 512; ++i)
            {
                l[(size_t) i] = (float) (amp * std::sin (2.0 * PI * 997.0 * (b * 512 + i) / scopetest::kSR));
                r[(size_t) i] = 0.5f * l[(size_t) i];
            }
            proc.injectStereoBlock (l.data(), r.data(), l.data(), r.data(), 512);
            ++b;
        }
    });
    std::thread resets ([&]
    {
        while (! stop) { std::this_thread::sleep_for (std::chrono::milliseconds (7)); proc.resetStereo(); }
    });
    int reads = 0, bad = 0, withData = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds (3);
    while (std::chrono::steady_clock::now() < end)
    {
        P::StereoResult res;
        proc.getStereo (res);
        ++reads;
        if (res.bbCorrPost == 1.0f && res.bbWidthPost == P::kStereoFloorDb) continue;   // just reset
        ++withData;
        if (std::abs (res.bbCorrPost - 1.0f) > 1.0e-4f || std::abs (res.bbCorrPre - 1.0f) > 1.0e-4f) ++bad;
        if (std::abs (res.bbWidthPost - widthDb) > 0.01) ++bad;
        const int k = binOf (997.0);
        if (res.valid[(size_t) k] && std::abs (res.widthPost[(size_t) k] - widthDb) > 0.01) ++bad;
    }
    stop = true;
    audio.join();
    resets.join();
    INFO ("reads " << reads << ", with data " << withData);
    CHECK (bad == 0);
    CHECK (withData > 10);
}
