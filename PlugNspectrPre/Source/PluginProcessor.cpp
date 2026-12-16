/*
  ==============================================================================
    PlugNspectrPre  –  PluginProcessor.cpp
  ==============================================================================
*/

#include "PluginProcessor.h"
#ifndef PNS_HEADLESS_TESTS          // editor-free in the unit-test target
#include "PluginEditor.h"
#endif

#include "../../PlugNspectrPost/Source/PnsSweepPlan.h"   // the sweep Post analyses, by path: one plan for both

#include <cstring>   // std::memcpy
#include <cmath>

//==============================================================================
PlugNspectrPreProcessor::PlugNspectrPreProcessor()
#ifndef JucePlugin_PreferredChannelConfigurations
    : AudioProcessor (BusesProperties()
                     .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                     .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
#endif
{
}

PlugNspectrPreProcessor::~PlugNspectrPreProcessor()
{
    m_ipc.releasePre (m_instanceId);
    m_ipc.close();
}

//==============================================================================
void PlugNspectrPreProcessor::prepareToPlay (double /*sampleRate*/, int /*samplesPerBlock*/)
{
    m_ipc.open();          // create-or-open the IPC segment, off the audio thread
    m_tonePhase = 0.0;
}

void PlugNspectrPreProcessor::releaseResources()
{
    m_ipc.releasePre (m_instanceId);
    m_ipc.close();
}

#ifndef JucePlugin_PreferredChannelConfigurations
bool PlugNspectrPreProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // Accept mono or stereo; input layout must match output layout.
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    return layouts.getMainOutputChannelSet() == layouts.getMainInputChannelSet();
}
#endif

//==============================================================================
void PlugNspectrPreProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                            juce::MidiBuffer& /*midiMessages*/)
{
    juce::ScopedNoDenormals noDenormals;

    // One pair only: if another Pre owns the segment, pass the audio through
    // untouched. Reading its commands here would play its test tone into this
    // track too.
    if (! m_testCmd)
    {
        const bool owner = m_ipc.claimPre (m_instanceId, 500u);
        m_idle.store (m_ipc.isOpen() && ! owner);
        if (! owner) return;
    }

    // Snapshot the current command (torn-free via the seqlock); tests inject directly.
    if (! m_testCmd)
        m_ipc.readCommand (m_cmd);

    generateStimulus (buffer);

    // ── Publish the captured block + heartbeat to the IPC segment ─────────────
    // (skipped under test injection so the unit tests never touch the real segment)
    if (! m_testCmd)
    {
        m_ipc.writeBlock (buffer.getArrayOfReadPointers(),
                          buffer.getNumChannels(), buffer.getNumSamples(),
                          getSampleRate(), m_dynEnvBlockStart, m_cmd.dynMeasureMode,
                          publishedSweepLength());
        m_ipc.preHeartbeat();
    }
    // When test tone is active the buffer now contains the sine wave,
    // which passes through to the plugin-under-analysis as intended.
}

//==============================================================================
// The stimulus the command asks for, into the buffer. The tone wins over
// every other stimulus; with none asked for, the audio passes untouched.
void PlugNspectrPreProcessor::generateStimulus (juce::AudioBuffer<float>& buffer)
{
    const bool toneActive    = (m_cmd.testToneActive != 0);
    const bool measureActive = (m_cmd.measureActive  != 0);
    const bool dynRamp       = (m_cmd.dynMeasureMode == pns::StimLevelRamp);
    const bool dynStep       = (m_cmd.dynMeasureMode == pns::StimLevelStep);
    const bool thdSweep      = (m_cmd.dynMeasureMode == pns::StimThdSweep);
    const bool sweep         = (m_cmd.dynMeasureMode == pns::StimSweep);

    // Park the shared sweep/ramp counter at the start whenever no dynamic stimulus
    // is generating, so each (re)arm begins from the beginning (Distortion 50 Hz,
    // Compression -60 dB, Attack/Release cycle start) instead of resuming mid-sweep.
    if (! ((thdSweep || dynStep || dynRamp) && ! toneActive))
        m_dynRampPhase = 0.0;
    if (! (sweep && ! toneActive))
        m_sweepPos = 0;

    if (toneActive)         playTone (buffer);
    else if (sweep)         playSweep (buffer);
    else if (thdSweep)      playThdSweep (buffer);
    else if (dynStep)       playLevelStep (buffer);
    else if (dynRamp)       playLevelRamp (buffer);
    else if (measureActive) playNoise (buffer);
    else                    m_tonePhase = 0.0;
}

