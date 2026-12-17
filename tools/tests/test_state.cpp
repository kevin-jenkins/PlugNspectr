// Saved state (kevin-jenkins/biltroy-bench-backlog#13), processor level: the
// Post processor's own settings and the editor's tree survive a round trip,
// foreign or broken data is ignored, and a newer version still loads.
#include "doctest.h"
#include <atomic>
#include <thread>
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsState.h"

#include <limits>
#include <memory>

using P = PlugNspectrPostProcessor;

namespace
{
juce::MemoryBlock stateOf (P& p) { juce::MemoryBlock mb; p.getStateInformation (mb); return mb; }
void load (P& p, const juce::MemoryBlock& mb) { p.setStateInformation (mb.getData(), (int) mb.getSize()); }

juce::MemoryBlock xmlBlob (const juce::String& xmlText)
{
    juce::MemoryBlock mb;
    if (auto xml = juce::parseXML (xmlText)) juce::AudioProcessor::copyXmlToBinary (*xml, mb);
    return mb;
}
} // namespace

TEST_CASE ("State: Post settings and the editor's tree round-trip")
{
    auto a = std::make_unique<P>();
    a->setChannelMode (P::ChanSide);
    a->setEqFftSize (65536);

    juce::ValueTree ui ("UI");
    ui.setProperty ("tab", "eqCurve", nullptr);
    ui.setProperty ("toneHz", 440.0, nullptr);
    juce::ValueTree eq ("EqCurve");
    std::vector<float> curve { -3.5f, 0.0f, 6.25f, 1.0e-7f, -120.0f };
    eq.setProperty ("mag", pns::state::encodeFloats (curve), nullptr);
    ui.appendChild (eq, nullptr);
    a->setUiState (ui);

    const auto blob = stateOf (*a);
    auto b = std::make_unique<P>();
    const int gen0 = b->stateGeneration();
    load (*b, blob);

    CHECK (b->stateGeneration() == gen0 + 1);
    CHECK (b->getChannelMode() == P::ChanSide);
    CHECK (b->getEqFftSize() == 65536);
    const auto got = b->getUiState();
    CHECK (got.isEquivalentTo (ui));

    std::vector<float> back;
    REQUIRE (pns::state::decodeFloats (got.getChildWithName ("EqCurve")["mag"].toString(), back, curve.size()));
    CHECK (back == curve);   // bit-exact

    // And it saves again byte for byte.
    CHECK (stateOf (*b) == blob);
}

TEST_CASE ("State: a fresh processor saves defaults that load as defaults")
{
    auto pa = std::make_unique<P>(); auto& a = *pa;
    const auto blob = stateOf (a);
    CHECK (blob.getSize() > 0);

    auto pb = std::make_unique<P>(); auto& b = *pb;
    b.setChannelMode (P::ChanR);
    b.setEqFftSize (32768);
    load (b, blob);
    CHECK (b.getChannelMode() == P::ChanLR);
    CHECK (b.getEqFftSize() == P::kEqFftDefault);
    CHECK (b.getUiState().getNumChildren() == 0);
}

TEST_CASE ("State: foreign, broken or empty data is ignored")
{
    auto pp = std::make_unique<P>(); auto& p = *pp;
    p.setChannelMode (P::ChanL);
    p.setEqFftSize (32768);
    const int gen = p.stateGeneration();

    const char junk[] = "not a plugin state at all";
    p.setStateInformation (junk, (int) sizeof (junk));
    p.setStateInformation (nullptr, 0);
    load (p, xmlBlob ("<SomeOtherPlugin version=\"1\" channelMode=\"3\"/>"));
    load (p, xmlBlob ("<PlugNspectrPostState channelMode=\"3\"/>"));   // no version

    CHECK (p.stateGeneration() == gen);
    CHECK (p.getChannelMode() == P::ChanL);
    CHECK (p.getEqFftSize() == 32768);
}

TEST_CASE ("State: a newer version loads what this one knows, ignores the rest")
{
    auto pp = std::make_unique<P>(); auto& p = *pp;
    load (p, xmlBlob ("<PlugNspectrPostState version=\"7\" channelMode=\"2\" eqFftSize=\"65536\""
                      " someFutureThing=\"yes\">"
                      "<Future a=\"1\"/>"
                      "<UI tab=\"distortion\" newOption=\"x\"/>"
                      "</PlugNspectrPostState>"));
    CHECK (p.getChannelMode() == P::ChanL);
    CHECK (p.getEqFftSize() == 65536);
    CHECK (p.getUiState()["tab"].toString() == "distortion");

    // Out-of-range values are clamped, not trusted.
    load (p, xmlBlob ("<PlugNspectrPostState version=\"1\" channelMode=\"99\" eqFftSize=\"12\"/>"));
    CHECK (p.getChannelMode() == 3);
    CHECK (p.getEqFftSize() == P::kEqFftMin);
}

