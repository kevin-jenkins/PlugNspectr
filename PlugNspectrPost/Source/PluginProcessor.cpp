/*
  ==============================================================================
    PlugNspectrPost  –  PluginProcessor.cpp
  ==============================================================================
*/

#include "PluginProcessor.h"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <limits>

//==============================================================================
PlugNspectrPostProcessor::PlugNspectrPostProcessor()
    : AudioProcessor (BusesProperties()
                     .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                     .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    // A stored, cleared or renamed curve is a change to the project.
    m_refs.onChanged = [this] { updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true)); };
    setEqFftSize (kEqFftDefault);
    m_cpuMeter.setShiftedTimelines (hostShiftsLaterInserts());
}

PlugNspectrPostProcessor::~PlugNspectrPostProcessor()
{
    m_eqWorker.stop();
    m_ipc.close();
}

//==============================================================================
void PlugNspectrPostProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    m_ipc.open();          // create-or-open the IPC segment, off the audio thread
    m_released.store (false);
    m_measSampleRate = sampleRate;
    m_null.prepare (sampleRate);
    m_sweep.prepare (sampleRate);
    m_sweepAnalyser.clearStatus();   // the captures it spoke of are gone
    m_eqWorker.start();
    m_rampPlaying = m_rampWaiting = false;   // Pre starts the ramp again at a new rate: so does its wait

    // The ring is a fixed size independent of the host block size — that
    // independence is the point, so there is no samplesPerBlock-derived
    // allocation here any more.
    juce::ignoreUnused (samplesPerBlock);
    m_capture.reset();

    resetMeasurement();
    resetStereoMeasurement();
    m_transfer.prepare (sampleRate);
    resetEnvelope();
    resetStereo();
    m_harm.prepare (sampleRate);
    m_stereo.restartFrames();
    m_align.reset();
    // Listening starts over from Post: a re-prepare forgets the gain, so the
    // difference must fade in again once the new session fits.
    m_listen.prepare();
    m_invalidOut.prepare (sampleRate);
    m_ba.prepare (sampleRate);   // and the match is measured afresh
    m_ba.forgetMatch();
    m_baReadout.store (kNoMatch);
    m_nullLive    = false;
}

// Per sample of this block's aligned Pre: is it real, and is there stale Pre
// within one fade ahead (as far as the ring has been written: `alignLag`
// samples past the read position)? True if every sample is real.
bool PlugNspectrPostProcessor::alignedRealFlags (int numSmp, int alignLag, uint8_t* real, uint8_t* gateOk) const noexcept
{
    const double  sr   = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
    const int64_t fade = (int64_t) std::ceil (kListenFadeMs * 1.0e-3 * sr);
    return m_align.realFlags (numSmp, alignLag, fade, real, gateOk);
}

void PlugNspectrPostProcessor::releaseResources()
{
    // The segment stays mapped: a host may call this off the message thread
    // while the editor reads the link status from it (#127). Post's
    // heartbeat stops with its blocks; the destructor unmaps it. Kept
    // mapped, it would still carry the editor's commands to Pre, so no
    // stimulus starts until the host prepares Post again.
    m_released.store (true);
}

bool PlugNspectrPostProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    return layouts.getMainOutputChannelSet() == layouts.getMainInputChannelSet();
}

//==============================================================================
//==============================================================================
// EQ Curve FFT size: reallocate both EQ engines for n points. Message thread.
void PlugNspectrPostProcessor::setEqFftSize (int n)
{
    n = juce::jlimit (kEqFftMin, kEqFftMax, juce::nextPowerOfTwo (juce::jmax (1, n)));
    if (n == m_eqFrame.size()) return;

    juce::SpinLock::ScopedLockType resize (m_eqFrame.resizeLock());   // audio thread skips the EQ engines meanwhile
    juce::ScopedLock work (m_eqWorker.workLock());                       // and the worker is between frames
    juce::ScopedLock sl1 (m_eqMono.lock()), sl2 (m_eqStereo.lock());
    m_eqFrame.resize (n);
    m_eqMono.resize (n);
    m_eqStereo.resize (n);
}

//==============================================================================
// One-curve EQ measurement (PnsEqMono.h).
void PlugNspectrPostProcessor::getMeasurement (MeasResult& out) const
{
    const int alignLag = m_alignLag.load();   // before the maths: the lag the curve was read with
    m_eqMono.read (out);
    out.alignSamples = alignLag;
    out.sampleRate   = measSampleRate();
}

void PlugNspectrPostProcessor::resetMeasurement()
{
    m_eqMono.reset();
}

void PlugNspectrPostProcessor::injectMeasurementBlock (const float* pre, const float* post, int n)
{
    juce::SpinLock::ScopedTryLockType resize (m_eqFrame.resizeLock());
    if (resize.isLocked()) m_eqMono.push (pre, post, n, true, m_eqMono.generation());
}

//==============================================================================
// Two-curve EQ measurement (PnsEqStereo.h).
void PlugNspectrPostProcessor::getStereoMeasurement (StereoMeasResult& out, bool midSide) const
{
    const int alignLag = m_alignLag.load();   // before the maths, as getMeasurement
    m_eqStereo.read (out, midSide);
    out.alignSamples = alignLag;
    out.sampleRate   = measSampleRate();
}

void PlugNspectrPostProcessor::resetStereoMeasurement()
{
    m_eqStereo.reset();
}

void PlugNspectrPostProcessor::setNoiseLevelDb (double db)
{
    if (! m_asked.askNoiseLevel (db)) return;
    // Start the curves over rather than average two levels into one.
    resetMeasurement();
    resetStereoMeasurement();
}

void PlugNspectrPostProcessor::setChannelMode (int m)
{
    m = juce::jlimit (0, 3, m);
    if (m_channelMode.exchange (m) == m) return;
    m_silentChannel.store (kNoSilentChannel);   // the old channel's finding, even with no audio running (#164)
    // The derived signal changed: restart what averages it, rather than
    // blending two channels' readings (the two-curve EQ reads raw L/R).
    resetHarmonics();
    resetMeasurement();
    resetDynamics();
    resetEnvelope();
    resetNull();
    clearDriveFamily();   // one family, one channel
}

