/*
  ==============================================================================
    Biltroy Scope  -  ScopeProcessor.cpp
  ==============================================================================
*/

#include "Post/ProjectChanged.h"
#include "ScopeProcessor.h"
#include "ScopeUserSettings.h"
#if JUCE_WINDOWS
 #ifndef WIN32_LEAN_AND_MEAN
 #define WIN32_LEAN_AND_MEAN
 #endif
 #ifndef NOMINMAX
 #define NOMINMAX
 #endif
 #include <windows.h>
#else
 #include <cerrno>
 #include <signal.h>
 #include <unistd.h>
#endif
#ifndef SCOPE_HEADLESS_TESTS
#include "ScopeEditor.h"
#endif


namespace
{
uint32_t randomId() { return (uint32_t) juce::Random::getSystemRandom().nextInt() | 1u; }

juce::String settingName (BiltroyScopeProcessor::RoleSetting s)
{
    switch (s)
    {
        case BiltroyScopeProcessor::RoleSetting::Pre:  return "pre";
        case BiltroyScopeProcessor::RoleSetting::Post: return "post";
        case BiltroyScopeProcessor::RoleSetting::Auto: break;
    }
    return "auto";
}

uint32_t thisProcess()
{
   #if JUCE_WINDOWS
    return (uint32_t) ::GetCurrentProcessId();
   #else
    return (uint32_t) ::getpid();
   #endif
}

// Whether a process still runs: one we may not open is running. Off the
// audio thread.
bool processAlive (uint32_t pid)
{
   #if JUCE_WINDOWS
    const HANDLE h = ::OpenProcess (PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD) pid);
    if (h == nullptr) return ::GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    const bool running = ::GetExitCodeProcess (h, &code) && code == STILL_ACTIVE;
    ::CloseHandle (h);
    return running;
   #else
    return ::kill ((pid_t) pid, 0) == 0 || errno == EPERM;
   #endif
}
} // namespace

namespace
{
// Every Scope instance in this process, for the Pre panel's "Show the main view".
juce::CriticalSection& liveLock()                    { static juce::CriticalSection l; return l; }
juce::Array<BiltroyScopeProcessor*>& liveInstances() { static juce::Array<BiltroyScopeProcessor*> a; return a; }
}

BiltroyScopeProcessor::BiltroyScopeProcessor()
    : AudioProcessor (BusesProperties()
                      .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                      .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      m_pre  (std::make_unique<PreProcessor>()),
      m_post (std::make_unique<PostProcessor>()),
      m_detect (randomId())
{
    m_detect.setShiftedTimelines (PostProcessor::hostShiftsLaterInserts());
    // A new Scope opens with the user's saved defaults. A project's own
    // state, which the host loads after this, replaces them.
    scope::UserSettings::applyDefaults (*m_post);

    // A stored curve is saved with the project: Scope is what the host
    // sees, so Scope says the project changed. Only the curves: the editor's
    // view state (tab, size) is saved too, but changing it isn't an edit.
    m_post->references().onChanged = [this]
    {
        updateHostDisplay (scope::projectChanged (wrapperType));
    };
    const juce::ScopedLock sl (liveLock());
    liveInstances().add (this);
}

BiltroyScopeProcessor* BiltroyScopeProcessor::postPartner() const
{
    const juce::ScopedLock sl (liveLock());
    // The linked one first: with several Post-role Scopes in one process (two
    // projects in one host), the one hearing a Pre is this pair's.
    BiltroyScopeProcessor* any = nullptr;
    for (auto* p : liveInstances())
        if (p != this && p->activeRole() == scope::Role::Post)
        {
            if (p->m_post->isPreActive()) return p;
            if (any == nullptr) any = p;
        }
    return any;
}

bool BiltroyScopeProcessor::showPostWindow() const
{
    auto* p = postPartner();
    auto* ed = p != nullptr ? p->getActiveEditor() : nullptr;
    if (ed == nullptr) return false;
    if (auto* top = ed->getTopLevelComponent())
    {
        if (auto* peer = top->getPeer())
            if (peer->isMinimised()) peer->setMinimised (false);
        top->toFront (true);
    }
    return true;
}

BiltroyScopeProcessor::~BiltroyScopeProcessor()
{
    {
        const juce::ScopedLock sl (liveLock());
        liveInstances().removeAllInstancesOf (this);
    }
    m_detect.release();
    m_roleRegion.close();
}

bool BiltroyScopeProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // What Post accepts: mono or stereo, the same in and out.
    const auto out = layouts.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo())
        return false;
    return out == layouts.getMainInputChannelSet();
}

void BiltroyScopeProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    // The role segment, off the audio thread. The first instance creates it.
    // One with another magic is closed, and the next prepareToPlay tries again.
    if (! m_roleAttachedForTest && m_roleRegion.data() == nullptr)
        if (auto* shared = scope::openStamped<scope::RoleShared> (m_roleRegion, scope::kRoleSegmentName, scope::kRoleMagic))
            m_detect.attach (shared);
    // Takes a slot now: the role shows before the host's first call, and a
    // Scope added next sees this one there.
    m_detect.claimNow (m_testClock ? m_testNowMs : juce::Time::getMillisecondCounter(), thisProcess(), &processAlive);

    // Both roles stay ready, so a role found (or set) later starts at once.
    const int ins = getTotalNumInputChannels(), outs = getTotalNumOutputChannels();
    for (juce::AudioProcessor* inner : { (juce::AudioProcessor*) m_pre.get(), (juce::AudioProcessor*) m_post.get() })
    {
        inner->setPlayConfigDetails (ins, outs, sampleRate, samplesPerBlock);
        inner->setNonRealtime (isNonRealtime());
        inner->prepareToPlay (sampleRate, samplesPerBlock);
    }
    m_leaveLen  = juce::jmax (1, juce::roundToInt (kLeaveFadeMs * 0.001 * sampleRate));
    m_leaveLeft = 0;
    m_leaveBuf.setSize (juce::jmax (1, ins, outs), juce::jmax (1, samplesPerBlock));
    m_leaveMidi.ensureSize (256);
    m_lastRole = scope::Role::Unknown;
}

// The host names the track: Pre and Post on two tracks can't be read
// as one chain.
void BiltroyScopeProcessor::updateTrackProperties (const TrackProperties& p)
{
    m_trackKey.store (scope::cpu::trackKey (p.name.value_or (juce::String())), std::memory_order_relaxed);
}

void BiltroyScopeProcessor::releaseResources()
{
    m_pre->releaseResources();
    m_post->releaseResources();
}

scope::Role BiltroyScopeProcessor::activeRole() const
{
    // A third instance stays out, whatever it is set to: forcing it would
    // make a second Post (or Pre) beside the working pair.
    if (m_detect.isIdle()) return scope::Role::Idle;
    switch (roleSetting())
    {
        case RoleSetting::Pre:  return scope::Role::Pre;
        case RoleSetting::Post: return scope::Role::Post;
        case RoleSetting::Auto: break;
    }
    return m_detect.autoRole();
}

void BiltroyScopeProcessor::setBlockClockForTest (uint32_t nowMs, uint64_t stamp)
{
    m_testNowMs = nowMs; m_testStamp = stamp;
    m_testPosition.reset();
    if (! std::exchange (m_testClock, true))
    {
        m_pre ->setIpcClockForTest (&m_testNowMs);
        m_post->setIpcClockForTest (&m_testNowMs);
    }
}

void BiltroyScopeProcessor::setBlockPositionForTest (uint32_t nowMs, const juce::AudioPlayHead::PositionInfo& pos)
{
    setBlockClockForTest (nowMs, 0);
    m_testPosition = pos;
}

// The cycle stamp, the host-time witness and the CPU meter's cycle, from what
// the host's play head says about this block.
void BiltroyScopeProcessor::readPosition (const juce::AudioPlayHead::PositionInfo& pos, uint64_t& stamp, uint64_t& check)
{
    const auto samples = pos.getTimeInSamples();
    const auto hostNs  = pos.getHostTimeNs();
    stamp = scope::cycleStamp (pos.getIsPlaying(), samples.hasValue(), samples.orFallback (0),
                               hostNs.hasValue(), hostNs.orFallback (0));
    check = scope::checkStamp (pos.getIsPlaying(), hostNs.hasValue(), hostNs.orFallback (0));
    m_cycle = scope::cpu::cycleFrom (pos.getIsPlaying(), samples.hasValue(), samples.orFallback (0),
                                   hostNs.hasValue(), hostNs.orFallback (0));
}

