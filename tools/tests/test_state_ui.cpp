// Saved state, editor level: set things up in one editor, close it, save the
// project, load it into a fresh processor, open a new editor, and everything is
// back, including frozen curves. Stimuli are never restored.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "post_ui.h"

#include <memory>
#include <vector>
#include "waits.h"

using P = PostProcessor;
using E = PostUi;

namespace
{
std::unique_ptr<E> openEditor (P& p) { return openPostUi (p); }
juce::MemoryBlock stateOf (P& p) { juce::MemoryBlock mb; p.getStateInformation (mb); return mb; }
} // namespace

TEST_CASE ("State UI: tab, tone, EQ curves and size, frozen curves survive save and reopen")
{
    auto a = std::make_unique<P>();
    a->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    a->setTestPreActive (true);
    a->setChannelMode (P::ChanR);

    juce::MemoryBlock blob;
    {
        auto e = openEditor (*a);
        // The editor's minimum size: the open-time clamp to the screen never
        // changes it, so this holds on any display (CI runners are 1024x768),
        // and it differs from the 1280x800 default.
        e->setSize (960, 600);
        e->setToneFreqForTest (440.0);
        e->setLinearCurvesForTest (2);         // M / S
        e->setLinearFftSizeForTest (32768);

        // A two-curve measurement to freeze: independent noise, a plain gain.
        juce::Random rl (1), rr (2);
        std::vector<float> pl ((size_t) scopetest::kBlk), pr (pl), ql (pl), qr (pl);
        for (int b = 0; b < 60; ++b)
        {
            for (int i = 0; i < scopetest::kBlk; ++i)
            {
                pl[(size_t) i] = rl.nextFloat() - 0.5f; pr[(size_t) i] = rr.nextFloat() - 0.5f;
                ql[(size_t) i] = 0.5f * pl[(size_t) i];  qr[(size_t) i] = pr[(size_t) i];
            }
            a->injectStereoMeasurementBlock (pl.data(), pr.data(), ql.data(), qr.data(), scopetest::kBlk);
        }
        e->updateLinearForTest();
        e->freezeLinearForTest();
        e->freezeTransferForTest();
        REQUIRE (e->linearFrozenForTest());
        e->selectTabForTest (E::TabThd);
    }   // closing the editor hands its state to the processor
    blob = stateOf (*a);

    auto b = std::make_unique<P>();
    b->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    b->setStateInformation (blob.getData(), (int) blob.getSize());
    CHECK (b->getChannelMode() == P::ChanR);
    CHECK (b->getEqFftSize() == 32768);

    auto e2 = openEditor (*b);
    CHECK (e2->activeTabForTest() == E::TabThd);
    CHECK (e2->getWidth() == 960);
    CHECK (e2->getHeight() == 600);
    CHECK (e2->toneFreqForTest() == doctest::Approx (440.0));
    CHECK (e2->linearCurvesForTest() == 2);
    CHECK (e2->linearFrozenForTest());
    CHECK (e2->transferFrozenForTest());
    CHECK_FALSE (e2->thdFrozenForTest());
    CHECK_FALSE (e2->isStimulusActiveForTest());

    // The reopened editor saves exactly what it was given.
    e2->pushStateForTest();
    CHECK (stateOf (*b) == blob);
}

TEST_CASE ("State UI: a host load while the editor is open is applied")
{
    auto pa = std::make_unique<P>(); auto& a = *pa;
    a.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    juce::MemoryBlock blob;
    {
        auto e = openEditor (a);
        e->selectTabForTest (E::TabTransfer);
        e->freezeTransferForTest();
    }
    blob = stateOf (a);

    auto pb = std::make_unique<P>(); auto& b = *pb;
    b.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto e = openEditor (b);
    CHECK (e->activeTabForTest() == E::TabSpectrum);
    b.setStateInformation (blob.getData(), (int) blob.getSize());
    // The editor's timer notices the new generation.
    scopetest::waitUntil ([&] { return e->activeTabForTest() == E::TabTransfer; },
                     [] { scopetest::pumpMessages (50); });
    CHECK (e->activeTabForTest() == E::TabTransfer);
    CHECK (e->transferFrozenForTest());
}

TEST_CASE ("State UI: a host load never starts a test signal")
{
    // Live on the EQ tab with its Measure armed, then a load. Saved on the same
    // tab, only the load's own stop can turn the signal off; saved on another,
    // the load must also move the window there.
    int savedTab = E::TabLinear;
    SUBCASE ("saved on the tab that plays: the load stops its signal")      { savedTab = E::TabLinear; }
    SUBCASE ("saved on another tab: the load moves there, and nothing plays") { savedTab = E::TabThd; }
    CAPTURE (savedTab);

    auto pa = std::make_unique<P>(); auto& a = *pa;
    a.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    juce::MemoryBlock blob;
    {
        auto e = openEditor (a);
        e->selectTabForTest (savedTab);
    }
    blob = stateOf (a);

    auto pb = std::make_unique<P>(); auto& b = *pb;
    b.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto e = openEditor (b);
    e->selectTabForTest (E::TabLinear);
    e->armMeasureForTest();
    REQUIRE (e->isStimulusActiveForTest());
    b.setStateInformation (blob.getData(), (int) blob.getSize());
    // The editor's timer applies the load.
    scopetest::waitUntil ([&] { return ! e->isStimulusActiveForTest() && e->activeTabForTest() == savedTab; },
                     [] { scopetest::pumpMessages (50); });
    CHECK (e->activeTabForTest() == savedTab);
    CHECK_FALSE (e->isStimulusActiveForTest());
    CHECK_FALSE (e->content().linearView().isMeasureActive());   // going back to EQ plays nothing either
}

