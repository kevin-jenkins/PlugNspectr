/*
  ==============================================================================
    Biltroy Scope  –  PreProcessor.h

    Biltroy Scope's Pre role: passes the audio through *before* the plugin
    under analysis. On every processBlock it publishes the audio to Scope's
    shared-memory segment (scope::Transport, SharedMemoryBlock.h) so the Post
    role can compare the pre-signal against the post-signal, and plays any
    test stimulus Post requests over the same segment.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "Transport/SharedMemoryBlock.h"   // Scope's IPC, one copy for both roles
#include "Noise.h"
#include "LevelRamp.h"
#include "LevelStep.h"
#include "TwinTone.h"
#include "TestWave.h"

class PreProcessor  : public juce::AudioProcessor
{
public:
    //==========================================================================
    PreProcessor();
    ~PreProcessor() override;

    //==========================================================================
    void prepareToPlay   (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    //==========================================================================
    // Biltroy Scope wraps this processor and shows it in its own window.
    bool                        hasEditor()    const override { return false; }
    juce::AudioProcessorEditor* createEditor()       override { return nullptr; }

    // Returns true if the Post role has set a heartbeat within the last second.
    bool isPostConnected() const { return m_ipc.isPostAlive (1000u); }
    bool ipcOpenForTest() const { return m_ipc.isOpen(); }   // test seam
    void setIpcClockForTest (const uint32_t* nowMs) { m_ipc.setClockForTest (nowMs); }   // test seam

    // True while another Pre owns the shared segment. Only one pair is
    // supported, so this instance passes audio through untouched and sends
    // nothing until the other one stops.
    bool isIdle() const { return m_idle.load(); }

    // Audio thread, as the last thing in the host's call: when this block
    // ended, for the plugin's processing time. Only after a block this
    // Pre sent to Post.
    void stampBlockEnd (const scope::cpu::Moment& end, const scope::cpu::Cycle& cycle, uint64_t track)
    {
        if (std::exchange (m_sentBlock, false)) m_ipc.writePreEnd (end, cycle, track);
    }

    // For the window. True while this Pre plays a test signal in place of the
    // audio (the last block's command asked for one). Any thread.
    bool isSendingTestSignal() const { return m_sending.load(); }
    // The loudest 50 ms of incoming audio since the last call, as RMS (linear,
    // 0 for silence, at most kMaxInputLevel), before any test signal replaces
    // it. A fixed window, so the host's buffer size doesn't change the
    // reading. Resets it. Any thread.
    float takeInputLevel() { return m_inputLevel.exchange (0.0f); }
    static constexpr float kMaxInputLevel = 100.0f;   // +40 dBFS: a runaway signal reads as huge, not inf

    // Audio thread: a block the host passed through without processing
    // (bypass). Measures its level; nothing is being sent.
    void notePassThrough (const juce::AudioBuffer<float>& buffer)
    {
        measureInput (buffer);
        m_sending.store (false);
    }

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

    // Saved state. Pre has no settings
    // of its own today (Post drives it), so it saves a versioned, empty
    // <PlugNspectrPreState version="1"/>. That gives later releases a format
    // to add to, and lets them tell a Pre project apart from a foreign blob.
    static constexpr int         kStateVersion = 1;
    static constexpr const char* kStateTag     = "PlugNspectrPreState";
    void getStateInformation (juce::MemoryBlock&)    override;
    void setStateInformation (const void*, int)      override;
    int  loadedStateVersion() const { return m_loadedStateVersion; }   // 0: none loaded

    // Test seam — feed a command directly so the stimulus generators can be
    // driven without any shared memory (used by the unit tests).
    void setTestCommand (const scope::CmdBlock& c) { m_cmd = c; m_testCmd = true; }
    // What the last block published as its cycle position (dynEnvPos).
    uint32_t publishedPositionForTest() const { return m_dynEnvBlockStart; }
    // And the sweep length it reports with it (sweepLength).
    uint32_t publishedSweepLengthForTest() const { return publishedSweepLength(); }
    // And the noise level (scope::kNoNoiseDb while no noise plays).
    double publishedNoiseLevelForTest() const { return m_noiseLevelPlaying; }
    uint32_t publishedRampCycleForTest() const { return m_stimCycle; }
    uint32_t publishedStepCycleForTest() const { return m_stimCycle; }
    uint32_t publishedRampRiseForTest()  const { return m_rampRise; }

private:
    //==========================================================================
    scope::Transport     m_ipc;            // single cross-platform IPC segment
    scope::CmdBlock  m_cmd;            // latest command snapshot (read each block)
    bool               m_testCmd = false; // true -> use injected m_cmd, skip IPC read
    const uint32_t     m_instanceId = (uint32_t) juce::Random::getSystemRandom().nextInt() | 1u;   // never 0
    std::atomic<bool>  m_idle { false };
    bool               m_sentBlock = false;   // audio thread: this block went to Post (stampBlockEnd)
    std::atomic<bool>  m_sending { false };
    std::atomic<float> m_inputLevel { 0.0f };
    double             m_levelSum = 0.0;   // audio thread: the window so far
    int                m_levelCount = 0;
    void measureInput (const juce::AudioBuffer<float>&);
    int                m_loadedStateVersion = 0;

    // Sine test-tone generator state
    double m_tonePhase = 0.0;
    // The twin tone the test tone plays for intermodulation (toneShape).
    scope::TwinToneGenerator m_twinTone;
    // The square, saw and triangle the test tone plays for the Waveform tab
    // (toneShape), and the worker that makes its tables off the audio
    // thread: it looks every few ms while prepared.
    scope::TestWaveGenerator m_testWave;
    // Normal priority, not low: releaseResources and the destructor wait for
    // it to stop (the host deactivating or removing Scope), and a
    // low-priority thread on a busy machine can go seconds without running.
    // It mostly sleeps, and the audio threads outrank it either way.
    static constexpr auto kWaveBuilderPriority = juce::Thread::Priority::normal;
    struct WaveBuilder : juce::Thread
    {
        explicit WaveBuilder (scope::TestWaveGenerator& g) : juce::Thread ("Scope test waves"), gen (g) {}
        // Every 5 ms while a wave plays; 50 times a second while none does.
        void run() override
        {
            ranAt.store (static_cast<int> (getPriority()));
            while (! threadShouldExit())
            {
                if (hookForTest) hookForTest();
                if (! gen.build()) wait (gen.wanted() ? 5 : 20);
            }
        }
        scope::TestWaveGenerator& gen;
        std::function<void()> hookForTest;   // set before prepareToPlay; read unguarded
        std::atomic<int> ranAt { -1 };       // its priority, as it read it (JUCE reads the calling thread's on macOS)
    };
    WaveBuilder m_waveBuilder { m_testWave };
public:
    int testWaveHarmonicsForTest() const { return m_testWave.playingHarmonics(); }
    // Test seam: the priority the test-wave worker runs at; -1 until it has run.
    int waveBuilderRanAtForTest() const { return m_waveBuilder.ranAt.load(); }
    // Test seam: run by the worker each time round, before it builds (set it
    // before prepareToPlay starts the worker).
    void setWaveBuilderHookForTest (std::function<void()> f)
    {
        jassert (! m_waveBuilder.isThreadRunning());
        m_waveBuilder.hookForTest = std::move (f);
    }
private:

    // White-noise measurement stimulus (Noise.h).
    scope::NoiseGenerator m_noise;
    double              m_noiseLevelPlaying = scope::kNoNoiseDb;   // dBFS, as published

    // Spreads the stimulus just generated into channel 0 across the bus as
    // m_cmd.stimRouting asks (see scope::StimRouting).
    void routeStimulus (juce::AudioBuffer<float>& buffer);

    // One function per stimulus; generateStimulus picks the one m_cmd asks for.
    void   generateStimulus (juce::AudioBuffer<float>& buffer);
    double commandLevelDb() const;
    uint32_t publishedSweepLength() const;
    void   playSweep     (juce::AudioBuffer<float>& buffer);
    void   playLevelStep (juce::AudioBuffer<float>& buffer);
    void   playLevelRamp (juce::AudioBuffer<float>& buffer);
    void   playNoise     (juce::AudioBuffer<float>& buffer);
    void   playTone      (juce::AudioBuffer<float>& buffer);
    void   playTwinTone  (juce::AudioBuffer<float>& buffer, const scope::imd::Standard&);

    // Level ramp (Compression, LevelRamp.h)
    scope::LevelRamp m_ramp;
    uint32_t       m_stimCycle = 0, m_rampRise = 0;   // ramp's or step's cycle, published with the block: 0 when not playing
    // Level step (Attack/Release, LevelStep.h)
    scope::LevelStep m_step;

    // Level-step (envelope) stimulus position
    uint32_t m_dynEnvBlockStart = 0;   // envelope cycle position at block start

    // The exponential sine sweep: position in its cycle, and the length
    // (index into scope::sweep::kLengths) it is playing (-1: none yet).
    int    m_sweepPos           = 0;
    int    m_sweepLengthPlaying = -1;
    double m_sweepLevelPlaying  = 0.0;   // dBFS

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PreProcessor)
};