scope::Role BiltroyScopeProcessor::onBlock (const juce::AudioBuffer<float>& in)
{
    uint32_t nowMs = juce::Time::getMillisecondCounter();
    uint64_t stamp = 0, check = 0;
    m_cycle = {};
    if (m_testClock)
    {
        nowMs = m_testNowMs;
        if (m_testPosition.has_value())
            readPosition (*m_testPosition, stamp, check);
        else
        {
            stamp = m_testStamp;
            m_cycle.position = stamp;
        }
    }
    else if (auto* ph = getPlayHead())
    {
        if (const auto pos = ph->getPosition())
            readPosition (*pos, stamp, check);
    }
    scope::AudioOrder::Input audio;
    if (in.getNumChannels() > 0)
    {
        audio.l = in.getReadPointer (0);
        audio.r = in.getNumChannels() > 1 ? in.getReadPointer (1) : nullptr;
        audio.n = in.getNumSamples();
        audio.sampleRate = m_post->getSampleRate();   // the rate prepareToPlay gave both roles
    }
    m_detect.onBlock (nowMs, stamp, check, audio);   // every block, whatever the setting, so the partner can tell
    return activeRole();
}

void BiltroyScopeProcessor::forwardContext (juce::AudioProcessor& inner)
{
    // setPlayHead takes the inner processor's callback lock: only on a change.
    if (inner.getPlayHead() != getPlayHead())
        inner.setPlayHead (getPlayHead());
    if (inner.isNonRealtime() != isNonRealtime())
        inner.setNonRealtime (isNonRealtime());
}

void BiltroyScopeProcessor::leaveRole (scope::Role now, juce::AudioBuffer<float>& buffer)
{
    if (now == scope::Role::Post)
        m_leaveLeft = 0;                       // back in Post (or still): Post runs for real
    else if (m_lastRole == scope::Role::Post)
        m_leaveLeft = m_leaveLen;              // just left: start the fade
    m_lastRole = now;

    if (m_leaveLeft > 0)
    {
        // Post's output for this block, from the input, before the new role runs.
        const int ch = buffer.getNumChannels(), n = buffer.getNumSamples();
        m_leaveBuf.setSize (juce::jmax (1, ch), n, false, false, true);   // allocates only past the announced block size
        for (int c = 0; c < ch; ++c)
            m_leaveBuf.copyFrom (c, 0, buffer, c, 0, n);
        m_leaveMidi.clear();
        forwardContext (*m_post);
        m_post->processBlock (m_leaveBuf, m_leaveMidi);
    }
}

void BiltroyScopeProcessor::fadeOutPost (juce::AudioBuffer<float>& buffer)
{
    // After the new role has written `buffer`: Post's output fades into it.
    if (m_leaveLeft <= 0) return;
    const int ch = buffer.getNumChannels(), n = buffer.getNumSamples();
    for (int c = 0; c < ch; ++c)
    {
        const float* post = m_leaveBuf.getReadPointer (c);
        float*       out  = buffer.getWritePointer (c);
        for (int i = 0; i < n; ++i)
        {
            const float g = (float) juce::jmax (0, m_leaveLeft - i) / (float) m_leaveLen;   // 1 .. 0
            out[i] = g * post[i] + (1.0f - g) * out[i];
        }
    }
    m_leaveLeft = juce::jmax (0, m_leaveLeft - n);
    if (m_leaveLeft == 0)
    {
        // Post stops being called now: reset its listen fades (its bypass
        // path does), so coming back doesn't resume from a frozen fade.
        m_leaveMidi.clear();
        m_post->processBlockBypassed (m_leaveBuf, m_leaveMidi);
    }
}

void BiltroyScopeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    const auto start = m_cpuClock->now();   // first, so Post's time starts as the host's call does
    m_bypassed.store (false, std::memory_order_relaxed);
    const auto role = onBlock (buffer);
    if (role == scope::Role::Post) stampCpuTime (role, start, buffer.getNumSamples());
    leaveRole (role, buffer);
    switch (role)
    {
        case scope::Role::Pre:
            forwardContext (*m_pre);
            m_pre->processBlock (buffer, midi);
            break;
        case scope::Role::Post:
            forwardContext (*m_post);
            m_post->processBlock (buffer, midi);
            break;
        case scope::Role::Unknown:
        case scope::Role::Idle:
            break;   // pass through untouched
    }
    fadeOutPost (buffer);
    if (role == scope::Role::Pre) stampCpuTime (role, m_cpuClock->now(), buffer.getNumSamples());   // last
}

