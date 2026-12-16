/*
  ==============================================================================
    Biltroy Scope  -  ScopeProcessor.cpp
  ==============================================================================
*/

#include "ScopeProcessor.h"
#ifndef PNS_HEADLESS_TESTS
#include "ScopeEditor.h"
#endif

#include <cstring>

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
} // namespace

BiltroyScopeProcessor::BiltroyScopeProcessor()
    : AudioProcessor (BusesProperties()
                      .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                      .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      m_pre  (std::make_unique<PlugNspectrPreProcessor>()),
      m_post (std::make_unique<PlugNspectrPostProcessor>()),
      m_detect (randomId())
{
}

BiltroyScopeProcessor::~BiltroyScopeProcessor()
{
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
    if (! m_roleAttachedForTest && m_roleRegion.data() == nullptr
        && m_roleRegion.open (sizeof (scope::RoleShared), scope::kRoleSegmentName))
    {
        auto* shared = static_cast<scope::RoleShared*> (m_roleRegion.data());
        if (m_roleRegion.created())
        {
            std::memset ((void*) shared, 0, sizeof (scope::RoleShared));
            shared->magic.store (scope::kRoleMagic, std::memory_order_release);
        }
        else
        {
            for (int i = 0; i < 200 && shared->magic.load (std::memory_order_acquire) != scope::kRoleMagic; ++i)
                juce::Thread::sleep (1);
        }
        if (shared->magic.load (std::memory_order_acquire) == scope::kRoleMagic)
            m_detect.attach (shared);
    }

    // Both roles stay ready, so a role found (or set) later starts at once.
    const int ins = getTotalNumInputChannels(), outs = getTotalNumOutputChannels();
    for (juce::AudioProcessor* inner : { (juce::AudioProcessor*) m_pre.get(), (juce::AudioProcessor*) m_post.get() })
    {
        inner->setPlayConfigDetails (ins, outs, sampleRate, samplesPerBlock);
        inner->setNonRealtime (isNonRealtime());
        inner->prepareToPlay (sampleRate, samplesPerBlock);
    }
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
    return m_detect.lockedRole();
}

scope::Role BiltroyScopeProcessor::onBlock()
{
    uint32_t nowMs = juce::Time::getMillisecondCounter();
    uint64_t stamp = 0, check = 0;
    if (m_testClock)
    {
        nowMs = m_testNowMs;
        stamp = m_testStamp;
    }
    else if (auto* ph = getPlayHead())
    {
        if (const auto pos = ph->getPosition())
        {
            const auto samples = pos->getTimeInSamples();
            const auto hostNs  = pos->getHostTimeNs();
            stamp = scope::cycleStamp (pos->getIsPlaying(), samples.hasValue(), samples.orFallback (0),
                                       hostNs.hasValue(), hostNs.orFallback (0));
            check = scope::checkStamp (pos->getIsPlaying(), hostNs.hasValue(), hostNs.orFallback (0));
        }
    }
    m_detect.onBlock (nowMs, stamp, check);   // every block, whatever the setting, so the partner can tell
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

void BiltroyScopeProcessor::leaveRole (scope::Role now, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    // Leaving Post: Post stops being called, so its listen fades would freeze
    // where they are and resume from there later. Its bypass path resets them
    // (and passes the block through untouched).
    if (m_lastRole == scope::Role::Post && now != scope::Role::Post)
        m_post->processBlockBypassed (buffer, midi);
    m_lastRole = now;
}

void BiltroyScopeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    const auto role = onBlock();
    leaveRole (role, buffer, midi);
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
}

void BiltroyScopeProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    // Bypassed blocks still stamp: a bypassed upstream Scope keeps its place.
    const auto role = onBlock();
    leaveRole (role, buffer, midi);
    if (role == scope::Role::Post)
    {
        forwardContext (*m_post);
        m_post->processBlockBypassed (buffer, midi);   // Post resets its listen fades here
        return;
    }
    juce::AudioProcessor::processBlockBypassed (buffer, midi);
}

juce::AudioProcessorEditor* BiltroyScopeProcessor::createEditor()
{
#ifndef PNS_HEADLESS_TESTS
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
#ifndef PNS_HEADLESS_TESTS
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new BiltroyScopeProcessor();
}
#endif
