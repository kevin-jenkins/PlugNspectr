/*
  ==============================================================================
    SharedMemoryBlock.h
    Biltroy Scope's cross-platform IPC between its Pre and Post roles.

    One named shared segment ("BiltroyScopeIPC" + layout version, e.g. "BiltroyScopeIPC9") carries both directions:
      • audio payload   Pre  -> Post  (seqlock-guarded, single writer/reader)
      • command slot    Post -> Pre   (seqlock-guarded, single writer/reader)
      • two heartbeats  (atomic ms timestamps) for liveness detection
      • Pre's block end (seqlock-guarded) for the plugin's processing time

    All synchronisation is lock-free std::atomics living *inside* the mapped
    region — the only platform-specific code is map/unmap (SharedRegion), so the
    Transport logic is byte-for-byte identical on Windows and macOS.

    Pre and Post both include this one copy; the ABI unit test pins the layout,
    which every Scope build of the same layout version must share.
  ==============================================================================
*/

#pragma once
// A classic guard as well: one translation unit (Scope's processor) reaches
// this header by two include spellings, and #pragma once goes by the path.
#ifndef SCOPE_SHARED_MEMORY_BLOCK_H
#define SCOPE_SHARED_MEMORY_BLOCK_H

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <thread>
#include <type_traits>
#include <utility>
#include <JuceHeader.h>
#include "Post/CpuTiming.h"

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

