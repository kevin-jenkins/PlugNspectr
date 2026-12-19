/*
  ==============================================================================
    Harmonics.h - the Harmonics engine: a measurement-grade spectrum of the
    test tone, its harmonics and THD+N.

    The audio thread averages Pre and Post frames coherently: the tone is
    snapped to an odd bin of the FFT, so it repeats exactly once per frame and
    the average keeps it (and its harmonics) while noise falls away. read()
    runs the 7-term Blackman-Harris FFT and the harmonic search on the
    caller's thread (scope::analysis::measureHarmonics).

    THD+N can't use that average: it cancels the noise THD+N has to count. The
    engine also keeps the last kThdnFrames whole frames of each channel, each
    stamped with a sequence number and the tone of the run it belongs to.
    analysePending() analyses each new frame once (cached by sequence
    number), in every band, power-averages the frames of the current run
    (scope::analysis::thdnPower / thdnFrom) and publishes the result. With
    startBackground() a worker thread does that as frames arrive, so a
    reader (the editor, on the host's message thread) only copies it and
    pays for no FFT beyond the two averages; thdnGeneration() moves when a
    new result is published. Without it, read() analyses in line.

    Threads: prepare() off the audio thread (it allocates). pushBlock() and
    inject*() on the audio thread: they own the frames being filled and only
    try-lock. setTone(), reset(), read() and the band from any other thread.
    Lock order: analysis, then the THD+N cache, then the frames; FFTs run
    under the analysis lock only.
  ==============================================================================
*/
#pragma once

#include <JuceHeader.h>
#include "Analysis.h"
#include "Thdn.h"
#include "Dsp/InvalidOutput.h"

