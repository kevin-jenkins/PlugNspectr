// THD+N readout in the Harmonics view (kevin-jenkins/biltroy-bench-backlog#64):
// the band's segments set the band the processor reads, and a reading within 6 dB of
// the floor is marked.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "Views/HarmonicsView.h"

TEST_CASE ("THD+N UI: the band's segments set the processor's band")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (pnst::kSR, pnst::kBlk);
    HarmonicsView v (p);
    v.setBounds (0, 0, 900, 500);
    CHECK (v.shownBandForTest() == 0);
    CHECK (v.bandButtonForTest (0).getToggleState());
    CHECK (p.harmonicsInBackground());           // the view moved THD+N's FFTs off this thread
    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
    {
        CAPTURE (b);
        auto& btn = v.bandButtonForTest (b);
        CHECK (btn.getButtonText() == HarmonicsView::bandLabel (b));
        CHECK (btn.getRadioGroupId() != 0);
        CHECK_FALSE (btn.isVisible());           // nothing to read until the tone runs
    }
    v.setToneActive (true);
    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
    {
        CAPTURE (b);
        CHECK (v.bandButtonForTest (b).isVisible());
        CHECK (v.bandButtonForTest (b).getRight() <= 900);
        if (b > 0) CHECK (v.bandButtonForTest (b).getX() == v.bandButtonForTest (b - 1).getRight());
    }
    v.bandButtonForTest (2).triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    CHECK (p.thdnBand() == 2);
    CHECK (v.shownBandForTest() == 2);
    CHECK_FALSE (v.bandButtonForTest (0).getToggleState());
    // A new view starts on the band in use.
    HarmonicsView v2 (p);
    CHECK (v2.shownBandForTest() == 2);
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
    v.selectBandForTest (2);
    CHECK (v.thdnLabel().post == "-91.0 dB");
    CHECK (v.thdnLabel().mark == "at floor");
    // The segments sit in the title row, above the plot and the panel.
    CHECK (v.bandButtonForTest (2).getBottom() <= v.panelForTest().getY());
    CHECK ((float) v.bandButtonForTest (2).getBottom() <= v.plotRectForTest().getY());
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
    for (auto* h : { &r.pre, &r.post }) { h->amp[0] = 0.5; h->floorDb = -150.0; }   // a tone clear of its floor
    r.thdnPostBand[1].valid = true; r.thdnPostBand[1].db = -70.0;
    v.setResultForTest (r);
    v.setToneActive (false);                     // paused
    p.prepareToPlay (pnst::kSR * 2, pnst::kBlk);
    v.selectBandForTest (1);
    v.update();
    CHECK (v.thdnLabel().post == "-70.0 dB");
}

TEST_CASE ("THD+N UI: a project loaded with the view open moves the band's segments")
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
    CHECK (v.shownBandForTest() == 0);
    p.setStateInformation (state.getData(), (int) state.getSize());
    v.update();
    CHECK (v.shownBandForTest() == 1);
    CHECK (v.bandButtonForTest (1).getToggleState());
    CHECK_FALSE (v.bandButtonForTest (0).getToggleState());
    CHECK (p.thdnBand() == 1);   // following the load didn't write it back
}

namespace
{
// Pre/Post frames of a 1 kHz tone (Post with a little noise) into p.
void feedThdnFrames (PlugNspectrPostProcessor& p, int frames)
{
    const double hz = p.setHarmonicsTone (1000.0, -6.0, true);
    const int N = pns::analysis::harmonicsFftSize (48000.0, 1000.0);
    std::vector<float> pre ((size_t) N), post ((size_t) N);
    double phase = 0.0;
    juce::Random rnd (4);
    for (int f = 0; f < frames; ++f)
    {
        for (int i = 0; i < N; ++i)
        {
            phase += juce::MathConstants<double>::twoPi * hz / 48000.0;
            pre [(size_t) i] = (float) (0.5 * std::sin (phase));
            post[(size_t) i] = pre[(size_t) i] + 1.0e-3f * (rnd.nextFloat() - 0.5f);
        }
        p.injectHarmonicsBlock (pre.data(), post.data(), N);
    }
}
} // namespace

TEST_CASE ("THD+N UI: the view picks up THD+N published after its read")
{
    // The test publishes (as the worker would), so the order is fixed: the
    // view reads the averages first, then only THD+N's generation moves.
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 4800);
    HarmonicsView v (p);
    auto& eng = p.harmonicsEngineForTest();
    CHECK_FALSE (eng.setAfterAnalyseForTest ({}));   // refused: it would race the worker
    eng.setManualAnalysisForTest();
    v.setToneActive (true);
    feedThdnFrames (p, PlugNspectrPostProcessor::kHarmWarmup + 2);
    v.update();
    REQUIRE (v.thdnLabel().post == "---");       // not analysed yet
    eng.analysePending();
    v.update();                                   // no new frame: THD+N alone
    CHECK (v.thdnLabel().post != "---");
    CHECK (p.thdnInlineForTest() == 0u);
}

TEST_CASE ("THD+N UI: a restart clears THD+N with THD, not the last run's")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 4800);
    HarmonicsView v (p);
    auto& eng = p.harmonicsEngineForTest();
    eng.setManualAnalysisForTest();
    v.setToneActive (true);
    feedThdnFrames (p, PlugNspectrPostProcessor::kHarmWarmup + 2);
    eng.analysePending();
    v.update();
    REQUIRE (v.thdnLabel().post != "---");
    p.setHarmonicsTone (1000.0, -12.0, true);    // a level change restarts the run
    v.update();
    CHECK (v.thdnLabel().post == "---");
    CHECK (v.thdnLabel().pre  == "---");
}

TEST_CASE ("THD+N UI: the widest reading fits beside the at-floor mark")
{
    // Post's value is drawn right of the mark; JUCE would put an ellipsis
    // in a value too wide for what is left of the column.
    const int field = HarmonicsView::kMarkedValueW;
    CHECK (field > 0);
    for (const char* text : { "-300.0 dB", "-151.0 dB", "-24.9 dB" })
    {
        CAPTURE (text);
        juce::GlyphArrangement ga;
        ga.addLineOfText (HarmonicsView::readoutValueFont (pns::plot::PlotStyle::classic()), text, 0.0f, 0.0f);
        CHECK (ga.getBoundingBox (0, -1, true).getWidth() <= (float) field);
    }
}
