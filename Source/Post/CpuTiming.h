/*
  ==============================================================================
    CpuTiming.h
    How long the plugin under test takes per block.

    Pre notes when its block ends and on which thread; Post notes when its
    block starts. When the host runs Pre, the plugin and Post back to back on
    one thread in the same callback, the time between the two is the
    plugin's, and its share of the block's real-time budget (block length
    over sample rate) is what the meter shows. judge() decides whether a
    block can be read that way; anything else is no measurement, never a
    guess.

    Plain values only: the clock and the thread come in as arguments, so the
    tests set them. RealClock is what the plugin uses.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include <cmath>
#include <cstdint>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
 #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <pthread.h>
 #include <unistd.h>
#endif

namespace scope::cpu
{

// A thread, told apart across processes: Pre and Post may be in two.
struct ThreadKey
{
    uint32_t process = 0;
    uint64_t thread  = 0;
    bool operator== (const ThreadKey& o) const noexcept { return process == o.process && thread == o.thread; }
    bool operator!= (const ThreadKey& o) const noexcept { return ! (*this == o); }
};

// A point in time on the high-resolution clock, and the thread it was read on.
struct Moment
{
    int64_t   ticks = 0;
    ThreadKey thread;
};

// Which host cycle a block was in, by two witnesses: the host's time for the
// cycle (the same for every plugin it processes in it, whatever their
// latency) and, while playing, the timeline position. 0: not given.
struct Cycle
{
    uint64_t hostTimeNs = 0;
    uint64_t position   = 0;   // timeline samples + 1 while playing
};

// The witnesses from what the host says about a block.
inline Cycle cycleFrom (bool playing, bool hasSamples, int64_t timeInSamples, bool hasHostTime, uint64_t hostTimeNs) noexcept
{
    Cycle c;
    if (hasHostTime) c.hostTimeNs = hostTimeNs;
    if (playing && hasSamples && timeInSamples >= 0) c.position = (uint64_t) timeInSamples + 1u;
    return c;
}

enum class CycleMatch { Same, Different, Unknown };

// Same only when the witnesses both sides have agree, and none disagrees.
// Different when every one they share disagrees. Unknown when they share
// none, or one agrees and the other doesn't (a host time that changes per
// call, a timeline shifted a block or more): never a guess either way.
// One exception: the host's time agrees and the later insert's timeline
// (`b`) is behind the earlier's (`a`) by less than `maxShift` samples. That
// is a host that hands a later insert the time of the audio it receives,
// behind by the latency between them (Cubase): Same. Only for a host
// known to do that (maxShift 0 otherwise), and never a later insert ahead
// (see ScopeRole.h).
inline CycleMatch matchCycles (const Cycle& a, const Cycle& b, uint64_t maxShift = 0) noexcept
{
    const bool byTime = a.hostTimeNs != 0 && b.hostTimeNs != 0;
    const bool byPos  = a.position   != 0 && b.position   != 0;
    if (! byTime && ! byPos) return CycleMatch::Unknown;
    const bool timeAgrees = ! byTime || a.hostTimeNs == b.hostTimeNs;
    const bool posAgrees  = ! byPos  || a.position   == b.position;
    if (timeAgrees && posAgrees) return CycleMatch::Same;
    if (! timeAgrees && ! posAgrees) return CycleMatch::Different;
    if (! (byTime && byPos)) return CycleMatch::Different;
    return (timeAgrees && b.position < a.position && a.position - b.position < maxShift) ? CycleMatch::Same : CycleMatch::Unknown;
}

// Which track an instance is on, as a hash of the name the host gives it
// (0: none given). Two names that differ are two tracks; equal or unknown
// names prove nothing.
inline uint64_t trackKey (const juce::String& name) noexcept
{
    return name.isEmpty() ? 0 : (uint64_t) name.hashCode64() | 1u;
}

// Pre's latest block end, as Post reads it. `count` is how many blocks Pre
// has stamped (0: none yet).
struct PreEnd
{
    uint32_t count = 0;
    Moment   end;
    Cycle    cycle;
    uint64_t track = 0;
};

// Post's block start, with what it needs to turn the gap into a share.
struct PostStart
{
    Moment   start;
    Cycle    cycle;
    int      numSamples     = 0;
    double   sampleRate     = 0.0;
    double   ticksPerSecond = 0.0;
    uint64_t track          = 0;
    // Post's audio arrives after Pre's (AudioOrder.h): Post can't be
    // running before Pre in the cycle, so call order alone pairs them.
    bool     orderFromAudio = false;
};

enum class Verdict
{
    Nothing,         // no Pre block to judge: none stamped, none new since the last, or no block size
    First,           // the first Pre block Post has seen: can't tell how many ran before it
    Measured,        // back to back: `share` is the plugin's
    OtherProcess,    // Pre ended in another process: the host runs these plugins apart
    OtherThread,     // Pre ended on another thread: the host runs the chain in parallel
    OtherTrack,      // the host names Pre's and Post's tracks, and they differ
    NotBackToBack,   // same thread, but not one Pre, plugin, Post in one cycle
    Unconfirmed      // same thread, but the host's timing can't place the two in one cycle
};

struct Judgement
{
    Verdict verdict = Verdict::Nothing;
    double  share   = 0.0;   // of the block's budget (1 = all of it), when Measured
};

// A gap longer than this many budgets didn't come from one callback.
inline constexpr double kMaxShare = 4.0;

// A rate a share can be worked out from: a number, and above zero.
inline bool usableRate (double rate) noexcept { return std::isfinite (rate) && rate > 0.0; }

// One Post block. `lastCount`: Pre's count at Post's previous block (0: none).
// `shiftedTimelines`: the host shifts later inserts back (Cubase).
inline Judgement judge (const PreEnd& pre, uint32_t lastCount, const PostStart& post, bool shiftedTimelines = false)
{
    if (pre.count == 0 || pre.count == lastCount
        || post.numSamples <= 0 || ! usableRate (post.sampleRate) || ! usableRate (post.ticksPerSecond))
        return {};                                                      // nothing new to judge
    if (pre.end.thread.process != post.start.thread.process) return { Verdict::OtherProcess };
    if (pre.end.thread != post.start.thread) return { Verdict::OtherThread };
    if (pre.track != 0 && post.track != 0 && pre.track != post.track) return { Verdict::OtherTrack };
    if (lastCount == 0)                      return { Verdict::First };
    if (pre.count != lastCount + 1u)         return { Verdict::NotBackToBack };   // Pre ran twice
    // The witnesses only rule out a Post called before Pre, reading the last
    // cycle's end; Post's audio arriving later rules that out by itself.
    if (! post.orderFromAudio)
        switch (matchCycles (pre.cycle, post.cycle, shiftedTimelines ? (uint64_t) post.numSamples : 0u))
        {
            case CycleMatch::Different: return { Verdict::NotBackToBack };          // another host cycle
            case CycleMatch::Unknown:   return { Verdict::Unconfirmed };            // never a guess
            case CycleMatch::Same:      break;
        }
    const int64_t gap = post.start.ticks - pre.end.ticks;
    if (gap < 0) return { Verdict::NotBackToBack };
    const double budget = (double) post.numSamples / post.sampleRate;
    const double share  = ((double) gap / post.ticksPerSecond) / budget;
    if (share > kMaxShare) return { Verdict::NotBackToBack };
    return { Verdict::Measured, share };
}
//==============================================================================
// Where the time and the thread come from: the real clock in the plugin, a
// test's own in the processor tests.
struct Clock
{
    virtual ~Clock() = default;
    virtual Moment now() const = 0;
    virtual double ticksPerSecond() const = 0;
};

inline ThreadKey currentThread() noexcept
{
   #if JUCE_WINDOWS
    return { (uint32_t) ::GetCurrentProcessId(), (uint64_t) ::GetCurrentThreadId() };
   #elif JUCE_MAC
    uint64_t tid = 0;
    ::pthread_threadid_np (nullptr, &tid);
    return { (uint32_t) ::getpid(), tid };
   #else
    return { (uint32_t) ::getpid(), (uint64_t) (uintptr_t) ::pthread_self() };
   #endif
}

// The OS's high-resolution counter: one clock for every process on the
// machine, so Pre's and Post's readings compare.
struct RealClock final : Clock
{
    Moment now() const override { return { juce::Time::getHighResolutionTicks(), currentThread() }; }
    double ticksPerSecond() const override { return (double) juce::Time::getHighResolutionTicksPerSecond(); }
};

inline const Clock& realClock() { static const RealClock c; return c; }

} // namespace scope::cpu