TEST_CASE ("State UI: closing the editor right after a host load keeps the load")
{
    auto pa = std::make_unique<P>(); auto& a = *pa;
    a.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    juce::MemoryBlock blob;
    {
        auto e = openEditor (a);
        e->selectTabForTest (E::TabThd);
    }
    blob = stateOf (a);

    auto pb = std::make_unique<P>(); auto& b = *pb;
    b.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    {
        auto e = openEditor (b);
        e->selectTabForTest (E::TabStereo);
        b.setStateInformation (blob.getData(), (int) blob.getSize());
    }   // closed before its timer saw the load
    CHECK (b.getUiState()["tab"].toString() == "distortion");
}

TEST_CASE ("State UI: the host releasing Post disarms a measurement")
{
    auto pp = std::make_unique<P>(); auto& p = *pp;
    p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto e = openEditor (p);
    e->selectTabForTest (E::TabLinear);
    e->armMeasureForTest();
    e->tickForTest();
    REQUIRE (e->isStimulusActiveForTest());            // prepared: the stimulus stays armed
    p.releaseResources();
    e->tickForTest();
    CHECK_FALSE (e->isStimulusActiveForTest());
    CHECK (p.lastCommandForTest().measureActive == 0);   // and Pre is told to stop
}

TEST_CASE ("State UI: turning the tone on while Post is released keeps the Harmonics result")
{
    auto pp = std::make_unique<P>(); auto& p = *pp;
    p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    auto e = openEditor (p);
    e->selectTabForTest (E::TabHarmonics);
    p.releaseResources();
    const auto gen = p.harmonicsGeneration();
    e->setToneActiveForTest (true);
    e->tickForTest();
    CHECK (p.harmonicsGeneration() == gen);            // the held result isn't restarted
    CHECK_FALSE (p.harmonicsEngineForTest().measuring());
    CHECK (p.lastCommandForTest().testToneActive == 0);
}

TEST_CASE ("State UI: a version-1 project's frozen EQ and Compression curves come in as first slots, once, and the permission goes")
{
    // A version-1 project, as the build before the store saved it: one
    // frozen curve each on EQ (its own FFT size) and Compression (1.x's keys).
    constexpr int N = 4096;
    std::vector<float> mag (N / 2 + 1, -3.0f), phase (N / 2 + 1, 10.0f), group (N / 2 + 1, 0.5f);
    std::vector<float> slice ((size_t) P::kDynBins);
    juce::String bits;
    for (int b = 0; b < P::kDynBins; ++b) { slice[(size_t) b] = -60.0f + 0.5f * (float) b; bits << '1'; }
    juce::ValueTree root (P::kStateTag), ui ("UI"), eq ("EqCurve"), fz ("Frozen"), cv ("Curve"), comp ("Compression");
    root.setProperty ("version", 1, nullptr);
    eq.setProperty ("curves", "One", nullptr);
    fz.setProperty ("fftSize", N, nullptr);
    fz.setProperty ("sampleRate", scopetest::kSR, nullptr);
    cv.setProperty ("mag",   scope::state::encodeFloats (mag),   nullptr);
    cv.setProperty ("phase", scope::state::encodeFloats (phase), nullptr);
    cv.setProperty ("group", scope::state::encodeFloats (group), nullptr);
    fz.appendChild (cv, nullptr);
    eq.appendChild (fz, nullptr);
    comp.setProperty ("frozen", true, nullptr);
    comp.setProperty ("frozenCurve", scope::state::encodeFloats (slice), nullptr);
    comp.setProperty ("frozenValid", bits, nullptr);
    ui.appendChild (eq, nullptr);
    ui.appendChild (comp, nullptr);
    root.appendChild (ui, nullptr);
    juce::MemoryBlock v1;
    P::copyXmlToBinary (*root.createXml(), v1);

    auto a = std::make_unique<P>();
    a->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    a->setStateInformation (v1.getData(), (int) v1.getSize());
    juce::MemoryBlock saved;
    {
        auto e = openEditor (*a);
        CHECK (e->linearFrozenForTest());
        CHECK (e->transferFrozenForTest());
    }
    saved = stateOf (*a);
    const auto xml = P::getXmlFromBinary (saved.getData(), (int) saved.getSize());
    CHECK_FALSE (xml->toString().contains ("frozenCurve"));   // the old keys are gone
    CHECK_FALSE (xml->getChildByName ("References")->hasAttribute ("legacy"));   // and the permission with them

    // Reopened (and reopened again): one curve each, not two.
    auto b = std::make_unique<P>();
    b->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    b->setStateInformation (saved.getData(), (int) saved.getSize());
    for (int i = 0; i < 2; ++i) { auto e = openEditor (*b); }
    CHECK (b->references().count (scope::refs::Tab::Eq) == 1);
    CHECK (b->references().count (scope::refs::Tab::Compression) == 1);
    CHECK (b->references().slot (scope::refs::Tab::Eq, 0)->name == "Frozen");
}