// Pre: the end of its block. Post: the start of its own, against Pre's end.
void BiltroyScopeProcessor::stampCpuTime (scope::Role role, const scope::cpu::Moment& at, int numSamples)
{
    if (role == scope::Role::Pre)
        m_pre->stampBlockEnd (at, m_cycle, m_trackKey.load (std::memory_order_relaxed));
    else if (role == scope::Role::Post)
        m_post->measurePluginTime ({ at, m_cycle, numSamples, m_post->getSampleRate(), m_cpuClock->ticksPerSecond(),
                                     m_trackKey.load (std::memory_order_relaxed), m_detect.audioSaysDownstream() });
}

void BiltroyScopeProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    m_bypassed.store (true, std::memory_order_relaxed);
    // Bypassed blocks still stamp: a bypassed upstream Scope keeps its place.
    const auto role = onBlock (buffer);
    leaveRole (role, buffer);
    if (role == scope::Role::Post)
    {
        forwardContext (*m_post);
        m_post->processBlockBypassed (buffer, midi);   // Post resets its listen fades here
        return;
    }
    if (role == scope::Role::Pre)
        m_pre->notePassThrough (buffer);   // the window still shows the level, and that nothing is sent
    juce::AudioProcessor::processBlockBypassed (buffer, midi);
    fadeOutPost (buffer);
}

juce::AudioProcessorEditor* BiltroyScopeProcessor::createEditor()
{
#ifndef SCOPE_HEADLESS_TESTS
    return new BiltroyScopeEditor (*this);
#else
    return nullptr;
#endif
}

//==============================================================================
void BiltroyScopeProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::XmlElement root (kStateTag);
    root.setAttribute ("version", kStateVersion);
    root.setAttribute ("role", settingName (roleSetting()));
    // What Auto acts as, so a project reopens with the roles it had. Not
    // while set by hand (Auto's role then only reflects the other Scope's
    // choice) or idle (a stale role). Before it has a role (never
    // activated, or detection off), the role it was loaded with.
    auto autoRole = m_detect.autoRole();
    if (autoRole == scope::Role::Unknown && ! m_detect.isConflicted()) autoRole = m_detect.savedRole();
    if (roleSetting() == RoleSetting::Auto && ! m_detect.isIdle()
        && (autoRole == scope::Role::Pre || autoRole == scope::Role::Post))
        root.setAttribute ("autoRole", autoRole == scope::Role::Pre ? "pre" : "post");
    for (auto [tag, inner] : { std::pair<const char*, juce::AudioProcessor*> { "Pre",  m_pre.get() },
                               std::pair<const char*, juce::AudioProcessor*> { "Post", m_post.get() } })
    {
        juce::MemoryBlock mb;
        inner->getStateInformation (mb);
        root.createNewChildElement (tag)->addTextElement (mb.toBase64Encoding());
    }
    copyXmlToBinary (root, dest);
}

void BiltroyScopeProcessor::setStateInformation (const void* data, int size)
{
    if (data == nullptr || size <= 0) return;
    const auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (kStateTag)) return;

    const auto role = xml->getStringAttribute ("role", "auto");
    setRoleSetting (role == "pre" ? RoleSetting::Pre : role == "post" ? RoleSetting::Post : RoleSetting::Auto);
    const auto autoRole = xml->getStringAttribute ("autoRole");
    if (autoRole == "pre")  m_detect.preferRole (scope::Role::Pre);
    if (autoRole == "post") m_detect.preferRole (scope::Role::Post);

    for (auto [tag, inner] : { std::pair<const char*, juce::AudioProcessor*> { "Pre",  m_pre.get() },
                               std::pair<const char*, juce::AudioProcessor*> { "Post", m_post.get() } })
    {
        if (auto* e = xml->getChildByName (tag))
        {
            juce::MemoryBlock mb;
            if (mb.fromBase64Encoding (e->getAllSubText().trim()) && mb.getSize() > 0)
                inner->setStateInformation (mb.getData(), (int) mb.getSize());
        }
    }
}

//==============================================================================
#ifndef SCOPE_HEADLESS_TESTS
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new BiltroyScopeProcessor();
}
#endif
