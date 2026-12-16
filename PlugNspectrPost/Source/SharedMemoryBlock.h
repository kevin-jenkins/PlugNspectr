/*
  ==============================================================================
    SharedMemoryBlock.h
    PlugNspectr cross-platform inter-plugin IPC.

    One named shared segment ("PlugNspectrIPC") carries both directions:
      • audio payload   Pre  -> Post  (seqlock-guarded, single writer/reader)
      • command slot    Post -> Pre   (seqlock-guarded, single writer/reader)
      • two heartbeats  (atomic ms timestamps) for liveness detection

    All synchronisation is lock-free std::atomics living *inside* the mapped
    region — the only platform-specific code is map/unmap (SharedRegion), so the
    Transport logic is byte-for-byte identical on Windows and macOS.

    This header is duplicated verbatim in PlugNspectrPre/ and PlugNspectrPost/ and
    kept identical by the ABI unit test — both plugins must agree on the layout.
  ==============================================================================
*/

#pragma once
// A classic guard as well: Biltroy Scope compiles Pre and Post into one
// binary, and one translation unit includes both (identical) copies.
#ifndef PNS_SHARED_MEMORY_BLOCK_H
#define PNS_SHARED_MEMORY_BLOCK_H

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <JuceHeader.h>

#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
 #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <sys/mman.h>
 #include <sys/stat.h>
 #include <fcntl.h>
 #include <unistd.h>
#endif

namespace pns
{

inline constexpr int      kMaxChannels  = 2;
// Largest host block carried whole. Hosts with big buffers (8192 in Reaper or
// FL, offline renders) used to lose everything past 4096; Post analyses the
// block in pieces, so only the payload needs room for it.
inline constexpr int      kMaxSamples   = 32768;
inline constexpr uint32_t kMagic        = 0x504E5337u;   // 'PNS7' — bump if layout changes
// (and with it the digit in Biltroy Scope's PNS_SEGMENT_NAME, "BiltroyScopeIPC7":
// Scope keeps the name on macOS, so a new layout needs a new name)
// Bare; the wrapper adds the platform prefix. Biltroy Scope builds with its
// own name, so a Scope pair and a legacy PlugNspectr pair never share one.
#ifdef PNS_SEGMENT_NAME
inline constexpr char     kSegmentName[] = PNS_SEGMENT_NAME;
#else
inline constexpr char     kSegmentName[] = "PlugNspectrIPC";
#endif

// The EQ Curve's noise level, peak dBFS. The default is today's fixed level
// (peak 0.25); Pre keeps any other to the range, and plays the default for
// one that isn't a number.
inline constexpr double kNoiseLevelMinDb     = -48.0;
inline constexpr double kNoiseLevelMaxDb     =   0.0;
inline constexpr double kNoiseLevelDefaultDb = -12.041199826559248;   // 20·log10 (0.25)
// AudioPayload::noiseLevelDb while Pre plays no noise (outside the range).
inline constexpr double kNoNoiseDb           = 1.0;
static_assert (kNoNoiseDb > kNoiseLevelMaxDb, "kNoNoiseDb must be no level Pre can play");

inline double clampNoiseLevelDb (double db)
{
    return std::isfinite (db) ? juce::jlimit (kNoiseLevelMinDb, kNoiseLevelMaxDb, db) : kNoiseLevelDefaultDb;
}

// The Attack/Release step as Pre plays the command's: levels kept to
// -100..0 dBFS, the first two lengths to 0.05..10 s and the third to 0 (two
// levels) or 0.05..10 s, the tone to 100 Hz..10 kHz and below Nyquist;
// anything not a number takes its default. Pre plays it; Post times the
// steps with it.
struct StepShape
{
    double levelDb[3] { -10.0, -40.0, -40.0 };
    double seconds[3] { 0.5, 0.5, 0.0 };
    double toneHz = 1000.0;

    int segments() const { return seconds[2] > 0.0 ? 3 : 2; }
    bool operator== (const StepShape& o) const
    {
        for (int i = 0; i < 3; ++i)
            if (levelDb[i] != o.levelDb[i] || seconds[i] != o.seconds[i]) return false;
        return toneHz == o.toneHz;
    }
    bool operator!= (const StepShape& o) const { return ! (*this == o); }

