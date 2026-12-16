// The exponential sine sweep in Post's editor (kevin-jenkins/biltroy-bench-backlog#60).
// It has no tab of its own yet (#61), but the editor sends Pre its command
// and owns every way the stimuli stop: those must stop the sweep too.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <memory>

using P = PlugNspectrPostProcessor;
using E = PlugNspectrPostEditor;

namespace
{
std::unique_ptr<P> prepared()
{
    auto p = std::make_unique<P>();
    p->prepareToPlay (pnst::kSR, pnst::kBlk);
    return p;
}
std::unique_ptr<E> openEditor (P& p)
{
    std::unique_ptr<E> e (dynamic_cast<E*> (p.createEditor()));
    REQUIRE (e != nullptr);
    return e;
}
void runTimer (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }
} // namespace

TEST_CASE ("Sweep UI: while measuring, the editor's command plays the sweep, and the border shows it")
{
    auto p = prepared();
    auto e = openEditor (*p);
    p->setSweepLength (2);
    p->setSweepMeasuring (true);
    e->selectTabForTest (E::TabDynamics);           // the editor sends its command
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimSweep);
    CHECK (p->lastCommandForTest().sweepLength == 2u);
    CHECK (e->isStimulusActiveForTest());
}

TEST_CASE ("Sweep UI: a host load stops the sweep")
{
    auto p = prepared();
    juce::MemoryBlock blob;
    p->getStateInformation (blob);
    auto e = openEditor (*p);
    p->setSweepMeasuring (true);
    p->setStateInformation (blob.getData(), (int) blob.getSize());
    for (int i = 0; i < 40 && p->isSweepMeasuring(); ++i) runTimer (50);
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
}

TEST_CASE ("Sweep UI: the transport stopping stops the sweep")
{
    auto p = prepared();
    auto e = openEditor (*p);
    p->setTestTransportPlaying (true);
    runTimer (100);
    p->setSweepMeasuring (true);
    p->setTestTransportPlaying (false);
    for (int i = 0; i < 40 && p->isSweepMeasuring(); ++i) runTimer (50);
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
}

TEST_CASE ("Sweep UI: closing the editor stops the sweep, and reopening doesn't start it")
{
    auto p = prepared();
    {
        auto e = openEditor (*p);
        p->setSweepMeasuring (true);
    }
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
    auto e = openEditor (*p);
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
    CHECK_FALSE (e->isStimulusActiveForTest());
}
