// EQ Curve resolution (kevin-jenkins/biltroy-bench-backlog#12): the measurement
// FFT is selectable (16k default, 32k, 64k), fine enough to resolve a narrow
// low bell, and valid across the whole band to 20 kHz.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"

#include <atomic>
#include <chrono>
#include <complex>
#include <thread>
#include <memory>
#include <vector>
#include "waits.h"

using P = PlugNspectrPostProcessor;

namespace
{
using pnst::Biquad;

// White noise through `eq` into the mono EQ engine at the given FFT size.
P::MeasResult measure (Biquad eq, int fftSize, int seconds = 40)
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, pnst::kBlk);
    proc->setTestPreActive (true);
    proc->setEqFftSize (fftSize);
    proc->resetMeasurement();

    juce::Random rng (7);
    std::vector<float> pre ((size_t) pnst::kBlk), post ((size_t) pnst::kBlk);
    for (int b = 0; b < seconds * 10; ++b)
    {
        for (int i = 0; i < pnst::kBlk; ++i)
        {
            pre[(size_t) i]  = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);
            post[(size_t) i] = eq.process (pre[(size_t) i]);
        }
        proc->injectMeasurementBlock (pre.data(), post.data(), pnst::kBlk);
    }
    P::MeasResult r;
    proc->getMeasurement (r);
    return r;
}

// Worst |measured - analytic| over [lo, hi] Hz.
double worstErrDb (const P::MeasResult& r, const Biquad& eq, double lo, double hi)
{
    double worst = 0.0;
    for (int k = pnst::binAt (lo, r.fftSize); k <= pnst::binAt (hi, r.fftSize); ++k)
        worst = std::max (worst, std::abs (r.magDb[(size_t) k]
                                           - eq.magDb ((double) k * pnst::kSR / r.fftSize, pnst::kSR)));
    return worst;
}

// Highest measured level over [lo, hi] Hz.
double maxDb (const P::MeasResult& r, double lo, double hi)
{
    double m = -300.0;
    for (int k = pnst::binAt (lo, r.fftSize); k <= pnst::binAt (hi, r.fftSize); ++k)
        m = std::max (m, (double) r.magDb[(size_t) k]);
    return m;
}
} // namespace

TEST_CASE ("EQ resolution: default FFT is 16k, sizes are selectable and clamped")
{
    P proc;
    proc.prepareToPlay (pnst::kSR, pnst::kBlk);
    CHECK (proc.getEqFftSize() == 16384);

    P::MeasResult r;
    proc.getMeasurement (r);
    CHECK (r.fftSize == 16384);
    CHECK (r.magDb.size() == 16384 / 2 + 1);

    proc.setEqFftSize (65536);
    proc.getMeasurement (r);
    CHECK (r.fftSize == 65536);
    CHECK (r.magDb.size() == 65536 / 2 + 1);

    proc.setEqFftSize (20000);   // rounds up to a power of two
    CHECK (proc.getEqFftSize() == 32768);
    proc.setEqFftSize (1 << 20); // clamps to the largest offered
    CHECK (proc.getEqFftSize() == P::kEqFftMax);

    P::StereoMeasResult s;
    proc.getStereoMeasurement (s, false);
    CHECK (s.fftSize == P::kEqFftMax);
    CHECK (s.magDb[0].size() == (size_t) P::kEqFftMax / 2 + 1);
}

TEST_CASE ("EQ resolution: a narrow 40 Hz bell is resolved at 16k, smeared at the old 4k")
{
    const auto bell = Biquad::peak (pnst::kSR, 40.0, 4.0, 6.0);

    const auto r16 = measure (bell, 16384);
    const auto r4  = measure (bell, 4096);
    const double peak16 = maxDb (r16, 20.0, 200.0);
    const double peak4  = maxDb (r4,  20.0, 200.0);
    const double err16  = worstErrDb (r16, bell, 20.0, 200.0);
    const double err4   = worstErrDb (r4,  bell, 20.0, 200.0);
    INFO ("peak (true +6 dB): 16k " << peak16 << " dB, 4k " << peak4 << " dB; worst err 20-200 Hz: 16k "
          << err16 << " dB, 4k " << err4 << " dB");
    CHECK (peak16 > 5.0);         // within 1 dB of the true +6 dB peak
    CHECK (err16 < 0.75);
    CHECK (peak4 < 4.0);          // the old 4k frame lost a third of the boost

    const auto r64 = measure (bell, 65536, 80);
    const double err64 = worstErrDb (r64, bell, 20.0, 200.0);
    INFO ("64k: peak " << maxDb (r64, 20.0, 200.0) << " dB, worst err 20-200 Hz " << err64 << " dB");
    CHECK (maxDb (r64, 20.0, 200.0) > 5.8);
    CHECK (err64 < 0.15);
}