void PlugNspectrPostProcessor::injectStereoMeasurementBlock (const float* preL, const float* preR,
                                                             const float* postL, const float* postR, int n)
{
    juce::SpinLock::ScopedTryLockType resize (m_eqFrame.resizeLock());
    if (resize.isLocked()) m_eqStereo.push (preL, preR, postL, postR, n, true, m_eqStereo.generation());
}

//==============================================================================
// EQ worker: the frames the audio thread handed over, under the work lock.
void PlugNspectrPostProcessor::runEqJobs()
{
    m_eqMono.runJob();
    m_eqStereo.runJob();
}

bool PlugNspectrPostProcessor::waitForEqWorkerForTest (int timeoutMs)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    while (m_eqMono.jobPending() || m_eqStereo.jobPending())
    {
        if (juce::Time::getMillisecondCounter() > end) return false;
        juce::Thread::sleep (1);
    }
    const juce::ScopedLock work (m_eqWorker.workLock());   // and the last one has finished
    return true;
}

//==============================================================================
// Dynamics transfer curve (PnsTransfer.h).
void PlugNspectrPostProcessor::getDynamics (DynResult& out) const
{
    TransferResult t;
    getTransfer (t);
    out.sampleRate = t.sampleRate;
    constexpr int from = (int) ((kDynMinDb - kTransferMinDb) / kTransferBinW);
    static_assert (from + kDynBins == kTransferBins, "the view's range ends at 0 dBFS, as the engine's");
    for (int b = 0; b < kDynBins; ++b)
    {
        out.outDb[(size_t) b] = t.outDb[AllWindows][(size_t) (from + b)];
        out.valid[(size_t) b] = t.valid[AllWindows][(size_t) (from + b)];
    }
}

void PlugNspectrPostProcessor::getTransfer (TransferResult& out) const
{
    out.sampleRate = measSampleRate();
    m_transfer.read (out);
}

// The ramp Post asks Pre for. New settings get a new stimulus id (which Pre
// echoes) and empty the curves: Post averages again once Pre plays them.
void PlugNspectrPostProcessor::setRamp (const pns::PNS_CmdBlock& c)
{
    if (m_asked.askRamp (c)) resetDynamics();
}

void PlugNspectrPostProcessor::resetDynamics()
{
    m_transfer.reset();
}

void PlugNspectrPostProcessor::injectDynamicsBlock (const float* pre, const float* post, int n)
{   // no ramp position: AllWindows only
    m_transfer.push (pre, post, n, 0, 0, 0, true);
}

//==============================================================================
// Attack/release envelope (PnsEnvelope.h).
void PlugNspectrPostProcessor::getEnvelope (EnvResult& out) const
{
    out.sampleRate = measSampleRate();
    m_envelope.read (out.grDb, out.valid);
}

void PlugNspectrPostProcessor::getEnvelopeCurve (EnvelopeCurve& out) const
{
    m_envelope.read (out);
}

pns::EnvelopeFit PlugNspectrPostProcessor::getEnvelopeFit() const
{
    const double sr = measSampleRate();
    auto curve = std::make_unique<EnvelopeCurve>();   // ~40 KB: not on the stack
    m_envelope.read (*curve);
    const auto& step = m_asked.stepAsked();
    const auto shape = pns::StepShape::of (step.stepLevelDb, step.stepSeconds, step.stepToneHz, sr);
    return pns::fitEnvelope (*curve, shape, sr);
}

void PlugNspectrPostProcessor::resetEnvelope()
{
    m_envelope.reset();
}

// The step Post asks Pre for. New settings get a new stimulus id (which Pre
// echoes) and empty the bins: Post averages again once Pre plays them.
void PlugNspectrPostProcessor::setStep (const pns::PNS_CmdBlock& c)
{
    // As Pre will play them.
    const double sr = (measSampleRate() > 0.0 ? measSampleRate() : 48000.0);
    if (m_asked.askStep (c, sr)) resetEnvelope();
}

void PlugNspectrPostProcessor::injectEnvelopeBlock (const float* pre, const float* post,
                                                    int n, uint32_t envPosAtStart, uint32_t period)
{
    const double sr = measSampleRate();
    m_envelope.push (pre, post, n, envPosAtStart, period > 0 ? period : (uint32_t) juce::jmax (1.0, sr), sr, true,
                     pns::EnvelopeEngine::windowFor (m_asked.stepToneHz(), sr));
}

//==============================================================================
void PlugNspectrPostProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                             juce::MidiBuffer& /*midiMessages*/)
{
    juce::ScopedNoDenormals noDenormals;
    watchPluginOutput (buffer);

    // Track host transport so the editor can auto-stop a measurement stimulus
    // when playback stops. Leave the last value if the host reports no playhead.
    if (auto* ph = getPlayHead())
        if (const auto pos = ph->getPosition())
            m_transportPlaying.store (pos->getIsPlaying());

    // Pull the latest Pre block (torn-free via the seqlock). It counts only if
    // Pre is live AND the block is new: when Pre stops writing (bypassed,
    // removed) its last block stays in the segment, and comparing live output
    // against that frozen input gives phantom readings until the heartbeat
    // times out.
    uint32_t seq = 0;
    bool preReady = isPreActive() && m_ipc.readBlock (m_preIn, &seq);
    if (preReady)
    {
        if (m_preSeqValid && seq == m_preSeq) preReady = false;
        // Pre wrote more than once since the last read (each write adds 2):
        // a Pre block was lost, so the align ring is no longer continuous.
        else if (m_preSeqValid && seq != m_preSeq + 2u) m_preSeqGap = true;
        m_preSeq = seq;
        m_preSeqValid = true;
    }

    // Analyse in pieces so a large host block is covered end to end. A block
    // beyond the payload's capacity reaches Post with less Pre than Post audio.
    const int n = buffer.getNumSamples();
    m_hostBlockTooLarge.store (n > pns::kMaxSamples);
    for (int start = 0; start < n; start += kAnaBlock)
    {
        const int len = juce::jmin (kAnaBlock, n - start);
        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, len);
        analyseBlock (view, preReady, start);
    }

    // ── Post heartbeat — lets Pre editor detect that Post is running ──────
    m_ipc.postHeartbeat();
}

