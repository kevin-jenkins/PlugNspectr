/*
  ==============================================================================
    Biltroy Scope  –  PreProcessor.cpp
  ==============================================================================
*/

#include "PreProcessor.h"

#include "Engines/SweepPlan.h"   // the sweep Post analyses, by path: one plan for both

#include <cstring>   // std::memcpy
#include <cmath>

//==============================================================================
PreProcessor::PreProcessor()
    : AudioProcessor (BusesProperties()
                     .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                     .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
}

PreProcessor::~PreProcessor()
{
    m_waveBuilder.stopThread (-1);   // see releaseResources
    m_ipc.releasePre (m_instanceId);
    m_ipc.close();
}

//==============================================================================
void PreProcessor::prepareToPlay (double /*sampleRate*/, int /*samplesPerBlock*/)
{
    m_ipc.open();          // create-or-open the IPC segment, off the audio thread
    m_tonePhase = 0.0;
    // A new rate moves where the step and the ramp are in their cycles: they
    // start again, the ramp in its hold (the plugin may still be releasing).
    m_step.park();
    m_ramp.park();
    if (! m_waveBuilder.isThreadRunning()) m_waveBuilder.startThread (juce::Thread::Priority::low);
}

void PreProcessor::releaseResources()
{
    // It looks every few ms and a table takes a moment, so it stops as soon as
    // it runs. Never on a timeout: past one JUCE kills the thread, which can
    // leave the heap locked and the whole process stuck. On a busy machine a
    // low-priority thread can wait more than a second to run.
    m_waveBuilder.stopThread (-1);
    m_sending.store (false);   // stopped: nothing is being sent
    m_levelSum = 0.0;
    m_levelCount = 0;
    // Give up the claim, so another Pre can take over at once, but keep the
    // segment mapped: a host may call this off the message thread while the
    // editor reads the link status from it. The destructor unmaps it.
    m_ipc.releasePre (m_instanceId);
}

void PreProcessor::measureInput (const juce::AudioBuffer<float>& buffer)
{
    // Sum of squares over a fixed 50 ms window (several small blocks, or one
    // large one), published as the loudest window since the last read.
    const int n = buffer.getNumSamples(), chans = buffer.getNumChannels();
    if (n <= 0 || chans <= 0) return;
    double sq = 0.0;
    for (int ch = 0; ch < chans; ++ch)
    {
        const float* x = buffer.getReadPointer (ch);
        for (int i = 0; i < n; ++i) sq += (double) x[i] * (double) x[i];
    }
    m_levelSum   += sq / (double) chans;
    m_levelCount += n;
    const double sr = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
    if (m_levelCount < (int) (sr * 0.05)) return;
    double rms = std::sqrt (m_levelSum / (double) m_levelCount);
    m_levelSum = 0.0;
    m_levelCount = 0;
    if (! std::isfinite (rms) || rms > kMaxInputLevel) rms = kMaxInputLevel;   // inf or NaN: huge, never stuck
    if ((float) rms > m_inputLevel.load (std::memory_order_relaxed))
        m_inputLevel.store ((float) rms, std::memory_order_relaxed);
}

