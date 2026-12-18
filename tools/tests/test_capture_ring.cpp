// Capture ring — the audio path feeding the Dynamics waveform, the Oscilloscope
// and the Stereo goniometer. Its index arithmetic (the first/rest wrap split and
// the fall-behind clamp) is exactly the kind of thing that silently half-works,
// and two real bugs have already been fixed here, so it gets direct coverage.
//
// Driven through the public seams only: injectTestCapture() writes, and
// readCaptureSince() drains.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <random>
#include <thread>


using P = PostProcessor;

namespace
{
constexpr int kCh   = P::kCaptureChannels;
constexpr int kRing = P::kCaptureRingLen;

// Every sample encodes its own absolute position, so a drained chunk can be
// checked for both correct values and correct ordering across a wrap. Channels
// are made distinct so a channel mix-up cannot pass.
//   ch0 = idx,  ch1 = -idx,  ch2 = idx + 0.5
float expected (int ch, int64_t idx)
{
    switch (ch)
    {
        case 0:  return (float) idx;
        case 1:  return -(float) idx;
        default: return (float) idx + 0.5f;
    }
}

// Writes `n` samples starting at absolute position `from`. preN < n leaves Pre
// short, which the ring must zero-fill rather than skew.
void writeChunk (P& proc, int64_t from, int n, int preN)
{
    juce::AudioBuffer<float> pre  (kCh, juce::jmax (0, preN));   // 0 == "no Pre"
    juce::AudioBuffer<float> post (kCh, n);
    pre.clear();
    for (int c = 0; c < kCh; ++c)
    {
        for (int i = 0; i < n;    ++i) post.setSample (c, i, expected (c, from + i));
        for (int i = 0; i < preN; ++i) pre .setSample (c, i, expected (c, from + i));
    }
    proc.injectTestCapture (pre, post, -12.0f, -12.0f);
}

// Advances the ring to just short of the wrap boundary, draining as it goes so
// nothing is lost, and returns the absolute write position reached.
//
// kCaptureRingLen is a power of two, so power-of-two chunks would land exactly ON
// the boundary and never straddle it — the case the wrap tests exist for. An
// odd-sized first write breaks that alignment.
int64_t advanceToWrapBoundary (P& proc, uint64_t& pos, int step,
                               juce::AudioBuffer<float>& outPre,
                               juce::AudioBuffer<float>& outPost)
{
    int64_t wrote = 0;
    writeChunk (proc, wrote, 1234, 1234);
    wrote += 1234;
    proc.readCaptureSince (pos, outPre, outPost);

    while (wrote + step < (int64_t) kRing)
    {
        writeChunk (proc, wrote, step, step);
        wrote += step;
        proc.readCaptureSince (pos, outPre, outPost);
    }
    return wrote;
}
} // namespace

TEST_CASE ("Capture ring: round-trip preserves samples, order and channels")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);

    writeChunk (proc, 0, 512, 512);

    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;
    const int n = proc.readCaptureSince (pos, outPre, outPost);

    REQUIRE (n == 512);
    CHECK (pos == 512);                       // cursor advanced by exactly what we got

    bool ok = true;
    for (int c = 0; c < kCh && ok; ++c)
        for (int i = 0; i < n; ++i)
            if (outPost.getSample (c, i) != expected (c, i)
             || outPre .getSample (c, i) != expected (c, i)) { ok = false; break; }
    CHECK (ok);

    // Nothing new written → nothing drained, cursor unmoved.
    CHECK (proc.readCaptureSince (pos, outPre, outPost) == 0);
    CHECK (pos == 512);
}

TEST_CASE ("Capture ring: data stays contiguous across the wrap boundary")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);

    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;

    constexpr int kStep = 4096;
    const int64_t wrote = advanceToWrapBoundary (proc, pos, kStep, outPre, outPost);
    REQUIRE (pos == (uint64_t) wrote);
    // The next chunk must genuinely span the boundary, or this proves nothing.
    REQUIRE ((int64_t) kRing - wrote < kStep);
    REQUIRE ((int64_t) kRing - wrote > 0);

    // This chunk straddles the end of the ring: part lands at the tail, the
    // remainder wraps to index 0.
    writeChunk (proc, wrote, kStep, kStep);
    const int n = proc.readCaptureSince (pos, outPre, outPost);

    REQUIRE (n == kStep);

    // Check every channel of BOTH buffers. readCaptureSince splits the copy into
    // four hand-offset copyFrom calls (post/pre x head/wrapped), and the write
    // side's put() passes a different `valid` for Pre than Post — so verifying
    // only post[0] would let a wrong offset in any of the other three pass.
    int badCh = -1, badIdx = -1;
    bool badWasPre = false;
    for (int c = 0; c < kCh && badCh < 0; ++c)
        for (int i = 0; i < n; ++i)
        {
            const float want = expected (c, wrote + i);
            if (outPost.getSample (c, i) != want)
            { badCh = c; badIdx = i; badWasPre = false; break; }
            if (outPre .getSample (c, i) != want)
            { badCh = c; badIdx = i; badWasPre = true;  break; }
        }
    INFO ("wrote=" << wrote << " ring=" << kRing << " badCh=" << badCh
                   << " badIdx=" << badIdx << " inPre=" << badWasPre);
    CHECK (badCh == -1);             // no discontinuity where the copy split
}