//==============================================================================
// Everything processBlock does with a Post block and the matching Pre block in
// m_preIn: analysis channel, stereo, capture ring, spectra, measurement engines,
// RMS. Split out so the render harness can drive it with recorded audio.
void PlugNspectrPostProcessor::analyseBlock (juce::AudioBuffer<float>& buffer, bool preReady, int preOffset)
{
    const AnaBlock in = anaBlockInputs (buffer, preReady, preOffset);
    m_tone.setChannel (in.mode);   // a new channel drops the old one's spectra (#29)
    deriveAnalysisChannel (buffer, in);
    writeCaptureBlock (buffer, in);
    m_tone.push (pns::ToneSpectrum::Post, m_anaPost.data(), in.numSmp, m_invalidOut.holding());
    pushHarmonicsBlock (in);
    alignPreBlock (in);
    runNullBlock (in);
    pushSweepBlock (in);
    if (in.preReady)
        pushPreMeasurements (buffer, in);
    else
        m_samplesWithoutPre += in.numSmp;   // the ramp's wait starts again past a window of it
    updateBlockRms (in);
    updatePostInputLevel (buffer, in);
    updateChannelSilence (buffer, in);
    measureBeforeAfter (buffer, in);
    playDifference (buffer, in);   // after everything above has read Post's own audio
    playBeforeAfter (buffer, in);
}

PlugNspectrPostProcessor::AnaBlock PlugNspectrPostProcessor::anaBlockInputs (const juce::AudioBuffer<float>& buffer,
                                                                             bool preReady, int preOffset)
{
    AnaBlock in;
    in.numCh     = juce::jmin (buffer.getNumChannels(), pns::kMaxChannels);
    in.numSmp    = juce::jmin (buffer.getNumSamples(),  kAnaBlock);
    in.preReady  = preReady && preOffset < m_preIn.numSamples;
    in.preOffset = preOffset;
    in.preCh     = in.preReady ? juce::jmin (m_preIn.numChannels, pns::kMaxChannels) : 0;
    in.preSmp    = in.preReady ? juce::jlimit (0, kAnaBlock, m_preIn.numSamples - preOffset) : 0;
    in.preRaw0   = in.preReady ? m_preIn.preData[0] + preOffset : nullptr;
    in.preRaw1   = (in.preReady && in.preCh > 1) ? m_preIn.preData[1] + preOffset : in.preRaw0;
    holdModeWhileListening (in);
    return in;
}

// The analysis channel and the alignment lag, read once per block: every use
// must agree. While Post is playing the difference (#53), a change to either
// is held until the difference has faded out: it replaces the difference from
// the first sample of a block, too late for a fade that starts there to hide.
void PlugNspectrPostProcessor::holdModeWhileListening (AnaBlock& in)
{
    int mode = m_channelMode.load();
    int alignLag = m_alignLag.load();
    // Before/after's Pre too (#54): it plays the whole programme, not a residual.
    m_listen.holdMode (mode, alignLag, m_ba.preAudible());
    in.mode = mode;
    in.alignLag = alignLag;
}

// The analysis channel (L / R / Mid / Side), derived once and fed to every
// downstream measurement; and the stereo image analysis on the raw pairs.
void PlugNspectrPostProcessor::deriveAnalysisChannel (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    const int mode = in.mode;
    auto derive = [mode] (float l, float r) -> float
    {
        return (mode == ChanSide) ? 0.5f * (l - r)     // Side — stereo difference (L-R)/2
             : (mode == ChanL)    ? l                  // L only
             : (mode == ChanR)    ? r                  // R only
                                  : 0.5f * (l + r);    // L+R  — both channels combined (L+R)/2 [default]
    };

    const float* post0 = (in.numCh > 0) ? buffer.getReadPointer (0) : nullptr;
    const float* post1 = (in.numCh > 1) ? buffer.getReadPointer (1) : post0;
    for (int i = 0; i < in.numSmp; ++i)
        m_anaPost[i] = (post0 != nullptr) ? derive (post0[i], post1[i]) : 0.0f;

    const float* pre0 = in.preRaw0;
    const float* pre1 = in.preRaw1;
    for (int i = 0; i < in.preSmp; ++i)
        m_anaPre[i] = (pre0 != nullptr) ? derive (pre0[i], pre1[i]) : 0.0f;
    if (mode != ChanLR)
        for (int i = 0; i < in.preSmp; ++i)
            m_anaPreRef[i] = (pre0 != nullptr) ? 0.5f * (pre0[i] + pre1[i]) : 0.0f;

    // Stereo image: four extra FFTs per frame, so only while the Stereo tab
    // is showing (set from switchTab).
    m_stereoSource.store (in.numCh > 1 && in.preCh > 1);
    if (m_stereoActive.load())
    {
        if (post0 != nullptr)
            m_stereo.push (pns::StereoImage::Post, post0, post1, in.numSmp);
        if (pre0 != nullptr)
            m_stereo.push (pns::StereoImage::Pre, pre0, pre1, in.preSmp);
    }
}

// The capture ring: channel 0 holds the derived analysis signal so the
// waveform / oscilloscope views follow the L+R/Side selection; channels 1/2
// carry raw L/R for the Stereo goniometer, which needs the untouched pair.
// The ring advances by the Post count, and Pre is zero-filled past preSmp so
// the two stay aligned.
void PlugNspectrPostProcessor::writeCaptureBlock (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    const float* post0 = (in.numCh > 0) ? buffer.getReadPointer (0) : nullptr;
    const float* post1 = (in.numCh > 1) ? buffer.getReadPointer (1) : post0;
    const float* pre0  = (in.preSmp > 0) ? in.preRaw0 : nullptr;
    const float* pre1  = (in.preSmp > 0) ? in.preRaw1 : nullptr;
    m_capture.write (m_anaPost.data(), post0, post1,
                     (in.preSmp > 0) ? m_anaPre.data() : nullptr, pre0, pre1,
                     in.numSmp, in.preSmp);
}

