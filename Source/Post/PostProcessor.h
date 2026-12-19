/*
  ==============================================================================
    Biltroy Scope  –  PostProcessor.h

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
#include "Transport/SharedMemoryBlock.h"   // portable IPC (windows.h / POSIX shm live here)
#include "Engines/Analysis.h"
#include "Engines/LagTracker.h"
#include "References.h"
#include "Engines/NoiseLevel.h"
#include "Engines/Transfer.h"
#include "Engines/Envelope.h"
#include "Engines/EnvelopeFit.h"
#include "Engines/Null.h"
#include "Engines/BeforeAfter.h"
#include "Dsp/InvalidOutput.h"
#include "Dsp/CaptureRing.h"
#include "Engines/ToneSpectrum.h"
#include "Dsp/ChannelSilence.h"
#include "Dsp/AlignRing.h"
#include "PostState.h"
#include "Engines/StereoImage.h"
#include "Engines/Listen.h"
#include "StimulusRequests.h"
#include "Engines/EqFrame.h"
#include "Engines/EqWorker.h"
#include "Engines/EqMono.h"
#include "Engines/EqStereo.h"
#include "Transport/WakeSemaphore.h"
#include "CpuMeter.h"

#include <cmath>
#include <limits>
#include "Engines/Harmonics.h"
#include "Engines/Imd.h"
#include "Engines/Sweep.h"
#include "Engines/SweepAnalyser.h"

class PostProcessor  : public juce::AudioProcessor
{
public:
    //==========================================================================
    // FFT parameters (public so the editor can size its arrays)
    static constexpr int kFftOrder    = 11;
    static constexpr int kFftSize     = 1 << kFftOrder;   // 2048
    static constexpr int kNumSpecBins = kFftSize / 2 + 1; // 1025
    static_assert (kFftSize == scope::ToneSpectrum::kSize, "the Tone spectra are kNumSpecBins wide");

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
    static constexpr float kDynBinW  = scope::TransferEngine::kBinW;
    static constexpr int   kDynBins  = 121;
    static constexpr float kTransferMinDb = scope::TransferEngine::kMinDb;
    static constexpr float kTransferBinW  = scope::TransferEngine::kBinW;
    static constexpr int   kTransferBins  = scope::TransferEngine::kBins;

    // Attack/release envelope: gain reduction vs time, synchronously averaged
    // over a 1 s level-step cycle (250 bins → 4 ms resolution).
    static constexpr int   kEnvBins  = scope::EnvelopeEngine::kBins;

    //==========================================================================
    // The capture ring the views drain (CaptureRing.h).
    static constexpr int kCaptureRingLen = scope::CaptureRing::kLen;

    // Per-block RMS levels, published for the dynamics display.
    struct RmsPair
    {
        float preDb   = -90.0f;
        float postDb  = -90.0f;
        bool  preValid = false;  // false when Pre is not connected
    };

    //==========================================================================
    PostProcessor();
    ~PostProcessor() override;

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
    // Saved state. The processor saves
    // its own settings (analysis channel, EQ FFT size) and keeps the editor's
    // (tab, tone, view options, frozen curves) as a tree it does not look
    // into, so a project saved or reopened with the editor closed keeps them.
    // The editor pushes its tree with setUiState, and re-reads getUiState when
    // stateGeneration() moves (the host loaded a state). See State.h for
    // the versioning rules. Stimuli are never saved: a reopened project must
    // not start replacing audio by itself.
    // Version 2 adds the reference curves; a version-1 state loads
    // with none, and lets each tab bring its one old frozen curve in.
    // Version 3: Match starts off, so its saved value is a choice; an older
    // state's (on unless turned off) is ignored.
    static constexpr int         kStateVersion = 3;
    static constexpr const char* kStateTag     = "PlugNspectrPostState";
    void getStateInformation (juce::MemoryBlock&)    override;
    void setStateInformation (const void*, int)      override;
    juce::ValueTree getUiState() const;
    void setUiState (const juce::ValueTree& ui);
    int  stateGeneration() const { return m_uiState.generation(); }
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
    // Lock-free: the audio thread never waits for a reader. A reader
    // that is overtaken while it copies keeps only the samples the writer
    // can't have reached, as if it had fallen behind.
    int readCaptureSince (uint64_t& readPos,
                          juce::AudioBuffer<float>& outPre,
                          juce::AudioBuffer<float>& outPost) const
    {
        return m_capture.read (readPos, outPre, outPost);
    }
    // The ring position just past the last NaN, Inf or runaway sample written,
    // 0 for none: a reader skips a reading whose samples reach past
    // it, whatever pluginOutputInvalid() says by the time it reads.
    uint64_t captureInvalidEnd() const { return m_capture.invalidEnd(); }
    // Test seam: run between a read's copy and its check for being overtaken.
    void setCaptureReadPauseForTest (std::function<void()> f) { m_capture.setReadPauseForTest (std::move (f)); }

    // The Tone view's read: Pre, Post and - while the channel isn't L+R - Pre's
    // L+R spectrum, the reference that tells "Pre had nothing in this channel"
    // from a real change. All from one moment; returns the channel they
    // were made in (outPreRef is left untouched on L+R).
    int getToneSpectra (std::array<float, kNumSpecBins>& outPre,
                        std::array<float, kNumSpecBins>& outPost,
                        std::array<float, kNumSpecBins>& outPreRef) const;

    // Returns the most recent per-block RMS levels for the dynamics display.
    RmsPair getRms() const;
    // The spectra's lock, so a test can hold it as the editor does.
    const juce::CriticalSection& spectraLockForTest() const { return m_tone.lockForTest(); }
    // Test seam: a channel change finds the spectra's lock busy, as if the
    // editor held it, while frames still publish.
    void setSpectraBusyForTest (bool b) { m_tone.setBusyForTest (b); }
    // RMS (dB) of Post's loudest raw channel in the last block, whatever the
    // analysis channel: audio is arriving even when Side, L or R is empty.
    float getPostInputDb() const { return m_postInputDb.load(); }
    // The chosen channel (Side, L or R) has been silent on the track for a
    // second while it has audio: a mono track on Side, or a hard-panned one on
    // the empty side (ChannelSilence.h). Only for the channel chosen
    // now: a change clears it, whether or not audio is being analysed. Every
    // tab waiting for audio says so.
    bool isChannelSilent() const { return m_silentChannel.load() == getChannelMode(); }

    //==========================================================================
    // Stereo image analysis — what the plugin does to the stereo field
    // (StereoImage.h).
    using StereoResult = scope::StereoImage::Result;
    static constexpr float kStereoFloorDb = scope::StereoImage::kFloorDb;   // display floor for width
    static_assert (kFftSize == scope::StereoImage::kSize, "the Stereo tab's bins are the Tone tab's");
    // Capture layout: 0 = derived analysis signal, 1 = raw L, 2 = raw R.
    static constexpr int   kCaptureChannels = scope::CaptureRing::kChannels;
    static constexpr int   kCapL = scope::CaptureRing::kL, kCapR = scope::CaptureRing::kR;

    void getStereo (StereoResult& out) const;
    void resetStereo ();
    // Test seams: the lock a reader takes; a hook the audio thread runs just
    // before it publishes a frame (set it only while no audio runs); the
    // frames published so far.
    const juce::CriticalSection& stereoLockForTest() const { return m_stereo.lockForTest(); }
    void setStereoBeforePublishForTest (std::function<void()> f) { m_stereo.setBeforePublishForTest (std::move (f)); }
    int  stereoFramesPublishedForTest() const { return m_stereo.framesPublishedForTest(); }
    // Editor gates this on tab visibility — it costs four extra FFTs per frame.
    void setStereoActive (bool b) { m_stereoActive.store (b); }

    //==========================================================================
    // Null (difference) measurement:
    // Post minus Pre, with Pre delayed by the alignment lag (setAlignLag) and
    // scaled by a fitted gain. Averages while active; the S2 null view gates
    // it on tab visibility, like setStereoActive; turning it on restarts the
    // average. Audio thread only.
    void setNullActive (bool b) { m_nullActive.store (b); }
    bool isNullActive () const  { return m_nullActive.load(); }
    void resetNull ()           { m_null.reset(); }
    void getNull (scope::NullEngine::Result& out) const { m_null.getResult (out); }

    //==========================================================================
    // Exponential sine sweep. While measuring, Pre plays the
    // sweep (withSweepCommand puts it in the command) and the engine records
    // aligned Pre and Post cycle by cycle; analyseSweep reads the latest
    // whole one: the linear response and H2..H7 (scope::SweepResult).
    void  setSweepMeasuring (bool b)   // a new measurement forgets why the last capture gave nothing
    {
        if (! m_sweepMeasuring.exchange (b) && b) m_sweepAnalyser.clearStatus();
    }
    bool  isSweepMeasuring () const  { return m_sweepMeasuring.load(); }
    void  setSweepLength (int index) { m_sweep.setLength (index); }   // into scope::sweep::kLengths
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
    bool  analyseSweep (scope::SweepResult& out) const { return m_sweep.analyse (out); }
    // `c` as the editor made it, with the sweep in it (its mode, length and
    // level) while the sweep is measuring and `c` asks for no other stimulus.
    // The editor applies it to what it sends; every way the editor stops the
    // stimuli (a load, the transport stopping, closing) also stops this.
    scope::CmdBlock withSweepCommand (scope::CmdBlock c) const;
    // Distortion against frequency (THD and H2..H5) from each new capture,
    // analysed on a worker thread once the editor starts it (an analysis
    // takes up to a second). A reader copies the result when its
    // generation moves. Any thread but the audio thread.
    void     startSweepBackground ()                              { m_sweepAnalyser.start(); }
    bool     sweepInBackground () const                           { return m_sweepAnalyser.running(); }
    uint32_t sweepDistortionGeneration () const                   { return m_sweepAnalyser.generation(); }
    void     getSweepDistortion (scope::SweepDistortion& out) const { m_sweepAnalyser.read (out); }
    scope::SweepStatus sweepStatus () const                         { return m_sweepAnalyser.status(); }
    bool     analyseSweepPendingForTest ()                        { return m_sweepAnalyser.analysePending(); }
    // The response at several drive levels. While on, the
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
    void     getDriveFamily (scope::DriveFamilyResult& out) const          { m_sweepAnalyser.readDriveFamily (out); }
    // Listen to the difference: Post's output becomes Post minus
    // aligned, gain-matched Pre (the analysis channel, on every output
    // channel), crossfaded in and out over kListenFadeMs. Level-safe: every
    // edge fades (Listen, tab, window, the first fit, invalid Pre, a lag
    // change, host bypass), the difference is capped at Post's own recent
    // peak, and an offline render never plays it. Only while the null is
    // active; the editor also holds it off until the plugin's delay is known.
    void setNullListen (bool b) { m_nullListen.store (b); }
    bool isNullListening () const { return m_nullListen.load(); }
    static constexpr double kListenFadeMs = scope::ListenDifference::kFadeMs;   // Listen.h

    // Before/after: while on, Post's output is the aligned Pre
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
    // Test seam: the readout as the window reads it, until audio publishes
    // the next (a match that wobbles).
    void  setMatchReadoutForTest (float validDb, float inForceDb) { m_baReadout.store ({ validDb, inForceDb }); }
    // The engine, for tests (audio thread's).
    const scope::BeforeAfter& beforeAfterForTest () const { return m_ba; }
    // Test seam: drive the engine directly, no IPC or editor required.
    void injectStereoBlock (const float* preL, const float* preR,
                            const float* postL, const float* postR, int n);

    //==========================================================================
    // Linear measurement — transfer function of the plugin(s) under analysis,
    // estimated as H1 = Sxy / Sxx (cross-spectrum of Pre→Post). Drives the
    // magnitude / phase / group-delay display on the Linear tab.
    using MeasResult = scope::EqMono::Result;   // EqMono.h
    void getMeasurement (MeasResult& out) const;
    void resetMeasurement ();
    // EQ Curve FFT size (power of two, kEqFftMin..kEqFftMax). Message thread;
    // restarts both EQ measurements. The audio thread skips them while it runs.
    void setEqFftSize (int n);
    int  getEqFftSize () const { return m_eqFrame.size(); }

    // Signal all analysis runs on: 0 = L+R, (L+R)/2;  1 = Side, (L-R)/2;
    // 2 = L only;  3 = R only. (0 and 1 keep their numbers from 1.x.)
    enum ChannelMode { ChanLR = 0, ChanSide = 1, ChanL = 2, ChanR = 3 };
    static_assert (ChanLR == scope::ChannelSilence::kStereoMode, "ChannelSilence names Stereo by its number");
    // A change restarts the averaging engines that read the derived signal,
    // so they never blend two channels' readings.
    void setChannelMode (int m);
    int  getChannelMode () const { return m_channelMode.load(); }

    // Test seam — feed a known Pre/Post pair straight into the measurement
    // accumulator (used by the offline render harness to validate the DSP).
    void injectMeasurementBlock (const float* pre, const float* post, int n);

    //==========================================================================
    // Two-curve EQ measurement — the plugin's full 2x2 response. Pre sends
    // independent noise to L and R (scope::StimStereo); per bin we average the
    // input and output cross-spectral matrices and solve H = Syx · Sxx⁻¹, which
    // gives L→L, R→R and both crosstalk paths at once. The same H in the
    // Mid/Side basis is T·H·T⁻¹ (T = ½[[1,1],[1,-1]]), so one measurement
    // serves both views.
    using StereoMeasResult = scope::EqStereo::Result;   // EqStereo.h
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
    int eqFramesOnWorkerForTest() const { return m_eqWorker.framesOnWorkerForTest(); }
    // Test seams: run by the worker each time it wakes, before it
    // takes its jobs; set before prepareToPlay starts the worker. And how
    // many times the worker has been woken.
    void setEqWorkerHookForTest (std::function<void()> f) { m_eqWorker.setHookForTest (std::move (f)); }
    int eqWakePostsForTest() const { return m_eqWorker.wakePostsForTest(); }
    int eqFramesElsewhereForTest() const { return m_eqWorker.framesElsewhereForTest(); }
    // Test seam: the locks the EQ worker and the UI take; the audio thread never does.
    const juce::CriticalSection& measLockForTest()   const { return m_eqMono.lock(); }
    const juce::CriticalSection& mimoLockForTest()   const { return m_eqStereo.lock(); }
    const juce::CriticalSection& eqWorkLockForTest() const { return m_eqWorker.workLock(); }
    // Test seam: a hook resetStereoMeasurement runs between sizing its new
    // accumulator and swapping it in; the accumulator's bins.
    void setMimoResetPauseForTest (std::function<void()> f) { m_eqStereo.setResetPauseForTest (std::move (f)); }
    int  mimoBinsForTest() const { return m_eqStereo.binsForTest(); }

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
    // on the ramp's way up and way down apart (Transfer.h).
    using TransferCurve = scope::TransferEngine::Curve;
    static constexpr TransferCurve AllWindows = scope::TransferEngine::AllWindows;
    static constexpr TransferCurve Rising     = scope::TransferEngine::Rising;
    static constexpr TransferCurve Falling    = scope::TransferEngine::Falling;
    struct TransferResult : scope::TransferEngine::Curves { double sampleRate = 0.0; };
    void getTransfer (TransferResult& out) const;
    // The ramp the curves average: the last one Measure sent (peak dBFS).
    // New settings empty the curves only once Measure sends them, so a view
    // reads the curves over this, not over the settings it shows. Message thread.
    // The Attack/Release step's tone, as Pre plays it.
    double stepToneHz() const { return m_asked.stepToneHz(); }
    std::pair<double, double> rampMeasuredDb() const { return { m_asked.rampAsked().rampStartDb, m_asked.rampAsked().rampEndDb }; }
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
    // plugin reacted to each of the step's level changes (scope::fitEnvelope).
    // Message thread.
    using EnvelopeCurve = scope::EnvelopeEngine::Curve;
    void getEnvelopeCurve (EnvelopeCurve& out) const;
    scope::EnvelopeFit getEnvelopeFit() const;
    void resetEnvelope ();
    // Straight into the engine, at `period` samples a cycle (0: today's 1 s).
    void injectEnvelopeBlock (const float* pre, const float* post, int n, uint32_t envPosAtStart,
                              uint32_t period = 0);

    //==========================================================================
    // Harmonics: the test tone's spectrum, harmonics and THD+N
    // (scope::HarmonicsEngine, Harmonics.h). The processor feeds it the
    // analysis channel while the tone is on, and passes the sample rate.
    static constexpr int kHarmAvg    = scope::HarmonicsEngine::kAvg;
    static constexpr int kHarmWarmup = scope::HarmonicsEngine::kWarmup;
    using HarmResult = scope::HarmonicsEngine::Result;
    // THD+N band: an index into scope::analysis::kThdnBands. Any thread.
    // Saved with the project (by key).
    void setThdnBand (int index) { m_harm.setBand (index); }
    int  thdnBand() const        { return m_harm.band(); }
    // The tone frequency Pre should play for a requested one: the nearest odd
    // bin of the Harmonics FFT at the current sample rate.
    double harmonicsToneHz (double requestedHz) const { return scope::HarmonicsEngine::toneHz (requestedHz, measSampleRate()); }
    // Editor: what the tone is doing. A change of frequency or level, or the
    // tone starting, restarts the average. Off = hold the last result.
    // Returns the snapped frequency Pre must play (harmonicsToneHz).
    // With a twin tone (shape: scope::ToneShape) the averager runs
    // at the standard's high tone, which Pre snaps the same way
    // (scope::imd::twinTone), and requestedHz is not used. A new shape restarts
    // the average, whatever else changed.
    double setHarmonicsTone (double requestedHz, double levelDb, bool measuring,
                             uint32_t shape = scope::ToneSine)
    {
        const auto* imdStandard = scope::imd::standardFor (shape);
        const uint32_t now = imdStandard != nullptr ? shape : (uint32_t) scope::ToneSine;
        if (m_harmShape.exchange (now) != now) m_harm.reset();
        return m_harm.setTone (imdStandard != nullptr ? imdStandard->highHz : requestedHz,
                               levelDb, measuring, measSampleRate());
    }
    uint32_t harmonicsShape() const { return m_harmShape.load(); }
    bool isHarmonicsMeasuringForTest() const { return m_harm.measuring(); }
    // Intermodulation: the twin tone's products in the Harmonics averages,
    // read by scope::imd::measure. Nothing (no standard) while the shape is the sine.
    using ImdResult = scope::imd::Result;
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
    scope::HarmonicsEngine& harmonicsEngineForTest()    { return m_harm; }
    uint64_t thdnAnalysedForTest() const { return m_harm.thdnAnalysedForTest(); }
    void resetHarmonics () { m_harm.reset(); }
    // Test seams: feed Pre/Post straight into the averager (ignores the
    // gate); n samples of Pre that never arrived (as analyseBlock on a miss).
    void injectHarmonicsBlock (const float* pre, const float* post, int n) { m_harm.inject (pre, post, n); }
    void injectHarmonicsPreGap (int n) { m_harm.injectPreGap (n); }

    // The plugin's processing cost. Audio thread, before this block's
    // processing: judges the time since Pre's block ended. A Pre that stops
    // stamps nothing new, which the meter doesn't judge.
    void measurePluginTime (const scope::cpu::PostStart& start)
    {
        m_cpuMeter.onPostBlock (m_ipc.readPreEnd(), start);
    }
    // Cubase and Nuendo hand a later insert the timeline position of the
    // audio it receives, behind the earlier insert's by the latency between
    // them. Only there may one host time pair shifted timelines.
    static bool hostShiftsLaterInserts()
    {
        const juce::PluginHostType host;
        return host.isCubase() || host.isNuendo();
    }
    scope::cpu::Meter&       cpuMeter()       noexcept { return m_cpuMeter; }
    const scope::cpu::Meter& cpuMeter() const noexcept { return m_cpuMeter; }

    // Returns true if Pre has set a heartbeat within the last 500ms.
    bool isPreActive() const
    {
        if (m_testPreActive) return true;   // forced on by the offline render harness
        if (m_testPreAbsent) return false;  // forced off: a test that must not see a real Pre
        return m_ipc.isPreAlive (scope::kHeartbeatTimeoutMs);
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
    scope::LagTracker& lagTracker() { return m_lagTracker; }
    // The TEST tabs' reference curves, saved with the project.
    scope::refs::Store&       references()       noexcept { return m_refs; }
    const scope::refs::Store& references() const noexcept { return m_refs; }

    // True while the host's blocks exceed what Pre can send (scope::kMaxSamples).
    bool isHostBlockTooLarge() const { return m_hostBlockTooLarge.load(); }
    // True while the plugin under test is putting out invalid samples (NaN,
    // Inf, or beyond scope::InvalidOutputWatch::kMaxValid): one within the last
    // kHoldSeconds. The averages and levels leave them out, so readings hold
    // at the last good measurement meanwhile. Any thread.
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
        return ! m_ipc.isOpen() || (! isPreActive() && scope::isOtherVersionAlive (scope::kHeartbeatTimeoutMs, m_ipc.clockForTest()));
    }
    // True while the two-curve EQ is armed but Pre or Post is on a mono bus,
    // so there is no L/R pair to measure.
    bool isStereoMeasureBlocked() const { return m_stereoMeasBlocked.load(); }

    // True if a second PlugNspectr Pre was turned away in the last second.
    bool isSecondPreActive() const { return m_ipc.isPreConflict (1000u); }
    void setIpcClockForTest (const uint32_t* nowMs) { m_ipc.setClockForTest (nowMs); }   // test seam
    bool ipcOpenForTest() const { return m_ipc.isOpen(); }   // test seam

    // Command channel — the editor routes test-stimulus commands to Pre through
    // the processor's IPC segment (same process; mirrors setChannelMode etc.).
    void postCommand (scope::CmdBlock c)
    {
        if (m_released.load())
        {
            // Released by the host: nothing here measures what Pre would
            // play, so a start goes to Pre as a stop.
            c.testToneActive = 0;
            c.measureActive  = 0;
            c.dynMeasureMode = scope::StimOff;
        }
        if (c.measureActive != 0) setNoiseLevelDb (c.noiseLevelDb);   // a stop (window closed) keeps it
        if (c.dynMeasureMode == scope::StimLevelRamp) setRamp (c);
        if (c.dynMeasureMode == scope::StimLevelStep) setStep (c);
        c.stimulusId = m_asked.stimulusId();
        m_lastCommand = c;
        m_ipc.writeCommand (c);
    }
    // The ramp asked for (the command's ramp fields). New settings empty the
    // transfer curves, and blocks Pre played with older ones are not
    // averaged. postCommand sets it whenever the ramp is asked for. Message
    // thread.
    void setRamp (const scope::CmdBlock& c);
    // Test seam: the stimulus id Post asks Pre to echo.
    uint32_t askedStimulusIdForTest() const { return m_asked.stimulusId(); }
    // The same for the Attack/Release step (the command's step fields): new
    // settings empty the envelope. Message thread.
    void setStep (const scope::CmdBlock& c);
    // The EQ Curve's noise level, as Pre will play it (clamped the same way).
    // A new level restarts both EQ averages, and blocks at another level are
    // not averaged (scope::NoiseLevelMatch). postCommand sets it only with the
    // noise on, so pausing or closing the window keeps the curve. Message
    // thread.
    void setNoiseLevelDb (double db);
    const scope::CmdBlock& lastCommandForTest() const { return m_lastCommand; }   // message thread

    // Host transport state — used by the editor to auto-stop a measurement
    // stimulus when playback stops (the test signal replaces your audio, so it
    // shouldn't keep running once you stop the transport). Defaults to "playing"
    // so hosts that don't report a playhead never trigger a false auto-stop.
    bool isTransportPlaying() const { return m_transportPlaying.load(); }
    // True between the host's releaseResources and its next prepareToPlay:
    // the editor disarms every stimulus, and postCommand starts none.
    bool isReleased() const { return m_released.load(); }

    // Gate the Linear (magnitude/phase/group-delay) measurement so it only
    // accumulates while its noise stimulus is armed. Off → the last measured
    // curve is held instead of drifting onto program material (the dynamics
    // engines already gate themselves on Pre's published stimulus mode).
    void setLinearMeasuring (bool b) { m_linearMeasuring.store (b); }

    //==========================================================================
    // Test seam — lets the offline render harness (tools/render-harness) drive
    // the editor with synthetic audio, no DAW or live Pre needed.
    // Unused by the normal plugin runtime.
    void injectTestCapture (const juce::AudioBuffer<float>& pre,
                            const juce::AudioBuffer<float>& post,
                            float preDb, float postDb);
    void setTestPreActive (bool active) { m_testPreActive = active; }
    // Test seam: no Pre, whatever is running on this machine (another
    // session's Pre heartbeats into the same named segment).
    void setTestPreAbsent (bool absent) { m_testPreAbsent = absent; }
    // Runs the full per-block analysis on recorded audio: `pre` as if it came
    // from Pre, `post` as this plugin's input. Any length.
    void injectProgramBlock (const juce::AudioBuffer<float>& pre, juce::AudioBuffer<float>& post);
    // The same with a stimulus Pre reports playing: its mode, its cycle
    // position at pre's first sample (counted on through the call), and the
    // sweep's length.
    struct PreStimulus
    {
        uint32_t mode = scope::StimOff, position = 0, sweepLength = 0;
        double   noiseLevelDb = scope::kNoNoiseDb;   // the noise level Pre reports
        uint32_t stimulusId = 0, cycleLength = 0, riseLength = 0;   // the ramp's (see AudioPayload)
    };
    void injectProgramBlock (const juce::AudioBuffer<float>& pre, juce::AudioBuffer<float>& post,
                             const PreStimulus& stim);
    // Test seam: a Pre block of its own size (up to a payload) with a Post
    // block of another (up to kAnaBlock), as when Pre's blocks are bigger.
    void injectPreBlockForTest (const juce::AudioBuffer<float>& pre, juce::AudioBuffer<float>& post,
                                const PreStimulus& stim);
    // Test seam: a Post block with no new Pre block (Pre bypassed, stopped or late).
    void injectPostOnlyBlockForTest (juce::AudioBuffer<float>& post);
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
    void updateChannelSilence (const juce::AudioBuffer<float>&, const AnaBlock&);
    bool preLevels (const AnaBlock&, scope::ChannelSilence::Levels&) const;
    void playDifference (juce::AudioBuffer<float>&, const AnaBlock&);

    //==========================================================================
    scope::Transport     m_ipc;      // single cross-platform IPC segment
    scope::cpu::Meter    m_cpuMeter;   // the plugin's processing cost
    scope::AudioPayload  m_preIn;    // last Pre block, copied out under the seqlock
    uint32_t           m_preSeq = 0;   // its sequence number: unchanged = no new block
    bool               m_preSeqValid = false;

    scope::CaptureRing              m_capture;   // the raw audio the views drain (CaptureRing.h)
    bool                          m_testPreActive = false;   // forced by render harness
    bool                          m_testPreAbsent = false;   // forced off by tests
    std::atomic<bool>             m_transportPlaying { true };
    juce::int64                   m_baStopped = 0;         // audio thread: samples the transport has been stopped for
    std::atomic<bool>             m_released { false };   // see isReleased
    std::atomic<bool>             m_linearMeasuring  { false };
    std::atomic<bool>             m_hostBlockTooLarge { false };
    scope::InvalidOutputWatch       m_invalidOut;   // push: audio thread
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
    scope::PostUiState                       m_uiState;
    std::array<float, kAnaBlock>           m_anaPre  {};
    std::array<float, kAnaBlock>           m_anaPreRef {};   // Pre's L+R, while the channel isn't L+R
    std::array<float, kAnaBlock>           m_anaPost {};

    // Pre delayed by m_alignLag, for the measurement engines (AlignRing.h).
    static_assert (kAnaBlock == scope::AlignRing::kMaxBlock, "the align ring takes one analysis block at a time");
    static constexpr int kMaxAlignLag  = scope::AlignRing::kMaxLag;
    scope::AlignRing                         m_align;   // audio thread
    std::array<float, kAnaBlock>           m_anaPreAligned {};
    std::atomic<int>                       m_alignLag { 0 };
    scope::LagTracker                        m_lagTracker;   // used from the message thread only (lagTracker()); its estimates run on its own worker
    scope::refs::Store                       m_refs;

    // Null measurement, fed from m_anaPreAligned and m_anaPost.
    scope::NullEngine                        m_null;
    std::atomic<bool>                      m_nullActive { false };
    std::array<float, kAnaBlock>           m_anaNull {};
    bool                                   m_nullWasActive = false;   // audio thread

    // Exponential sine sweep, fed from m_anaPreAligned and m_anaPost.
    scope::SweepEngine                       m_sweep;
    std::atomic<bool>                      m_sweepMeasuring { false };
    std::atomic<float>                     m_sweepLevelDb { scope::sweep::kDefaultLevelDb };
    std::atomic<bool>                      m_sweepRunning { false };
    scope::SweepAnalyser                     m_sweepAnalyser { m_sweep };   // after m_sweep: stops first
    scope::CmdBlock                      m_lastCommand;              // message thread
    scope::StimulusRequests                  m_asked;                    // what Pre is asked to play (StimulusRequests.h)
    uint32_t                               m_noiseLevelSeen = 0;       // audio thread
    scope::NoiseLevelMatch                   m_noiseMatch;               // audio thread
    std::atomic<bool>                      m_nullListen { false };
    scope::BeforeAfter                       m_ba;             // audio thread
    std::array<uint8_t, kAnaBlock>         m_baReal {}, m_baGateOk {};
    std::atomic<bool>                      m_baOn { false }, m_baBefore { false }, m_baMatch { false };   // Match starts off: it changes what the mix plays
    struct BaReadout { float validDb, inForceDb; };   // NaN: none
    static constexpr BaReadout kNoMatch { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN() };
    std::atomic<BaReadout>                 m_baReadout { kNoMatch };   // one atomic: the two never tear
    static_assert (std::atomic<BaReadout>::is_always_lock_free);
    scope::ListenDifference                  m_listen;                  // audio thread (Listen.h)
    bool                                   m_nullLive = false;        // audio thread: the last push's difference is real
    bool alignedRealFlags (int numSmp, int alignLag, uint8_t* real, uint8_t* gateOk) const noexcept;
    std::array<uint8_t, kAnaBlock>         m_anaReal {};     // per sample: aligned Pre is real
    std::array<uint8_t, kAnaBlock>         m_anaGateOk {};   // per sample: no stale Pre within a fade ahead
    bool                                   m_preSeqGap = false;   // audio thread: set in processBlock, taken in analyseBlock

    //==========================================================================
    scope::ToneSpectrum                    m_tone { ChanLR };   // the Tone tab's spectra (ToneSpectrum.h)
    std::atomic<float>                   m_postInputDb { -120.0f };
    scope::ChannelSilence                  m_channelSilence;   // audio thread only
    std::atomic<int>                     m_silentChannel { kNoSilentChannel };   // the mode found silent, or none
    static constexpr int                 kNoSilentChannel = -1;

    //==========================================================================
    // Stereo engine (StereoImage.h). Gated by m_stereoActive: it costs
    // four extra FFTs per frame.
    scope::StereoImage                     m_stereo;
    std::atomic<bool>                    m_stereoActive { false };
    // False when the track is mono (L == R by construction) — the view says so
    // rather than drawing a floored width curve and a flat +1 correlation.
    std::atomic<bool>                    m_stereoSource { false };

    //==========================================================================
    // EQ Curve frame (EqFrame.h), sized by setEqFftSize; everything below
    // sized to match.
    scope::EqFrame                         m_eqFrame;
    int eqBins() const { return m_eqFrame.bins(); }

    // The EQ worker (EqWorker.h): the audio thread hands it finished
    // frames, one slot per engine.
    scope::EqWorker                        m_eqWorker { [this] { runEqJobs(); } };
    // Bumped by a reset or resize: the audio thread restarts its frame and
    // the worker drops frames gathered before it.
    void runEqJobs();   // on the worker, under its work lock

    // The one-curve EQ measurement (EqMono.h).
    scope::EqMono                          m_eqMono { m_eqFrame, m_eqWorker };
    std::atomic<double>                  m_measSampleRate { 0.0 };   // prepareToPlay; read on every thread
    //==========================================================================
    // Two-curve (2x2) measurement engine — see StereoMeasResult.
    std::atomic<bool>                    m_stereoMeasuring { false };
    std::atomic<bool>                    m_stereoMeasBlocked { false };
    // Raw Pre L/R delayed by m_alignLag, like m_anaPreAligned for the derived
    // signal. On the heap: the processor is already large, and tests and the
    // harness hold one on the stack.
    std::vector<float>                   m_anaPreAlignedL = std::vector<float> ((size_t) kAnaBlock, 0.0f);
    std::vector<float>                   m_anaPreAlignedR = std::vector<float> ((size_t) kAnaBlock, 0.0f);

    // The two-curve EQ measurement (EqStereo.h).
    scope::EqStereo                        m_eqStereo { m_eqFrame, m_eqWorker };

    //==========================================================================
    // Dynamics transfer-curve engine (Transfer.h).
    scope::TransferEngine                  m_transfer;
    uint32_t                             m_stimulusSeen = 0;         // audio thread
    bool                                 m_rampPlaying = false;      // audio thread: Pre played the ramp last block
    int64_t                              m_rampNextPos = 0;          // audio thread: where Pre's ramp goes on, if unbroken
    int64_t                              m_samplesWithoutPre = 0;    // audio thread: Post analysed since the last Pre block
    int                                  m_rampSettle = 0;           // audio thread: the settle the ramp's wait holds (samples)
    bool                                 m_rampWaiting = false;      // audio thread: the ramp's wait is under way
    int64_t                              m_rampLastPreBlock = 0;     // audio thread: Pre's block before this one
    int                                  m_rampPreAhead = 0;         // audio thread: Pre's last block past what Post analysed of it
    scope::NoiseLevelMatch                 m_rampMatch;                // the same wait, for the ramp's settings

    //==========================================================================
    // Attack/release envelope engine (Envelope.h).
    scope::EnvelopeEngine                  m_envelope;
    uint32_t                             m_stepSeen = 0;             // audio thread
    bool                                 m_stepPlaying = false;      // audio thread
    scope::NoiseLevelMatch                 m_stepMatch;                // the same wait, for the step's settings

    //==========================================================================
    scope::HarmonicsEngine                 m_harm;
    std::atomic<uint32_t>                m_harmShape { scope::ToneSine };   // what the averages hold (ToneShape)
    // The rate the engines measure at: prepareToPlay's, else the host's.
    double measSampleRate() const { const double r = m_measSampleRate.load(); return r > 0.0 ? r : getSampleRate(); }


    //==========================================================================
    // RMS (dynamics display). Both levels in one word, so the audio thread
    // publishes them without a lock and a reader never sees two blocks
    // mixed. A missing Pre is stored as a NaN level.
    static uint64_t packRms (const RmsPair& r) noexcept;
    static RmsPair  unpackRms (uint64_t bits) noexcept;
    void            publishRms (const RmsPair& r) noexcept { m_lastRms.store (packRms (r), std::memory_order_relaxed); }
    std::atomic<uint64_t> m_lastRms { packRms ({}) };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PostProcessor)
};