TEST_CASE ("EQ resolution: a 16 kHz air shelf reads correctly up to 20 kHz")
{
    const auto shelf = Biquad::highShelf (pnst::kSR, 16000.0, 6.0);
    const auto r = measure (shelf, 16384);

    const int k20 = pnst::binAt (20000.0, r.fftSize);
    const double err = worstErrDb (r, shelf, 1000.0, 20000.0);
    float cohMin = 1.0f;
    for (int k = pnst::binAt (1000.0, r.fftSize); k <= k20; ++k)
        cohMin = std::min (cohMin, r.coh[(size_t) k]);
    INFO ("shelf @16k " << r.magDb[(size_t) pnst::binAt (16000.0, r.fftSize)] << " dB (want "
          << shelf.magDb (16000.0, pnst::kSR) << "), @20k " << r.magDb[(size_t) k20] << " dB (want "
          << shelf.magDb (20000.0, pnst::kSR) << "), worst err " << err << " dB, min coh " << cohMin);
    CHECK (err < 0.1);
    CHECK (cohMin > 0.99f);
}

TEST_CASE ("EQ resolution: the live path does its FFTs off the audio thread")
{
    // processBlock (here injectProgramBlock) only gathers samples and hands
    // finished frames to the EQ worker. The result matches the inline seam,
    // and no audio callback pays for a 64k frame's FFTs.
    constexpr int blk = 128;
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, blk);
    proc->setTestPreActive (true);
    proc->setEqFftSize (65536);
    proc->setLinearMeasuring (true);
    proc->setStereoMeasuring (true);
    proc->resetMeasurement();
    proc->resetStereoMeasurement();

    juce::AudioBuffer<float> pre (2, blk), post (2, blk);
    juce::Random rng (11);
    double worstMs = 0.0;
    const int blocks = 6 * 65536 / blk;
    for (int b = 0; b < blocks; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < blk; ++i)
            {
                const float x = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);
                pre.setSample (ch, i, x);
                post.setSample (ch, i, 0.5f * x);
            }
        const auto t0 = juce::Time::getHighResolutionTicks();
        proc->injectProgramBlock (pre, post);
        const auto t1 = juce::Time::getHighResolutionTicks();
        worstMs = std::max (worstMs, 1000.0 * juce::Time::highResolutionTicksToSeconds (t1 - t0));
        // Give the worker time for each frame, as real time would (a 64k
        // frame lands every 0.68 s), so none is dropped here.
        if ((b + 1) % (32768 / blk) == 0) REQUIRE (proc->waitForEqWorkerForTest (pnst::kWorkerWaitMs));
    }
    REQUIRE (proc->waitForEqWorkerForTest (pnst::kWorkerWaitMs));

    P::MeasResult m;
    proc->getMeasurement (m);
    REQUIRE (m.frames > 0);
    const int k = pnst::binAt (1000.0, m.fftSize);
    CHECK (std::abs (m.magDb[(size_t) k] - (-6.02f)) < 0.2f);

    P::StereoMeasResult s;
    proc->getStereoMeasurement (s, false);
    REQUIRE (s.frames > 0);
    CHECK (std::abs (s.magDb[0][(size_t) k] - (-6.02f)) < 0.3f);

    // Every frame was processed on the worker, none on the calling (audio)
    // thread. Timing is only reported: wall-clock limits fail on a loaded
    // machine. A 128-sample callback at 48 kHz has 2.67 ms; inline FFTs took
    // 9 ms (16.6 ms on this path) at 64k on the development machine, the
    // worker version about 0.5 ms.
    CHECK (proc->eqFramesOnWorkerForTest() > 0);
    CHECK (proc->eqFramesElsewhereForTest() == 0);
    MESSAGE ("worst callback " << worstMs << " ms");
}

namespace
{
// `frames` frames of 16k noise at a 6 dB cut through the live path, mono and
// two-channel, in 128-sample callbacks.
void feedLive (P& proc, int frames)
{
    constexpr int blk = 128;
    juce::AudioBuffer<float> pre (2, blk), post (2, blk);
    juce::Random rng (5);
    for (int b = 0; b < frames * 16384 / blk; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < blk; ++i)
            {
                const float x = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);
                pre.setSample (ch, i, x);
                post.setSample (ch, i, 0.5f * x);
            }
        proc.injectProgramBlock (pre, post);
    }
}

std::unique_ptr<P> liveEq()
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, 128);
    proc->setTestPreActive (true);
    proc->setEqFftSize (16384);
    proc->setLinearMeasuring (true);
    proc->setStereoMeasuring (true);
    return proc;
}
} // namespace