namespace scope
{

inline constexpr int      kMaxChannels  = 2;
// Largest host block carried whole. Hosts with big buffers (8192 in Reaper or
// FL, offline renders) used to lose everything past 4096; Post analyses the
// block in pieces, so only the payload needs room for it.
inline constexpr int      kMaxSamples   = 32768;
// The shared layout's version: bump it for any change to SharedHeader or to
// what it holds. kMagic and the segment name both derive from it, so they
// can't drift apart. On macOS a POSIX segment outlives the host, so a new
// layout under an old name would open the old build's leftover, reject its
// magic and not connect until a reboot: each version gets its own name.
#define SCOPE_LAYOUT_VERSION 9
inline constexpr uint32_t kLayoutVersion = SCOPE_LAYOUT_VERSION;
// 'PNS' then '0' + version: 'PNS7' for 7. Past 9 the last byte stops being a
// digit, which nothing relies on; it only has to differ per version.
static_assert (kLayoutVersion >= 1 && kLayoutVersion <= 0xffu - '0', "layout version out of range");
inline constexpr uint32_t kMagic        = (0x504E53u << 8) | ('0' + kLayoutVersion);
// Bare; the wrapper adds the platform prefix. The retired PlugNspectr 1.x
// plugins, which may still be installed, used "PlugNspectrIPC", so Scope never
// shares their segment.
#define SCOPE_STRINGIFY_(x) #x
#define SCOPE_STRINGIFY(x) SCOPE_STRINGIFY_(x)
#define SCOPE_SEGMENT_BASE "BiltroyScopeIPC"
inline constexpr char     kSegmentBase[] = SCOPE_SEGMENT_BASE;
inline constexpr char     kSegmentName[] = SCOPE_SEGMENT_BASE SCOPE_STRINGIFY (SCOPE_LAYOUT_VERSION);

// Another version's segment name; version 0 gives the bare base, with no
// version.
inline juce::String segmentNameFor (uint32_t layoutVersion)
{
    return layoutVersion == 0 ? juce::String (kSegmentBase)
                              : juce::String (kSegmentBase) + juce::String (layoutVersion);
}

// A Pre or Post whose heartbeat is older than this has stopped.
inline constexpr uint32_t kHeartbeatTimeoutMs = 500;

// The EQ Curve's noise level, peak dBFS. The default is today's fixed level
// (peak 0.25); Pre keeps any other to the range, and plays the default for
// one that isn't a number.
inline constexpr double kNoiseLevelMinDb     = -48.0;
inline constexpr double kNoiseLevelMaxDb     =   0.0;
inline constexpr double kNoiseLevelDefaultDb = -12.041199826559248;   // 20·log10 (0.25)
// AudioPayload::noiseLevelDb while Pre plays no noise (outside the range).
inline constexpr double kNoNoiseDb           = 1.0;
static_assert (kNoNoiseDb > kNoiseLevelMaxDb, "kNoNoiseDb must be no level Pre can play");

// The ramp's settle time (Pre's LevelRamp::kSettleSeconds): an Up only ramp
// holds at its start level this long before each rise. Post waits as long
// before it averages the ramp, whenever it starts or its stream breaks: the
// plugin may come to it from anything loud, and still be releasing.
inline constexpr double kRampSettleSeconds = 2.0;

inline double clampNoiseLevelDb (double db)
{
    return std::isfinite (db) ? juce::jlimit (kNoiseLevelMinDb, kNoiseLevelMaxDb, db) : kNoiseLevelDefaultDb;
}

// Command slot — written by Post (UI), read by Pre. Level-based: Pre reacts to
// the current snapshot every block (no edge/requestId needed for continuous stimuli).
struct CmdBlock
{
    uint32_t testToneActive    = 0;       // non-zero -> Pre generates a sine test tone
    // The layout has no padding: what would be holes are named, so a new
    // field always moves an offset or the size, which the ABI test pins.
    // Turning a reserved field into a real one moves nothing, but it is still
    // a layout change: an older peer leaves it 0. Bump kLayoutVersion.
    // What the test tone is (ToneShape): the sine, or a twin tone for
    // intermodulation (Imd.h), at testToneLevelDb peak.
    uint32_t toneShape         = 0;
    double   testToneFrequency = 1000.0;  // Hz
    uint32_t measureActive     = 0;       // non-zero -> white-noise measurement stimulus
    uint32_t dynMeasureMode    = 0;       // StimMode: off / level ramp / level step / THD sweep / sweep
    double   testToneLevelDb   = -6.0;    // dBFS
    // Where every stimulus goes (Stim*): both channels in phase, one channel,
    // anti-phase (all side, no mid), or independent noise per channel (the
    // two-curve EQ measurement; the other generators send it in phase).
    uint32_t stimRouting       = 0;
    // The exponential sine sweep's length (StimSweep): an index into
    // scope::sweep::kLengths (SweepPlan.h). Its level is testToneLevelDb.
    uint32_t sweepLength       = 0;
    // The noise stimulus's level (measureActive), peak dBFS: see
    // clampNoiseLevelDb.
    double   noiseLevelDb      = kNoiseLevelDefaultDb;
    // The Compression ramp (StimLevelRamp): a tone from rampStartDb up to
    // rampEndDb (peak dBFS, -100..0) over rampSeconds, then back to the
    // start: at once, holding there for LevelRamp::kSettleSeconds, or
    // ramping down as long when rampBack is non-zero. Pre keeps each to
    // what it can play.
    double   rampStartDb       = -60.0;
    double   rampEndDb         = 0.0;
    double   rampToneHz        = 1000.0;
    double   rampSeconds       = 6.0;
    uint32_t rampBack          = 0;
    // Post's count of the stimulus settings it has asked for (the ramp's
    // and the step's): Pre echoes it with every block, so Post can tell
    // blocks played with the settings it asked for from older ones.
    uint32_t stimulusId        = 0;
    // The Attack/Release step (StimLevelStep): a tone at stepLevelDb[0]
    // (peak dBFS) for stepSeconds[0], then [1] for [1], then [2] for [2]
    // (0 s: two levels), over and over. Pre keeps each to what it can play
    // (scope::StepShape, StepShape.h); the defaults are the step it has
    // always played.
    double   stepLevelDb[3]    = { -10.0, -40.0, -40.0 };
    double   stepSeconds[3]    = { 0.5, 0.5, 0.0 };
    double   stepToneHz        = 1000.0;
};

// What dynMeasureMode asks Pre to play, and what Pre reports it is playing
// (AudioPayload::dynModeActive).
enum StimMode : uint32_t
{
    StimOff       = 0,
    StimLevelRamp = 1,   // 1 kHz, -60 -> 0 dBFS over 6 s (Transfer)
    StimLevelStep = 2,   // 1 kHz, -10 / -40 dBFS steps (Envelope)
    StimThdSweep  = 3,   // reserved: 1.3.0's stepped sine (Distortion); Pre plays nothing for it
    StimSweep     = 4    // exponential sine sweep (SweepPlan.h), back to back
};

// What testToneActive plays (CmdBlock::toneShape): the sine at
// testToneFrequency, a twin tone for intermodulation, whose frequencies
// both sides work out from the shape (scope::imd::twinTone, Imd.h), or a
// band-limited test wave at testToneFrequency (Pre's TestWave.h).
// A Pre that doesn't know a shape plays the sine.
enum ToneShape : uint32_t
{
    ToneSine     = 0,
    ToneSmpte    = 1,   // 60 Hz + 7 kHz at 4:1
    ToneCcif     = 2,   // 19 kHz + 20 kHz, equal
    ToneSquare   = 3,   // the Waveform tab's test waves
    ToneSaw      = 4,
    ToneTriangle = 5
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
    uint32_t reserved0     = 0;           // no padding (see CmdBlock)
    double   noiseLevelDb  = kNoNoiseDb;  // the noise level Pre is playing (kNoNoiseDb: none)
    uint32_t stimulusId    = 0;           // the command's stimulusId Pre played this block with
    // With StimLevelRamp or StimLevelStep: the cycle's length (samples),
    // and the ramp's rising part's; dynEnvPos is where the block starts in
    // the cycle. 0 otherwise.
    uint32_t cycleLength   = 0;
    uint32_t riseLength    = 0;
    uint32_t reserved1     = 0;           // no padding (see CmdBlock)
    float    preData[kMaxChannels][kMaxSamples] = {};
};

// Pre's latest block end (scope::cpu::PreEnd), written by Pre's audio thread
// after its block, read by Post's at the start of its own. `seq` is
// odd while Pre writes; seq / 2 is how many blocks Pre has stamped.
struct PreTiming
{
    std::atomic<uint32_t> seq;
    std::atomic<uint32_t> process;   // ThreadKey
    std::atomic<uint64_t> thread;
    std::atomic<int64_t>  endTicks;
    std::atomic<uint64_t> hostTimeNs;   // cpu::Cycle, 0 for none
    std::atomic<uint64_t> position;
    std::atomic<uint64_t> track;        // cpu::trackKey, 0 for none
};

// MSVC warns (C4324) that alignas pads the struct's tail; that padding is
// intended and identical in both roles.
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
    uint32_t              reserved0;      // no padding (see CmdBlock)
    AudioPayload          audio;
    CmdBlock          cmd;
    PreTiming             preTiming;
    uint8_t               reservedTail[40];   // up to the 64-byte alignment
};