    static StepShape of (const double (&levelDb)[3], const double (&seconds)[3], double toneHz, double sampleRate)
    {
        const StepShape d;
        StepShape s;
        for (int i = 0; i < 3; ++i)
        {
            s.levelDb[i] = std::isfinite (levelDb[i]) ? juce::jlimit (-100.0, 0.0, levelDb[i]) : d.levelDb[i];
            const double t = seconds[i];
            if (i == 2 && ! (std::isfinite (t) && t > 0.0)) s.seconds[i] = 0.0;
            else s.seconds[i] = std::isfinite (t) ? juce::jlimit (0.05, 10.0, t) : d.seconds[i];
        }
        const double maxTone = juce::jmin (10000.0, 0.45 * sampleRate);
        s.toneHz = std::isfinite (toneHz) ? juce::jlimit (juce::jmin (100.0, maxTone), maxTone, toneHz) : d.toneHz;
        return s;
    }
};

// Command slot — written by Post (UI), read by Pre. Level-based: Pre reacts to
// the current snapshot every block (no edge/requestId needed for continuous stimuli).
struct PNS_CmdBlock
{
    uint32_t testToneActive    = 0;       // non-zero -> Pre generates a sine test tone
    double   testToneFrequency = 1000.0;  // Hz
    uint32_t measureActive     = 0;       // non-zero -> white-noise measurement stimulus
    uint32_t dynMeasureMode    = 0;       // StimMode: off / level ramp / level step / THD sweep / sweep
    double   testToneLevelDb   = -6.0;    // dBFS
    // Where every stimulus goes (Stim*): both channels in phase, one channel,
    // anti-phase (all side, no mid), or independent noise per channel (the
    // two-curve EQ measurement; the other generators send it in phase).
    uint32_t stimRouting       = 0;
    // The exponential sine sweep's length (StimSweep): an index into
    // pns::sweep::kLengths (PnsSweepPlan.h). Its level is testToneLevelDb.
    uint32_t sweepLength       = 0;
    // The noise stimulus's level (measureActive), peak dBFS: see
    // clampNoiseLevelDb.
    double   noiseLevelDb      = kNoiseLevelDefaultDb;
    // The Compression ramp (StimLevelRamp): a tone from rampStartDb up to
    // rampEndDb (peak dBFS, -100..0) over rampSeconds, then back to the
    // start: at once, or ramping down as long when rampBack is non-zero. Pre
    // keeps each to what it can play; the defaults are the ramp it has
    // always played.
    double   rampStartDb       = -60.0;
    double   rampEndDb         = 0.0;
    double   rampToneHz        = 1000.0;
    double   rampSeconds       = 6.0;
    uint32_t rampBack          = 0;
    // The Attack/Release step (StimLevelStep): a tone at stepLevelDb[0]
    // (peak dBFS) for stepSeconds[0], then [1] for [1], then [2] for [2]
    // (0 s: two levels), over and over. Pre keeps each to what it can play
    // (StepShape); the defaults are the step it has always played.
    double   stepLevelDb[3]    = { -10.0, -40.0, -40.0 };
    double   stepSeconds[3]    = { 0.5, 0.5, 0.0 };
    double   stepToneHz        = 1000.0;
    // Post's count of the stimulus settings it has asked for (the ramp's
    // and the step's):
    // Pre echoes it with every block, so Post can tell blocks played with
    // the settings it asked for from older ones.
    uint32_t stimulusId        = 0;
};

// What dynMeasureMode asks Pre to play, and what Pre reports it is playing
// (AudioPayload::dynModeActive).
enum StimMode : uint32_t
{
    StimOff       = 0,
    StimLevelRamp = 1,   // 1 kHz, -60 -> 0 dBFS over 6 s (Transfer)
    StimLevelStep = 2,   // 1 kHz, -10 / -40 dBFS steps (Envelope)
    StimThdSweep  = 3,   // reserved: 1.3.0's stepped sine (Distortion); Pre plays nothing for it
    StimSweep     = 4    // exponential sine sweep (PnsSweepPlan.h), back to back
};

enum StimRouting : uint32_t
{
    StimInPhase = 0,   // L = R = x        (mid only; also what a mono bus gets)
    StimLeft    = 1,   // L = x, R = 0
    StimRight   = 2,   // L = 0, R = x
    StimSide    = 3,   // L = x, R = -x    (side only)
    StimStereo  = 4    // noise: L, R independent; other stimuli in phase
};

// Audio payload — written by Pre, read by Post.
struct AudioPayload
{
    int32_t  numChannels   = 0;
    int32_t  numSamples    = 0;
    double   sampleRate    = 0.0;
    uint32_t dynEnvPos     = 0;           // cycle position (level step, sweep) / THD fundamental Hz
    uint32_t dynModeActive = 0;           // Pre's active stimulus mode (gates Post engines)
    uint32_t sweepLength   = 0;           // with StimSweep: the length Pre is playing
    double   noiseLevelDb  = kNoNoiseDb;  // the noise level Pre is playing (kNoNoiseDb: none)
    uint32_t stimulusId    = 0;           // the command's stimulusId Pre played this block with
    // With StimLevelRamp or StimLevelStep: the cycle's length (samples),
    // and the ramp's rising part's; dynEnvPos is where the block starts in
    // the cycle. 0 otherwise.
    uint32_t cycleLength   = 0;
    uint32_t riseLength    = 0;
    float    preData[kMaxChannels][kMaxSamples] = {};
};

// MSVC warns (C4324) that alignas pads the struct's tail; that padding is
// intended and identical in both plugins.
#if defined (_MSC_VER)
 #pragma warning (push)
 #pragma warning (disable: 4324)
#endif
// The full mapped segment. Atomics are 4-byte, lock-free, and live in the shared
// region; payloads are plain POD copied under the seqlocks.
struct alignas (64) SharedHeader
{
    std::atomic<uint32_t> magic;          // 0 until the creator stamps it last
    std::atomic<uint32_t> preHeartbeat;   // ms (Pre writes each block)
    std::atomic<uint32_t> postHeartbeat;  // ms (Post writes each block)
    std::atomic<uint32_t> audioSeq;       // seqlock counter for `audio`
    std::atomic<uint32_t> cmdSeq;         // seqlock counter for `cmd`
    std::atomic<uint32_t> preOwner;       // instance id of the Pre that may write (0 = none)
    std::atomic<uint32_t> preConflict;    // ms a second Pre was last turned away
    AudioPayload          audio;
    PNS_CmdBlock          cmd;
};

#if defined (_MSC_VER)
 #pragma warning (pop)
#endif

static_assert (std::atomic<uint32_t>::is_always_lock_free, "atomics must be lock-free in shared memory");
static_assert (std::is_trivially_copyable<AudioPayload>::value, "AudioPayload must be POD");
static_assert (std::is_trivially_copyable<PNS_CmdBlock>::value, "PNS_CmdBlock must be POD");
static_assert (std::is_standard_layout<SharedHeader>::value,    "SharedHeader must be standard-layout");

//==============================================================================
// SharedRegion — the ONLY platform-specific code: create-or-open + map/unmap.
class SharedRegion
{
public:
    SharedRegion() = default;
    ~SharedRegion() { close(); }
    SharedRegion (const SharedRegion&) = delete;
    SharedRegion& operator= (const SharedRegion&) = delete;

