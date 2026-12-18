/*
  ==============================================================================
    PnsEqWorker.h  —  the thread the EQ Curve's FFTs run on.

    At 32k-64k one frame's FFTs take milliseconds, more than a small host
    buffer leaves, so the audio thread only gathers samples and hands each
    finished frame over (one slot per engine; a frame arriving while the
    slot is full is dropped), then posts the wake-up. A post never blocks
    (juce::WaitableEvent::signal locks a mutex). The worker holds
    workLock() while it processes; a resize takes it to resize between
    frames, and the test seams that do the FFTs in line take it too.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "Transport/PnsWakeSemaphore.h"

#include <atomic>
#include <functional>
#include <memory>

namespace pns
{
    class EqWorker
    {
    public:
        // runJobs: does whatever the audio thread has handed over. Called on
        // the worker, under workLock().
        explicit EqWorker (std::function<void()> runJobs) : m_runJobs (std::move (runJobs)) {}
        // The owner must stop() it first, while what runJobs touches is still
        // alive; this only covers an owner that never started it.
        ~EqWorker() { stop(); }

        // Off the audio thread: starts the worker, once.
        void start()
        {
            if (m_thread != nullptr) return;
            m_thread = std::make_unique<Thread> (*this);
            m_thread->startThread();
        }

        // Stops the worker, after the frame in hand.
        void stop()
        {
            if (m_thread == nullptr) return;
            m_thread->signalThreadShouldExit();
            m_wake.post();
            m_thread->stopThread (-1);   // never killed: that could leave the heap locked
        }

        // Audio thread: a job is ready. Never blocks.
        void wake() { m_wake.post(); }

        juce::CriticalSection&       workLock()       { return m_workLock; }
        const juce::CriticalSection& workLock() const { return m_workLock; }

        // Counts a frame processed, by where it ran.
        void countFrame()
        {
            if (m_thread != nullptr && juce::Thread::getCurrentThread() == m_thread.get())
                ++m_framesOnWorker;
            else
                ++m_framesElsewhere;
        }

        // Test seams: frames processed on the worker, and on any other thread
        // (the inject* seams; the live path must never add to this one); how
        // many times the worker has been woken; a hook run by the worker each
        // time it wakes, before it takes its jobs (set it before start()).
        int  framesOnWorkerForTest() const   { return m_framesOnWorker.load(); }
        int  framesElsewhereForTest() const  { return m_framesElsewhere.load(); }
        int  wakePostsForTest() const        { return m_wake.posts(); }
        void setHookForTest (std::function<void()> f)
        {
            jassert (m_thread == nullptr);   // the worker reads it unguarded
            m_hookForTest = std::move (f);
        }

    private:
        struct Thread : juce::Thread
        {
            explicit Thread (EqWorker& w) : juce::Thread ("PnsEqWorker"), m_w (w) {}
            void run() override
            {
                while (! threadShouldExit())
                {
                    m_w.m_wake.wait (200);   // a post, or a look now and then
                    if (threadShouldExit()) break;
                    if (m_w.m_hookForTest) m_w.m_hookForTest();
                    const juce::ScopedLock work (m_w.m_workLock);
                    m_w.m_runJobs();
                }
            }
            EqWorker& m_w;
        };

        std::function<void()>   m_runJobs;
        std::unique_ptr<Thread> m_thread;
        WakeSemaphore           m_wake;
        std::function<void()>   m_hookForTest;
        mutable juce::CriticalSection m_workLock;
        std::atomic<int>        m_framesOnWorker { 0 }, m_framesElsewhere { 0 };
    };
}
