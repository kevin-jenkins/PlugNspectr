// The Distortion tab on the exponential sweep, through the real editor: what
// Measure sends Pre, every way it stops, the result drawn from a capture, and
// what survives save and reopen, 1.3.0's frozen curve included.
#include "doctest.h"
#include "helpers.h"
#include "sweep_helpers.h"
#include "Post/PostProcessor.h"
#include "post_ui.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include "waits.h"

using P = PostProcessor;
using E = PostUi;
namespace sw = scope::sweep;

namespace
{
std::unique_ptr<P> prepared()
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (scopetest::kSR, scopetest::kBlk);
    p->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    return p;
}
std::unique_ptr<E> openEditor (P& p) { return openPostUi (p); }
void runTimer (int ms) { scopetest::pumpMessages (ms); }
// Lets what was posted run, then ticks the editor's timer: a fixed wait can
// see no tick at all on a busy machine.
void settle (E& e) { runTimer (50); for (int i = 0; i < 3; ++i) e.tickForTest(); }
juce::MemoryBlock stateOf (P& p) { juce::MemoryBlock mb; p.getStateInformation (mb); return mb; }

// The Distortion tab showing, Measure on.
void measureDistortion (E& e)
{
    e.selectTabForTest (E::TabThd);
    if (! e.thdViewForTest().isMeasureActive()) e.thdViewForTest().clickMeasureForTest();
}

// A project saved by 1.3.0 with a frozen stepped-THD curve: its 120 bins
// (50 Hz..5 kHz), the first `validBins` measured, as "frozenCurve" and
// "frozenValid"; and no sweep length (1.3.0 had none).
juce::MemoryBlock project130 (P& p, int validBins, int curveFloats = 120)
{
    juce::MemoryBlock blob = stateOf (p);
    auto root = juce::ValueTree::fromXml (*P::getXmlFromBinary (blob.getData(), (int) blob.getSize()));
    root.removeProperty ("sweepLength", nullptr);
    root.setProperty ("version", 1, nullptr);   // before the reference store
    root.removeChild (root.getChildWithName ("References"), nullptr);
    auto ui = root.getOrCreateChildWithName ("UI", nullptr);
    ui.setProperty ("tab", "distortion", nullptr);
    auto dist = ui.getOrCreateChildWithName ("Distortion", nullptr);
    std::vector<float> curve ((size_t) curveFloats);
    for (int b = 0; b < curveFloats; ++b) curve[(size_t) b] = 0.1f + 0.01f * (float) b;
    juce::String valid;
    for (int b = 0; b < 120; ++b) valid << (b < validBins ? '1' : '0');
    dist.setProperty ("frozen", true, nullptr);
    dist.setProperty ("frozenCurve", scope::state::encodeFloats (curve), nullptr);
    dist.setProperty ("frozenValid", valid, nullptr);
    juce::MemoryBlock out;
    P::copyXmlToBinary (*root.createXml(), out);
    return out;
}

// Pre plays one whole cycle of the sweep from its start, through a
// waveshaper (y = x + 0.1 x², band-limited as an oversampled one).
void captureOneCycle (P& p, int lengthIndex)
{
    auto feed = scopetest::feedFor (lengthIndex);
    feed.device = [&feed] (int at, double) { return scopetest::bandLimitedShaper (feed.plan, at, feed.amp, 0.1, 0.0); };
    feed.run (p, feed.plan.cycleSamples + scopetest::kBlk);
}

// Pre plays one whole cycle; Post receives `device (i, x)` (i: the sample's
// place in the cycle, x: Pre's sample).
void captureWith (P& p, int lengthIndex, std::function<double (int, double)> device)
{
    auto feed = scopetest::feedFor (lengthIndex);
    feed.device = std::move (device);
    feed.run (p, feed.plan.cycleSamples + scopetest::kBlk);
}

// White noise of rms `rms`.
std::function<double (int, double)> noise (double rms, juce::int64 seed)
{
    auto rng = std::make_shared<juce::Random> (seed);
    return [rng, rms] (int, double) { return rms * std::sqrt (3.0) * (2.0 * rng->nextDouble() - 1.0); };
}

// Pumps the editor's timer until the processor has analysed another capture,
// then ticks the editor so its views show it.
bool waitForCapture (P& p, E& e, uint32_t before)
{
    scopetest::waitUntil ([&] { return p.sweepDistortionGeneration() != before; }, [] { runTimer (50); });
    settle (e);
    return p.sweepDistortionGeneration() != before;
}