#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace scope
{

class HarmonicsEngine
{
public:
    HarmonicsEngine() = default;
    ~HarmonicsEngine() { stopBackground(); }
    HarmonicsEngine (const HarmonicsEngine&) = delete;
    HarmonicsEngine& operator= (const HarmonicsEngine&) = delete;

    static constexpr int kAvg    = 16;   // frames in the running coherent average
    static constexpr int kWarmup = 2;    // frames dropped after a (re)start

    struct Result
    {
        std::vector<float>  specPreDb, specPostDb;   // fftSize/2+1 bins, dBFS (peak-scaled)
        analysis::Harmonics pre, post;
        double toneHz     = 0.0;
        double sampleRate = 0.0;
        int    fftSize    = 0;
        int    frames     = 0;     // Post frames in the average (0 = nothing yet)
        int    preFrames  = 0;
        // THD+N over the latest kThdnFrames frames, power-averaged, in every
        // band, so a band change needs no re-read. Pre's is the floor: the
        // tone and the measurement with nothing in between. Post is marked
        // at the floor with hysteresis across readings (analysis::thdnAtFloor).
        std::array<analysis::Thdn, analysis::kNumThdnBands> thdnPreBand {}, thdnPostBand {};
        std::array<bool, analysis::kNumThdnBands> thdnAtFloorBand {};
        int thdnBand = 0;   // the band set when it was read
        const analysis::Thdn& thdnPre()  const { return thdnPreBand [(size_t) thdnBand]; }
        const analysis::Thdn& thdnPost() const { return thdnPostBand[(size_t) thdnBand]; }
        bool thdnAtFloor() const                 { return thdnAtFloorBand[(size_t) thdnBand]; }
    };

    // Off the audio thread: sizes the frames for `sampleRate` and re-snaps the
    // tone (a new rate moves the odd bins; toneRevision() then moves).
    void prepare (double sampleRate)
    {
        const juce::ScopedLock cl (m_thdnCacheLock);   // lock order: cache, then frames
        const juce::ScopedLock sl (m_lock);
        clearPublished();
        m_sampleRate = sampleRate;
        const int maxN = analysis::harmonicsMaxFftSize (sampleRate);
        const double req = m_requestedHz > 0.0 ? m_requestedHz : analysis::kDefaultToneHz;
        const int n = analysis::harmonicsFftSize (sampleRate, req);
        m_pendingN.store (n);
        for (auto* ch : { &m_pre, &m_post })
            ch->allocate (maxN, n);
        if (m_requestedHz > 0.0)
        {
            const double hz = analysis::coherentToneHz (m_requestedHz, sampleRate, n);
            if (hz != m_toneHz) { m_toneHz = hz; ++m_toneRev; }
        }
        m_runToneHz = m_toneHz;
        m_resetReq.store (false);
        ++m_gen;
    }

    // The tone Pre should play for a requested one: the nearest odd bin of
    // the FFT at `sampleRate` (0: not known yet, the request unchanged).
    static double toneHz (double requestedHz, double sampleRate)
    {
        if (sampleRate <= 0.0) return requestedHz;
        return analysis::coherentToneHz (requestedHz, sampleRate,
                                         analysis::harmonicsFftSize (sampleRate, requestedHz));
    }

    // What the tone is doing. A change of frequency or level, or the tone
    // starting, restarts the average; off holds the last result. Returns the
    // snapped frequency Pre must play.
    double setTone (double requestedHz, double levelDb, bool measuring, double sampleRate)
    {
        const double hz = toneHz (requestedHz, sampleRate);
        const bool wasOn = m_measuring.load();
        bool restart = false;
        {
            const juce::ScopedLock sl (m_lock);
            m_requestedHz = requestedHz;
            restart = measuring && (! wasOn || hz != m_toneHz || levelDb != m_levelDb);
            m_toneHz  = hz;
            m_levelDb = levelDb;
            if (sampleRate > 0.0)
                m_pendingN.store (juce::jmin (analysis::harmonicsFftSize (sampleRate, requestedHz),
                                              (int) m_post.frame.size()));
        }
        if (restart) reset();
        m_measuring.store (measuring);
        return hz;
    }

    // Restarts the average. frames = 0 is enough: the next frame overwrites
    // it (a = 1). The frame being filled is the audio thread's: it is asked
    // to restart, and clears frames again when it does, so a frame finished
    // in between (old tone or level) can't stay in the new average.
    // THD+N goes with it: a reading of the last run is never shown beside a
    // restarted THD. The run moves under both locks, so an analysis pass
    // publishes either before the restart or not at all. The request is
    // raised under the lock too: from here until the audio thread takes it,
    // a frame that finishes (the old settings) is dropped, not counted.
    void reset()
    {
        {
            const juce::ScopedLock cl (m_thdnCacheLock);
            const juce::ScopedLock sl (m_lock);
            for (auto* ch : { &m_pre, &m_post }) ch->frames = 0;
            clearPublished();
            m_resetReq.store (true);
        }
        ++m_gen;
    }

    bool measuring() const { return m_measuring.load(); }

    // Audio thread: one block of the analysis channel. `pre` may be short
    // (preN < n) or missing (a missed Pre block): its frame grid keeps Post's
    // clock, and the frames the gap touches are dropped.
    void pushBlock (const float* post, int n, const float* pre, int preN)
    {
        takeReset();
        push (m_post, post, n);
        if (preN > 0) push (m_pre, pre, preN);
        pushGap (m_pre, n - preN);
    }

    // Test seams: Pre and Post straight into the averager, and n samples of
    // Pre that never arrived.
    void inject (const float* pre, const float* post, int n)
    {
        takeReset();
        push (m_pre,  pre,  n);
        push (m_post, post, n);
    }
    void injectPreGap (int n) { pushGap (m_pre, n); }
    // Test seam: a block the audio thread pushes without taking a pending
    // reset (the reset landed mid-block, or its try-lock failed).
    void injectWithoutResetForTest (const float* pre, const float* post, int n)
    {
        push (m_pre,  pre,  n);
        push (m_post, post, n);
    }

    // Any thread but the audio thread, one reader at a time: its scratch
    // (m_snapPre/Post, m_readWindow) is the engine's.
    void read (Result& out, double sampleRate) const
    {
        const int n = snapshotAverages (out);
        out.fftSize    = n;
        out.sampleRate = sampleRate;
        out.pre = out.post = {};
        out.specPreDb.assign  ((size_t) (n / 2 + 1), -300.0f);
        out.specPostDb.assign ((size_t) (n / 2 + 1), -300.0f);
        if (n == 0 || sampleRate <= 0.0) return;
        std::vector<double> amp;
        readAverage (m_snapPre,  out.preFrames, n, out, out.specPreDb,  out.pre,  m_readWindow, amp);
        readAverage (m_snapPost, out.frames,    n, out, out.specPostDb, out.post, m_readWindow, amp);
        readThdn (out);
    }

    // THD+N only (cheap: a copy, unless analysing in line). A reader calls it
    // when thdnGeneration() moved and generation() didn't.
    void readThdn (Result& out) const
    {
        if (! m_background.load()) { ++m_thdnInline; analysePending(); }
        const juce::ScopedLock cl (m_thdnCacheLock);
        out.thdnBand     = m_band.load();
        out.thdnPreBand  = m_pubPre;
        out.thdnPostBand = m_pubPost;
        out.thdnAtFloorBand = m_floorMark;
    }

    // Analyses the frames not analysed yet and publishes THD+N. The worker
    // calls it; read() does, when there is no worker.
    void analysePending() const
    {
        const juce::ScopedLock al (m_analyseLock);
        Collected got;
        {
            const juce::ScopedLock cl (m_thdnCacheLock);
            collectFrames (got);
        }
        std::vector<double> amp;
        for (auto& w : got.want)
            for (auto& f : w)
                if (! f.frame.empty()) analyseFrame (f, got.n, got.sampleRate, amp);   // under m_analyseLock
        if (m_afterAnalyseForTest) m_afterAnalyseForTest();
        publish (got);
    }

    // Analyse on a worker thread from now on (the editor asks, so a host's
    // message thread isn't made to). Any thread but the audio thread.
    void startBackground()
    {
        const juce::ScopedLock sl (m_workerLock);
        if (m_worker != nullptr) return;
        m_worker = std::make_unique<Worker> (*this);
        m_background.store (true);
        m_worker->startThread (kWorkerPriority);
    }
    void stopBackground()
    {
        const juce::ScopedLock sl (m_workerLock);
        if (m_worker == nullptr) return;
        // Wait for the pass in hand (a few FFTs): killing the thread could
        // leave the heap locked and hang the host on close.
        m_worker->stopThread (-1);
        m_worker.reset();
        m_background.store (false);
    }
    bool background() const { return m_background.load(); }
    // Moves whenever analysePending() publishes a new THD+N.
    uint32_t thdnGeneration() const { return m_thdnGen.load(); }

    // THD+N band: an index into analysis::kThdnBands. Any thread.
    void setBand (int index) { m_band.store (juce::jlimit (0, analysis::kNumThdnBands - 1, index)); }
    int  band() const        { return m_band.load(); }

    // Bumped whenever a new averaged frame is published (or on reset), so a
    // view only redoes the FFT when there is something new.
    uint32_t generation() const    { return m_gen.load(); }
    // Moves when prepare() re-snapped the tone by itself (a sample-rate
    // change): the editor then sends Pre the new frequency.
    uint32_t toneRevision() const  { return m_toneRev.load(); }
    // Test seam: frames whose THD+N has been analysed (each FFT'd once).
    uint64_t thdnAnalysedForTest() const { return m_thdnAnalysed.load(); }
    // Test seam: the priority the worker runs at, as it read it itself (JUCE
    // reads the calling thread's on macOS); -1 until it has run.
    int workerRanAtForTest() const { return m_workerRanAt.load(); }
    // Test seam: runs between analysing frames and publishing them. Refused
    // (false) with a worker running: it would race the worker's read of it.
    bool setAfterAnalyseForTest (std::function<void()> f)
    {
        if (hasWorker()) return false;
        m_afterAnalyseForTest = std::move (f);
        return true;
    }
    // Test seam: no worker, but reads don't analyse either; the test calls
    // analysePending() itself, so it decides when THD+N is published.
    void setManualAnalysisForTest()
    {
        stopBackground();
        m_background.store (true);
    }
    // Test seam: reads that analysed THD+N on the reader's thread.
    uint64_t thdnInlineForTest() const   { return m_thdnInline.load(); }

private:
    static constexpr int K = analysis::kThdnFrames;

    // Frame storage and position belong to the audio thread, the averages
    // and the kept frames to m_lock.
    struct Channel
    {
        std::vector<float>  frame;        // filling (audio thread only), max size
        int                 n   = 0;      // frame length in use (written under m_lock)
        int                 pos = 0;
        std::vector<double> avg;          // published average (m_lock)
        // The latest K whole frames, for THD+N (m_lock); newest at lastHead.
        // frames says how many are from this run. Each carries a sequence
        // number (for the reader's cache) and its run's tone.
        std::array<std::vector<float>, K> last;
        std::array<uint64_t, K>           lastSeq {};
        std::array<double,   K>           lastTone {};
        int                 lastHead = 0;
        int                 frames = 0;   // frames averaged so far
        int                 skip   = 1;   // warm-up frames still to drop
        bool                dirty  = false;   // the frame filling has a gap in it

        void allocate (int maxN, int nUse)
        {
            frame.assign ((size_t) maxN, 0.0f);
            for (auto& l : last) l.assign ((size_t) maxN, 0.0f);
            lastHead = 0;
            lastSeq.fill (0);
            avg.assign ((size_t) maxN, 0.0);
            n = nUse; pos = 0; frames = 0; skip = kWarmup; dirty = false;
        }
        void restart (int nUse)
        {
            n = nUse; pos = 0; skip = kWarmup; dirty = false;
            frames = 0;
        }
    };

    // A frame's THD+N powers in every band, by sequence number.
    struct ThdnCached
    {
        uint64_t seq = 0;
        std::array<analysis::ThdnPower, analysis::kNumThdnBands> p {};
    };
    // A frame wanted: from the cache, or copied out and analysed.
    struct Wanted
    {
        uint64_t seq = 0;
        double   tone = 0.0;
        std::vector<double> frame;   // empty: cached
        std::array<analysis::ThdnPower, analysis::kNumThdnBands> p {};
    };

    // Looks for a new frame every kPollMs (a frame is 0.17 s or more) and
    // analyses it. Looking is one atomic load: no lock the audio thread
    // could find taken.
    // Normal priority, not low: stopBackground waits for the worker (the
    // host removing Scope), and a low-priority thread on a busy machine can
    // go seconds without running. It mostly sleeps, and the audio threads
    // outrank it either way.
    static constexpr auto kWorkerPriority = juce::Thread::Priority::normal;

    class Worker : public juce::Thread
    {
    public:
        explicit Worker (const HarmonicsEngine& e) : juce::Thread ("Thdn"), m_engine (e) {}
        void run() override
        {
            m_engine.m_workerRanAt.store (static_cast<int> (getPriority()));
            uint64_t seen = 0;
            while (! threadShouldExit())
            {
                const uint64_t latest = m_engine.m_latestSeq.load();
                if (latest != seen) { seen = latest; m_engine.analysePending(); }
                wait (kPollMs);
            }
        }
    private:
        static constexpr int kPollMs = 100;
        const HarmonicsEngine& m_engine;
    };
    using WantedFrames = std::array<Wanted, K>;
    // What one analysis pass took from the frames, and the run it is of.
    struct Collected
    {
        std::array<WantedFrames, 2> want;   // Pre, Post
        std::array<int, 2> count {};
        int      n = 0;
        double   sampleRate = 0.0;
        uint32_t run = 0;
    };

    // Audio thread: honour a reset() request (try-lock: next block if busy).
    void takeReset()
    {
        if (! m_resetReq.exchange (false)) return;
        const int n = juce::jmin (m_pendingN.load(), (int) m_post.frame.size());
        const juce::ScopedTryLock sl (m_lock);   // read() reads n
        if (! sl.isLocked()) { m_resetReq.store (true); return; }
        for (auto* ch : { &m_pre, &m_post }) ch->restart (n);
        // Frames from here on are the new tone's. (A frame taken between the
        // request and here is the old tone's, and is stamped so.)
        m_runToneHz = m_toneHz;
        ++m_gen;
    }

    // Under both locks: a restart. Old THD+N and marks go, and the run moves,
    // so an analysis of the old run's frames still in hand publishes nothing.
    void clearPublished()
    {
        m_pubPre = {};
        m_pubPost = {};
        m_floorMark = {};
        ++m_run;
        ++m_thdnGen;
    }

    bool hasWorker() const
    {
        const juce::ScopedLock sl (m_workerLock);
        return m_worker != nullptr;
    }

    void push (Channel& ch, const float* x, int n)
    {
        const int N = ch.n;
        if (x == nullptr || N == 0) return;
        for (int i = 0; i < n; ++i)
        {
            ch.frame[(size_t) ch.pos] = x[i];
            if (InvalidOutputWatch::invalid (x[i])) ch.dirty = true;   // NaN, Inf or runaway from the plugin: drop its frame
            if (++ch.pos < N) continue;
            ch.pos = 0;
            // Drop the first frames after a (re)start: they hold the tone's
            // onset (and Pre's switch over IPC), whose splatter would sit in
            // the average long after. Drop a frame with a gap in it too.
            if (ch.skip > 0) { --ch.skip; continue; }
            if (ch.dirty)    { ch.dirty = false; continue; }
            takeFrame (ch);
        }
    }

    // A whole frame into the average and the kept frames. Never waits on the
    // reader: if it holds the lock, the frame is lost.
    void takeFrame (Channel& ch)
    {
        const juce::ScopedTryLock sl (m_lock);
        if (! sl.isLocked() || m_resetReq.load()) return;   // busy, or the old settings' frame
        const int N = ch.n;
        // Running mean over the first kAvg frames, then exponential with the
        // same weight, so a long run keeps tracking a plugin being adjusted.
        const double a = 1.0 / (double) juce::jmin (ch.frames + 1, kAvg);
        for (int k = 0; k < N; ++k)
            ch.avg[(size_t) k] += (ch.frame[(size_t) k] - ch.avg[(size_t) k]) * a;
        ch.lastHead = (ch.lastHead + 1) % K;
        std::copy (ch.frame.begin(), ch.frame.begin() + N, ch.last[(size_t) ch.lastHead].begin());
        ch.lastSeq [(size_t) ch.lastHead] = ++m_frameSeq;
        m_latestSeq.store (m_frameSeq);
        ch.lastTone[(size_t) ch.lastHead] = m_runToneHz;
        ch.frames = juce::jmin (ch.frames + 1, 1 << 20);
        ++m_gen;
    }

    // Samples of a channel that never arrived. The frame grid keeps time, so
    // later frames stay in phase with the tone; frames the gap touches drop.
    static void pushGap (Channel& ch, int n)
    {
        const int N = ch.n;
        if (N == 0 || n <= 0) return;
        const long total = (long) ch.pos + n;
        if (total < N) { ch.pos = (int) total; ch.dirty = true; return; }
        const long completed = total / N;   // frames that ended inside the gap: lost
        ch.pos   = (int) (total % N);
        ch.dirty = ch.pos > 0;              // the frame now filling started in the gap
        // A warm-up frame lost to the gap still counts as dropped.
        ch.skip  = (int) juce::jmax (0L, (long) ch.skip - completed);
    }

    // Copies the averages out under the lock; returns the frame length.
    int snapshotAverages (Result& out) const
    {
        const juce::ScopedLock sl (m_lock);
        const int n   = m_post.n;
        out.toneHz    = m_toneHz;
        out.frames    = m_post.frames;
        out.preFrames = m_pre.frames;
        m_snapPre .assign (m_pre .avg.begin(), m_pre .avg.begin() + n);
        m_snapPost.assign (m_post.avg.begin(), m_post.avg.begin() + n);
        return n;
    }

    static void readAverage (const std::vector<double>& frame, int frames, int n, const Result& out,
                             std::vector<float>& db, analysis::Harmonics& h, analysis::Bh7Window& window,
                             std::vector<double>& amp)
    {
        if (frames == 0) return;
        analysis::amplitudeSpectrum (frame.data(), n, window, amp);   // first n of the max-size buffer
        for (size_t k = 0; k < amp.size(); ++k)
            db[k] = (float) (20.0 * std::log10 (juce::jmax (amp[k], 1.0e-15)));
        h = analysis::measureHarmonics (amp, n, out.sampleRate, out.toneHz);
    }

    // Under the cache lock (takes the frame lock): this run's frames of each
    // channel, newest first; those not in the cache are copied out.
    void collectFrames (Collected& got) const
    {
        const juce::ScopedLock sl (m_lock);
        got.sampleRate = m_sampleRate;
        got.run = m_run.load();
        const int n = got.n = m_post.n;
        auto& want = got.want;
        auto& count = got.count;
        const Channel* chans[2] = { &m_pre, &m_post };
        for (int c = 0; c < 2; ++c)
        {
            const auto& ch = *chans[c];
            count[(size_t) c] = juce::jmin (ch.frames, K);   // this run's frames only
            for (int i = 0; i < count[(size_t) c]; ++i)
            {
                const auto slot = (size_t) ((ch.lastHead - i + K) % K);
                auto& w = want[(size_t) c][(size_t) i];
                w.seq  = ch.lastSeq[slot];
                w.tone = ch.lastTone[slot];
                const auto* hit = cached (c, w.seq);
                if (hit != nullptr) w.p = hit->p;
                else w.frame.assign (ch.last[slot].begin(), ch.last[slot].begin() + n);
            }
        }
    }

    const ThdnCached* cached (int c, uint64_t seq) const
    {
        for (const auto& e : m_thdnCache[(size_t) c]) if (e.seq == seq) return &e;
        return nullptr;
    }

    // One frame's powers in every band, at its own run's tone.
    void analyseFrame (Wanted& w, int n, double sampleRate, std::vector<double>& amp) const
    {
        analysis::amplitudeSpectrum (w.frame.data(), n, m_analyseWindow, amp);
        ++m_thdnAnalysed;
        for (int b = 0; b < analysis::kNumThdnBands; ++b)
            w.p[(size_t) b] = analysis::thdnPower (amp, n, sampleRate, w.tone,
                                                   analysis::kThdnBands[b].loHz, analysis::kThdnBands[b].hiHz);
    }

    // The cache becomes exactly the wanted frames; THD+N in every band is
    // published with its floor mark, and thdnGeneration() moves if it is
    // from other frames. A pass that a restart overtook publishes nothing;
    // a new run's first reading starts unmarked.
    void publish (const Collected& got) const
    {
        const juce::ScopedLock cl (m_thdnCacheLock);
        if (got.run != m_run.load()) return;
        bool changed = false;
        for (int c = 0; c < 2; ++c)
            changed = publishChannel (c, got.want[(size_t) c], got.count[(size_t) c],
                                      c == 0 ? m_pubPre : m_pubPost) || changed;
        if (! changed) return;
        for (int b = 0; b < analysis::kNumThdnBands; ++b)
            m_floorMark[(size_t) b] = analysis::thdnAtFloor (m_pubPre[(size_t) b], m_pubPost[(size_t) b],
                                                             m_floorMark[(size_t) b]);
        ++m_thdnGen;
    }

    // Under the cache lock: one channel's cache and reading. True if its
    // frames changed.
    bool publishChannel (int c, const WantedFrames& want, int count,
                         std::array<analysis::Thdn, analysis::kNumThdnBands>& dst) const
    {
        auto& cache = m_thdnCache[(size_t) c];
        std::array<ThdnCached, K> next {};
        for (int i = 0; i < count; ++i)
            next[(size_t) i] = { want[(size_t) i].seq, want[(size_t) i].p };
        bool changed = false;
        for (int i = 0; i < K; ++i)
            changed = changed || next[(size_t) i].seq != cache[(size_t) i].seq;
        cache = next;
        for (int b = 0; b < analysis::kNumThdnBands; ++b)
        {
            std::array<analysis::ThdnPower, K> p {};
            for (int i = 0; i < count; ++i) p[(size_t) i] = next[(size_t) i].p[(size_t) b];
            dst[(size_t) b] = analysis::thdnFrom (p.data(), count);
        }
        return changed;
    }

    Channel                  m_pre, m_post;
    std::atomic<int>         m_band { 0 };
    double                   m_sampleRate = 0.0;  // (m_lock)
    double                   m_runToneHz = 0.0;   // the tone of the frames being taken (m_lock)
    uint64_t                 m_frameSeq  = 0;     // frames taken, ever (m_lock)
    std::atomic<uint32_t>    m_run { 0 };         // moves (under both locks) whenever a run restarts
    std::atomic<uint64_t>    m_latestSeq { 0 };   // m_frameSeq, for the worker to look at
    std::atomic<int>         m_pendingN { 0 };    // frame length for the next restart
    double                   m_toneHz = 0.0, m_levelDb = 0.0;
    double                   m_requestedHz = 0.0; // before snapping
    std::atomic<uint32_t>    m_toneRev { 0 };
    std::atomic<bool>        m_measuring { false };
    std::atomic<bool>        m_resetReq  { false };
    std::atomic<uint32_t>    m_gen { 0 };
    mutable std::vector<double> m_snapPre, m_snapPost;   // read() scratch
    mutable analysis::Bh7Window m_readWindow;            // read()'s, as its scratch is
    mutable analysis::Bh7Window m_analyseWindow;         // m_analyseLock: the THD+N pass's
    mutable juce::CriticalSection m_lock;
    // THD+N: the cache of analysed frames and the published result
    // (m_thdnCacheLock, taken before m_lock); analysis one at a time.
    mutable std::array<std::array<ThdnCached, K>, 2> m_thdnCache {};   // Pre, Post
    mutable std::array<analysis::Thdn, analysis::kNumThdnBands> m_pubPre {}, m_pubPost {};
    mutable std::array<bool, analysis::kNumThdnBands> m_floorMark {};   // Post at the floor, per band
    std::function<void()>    m_afterAnalyseForTest;
    mutable juce::CriticalSection m_thdnCacheLock;
    mutable juce::CriticalSection m_analyseLock;
    mutable std::atomic<uint64_t> m_thdnAnalysed { 0 };
    mutable std::atomic<int>      m_workerRanAt { -1 };   // the worker's priority, as it read it
    mutable std::atomic<uint32_t> m_thdnGen { 0 };
    mutable std::atomic<uint64_t> m_thdnInline { 0 };
    std::atomic<bool>        m_background { false };
    std::unique_ptr<Worker>  m_worker;
    mutable juce::CriticalSection m_workerLock;
};

} // namespace scope