// Intermodulation (#65): the twin tone's two sides, from the Harmonics averages.
void PlugNspectrPostProcessor::getImd (ImdResult& out) const
{
    HarmResult h;
    m_harm.read (h, measSampleRate());
    pns::imd::readAverages (out, pns::imd::standardFor (m_harmShape.load()), h.sampleRate, h.fftSize,
                            h.specPreDb, h.preFrames, h.specPostDb, h.frames);
}

// Harmonics: coherent averaging, only while the test tone is on.
void PlugNspectrPostProcessor::pushHarmonicsBlock (const AnaBlock& in)
{
    // Pre's block missed or short: its frame grid keeps Post's clock.
    if (m_harm.measuring())
        m_harm.pushBlock (m_anaPost.data(), in.numSmp, m_anaPre.data(), in.preSmp);
}

// Pre aligned to Post for the measurement engines. Written every block, Pre
// or not, so the ring stays on Post's clock.
void PlugNspectrPostProcessor::alignPreBlock (const AnaBlock& in)
{
    m_align.write (in.mode, std::exchange (m_preSeqGap, false),
                   m_anaPre.data(), in.preRaw0, in.preRaw1, in.preSmp, in.numSmp, in.alignLag,
                   m_anaPreAligned.data(), m_anaPreAlignedL.data(), m_anaPreAlignedR.data());
}

// Null: Post minus aligned, gain-matched Pre. Every block while active, Pre
// or not, so the engine stays on Post's clock; a block whose aligned Pre isn't
// all real, current Pre is pushed as invalid and keeps its frames out of the
// average. Each activation is a new session (the gain is forgotten). While
// listening fades out after the tab closes, the engine keeps running so the
// fade has a real difference to fade.
void PlugNspectrPostProcessor::runNullBlock (const AnaBlock& in)
{
    const int numSmp = in.numSmp, alignLag = in.alignLag;
    const bool active = m_nullActive.load();
    if (active && ! m_nullWasActive) m_null.startSession();
    m_nullWasActive = active;
    if (! active && m_listen.mix() <= 0.0f)
    {
        std::fill_n (m_anaNull.begin(), numSmp, 0.0f);
        std::fill_n (m_anaGateOk.begin(), numSmp, (uint8_t) 0);
        std::fill_n (m_anaReal.begin(),   numSmp, (uint8_t) 0);
        m_nullLive = false;
        return;
    }
    const bool allReal = alignedRealFlags (numSmp, alignLag, m_anaReal.data(), m_anaGateOk.data());
    m_nullLive = m_null.push (m_anaPreAligned.data(), m_anaPost.data(), numSmp, alignLag,
                              allReal, m_anaNull.data(), m_anaReal.data());
}

// With a Pre block: Pre's spectra, then the Pre -> Post measurements.
void PlugNspectrPostProcessor::pushPreMeasurements (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    m_tone.push (pns::ToneSpectrum::Pre, m_anaPre.data(), in.preSmp, m_invalidOut.holding());
    if (in.mode != ChanLR)
        m_tone.push (pns::ToneSpectrum::PreRef, m_anaPreRef.data(), in.preSmp, m_invalidOut.holding());

    // Linear transfer function: only while the noise stimulus is armed, so
    // pausing Measure holds the last curve instead of drifting onto program.
    const int measN = juce::jmin (in.preSmp, in.numSmp);
    // The averages' generations first, then whether this block is at the
    // level asked for: a level change between the two restarts the frame
    // with the block left out rather than in.
    const uint32_t measGen = m_eqMono.generation(), mimoGen = m_eqStereo.generation();
    int frame = kEqFftMax;   // the frame length, read as the EQ engines read it (never mid-resize)
    {
        juce::SpinLock::ScopedTryLockType resize (m_eqFrame.resizeLock());
        if (resize.isLocked()) frame = m_eqFrame.size();
    }
    const double playing = m_preIn.noiseLevelDb;
    const uint32_t levelGen = m_asked.noiseLevelGen();
    const bool atLevel = m_noiseMatch.accept (playing != pns::kNoNoiseDb, playing, m_asked.noiseLevelDb(),
                                              in.alignLag + frame, measN, levelGen != m_noiseLevelSeen);
    m_noiseLevelSeen = levelGen;
    if (m_linearMeasuring.load() && atLevel)
    {
        juce::SpinLock::ScopedTryLockType resize (m_eqFrame.resizeLock());   // skip while resizing
        if (resize.isLocked())
            m_eqMono.push (m_anaPreAligned.data(), m_anaPost.data(), measN, false, measGen);
    }
    // Two-curve EQ: raw L/R in and out (needs a stereo bus on both sides).
    if (m_stereoMeasuring.load() && measN > 0)
        m_stereoMeasBlocked.store (in.numCh < 2 || in.preCh < 2);
    else if (! m_stereoMeasuring.load())
        m_stereoMeasBlocked.store (false);
    if (m_stereoMeasuring.load() && atLevel && in.numCh > 1 && in.preCh > 1)
    {
        juce::SpinLock::ScopedTryLockType resize (m_eqFrame.resizeLock());
        if (resize.isLocked())
            m_eqStereo.push (m_anaPreAlignedL.data(), m_anaPreAlignedR.data(),
                             buffer.getReadPointer (0), buffer.getReadPointer (1), measN, false, mimoGen);
    }
    pushDynamicsBlock (in, measN);
}