TEST_CASE ("State: float and bool encoding rejects the wrong length")
{
    std::vector<float> v (5, 1.0f), out;
    const auto s = pns::state::encodeFloats (v);
    CHECK (pns::state::decodeFloats (s, out, 5));
    CHECK_FALSE (pns::state::decodeFloats (s, out, 6));
    CHECK_FALSE (pns::state::decodeFloats ("@@@ not base64", out));

    std::array<bool, 4> b { true, false, true, true }, bb {};
    CHECK (pns::state::encodeBools (b) == "1011");
    CHECK (pns::state::decodeBools (juce::String ("1011"), bb));
    CHECK (bb == b);
    CHECK_FALSE (pns::state::decodeBools (juce::String ("101"), bb));
}

TEST_CASE ("State: an editor push marks the project dirty, and is refused after a host load")
{
    struct Spy : juce::AudioProcessorListener
    {
        int dirty = 0;
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& d) override
        { if (d.nonParameterStateChanged) ++dirty; }
    } spy;

    auto p = std::make_unique<P>();
    p->addListener (&spy);
    const int gen = p->stateGeneration();

    juce::ValueTree ui ("UI");
    ui.setProperty ("tab", "harmonics", nullptr);
    CHECK (p->setUiStateFromEditor (ui, gen));          // a change: stored, host told
    CHECK (spy.dirty == 1);
    CHECK_FALSE (p->setUiStateFromEditor (ui, gen));    // the same again: nothing to tell
    CHECK (spy.dirty == 1);

    // A host load arrives; the editor has not applied it yet.
    juce::ValueTree loaded ("UI");
    loaded.setProperty ("tab", "distortion", nullptr);
    {
        auto other = std::make_unique<P>();
        other->setUiState (loaded);
        juce::MemoryBlock mb;
        other->getStateInformation (mb);
        p->setStateInformation (mb.getData(), (int) mb.getSize());
    }
    CHECK (p->stateGeneration() != gen);
    ui.setProperty ("tab", "spectrum", nullptr);
    CHECK_FALSE (p->setUiStateFromEditor (ui, gen));    // stale editor: refused
    CHECK (p->getUiState()["tab"].toString() == "distortion");
    p->removeListener (&spy);
}

TEST_CASE ("State: a frozen curve holding NaN or infinity is refused")
{
    std::vector<float> good { 1.0f, 2.0f, 3.0f }, out;
    CHECK (pns::state::decodeFloats (pns::state::encodeFloats (good), out, 3));
    for (float bad : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() })
    {
        std::vector<float> v { 1.0f, bad, 3.0f }, o { 9.0f };
        CHECK_FALSE (pns::state::decodeFloats (pns::state::encodeFloats (v), o, 3));
        CHECK (o.size() == 1);                           // untouched
    }
}

//==============================================================================
// #127: as Pre, release keeps the segment mapped for the editor's reads.
TEST_CASE ("Post (#127): releaseResources keeps the IPC segment mapped, and the editor's reads stay valid")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 256);
    REQUIRE (p.ipcOpenForTest());
    p.releaseResources();
    CHECK (p.ipcOpenForTest());

    std::atomic<bool> stop { false };
    std::atomic<int> reads { 0 };
    std::thread ui ([&] { while (! stop.load()) { (void) p.isPreActive(); (void) p.isSecondPreActive(); ++reads; } });
    while (reads.load() == 0) std::this_thread::yield();   // the reads run across every release
    for (int i = 0; i < 200; ++i)
    {
        p.releaseResources();
        p.prepareToPlay (48000.0, 256);
    }
    stop = true;
    ui.join();
    CHECK (p.ipcOpenForTest());
}

// #127: kept mapped, a released Post still reaches Pre, so it sends no start.
TEST_CASE ("Post (#127): while the host has released Post, a command starts no stimulus")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 256);
    pns::PNS_CmdBlock start {};
    start.measureActive = 1;
    start.testToneActive = 1;
    start.dynMeasureMode = pns::StimLevelRamp;

    p.releaseResources();
    p.postCommand (start);
    CHECK (p.lastCommandForTest().measureActive == 0);
    CHECK (p.lastCommandForTest().testToneActive == 0);
    CHECK (p.lastCommandForTest().dynMeasureMode == pns::StimOff);

    p.prepareToPlay (48000.0, 256);                    // prepared again: starts go through
    p.postCommand (start);
    CHECK (p.lastCommandForTest().measureActive == 1);
    CHECK (p.lastCommandForTest().dynMeasureMode == pns::StimLevelRamp);
}