    // Create the named segment, or open it if another process already did.
    bool open (size_t bytes, const char* segmentName = kSegmentName)
    {
        if (m_ptr != nullptr) return true;
        m_bytes = bytes;

       #if JUCE_WINDOWS
        const juce::String name = "Local\\" + juce::String (segmentName);
        HANDLE h = CreateFileMappingA (INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                       0, (DWORD) bytes, name.toRawUTF8());
        if (h == nullptr) return false;
        m_created = (GetLastError() != ERROR_ALREADY_EXISTS);
        void* p = MapViewOfFile (h, FILE_MAP_ALL_ACCESS, 0, 0, bytes);
        if (p == nullptr) { CloseHandle (h); return false; }
        m_handle = h;
        m_ptr = p;
        return true;
       #else
        m_name = "/" + juce::String (segmentName);
        const char* cname = m_name.toRawUTF8();
        int fd = ::shm_open (cname, O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd >= 0)
        {
            m_created = true;
            if (::ftruncate (fd, (off_t) bytes) != 0)
            { ::close (fd); ::shm_unlink (cname); return false; }
        }
        else
        {
            fd = ::shm_open (cname, O_RDWR, 0600);
            if (fd < 0) return false;
            m_created = false;
        }
        void* p = ::mmap (nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p == MAP_FAILED)
        { ::close (fd); if (m_created) ::shm_unlink (cname); return false; }
        m_fd = fd;
        m_ptr = p;
        return true;
       #endif
    }

    void close()
    {
        if (m_ptr == nullptr) return;
       #if JUCE_WINDOWS
        UnmapViewOfFile (m_ptr);
        if (m_handle != nullptr) CloseHandle (m_handle);
        m_handle = nullptr;
       #else
        ::munmap (m_ptr, m_bytes);
        if (m_fd >= 0) ::close (m_fd);
       #ifndef PNS_SHM_KEEP_NAME
        if (m_created) ::shm_unlink (m_name.toRawUTF8());   // only the creator unlinks
       #endif
        // Biltroy Scope keeps the name: each Scope opens it twice over (its
        // Pre and its Post side) and instances come and go in any order, so
        // the creator going away would leave the others on an unlinked
        // segment a new instance can't find. Contents are only ever a
        // handful of KB and hold nothing that outlives its heartbeat.
        m_fd = -1;
       #endif
        m_ptr = nullptr;
        m_bytes = 0;
        m_created = false;
    }