//==============================================================================
void PreProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                            juce::MidiBuffer& /*midiMessages*/)
{
    juce::ScopedNoDenormals noDenormals;

    // One pair only: if another Pre owns the segment, pass the audio through
    // untouched. Reading its commands here would play its test tone into this
    // track too.
    // The incoming audio's level, for the window, before a stimulus replaces
    // it, and whether or not this Pre is the one that sends.
    measureInput (buffer);

    if (! m_testCmd)
    {
        const bool owner = m_ipc.claimPre (m_instanceId, 500u);
        m_idle.store (m_ipc.isOpen() && ! owner);
        if (! owner) { m_sending.store (false); return; }
    }

    // Snapshot the current command (torn-free via the seqlock); tests inject directly.
    if (! m_testCmd)
        m_ipc.readCommand (m_cmd);

    generateStimulus (buffer);
    // Whatever generateStimulus played in place of the audio: the tone, the
    // noise, the sweep, the ramp or the step. StimThdSweep plays nothing.
    m_sending.store (m_cmd.testToneActive != 0 || m_cmd.measureActive != 0
                     || m_cmd.dynMeasureMode == scope::StimSweep
                     || m_cmd.dynMeasureMode == scope::StimLevelRamp
                     || m_cmd.dynMeasureMode == scope::StimLevelStep);

    // ── Publish the captured block + heartbeat to the IPC segment ─────────────
    // (skipped under test injection so the unit tests never touch the real segment)
    if (! m_testCmd)
    {
        m_sentBlock = m_ipc.writeBlock (buffer.getArrayOfReadPointers(),
                          buffer.getNumChannels(), buffer.getNumSamples(),
                          getSampleRate(), m_dynEnvBlockStart, m_cmd.dynMeasureMode,
                          publishedSweepLength(), m_noiseLevelPlaying, m_cmd.stimulusId,
                          m_stimCycle, m_rampRise);
        m_ipc.preHeartbeat();
    }
    // When test tone is active the buffer now contains the sine wave,
    // which passes through to the plugin-under-analysis as intended.
}

// The command's defaults are the step's own: today's step.
static_assert (scope::CmdBlock {}.stepLevelDb[0] == scope::StepShape {}.levelDb[0]
            && scope::CmdBlock {}.stepLevelDb[1] == scope::StepShape {}.levelDb[1]
            && scope::CmdBlock {}.stepLevelDb[2] == scope::StepShape {}.levelDb[2]
            && scope::CmdBlock {}.stepSeconds[0] == scope::StepShape {}.seconds[0]
            && scope::CmdBlock {}.stepSeconds[1] == scope::StepShape {}.seconds[1]
            && scope::CmdBlock {}.stepSeconds[2] == scope::StepShape {}.seconds[2]
            && scope::CmdBlock {}.stepToneHz     == scope::StepShape {}.toneHz,
               "CmdBlock's step defaults must be StepShape's");

// The command's defaults are the ramp's own: today's ramp.
static_assert (scope::CmdBlock {}.rampStartDb == scope::LevelRamp::Settings {}.startDb
            && scope::CmdBlock {}.rampEndDb   == scope::LevelRamp::Settings {}.endDb
            && scope::CmdBlock {}.rampToneHz  == scope::LevelRamp::Settings {}.toneHz
            && scope::CmdBlock {}.rampSeconds == scope::LevelRamp::Settings {}.seconds
            && scope::CmdBlock {}.rampBack    == 0u,
               "CmdBlock's ramp defaults must be LevelRamp's");
static_assert (scope::LevelRamp::kSettleSeconds == scope::kRampSettleSeconds,
               "Post waits the time Pre's ramp holds for");

//==============================================================================
// The stimulus the command asks for, into the buffer. The tone wins over
// every other stimulus; with none asked for, the audio passes untouched.
void PreProcessor::generateStimulus (juce::AudioBuffer<float>& buffer)
{
    const bool toneActive    = (m_cmd.testToneActive != 0);
    const bool measureActive = (m_cmd.measureActive  != 0);
    const bool dynRamp       = (m_cmd.dynMeasureMode == scope::StimLevelRamp);
    const bool dynStep       = (m_cmd.dynMeasureMode == scope::StimLevelStep);
    const bool sweep         = (m_cmd.dynMeasureMode == scope::StimSweep);

    // Park each dynamic stimulus at its start whenever it is not generating,
    // so each (re)arm begins from the beginning (Compression -60 dB,
    // Attack/Release cycle start) instead of resuming mid-cycle.
    if (! (dynStep && ! toneActive))
        m_step.park();
    if (! (dynRamp && ! toneActive))
        m_ramp.park();
    if (! (sweep && ! toneActive))
        m_sweepPos = 0;
    m_noiseLevelPlaying = scope::kNoNoiseDb;   // playNoise sets it when the noise plays
    m_stimCycle = m_rampRise = 0;            // playLevelRamp / playLevelStep set them while playing

    if (toneActive)         playTone (buffer);
    else if (sweep)         playSweep (buffer);
    else if (dynStep)       playLevelStep (buffer);
    else if (dynRamp)       playLevelRamp (buffer);
    else if (measureActive) playNoise (buffer);
    else                    m_tonePhase = 0.0;
    if (! toneActive) { m_twinTone.reset(); m_testWave.reset(); }   // each start begins at phase 0
}

