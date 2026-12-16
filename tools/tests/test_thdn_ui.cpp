// THD+N readout in the Harmonics view (kevin-jenkins/biltroy-bench-backlog#64):
// the band box sets the band the processor reads, and a reading within 6 dB of
// the floor is marked.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "Views/HarmonicsView.h"

TEST_CASE ("THD+N UI: the band box sets the processor's band")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (pnst::kSR, pnst::kBlk);
    HarmonicsView v (p);
    v.setBounds (0, 0, 900, 500);
    auto& box = v.thdnBandBoxForTest();
    CHECK (box.getNumItems() == pns::analysis::kNumThdnBands);
    CHECK (box.getSelectedId() == 1);
    CHECK_FALSE (box.isVisible());               // nothing to read until the tone runs
    v.setToneActive (true);
    CHECK (box.isVisible());
    CHECK (box.getBounds().getRight() <= 900);
    box.setSelectedId (3, juce::sendNotificationSync);
    CHECK (p.thdnBand() == 2);
    // A new view starts on the band in use.
    HarmonicsView v2 (p);
    CHECK (v2.thdnBandBoxForTest().getSelectedId() == 3);
}

TEST_CASE ("THD+N UI: a reading at the floor is marked")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (pnst::kSR, pnst::kBlk);
    HarmonicsView v (p);
    PlugNspectrPostProcessor::HarmResult r;
    CHECK (v.thdnPostTextForTest() == "---");
    r.thdnPost.valid = true; r.thdnPost.db = -92.04;
    r.nearFloor = false;
    v.setResultForTest (r);
    CHECK (v.thdnPostTextForTest() == "-92.0 dB");
    r.nearFloor = true;
    v.setResultForTest (r);
    CHECK (v.thdnPostTextForTest() == "-92.0 dB (floor)");
}

TEST_CASE ("THD+N UI: a project loaded with the view open moves the band box")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (pnst::kSR, pnst::kBlk);
    HarmonicsView v (p);
    v.setToneActive (true);
    juce::MemoryBlock state;
    p.setThdnBand (1);
    p.getStateInformation (state);
    p.setThdnBand (0);
    v.update();
    CHECK (v.thdnBandBoxForTest().getSelectedId() == 1);
    p.setStateInformation (state.getData(), (int) state.getSize());
    v.update();
    CHECK (v.thdnBandBoxForTest().getSelectedId() == 2);
    CHECK (p.thdnBand() == 1);   // following the load didn't write it back
}