TEST_CASE ("Capture ring: a short Pre straddling the wrap zero-fills past its end")
{
    // The one configuration that exercises `(first + i) < valid` in
    // writeCaptureRing's wrapped copy loop — the only place the wrap offset and
    // the Pre-validity boundary interact. The plain wrap test passes preN == n so
    // the check never bites, and the short-Pre test never wraps, so without this
    // case that expression can be wrong and still ship green (verified: weakening
    // it to `i < valid` passed the whole suite).
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);

    constexpr int kStep = 4096;
    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;
    const int64_t wrote = advanceToWrapBoundary (proc, pos, kStep, outPre, outPost);

    const int first = (int) ((int64_t) kRing - wrote);   // lands before the wrap
    REQUIRE (first > 0);
    REQUIRE (first < kStep);

    // first < preN < n puts the Pre cut-off INSIDE the wrapped half.
    const int preN = first + (kStep - first) / 2;
    REQUIRE (preN > first);
    REQUIRE (preN < kStep);

    writeChunk (proc, wrote, kStep, preN);
    const int n = proc.readCaptureSince (pos, outPre, outPost);
    REQUIRE (n == kStep);

    int badIdx = -1; bool badPre = false;
    for (int c = 0; c < kCh && badIdx < 0; ++c)
        for (int i = 0; i < n; ++i)
        {
            if (outPost.getSample (c, i) != expected (c, wrote + i))
            { badIdx = i; badPre = false; break; }                 // Post is whole
            const float wantPre = (i < preN) ? expected (c, wrote + i) : 0.0f;
            if (outPre.getSample (c, i) != wantPre)
            { badIdx = i; badPre = true;  break; }                 // Pre cuts off
        }
    INFO ("wrote=" << wrote << " first=" << first << " preN=" << preN
                   << " badIdx=" << badIdx << " inPre=" << badPre);
    CHECK (badIdx == -1);
}

TEST_CASE ("Capture ring: falling behind keeps the newest and reveals the loss")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);

    constexpr int kStep = 8192;
    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;
    int64_t wrote = 0;

    // Drain normally for a while first. The real scenario is a view that has been
    // keeping up and then blocks — not one opening onto an already-full ring — so
    // the stall must begin from a mid-stream cursor, which also makes the
    // (newPos - oldPos) - n arithmetic below a real test rather than x - 0.
    for (int i = 0; i < 3; ++i)
    {
        writeChunk (proc, wrote, kStep, kStep);
        wrote += kStep;
        proc.readCaptureSince (pos, outPre, outPost);
    }
    const uint64_t before = pos;
    REQUIRE (before == (uint64_t) wrote);
    REQUIRE (before > 0);                     // genuinely mid-stream

    // Now stall: overrun the ring without draining.
    const int64_t stallEnd = wrote + (int64_t) kRing + 5 * kStep;
    while (wrote < stallEnd) { writeChunk (proc, wrote, kStep, kStep); wrote += kStep; }

    const int n = proc.readCaptureSince (pos, outPre, outPost);

    // Only a ring's worth survives...
    CHECK (n == kRing);
    // ...but the cursor still lands on the true write position, so the caller can
    // see how much elapsed and account for it (the timebase fix depends on this).
    CHECK (pos == (uint64_t) wrote);
    // Elapsed since the cursor last moved, minus what survived. Note this is
    // relative to `before`, not to zero — the whole point of starting mid-stream.
    const uint64_t elapsed = pos - before;
    const uint64_t lost    = elapsed - (uint64_t) n;
    INFO ("before=" << before << " wrote=" << wrote << " elapsed=" << elapsed
                    << " n=" << n << " lost=" << lost);
    CHECK (lost == elapsed - (uint64_t) kRing);

    // What survived must be the NEWEST audio, ending at the write position.
    const int64_t firstKept = wrote - kRing;
    CHECK (outPost.getSample (0, 0)     == expected (0, firstKept));
    CHECK (outPost.getSample (0, n - 1) == expected (0, wrote - 1));
}

