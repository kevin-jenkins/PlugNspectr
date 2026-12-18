// Waits for the unit tests that don't depend on how fast the machine is.
// A test waits for a condition, never for a fixed time or a fixed number of
// tries: on a machine running other suites or builds, a low-priority thread or
// the message loop can go seconds without running. The deadline is only a
// guard against a hang.
#pragma once
#include <JuceHeader.h>
#include <atomic>
#include <memory>
#include "helpers.h"
#include "doctest.h"

namespace scopetest
{
// Calls step() until cond() holds, for up to `ms`. True if it held.
template <typename Cond, typename Step>
bool waitUntil (Cond&& cond, Step&& step, int ms = kWorkerWaitMs)
{
    const double deadline = juce::Time::getMillisecondCounterHiRes() + ms;
    while (! cond())
    {
        if (juce::Time::getMillisecondCounterHiRes() >= deadline) return cond();
        step();
    }
    return true;
}

// Sleeps a millisecond between looks.
template <typename Cond>
bool waitUntil (Cond&& cond, int ms = kWorkerWaitMs)
{
    return waitUntil (std::forward<Cond> (cond), [] { juce::Thread::sleep (1); }, ms);
}

#if JUCE_MODAL_LOOPS_PERMITTED   // the UI suite's: the engine suite runs no message loop
// Runs the message loop for at least `ms`, and on until every message posted
// before the call has been handled. runDispatchLoopUntil (ms) alone can hand
// back before it has run one message, if the thread is descheduled past `ms`.
inline void pumpMessages (int ms)
{
    auto* mm = juce::MessageManager::getInstance();
    auto reached = std::make_shared<std::atomic<bool>> (false);
    juce::MessageManager::callAsync ([reached] { reached->store (true); });   // after what's queued
    mm->runDispatchLoopUntil (ms);
    // A loop told to quit dispatches nothing: after the guard, say so, rather
    // than hand back as if it had run.
    if (! waitUntil ([&] { return reached->load(); }, [mm] { mm->runDispatchLoopUntil (5); }))
        FAIL_CHECK ("the message loop didn't run what was posted");
}
#endif
} // namespace scopetest