    void* data()    const { return m_ptr; }
    bool  created() const { return m_created; }

private:
    void*  m_ptr     = nullptr;
    size_t m_bytes   = 0;
    bool   m_created = false;
   #if JUCE_WINDOWS
    HANDLE m_handle  = nullptr;
   #else
    int          m_fd = -1;
    juce::String m_name;
   #endif
};

//==============================================================================
// Transport — platform-neutral seqlock IPC over a SharedRegion.
class Transport
{
public:
    // Call once off the audio thread (prepareToPlay). Safe in either plugin, any
    // load order: first caller creates + stamps magic last; the other spins on it.
    bool open()
    {
        if (m_ok) return true;
        if (! m_region.open (sizeof (SharedHeader))) return false;
        m_hdr = reinterpret_cast<SharedHeader*> (m_region.data());
        auto* h = hdr();
        if (m_region.created())
        {
            std::memset (h, 0, sizeof (SharedHeader));
            h->magic.store (kMagic, std::memory_order_release);     // publish last
        }
        else
        {
            for (int i = 0; i < 200 && h->magic.load (std::memory_order_acquire) != kMagic; ++i)
                juce::Thread::sleep (1);                             // bounded, off audio thread
        }
        m_ok = (h->magic.load (std::memory_order_acquire) == kMagic);
        return m_ok;
    }

    void close() { m_region.close(); m_hdr = nullptr; m_ok = false; }
    bool isOpen() const { return m_ok; }

    // Test hook — drive the seqlocks over caller-owned memory (no OS mapping),
    // so the concurrency unit test never touches the real named segment.
    void openForTest (SharedHeader* h)
    {
        m_hdr = h;
        std::memset (h, 0, sizeof (SharedHeader));
        h->magic.store (kMagic, std::memory_order_release);
        m_ok = true;
    }

    // ---- audio payload: Pre writes, Post reads ----
    void writeBlock (const float* const* chans, int numCh, int numSmp,
                     double sr, uint32_t envPos, uint32_t mode, uint32_t sweepLength = 0,
                     double noiseLevelDb = kNoNoiseDb, uint32_t stimulusId = 0,
                     uint32_t cycleLength = 0, uint32_t riseLength = 0)
    {
        if (! m_ok) return;
        auto* h = hdr();
        const uint32_t s = h->audioSeq.load (std::memory_order_relaxed);
        h->audioSeq.store (s + 1, std::memory_order_relaxed);       // begin (odd)
        std::atomic_thread_fence (std::memory_order_release);
        auto& a = h->audio;
        a.numChannels   = juce::jmin (numCh, kMaxChannels);
        a.numSamples    = juce::jmin (numSmp, kMaxSamples);
        a.sampleRate    = sr;
        a.dynEnvPos     = envPos;
        a.dynModeActive = mode;
        a.sweepLength   = sweepLength;
        a.noiseLevelDb  = noiseLevelDb;
        a.stimulusId    = stimulusId;
        a.cycleLength   = cycleLength;
        a.riseLength    = riseLength;
        for (int ch = 0; ch < a.numChannels; ++ch)
            std::memcpy (a.preData[ch], chans[ch], (size_t) a.numSamples * sizeof (float));
        std::atomic_thread_fence (std::memory_order_release);
        h->audioSeq.store (s + 2, std::memory_order_relaxed);       // end (even)
    }

    // Copies the newest block. Only the samples in use are copied, not the
    // whole payload. `seqOut` receives the block's sequence number, so the
    // reader can tell a new block from one it has already seen.
    bool readBlock (AudioPayload& out, uint32_t* seqOut = nullptr)
    {
        if (! m_ok) return false;
        auto* h = hdr();
        for (int tries = 0; tries < 8; ++tries)
        {
            const uint32_t s1 = h->audioSeq.load (std::memory_order_acquire);
            if (s1 & 1u) continue;                                  // writer mid-update
            std::atomic_thread_fence (std::memory_order_acquire);
            const auto& a = h->audio;
            out.numChannels   = juce::jlimit (0, kMaxChannels, (int) a.numChannels);
            out.numSamples    = juce::jlimit (0, kMaxSamples,  (int) a.numSamples);
            out.sampleRate    = a.sampleRate;
            out.dynEnvPos     = a.dynEnvPos;
            out.dynModeActive = a.dynModeActive;
            out.sweepLength   = a.sweepLength;
            out.noiseLevelDb  = a.noiseLevelDb;
            out.stimulusId    = a.stimulusId;
            out.cycleLength   = a.cycleLength;
            out.riseLength    = a.riseLength;
            for (int ch = 0; ch < out.numChannels; ++ch)
                std::memcpy (out.preData[ch], a.preData[ch], (size_t) out.numSamples * sizeof (float));
            std::atomic_thread_fence (std::memory_order_acquire);
            if (h->audioSeq.load (std::memory_order_acquire) == s1)
            {
                if (seqOut != nullptr) *seqOut = s1;
                return true;
            }
        }
        return false;
    }