// The dynamics engines, gated by Pre's active stimulus mode so each only runs
// (and interprets dynEnvPos) while its stimulus is live.
void PlugNspectrPostProcessor::pushDynamicsBlock (const AnaBlock& in, int measN)
{
    const uint32_t dynMode = m_preIn.dynModeActive;
    // Pre reports the mode asked for; with the tone on it plays the tone,
    // and reports no ramp cycle.
    const bool rampPlays = dynMode == pns::StimLevelRamp && m_preIn.cycleLength > 0;
    if (! rampPlays) m_rampPlaying = m_rampWaiting = false;   // a wait cut off is not carried to the next start
    if (rampPlays)
    {
        // Only blocks Pre played with the ramp asked for, once the aligned
        // Pre has caught up with them (alignLag), a window has passed and
        // the plugin has had the settle time to release from whatever it
        // played (#188); and no stale Pre. The wait starts again whenever
        // the ramp does: new settings, armed again, after the tone, a new
        // rate, or a break in Pre's ramp. A break is Pre's position further
        // on than Post's own time without Pre explains, give or take two of
        // Pre's blocks (Pre started it again unseen); or more than a window
        // of Post that Pre's position didn't move on for (Pre bypassed or
        // stopped, the plugin fed whatever came instead). A late or lost
        // Pre block moves it on as long as Post went without: no break, its
        // windows are only left out. Counted in Pre's samples, at Pre's rate.
        // An Up only ramp that starts needs no settle: Pre starts it in its
        // hold, which Post leaves out. A settle under way is never cut short.
        const uint32_t id = m_asked.stimulusId();
        const int64_t  cycleLen = m_preIn.cycleLength;
        const int64_t  rawPos   = ((int64_t) m_preIn.dynEnvPos + in.preOffset) % cycleLen;
        const int64_t  preBlock = juce::jmax ((int64_t) m_preIn.numSamples, m_rampLastPreBlock);
        const int64_t  jump     = ((rawPos - m_rampNextPos) % cycleLen + cycleLen) % cycleLen;
        // Pre's last block may have held more than Post analysed of it (Pre's
        // blocks bigger than Post's): that much of the time without Pre is
        // covered too.
        const int64_t  unmoved  = m_samplesWithoutPre - juce::jmin (jump + m_rampPreAhead, m_samplesWithoutPre);
        const bool broke = m_rampPlaying && (jump > m_samplesWithoutPre + 2 * preBlock
                                             || unmoved > m_transfer.windowLength());
        m_rampLastPreBlock = m_preIn.numSamples;
        const bool again = id != m_stimulusSeen || ! m_rampPlaying || broke;
        m_rampNextPos = (rawPos + in.preSmp) % cycleLen;
        m_rampPreAhead = juce::jmax (0, in.preSmp - measN);
        m_samplesWithoutPre = 0;
        if (again)
        {
            const double preRate = m_preIn.sampleRate > 0.0 ? m_preIn.sampleRate : measSampleRate();
            const int    settle  = m_asked.rampBack() || broke ? (int) std::lround (pns::kRampSettleSeconds * preRate) : 0;
            m_rampSettle = juce::jmax (settle, m_rampWaiting ? m_rampSettle : 0);
        }
        const bool asked = m_rampMatch.accept (true, (double) m_preIn.stimulusId, (double) id,
                                               in.alignLag + m_transfer.windowLength() + m_rampSettle, measN, again);
        m_rampWaiting = ! asked;
        m_stimulusSeen = id;
        m_rampPlaying  = true;
        const int64_t firstAligned = m_align.firstAligned (in.numSmp, in.alignLag);
        const bool    real  = ! m_align.staleWithin (firstAligned, firstAligned + measN - 1);
        // The aligned Pre is alignLag samples older: that much earlier in the cycle.
        const int64_t cycle = m_preIn.cycleLength;
        const int64_t pos   = cycle > 0 ? (((int64_t) m_preIn.dynEnvPos + in.preOffset - in.alignLag) % cycle + cycle) % cycle : 0;
        // A ramp that jumps back holds at the bottom after the rise: the
        // asked settings say which, and only blocks played with them count.
        m_transfer.push (m_anaPreAligned.data(), m_anaPost.data(), measN, (uint32_t) pos,
                         m_preIn.riseLength, (uint32_t) cycle, asked && real, ! m_asked.rampBack());
    }

    // The step, as the ramp: only blocks Pre played with the step asked
    // for, a window after the aligned Pre has caught up with them (on new
    // settings, and whenever the step starts), and no stale Pre.
    const bool stepPlays = dynMode == pns::StimLevelStep && m_preIn.cycleLength > 0;
    if (! stepPlays) m_stepPlaying = false;
    if (stepPlays)
    {
        const double   sr = measSampleRate();
        const uint32_t id = m_asked.stimulusId();
        if (! m_stepPlaying) m_envelope.restartCycle();   // the plugin comes to it from whatever it did
        const bool asked = m_stepMatch.accept (true, (double) m_preIn.stimulusId, (double) id,
                                               in.alignLag + pns::EnvelopeEngine::kMaxWin, measN,
                                               id != m_stepSeen || ! m_stepPlaying);
        m_stepSeen    = id;
        m_stepPlaying = true;
        const int64_t firstAligned = m_align.firstAligned (in.numSmp, in.alignLag);
        const bool    real  = ! m_align.staleWithin (firstAligned, firstAligned + measN - 1);
        // The aligned Pre is alignLag samples older: that much earlier in the cycle.
        const int64_t cycle = m_preIn.cycleLength;
        const int64_t pos   = (((int64_t) m_preIn.dynEnvPos + in.preOffset - in.alignLag) % cycle + cycle) % cycle;
        m_envelope.push (m_anaPreAligned.data(), m_anaPost.data(), measN, (uint32_t) pos, (uint32_t) cycle, sr,
                         asked && real, pns::EnvelopeEngine::windowFor (m_asked.stepToneHz(), sr));
    }
}

// The sweep, every block: aligned Pre and Post, with where they fall in
// Pre's cycle (the aligned Pre is alignLag samples older, so that much
// earlier in it). Only while measuring and while Pre plays the sweep the
// engine records (its length, at the engine's rate); otherwise the capture
// under way is dropped. A block whose aligned Pre isn't all real, current
// Pre goes in as invalid, and the cycle it is in is dropped.
void PlugNspectrPostProcessor::pushSweepBlock (const AnaBlock& in)
{
    const int measN = juce::jmin (in.preSmp, in.numSmp);
    const int cycle = m_sweep.cycleSamples();
    const bool running = in.preReady && measN > 0 && cycle > 0
                      && m_preIn.dynModeActive == pns::StimSweep
                      && (int) m_preIn.sweepLength == m_sweep.length()
                      && std::abs (m_preIn.sampleRate - m_measSampleRate.load()) <= 0.5;
    m_sweepRunning.store (running);
    if (! running || ! m_sweepMeasuring.load()) { m_sweep.idle(); return; }
    const int64_t firstAligned = m_align.firstAligned (in.numSmp, in.alignLag);
    const bool    real = ! m_align.staleWithin (firstAligned, firstAligned + measN - 1);
    const int64_t pos  = ((int64_t) m_preIn.dynEnvPos + in.preOffset - in.alignLag) % cycle;
    m_sweep.push (m_anaPreAligned.data(), m_anaPost.data(), measN, (int) ((pos + cycle) % cycle), real);
}