// The command's level (dBFS). Post writes it in the same command that starts
// a stimulus, so 0 dBFS is a real setting (it used to be mistaken for "unset"
// and played at -6 dBFS); only keep it inside a sane range.
// The sweep length to report with the block: the one playing (the command's,
// clamped), so Post never waits on an index Pre doesn't play.
uint32_t PreProcessor::publishedSweepLength() const
{
    return (uint32_t) juce::jmax (0, m_sweepLengthPlaying);
}

double PreProcessor::commandLevelDb() const
{
    return std::isfinite (m_cmd.testToneLevelDb) ? juce::jlimit (-90.0, 0.0, m_cmd.testToneLevelDb) : -6.0;
}

// The exponential sine sweep (SweepPlan.h) at the command's level and
// length, cycle after cycle (each the sweep and then its silent gap). The
// position in the cycle at the block's start is published, so Post knows
// where each block falls. A new length or level starts a new cycle: one
// capture is one level.
void PreProcessor::playSweep (juce::AudioBuffer<float>& buffer)
{
    const int lengthIndex = juce::jlimit (0, scope::sweep::kNumLengths - 1, (int) m_cmd.sweepLength);
    const auto plan = scope::sweep::planFor (getSampleRate(), scope::sweep::kLengths[lengthIndex].seconds);
    if (! plan.valid) { buffer.clear(); return; }
    const double levelDb = commandLevelDb();
    if (lengthIndex != m_sweepLengthPlaying || levelDb != m_sweepLevelPlaying || m_sweepPos >= plan.cycleSamples)
        m_sweepPos = 0;
    m_sweepLengthPlaying = lengthIndex;
    m_sweepLevelPlaying  = levelDb;
    m_dynEnvBlockStart   = (uint32_t) m_sweepPos;

    const double amp = std::pow (10.0, levelDb / 20.0);
    float* ch0 = buffer.getWritePointer (0);
    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        ch0[i] = (float) (amp * scope::sweep::sample (plan, m_sweepPos));
        if (++m_sweepPos == plan.cycleSamples) m_sweepPos = 0;
    }
    routeStimulus (buffer);
}

void PreProcessor::playLevelStep (juce::AudioBuffer<float>& buffer)
{
    const auto shape = scope::StepShape::of (m_cmd.stepLevelDb, m_cmd.stepSeconds, m_cmd.stepToneHz, getSampleRate());
    m_step.render (buffer.getWritePointer (0), buffer.getNumSamples(), getSampleRate(), m_tonePhase, shape);
    m_dynEnvBlockStart = m_step.blockStart();
    m_stimCycle        = m_step.cycleLength();
    routeStimulus (buffer);
}

void PreProcessor::playLevelRamp (juce::AudioBuffer<float>& buffer)
{
    const scope::LevelRamp::Settings asked { m_cmd.rampStartDb, m_cmd.rampEndDb, m_cmd.rampToneHz,
                                           m_cmd.rampSeconds, m_cmd.rampBack != 0 };
    m_ramp.render (buffer.getWritePointer (0), buffer.getNumSamples(), getSampleRate(), m_tonePhase, asked);
    m_dynEnvBlockStart = m_ramp.blockStart();
    m_stimCycle        = m_ramp.cycleLength();
    m_rampRise         = m_ramp.riseLength();
    routeStimulus (buffer);
}

void PreProcessor::playNoise (juce::AudioBuffer<float>& buffer)
{
    // White-noise stimulus for the EQ Curve (linear) measurement. Generated
    // here so it passes through the plugin under analysis before Post
    // measures the transfer function. Independent noise per channel when the
    // routing asks for it (StimStereo); otherwise routed like the others.
    // At the command's level, which is reported with the block so Post can
    // tell blocks played before a level change.
    m_noiseLevelPlaying = scope::clampNoiseLevelDb (m_cmd.noiseLevelDb);
    const float amp = (float) std::pow (10.0, m_noiseLevelPlaying / 20.0);
    const bool stereo = m_cmd.stimRouting == scope::StimStereo && buffer.getNumChannels() > 1;
    m_noise.render (buffer.getWritePointer (0), stereo ? buffer.getWritePointer (1) : nullptr,
                    buffer.getNumSamples(), amp);
    if (! stereo)
        routeStimulus (buffer);
}