TEST_CASE ("Wake semaphore (#156): a post never blocks, is kept for the next wait, and wakes a waiter")
{
    pns::WakeSemaphore w;
    CHECK_FALSE (w.wait (0));
    w.post();
    CHECK (w.wait (0));          // kept for the wait that came after it
    for (int i = 0; i < 100000; ++i) w.post();   // nobody waiting: each returns
    CHECK (w.wait (0));

    pns::WakeSemaphore v;
    std::atomic<bool> inWait { false }, woke { false };
    std::thread waiter ([&] { inWait = true; woke = v.wait (60000); });
    pnst::waitUntil ([&] { return inWait.load(); });
    v.post();
    waiter.join();               // a post that didn't wake it would hold this for a minute
    CHECK (woke.load());
    CHECK (v.posts() == 1);
}

TEST_CASE ("EQ worker (#156): the audio thread wakes it by a post for each frame it hands over")
{
    auto proc = liveEq();
    for (int f = 0; f < 4; ++f)
    {
        feedLive (*proc, 1);
        REQUIRE (proc->waitForEqWorkerForTest (pnst::kWorkerWaitMs));
    }
    CHECK (proc->eqFramesOnWorkerForTest() >= 4);
    CHECK (proc->eqFramesElsewhereForTest() == 0);
    CHECK (proc->eqWakePostsForTest() >= proc->eqFramesOnWorkerForTest());
    P::MeasResult m;
    proc->getMeasurement (m);
    REQUIRE (m.frames > 0);
    CHECK (std::abs (m.magDb[(size_t) pnst::binAt (1000.0, m.fftSize)] - (-6.02f)) < 0.5f);
}

TEST_CASE ("EQ worker (#156): held at work, it holds up no callback, and takes the waiting frame when let go")
{
    std::atomic<bool> hold { true };
    std::atomic<int>  held { 0 };
    auto proc = std::make_unique<P>();
    // Let it go however the case ends: the worker is stopped by waiting for
    // it, so a failed REQUIRE below must not leave it held. Declared after
    // proc, so it runs first.
    const juce::ErasedScopeGuard letGo ([&] { hold = false; });
    proc->setEqWorkerHookForTest ([&]
    {
        ++held;
        while (hold.load()) std::this_thread::sleep_for (std::chrono::milliseconds (1));
    });
    proc->prepareToPlay (pnst::kSR, 128);
    proc->setTestPreActive (true);
    proc->setEqFftSize (16384);
    proc->setLinearMeasuring (true);
    proc->setStereoMeasuring (false);

    // Four frames' worth of callbacks: the first frame wakes the worker,
    // which stays held. Every callback returns; that frame waits in its
    // slot, and the three after it are dropped without a post.
    feedLive (*proc, 4);
    pnst::waitUntil ([&] { return held.load() > 0; });
    REQUIRE (held.load() > 0);
    CHECK (proc->eqFramesOnWorkerForTest() == 0);
    CHECK (proc->eqWakePostsForTest() == 1);
    CHECK_FALSE (proc->waitForEqWorkerForTest (20));

    hold = false;
    REQUIRE (proc->waitForEqWorkerForTest (pnst::kWorkerWaitMs));
    CHECK (proc->eqFramesOnWorkerForTest() == 1);
}

// Stopping the EQ worker waits for the frame in hand, however long it takes.
// A stop on a timeout kills the thread (TerminateThread), which can leave the
// loader lock or the heap locked and the host hung as the project closes or
// Scope is removed (#183, #160). The hook holds the worker longer than the old
// 2 s timeout, as a busy machine can.
TEST_CASE ("EQ worker (#183): closing waits for the frame in hand, however long it takes, and never kills the worker")
{
    static constexpr int kOutlastMs = 2500;
    std::atomic<int> state { 0 };   // 0 not yet, 1 held, 2 let go
    auto proc = std::make_unique<P>();
    proc->setEqWorkerHookForTest ([&state]
    {
        int idle = 0;
        if (state.compare_exchange_strong (idle, 1)) { juce::Thread::sleep (kOutlastMs); state = 2; }
    });
    proc->prepareToPlay (pnst::kSR, 128);   // it looks every 200 ms, so the hook runs without a frame
    const auto end = juce::Time::getMillisecondCounterHiRes() + pnst::kWorkerWaitMs;
    while (state.load() == 0 && juce::Time::getMillisecondCounterHiRes() < end) juce::Thread::sleep (1);
    REQUIRE (state.load() >= 1);
    proc.reset();                  // the host removes Scope
    CHECK (state.load() == 2);     // waited for, not killed
}