    // ---- command slot: Post writes, Pre reads ----
    void writeCommand (const PNS_CmdBlock& c)
    {
        if (! m_ok) return;
        auto* h = hdr();
        const uint32_t s = h->cmdSeq.load (std::memory_order_relaxed);
        h->cmdSeq.store (s + 1, std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_release);
        h->cmd = c;
        std::atomic_thread_fence (std::memory_order_release);
        h->cmdSeq.store (s + 2, std::memory_order_relaxed);
    }

    bool readCommand (PNS_CmdBlock& out)
    {
        if (! m_ok) return false;
        auto* h = hdr();
        for (int tries = 0; tries < 8; ++tries)
        {
            const uint32_t s1 = h->cmdSeq.load (std::memory_order_acquire);
            if (s1 & 1u) continue;
            std::atomic_thread_fence (std::memory_order_acquire);
            const PNS_CmdBlock tmp = h->cmd;
            std::atomic_thread_fence (std::memory_order_acquire);
            if (h->cmdSeq.load (std::memory_order_acquire) == s1) { out = tmp; return true; }
        }
        return false;
    }

    // ---- one Pre at a time ----
    // Only one Pre/Post pair is supported. The first live Pre owns the segment;
    // another Pre is turned away (and records the conflict for both editors to
    // report) until the owner stops for `timeoutMs` or releases it. Call before
    // writeBlock; the owner's heartbeat is what keeps the claim.
    bool claimPre (uint32_t id, uint32_t timeoutMs)
    {
        if (! m_ok) return false;
        auto* h = hdr();
        uint32_t owner = h->preOwner.load (std::memory_order_acquire);
        if (owner != id)
        {
            const bool free = (owner == 0u) || age (h->preHeartbeat) >= timeoutMs;
            if (! free || ! h->preOwner.compare_exchange_strong (owner, id, std::memory_order_acq_rel))
            {
                h->preConflict.store (juce::jmax (1u, juce::Time::getMillisecondCounter()),
                                      std::memory_order_relaxed);
                return false;
            }
            preHeartbeat();   // hold the claim from the moment it is taken
        }
        return true;
    }

    // Gives up the claim at once (instead of after the timeout), if `id` holds it.
    void releasePre (uint32_t id)
    {
        if (! m_ok) return;
        uint32_t expected = id;
        hdr()->preOwner.compare_exchange_strong (expected, 0u, std::memory_order_acq_rel);
    }

    // True if a second Pre was turned away within the last `windowMs`.
    bool isPreConflict (uint32_t windowMs) const
    {
        return m_ok && hdr()->preConflict.load (std::memory_order_relaxed) != 0u
                    && age (hdr()->preConflict) < windowMs;
    }

    // ---- heartbeats / liveness ----
    void preHeartbeat()  { if (m_ok) hdr()->preHeartbeat .store (juce::Time::getMillisecondCounter(), std::memory_order_relaxed); }
    void postHeartbeat() { if (m_ok) hdr()->postHeartbeat.store (juce::Time::getMillisecondCounter(), std::memory_order_relaxed); }

    bool isPreAlive  (uint32_t timeoutMs) const { return m_ok && age (hdr()->preHeartbeat)  < timeoutMs; }
    bool isPostAlive (uint32_t timeoutMs) const { return m_ok && age (hdr()->postHeartbeat) < timeoutMs; }

    // Exposed for the seqlock unit test.
    SharedHeader* header() const { return hdr(); }

private:
    SharedHeader* hdr() const { return m_hdr; }
    static uint32_t age (const std::atomic<uint32_t>& hb)
    { return juce::Time::getMillisecondCounter() - hb.load (std::memory_order_relaxed); }

    SharedRegion  m_region;
    SharedHeader* m_hdr = nullptr;
    bool m_ok = false;
};

} // namespace pns

#endif // PNS_SHARED_MEMORY_BLOCK_H
