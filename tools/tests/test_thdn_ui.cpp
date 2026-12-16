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
    CHECK (p.harmonicsInBackground());           // the view moved THD+N's FFTs off this thread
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

TEST_CASE ("THD+N UI: the rows draw the shown band, marked at the floor")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (pnst::kSR, pnst::kBlk);
    HarmonicsView v (p);
    v.setBounds (0, 0, 900, 500);
    v.setToneActive (true);
    CHECK (v.thdnLabel().post == "---");
    CHECK (v.thdnLabel().mark.isEmpty());

    PlugNspectrPostProcessor::HarmResult r;
    for (auto* t : { &r.thdnPreBand[0], &r.thdnPostBand[0], &r.thdnPreBand[2], &r.thdnPostBand[2] })
        t->valid = true;
    r.thdnPreBand[0].db = -120.0; r.thdnPostBand[0].db = -92.04;   // far over the floor
    r.thdnPreBand[2].db = -95.0;  r.thdnPostBand[2].db = -91.0;    // within 6 dB
    r.thdnAtFloorBand[2] = true;                                    // as the engine marks it
    v.setResultForTest (r);
    CHECK (v.thdnLabel().pre  == "-120.0 dB");
    CHECK (v.thdnLabel().post == "-92.0 dB");
    CHECK (v.thdnLabel().mark.isEmpty());

    // Another band: the same result, no re-read, its own mark.
    v.thdnBandBoxForTest().setSelectedId (3, juce::sendNotificationSync);
    CHECK (v.thdnLabel().post == "-91.0 dB");
    CHECK (v.thdnLabel().mark == "at floor");
    // The box sits under the panel, inside the view.
    CHECK (v.thdnBandBoxForTest().getBottom() <= v.getHeight());
    CHECK (v.thdnBandBoxForTest().getY() > HarmonicsView::kPanelH);
}

TEST_CASE ("THD+N UI: a frozen reading survives a band change after the processor restarts")
{
    // Paused, then the host re-prepares (or the channel mode changes): the
    // processor's frames are gone, the view's reading must not be.
    PlugNspectrPostProcessor p;
    p.prepareToPlay (pnst::kSR, pnst::kBlk);
    HarmonicsView v (p);
    v.setToneActive (true);
    PlugNspectrPostProcessor::HarmResult r;
    r.frames = r.preFrames = 4;
    r.thdnPostBand[1].valid = true; r.thdnPostBand[1].db = -70.0;
    v.setResultForTest (r);
    v.setToneActive (false);                     // paused
    p.prepareToPlay (pnst::kSR * 2, pnst::kBlk);
    v.thdnBandBoxForTest().setSelectedId (2, juce::sendNotificationSync);
    v.update();
    CHECK (v.thdnLabel().post == "-70.0 dB");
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

TEST_CASE ("THD+N UI: the view picks up THD+N the worker publishes after its read")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 4800);
    HarmonicsView v (p);
    v.setToneActive (true);
    const double hz = p.setHarmonicsTone (1000.0, -6.0, true);
    const int N = pns::analysis::harmonicsFftSize (48000.0, 1000.0);
    std::vector<float> pre ((size_t) N), post ((size_t) N);
    double phase = 0.0;
    juce::Random rnd (4);
    for (int f = 0; f < PlugNspectrPostProcessor::kHarmWarmup + 2; ++f)
    {
        for (int i = 0; i < N; ++i)
        {
            phase += juce::MathConstants<double>::twoPi * hz / 48000.0;
            pre [(size_t) i] = (float) (0.5 * std::sin (phase));
            post[(size_t) i] = pre[(size_t) i] + 1.0e-3f * (rnd.nextFloat() - 0.5f);
        }
        p.injectHarmonicsBlock (pre.data(), post.data(), N);
    }
    // The first update reads the averages (THD+N may not be published yet);
    // later ones copy THD+N in once the worker has it, with no new frame.
    for (int t = 0; t < 500 && v.thdnLabel().post == "---"; ++t)
    {
        v.update();
        juce::Thread::sleep (10);
    }
    CHECK (v.thdnLabel().post != "---");
    CHECK (p.thdnInlineForTest() == 0u);
}