// Waits (pumping the editor's timer) for the view to show a result.
bool waitForResult (E& e)
{
    scopetest::waitUntil ([&] { return ! (! e.thdViewForTest().resultForTest().valid); }, [] { runTimer (50); });
    return e.thdViewForTest().resultForTest().valid;
}
} // namespace

TEST_CASE ("Distortion UI: Measure plays the sweep at the tone level, only while the tab shows")
{
    auto p = prepared();
    auto e = openEditor (*p);
    e->setToneLevelForTest (-18.0);
    measureDistortion (*e);
    CHECK (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimSweep);
    CHECK (p->lastCommandForTest().sweepLength == (uint32_t) sw::kDefaultLength);
    CHECK (p->lastCommandForTest().testToneLevelDb == doctest::Approx (-18.0));
    CHECK (e->isStimulusActiveForTest());

    e->thdViewForTest().clickMeasureForTest();       // off
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimOff);

    // Another tab: Scope stops the sweep, and it doesn't come back by itself
    // when the tab shows again (the frame's rule).
    measureDistortion (*e);
    REQUIRE (p->isSweepMeasuring());
    e->selectTabForTest (E::TabSpectrum);
    CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimOff);
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK_FALSE (e->isStimulusActiveForTest());
    e->selectTabForTest (E::TabThd);
    CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimOff);
    CHECK_FALSE (p->isSweepMeasuring());
}

TEST_CASE ("Distortion UI: a new length reaches Pre at once, and the level follows the tone slider")
{
    auto p = prepared();
    auto e = openEditor (*p);
    measureDistortion (*e);
    e->thdViewForTest().clickLengthForTest (2);
    CHECK (p->getSweepLength() == 2);
    CHECK (p->lastCommandForTest().sweepLength == 2u);
    e->setToneLevelForTest (-24.0);
    CHECK (p->lastCommandForTest().testToneLevelDb == doctest::Approx (-24.0));
    CHECK (p->getSweepLevelDb() == doctest::Approx (-24.0f));
}

TEST_CASE ("Distortion UI: a host load stops the sweep")
{
    auto p = prepared();
    const auto blob = stateOf (*p);
    auto e = openEditor (*p);
    measureDistortion (*e);
    p->setStateInformation (blob.getData(), (int) blob.getSize());
    scopetest::waitUntil ([&] { return ! (p->isSweepMeasuring()); }, [] { runTimer (50); });
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimOff);
}

TEST_CASE ("Distortion UI: the transport stopping stops the sweep")
{
    auto p = prepared();
    auto e = openEditor (*p);
    p->setTestTransportPlaying (true);
    settle (*e);
    measureDistortion (*e);
    p->setTestTransportPlaying (false);
    scopetest::waitUntil ([&] { return ! (p->isSweepMeasuring()); }, [] { runTimer (50); });
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimOff);
    CHECK_FALSE (e->thdViewForTest().isMeasureActive());
}

TEST_CASE ("Distortion UI: closing the editor stops the sweep, and reopening doesn't start it")
{
    auto p = prepared();
    {
        auto e = openEditor (*p);
        measureDistortion (*e);
    }
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimOff);
    auto e = openEditor (*p);
    CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimOff);
    CHECK_FALSE (e->isStimulusActiveForTest());
}