pns::PNS_CmdBlock PlugNspectrPostProcessor::withSweepCommand (pns::PNS_CmdBlock c) const
{
    const bool other = c.testToneActive != 0 || c.measureActive != 0 || c.dynMeasureMode != pns::StimOff;
    if (! m_sweepMeasuring.load() || other) return c;
    c.dynMeasureMode  = pns::StimSweep;
    c.sweepLength     = (uint32_t) m_sweep.length();
    c.testToneLevelDb = m_sweepAnalyser.driveFamilyOn() ? m_sweepAnalyser.nextDriveLevelDb() : m_sweepLevelDb.load();
    return c;
}

// RMS for the dynamics display, on the derived analysis channel.
// The mean square of x's valid samples (pns::InvalidOutputWatch), or -1 when
// none is or the sum overflows: such a block is left out, so a level read
// from it holds rather than turning NaN for good in a view's smoothing (#138).
static double validMeanSquare (const float* x, int n)
{
    double sumSq = 0.0;
    int    k = 0;
    for (int i = 0; i < n; ++i)
        if (! pns::InvalidOutputWatch::invalid (x[i])) { sumSq += (double) x[i] * x[i]; ++k; }
    return k > 0 && std::isfinite (sumSq) ? sumSq / k : -1.0;
}

void PlugNspectrPostProcessor::updateBlockRms (const AnaBlock& in)
{
    const double postMs = validMeanSquare (m_anaPost.data(), in.numSmp);
    if (postMs < 0.0) return;   // held: nothing valid from the plugin
    const float postDb = 20.0f * std::log10 (juce::jmax ((float) std::sqrt (postMs), 1.0e-6f));

    float preDb    = -90.0f;
    bool  preValid = false;
    if (in.preSmp > 0)
    {
        const double preMs = validMeanSquare (m_anaPre.data(), in.preSmp);
        if (preMs < 0.0)
        {
            const auto last = getRms();   // Pre's level holds; Post's still moves
            preDb = last.preDb;
            preValid = last.preValid;
        }
        else
        {
            preDb   = 20.0f * std::log10 (juce::jmax ((float) std::sqrt (preMs), 1.0e-6f));
            preValid = true;
        }
    }
    publishRms ({ preDb, postDb, preValid });
}

// Post's level before the channel is derived: the loudest of its raw
// channels. Lets the Tone view tell "Side is empty" from "no audio".
static double loudestRawMeanSquare (const juce::AudioBuffer<float>& buffer, int numCh, int numSmp)
{
    double most = -1.0;   // -1: no channel valid
    for (int c = 0; c < numCh; ++c)
        most = juce::jmax (most, validMeanSquare (buffer.getReadPointer (c), numSmp));
    return most;
}

void PlugNspectrPostProcessor::updatePostInputLevel (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    const double most = loudestRawMeanSquare (buffer, in.numCh, in.numSmp);
    if (most < 0.0) return;   // held: nothing valid from the plugin (#138)
    m_postInputDb.store (10.0f * std::log10 (juce::jmax ((float) most, 1.0e-12f)));
}

// Whether the analysis channel is silent while Post has audio (#164). Read
// before playDifference or Before/After replace Post's output.
void PlugNspectrPostProcessor::updateChannelSilence (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    const pns::ChannelSilence::Levels post { loudestRawMeanSquare (buffer, in.numCh, in.numSmp),
                                             validMeanSquare (m_anaPost.data(), in.numSmp) };
    if (post.inputMs < 0.0 || post.channelMs < 0.0) return;   // held: nothing valid from the plugin (#138)
    pns::ChannelSilence::Levels pre;
    const bool hasPre = in.preSmp > 0 && preLevels (in, pre);
    m_channelSilence.push (post, hasPre ? &pre : nullptr, in.numSmp, getSampleRate(), in.mode);
    m_silentChannel.store (m_channelSilence.silent() ? m_channelSilence.mode() : kNoSilentChannel);
}

// Pre's levels for the silent-channel check: its loudest raw channel and its
// derived channel. False where Pre's block holds nothing valid.
bool PlugNspectrPostProcessor::preLevels (const AnaBlock& in, pns::ChannelSilence::Levels& out) const
{
    out.inputMs = juce::jmax (validMeanSquare (in.preRaw0, in.preSmp), validMeanSquare (in.preRaw1, in.preSmp));
    out.channelMs = validMeanSquare (m_anaPre.data(), in.preSmp);
    return out.inputMs >= 0.0 && out.channelMs >= 0.0;
}

// Listen to the difference (backlog #53; PnsListen.h). Never in an offline
// render: a bounce must be the track.
void PlugNspectrPostProcessor::playDifference (juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    const bool   listen = m_nullListen.load() && m_nullActive.load() && ! isNonRealtime();
    const double sr     = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
    // Nothing to play (and so nothing written): the buffer isn't touched.
    const bool   quiet  = ! listen && m_listen.mix() <= 0.0f;
    m_listen.play (quiet ? nullptr : buffer.getArrayOfWritePointers(), buffer.getNumChannels(), in.numSmp, m_anaNull.data(),
                   m_anaReal.data(), m_anaGateOk.data(), listen, m_nullLive, sr);
}