// The command's level (dBFS). Post writes it in the same command that starts
// a stimulus, so 0 dBFS is a real setting (it used to be mistaken for "unset"
// and played at -6 dBFS); only keep it inside a sane range.
// The sweep length to report with the block: the one playing (the command's,
// clamped), so Post never waits on an index Pre doesn't play.
uint32_t PlugNspectrPreProcessor::publishedSweepLength() const
{
    return (uint32_t) juce::jmax (0, m_sweepLengthPlaying);
}

double PlugNspectrPreProcessor::commandLevelDb() const
{
    return std::isfinite (m_cmd.testToneLevelDb) ? juce::jlimit (-90.0, 0.0, m_cmd.testToneLevelDb) : -6.0;
}

// The exponential sine sweep (PnsSweepPlan.h) at the command's level and
// length, cycle after cycle (each the sweep and then its silent gap). The
// position in the cycle at the block's start is published, so Post knows
// where each block falls. A new length or level starts a new cycle: one
// capture is one level.
void PlugNspectrPreProcessor::playSweep (juce::AudioBuffer<float>& buffer)
{
    const int lengthIndex = juce::jlimit (0, pns::sweep::kNumLengths - 1, (int) m_cmd.sweepLength);
    const auto plan = pns::sweep::planFor (getSampleRate(), pns::sweep::kLengths[lengthIndex].seconds);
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
        ch0[i] = (float) (amp * pns::sweep::sample (plan, m_sweepPos));
        if (++m_sweepPos == plan.cycleSamples) m_sweepPos = 0;
    }
    routeStimulus (buffer);
}

void PlugNspectrPreProcessor::playThdSweep (juce::AudioBuffer<float>& buffer)
{
    // STEPPED log sweep 50 Hz → 5 kHz: hold each of 100 frequencies for
    // ~0.15 s (long enough for a clean measurement FFT frame), so Post gets
    // an accurate THD per frequency. The held fundamental is published (Hz).
    const double sr      = getSampleRate();
    const double loHz = 50.0, hiHz = 5000.0;
    constexpr int kSteps = 100;
    const double holdLen = 0.15 * sr;
    const double sweepLen = holdLen * kSteps;
    const float  amp  = (float) std::pow (10.0, commandLevelDb() / 20.0);
    const int    numSmp = buffer.getNumSamples();

    const int    step0 = (int) (m_dynRampPhase / holdLen) % kSteps;
    const double fHz   = loHz * std::pow (hiHz / loHz, (double) step0 / (kSteps - 1));
    m_dynEnvBlockStart = (uint32_t) fHz;                       // held fundamental Hz
    const double phaseInc = (2.0 * juce::MathConstants<double>::pi * fHz) / sr;

    float* ch0 = buffer.getWritePointer (0);
    for (int i = 0; i < numSmp; ++i)
    {
        m_tonePhase += phaseInc;
        if (m_tonePhase > juce::MathConstants<double>::twoPi) m_tonePhase -= juce::MathConstants<double>::twoPi;
        ch0[i] = amp * (float) std::sin (m_tonePhase);

        m_dynRampPhase += 1.0;
        if (m_dynRampPhase >= sweepLen) m_dynRampPhase = 0.0;
    }
    routeStimulus (buffer);
}

void PlugNspectrPreProcessor::playLevelStep (juce::AudioBuffer<float>& buffer)
{
    // Level-stepped 1 kHz sine for attack/release measurement: HIGH (-10 dBFS)
    // for the first half-second of a 1 s cycle (step up → attack), LOW
    // (-40 dBFS) for the second half (step down → release). The cycle position
    // is published so Post can synchronously average GR vs time.
    const double sr       = getSampleRate();
    const double phaseInc = (2.0 * juce::MathConstants<double>::pi * 1000.0) / sr;
    const double period   = 1.0 * sr;
    const double half     = period * 0.5;
    const int    numSmp   = buffer.getNumSamples();

    m_dynEnvBlockStart = (uint32_t) m_dynRampPhase;   // reuse ramp counter as cycle pos

    float* ch0 = buffer.getWritePointer (0);
    for (int i = 0; i < numSmp; ++i)
    {
        m_tonePhase += phaseInc;
        if (m_tonePhase > juce::MathConstants<double>::twoPi) m_tonePhase -= juce::MathConstants<double>::twoPi;

        const double levelDb = (m_dynRampPhase < half) ? -10.0 : -40.0;
        const double amp     = std::pow (10.0, levelDb / 20.0);
        ch0[i] = (float) (amp * std::sin (m_tonePhase));

        m_dynRampPhase += 1.0;
        if (m_dynRampPhase >= period) m_dynRampPhase = 0.0;
    }
    routeStimulus (buffer);
}