TEST_CASE ("Distortion UI: a capture is analysed off the message thread and drawn")
{
    auto p = prepared();
    auto e = openEditor (*p);
    CHECK (p->sweepInBackground());                   // the view started the worker
    e->thdViewForTest().clickLengthForTest (0);
    measureDistortion (*e);
    settle (*e);
    CHECK (e->thdViewForTest().statusForTest() == "Waiting for Pre to play the sweep");

    captureOneCycle (*p, 0);
    REQUIRE (waitForResult (*e));
    const auto& d = e->thdViewForTest().resultForTest();
    int read = 0;
    for (int i = 0; i < d.size(); ++i)
        if (d.thdOk[(size_t) i])
        {
            ++read;
            CHECK (d.pct (2, i) == doctest::Approx (100.0 * 0.1 * 0.5 / 2.0).epsilon (0.03));   // a2 A / 2
        }
    CHECK (read > 100);
    CHECK (e->summaryForTest().text.contains ("across the sweep"));
    // Where the top harmonics are past the sweep, the readout says what THD covers.
    auto at = [&d] (double hz) { int k = 0; while (k + 1 < d.size() && d.freqHz[(size_t) k] < hz) ++k; return k; };
    CHECK (e->thdViewForTest().thdNameForTest (at (1000.0))  == "THD");
    CHECK (e->thdViewForTest().thdNameForTest (at (6000.0))  == "THD (H2-H3)");
    CHECK (e->thdViewForTest().thdNameForTest (at (10000.0)) == "THD (H2)");

    // A capture that can't be read leaves the last curve up: Pre silent, or
    // Post silent (the device muting); and an editor opened after it still
    // finds that curve.
    for (bool preSilent : { true, false })
    {
        CAPTURE (preSilent);
        const auto before = p->sweepDistortionGeneration();
        auto silent = scopetest::feedFor (0);
        if (preSilent) silent.amp = 0.0;
        else           silent.plugin = [] (double) { return 0.0; };
        silent.run (*p, silent.plan.cycleSamples + scopetest::kBlk);
        scopetest::waitUntil ([&] { return ! (p->sweepDistortionGeneration() == before); }, [] { runTimer (50); });
        REQUIRE (p->sweepDistortionGeneration() != before);
        settle (*e);
        CHECK (e->thdViewForTest().resultForTest().valid);
    }
    e->setThdCursorForTest (400);                     // the readout draws
    e->thdViewForTest().clickMeasureForTest();
    CHECK (e->thdViewForTest().statusForTest().isEmpty());
    e.reset();
    auto reopened = openEditor (*p);                  // a later editor still finds the curve
    // Its timer picks the curve up within a few ticks; a busy runner (macOS
    // CI) can take longer than one 100 ms slice to deliver them.
    CHECK (waitForResult (*reopened));
}

TEST_CASE ("Distortion UI: the frozen curve and the sweep length survive save and reopen")
{
    auto a = prepared();
    juce::MemoryBlock blob;
    std::vector<float> hz, thd;
    {
        auto e = openEditor (*a);
        e->thdViewForTest().clickLengthForTest (0);
        measureDistortion (*e);
        captureOneCycle (*a, 0);
        REQUIRE (waitForResult (*e));
        e->freezeThdForTest();
        REQUIRE (e->thdFrozenForTest());
        hz  = e->thdViewForTest().frozenHzForTest();
        thd = e->thdViewForTest().frozenThdForTest();
    }
    blob = stateOf (*a);

    auto b = prepared();
    b->setStateInformation (blob.getData(), (int) blob.getSize());
    CHECK (b->getSweepLength() == 0);
    auto e2 = openEditor (*b);
    CHECK (e2->thdFrozenForTest());
    CHECK (e2->thdViewForTest().frozenHzForTest()  == hz);
    CHECK (e2->thdViewForTest().frozenThdForTest() == thd);
    CHECK (e2->thdViewForTest().frozenLabelForTest() == "Curve 1");   // its own, not 1.3.0's
}