// The loudness of Post's own output (before any listening) and of the
// aligned Pre, on real Pre only.
void PlugNspectrPostProcessor::measureBeforeAfter (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    // Play after a stop starts a new match. The one held over the stop may
    // be from other audio, or another setting of the plugin, and would turn
    // After down until a new one formed. Before stays silent meanwhile, and
    // After starts at its own level rather than gliding up from the old match.
    // Only a stop of a quarter of a second or more: a host that reports one
    // stopped block at a loop or a locate keeps its match.
    if (! m_transportPlaying.load())
        m_baStopped += (juce::int64) in.numSmp;
    else
    {
        const double sr = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
        if (m_baStopped > 0 && m_baStopped >= (juce::int64) (0.25 * sr))
            m_ba.forgetMatch();
        m_baStopped = 0;
    }

    const int n = in.numSmp, outCh = buffer.getNumChannels();
    if (n <= 0 || outCh <= 0) return;
    const bool allReal = alignedRealFlags (n, in.alignLag, m_baReal.data(), m_baGateOk.data());
    const float* postL = buffer.getReadPointer (0);
    const float* postR = outCh > 1 ? buffer.getReadPointer (1) : postL;
    m_ba.measure (postL, postR, m_anaPreAlignedL.data(), m_anaPreAlignedR.data(), n, allReal, outCh == 1);
    const float none = std::numeric_limits<float>::quiet_NaN();
    m_baReadout.store ({ m_ba.matchValid()   ? m_ba.matchDb() : none,
                         m_ba.matchInForce() ? m_ba.matchDb() : none });
}

void PlugNspectrPostProcessor::playBeforeAfter (juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    // An offline render is the track from its first sample: no fade out of
    // the monitor into it.
    if (isNonRealtime()) { m_ba.reset(); return; }
    const bool active = m_baOn.load() && ! (m_nullListen.load() && m_nullActive.load());
    m_ba.process (buffer.getArrayOfWritePointers(), juce::jmin (buffer.getNumChannels(), pns::kMaxChannels),
                  m_anaPreAlignedL.data(), m_anaPreAlignedR.data(), m_baReal.data(), m_baGateOk.data(),
                  in.numSmp, active, m_baBefore.load(), m_baMatch.load(), m_listen.held());
}

void PlugNspectrPostProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    // Host bypass passes Post's input through. Listening starts over from
    // Post when it comes back, faded, instead of jumping to the difference.
    m_listen.startFromPost();
    m_ba.reset();
    juce::AudioProcessor::processBlockBypassed (buffer, midi);
}

void PlugNspectrPostProcessor::injectProgramBlock (const juce::AudioBuffer<float>& pre,
                                                   juce::AudioBuffer<float>& post)
{
    injectProgramBlock (pre, post, {});   // programme material, no stimulus
}

void PlugNspectrPostProcessor::injectPreBlockForTest (const juce::AudioBuffer<float>& pre,
                                                      juce::AudioBuffer<float>& post, const PreStimulus& stim)
{
    jassert (pre.getNumSamples() <= pns::kMaxSamples && post.getNumSamples() <= kAnaBlock);
    m_preIn.numChannels   = juce::jmin (pre.getNumChannels(), pns::kMaxChannels);
    m_preIn.numSamples    = pre.getNumSamples();
    m_preIn.sampleRate    = getSampleRate();
    m_preIn.dynModeActive = stim.mode;
    m_preIn.dynEnvPos     = stim.position;
    m_preIn.stimulusId    = stim.stimulusId;
    m_preIn.cycleLength   = stim.cycleLength;
    m_preIn.riseLength    = stim.riseLength;
    for (int c = 0; c < m_preIn.numChannels; ++c)
        std::copy_n (pre.getReadPointer (c), pre.getNumSamples(), m_preIn.preData[c]);
    watchPluginOutput (post);
    analyseBlock (post, true, 0);
}

void PlugNspectrPostProcessor::injectPostOnlyBlockForTest (juce::AudioBuffer<float>& post)
{
    watchPluginOutput (post);
    for (int start = 0; start < post.getNumSamples(); start += kAnaBlock)
    {
        juce::AudioBuffer<float> view (post.getArrayOfWritePointers(), post.getNumChannels(),
                                       start, juce::jmin (kAnaBlock, post.getNumSamples() - start));
        analyseBlock (view, false, start);
    }
}

void PlugNspectrPostProcessor::injectProgramBlock (const juce::AudioBuffer<float>& pre,
                                                   juce::AudioBuffer<float>& post, const PreStimulus& stim)
{
    // As processBlock: one Pre block per host block (at most a payload's
    // worth), analysed in kAnaBlock pieces at their offset into it.
    const int n  = juce::jmin (pre.getNumSamples(), post.getNumSamples());
    const int ch = juce::jmin (pre.getNumChannels(), pns::kMaxChannels);
    watchPluginOutput (post);
    for (int block = 0; block < n; block += pns::kMaxSamples)
    {
        const int len = juce::jmin (pns::kMaxSamples, n - block);
        m_preIn.numChannels   = ch;
        m_preIn.numSamples    = len;
        m_preIn.sampleRate    = getSampleRate();
        m_preIn.dynModeActive = stim.mode;
        m_preIn.dynEnvPos     = stim.position + (uint32_t) block;
        m_preIn.sweepLength   = stim.sweepLength;
        m_preIn.noiseLevelDb  = stim.noiseLevelDb;
        m_preIn.stimulusId    = stim.stimulusId;
        m_preIn.cycleLength   = stim.cycleLength;
        m_preIn.riseLength    = stim.riseLength;
        for (int c = 0; c < ch; ++c)
            std::copy_n (pre.getReadPointer (c, block), len, m_preIn.preData[c]);
        for (int start = 0; start < len; start += kAnaBlock)
        {
            juce::AudioBuffer<float> view (post.getArrayOfWritePointers(), post.getNumChannels(),
                                           block + start, juce::jmin (kAnaBlock, len - start));
            analyseBlock (view, true, start);
        }
    }
}

void PlugNspectrPostProcessor::injectTestCapture (const juce::AudioBuffer<float>& pre,
                                                  const juce::AudioBuffer<float>& post,
                                                  float preDb, float postDb)
{
    {
        const int n    = post.getNumSamples();
        const int preN = pre.getNumSamples();
        auto ch = [] (const juce::AudioBuffer<float>& b, int c) -> const float*
                  { return b.getNumChannels() > c ? b.getReadPointer (c) : nullptr; };
        m_capture.write (ch (post, 0), ch (post, kCapL), ch (post, kCapR),
                         ch (pre,  0), ch (pre,  kCapL), ch (pre,  kCapR),
                         n, preN);
    }
    {
        publishRms ({ preDb, postDb, true });
    }
}

