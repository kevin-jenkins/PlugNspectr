/*
  ==============================================================================
    PnsWakeSemaphore.h  —  wakes a worker from the audio thread without a
    lock (#156). post() never blocks and takes no user-space mutex: it is the
    platform's own semaphore signal (ReleaseSemaphore, dispatch_semaphore_signal,
    sem_post). juce::WaitableEvent::signal locks a std::mutex, which the waiter
    holds around its own wait, so the audio thread could wait on it.

    One worker waits; any number of threads post. Posts made while nobody
    waits are kept (on Windows, at most one), so the next wait returns at
    once; the worker then looks for work, so an extra wake costs one look.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#elif JUCE_MAC || JUCE_IOS
 #include <dispatch/dispatch.h>
#else
 #include <cerrno>
 #include <ctime>
 #include <semaphore.h>
#endif

namespace pns
{
    class WakeSemaphore
    {
    public:
        WakeSemaphore()
        {
           #if JUCE_WINDOWS
            m_sem = CreateSemaphoreW (nullptr, 0, 1, nullptr);   // at most one wake kept
           #elif JUCE_MAC || JUCE_IOS
            m_sem = dispatch_semaphore_create (0);
           #else
            m_ok = sem_init (&m_sem, 0, 0) == 0;
           #endif
            jassert (valid());
        }

        ~WakeSemaphore()
        {
           #if JUCE_WINDOWS
            if (m_sem != nullptr) CloseHandle (m_sem);
           #elif JUCE_MAC || JUCE_IOS
            if (m_sem != nullptr) dispatch_release (m_sem);
           #else
            if (m_ok) sem_destroy (&m_sem);
           #endif
        }

        WakeSemaphore (const WakeSemaphore&) = delete;
        WakeSemaphore& operator= (const WakeSemaphore&) = delete;

        // Any thread, the audio thread included: never blocks.
        void post() noexcept
        {
            ++m_posts;
            if (! valid()) return;
           #if JUCE_WINDOWS
            ReleaseSemaphore (m_sem, 1, nullptr);   // FALSE when a wake is already kept: fine
           #elif JUCE_MAC || JUCE_IOS
            dispatch_semaphore_signal (m_sem);
           #else
            sem_post (&m_sem);
           #endif
        }

        // The worker: true if posted, false after `timeoutMs`. With no
        // semaphore (the system out of them) it sleeps the timeout instead
        // of returning at once, so its caller never spins.
        bool wait (int timeoutMs) noexcept
        {
            if (! valid()) { juce::Thread::sleep (juce::jmax (1, timeoutMs)); return false; }
           #if JUCE_WINDOWS
            return WaitForSingleObject (m_sem, (DWORD) juce::jmax (0, timeoutMs)) == WAIT_OBJECT_0;
           #elif JUCE_MAC || JUCE_IOS
            return dispatch_semaphore_wait (m_sem, dispatch_time (DISPATCH_TIME_NOW,
                                                                  (int64_t) juce::jmax (0, timeoutMs) * (int64_t) NSEC_PER_MSEC)) == 0;
           #else
            timespec until {};
            clock_gettime (CLOCK_REALTIME, &until);
            const int64_t ns = (int64_t) until.tv_nsec + (int64_t) juce::jmax (0, timeoutMs) * 1000000;
            until.tv_sec += (time_t) (ns / 1000000000);
            until.tv_nsec = (long) (ns % 1000000000);
            int r;
            while ((r = sem_timedwait (&m_sem, &until)) != 0 && errno == EINTR) {}
            return r == 0;
           #endif
        }

        bool valid() const noexcept
        {
           #if JUCE_WINDOWS || JUCE_MAC || JUCE_IOS
            return m_sem != nullptr;
           #else
            return m_ok;
           #endif
        }

        // Every post so far, for tests.
        int posts() const noexcept { return m_posts.load(); }

    private:
       #if JUCE_WINDOWS
        HANDLE m_sem = nullptr;
       #elif JUCE_MAC || JUCE_IOS
        dispatch_semaphore_t m_sem = nullptr;
       #else
        sem_t m_sem;
        bool  m_ok = false;
       #endif
        std::atomic<int> m_posts { 0 };
    };
}