TEST_CASE ("Distortion UI: the axis runs to fs/4 (20 kHz at most), and a curve frozen at a higher rate stops at it")
{
    // Frozen at 96 kHz (points to 20 kHz), reopened at 48 kHz (the axis
    // stops at 12 kHz): the points above it are left off, not stacked on
    // the edge as a spike.
    auto src = prepared();
    juce::MemoryBlock blob = stateOf (*src);
    auto root = juce::ValueTree::fromXml (*P::getXmlFromBinary (blob.getData(), (int) blob.getSize()));
    root.setProperty ("version", 1, nullptr);   // a project from before the reference store
    root.removeChild (root.getChildWithName ("References"), nullptr);
    auto dist = root.getOrCreateChildWithName ("UI", nullptr).getOrCreateChildWithName ("Distortion", nullptr);
    std::vector<float> hz, thd;
    for (int i = 0; i < 100; ++i) { hz.push_back ((float) (20.0 * std::pow (1000.0, i / 99.0))); thd.push_back (0.5f); }
    dist.setProperty ("frozen", true, nullptr);
    dist.setProperty ("frozenHz",  scope::state::encodeFloats (hz),  nullptr);
    dist.setProperty ("frozenThd", scope::state::encodeFloats (thd), nullptr);
    juce::MemoryBlock project;
    P::copyXmlToBinary (*root.createXml(), project);

    auto p = prepared();
    p->setStateInformation (project.getData(), (int) project.getSize());
    auto e = openEditor (*p);
    REQUIRE (e->thdFrozenForTest());
    CHECK (e->thdViewForTest().axisTopHzForTest() == doctest::Approx (12000.0));
    const auto path = e->thdViewForTest().frozenPathForTest();
    std::vector<float> xs;
    for (juce::Path::Iterator it (path); it.next(); ) xs.push_back (it.x1);
    REQUIRE (xs.size() > 10u);
    const float right = *std::max_element (xs.begin(), xs.end());
    CHECK (std::count_if (xs.begin(), xs.end(), [right] (float x) { return x > right - 0.5f; }) == 1);
    CHECK (e->thdViewForTest().frozenLabelForTest() == "Frozen");

    // At 192 kHz the axis stops where the grid does, 20 kHz, not at 48 kHz.
    auto hi = std::make_unique<P>();
    hi->setRateAndBufferSizeDetails (192000.0, scopetest::kBlk);
    hi->prepareToPlay (192000.0, scopetest::kBlk);
    auto eh = openEditor (*hi);
    CHECK (eh->thdViewForTest().axisTopHzForTest() == doctest::Approx (sw::kGridHiHz));
}

TEST_CASE ("Distortion UI: a 1.3.0 project's frozen stepped-THD curve converts")
{
    auto src = prepared();
    const auto blob = project130 (*src, 60);
    auto p = prepared();
    p->setSweepLength (0);                            // the instance's own: a load sets the default
    p->setStateInformation (blob.getData(), (int) blob.getSize());
    CHECK (p->getSweepLength() == sw::kDefaultLength);
    auto e = openEditor (*p);
    CHECK (e->activeTabForTest() == E::TabThd);
    REQUIRE (e->thdFrozenForTest());
    const auto hz  = e->thdViewForTest().frozenHzForTest();   // copies: the editor closes below
    const auto thd = e->thdViewForTest().frozenThdForTest();
    REQUIRE (hz.size() == 60u);                       // the measured bins only
    CHECK (hz.front() == doctest::Approx (50.0f));
    CHECK (hz[59] == doctest::Approx (50.0 * std::pow (100.0, 59.0 / 119.0)).epsilon (1e-5));
    CHECK (thd[10] == doctest::Approx (0.2f));
    // It measured something else (H2..H8 from a stepped tone), and says so.
    CHECK (e->thdViewForTest().frozenLabelForTest().contains ("1.3.0"));
    CHECK_FALSE (e->isStimulusActiveForTest());       // a load never starts a test signal
    measureDistortion (*e);                           // and the tab works
    CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimSweep);

    // Saved again, it is in the new form and reads back the same.
    { auto closing = std::move (e); }
    const auto again = stateOf (*p);
    auto p2 = prepared();
    p2->setStateInformation (again.getData(), (int) again.getSize());
    auto e2 = openEditor (*p2);
    CHECK (e2->thdViewForTest().frozenHzForTest() == hz);
    CHECK (e2->thdViewForTest().frozenLabelForTest().contains ("1.3.0"));   // still labelled
    // A new curve goes beside it, in the next slot, with a name of its own.
    e2->thdViewForTest().clickLengthForTest (0);
    measureDistortion (*e2);
    captureOneCycle (*p2, 0);
    REQUIRE (waitForResult (*e2));
    e2->freezeThdForTest();
    const auto& slots = e2->thdViewForTest().slotsForTest().slots();
    REQUIRE (slots.size() == 2u);
    CHECK (slots[0].name.contains ("1.3.0"));
    CHECK (slots[1].name == "Curve 1");
    const auto xml = P::getXmlFromBinary (again.getData(), (int) again.getSize());
    CHECK_FALSE (xml->toString().contains ("frozenCurve"));
}

TEST_CASE ("Distortion UI: a damaged 1.3.0 frozen curve is dropped, and the tab still works")
{
    for (int floats : { 119, 0 })
    {
        CAPTURE (floats);
        auto src = prepared();
        const auto blob = project130 (*src, 60, floats);
        auto p = prepared();
        p->setStateInformation (blob.getData(), (int) blob.getSize());
        auto e = openEditor (*p);
        CHECK_FALSE (e->thdFrozenForTest());
        CHECK (e->thdViewForTest().frozenHzForTest().empty());
        measureDistortion (*e);
        CHECK (p->lastCommandForTest().dynMeasureMode == scope::StimSweep);
    }
}

