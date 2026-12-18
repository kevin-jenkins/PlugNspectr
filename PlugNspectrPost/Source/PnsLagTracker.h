/*
  ==============================================================================
    PnsLagTracker.h  —  how far Post lags Pre: the latency of everything
    between the Pre and Post instances, which a host keeps even when they
    are bypassed. Measured from the audio (estimateLag every
    kLagEstimateIntervalMs) and held through an estimate's wander (LagHold),
    so every view that compares Pre with Post lines them up the same way.

    Not for the audio thread: update() runs on the message thread, from the
    editor's tick, with that tick's capture. The processor owns it, so the
    lag outlives the window; a new window calls reconfirm().

    While the Attack/Release step plays (setStepTone), the estimates come
    from its edges instead (stepLag, #169): a tone, stepped or not, is no
    music to find a delay from.

    The estimate itself (up to 70 ms at 192 kHz) runs on the tracker's own
    worker thread (#154): update() hands it a copy of the window and, on a
    later tick, applies its answer, unless the tracking started over
    (reconfirm(), a new sample rate) since it was handed over.
  ==============================================================================
*/

#pragma once

#include "PnsLag.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace pns
{
    class LagTracker
    {
    public:
        LagTracker() = default;
        ~LagTracker()
        {
            if (m_worker.joinable())
            {
                m_stop.store (true, std::memory_order_relaxed);   // an estimate under way ends early
                { std::lock_guard<std::mutex> g (m_jobLock); m_exit = true; }
                m_jobWake.notify_one();
                m_worker.join();
            }
        }
        LagTracker (const LagTracker&) = delete;
        LagTracker& operator= (const LagTracker&) = delete;

        // Drain one capture (n samples of Pre and Post, newest last, ending at
        // the capture's running position `endPos`) and, every ~0.5 s of
        // audio, re-estimate. Samples at or before the last position heard
        // are dropped: a new window reads the capture's newest audio again.
        // Keeps the last confident answer when the audio gives none (silence,
        // a steady tone). A new sample rate starts over.
        void update (const float* pre, const float* post, int n, double sampleRate, uint64_t endPos)
        {
            if (sampleRate <= 0.0) return;
            const int need = analysis::requiredLagSamples (sampleRate);
            if (sampleRate != m_sr) restart (sampleRate, need);   // first: an answer for the old rate is dropped
            takeEstimate();
            if (n <= 0) return;

            // Heard already (the capture restarted from 0 if endPos went back).
            const uint64_t start = endPos - (uint64_t) std::min<uint64_t> ((uint64_t) n, endPos);
            if (endPos >= m_heardTo && m_heardTo > start)
            {
                const int skip = (int) std::min<uint64_t> (m_heardTo - start, (uint64_t) n);
                pre += skip; post += skip; n -= skip;
            }
            m_heardTo = endPos;
            if (n <= 0) return;

            remember (pre, post, n, need);
            m_sinceEstimate += n;
            if (! m_locked) m_heardUnlocked += n;
            // Due, and the worker free: an estimate still running when the
            // next one falls due delays it, never queues a second.
            if (m_filled >= need && ! m_jobBusy
                && m_sinceEstimate >= (int) (sampleRate * analysis::kLagEstimateIntervalMs * 1.0e-3))
            {
                m_sinceEstimate = 0;
                handOver (need);
                if (m_waitForEstimateForTest)
                {
                    while (m_jobBusy && ! m_jobDone.load (std::memory_order_acquire))   // not busy: no thread to be had
                        std::this_thread::sleep_for (std::chrono::microseconds (200));
                    takeEstimate();
                }
            }
        }

        // Message thread: the Attack/Release step's tone while it plays, 0
        // while anything else does. The step starting or stopping drops what
        // was heard, and any estimate under way: a window of music and step
        // together fits neither way of finding the delay. The lag found
        // stays until a new estimate.
        void setStepTone (double toneHz)
        {
            const double hz = toneHz > 0.0 ? toneHz : 0.0;
            if (hz == m_stepToneHz) return;
            m_stepToneHz = hz;
            ++m_gen;
            m_write = m_filled = m_sinceEstimate = 0;
        }

        int  lagSamples() const { return m_lag; }
        // A lag a fresh estimate has confirmed: show what depends on it.
        bool locked()     const { return m_locked; }
        // The lag to line Pre up by: the locked one, or the one kept from
        // before while reconfirm() waits for a fresh estimate.
        bool aligning()   const { return m_locked || m_confirming; }

        // The window was closed, and the chain may have changed meanwhile
        // (a plugin swapped, a lookahead changed, Biltroy Scope moved). The
        // kept lag stays in force for alignment, but is not locked again
        // until an estimate from audio heard from now on agrees with it
        // exactly. One that differs starts the tracking over, as a new
        // tracker would. Called again before that estimate, it drops what
        // the last window heard too: that may be the old chain's audio.
        void reconfirm()
        {
            ++m_gen;   // an estimate under way heard the old window's audio, kept lag or not
            if (! m_locked && ! m_confirming) return;   // nothing kept to confirm
            m_locked = false;
            m_confirming = true;
            m_write = m_filled = m_sinceEstimate = 0;   // only audio from now on
            m_heardUnlocked = 0;
        }

        // True once a confident estimate exists, or after 4 s of audio without
        // one: steady material (a held tone, a drone) gives no answer, and for
        // it alignment doesn't matter.
        bool settled() const { return m_locked || m_heardUnlocked >= (int64_t) (4.0 * m_sr); }

        // Test seams. Run on the worker before each estimate (set before the
        // first one starts the worker). update() waits for the estimate it
        // hands over and applies it before returning, as when it ran inline.
        // How many estimates the worker has run, and whether one is out.
        void setEstimateHookForTest (std::function<void()> f)
        {
            assert (! m_worker.joinable());   // the worker reads it unguarded
            m_estimateHookForTest = std::move (f);
        }
        void setWaitForEstimateForTest (bool w)               { m_waitForEstimateForTest = w; }
        int  estimatesForTest() const                         { return m_estimates.load(); }
        bool estimateRunningForTest() const                   { return m_jobBusy; }

    private:
        void restart (double sampleRate, int need)
        {
            m_sr = sampleRate;
            ++m_gen;   // an estimate under way is for the old rate
            for (auto* v : { &m_ringPre, &m_ringPost }) v->assign ((size_t) need, 0.0f);
            m_write = m_filled = m_sinceEstimate = 0;
            m_locked = m_confirming = false;
            m_heardUnlocked = 0;
            m_hold = analysis::LagHold (sampleRate);
        }

        // Ring history; straightened into the job's window only when an estimate
        // is due (twice a second) instead of sliding ~84k samples every tick.
        void remember (const float* pre, const float* post, int n, int need)
        {
            const int k = std::min (n, need);
            for (int i = n - k; i < n; ++i)
            {
                m_ringPre [(size_t) m_write] = pre[i];
                m_ringPost[(size_t) m_write] = post[i];
                if (++m_write == need) m_write = 0;
            }
            m_filled = std::min (need, m_filled + n);
        }

        // Straightens the ring into the job's window, oldest sample first,
        // and wakes the worker. Message thread, with the worker idle.
        void handOver (int need)
        {
            for (auto* v : { &m_jobPre, &m_jobPost }) if ((int) v->size() != need) v->assign ((size_t) need, 0.0f);
            std::copy (m_ringPre.begin() + m_write,  m_ringPre.end(),  m_jobPre.begin());
            std::copy (m_ringPre.begin(),            m_ringPre.begin() + m_write,  m_jobPre.end()  - m_write);
            std::copy (m_ringPost.begin() + m_write, m_ringPost.end(), m_jobPost.begin());
            std::copy (m_ringPost.begin(),           m_ringPost.begin() + m_write, m_jobPost.end() - m_write);
            m_jobN = need;
            m_jobSr = m_sr;
            m_jobToneHz = m_stepToneHz;
            m_jobGen = m_gen;
            if (! m_worker.joinable())
            {
                try { m_worker = std::thread ([this] { run(); }); }
                catch (const std::system_error&) { return; }   // no thread to be had: try again when next due
            }
            m_jobBusy = true;
            { std::lock_guard<std::mutex> g (m_jobLock); m_jobGo = true; }
            m_jobWake.notify_one();
        }

        // The worker's answer, if it has one: applied unless the tracking
        // started over since it was handed over. Message thread.
        void takeEstimate()
        {
            if (! m_jobBusy || ! m_jobDone.load (std::memory_order_acquire)) return;
            const int lag = m_jobLag;
            const bool current = m_jobGen == m_gen;
            m_jobDone.store (false, std::memory_order_relaxed);
            m_jobBusy = false;
            if (current) apply (lag);
        }

        void apply (int lag)
        {
            if (lag < 0) return;
            if (m_confirming && lag != m_lag)
                m_hold = analysis::LagHold (m_sr);   // the chain changed: start over
            m_confirming = false;
            m_lag = m_hold.offer (lag);
            m_locked = true;
        }

        void run()
        {
            for (;;)
            {
                {
                    std::unique_lock<std::mutex> g (m_jobLock);
                    m_jobWake.wait (g, [this] { return m_jobGo || m_exit; });
                    if (m_exit) return;
                    m_jobGo = false;
                }
                if (m_estimateHookForTest) m_estimateHookForTest();
                m_jobLag = m_jobToneHz > 0.0
                         ? analysis::stepLag     (m_jobPre.data(), m_jobPost.data(), m_jobN, m_jobSr, m_jobToneHz, &m_stop)
                         : analysis::estimateLag (m_jobPre.data(), m_jobPost.data(), m_jobN, m_jobSr);
                ++m_estimates;
                m_jobDone.store (true, std::memory_order_release);
            }
        }

        std::vector<float> m_ringPre, m_ringPost;   // history ring
        // The estimate's job: the message thread writes it while m_jobBusy
        // is false and the worker hasn't been woken; the worker owns it from
        // the wake to m_jobDone, the message thread again after that.
        std::vector<float> m_jobPre, m_jobPost;
        int      m_jobN = 0, m_jobLag = -1;
        double   m_jobSr = 0.0, m_jobToneHz = 0.0;
        double   m_stepToneHz = 0.0;        // message thread
        uint32_t m_jobGen = 0, m_gen = 0;   // m_gen: bumped when tracking starts over
        bool     m_jobBusy = false;         // message thread: handed over, not yet taken
        std::atomic<bool> m_jobDone { false };
        std::thread m_worker;
        std::mutex  m_jobLock;              // the worker's wake-up only; never held for an estimate
        std::condition_variable m_jobWake;
        bool     m_jobGo = false, m_exit = false;
        std::atomic<bool> m_stop { false };   // the tracker is going: stop an estimate
        std::function<void()> m_estimateHookForTest;
        bool     m_waitForEstimateForTest = false;
        std::atomic<int> m_estimates { 0 };
        int     m_write = 0, m_filled = 0, m_sinceEstimate = 0, m_lag = 0;
        double  m_sr = 0.0;
        analysis::LagHold m_hold { 0.0 };   // rebuilt for the sample rate on the first update
        bool    m_locked = false;
        bool    m_confirming = false;   // reconfirm(): the kept lag awaits a fresh estimate
        int64_t m_heardUnlocked = 0;
        uint64_t m_heardTo = 0;         // capture position of the last sample taken
    };
}
