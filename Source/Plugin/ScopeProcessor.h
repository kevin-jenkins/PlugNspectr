/*
  ==============================================================================
    Biltroy Scope  -  ScopeProcessor.h

    One plugin for both ends of the chain. Two instances sit
    around the plugin under test; each takes the Pre or Post role from where
    the host processes it (ScopeRole.h), or from a manual override saved with
    the project. It wraps PlugNspectr's own Pre and Post processors and hands
    each block to the one its role calls for, so the DSP and engines are the
    same code, not a copy.

    While the role is not known yet (a lone instance, the first ~2 s, or two
    instances the host doesn't run in a fixed order), audio passes through
    untouched. Scope pairs use their own IPC segment ("BiltroyScopeIPC9"),
    apart from PlugNspectr 1.x pairs, so the two products can share a project.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "Pre/PreProcessor.h"
#include "Post/PostProcessor.h"
#include "ScopeRole.h"

#include <optional>

class BiltroyScopeProcessor : public juce::AudioProcessor
{
public:
    // Saved with the project. Auto is the default.
    enum class RoleSetting : int { Auto = 0, Pre = 1, Post = 2 };

    BiltroyScopeProcessor();
    ~BiltroyScopeProcessor() override;

    void prepareToPlay   (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void updateTrackProperties (const TrackProperties&) override;   // any thread the host calls it on
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock         (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    bool                        hasEditor() const override { return true; }
    juce::AudioProcessorEditor* createEditor()    override;

    const juce::String getName() const override { return JucePlugin_Name; }
    bool   acceptsMidi()          const override { return false; }
    bool   producesMidi()         const override { return false; }
    bool   isMidiEffect()         const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int                getNumPrograms()                             override { return 1;  }
    int                getCurrentProgram()                          override { return 0;  }
    void               setCurrentProgram (int)                      override {}
    // Named: on AU, each edit reports a program change (scope::projectChanged),
    // and the AU wrapper then makes this the host's current preset, saved with
    // the project. Empty, that would be a nameless preset; "Untitled" is the
    // name JUCE's preset menu already gives it.
    static constexpr const char* kProgramName = "Untitled";
    const juce::String getProgramName    (int)                      override { return kProgramName; }
    void               changeProgramName (int, const juce::String&) override {}

    // <BiltroyScopeState version="1" role="auto|pre|post"> with the Pre and
    // Post processors' own states inside, so either role restores as it was.
    static constexpr int         kStateVersion = 1;
    static constexpr const char* kStateTag     = "BiltroyScopeState";
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int)   override;

    //==========================================================================
    // Role. Any thread.
    void        setRoleSetting (RoleSetting s)
    {
        m_setting.store ((int) s);
        m_detect.setForcedRole (s == RoleSetting::Pre  ? scope::Role::Pre
                              : s == RoleSetting::Post ? scope::Role::Post : scope::Role::Unknown);
    }
    RoleSetting roleSetting() const            { return (RoleSetting) m_setting.load(); }
    // What this instance does now: Idle while a third instance (whatever its
    // setting), else the setting if it isn't Auto, else what detection found
    // (Unknown while deciding).
    scope::Role activeRole() const;
    scope::Role detectedRole() const   { return m_detect.lockedRole(); }
    // Auto took the other role from the one it arrived in: the host runs
    // the two the other way round.
    bool        movedByOrder() const   { return m_detect.movedByOrder(); }
    bool        partnerAlive() const   { return m_detect.partnerAlive(); }
    bool        isThirdInstance() const { return m_detect.isIdle(); }
    bool        rolesConflict() const   { return m_detect.isConflicted(); }
    // The host's last block was a bypassed one. Any thread.
    bool        isHostBypassing() const { return m_bypassed.load (std::memory_order_relaxed); }
    uint32_t    lastVoteMs() const      { return m_detect.lastVoteMs(); }

    // The Scope after the plugin, when it runs in this process: another
    // instance in the Post role. Hosts that run each plugin in its own
    // process hide it. Message thread.
    BiltroyScopeProcessor* postPartner() const;
    // Brings that Scope's window to the front. False if there is no partner
    // here or its window isn't open (only the host can open it).
    bool showPostWindow() const;

    PreProcessor&  preProcessor()  { return *m_pre; }
    PostProcessor& postProcessor() { return *m_post; }

    // Test seams: detection over caller-owned memory instead of the named
    // segment, and the clock and cycle stamp a block uses.
    // A host that shifts later inserts' timelines back, for the role
    // detector and the CPU meter both.
    void setShiftedTimelinesForTest (bool on) { m_detect.setShiftedTimelines (on); m_post->cpuMeter().setShiftedTimelines (on); }
    void attachRoleForTest (scope::RoleShared* shared) { m_roleRegion.close(); m_detect.attach (shared); m_roleAttachedForTest = true; }
    // Whether detection has a role segment to share.
    bool roleSegmentOpenForTest() const { return m_detect.attached(); }
    // The block clock a test sets; the IPC's heartbeats run on it too.
    void setBlockClockForTest (uint32_t nowMs, uint64_t stamp);
    // The block clock, and what the host's play head says about the block,
    // read the way a real play head is.
    void setBlockPositionForTest (uint32_t nowMs, const juce::AudioPlayHead::PositionInfo& pos);
    // The clock and thread the plugin's processing time is read on.
    // The clock must outlive this processor.
    void setCpuClockForTest (const scope::cpu::Clock& c) { m_cpuClock = &c; }

private:
    scope::Role onBlock (const juce::AudioBuffer<float>& in);   // stamps this block; returns activeRole()
    void        readPosition (const juce::AudioPlayHead::PositionInfo&, uint64_t& stamp, uint64_t& check);
    void        leaveRole (scope::Role now, juce::AudioBuffer<float>&);
    void        fadeOutPost (juce::AudioBuffer<float>&);
    static bool roleOwnerAlive (uint32_t pid, uint32_t id);
    void        forwardContext (juce::AudioProcessor& inner);

    std::unique_ptr<PreProcessor>  m_pre;
    std::unique_ptr<PostProcessor> m_post;


    scope::SharedRegion   m_roleRegion;   // "BiltroyScopeRole"
    scope::RoleDetector m_detect;
    std::atomic<int>    m_setting { (int) RoleSetting::Auto };
    std::atomic<bool>   m_bypassed { false };
    scope::Role         m_lastRole = scope::Role::Unknown;   // audio thread
    // Leaving Post: Post keeps running on a copy of the input for kLeaveFadeMs
    // and its output crossfades into the new role's, so a mixer listening to
    // the difference hears a fade, not a click.
    static constexpr double  kLeaveFadeMs = 10.0;            // as Post's own listen fade
    juce::AudioBuffer<float> m_leaveBuf;                     // the input, then Post's output
    juce::MidiBuffer         m_leaveMidi;
    int                      m_leaveLen  = 1;
    int                      m_leaveLeft = 0;                // samples of fade left (0: none)
    bool                m_roleAttachedForTest = false;

    bool     m_testClock = false;
    uint32_t m_testNowMs = 0;
    uint64_t m_testStamp = 0;
    std::optional<juce::AudioPlayHead::PositionInfo> m_testPosition;   // set: read it, not m_testStamp

    // The plugin's processing time: Pre stamps the end of its block,
    // Post reads it at the start of its own, both on this clock, with the
    // host cycle onBlock() found. Under setBlockClockForTest the test's
    // stamp is the cycle's position witness.
    const scope::cpu::Clock* m_cpuClock = &scope::cpu::realClock();
    scope::cpu::Cycle m_cycle;   // audio thread: this block's, from onBlock()
    std::atomic<uint64_t> m_trackKey { 0 };   // cpu::trackKey of the host's name for this track
    void stampCpuTime (scope::Role, const scope::cpu::Moment& start, int numSamples);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BiltroyScopeProcessor)
};