#if defined (_MSC_VER)
 #pragma warning (pop)
#endif

static_assert (std::atomic<uint32_t>::is_always_lock_free, "atomics must be lock-free in shared memory");
static_assert (std::atomic<uint64_t>::is_always_lock_free, "atomics must be lock-free in shared memory");
static_assert (std::atomic<int64_t>::is_always_lock_free,  "atomics must be lock-free in shared memory");
static_assert (std::is_trivially_copyable<AudioPayload>::value, "AudioPayload must be POD");
static_assert (std::is_trivially_copyable<CmdBlock>::value, "CmdBlock must be POD");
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

   #ifdef SCOPE_TEST_PRIVATE_SEGMENTS
    // Test builds: which test case is running. The test runner moves it on
    // at each case's start, so a case never meets the commands,
    // heartbeats or audio an earlier one left in its segment.
    static std::atomic<uint32_t>& testCase() { static std::atomic<uint32_t> n { 0 }; return n; }

    // What a test build adds to a name: "-t<pid>-c<case>", both in base 36,
    // so names stay inside macOS's limit on shared memory names (PSHMNAMLEN,
    // 31 bytes with the '/' and the NUL). The longest, "/BiltroyScopeRole3"
    // at pid 99999 (macOS's largest) and case 46655, is 29 characters.
    static juce::String testSuffix (juce::uint64 pid, uint32_t testCaseNumber)
    {
        auto base36 = [] (juce::uint64 v)
        {
            juce::String s;
            do { s = juce::String::charToString ("0123456789abcdefghijklmnopqrstuvwxyz"[v % 36]) + s; v /= 36; } while (v != 0);
            return s;
        };
        return "-t" + base36 (pid) + "-c" + base36 (testCaseNumber);
    }

    // The test runner, as a case starts: the names earlier cases created
    // go, so a run holds one case's segments, and a run that's killed leaves
    // only those behind. (A mapping still open keeps working.)
    static void unlinkEarlierCases()
    {
       #if ! JUCE_WINDOWS
        testNames().unlinkAll();
       #endif
    }
   #endif

    // The name a segment is opened under. Test builds (SCOPE_TEST_PRIVATE_SEGMENTS)
    // add this process's id and the test case, so test runs in parallel (other
    // worktrees' pre-push hooks), a host running the plugins and the cases
    // of one run never share a segment.
    static juce::String processName (const char* segmentName)
    {
       #ifdef SCOPE_TEST_PRIVATE_SEGMENTS
        #if JUCE_WINDOWS
        const auto pid = (juce::uint64) GetCurrentProcessId();
        #else
        const auto pid = (juce::uint64) ::getpid();
        #endif
        return juce::String (segmentName) + testSuffix (pid, testCase().load (std::memory_order_relaxed));
       #else
        return juce::String (segmentName);
       #endif
    }

   #if defined (SCOPE_TEST_PRIVATE_SEGMENTS) && ! JUCE_WINDOWS
    // A test process's names are its own, so nothing can use them once its
    // case ends: each one it created is unlinked when the next case starts
    // (unlinkEarlierCases) and at exit, though close() keeps it while the
    // case runs. (Windows frees a mapping with its last handle.)
    struct TestNames
    {
        juce::CriticalSection lock;
        juce::StringArray all;
        ~TestNames() { unlinkAll(); }
        void unlinkAll()
        {
            const juce::ScopedLock sl (lock);
            for (const auto& n : all) ::shm_unlink (n.toRawUTF8());
            all.clear();
        }
    };
    static TestNames& testNames() { static TestNames names; return names; }
    static void unlinkAtExit (const juce::String& name)
    {
        auto& names = testNames();
        const juce::ScopedLock sl (names.lock);
        names.all.addIfNotAlreadyThere (name);
    }
   #endif

    // Create the named segment, or open it if another process already did.
    bool open (size_t bytes, const char* segmentName = kSegmentName)
    {
        if (m_ptr != nullptr) return true;
        m_bytes = bytes;

       #if JUCE_WINDOWS
        const juce::String name = "Local\\" + processName (segmentName);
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
        m_name = "/" + processName (segmentName);
        const char* cname = m_name.toRawUTF8();
        int fd = ::shm_open (cname, O_CREAT | O_EXCL | O_RDWR, 0600);
        if (fd >= 0)
        {
            m_created = true;
           #ifdef SCOPE_TEST_PRIVATE_SEGMENTS
            unlinkAtExit (m_name);
           #endif
            // A joiner may have sized it first (below); macOS sizes once.
            // On a failure here or at mmap the name stays: a joiner may
            // already hold the segment, and the next open sizes and stamps
            // it (openStamped). Unlinking would orphan that joiner.
            if (::ftruncate (fd, (off_t) bytes) != 0 && ! sizedAtLeast (fd, bytes))
            { ::close (fd); return false; }
        }
        else
        {
            fd = ::shm_open (cname, O_RDWR, 0600);
            if (fd < 0) return false;
            m_created = false;
            // A creator that died between naming the segment and sizing it
            // left it empty, and a kept name outlives it. Size it: an
            // empty segment is unstamped, and the new bytes are zero. Never
            // map past the end, which would crash the host on first touch.
            if (! sizedAtLeast (fd, bytes))
            {
                (void) ::ftruncate (fd, (off_t) bytes);
                if (! sizedAtLeast (fd, bytes)) { ::close (fd); return false; }
            }
        }
        void* p = ::mmap (nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p == MAP_FAILED)
        { ::close (fd); return false; }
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
        // The name is never unlinked here: each Scope opens it twice over (its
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

   #if ! JUCE_WINDOWS
    static bool sizedAtLeast (int fd, size_t bytes)
    {
        struct stat st {};
        return ::fstat (fd, &st) == 0 && (size_t) st.st_size >= bytes;
    }
   #endif

    // Reads the first `n` words of an existing segment, read-only, without
    // creating it. False if no such segment exists.
    static bool peek (const char* segmentName, uint32_t* out, int n)
    {
        const size_t bytes = (size_t) n * sizeof (uint32_t);
       #if JUCE_WINDOWS
        const juce::String name = "Local\\" + processName (segmentName);
        HANDLE h = OpenFileMappingA (FILE_MAP_READ, FALSE, name.toRawUTF8());
        if (h == nullptr) return false;
        void* p = MapViewOfFile (h, FILE_MAP_READ, 0, 0, bytes);
        CloseHandle (h);
        if (p == nullptr) return false;
        readWords (p, out, n);
        UnmapViewOfFile (p);
        return true;
       #else
        const juce::String name = "/" + processName (segmentName);
        const int fd = ::shm_open (name.toRawUTF8(), O_RDONLY, 0);
        if (fd < 0) return false;
        struct stat st {};
        void* p = MAP_FAILED;
        if (::fstat (fd, &st) == 0 && (size_t) st.st_size >= bytes)
            p = ::mmap (nullptr, bytes, PROT_READ, MAP_SHARED, fd, 0);
        ::close (fd);
        if (p == MAP_FAILED) return false;
        readWords (p, out, n);
        ::munmap (p, bytes);
        return true;
       #endif
    }

private:
    static void readWords (const void* p, uint32_t* out, int n)
    {
        const auto* w = static_cast<const std::atomic<uint32_t>*> (p);
        for (int i = 0; i < n; ++i) out[i] = w[i].load (std::memory_order_relaxed);
    }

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
// Opens a segment whose header starts with a magic (`Header::magic`), off the
// audio thread. `region` is closed. Transport and Scope's role segment both
// open this way.
//  - A new segment is zero-filled by the system. The instance that creates
//    it stamps the magic; it never writes the rest, so a stamp a joiner
//    made first stands, and so does what others wrote since.
//  - Any other waits up to 200 ms for that stamp. If none comes, the creator
//    died or stalled before stamping. Nobody can have used an unstamped
//    segment, so this instance stamps it. Otherwise a kept segment (macOS)
//    would stay unstamped until a reboot.
//  - A segment with another magic is closed at once, without the wait, and
//    null returned, so the next call opens it afresh.
template <typename Header>
Header* openStamped (SharedRegion& region, const char* segmentName, uint32_t magic)
{
    jassert (region.data() == nullptr);
    if (! region.open (sizeof (Header), segmentName)) return nullptr;
    auto* h = static_cast<Header*> (region.data());
    if (! region.created())
        for (int i = 0; i < 200 && h->magic.load (std::memory_order_acquire) == 0u; ++i)
            juce::Thread::sleep (1);                                  // bounded, off audio thread
    uint32_t none = 0u;                                               // unstamped: stamp it
    h->magic.compare_exchange_strong (none, magic, std::memory_order_acq_rel,
                                                   std::memory_order_acquire);
    if (h->magic.load (std::memory_order_acquire) == magic) return h;
    region.close();
    return nullptr;
}

//==============================================================================
// Transport — platform-neutral seqlock IPC over a SharedRegion.
class Transport
{
public:
    // Call once off the audio thread (prepareToPlay). Safe in either role, any
    // load order: first caller creates + stamps magic last; the other spins on it.
    bool open()
    {
        if (m_ok) return true;
        m_hdr = openStamped<SharedHeader> (m_region, kSegmentName, kMagic);
        m_ok = (m_hdr != nullptr);
        return m_ok;
    }

    // Readers on another thread check m_ok before hdr(): clear it before
    // the mapping goes.
    void close() { m_ok = false; m_region.close(); m_hdr = nullptr; }
    bool isOpen() const { return m_ok; }

    // Test hook: heartbeats and their ages on a test's block clock, as
    // the host's would run, not the wall clock a busy machine stalls. Null:
    // the wall clock.
    // A heartbeat of 0 is "never", so a test's clock starts past
    // kHeartbeatTimeoutMs, as the wall clock is after boot.
    void setClockForTest (const uint32_t* nowMs) { m_testNow = nowMs; }
    const uint32_t* clockForTest() const noexcept { return m_testNow; }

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
    // Returns false, writing nothing, if another writer has the slot open.
    // It never waits: it runs on Pre's audio thread. A write left
    // open for kStuckWriteMs is taken over (beginOrRecover).
    bool writeBlock (const float* const* chans, int numCh, int numSmp,
                     double sr, uint32_t envPos, uint32_t mode, uint32_t sweepLength = 0,
                     double noiseLevelDb = kNoNoiseDb, uint32_t stimulusId = 0,
                     uint32_t cycleLength = 0, uint32_t riseLength = 0)
    {
        if (! m_ok) return false;
        auto* h = hdr();
        uint32_t s = 0;
        // A write taken over while this writer stalled is not written again:
        // only a Pre stalled past the claim (500 ms) can be taken over, so its
        // block is stale and the slot another Pre's. Any mix lasts one block,
        // until the owner's next.
        if (! beginOrRecover (h->audioSeq, s, m_audioOpen)) return false;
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
        return endWrite (h->audioSeq, s);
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

    // ---- Pre's block end: Pre writes, Post reads ----
    // Only the Pre that owns the segment calls this, after its block. It
    // never waits: it runs on Pre's audio thread.
    void writePreEnd (const cpu::Moment& end, const cpu::Cycle& cycle, uint64_t track)
    {
        if (! m_ok) return;
        auto& t = hdr()->preTiming;
        // From the next even value, so a write a crashed Pre left open closes.
        const uint32_t s = (t.seq.load (std::memory_order_relaxed) + 1u) & ~1u;
        t.seq.store (s + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_release);
        t.process .store (end.thread.process, std::memory_order_relaxed);
        t.thread  .store (end.thread.thread,  std::memory_order_relaxed);
        t.endTicks.store (end.ticks,          std::memory_order_relaxed);
        t.hostTimeNs.store (cycle.hostTimeNs, std::memory_order_relaxed);
        t.position  .store (cycle.position,   std::memory_order_relaxed);
        t.track     .store (track,            std::memory_order_relaxed);
        t.seq.store (s + 2u, std::memory_order_release);
    }

    // Pre's latest block end. Nothing (count 0) while Pre is writing it, so
    // Post never reads half of one.
    cpu::PreEnd readPreEnd() const
    {
        cpu::PreEnd out;
        if (! m_ok) return out;
        const auto& t = hdr()->preTiming;
        const uint32_t s1 = t.seq.load (std::memory_order_acquire);
        if ((s1 & 1u) != 0u) return out;
        cpu::PreEnd r;
        r.end.thread.process = t.process .load (std::memory_order_relaxed);
        r.end.thread.thread  = t.thread  .load (std::memory_order_relaxed);
        r.end.ticks          = t.endTicks.load (std::memory_order_relaxed);
        r.cycle.hostTimeNs   = t.hostTimeNs.load (std::memory_order_relaxed);
        r.cycle.position     = t.position  .load (std::memory_order_relaxed);
        r.track              = t.track     .load (std::memory_order_relaxed);
        std::atomic_thread_fence (std::memory_order_acquire);
        if (t.seq.load (std::memory_order_relaxed) != s1) return out;
        r.count = s1 / 2u;
        return r;
    }

    // ---- command slot: Post writes, Pre reads ----
    // Two Posts in separate hosts can share the slot. A write another one has
    // open lasts microseconds, so this retries. A write left open for
    // kStuckWriteMs is taken over (beginOrRecover), so a stop still reaches
    // Pre. It returns false if the slot stays busy past that. Message
    // thread.
    bool writeCommand (const CmdBlock& c)
    {
        if (! m_ok) return false;
        auto* h = hdr();
        uint32_t s = 0;
        double start = waitClockMs();
        for (int pass = 0; pass < 3; ++pass)
        {
            while (! beginOrRecover (h->cmdSeq, s, m_cmdOpen))
                if (! waitForCommandSlot (start)) return false;
            h->cmd = c;
            if (m_cmdWritePauseForTest) std::exchange (m_cmdWritePauseForTest, nullptr)();
            if (endWrite (h->cmdSeq, s)) return true;
            // Taken over as stuck while this writer stalled mid-write: its
            // copy may have landed in the new write. Write it again, whole,
            // with a wait of its own, so the slot ends holding one whole
            // command, never a mix. The last writer to finish wins, so
            // this older command replaces the taker's: a whole command is
            // safer for Pre than a mixed one, and this only follows a stall of
            // 200 ms inside a copy of a few hundred bytes.
            start = waitClockMs();
        }
        return false;
    }

    // Test seam: runs once, inside the next command write, between the
    // payload and the close, as a writer stalled there would.
    void setCommandWritePauseForTest (std::function<void()> f) { m_cmdWritePauseForTest = std::move (f); }
    // Test seams for the wait a command write makes while the slot is busy:
    // the clock it times the wait by (null: the wall clock), and what each
    // pause does in place of a yield or sleep. With both, a test moves the
    // wait on by steps it controls (closing another writer's write from a
    // pause) instead of racing a thread against the wall clock.
    void setCommandWaitClockForTest (const double* nowMs)        { m_cmdWaitClockForTest = nowMs; }
    void setCommandWaitPauseForTest (std::function<void()> f)    { m_cmdWaitPauseForTest = std::move (f); }

    bool readCommand (CmdBlock& out)
    {
        if (! m_ok) return false;
        auto* h = hdr();
        for (int tries = 0; tries < 8; ++tries)
        {
            const uint32_t s1 = h->cmdSeq.load (std::memory_order_acquire);
            if (s1 & 1u) continue;
            std::atomic_thread_fence (std::memory_order_acquire);
            const CmdBlock tmp = h->cmd;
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
                h->preConflict.store (juce::jmax (1u, now()),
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
    void preHeartbeat()  { if (m_ok) hdr()->preHeartbeat .store (now(), std::memory_order_relaxed); }
    void postHeartbeat() { if (m_ok) hdr()->postHeartbeat.store (now(), std::memory_order_relaxed); }

    bool isPreAlive  (uint32_t timeoutMs) const { return m_ok && age (hdr()->preHeartbeat)  < timeoutMs; }
    bool isPostAlive (uint32_t timeoutMs) const { return m_ok && age (hdr()->postHeartbeat) < timeoutMs; }

    // Exposed for the seqlock unit test.
    SharedHeader* header() const { return hdr(); }

    // A write open this long at one sequence value is stuck: its writer died
    // or stopped mid-write. A live write lasts microseconds.
    static constexpr uint32_t kStuckWriteMs = 200;

private:
    static constexpr double kCmdWriteWaitMs = 20.0;   // one Windows time slice, with room

    SharedHeader* hdr() const { return m_hdr; }

    // One pause while another writer has the command slot open, `start`
    // being when this pass began waiting: a yield for kCmdWriteWaitMs, then
    // 1 ms sleeps for up to kStuckWriteMs more. False once that is spent.
    bool waitForCommandSlot (double start)
    {
        const double waited = waitClockMs() - start;
        if (waited >= kCmdWriteWaitMs + kStuckWriteMs) return false;
        if (m_cmdWaitPauseForTest)         m_cmdWaitPauseForTest();
        else if (waited < kCmdWriteWaitMs) std::this_thread::yield();
        else                               juce::Thread::sleep (1);
        return true;
    }
    double waitClockMs() const
    {
        return m_cmdWaitClockForTest != nullptr ? *m_cmdWaitClockForTest : juce::Time::getMillisecondCounterHiRes();
    }

    // Opens a write: moves `seq` from even to odd in one step, so two writers
    // can't both open it. Returns false if a write is already open or
    // another writer takes it first. `s` receives the even value it opened at.
    static bool beginWrite (std::atomic<uint32_t>& seq, uint32_t& s)
    {
        s = seq.load (std::memory_order_relaxed);
        if ((s & 1u) != 0u
            || ! seq.compare_exchange_strong (s, s + 1, std::memory_order_acquire,
                                                        std::memory_order_relaxed))
            return false;
        std::atomic_thread_fence (std::memory_order_release);
        return true;
    }
    // Closes the write opened at `s`: the payload, then `seq` even. Only if
    // the write is still this writer's: one another writer took over as
    // stuck (beginOrRecover) is not this writer's to close, and false says
    // this writer's payload may have mixed with the new write's.
    static bool endWrite (std::atomic<uint32_t>& seq, uint32_t s)
    {
        std::atomic_thread_fence (std::memory_order_release);
        uint32_t open = s + 1;
        return seq.compare_exchange_strong (open, s + 2, std::memory_order_relaxed,
                                                         std::memory_order_relaxed);
    }

    // What one writer saw of a write it found open: the odd sequence value,
    // and since when (now()).
    struct OpenWrite { uint32_t seq = 0, sinceMs = 0; bool seen = false; };

    // beginWrite, and if a write stays open at one odd value for
    // kStuckWriteMs as this writer sees it, takes that write over: moves the
    // value on by 2 in one step, still odd, so the write is this writer's,
    // and the payload it then writes in full replaces the dead write's.
    // Without this a writer that died mid-write shuts every reader out for
    // good, and on macOS the kept segment carries that past a restart.
    // A value that moves is a live writer, and the watch starts again.
    bool beginOrRecover (std::atomic<uint32_t>& seq, uint32_t& s, OpenWrite& w) const
    {
        if (beginWrite (seq, s)) { w.seen = false; return true; }
        const uint32_t open = seq.load (std::memory_order_relaxed);
        if ((open & 1u) == 0u) { w.seen = false; return false; }   // another writer just closed one
        const uint32_t t = now();
        if (! w.seen || w.seq != open) { w = { open, t, true }; return false; }
        if (t - w.sinceMs < kStuckWriteMs) return false;
        w.seen = false;
        uint32_t expected = open;
        if (! seq.compare_exchange_strong (expected, open + 2, std::memory_order_acquire,
                                                               std::memory_order_relaxed))
            return false;
        s = open + 1;                 // open at s + 1, as beginWrite leaves it
        std::atomic_thread_fence (std::memory_order_release);
        return true;
    }
    uint32_t now() const { return m_testNow != nullptr ? *m_testNow : juce::Time::getMillisecondCounter(); }
    uint32_t age (const std::atomic<uint32_t>& hb) const
    { return now() - hb.load (std::memory_order_relaxed); }

    SharedRegion  m_region;
    const uint32_t* m_testNow = nullptr;   // setClockForTest
    OpenWrite m_audioOpen;                 // writeBlock's watch: Pre's audio thread
    OpenWrite m_cmdOpen;                   // writeCommand's watch: message thread
    std::function<void()> m_cmdWritePauseForTest;
    const double* m_cmdWaitClockForTest = nullptr;   // setCommandWaitClockForTest
    std::function<void()> m_cmdWaitPauseForTest;
    SharedHeader* m_hdr = nullptr;
    // Set after m_hdr (and cleared before it goes), so a reader that sees
    // it true on another thread, such as the editor's link status, sees
    // the mapping too.
    std::atomic<bool> m_ok { false };
};

//==============================================================================
// Pre and Post of different versions use different names, so they never
// meet. This says why: is a Pre or Post of another version running? It looks,
// read-only, for a live heartbeat under the unversioned 1.x name, under
// every older layout version, and under the next kNewerVersionsProbed. Every layout so far starts with magic, Pre's heartbeat
// and Post's heartbeat, and that is all it reads. A segment an update left
// behind has old heartbeats, so it doesn't count. Off the audio thread.
inline constexpr uint32_t kNewerVersionsProbed = 8;

// nowMs: a test's clock (Transport::clockForTest); null, the wall clock.
inline bool isOtherVersionAlive (uint32_t timeoutMs = kHeartbeatTimeoutMs, const uint32_t* nowMs = nullptr)
{
    // The 1.x name, every older version, and a few newer ones (a newer
    // build installed beside this one).
    juce::StringArray names;
    for (uint32_t v = 0; v <= kLayoutVersion + kNewerVersionsProbed; ++v)
        if (v != kLayoutVersion)
            names.add (segmentNameFor (v));

    for (const auto& n : names)
    {
        uint32_t w[3] = {};   // magic, Pre's heartbeat, Post's heartbeat
        if (! SharedRegion::peek (n.toRawUTF8(), w, 3) || w[0] == 0u)
            continue;
        // The clock is read after the heartbeats, so a beat can't be newer
        // than `now` and wrap round to look ancient.
        const uint32_t now = nowMs != nullptr ? *nowMs : juce::Time::getMillisecondCounter();
        if (now - w[1] < timeoutMs || now - w[2] < timeoutMs)
            return true;
    }
    return false;
}

} // namespace scope

#endif // SCOPE_SHARED_MEMORY_BLOCK_H