TEST_CASE ("Distortion UI: Post not hearing Pre's sweep says so, and keeps the last curve")
{
    auto p = prepared();
    auto e = openEditor (*p);
    e->thdViewForTest().clickLengthForTest (0);
    measureDistortion (*e);
    captureOneCycle (*p, 0);
    REQUIRE (waitForResult (*e));

    // Post hears only noise (a routing mistake): no number, a routing hint.
    const auto first = p->sweepDistortionGeneration();
    captureWith (*p, 0, noise (0.05, 3));
    REQUIRE (waitForCapture (*p, *e, first));
    CHECK (p->sweepStatus() == scope::SweepStatus::NotHearingPre);
    CHECK (e->thdViewForTest().statusForTest().contains ("check the routing"));
    CHECK (e->summaryForTest().text.contains ("check the routing"));
    CHECK (e->thdViewForTest().resultForTest().valid);    // the last good curve stays up
    REQUIRE (p->isSweepRunning());                        // a sweep in progress still shows, with the hint
    CHECK (e->thdViewForTest().statusForTest().startsWith ("Sweeping"));

    // A new rate forgets it (those captures are gone).
    p->prepareToPlay (2.0 * scopetest::kSR, scopetest::kBlk);
    CHECK (p->sweepStatus() == scope::SweepStatus::None);
    p->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    const auto onceMore = p->sweepDistortionGeneration();
    captureWith (*p, 0, noise (0.05, 5));
    REQUIRE (waitForCapture (*p, *e, onceMore));
    REQUIRE (p->sweepStatus() == scope::SweepStatus::NotHearingPre);

    // A new measurement forgets it: no stale hint before its first capture.
    e->thdViewForTest().clickMeasureForTest();            // stop
    CHECK (p->sweepStatus() == scope::SweepStatus::NotHearingPre);
    measureDistortion (*e);                               // start again
    CHECK (p->sweepStatus() == scope::SweepStatus::None);
    CHECK_FALSE (e->thdViewForTest().statusForTest().contains ("check the routing"));
    CHECK_FALSE (e->summaryForTest().text.contains ("check the routing"));
    const auto again = p->sweepDistortionGeneration();
    captureWith (*p, 0, noise (0.05, 4));
    REQUIRE (waitForCapture (*p, *e, again));
    CHECK (p->sweepStatus() == scope::SweepStatus::NotHearingPre);

    // Routed right again, the hint goes.
    const auto before = p->sweepDistortionGeneration();
    captureOneCycle (*p, 0);
    REQUIRE (waitForCapture (*p, *e, before));
    CHECK (p->sweepStatus() == scope::SweepStatus::Read);
    CHECK_FALSE (e->thdViewForTest().statusForTest().contains ("check the routing"));
    CHECK (e->summaryForTest().text.contains ("across the sweep"));
}

TEST_CASE ("Distortion UI: a device cleaner than the floor reads \"<fl\", not a number")
{
    auto p = prepared();
    auto e = openEditor (*p);
    e->thdViewForTest().clickLengthForTest (0);
    measureDistortion (*e);
    auto n = noise (1.0e-5, 8);
    captureWith (*p, 0, [n] (int i, double x) { return 0.01 * x + n (i, x); });   // clean, 40 dB down
    REQUIRE (waitForResult (*e));
    const auto& d = e->thdViewForTest().resultForTest();
    int under = -1;
    for (int i = 0; i < d.size() && under < 0; ++i)
        if (d.thdOk[(size_t) i] && d.thdFl[(size_t) i] && d.freqHz[(size_t) i] > 1000.0) under = i;
    REQUIRE (under >= 0);
    const auto rows = e->thdViewForTest().readoutForTest (under);
    CHECK (rows.contains ("THD <fl"));
    CHECK (rows.contains ("H2 <fl"));
    CHECK (rows.contains ("H3 <fl"));
    CHECK (e->summaryForTest().text.contains ("Under the measurement floor"));
    e->setThdCursorForTest (400);                     // the readout and the dashed floor draw
}