void PreProcessor::playTone (juce::AudioBuffer<float>& buffer)
{
    // Not a wave now (the sine, a twin tone): the next wave starts afresh,
    // bridged from this tone, not silent.
    if (! scope::TestWaveGenerator::isWave (m_cmd.toneShape)) m_testWave.standBy();
    if (const auto* imdStandard = scope::imd::standardFor (m_cmd.toneShape))
    {
        playTwinTone (buffer, *imdStandard);
        return;
    }
    const double sr        = getSampleRate();
    const double frequency = m_cmd.testToneFrequency;
    const double freq      = std::isfinite (frequency) ? juce::jlimit (20.0, 20000.0, frequency) : 1000.0;
    if (scope::TestWaveGenerator::isWave (m_cmd.toneShape))
    {
        m_testWave.render (buffer.getWritePointer (0), buffer.getNumSamples(), m_cmd.toneShape, freq, sr,
                           std::pow (10.0, commandLevelDb() / 20.0));
        routeStimulus (buffer);
        return;
    }
    const double phaseInc  = (2.0 * juce::MathConstants<double>::pi * freq) / sr;
    const float kAmp = (float) std::pow (10.0, commandLevelDb() / 20.0);

    const int numSmp = buffer.getNumSamples();

    // Generate sine into channel 0, then copy to remaining channels.
    float* ch0 = buffer.getWritePointer (0);
    for (int i = 0; i < numSmp; ++i)
    {
        m_tonePhase += phaseInc;
        if (m_tonePhase > juce::MathConstants<double>::twoPi) m_tonePhase -= juce::MathConstants<double>::twoPi;
        ch0[i] = kAmp * (float) std::sin (m_tonePhase);
    }
    routeStimulus (buffer);
}

// The twin tone of an intermodulation standard (Imd.h), its peak at the
// command's level; its frequencies follow from the standard and the rate.
void PreProcessor::playTwinTone (juce::AudioBuffer<float>& buffer, const scope::imd::Standard& s)
{
    m_twinTone.render (buffer.getWritePointer (0), buffer.getNumSamples(), s, getSampleRate(),
                       std::pow (10.0, commandLevelDb() / 20.0));
    routeStimulus (buffer);
}

//==============================================================================
void PreProcessor::routeStimulus (juce::AudioBuffer<float>& buffer)
{
    const int numCh = buffer.getNumChannels(), numSmp = buffer.getNumSamples();
    if (numCh < 2) return;                       // mono bus: the one channel is the stimulus
    const float* l = buffer.getReadPointer (0);
    float*       r = buffer.getWritePointer (1);
    switch (m_cmd.stimRouting)
    {
        case scope::StimLeft:
            std::fill (r, r + numSmp, 0.0f);
            break;
        case scope::StimRight:
            std::memcpy (r, l, (size_t) numSmp * sizeof (float));
            buffer.clear (0, 0, numSmp);
            break;
        case scope::StimSide:
            for (int i = 0; i < numSmp; ++i) r[i] = -l[i];
            break;
        default:                                 // in phase (and StimStereo for non-noise)
            std::memcpy (r, l, (size_t) numSmp * sizeof (float));
            break;
    }
    for (int ch = 2; ch < numCh; ++ch)           // wider buses: copy L into the rest
        std::memcpy (buffer.getWritePointer (ch), buffer.getReadPointer (0),
                     (size_t) numSmp * sizeof (float));
}

//==============================================================================
void PreProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml (kStateTag);
    xml.setAttribute ("version", kStateVersion);
    copyXmlToBinary (xml, dest);
}

void PreProcessor::setStateInformation (const void* data, int size)
{
    if (data == nullptr || size <= 0) return;
    const auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (kStateTag)) return;   // not ours: ignore
    m_loadedStateVersion = xml->getIntAttribute ("version", 0);
}