void PlugNspectrPreProcessor::playLevelRamp (juce::AudioBuffer<float>& buffer)
{
    // Level-ramped 1 kHz sine: amplitude sweeps -60 → 0 dBFS over 6 s and
    // repeats. Slow enough for a compressor to settle, so Post can plot the
    // static transfer curve (output level vs input level).
    const double sr        = getSampleRate();
    const double phaseInc  = (2.0 * juce::MathConstants<double>::pi * 1000.0) / sr;
    const double rampLen   = 6.0 * sr;     // samples for a full sweep
    const int    numSmp    = buffer.getNumSamples();

    float* ch0 = buffer.getWritePointer (0);
    for (int i = 0; i < numSmp; ++i)
    {
        m_tonePhase += phaseInc;
        if (m_tonePhase > juce::MathConstants<double>::twoPi) m_tonePhase -= juce::MathConstants<double>::twoPi;

        const double tt      = m_dynRampPhase / rampLen;        // 0..1
        const double levelDb  = -60.0 + 60.0 * tt;
        const double amp      = std::pow (10.0, levelDb / 20.0);
        ch0[i] = (float) (amp * std::sin (m_tonePhase));

        m_dynRampPhase += 1.0;
        if (m_dynRampPhase >= rampLen) m_dynRampPhase = 0.0;
    }
    routeStimulus (buffer);
}

void PlugNspectrPreProcessor::playNoise (juce::AudioBuffer<float>& buffer)
{
    // White-noise stimulus for the Linear (magnitude/phase/group-delay)
    // measurement. Generated here so it passes through the plugin under
    // analysis before Post measures the transfer function.
    constexpr float kNoiseAmp = 0.25f;   // ~-12 dBFS
    const int numCh  = buffer.getNumChannels();
    const int numSmp = buffer.getNumSamples();

    float* ch0 = buffer.getWritePointer (0);
    for (int i = 0; i < numSmp; ++i)
        ch0[i] = kNoiseAmp * (m_noiseRng.nextFloat() * 2.0f - 1.0f);
    if (m_cmd.stimRouting == pns::StimStereo && numCh > 1)
    {
        // Independent noise per channel: Post solves the full 2x2 response
        // (L, R, and the crosstalk between them) from one measurement.
        float* ch1 = buffer.getWritePointer (1);
        for (int i = 0; i < numSmp; ++i)
            ch1[i] = kNoiseAmp * (m_noiseRngR.nextFloat() * 2.0f - 1.0f);
    }
    else
        routeStimulus (buffer);
}

void PlugNspectrPreProcessor::playTone (juce::AudioBuffer<float>& buffer)
{
    const double sr        = getSampleRate();
    const double frequency = m_cmd.testToneFrequency;
    const double freq      = juce::jlimit (20.0, 20000.0, frequency);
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

//==============================================================================
void PlugNspectrPreProcessor::routeStimulus (juce::AudioBuffer<float>& buffer)
{
    const int numCh = buffer.getNumChannels(), numSmp = buffer.getNumSamples();
    if (numCh < 2) return;                       // mono bus: the one channel is the stimulus
    const float* l = buffer.getReadPointer (0);
    float*       r = buffer.getWritePointer (1);
    switch (m_cmd.stimRouting)
    {
        case pns::StimLeft:
            std::fill (r, r + numSmp, 0.0f);
            break;
        case pns::StimRight:
            std::memcpy (r, l, (size_t) numSmp * sizeof (float));
            buffer.clear (0, 0, numSmp);
            break;
        case pns::StimSide:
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
void PlugNspectrPreProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement xml (kStateTag);
    xml.setAttribute ("version", kStateVersion);
    copyXmlToBinary (xml, dest);
}

void PlugNspectrPreProcessor::setStateInformation (const void* data, int size)
{
    if (data == nullptr || size <= 0) return;
    const auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (kStateTag)) return;   // not ours: ignore
    m_loadedStateVersion = xml->getIntAttribute ("version", 0);
}

//==============================================================================
juce::AudioProcessorEditor* PlugNspectrPreProcessor::createEditor()
{
#ifndef PNS_HEADLESS_TESTS
    return new PlugNspectrPreEditor (*this);
#else
    return nullptr;                 // unit-test target links no editor
#endif
}

//==============================================================================
// Entry point called by the host to create the plugin instance.
#ifndef PNS_NO_PLUGIN_ENTRY   // Biltroy Scope wraps this processor and has its own entry point
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PlugNspectrPreProcessor();
}
#endif