TEST_CASE ("Capture ring: a short Pre is zero-filled, not skewed against Post")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);

    // Post 500 samples, Pre only 100 — as happens when Pre is absent or lagging.
    writeChunk (proc, 0, 500, 100);

    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;
    const int n = proc.readCaptureSince (pos, outPre, outPost);

    REQUIRE (n == 500);                       // ring advances by the POST count
    CHECK (pos == 500);

    // Pre matches for the samples it supplied...
    CHECK (outPre.getSample (0, 0)  == expected (0, 0));
    CHECK (outPre.getSample (0, 99) == expected (0, 99));
    // ...and is silent beyond, so Pre and Post stay aligned in time rather than
    // Pre's samples sliding forward to fill the gap.
    CHECK (outPre.getSample (0, 100) == 0.0f);
    CHECK (outPre.getSample (0, 499) == 0.0f);
    // Post is unaffected throughout.
    CHECK (outPost.getSample (0, 499) == expected (0, 499));
}

TEST_CASE ("Capture ring: a stale cursor past the write position is clamped")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    writeChunk (proc, 0, 512, 512);

    // prepareToPlay resets the ring, so a view's saved cursor can outrun it.
    uint64_t pos = 999999;
    juce::AudioBuffer<float> outPre, outPost;
    const int n = proc.readCaptureSince (pos, outPre, outPost);

    CHECK (n == 0);                 // no bogus huge read
    CHECK (pos == 512);             // clamped to the real write position
}

TEST_CASE ("Capture ring: a host block larger than the analysis piece arrives whole")
{
    // 8192 samples in one processBlock used to be cut to the first 4096.
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (scopetest::kSR, 8192);

    constexpr int N = 8192;
    juce::AudioBuffer<float> buf (2, N);
    for (int c = 0; c < 2; ++c)
        for (int i = 0; i < N; ++i) buf.setSample (c, i, (float) i);
    juce::MidiBuffer midi;
    proc->processBlock (buf, midi);

    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;
    REQUIRE (proc->readCaptureSince (pos, outPre, outPost) == N);
    CHECK (outPost.getSample (0, 4095) == 4095.0f);
    CHECK (outPost.getSample (0, 4096) == 4096.0f);
    CHECK (outPost.getSample (0, N - 1) == (float) (N - 1));
}

// The audio side never waits for a reader: a reader stopped half way
// through a read, holding whatever it holds, while the writer laps the ring.
// Everything it copied was overwritten, so it reads again: the newest ring,
// with the cursor on the write position and the loss showing in it.
TEST_CASE ("Capture ring: the writer laps a reader stopped mid-read without waiting for it")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    constexpr int kStep = 4096;
    int64_t wrote = 0;
    for (; wrote < 3 * kStep; wrote += kStep) writeChunk (proc, wrote, kStep, kStep);
    const int64_t before = wrote;

    std::atomic<bool> paused { false }, release { false };
    proc.setCaptureReadPauseForTest ([&]
    {
        paused = true;
        while (! release) std::this_thread::yield();
    });
    uint64_t pos = 0;
    int got = -1;
    juce::AudioBuffer<float> outPre, outPost;
    std::thread reader ([&] { got = proc.readCaptureSince (pos, outPre, outPost); });
    while (! paused) std::this_thread::yield();

    std::atomic<bool> writerDone { false };
    std::thread writer ([&]
    {
        for (int64_t w = before; w < before + kRing + 2 * kStep; w += kStep) writeChunk (proc, w, kStep, kStep);
        writerDone = true;
    });
    // Blocked on the held lock it would never finish, so the guard is only a
    // guard: on a busy machine the thread may take seconds to be scheduled.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (scopetest::kWorkerWaitMs);
    while (! writerDone && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    CHECK (writerDone.load());   // it lapped the ring while the reader held its read
    release = true;
    writer.join();
    reader.join();
    proc.setCaptureReadPauseForTest ({});

    wrote = before + kRing + 2 * kStep;
    CHECK (got == kRing);                     // the second try: the newest ring
    CHECK (pos == (uint64_t) wrote);          // the loss shows as (pos - 0) - got
    CHECK (outPost.getSample (0, 0)       == expected (0, wrote - kRing));
    CHECK (outPost.getSample (0, got - 1) == expected (0, wrote - 1));
}

