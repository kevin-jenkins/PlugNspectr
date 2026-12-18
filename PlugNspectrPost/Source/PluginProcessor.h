/*
  ==============================================================================
    PlugNspectrPost  –  PluginProcessor.h

    Biltroy Scope's Post role: runs after the plugin under analysis, reads
    the Pre role's audio from the shared segment (SharedMemoryBlock.h),
    compares the two, and sends Pre its test-signal commands.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <functional>
#include <complex>
#include "SharedMemoryBlock.h"   // portable IPC (windows.h / POSIX shm live here)
#include "PnsAnalysis.h"
#include "PnsLagTracker.h"
#include "PnsReferences.h"
#include "PnsNoiseLevel.h"
#include "PnsTransfer.h"
#include "PnsEnvelope.h"
#include "PnsEnvelopeFit.h"
#include "PnsNull.h"
#include "PnsBeforeAfter.h"
#include "PnsInvalidOutput.h"
#include "PnsWakeSemaphore.h"
#include "PnsCpuMeter.h"

#include <cmath>
#include <limits>
#include "PnsHarmonics.h"
#include "PnsImd.h"
#include "PnsSweep.h"
#include "PnsSweepAnalyser.h"

class PlugNspectrPostProcessor  : public juce::AudioProcessor
{
public:
    //==========================================================================
    // FFT parameters (public so the editor can size its arrays)
    static constexpr int kFftOrder    = 11;
    static constexpr int kFftSize     = 1 << kFftOrder;   // 2048
    static constexpr int kNumSpecBins = kFftSize / 2 + 1; // 1025

    // EQ Curve FFT (transfer function H = Post/Pre): selectable, 16k by default
    // (2.9 Hz bins at 48 kHz). Frames overlap by half. Sizes from 4096 are
    // accepted (the tests use them); the editor offers kEqFftSizes.
    static constexpr int kEqFftDefault = 1 << 14;              // 16384
    static constexpr int kEqFftMin = 1 << 12, kEqFftMax = 1 << 16;
    static constexpr int kEqFftSizes[3] = { 1 << 14, 1 << 15, 1 << 16 };

    // Dynamics transfer-curve measurement (output level vs input level), binned
    // over a -60..0 dBFS input range at 0.5 dB resolution.
    // The Dynamics view's range; the engine measures -100..0 (kTransfer*).
    static constexpr float kDynMinDb = -60.0f;
    static constexpr float kDynBinW  = pns::TransferEngine::kBinW;
    static constexpr int   kDynBins  = 121;
    static constexpr float kTransferMinDb = pns::TransferEngine::kMinDb;
    static constexpr float kTransferBinW  = pns::TransferEngine::kBinW;
    static constexpr int   kTransferBins  = pns::TransferEngine::kBins;

    // Attack/release envelope: gain reduction vs time, synchronously averaged
    // over a 1 s level-step cycle (250 bins → 4 ms resolution).
    static constexpr int   kEnvBins  = pns::EnvelopeEngine::kBins;

    //==========================================================================
    // Thread-safe snapshot of the most recent pre + post audio block.
    // Capture ring. This used to be a single latest-block snapshot that the UI
    // polled, which silently dropped every block arriving between polls — at a
    // 512-sample buffer that is ~68% of the audio, so any view deriving time from
    // it ran its timebase ~3x fast, and peak readings missed transients entirely.
    // It is now a ring the consumers drain, so no audio is lost and the timebase
    // is exact at any buffer size.
    static constexpr int kCaptureRingLen = 1 << 16;   // 65536 samples ≈ 1.4 s @48k

    // Per-block RMS levels, published for the dynamics display.
    struct RmsPair
    {
        float preDb   = -90.0f;
        float postDb  = -90.0f;
        bool  preValid = false;  // false when PlugNspectrPre is not connected
    };

    //==========================================================================
    PlugNspectrPostProcessor();
    ~PlugNspectrPostProcessor() override;

    //==========================================================================
    void prepareToPlay   (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    //==========================================================================
    // Biltroy Scope wraps this processor and shows it in its own window.
    bool                        hasEditor()    const override { return false; }
    juce::AudioProcessorEditor* createEditor()       override { return nullptr; }

    //==========================================================================
    const juce::String getName() const override { return JucePlugin_Name; }

    bool   acceptsMidi()           const override { return false; }
    bool   producesMidi()          const override { return false; }
    bool   isMidiEffect()          const override { return false; }
    double getTailLengthSeconds()  const override { return 0.0;   }

    int                getNumPrograms()                              override { return 1;  }
    int                getCurrentProgram()                           override { return 0;  }
    void               setCurrentProgram (int)                       override {}
    const juce::String getProgramName    (int)                       override { return {}; }
    void               changeProgramName (int, const juce::String&)  override {}

    //==========================================================================
    // Saved state (kevin-jenkins/biltroy-bench-backlog#13). The processor saves
    // its own settings (analysis channel, EQ FFT size) and keeps the editor's
    // (tab, tone, view options, frozen curves) as a tree it does not look
    // into, so a project saved or reopened with the editor closed keeps them.
    // The editor pushes its tree with setUiState, and re-reads getUiState when
    // stateGeneration() moves (the host loaded a state). See PnsState.h for
    // the versioning rules. Stimuli are never saved: a reopened project must
    // not start replacing audio by itself.
    // Version 2 (#55) adds the reference curves; a version-1 state loads
    // with none, and lets each tab bring its one old frozen curve in.
    static constexpr int         kStateVersion = 2;
    static constexpr const char* kStateTag     = "PlugNspectrPostState";
    void getStateInformation (juce::MemoryBlock&)    override;
    void setStateInformation (const void*, int)      override;
    juce::ValueTree getUiState() const;
    void setUiState (const juce::ValueTree& ui);
    int  stateGeneration() const { return m_stateGen.load(); }
    // The editor's push: refused (false) if a host load came in since the
    // editor last applied state (generation `gen`), so a stale editor never
    // overwrites it; also false when nothing changed. On a change the host is
    // told the project has unsaved changes.
    bool setUiStateFromEditor (const juce::ValueTree& ui, int gen);

    //==========================================================================
    // Editor API — all called from the message thread at ~30 fps.

    // Drain the capture ring. Copies everything written since `readPos` into
    // outPre/outPost (each kCaptureChannels x n), advances readPos, returns n.
    // Start with readPos = 0.
    //
    // A caller that falls further behind than the ring holds receives only the
    // most recent kCaptureRingLen samples. It can detect that without an extra
    // out-param, because readPos is advanced to the true write position:
    //     const uint64_t before = pos;
    //     const int n = readCaptureSince (pos, ...);
    //     const uint64_t lost = (pos - before) - (uint64_t) n;   // 0 normally
    // Anything deriving time from the stream must add the full (pos - before),
    // not just n, or its timebase compresses permanently after a stall.
    //
    // Lock-free (#139): the audio thread never waits for a reader. A reader
    // that is overtaken while it copies keeps only the samples the writer
    // can't have reached, as if it had fallen behind.
    int readCaptureSince (uint64_t& readPos,
                          juce::AudioBuffer<float>& outPre,
                          juce::AudioBuffer<float>& outPost) const;
    // The ring position just past the last NaN, Inf or runaway sample written
    // (#138), 0 for none: a reader skips a reading whose samples reach past
    // it, whatever pluginOutputInvalid() says by the time it reads.
    uint64_t captureInvalidEnd() const { return m_capInvalidEnd.load (std::memory_order_acquire); }
    // The ring position just past the last block written without (all of)
    // its Pre, 0 for none: the host ran Post before Pre wrote, so Pre there
    // is silence, not Pre's audio. A reader comparing Pre with Post skips a
    // reading that reaches back into it.
    uint64_t capturePreMissingEnd() const { return m_capPreMissingEnd.load (std::memory_order_acquire); }
    // Test seam: run between a read's copy and its check for being overtaken.
    void setCaptureReadPauseForTest (std::function<void()> f) { m_capReadPauseForTest = std::move (f); }

    // The Tone view's read: Pre, Post and - while the channel isn't L+R - Pre's
    // L+R spectrum, the reference that tells "Pre had nothing in this channel"
    // from a real change (#29). All from one moment; returns the channel they
    // were made in (outPreRef is left untouched on L+R).
    int getToneSpectra (std::array<float, kNumSpecBins>& outPre,
                        std::array<float, kNumSpecBins>& outPost,
                        std::array<float, kNumSpecBins>& outPreRef) const;

    // Returns the most recent per-block RMS levels for the dynamics display.
    RmsPair getRms() const;
    // The spectra's lock, so a test can hold it as the editor does (#139).
    const juce::CriticalSection& spectraLockForTest() const { return m_specLock; }
    // Test seam: a channel change finds the spectra's lock busy, as if the
    // editor held it, while frames still publish (#139).
    void setSpectraBusyForTest (bool b) { m_spectraBusyForTest = b; }
    // RMS (dB) of Post's loudest raw channel in the last block, whatever the
    // analysis channel: audio is arriving even when Side, L or R is empty.
    float getPostInputDb() const { return m_postInputDb.load(); }

    //==========================================================================
    // Stereo image analysis — what the plugin does to the stereo field.
    //
    // Per bin we FFT L and R (not Mid/Side) and average three Welch-style terms:
    //     Sll = E|L|²,  Srr = E|R|²,  SlrRe = Re{L·conj(R)}
    // Both displayed curves fall out of those exactly, with no assumption that
    // L and R are level-matched:
    //     correlation = SlrRe / sqrt(Sll·Srr)              (bounded -1..+1)
    //     |M|² = (Sll + Srr + 2·SlrRe)/4                   (mid power)
    //     |S|² = (Sll + Srr - 2·SlrRe)/4                   (side power)
    //     width(dB) = 10·log10(|S|²/|M|²)                  (floored for display)
    // Width says how much side energy there is; correlation says whether it is
    // genuine decorrelation or a phase trick that will collapse in mono. A plain
    // side-level boost moves width but not correlation.
    struct StereoResult
    {
        std::array<float, kNumSpecBins> widthPre {}, widthPost {};   // dB, floored
        std::array<float, kNumSpecBins> corrPre  {}, corrPost  {};   // -1..+1
        std::array<bool,  kNumSpecBins> valid    {};                 // enough energy to trust
        float bbWidthPre = kStereoFloorDb, bbWidthPost = kStereoFloorDb;   // broadband dB
        float bbCorrPre  = 1.0f,           bbCorrPost  = 1.0f;
        float monoLossPre = 0.0f,          monoLossPost = 0.0f;      // dB lost summing to mono
        bool  stereoSource = false;        // false => mono track, curves meaningless
    };
    static constexpr float kStereoFloorDb = -40.0f;   // display floor for width
    // Capture layout: 0 = derived analysis signal, 1 = raw L, 2 = raw R.
    static constexpr int   kCaptureChannels = 3;
    static constexpr int   kCapL = 1, kCapR = 2;

    void getStereo (StereoResult& out) const;
    void resetStereo ();
    // Test seams: the lock a reader takes; a hook the audio thread runs just
    // before it publishes a frame (set it only while no audio runs); the
    // frames published so far.
    const juce::CriticalSection& stereoLockForTest() const { return m_stereoLock; }
    void setStereoBeforePublishForTest (std::function<void()> f) { m_stereoBeforePublishForTest = std::move (f); }
    int  stereoFramesPublishedForTest() const { const juce::ScopedLock sl (m_stereoLock); return m_stPostAccPub.frames; }
    // Editor gates this on tab visibility — it costs four extra FFTs per frame.
    void setStereoActive (bool b) { m_stereoActive.store (b); }

    //==========================================================================
    // Null (difference) measurement (kevin-jenkins/biltroy-bench-backlog#51):
    // Post minus Pre, with Pre delayed by the alignment lag (setAlignLag) and
    // scaled by a fitted gain. Averages while active; the S2 null view gates
    // it on tab visibility, like setStereoActive; turning it on restarts the
    // average. Audio thread only.
    void setNullActive (bool b) { m_nullActive.store (b); }
    bool isNullActive () const  { return m_nullActive.load(); }
    void resetNull ()           { m_null.reset(); }
    void getNull (pns::NullEngine::Result& out) const { m_null.getResult (out); }

    //==========================================================================
    // Exponential sine sweep (backlog #60). While measuring, Pre plays the
    // sweep (withSweepCommand puts it in the command) and the engine records
    // aligned Pre and Post cycle by cycle; analyseSweep reads the latest
    // whole one: the linear response and H2..H7 (pns::SweepResult).
    void  setSweepMeasuring (bool b)   // a new measurement forgets why the last capture gave nothing
    {
        if (! m_sweepMeasuring.exchange (b) && b) m_sweepAnalyser.clearStatus();
    }
    bool  isSweepMeasuring () const  { return m_sweepMeasuring.load(); }
    void  setSweepLength (int index) { m_sweep.setLength (index); }   // into pns::sweep::kLengths
    int   getSweepLength () const    { return m_sweep.length(); }
    void  setSweepLevelDb (float db) { m_sweepLevelDb.store (db); }
    float getSweepLevelDb () const   { return m_sweepLevelDb.load(); }
    // How far the cycle being recorded is (0..1), and how many have finished.
    float    getSweepProgress () const { return m_sweep.progress(); }
    // Pre is playing the sweep the engine records (its length, at this rate):
    // false while another stimulus has the command, or until a new length
    // reaches Pre.
    bool     isSweepRunning () const   { return m_sweepRunning.load(); }
    uint32_t sweepCaptures () const    { return m_sweep.captures(); }
    // On the calling thread, never the audio thread (it runs the FFTs).
    // False if no cycle has finished.
    bool  analyseSweep (pns::SweepResult& out) const { return m_sweep.analyse (out); }
    // `c` as the editor made it, with the sweep in it (its mode, length and
    // level) while the sweep is measuring and `c` asks for no other stimulus.
    // The editor applies it to what it sends; every way the editor stops the
    // stimuli (a load, the transport stopping, closing) also stops this.
    pns::PNS_CmdBlock withSweepCommand (pns::PNS_CmdBlock c) const;
    // Distortion against frequency (THD and H2..H5) from each new capture,
    // analysed on a worker thread once the editor starts it (an analysis
    // takes up to a second). A reader copies the result when its
    // generation moves. Any thread but the audio thread.
    void     startSweepBackground ()                              { m_sweepAnalyser.start(); }
    bool     sweepInBackground () const                           { return m_sweepAnalyser.running(); }
    uint32_t sweepDistortionGeneration () const                   { return m_sweepAnalyser.generation(); }
    void     getSweepDistortion (pns::SweepDistortion& out) const { m_sweepAnalyser.read (out); }
    pns::SweepStatus sweepStatus () const                         { return m_sweepAnalyser.status(); }
    bool     analyseSweepPendingForTest ()                        { return m_sweepAnalyser.analysePending(); }
    // The response at several drive levels (backlog #62). While on, the
    // sweep steps through the levels (withSweepCommand asks Pre for the next
    // one each time a capture is filed) in place of getSweepLevelDb, each
    // capture is filed under the level it was played at, and the THD result
    // keeps what the user's own level gave. Turning it on starts the curves
    // over. The levels are saved with the project; on/off is not, and a
    // project always loads with it off. A channel change starts it over.
    void     setDriveFamilyOn (bool b)                                   { m_sweepAnalyser.setDriveFamilyOn (b); }
    bool     isDriveFamilyOn () const                                    { return m_sweepAnalyser.driveFamilyOn(); }
    bool     setDriveLevels (const std::vector<float>& levelsDb)         { return m_sweepAnalyser.setDriveLevels (levelsDb); }
    std::vector<float> getDriveLevels () const                           { return m_sweepAnalyser.driveLevels(); }
    // The level Pre is asked to play while the family is on: it moves on
    // only when a capture is filed.
    float    getDriveNextLevelDb () const                                { return m_sweepAnalyser.nextDriveLevelDb(); }
    void     clearDriveFamily ()                                         { m_sweepAnalyser.clearDriveFamily(); }
    uint32_t driveFamilyGeneration () const                              { return m_sweepAnalyser.driveGeneration(); }
    void     getDriveFamily (pns::DriveFamilyResult& out) const          { m_sweepAnalyser.readDriveFamily (out); }
    // Listen to the difference (backlog #53): Post's output becomes Post minus
    // aligned, gain-matched Pre (the analysis channel, on every output
    // channel), crossfaded in and out over kListenFadeMs. Level-safe: every
    // edge fades (Listen, tab, window, the first fit, invalid Pre, a lag
    // change, host bypass), the difference is capped at Post's own recent
    // peak, and an offline render never plays it. Only while the null is
    // active; the editor also holds it off until the plugin's delay is known.
    void setNullListen (bool b) { m_nullListen.store (b); }
    bool isNullListening () const { return m_nullListen.load(); }
    static constexpr double kListenFadeMs = 10.0;
    static constexpr double kListenCapReleaseMs = 50.0;   // the "never louder than Post" cap

    // Before/after (backlog #54): while on, Post's output is the aligned Pre
    // ("before": the plugin bypassed) or Post ("after"), switched click-free.
    // With the loudness match on, the louder of the two is turned down by the
    // difference in short-term loudness (3 s, K-weighted), so the comparison
    // is of the sound, not the level. The match is measured all the time on
    // real Pre and held through silence and tails; matched, Before stays
    // silent until there is a match. A lag or channel change waits for Pre to
    // fade out, as it does for the difference. Listening to the difference
    // wins over this, and an offline render never plays it. The match on/off
    // is saved with the project; on/off and the side are not, and a load
    // turns the comparison off and goes back to After.
    void  setBeforeAfterOn (bool b)    { m_baOn.store (b); }
    bool  isBeforeAfterOn () const     { return m_baOn.load(); }
    void  setHearBefore (bool b)       { m_baBefore.store (b); }
    bool  isHearingBefore () const     { return m_baBefore.load(); }
    void  setLoudnessMatchOn (bool b)  { m_baMatch.store (b); }
    bool  isLoudnessMatchOn () const   { return m_baMatch.load(); }
    // How much louder Post is than Pre, dB; false until both have been heard
    // for 3 s above BS.1770's absolute gate.
    bool  getLoudnessMatchDb (float& db) const { db = m_baReadout.load().validDb; return ! std::isnan (db); }
    // The match the gains use, Post minus Pre in dB: the valid one, or after
    // a drop (the plugin's level changed) the last one, so After doesn't jump
    // while a new one is measured. False, with NaN, until a first match.
    // With the match on, the louder side is turned down by it (never up):
    // db > 0 turns After down, db < 0 Before. In force and not valid: a drop.
    bool  getMatchInForceDb (float& db) const { db = m_baReadout.load().inForceDb; return ! std::isnan (db); }
    // Both at once, from one read, so a drop is never seen half-published.
    // Each NaN when there is none.
    void  getMatchReadout (float& validDb, float& inForceDb) const
    {
        const auto r = m_baReadout.load();
        validDb = r.validDb;
        inForceDb = r.inForceDb;
    }
    // The engine, for tests (audio thread's).
    const pns::BeforeAfter& beforeAfterForTest () const { return m_ba; }
    // Test seam: drive the engine directly, no IPC or editor required.
    void injectStereoBlock (const float* preL, const float* preR,
                            const float* postL, const float* postR, int n);

    //==========================================================================
    // Linear measurement — transfer function of the plugin(s) under analysis,
    // estimated as H1 = Sxy / Sxx (cross-spectrum of Pre→Post). Drives the
    // magnitude / phase / group-delay display on the Linear tab.
    struct MeasResult
    {
        std::vector<float> magDb;                // 20·log10|H|, fftSize/2+1 bins
        std::vector<float> phase;                // arg(H), wrapped radians
        std::vector<float> coh;                  // coherence 0..1 (estimate trust)
        int    fftSize        = 0;
        int    frames         = 0;               // averaged frames (0 = no data yet)
        int    latencySamples = 0;               // measured bulk Pre→Post delay, after alignment
        int    alignSamples   = 0;               // delay already removed by alignment (setAlignLag)
        double sampleRate     = 0.0;
    };
    void getMeasurement (MeasResult& out) const;
    void resetMeasurement ();
    // EQ Curve FFT size (power of two, kEqFftMin..kEqFftMax). Message thread;
    // restarts both EQ measurements. The audio thread skips them while it runs.
    void setEqFftSize (int n);
    int  getEqFftSize () const { return m_eqN; }

    // Signal all analysis runs on: 0 = L+R, (L+R)/2;  1 = Side, (L-R)/2;
    // 2 = L only;  3 = R only. (0 and 1 keep their numbers from 1.x.)
    enum ChannelMode { ChanLR = 0, ChanSide = 1, ChanL = 2, ChanR = 3 };
    // A change restarts the averaging engines that read the derived signal,
    // so they never blend two channels' readings.
    void setChannelMode (int m);
    int  getChannelMode () const { return m_channelMode.load(); }

    // Test seam — feed a known Pre/Post pair straight into the measurement
    // accumulator (used by the offline render harness to validate the DSP).
    void injectMeasurementBlock (const float* pre, const float* post, int n);

    //==========================================================================
    // Two-curve EQ measurement — the plugin's full 2x2 response. Pre sends
    // independent noise to L and R (pns::StimStereo); per bin we average the
    // input and output cross-spectral matrices and solve H = Syx · Sxx⁻¹, which
    // gives L→L, R→R and both crosstalk paths at once. The same H in the
    // Mid/Side basis is T·H·T⁻¹ (T = ½[[1,1],[1,-1]]), so one measurement
    // serves both views.
    struct StereoMeasResult
    {
        // Curve 0 = L (or Mid), curve 1 = R (or Side): the response of each
        // output to its own input.
        std::vector<float> magDb[2], phase[2], coh[2];   // fftSize/2+1 bins each
        // Crosstalk: [0] = input 0 into output 1 (L→R, Mid→Side),
        //            [1] = input 1 into output 0 (R→L, Side→Mid). dB re input.
        std::vector<float> xtalkDb[2];
        int    fftSize        = 0;
        int    frames         = 0;
        int    latencySamples = 0;
        int    alignSamples   = 0;
        double sampleRate     = 0.0;
    };
    void getStereoMeasurement (StereoMeasResult& out, bool midSide) const;
    void resetStereoMeasurement ();
    // Gate, like setLinearMeasuring: accumulate only while the two-curve
    // stimulus is armed.
    void setStereoMeasuring (bool b) { m_stereoMeasuring.store (b); }
    // Test seam: time-aligned raw Pre/Post L and R straight into the engine.
    void injectStereoMeasurementBlock (const float* preL, const float* preR,
                                       const float* postL, const float* postR, int n);
    // The inject* seams do the FFTs on the caller's thread; the live path
    // (processBlock, injectProgramBlock) hands frames to the EQ worker. Test
    // seam: wait until it has done all it was given. False on timeout.
    bool waitForEqWorkerForTest (int timeoutMs);
    // Test seam: EQ frames processed on the worker, and on any other thread
    // (the inject* seams; the live path must never add to this one).
    int eqFramesOnWorkerForTest() const { return m_eqFramesOnWorker.load(); }
    // Test seams (#156): run by the worker each time it wakes, before it
    // takes its jobs; set before prepareToPlay starts the worker. And how
    // many times the worker has been woken.
    void setEqWorkerHookForTest (std::function<void()> f)
    {
        jassert (m_eqWorker == nullptr);   // the worker reads it unguarded
        m_eqWorkHookForTest = std::move (f);
    }
    int eqWakePostsForTest() const { return m_eqWake.posts(); }
    int eqFramesElsewhereForTest() const { return m_eqFramesElsewhere.load(); }
    // Test seam: the locks the EQ worker and the UI take; the audio thread never does.
    const juce::CriticalSection& measLockForTest()   const { return m_measLock; }
    const juce::CriticalSection& mimoLockForTest()   const { return m_mimoLock; }
    const juce::CriticalSection& eqWorkLockForTest() const { return m_eqWorkLock; }
    // Test seam: a hook resetStereoMeasurement runs between sizing its new
    // accumulator and swapping it in; the accumulator's bins.
    void setMimoResetPauseForTest (std::function<void()> f) { m_mimoResetPauseForTest = std::move (f); }
    int  mimoBinsForTest() const { const juce::ScopedLock sl (m_mimoLock); return (int) m_mimo.sxx[0][0].size(); }

    //==========================================================================
    // Dynamics transfer curve — output level vs input level, measured by Pre
    // sweeping a tone's level and Post binning Post-RMS against Pre-RMS.
    struct DynResult
    {
        std::array<float, kDynBins> outDb {};   // measured output dB per input bin
        std::array<bool,  kDynBins> valid {};
        double sampleRate = 0.0;
    };
    void getDynamics (DynResult& out) const;   // AllWindows, -60..0 dBFS

    // The whole transfer curve, -100..0 dBFS: every window, and the windows
    // on the ramp's way up and way down apart (PnsTransfer.h).
    using TransferCurve = pns::TransferEngine::Curve;
    static constexpr TransferCurve AllWindows = pns::TransferEngine::AllWindows;
    static constexpr TransferCurve Rising     = pns::TransferEngine::Rising;
    static constexpr TransferCurve Falling    = pns::TransferEngine::Falling;
    struct TransferResult : pns::TransferEngine::Curves { double sampleRate = 0.0; };
    void getTransfer (TransferResult& out) const;
    // The ramp the curves average: the last one Measure sent (peak dBFS).
    // New settings empty the curves only once Measure sends them, so a view
    // reads the curves over this, not over the settings it shows. Message thread.
    std::pair<double, double> rampMeasuredDb() const { return { m_rampAsked.rampStartDb, m_rampAsked.rampEndDb }; }
    void resetDynamics ();
    void injectDynamicsBlock (const float* pre, const float* post, int n);

    //==========================================================================
    // Attack/release envelope — gain reduction (Pre−Post level) vs time, phase-
    // aligned to Pre's level-step cycle and synchronously averaged.
    struct EnvResult
    {
        std::array<float, kEnvBins> grDb  {};   // gain reduction (dB) per time bin
        std::array<bool,  kEnvBins> valid {};
        double sampleRate = 0.0;
    };
    void getEnvelope (EnvResult& out) const;   // the first second, as the view draws it
    // The whole cycle (4 ms bins, however long the step), and how fast the
    // plugin reacted to each of the step's level changes (pns::fitEnvelope).
    // Message thread.
    using EnvelopeCurve = pns::EnvelopeEngine::Curve;
    void getEnvelopeCurve (EnvelopeCurve& out) const;
    pns::EnvelopeFit getEnvelopeFit() const;
    void resetEnvelope ();
    // Straight into the engine, at `period` samples a cycle (0: today's 1 s).
    void injectEnvelopeBlock (const float* pre, const float* post, int n, uint32_t envPosAtStart,
                              uint32_t period = 0);

    //==========================================================================
    // Harmonics: the test tone's spectrum, harmonics and THD+N
    // (pns::HarmonicsEngine, PnsHarmonics.h). The processor feeds it the
    // analysis channel while the tone is on, and passes the sample rate.
    static constexpr int kHarmAvg    = pns::HarmonicsEngine::kAvg;
    static constexpr int kHarmWarmup = pns::HarmonicsEngine::kWarmup;
    using HarmResult = pns::HarmonicsEngine::Result;
    // THD+N band: an index into pns::analysis::kThdnBands. Any thread.
    // Saved with the project (by key).
    void setThdnBand (int index) { m_harm.setBand (index); }
    int  thdnBand() const        { return m_harm.band(); }
    // The tone frequency Pre should play for a requested one: the nearest odd
    // bin of the Harmonics FFT at the current sample rate.
    double harmonicsToneHz (double requestedHz) const { return pns::HarmonicsEngine::toneHz (requestedHz, measSampleRate()); }
    // Editor: what the tone is doing. A change of frequency or level, or the
    // tone starting, restarts the average. Off = hold the last result.
    // Returns the snapped frequency Pre must play (harmonicsToneHz).
    // With a twin tone (shape: pns::ToneShape, backlog #65) the averager runs
    // at the standard's high tone, which Pre snaps the same way
    // (pns::imd::twinTone), and requestedHz is not used. A new shape restarts
    // the average, whatever else changed.
    double setHarmonicsTone (double requestedHz, double levelDb, bool measuring,
                             uint32_t shape = pns::ToneSine)
    {
        const auto* imdStandard = pns::imd::standardFor (shape);
        const uint32_t now = imdStandard != nullptr ? shape : (uint32_t) pns::ToneSine;
        if (m_harmShape.exchange (now) != now) m_harm.reset();
        return m_harm.setTone (imdStandard != nullptr ? imdStandard->highHz : requestedHz,
                               levelDb, measuring, measSampleRate());
    }
    uint32_t harmonicsShape() const { return m_harmShape.load(); }
    bool isHarmonicsMeasuringForTest() const { return m_harm.measuring(); }
    // Intermodulation: the twin tone's products in the Harmonics averages,
    // read by pns::imd::measure. Nothing (no standard) while the shape is the sine.
    using ImdResult = pns::imd::Result;
    void getImd (ImdResult& out) const;
    uint32_t harmonicsGeneration() const   { return m_harm.generation(); }
    uint32_t harmonicsToneRevision() const { return m_harm.toneRevision(); }
    void getHarmonics (HarmResult& out) const { m_harm.read (out, measSampleRate()); }
    // THD+N alone, analysed off the caller's thread once the editor asked
    // for that (startHarmonicsBackground): a copy when its generation moved.
    void     getHarmonicsThdn (HarmResult& out) const { m_harm.readThdn (out); }
    uint32_t harmonicsThdnGeneration() const          { return m_harm.thdnGeneration(); }
    void     startHarmonicsBackground()               { m_harm.startBackground(); }
    bool     harmonicsInBackground() const            { return m_harm.background(); }
    uint64_t thdnInlineForTest() const                { return m_harm.thdnInlineForTest(); }
    pns::HarmonicsEngine& harmonicsEngineForTest()    { return m_harm; }
    uint64_t thdnAnalysedForTest() const { return m_harm.thdnAnalysedForTest(); }
    void resetHarmonics () { m_harm.reset(); }
    // Test seams: feed Pre/Post straight into the averager (ignores the
    // gate); n samples of Pre that never arrived (as analyseBlock on a miss).
    void injectHarmonicsBlock (const float* pre, const float* post, int n) { m_harm.inject (pre, post, n); }
    void injectHarmonicsPreGap (int n) { m_harm.injectPreGap (n); }

    // The plugin's processing cost (#72). Audio thread, before this block's
    // processing: judges the time since Pre's block ended. A Pre that stops
    // stamps nothing new, which the meter doesn't judge.
    void measurePluginTime (const pns::cpu::PostStart& start)
    {
        m_cpuMeter.onPostBlock (m_ipc.readPreEnd(), start);
    }
    pns::cpu::Meter&       cpuMeter()       noexcept { return m_cpuMeter; }
    const pns::cpu::Meter& cpuMeter() const noexcept { return m_cpuMeter; }

    // Returns true if PlugNspectrPre has set a heartbeat within the last 500ms.
    bool isPreActive() const
    {
        if (m_testPreActive) return true;   // forced on by the offline render harness
        if (m_testPreAbsent) return false;  // forced off: a test that must not see a real Pre
        return m_ipc.isPreAlive (pns::kHeartbeatTimeoutMs);
    }

    // Plugin-chain delay (samples) measured by lagTracker(). The
    // measurement engines (EQ curve, Compression, Attack/Release) compare Post
    // against Pre delayed by this much, so a latency-adding chain doesn't read
    // as envelope spikes or a collapsed EQ curve.
    void setAlignLag (int samples) { m_alignLag.store (juce::jlimit (0, kMaxAlignLag, samples)); }
    // Test seam: the next analysed block behaves as if Pre's blocks before it
    // were lost (a sequence gap), so its Pre is not real.
    void missPreBlockForTest() { m_preSeqGap = true; }
    int  getAlignLag () const      { return m_alignLag.load(); }

    // The Post-vs-Pre lag tracker. The processor owns it so the measured lag
    // outlives the editor: closing and reopening the window keeps it. Message
    // thread only, like the editor that drives it.
    pns::LagTracker& lagTracker() { return m_lagTracker; }
    // The TEST tabs' reference curves (#55), saved with the project.
    pns::refs::Store&       references()       noexcept { return m_refs; }
    const pns::refs::Store& references() const noexcept { return m_refs; }

    // True while the host's blocks exceed what Pre can send (pns::kMaxSamples).
    bool isHostBlockTooLarge() const { return m_hostBlockTooLarge.load(); }
    // True while the plugin under test is putting out invalid samples (NaN,
    // Inf, or beyond pns::InvalidOutputWatch::kMaxValid): one within the last
    // kHoldSeconds. The averages and levels leave them out, so readings hold
    // at the last good measurement meanwhile (#138). Any thread.
    bool pluginOutputInvalid() const { return m_invalidOut.recent (m_msClock.load()()); }
    // Test seam: the millisecond clock both sides read (default: JUCE's).
    using MsClock = uint32_t (*)();
    void setMsClockForTest (MsClock c) { m_msClock.store (c != nullptr ? c : &realMsClock); }
    // True when Pre can't be reached because of versions: the link could not
    // be opened, or no Pre is connected while a Pre or Post of another version
    // is running (each version has its own segment name). Probes shared
    // memory: call it from the message thread, not the audio thread.
    bool isVersionClash() const
    {
        return ! m_ipc.isOpen() || (! isPreActive() && pns::isOtherVersionAlive (pns::kHeartbeatTimeoutMs, m_ipc.clockForTest()));
    }
    // True while the two-curve EQ is armed but Pre or Post is on a mono bus,
    // so there is no L/R pair to measure.
    bool isStereoMeasureBlocked() const { return m_stereoMeasBlocked.load(); }

    // True if a second PlugNspectr Pre was turned away in the last second.
    bool isSecondPreActive() const { return m_ipc.isPreConflict (1000u); }
    void setIpcClockForTest (const uint32_t* nowMs) { m_ipc.setClockForTest (nowMs); }   // test seam (#150)
    bool ipcOpenForTest() const { return m_ipc.isOpen(); }   // test seam (#127)

    // Command channel — the editor routes test-stimulus commands to Pre through
    // the processor's IPC segment (same process; mirrors setChannelMode etc.).
    void postCommand (pns::PNS_CmdBlock c)
    {
        if (m_released.load())
        {
            // Released by the host: nothing here measures what Pre would
            // play, so a start goes to Pre as a stop (#127).
            c.testToneActive = 0;
            c.measureActive  = 0;
            c.dynMeasureMode = pns::StimOff;
        }
        if (c.measureActive != 0) setNoiseLevelDb (c.noiseLevelDb);   // a stop (window closed) keeps it
        if (c.dynMeasureMode == pns::StimLevelRamp) setRamp (c);
        if (c.dynMeasureMode == pns::StimLevelStep) setStep (c);
        c.stimulusId = m_stimulusId.load();
        m_lastCommand = c;
        m_ipc.writeCommand (c);
    }
    // The ramp asked for (the command's ramp fields). New settings empty the
    // transfer curves, and blocks Pre played with older ones are not
    // averaged. postCommand sets it whenever the ramp is asked for. Message
    // thread.
    void setRamp (const pns::PNS_CmdBlock& c);
    // The same for the Attack/Release step (the command's step fields): new
    // settings empty the envelope. Message thread.
    void setStep (const pns::PNS_CmdBlock& c);
    // The EQ Curve's noise level, as Pre will play it (clamped the same way).
    // A new level restarts both EQ averages, and blocks at another level are
    // not averaged (pns::NoiseLevelMatch). postCommand sets it only with the
    // noise on, so pausing or closing the window keeps the curve. Message
    // thread.
    void setNoiseLevelDb (double db);
    const pns::PNS_CmdBlock& lastCommandForTest() const { return m_lastCommand; }   // message thread

    // Host transport state — used by the editor to auto-stop a measurement
    // stimulus when playback stops (the test signal replaces your audio, so it
    // shouldn't keep running once you stop the transport). Defaults to "playing"
    // so hosts that don't report a playhead never trigger a false auto-stop.
    bool isTransportPlaying() const { return m_transportPlaying.load(); }
    // True between the host's releaseResources and its next prepareToPlay:
    // the editor disarms every stimulus, and postCommand starts none (#127).
    bool isReleased() const { return m_released.load(); }

    // Gate the Linear (magnitude/phase/group-delay) measurement so it only
    // accumulates while its noise stimulus is armed. Off → the last measured
    // curve is held instead of drifting onto program material (the dynamics
    // engines already gate themselves on Pre's published stimulus mode).
    void setLinearMeasuring (bool b) { m_linearMeasuring.store (b); }

    //==========================================================================
    // Test seam — lets the offline render harness (tools/render-harness) drive
    // the editor with synthetic audio, no DAW or live PlugNspectrPre needed.
    // Unused by the normal plugin runtime.
    void injectTestCapture (const juce::AudioBuffer<float>& pre,
                            const juce::AudioBuffer<float>& post,
                            float preDb, float postDb);
    void setTestPreActive (bool active) { m_testPreActive = active; }
    // Test seam: no Pre, whatever is running on this machine (another
    // session's Pre heartbeats into the same named segment).
    void setTestPreAbsent (bool absent) { m_testPreAbsent = absent; }
    // Runs the full per-block analysis on recorded audio: `pre` as if it came
    // from PlugNspectrPre, `post` as this plugin's input. Any length.
    void injectProgramBlock (const juce::AudioBuffer<float>& pre, juce::AudioBuffer<float>& post);
    // The same with a stimulus Pre reports playing: its mode, its cycle
    // position at pre's first sample (counted on through the call), and the
    // sweep's length.
    struct PreStimulus
    {
        uint32_t mode = pns::StimOff, position = 0, sweepLength = 0;
        double   noiseLevelDb = pns::kNoNoiseDb;   // the noise level Pre reports
        uint32_t stimulusId = 0, cycleLength = 0, riseLength = 0;   // the ramp's (see AudioPayload)
    };
    void injectProgramBlock (const juce::AudioBuffer<float>& pre, juce::AudioBuffer<float>& post,
                             const PreStimulus& stim);
    void setTestTransportPlaying (bool p) { m_transportPlaying.store (p); }


private:
    // Analyses up to kAnaBlock samples of `buffer` against m_preIn from
    // `preOffset`. Larger host blocks are fed through it in pieces.
    void analyseBlock (juce::AudioBuffer<float>& buffer, bool preReady, int preOffset);
    static constexpr int kAnaBlock = 4096;

    // One analysis block's inputs, read once: every stage below must agree.
    struct AnaBlock
    {
        int numCh = 0, numSmp = 0;        // Post
        bool preReady = false;
        int preCh = 0, preSmp = 0, preOffset = 0;
        const float* preRaw0 = nullptr;   // Pre's raw L/R from preOffset (R = L if mono)
        const float* preRaw1 = nullptr;
        int mode = 0, alignLag = 0;       // the analysis channel and lag in force
    };
    // analyseBlock's stages, in order (audio thread).
    AnaBlock anaBlockInputs (const juce::AudioBuffer<float>&, bool preReady, int preOffset);
    void holdModeWhileListening (AnaBlock&);
    void dropSpectraOnChannelChange (int mode);
    void deriveAnalysisChannel (const juce::AudioBuffer<float>&, const AnaBlock&);
    void writeCaptureBlock (const juce::AudioBuffer<float>&, const AnaBlock&);
    void pushHarmonicsBlock (const AnaBlock&);
    void alignPreBlock (const AnaBlock&);
    void runNullBlock (const AnaBlock&);
    void measureBeforeAfter (const juce::AudioBuffer<float>&, const AnaBlock&);
    void playBeforeAfter (juce::AudioBuffer<float>&, const AnaBlock&);
    void pushPreMeasurements (const juce::AudioBuffer<float>&, const AnaBlock&);
    void pushDynamicsBlock (const AnaBlock&, int measN);
    void pushSweepBlock (const AnaBlock&);
    void updateBlockRms (const AnaBlock&);
    void updatePostInputLevel (const juce::AudioBuffer<float>&, const AnaBlock&);
    void playDifference (juce::AudioBuffer<float>&, const AnaBlock&);
    float listenSample (const juce::AudioBuffer<float>&, int i, float mixTo, float gateTo,
                        float step, float rel, float rise);

    //==========================================================================
    pns::Transport     m_ipc;      // single cross-platform IPC segment
    pns::cpu::Meter    m_cpuMeter;   // the plugin's processing cost (#72)
    pns::AudioPayload  m_preIn;    // last Pre block, copied out under the seqlock
    uint32_t           m_preSeq = 0;   // its sequence number: unchanged = no new block
    bool               m_preSeqValid = false;

    // A single-producer ring (#139): the audio thread writes, readers copy
    // without a lock. A write first raises m_capReserve to where it will end,
    // then writes, then publishes m_capWritePos; a reader that finds
    // m_capReserve moved past what it copied knows which samples may have
    // been overwritten under it, and drops them.
    // kCaptureChannels x kCaptureRingLen, sized once at construction (a
    // reader may run any time): 0 = derived analysis signal, 1 = L, 2 = R.
    juce::AudioBuffer<float>      m_capRingPre, m_capRingPost;
    std::atomic<uint64_t>         m_capInvalidEnd { 0 };   // see captureInvalidEnd()
    std::atomic<uint64_t>         m_capPreMissingEnd { 0 };   // see capturePreMissingEnd()
    std::atomic<uint64_t>         m_capWritePos { 0 };   // monotonic, never wraps: written up to
    std::atomic<uint64_t>         m_capReserve  { 0 };   // being written up to
    std::atomic<uint32_t>         m_capEpoch    { 0 };   // moved by each reset (prepareToPlay)
    static constexpr int          kCaptureReadTries = 4; // a read overtaken whole tries again this often
    std::function<void()>         m_capReadPauseForTest;

    // Append one block to the ring (wraps internally). Pre is zero-filled beyond
    // preN so Pre and Post stay time-aligned when Pre is absent or short.
    void writeCaptureRing (const float* postDerived, const float* postL, const float* postR,
                           const float* preDerived,  const float* preL,  const float* preR,
                           int n, int preN);
    void copyCapture (uint64_t from, int n, juce::AudioBuffer<float>& outPre,
                      juce::AudioBuffer<float>& outPost) const;
    // One attempt at a read: -1 if the writer overtook all of it (readPos
    // untouched), else what readCaptureSince returns.
    int tryReadCapture (uint64_t& readPos, juce::AudioBuffer<float>& outPre,
                        juce::AudioBuffer<float>& outPost) const;
    bool                          m_testPreActive = false;   // forced by render harness
    bool                          m_testPreAbsent = false;   // forced off by tests
    std::atomic<bool>             m_transportPlaying { true };
    bool                          m_baWasPlaying = true;   // audio thread: the transport, as measureBeforeAfter last saw it
    std::atomic<bool>             m_released { false };   // see isReleased
    std::atomic<bool>             m_linearMeasuring  { false };
    std::atomic<bool>             m_hostBlockTooLarge { false };
    pns::InvalidOutputWatch       m_invalidOut;   // push: audio thread
    static uint32_t               realMsClock() { return juce::Time::getMillisecondCounter(); }
    std::atomic<MsClock>          m_msClock { &realMsClock };
    // The plugin's own output, a whole host block, before anything here
    // writes to it. Audio thread.
    void watchPluginOutput (const juce::AudioBuffer<float>& b)
    {
        const MsClock clock = m_msClock.load();
        m_invalidOut.push (b.getArrayOfReadPointers(), b.getNumChannels(), b.getNumSamples(), [clock] { return clock(); });
    }

    // L/R/Mid/Side channel selection + derived per-block analysis signals.
    std::atomic<int>                       m_channelMode { 0 };

    // Saved state: the editor's part (see setUiState) and a count of loads.
    mutable juce::CriticalSection          m_stateLock;
    juce::ValueTree                        m_uiState { "UI" };
    std::atomic<int>                       m_stateGen { 0 };
    std::array<float, kAnaBlock>           m_anaPre  {};
    std::array<float, kAnaBlock>           m_anaPreRef {};   // Pre's L+R, while the channel isn't L+R
    std::array<float, kAnaBlock>           m_anaPost {};

    // Pre delayed by m_alignLag, for the measurement engines. The ring runs
    // on Post's clock (Pre is zero-filled when absent) so the delay holds.
    static constexpr int kAlignRingLen = 1 << 16;   // 341 ms at 192 kHz
    static constexpr int kMaxAlignLag  = kAlignRingLen - kAnaBlock - 1;
    std::vector<float>                     m_alignRing = std::vector<float> ((size_t) kAlignRingLen, 0.0f);
    uint64_t                               m_alignWrite = 0;
    std::array<float, kAnaBlock>           m_anaPreAligned {};
    std::atomic<int>                       m_alignLag { 0 };
    pns::LagTracker                        m_lagTracker;   // used from the message thread only (lagTracker()); its estimates run on its own worker
    pns::refs::Store                       m_refs;

    // Null measurement, fed from m_anaPreAligned and m_anaPost.
    pns::NullEngine                        m_null;
    std::atomic<bool>                      m_nullActive { false };
    std::array<float, kAnaBlock>           m_anaNull {};
    bool                                   m_nullWasActive = false;   // audio thread

    // Exponential sine sweep, fed from m_anaPreAligned and m_anaPost.
    pns::SweepEngine                       m_sweep;
    std::atomic<bool>                      m_sweepMeasuring { false };
    std::atomic<float>                     m_sweepLevelDb { pns::sweep::kDefaultLevelDb };
    std::atomic<bool>                      m_sweepRunning { false };
    pns::SweepAnalyser                     m_sweepAnalyser { m_sweep };   // after m_sweep: stops first
    pns::PNS_CmdBlock                      m_lastCommand;              // message thread
    std::atomic<double>                    m_noiseLevelDb { pns::kNoiseLevelDefaultDb };   // asked for
    std::atomic<uint32_t>                  m_noiseLevelGen { 0 };      // bumped on a new level
    uint32_t                               m_noiseLevelSeen = 0;       // audio thread
    pns::NoiseLevelMatch                   m_noiseMatch;               // audio thread
    int                                    m_nullMode = -1;           // audio thread
    std::atomic<bool>                      m_nullListen { false };
    pns::BeforeAfter                       m_ba;             // audio thread
    std::array<uint8_t, kAnaBlock>         m_baReal {}, m_baGateOk {};
    std::atomic<bool>                      m_baOn { false }, m_baBefore { false }, m_baMatch { true };
    struct BaReadout { float validDb, inForceDb; };   // NaN: none
    static constexpr BaReadout kNoMatch { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN() };
    std::atomic<BaReadout>                 m_baReadout { kNoMatch };   // one atomic: the two never tear
    static_assert (std::atomic<BaReadout>::is_always_lock_free);
    float                                  m_listenMix  = 0.0f;       // audio thread: 0 Post .. 1 difference
    float                                  m_listenGate = 0.0f;       // audio thread: difference real (NullEngine::push)
    float                                  m_listenCap  = 1.0f;       // audio thread: the level cap's gain
    float                                  m_listenEnvPost = 0.0f, m_listenEnvDiff = 0.0f;
    bool                                   m_nullLive = false;        // audio thread: the last push's difference is real
    int                                    m_appliedMode = -1;        // audio thread: channel mode in use
    int                                    m_appliedLag  = 0;         // audio thread: alignment lag in use
    bool                                   m_listenHold  = false;     // audio thread: a mode/lag change waits for the fade
    // Ranges of align-ring positions (m_alignWrite timeline) that are not
    // real, current Pre: zero-filled for a missed Pre block, or written
    // under another channel mode. Positions below 0 (before the first write
    // since prepare) are never real. Kept as ranges, not a high-water mark,
    // so the real Pre still in the ring ahead of a gap stays real, and the
    // listen gate can see a gap coming `alignLag` samples before it plays.
    // Few at once (a range is dropped once no allowed lag can read it, about
    // 1.3 s at 48 kHz, since a lag increase reads back); when full, the last
    // one grows to cover the new one, which only marks more as stale. Audio
    // thread.
    struct StaleRange { int64_t from, until; };
    static constexpr int kMaxStaleRanges = 8;
    std::array<StaleRange, kMaxStaleRanges> m_stale {};
    int                                    m_staleCount = 0;
    void markStale (int64_t from, int64_t until) noexcept;
    void dropStaleBefore (int64_t pos) noexcept;
    bool isStale (int64_t pos) const noexcept;
    bool staleWithin (int64_t from, int64_t until) const noexcept;
    bool alignedRealFlags (int numSmp, int alignLag, uint8_t* real, uint8_t* gateOk) const noexcept;
    std::array<uint8_t, kAnaBlock>         m_anaReal {};     // per sample: aligned Pre is real
    std::array<uint8_t, kAnaBlock>         m_anaGateOk {};   // per sample: no stale Pre within a fade ahead
    bool                                   m_preSeqGap = false;   // audio thread: set in processBlock, taken in analyseBlock

    //==========================================================================
    // FFT
    juce::dsp::FFT                       m_fft    { kFftOrder };
    juce::dsp::WindowingFunction<float>  m_window { (size_t) kFftSize,
                                         juce::dsp::WindowingFunction<float>::hann };

    std::array<float, kFftSize>          m_postAccum {};
    std::array<float, kFftSize>          m_preAccum  {};
    int                                  m_postAccumPos = 0;
    int                                  m_preAccumPos  = 0;
    std::array<float, kFftSize>          m_preRefAccum {};
    int                                  m_preRefAccumPos = 0;
    std::array<float, 2 * kFftSize>      m_fftWorkBuf {};

    std::array<float, kNumSpecBins>      m_postSpectrum {};
    std::array<float, kNumSpecBins>      m_preSpectrum  {};
    std::array<float, kNumSpecBins>      m_preRefSpectrum {};
    std::atomic<float>                   m_postInputDb { -120.0f };
    int                                  m_specMode = ChanLR;   // channel the spectra hold; written under m_specLock
    bool                                 m_specChangePending = false;   // audio thread only: a channel change waits for the lock
    bool                                 m_spectraBusyForTest = false;
    mutable juce::CriticalSection        m_specLock;

    //==========================================================================
    // Stereo engine — L/R frames → averaged power + cross terms (see StereoResult).
    // Reuses m_fft/m_window (same 2048 frame as the spectrum) so the Stereo tab's
    // X axis and update rate match the Spectrum tab. Gated by m_stereoActive.
    std::atomic<bool>                    m_stereoActive { false };
    // False when the track is mono (L == R by construction) — the view says so
    // rather than drawing a floored width curve and a flat +1 correlation.
    std::atomic<bool>                    m_stereoSource { false };

    // Pre and Post arrive in separate blocks of differing length, so each pair
    // needs its own frame position (mirrors m_pre/m_postAccumPos above).
    std::array<float, kFftSize>          m_stPreL {},  m_stPreR {};
    std::array<float, kFftSize>          m_stPostL {}, m_stPostR {};
    int                                  m_stPrePos = 0, m_stPostPos = 0;
    // Two work buffers: L and R of one signal must be transformed and held
    // together to form the cross term.
    std::array<float, 2 * kFftSize>      m_stWorkA {}, m_stWorkB {};

    struct StereoAccum
    {
        std::array<double, kNumSpecBins> sll {}, srr {}, slrRe {};
        int frames = 0;
    };
    StereoAccum                          m_stPreAcc, m_stPostAcc;         // audio thread only
    StereoAccum                          m_stPreAccPub, m_stPostAccPub;   // m_stereoLock: as last published

    // Broadband (time-domain) sums for the correlation / mono-loss readouts.
    struct StereoBroadband { double ll = 0.0, rr = 0.0, lr = 0.0; };
    // Accumulated on the audio thread (private), then published as a consistent
    // triple under m_stereoLock when a frame completes. Correlation needs all
    // three to come from the same moment, so they cannot be separate atomics.
    StereoBroadband                      m_stBbPreLive,  m_stBbPostLive;   // audio thread only
    StereoBroadband                      m_stBbPre,      m_stBbPost;       // m_stereoLock
    // The audio thread only try-locks it to publish (#139): a frame finished
    // while a reader holds it is published with the next one instead.
    mutable juce::CriticalSection        m_stereoLock;
    // Moved by resetStereo (under the lock). The audio thread clears what it
    // has accumulated when it sees a new one, and never publishes sums begun
    // before the generation now current.
    std::atomic<uint32_t>                m_stGen { 0 };
    uint32_t                             m_stGenSeen = 0;   // audio thread only
    std::function<void()>                m_stereoBeforePublishForTest;

    // Transforms one L/R pair into the accumulator (called when a frame fills).
    void accumulateStereoFrame (const std::array<float, kFftSize>& l,
                                const std::array<float, kFftSize>& r,
                                StereoAccum& acc, StereoAccum& accPub,
                                const StereoBroadband& bbLive, StereoBroadband& bbPub);
    void pushStereoSamples (const float* l, const float* r, int n,
                            std::array<float, kFftSize>& accumL,
                            std::array<float, kFftSize>& accumR,
                            int& pos, StereoAccum& acc, StereoAccum& accPub,
                            StereoBroadband& bbLive, StereoBroadband& bbPub);
    void restartStereoIfReset();   // audio thread

    //==========================================================================
    // (The EQ engine itself, m_eqFft and friends, is sized by setEqFftSize.)

    // EQ Curve FFT, sized by setEqFftSize; everything below sized to match.
    // Resizing holds m_eqResizeLock; the audio thread only try-locks it and
    // skips the EQ engines for that block (the measurement restarts anyway).
    std::atomic<int>                     m_eqN { 0 };   // written under every EQ lock; read without one by the UI and the state
    std::unique_ptr<juce::dsp::FFT>      m_eqFft;
    std::unique_ptr<juce::dsp::WindowingFunction<float>> m_eqWindow;
    juce::SpinLock                       m_eqResizeLock;
    int eqBins() const { return m_eqN / 2 + 1; }

    // EQ worker. At 32k-64k one frame's FFTs take milliseconds, more than a
    // small host buffer leaves, so the audio thread only gathers samples and
    // hands each finished frame over (one slot per engine; a frame arriving
    // while the slot is full is dropped). The worker holds m_eqWorkLock while
    // it processes; setEqFftSize takes it to resize between frames.
    struct EqWorker : juce::Thread
    {
        explicit EqWorker (PlugNspectrPostProcessor& p) : juce::Thread ("PnsEqWorker"), m_p (p) {}
        void run() override;
        PlugNspectrPostProcessor& m_p;
    };
    std::unique_ptr<EqWorker>            m_eqWorker;
    // The audio thread sets a job's ready flag and posts this; a post never
    // blocks (#156: juce::WaitableEvent::signal locks a mutex).
    pns::WakeSemaphore                   m_eqWake;
    std::function<void()>                m_eqWorkHookForTest;   // set before prepareToPlay
    juce::CriticalSection                m_eqWorkLock;
    std::vector<float>                   m_eqJobMono[2], m_eqJobSt[4];   // m_eqN each
    std::atomic<bool>                    m_eqJobMonoReady { false }, m_eqJobStReady { false };
    uint32_t                             m_eqJobMonoGen = 0, m_eqJobStGen = 0;
    // Bumped by a reset or resize: the audio thread restarts its frame and
    // the worker drops frames gathered before it.
    std::atomic<uint32_t>                m_measGen { 0 }, m_mimoGen { 0 };
    uint32_t                             m_measSeenGen = 0, m_mimoSeenGen = 0;   // audio thread
    void runEqJobs();
    std::atomic<int>                     m_eqFramesOnWorker { 0 }, m_eqFramesElsewhere { 0 };
    void countEqFrame() { if (m_eqWorker != nullptr && juce::Thread::getCurrentThread() == m_eqWorker.get())
                              ++m_eqFramesOnWorker; else ++m_eqFramesElsewhere; }

    std::vector<float>                   m_measPreAccum, m_measPostAccum;   // m_eqN
    int                                  m_measPos = 0;
    std::vector<float>                   m_measPreFft, m_measPostFft;       // 2·m_eqN

    // Exponentially-averaged cross/auto spectra (double for numeric headroom).
    std::vector<double>                  m_Sxx;     // |Pre|²             (eqBins)
    std::vector<double>                  m_Syy;     // |Post|²
    std::vector<double>                  m_SxyRe;   // Re{conj(Pre)·Post}
    std::vector<double>                  m_SxyIm;   // Im{conj(Pre)·Post}
    // getMeasurement's snapshot (message thread only), so the maths runs
    // outside m_measLock instead of making the audio thread wait for it. On
    // the heap: the processor is already large, and tests / the harness hold
    // one on the stack.
    mutable std::vector<double> m_snapSxx, m_snapSyy, m_snapSxyRe, m_snapSxyIm;
    int                                  m_measFrames = 0;
    std::atomic<double>                  m_measSampleRate { 0.0 };   // prepareToPlay; read on every thread
    mutable juce::CriticalSection        m_measLock;

    // Bulk Pre→Post latency (samples), estimated from the cross-spectrum so the
    // Linear view can de-rotate the pure-delay phase ramp.
    std::vector<float>                   m_measIfft;   // 2·m_eqN
    int                                  m_latencySamples = 0;

    // Pushes a block of time-aligned Pre/Post samples through the framed FFT,
    // accumulating the cross-spectrum once per full frame.
    // inlineFft: do the FFTs here (test seams) instead of on the EQ worker.
    void pushMeasurementSamples (const float* pre, const float* post, int n, bool inlineFft, uint32_t gen);
    void processMeasurementFrame (const float* pre, const float* post, uint32_t gen);

    // PHAT-weighted cross-spectrum → impulse response; its peak is the bulk
    // delay. Called under m_measLock from pushMeasurementSamples.
    void computeLatency();
    // The same for any cross-spectrum (uses m_eqFft and m_measIfft).
    // peakOut, if given, gets the correlation peak's height, to compare paths.
    int  phatLatency (const double* re, const double* im, float* peakOut = nullptr);

    //==========================================================================
    // Two-curve (2x2) measurement engine — see StereoMeasResult.
    std::atomic<bool>                    m_stereoMeasuring { false };
    std::atomic<bool>                    m_stereoMeasBlocked { false };
    // Raw Pre L/R delayed by m_alignLag, like m_alignRing for the derived signal.
    std::vector<float>                   m_alignRingL = std::vector<float> ((size_t) kAlignRingLen, 0.0f);
    std::vector<float>                   m_alignRingR = std::vector<float> ((size_t) kAlignRingLen, 0.0f);
    // On the heap like the rings: the processor is already large, and tests
    // and the harness hold one on the stack.
    std::vector<float>                   m_anaPreAlignedL = std::vector<float> ((size_t) kAnaBlock, 0.0f);
    std::vector<float>                   m_anaPreAlignedR = std::vector<float> ((size_t) kAnaBlock, 0.0f);

    std::vector<float>                   m_mimoAcc[4];          // pre L, pre R, post L, post R (m_eqN)
    std::vector<float>                   m_mimoFft[4];          // their FFT work buffers (2·m_eqN)
    int                                  m_mimoPos = 0;
    // Averaged spectral matrices, per bin (double, exponential like m_Sxx):
    //   sxx[i][j] = E[X_i·conj(X_j)]  inputs;  syx[i][j] = E[Y_i·conj(X_j)];
    //   syy[i][j] = E[Y_i·conj(Y_j)]  outputs (for coherence).
    struct MimoAccum
    {
        std::vector<std::complex<double>> sxx[2][2], syx[2][2], syy[2][2];
        MimoAccum (int bins = 0);
    };
    MimoAccum                            m_mimo;
    mutable MimoAccum                    m_mimoSnap;            // getStereoMeasurement scratch
    int                                  m_mimoFrames = 0;
    int                                  m_mimoLatency = 0;
    std::vector<double>                  m_mimoLatRe, m_mimoLatIm;   // latency scratch (eqBins)
    mutable juce::CriticalSection        m_mimoLock;
    std::function<void()>                m_mimoResetPauseForTest;

    void pushStereoMeasurementSamples (const float* preL, const float* preR,
                                       const float* postL, const float* postR, int n, bool inlineFft, uint32_t gen);
    void processStereoFrame (const float* const* frame, uint32_t gen);

    //==========================================================================
    // Dynamics transfer-curve engine (PnsTransfer.h).
    pns::TransferEngine                  m_transfer;
    pns::PNS_CmdBlock                    m_rampAsked;                // message thread
    std::atomic<uint32_t>                m_stimulusId { 0 };         // bumped on new ramp or step settings
    uint32_t                             m_stimulusSeen = 0;         // audio thread
    bool                                 m_rampPlaying = false;      // audio thread: Pre played the ramp last block
    pns::NoiseLevelMatch                 m_rampMatch;                // the same wait, for the ramp's settings

    //==========================================================================
    // Attack/release envelope engine (PnsEnvelope.h).
    pns::EnvelopeEngine                  m_envelope;
    pns::PNS_CmdBlock                    m_stepAsked;                // message thread
    std::atomic<double>                  m_stepToneHz { pns::StepShape {}.toneHz };   // its tone, for the audio thread
    uint32_t                             m_stepSeen = 0;             // audio thread
    bool                                 m_stepPlaying = false;      // audio thread
    pns::NoiseLevelMatch                 m_stepMatch;                // the same wait, for the step's settings

    //==========================================================================
    pns::HarmonicsEngine                 m_harm;
    std::atomic<uint32_t>                m_harmShape { pns::ToneSine };   // what the averages hold (ToneShape)
    // The rate the engines measure at: prepareToPlay's, else the host's.
    double measSampleRate() const { const double r = m_measSampleRate.load(); return r > 0.0 ? r : getSampleRate(); }

    void pushSamplesToAccum (const float* src, int count,
                             std::array<float, kFftSize>& accum,
                             int& pos,
                             std::array<float, kNumSpecBins>& outSpectrum);

    //==========================================================================
    // RMS (dynamics display). Both levels in one word, so the audio thread
    // publishes them without a lock and a reader never sees two blocks
    // mixed (#139). A missing Pre is stored as a NaN level.
    static uint64_t packRms (const RmsPair& r) noexcept;
    static RmsPair  unpackRms (uint64_t bits) noexcept;
    void            publishRms (const RmsPair& r) noexcept { m_lastRms.store (packRms (r), std::memory_order_relaxed); }
    std::atomic<uint64_t> m_lastRms { packRms ({}) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlugNspectrPostProcessor)
};