int PlugNspectrPostProcessor::getToneSpectra (std::array<float, kNumSpecBins>& outPre,
                                              std::array<float, kNumSpecBins>& outPost,
                                              std::array<float, kNumSpecBins>& outPreRef) const
{
    return m_tone.read (outPre, outPost, outPreRef);
}

PlugNspectrPostProcessor::RmsPair PlugNspectrPostProcessor::getRms() const
{
    return unpackRms (m_lastRms.load (std::memory_order_relaxed));
}

static_assert (std::atomic<uint64_t>::is_always_lock_free, "the audio thread publishes the levels without a lock");

uint64_t PlugNspectrPostProcessor::packRms (const RmsPair& r) noexcept
{
    const float pre = r.preValid ? r.preDb : std::numeric_limits<float>::quiet_NaN();
    uint32_t a = 0, b = 0;
    std::memcpy (&a, &pre, sizeof a);
    std::memcpy (&b, &r.postDb, sizeof b);
    return (uint64_t) a << 32 | b;
}

PlugNspectrPostProcessor::RmsPair PlugNspectrPostProcessor::unpackRms (uint64_t bits) noexcept
{
    const auto a = (uint32_t) (bits >> 32), b = (uint32_t) bits;
    RmsPair r;
    float pre = 0.0f;
    std::memcpy (&pre, &a, sizeof pre);
    std::memcpy (&r.postDb, &b, sizeof r.postDb);
    r.preValid = ! std::isnan (pre);
    if (r.preValid) r.preDb = pre;
    return r;
}

void PlugNspectrPostProcessor::injectStereoBlock (const float* preL, const float* preR,
                                                  const float* postL, const float* postR,
                                                  int n)
{
    // The caller is explicitly supplying an L/R pair, so this counts as a stereo
    // source — real mono detection stays in processBlock (numCh/preCh).
    m_stereoSource.store (true);
    m_stereo.push (pns::StereoImage::Pre,  preL,  preR,  n);
    m_stereo.push (pns::StereoImage::Post, postL, postR, n);
}

void PlugNspectrPostProcessor::getStereo (StereoResult& out) const
{
    m_stereo.read (out);
    out.stereoSource = m_stereoSource.load();
}

void PlugNspectrPostProcessor::resetStereo()
{
    m_stereo.reset();
}

//==============================================================================
// Saved state. <PlugNspectrPostState version="1" channelMode=".." eqFftSize="..">
// with the editor's tree as a <UI> child. Unknown properties and children are
// ignored on load, and missing ones keep their defaults (PnsState.h).
void PlugNspectrPostProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::ValueTree root (kStateTag);
    root.setProperty ("version",     kStateVersion,     nullptr);
    root.setProperty ("channelMode", getChannelMode(),  nullptr);
    root.setProperty ("eqFftSize",   getEqFftSize(),    nullptr);
    root.setProperty ("thdnBand",    pns::analysis::kThdnBands[thdnBand()].key, nullptr);
    root.setProperty ("sweepLength", pns::sweep::kLengths[getSweepLength()].key, nullptr);
    root.setProperty ("driveLevels", pns::state::encodeFloats (getDriveLevels()), nullptr);
    root.setProperty ("loudnessMatch", isLoudnessMatchOn(), nullptr);
    root.appendChild (getUiState(), nullptr);
    root.appendChild (m_refs.toTree(), nullptr);
    if (auto xml = root.createXml())
        copyXmlToBinary (*xml, dest);
}

void PlugNspectrPostProcessor::setStateInformation (const void* data, int size)
{
    if (data == nullptr || size <= 0) return;
    const auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (kStateTag)) return;   // not ours: keep the defaults
    const auto root = juce::ValueTree::fromXml (*xml);
    if (! root.isValid() || (int) root.getProperty ("version", 0) < 1) return;

    if (root.hasProperty ("channelMode")) setChannelMode ((int) root["channelMode"]);
    if (root.hasProperty ("eqFftSize"))   setEqFftSize   ((int) root["eqFftSize"]);
    setThdnBand    (pns::postState::thdnBand    (root["thdnBand"]));
    setSweepLength (pns::postState::sweepLength (root["sweepLength"]));
    {
        // The drive levels (#62): the project's, or the defaults for one
        // saved before them or holding a set DriveFamily refuses.
        std::vector<float> levels;
        if (! (pns::state::decodeFloats (root["driveLevels"].toString(), levels) && setDriveLevels (levels)))
            setDriveLevels (pns::drive::defaultLevels());
        // The family is a run, not a setting: a project loads with it off,
        // whatever an older build saved, so no sweep starts with no view
        // asking for it.
        setDriveFamilyOn (false);
        setLoudnessMatchOn ((bool) root.getProperty ("loudnessMatch", true));
        // A comparison is never carried into a loaded project, which may have
        // the match off: Before would play unmatched at once. Back to After.
        setBeforeAfterOn (false);
        setHearBefore (false);
    }
    // New tree, curves and generation together.
    m_uiState.load (root.getChildWithName ("UI"), [&] (int gen)
    {
        // The reference curves: a state from before them has none, and each tab
        // may bring its old frozen curve in once, for this load (Store::allowLegacy).
        m_refs.fromTree (root.getChildWithName ("References"), gen);
        if ((int) root.getProperty ("version", 0) < 2) m_refs.allowLegacy (gen);
    });
}

juce::ValueTree PlugNspectrPostProcessor::getUiState() const
{
    return m_uiState.get();
}

void PlugNspectrPostProcessor::setUiState (const juce::ValueTree& ui)
{
    m_uiState.set (ui);
}

bool PlugNspectrPostProcessor::setUiStateFromEditor (const juce::ValueTree& ui, int gen)
{
    if (! m_uiState.setFromEditor (ui, gen)) return false;
    // Post has no parameters, so this is how a host learns the project changed
    // (VST3: setDirty). Without it a freeze could be lost with no save prompt.
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
    return true;
}