// An audio-thread writer and a UI reader hammering the ring for seconds:
// every sample a read returns is the one written at that position,
// on every channel, however often the writer overtakes the reader.
TEST_CASE ("Capture ring: a reader racing the writer never returns a torn or overrun sample")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    static constexpr int64_t kWrap = 1 << 22;   // positions written mod this, exact in a float
    auto value = [] (int ch, int64_t idx) { return expected (ch, idx % kWrap); };
    auto writeAt = [&] (int64_t from, int n)
    {
        juce::AudioBuffer<float> pre (kCh, n), post (kCh, n);
        for (int c = 0; c < kCh; ++c)
            for (int i = 0; i < n; ++i)
            {
                post.setSample (c, i, value (c, from + i));
                pre .setSample (c, i, -value (c, from + i));
            }
        proc.injectTestCapture (pre, post, -12.0f, -12.0f);
    };
    // Widen the window a read can be overtaken in.
    std::atomic<int> readsPaused { 0 };
    proc.setCaptureReadPauseForTest ([&] { if ((readsPaused++ % 3) == 0) std::this_thread::sleep_for (std::chrono::microseconds (200)); });

    std::atomic<bool> stop { false };
    std::thread writer ([&]
    {
        std::mt19937 rng (7);
        int64_t at = 0;
        while (! stop)
        {
            const int n = 1 + (int) (rng() % 4096);
            writeAt (at, n);
            at += n;
        }
    });
    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;
    int64_t reads = 0, samples = 0, bad = 0, lostReads = 0;
    std::mt19937 rng (11);
    // Three seconds of racing, and on until the writer has overtaken a read,
    // however a busy machine schedules the two.
    const auto start = std::chrono::steady_clock::now();
    const auto end = start + std::chrono::seconds (3), cap = start + std::chrono::milliseconds (scopetest::kWorkerWaitMs);
    while (std::chrono::steady_clock::now() < cap
           && (std::chrono::steady_clock::now() < end || reads <= 20 || lostReads == 0))
    {
        const uint64_t before = pos;
        const int n = proc.readCaptureSince (pos, outPre, outPost);
        ++reads;
        samples += n;
        if (pos - before > (uint64_t) n) ++lostReads;
        const int64_t first = (int64_t) pos - n;
        for (int c = 0; c < kCh; ++c)
            for (int i = 0; i < n; ++i)
                if (outPost.getSample (c, i) != value (c, first + i) || outPre.getSample (c, i) != -value (c, first + i))
                    ++bad;
        if (rng() % 4 == 0) std::this_thread::sleep_for (std::chrono::microseconds (rng() % 2000));
    }
    stop = true;
    writer.join();
    proc.setCaptureReadPauseForTest ({});
    INFO ("reads " << reads << ", samples " << samples << ", reads that lost audio " << lostReads);
    CHECK (bad == 0);
    CHECK (reads > 20);
    CHECK (samples > 0);
    CHECK (lostReads > 0);   // the writer did overtake the reader
}

// A read overtaken on every try returns nothing and leaves the cursor
// where it was, so a caller that skips an empty read still gets the time it
// spans from the next one.
TEST_CASE ("Capture ring: a read overtaken on every try keeps its cursor")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    constexpr int kStep = 4096;
    int64_t wrote = 0;
    for (; wrote < 2 * kStep; wrote += kStep) writeChunk (proc, wrote, kStep, kStep);
    // Each try, while it is stopped, the writer laps the ring again.
    proc.setCaptureReadPauseForTest ([&]
    {
        for (int64_t end = wrote + kRing + kStep; wrote < end; wrote += kStep) writeChunk (proc, wrote, kStep, kStep);
    });
    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;
    CHECK (proc.readCaptureSince (pos, outPre, outPost) == 0);
    CHECK (pos == 0);
    proc.setCaptureReadPauseForTest ({});
    const int n = proc.readCaptureSince (pos, outPre, outPost);
    CHECK (n == kRing);
    CHECK (pos == (uint64_t) wrote);
}

// A reset while a read is copying: the read sees the epoch move and
// returns nothing from before it, its cursor on the new write position.
TEST_CASE ("Capture ring: a reset during a read returns nothing from before it")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    writeChunk (proc, 0, 4096, 4096);
    proc.setCaptureReadPauseForTest ([&]
    {
        proc.prepareToPlay (scopetest::kSR, 512);
        writeChunk (proc, 100000, 8192, 8192);   // the new period writes past where the old one stood
    });
    uint64_t pos = 0;
    juce::AudioBuffer<float> outPre, outPost;
    CHECK (proc.readCaptureSince (pos, outPre, outPost) == 0);
    CHECK (pos == 8192);
    proc.setCaptureReadPauseForTest ({});
    CHECK (proc.readCaptureSince (pos, outPre, outPost) == 0);   // nothing new since
}
