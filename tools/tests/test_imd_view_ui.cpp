// Intermodulation on the Harmonics tab (kevin-jenkins/biltroy-bench-backlog#65),
// through Scope's own window: the tab's signal segments, the IMD view in the
// Harmonics view's place, what Pre is told to play, the dock's test panel,
// the reading drawn from a real measurement, and the shape kept with the
// project.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "post_ui.h"
#include "Views/ImdView.h"
#include "../../PlugNspectrPre/Source/PnsTwinTone.h"

#include <memory>
#include <vector>

using P = PlugNspectrPostProcessor;
using E = PostUi;

namespace
{
juce::MemoryBlock stateOf (P& p) { juce::MemoryBlock mb; p.getStateInformation (mb); return mb; }

// A click on one of a view's signal segments, as the mouse makes it.
void clickShape (ToneShapeSegments& seg, int shape)
{
    auto& b = seg.buttonForTest (shape);
    b.setToggleState (true, juce::dontSendNotification);
    if (b.onClick) b.onClick();
}

struct ImdRig
{
    P p;
    std::unique_ptr<E> e;
    ImdRig (double sr = pnst::kSR)
    {
        p.setRateAndBufferSizeDetails (sr, pnst::kBlk);
        p.prepareToPlay (sr, pnst::kBlk);
        e = openPostUi (p);
        e->selectTabForTest (E::TabHarmonics);
    }
    PostTabs& tabs() { return e->content(); }
    ImdView&  imd()  { return tabs().imdView(); }

    // `frames` averaged frames of the twin tone the tab asked for, through the plugin.
    void play (int frames, const std::function<float (float)>& plugin)
    {
        const auto& s = *pns::imd::standardFor (tabs().harmonicsShape());
        const double sr = p.getSampleRate();
        const int N = pns::imd::twinTone (s, sr).fftSize;
        pns::TwinToneGenerator gen;
        std::vector<float> pre ((size_t) pnst::kBlk), post ((size_t) pnst::kBlk);
        const long total = (long) N * (frames + P::kHarmWarmup);
        for (long done = 0; done < total; done += pnst::kBlk)
        {
            const int n = (int) std::min<long> (pnst::kBlk, total - done);
            gen.render (pre.data(), n, s, sr, std::pow (10.0, tabs().toneLevel() / 20.0));
            for (int i = 0; i < n; ++i) post[(size_t) i] = plugin (pre[(size_t) i]);
            p.injectHarmonicsBlock (pre.data(), post.data(), n);
        }
        imd().update();
    }
};

int countHue (const juce::Image& img, juce::Colour want)
{
    auto on = [] (juce::uint8 v) { return v > 0x80; };
    int n = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
        {
            const auto c = img.getPixelAt (x, y);
            const int r = c.getRed(), g = c.getGreen(), b = c.getBlue();
            const int hi = juce::jmax (r, g, b);
            if (hi < 60) continue;
            auto lit = [&] (int v) { return v > hi / 2 + 20; };
            n += (lit (r) == on (want.getRed()) && lit (g) == on (want.getGreen()) && lit (b) == on (want.getBlue())) ? 1 : 0;
        }
    return n;
}
} // namespace

TEST_CASE ("IMD (#65): the Harmonics tab's signal segments swap in the IMD view, and Pre plays the twin tone")
{
    ImdRig r;
    auto& harm = r.tabs().harmonicsView();
    CHECK (harm.isVisible());
    CHECK (harm.shapeSegments().isVisible());
    CHECK_FALSE (r.imd().isVisible());

    clickShape (harm.shapeSegments(), pns::ToneSmpte);
    CHECK (r.tabs().harmonicsShape() == pns::ToneSmpte);
    CHECK (r.imd().isVisible());
    CHECK_FALSE (harm.isVisible());
    CHECK (r.imd().shapeSegments().shape() == pns::ToneSmpte);   // the shown view's segments agree

    // The dock: the standard's signal under Measure, LEVEL alone (no TONE).
    CHECK (r.e->testPanelForTest().signal == "60 Hz + 7 kHz");
    CHECK_FALSE (r.e->knobForTest (1).isVisible());
    CHECK (r.e->knobForTest (2).isVisible());

    r.tabs().setMeasureActive (true);
    const auto& c = r.p.lastCommandForTest();
    CHECK (c.testToneActive == 1u);
    CHECK (c.toneShape == pns::ToneSmpte);
    CHECK (r.p.harmonicsShape() == pns::ToneSmpte);

    // CCIF while it plays: Pre is told at once, and the reading starts over.
    clickShape (r.imd().shapeSegments(), pns::ToneCcif);
    CHECK (r.p.lastCommandForTest().toneShape == pns::ToneCcif);
    CHECK (r.p.lastCommandForTest().testToneActive == 1u);
    CHECK (r.e->testPanelForTest().signal == "19 + 20 kHz");

    // Back to harmonics: the pure tone, TONE and LEVEL, the Harmonics view.
    clickShape (r.imd().shapeSegments(), pns::ToneSine);
    CHECK (r.p.lastCommandForTest().toneShape == pns::ToneSine);
    CHECK (harm.isVisible());
    CHECK_FALSE (r.imd().isVisible());
    CHECK (r.e->knobForTest (1).isVisible());
    CHECK (r.e->testPanelForTest().signal == "Sine");
}

TEST_CASE ("IMD (#65): the twin tone plays on the Harmonics tab only")
{
    ImdRig r;
    r.tabs().setHarmonicsShape (pns::ToneSmpte);
    r.tabs().setMeasureActive (true);
    CHECK (r.p.lastCommandForTest().toneShape == pns::ToneSmpte);
    for (int tab : { (int) E::TabSpectrum, (int) E::TabThd })
    {
        r.e->selectTabForTest (E::TabHarmonics);
        r.tabs().setMeasureActive (true);
        REQUIRE (r.p.lastCommandForTest().testToneActive == 1u);
        r.e->selectTabForTest (tab);
        CHECK (r.p.lastCommandForTest().testToneActive == 0u);   // leaving the tab stops its signal
    }
}

TEST_CASE ("IMD (#65): a real measurement reads in the view, the headline and its hero")
{
    ImdRig r;
    r.tabs().setHarmonicsShape (pns::ToneSmpte);
    r.tabs().setMeasureActive (true);
    const double a = 0.01;   // SMPTE: 2·a·A1, A1 = 0.8 of the peak
    r.play (2, [a] (float x) { return (float) (x + a * x * x); });
    const double expectedPct = 100.0 * 2.0 * a * 0.8 * std::pow (10.0, r.tabs().toneLevel() / 20.0);
    const auto text = r.imd().imdTextForTest (true);
    CAPTURE (text);
    CHECK (text.endsWith (" %"));
    CHECK (text.getDoubleValue() == doctest::Approx (expectedPct).epsilon (0.06));   // 0.5 dB
    CHECK (r.imd().imdTextForTest (false).endsWith (" dB"));                           // the tones alone: float rounding, deep down

    const auto sm = r.e->summaryForTest();
    CHECK (sm.text.contains ("intermodulation (SMPTE)"));
    CHECK (sm.heroLabel == "IMD");
    CHECK (sm.heroUnit == "%");

    // The products' rows: the first pair read, the fourth under the floor.
    const auto rows = r.imd().productRowsForTest();
    REQUIRE (rows.size() == pns::imd::kMaxProducts);
    CHECK (rows[0].startsWith ("f2-60|"));
    CHECK (rows[0].endsWith (" dB"));
    CHECK (rows[7] == "f2+240|<fl");
}

TEST_CASE ("IMD (#65): a clean plugin reads at the floor, and says so")
{
    ImdRig r;
    r.tabs().setHarmonicsShape (pns::ToneCcif);
    r.tabs().setMeasureActive (true);
    r.play (2, [] (float x) { return x; });
    CHECK (r.imd().imdTextForTest (true).startsWith ("< "));
    const auto sm = r.e->summaryForTest();
    CHECK (sm.text.startsWith ("Clean"));
    CHECK (sm.heroValue.startsWith ("<"));
}

TEST_CASE ("IMD (#65): the view draws the spectrum around the products in the plot style's colours")
{
    ImdRig r;
    r.tabs().setHarmonicsShape (pns::ToneSmpte);
    r.tabs().setMeasureActive (true);
    r.play (2, [] (float x) { return x + 0.05f * x * x; });
    auto style = scope::theme::plotStyle();
    style.post = juce::Colour (0xff00ff00);   // sentinels
    style.warn = juce::Colour (0xffff00ff);
    r.imd().setPlotStyle (style);
    const auto img = r.imd().createComponentSnapshot (r.imd().getLocalBounds());
    CHECK (countHue (img, style.post) > 100);   // the plugin's spectrum
    CHECK (countHue (img, style.warn) > 20);    // a dot on each product read

    // SMPTE: the high tone in the middle, five low-tone steps either side.
    const auto ax = r.imd().freqAxisForTest();
    const auto t = pns::imd::twinTone (pns::imd::kSmpte, pnst::kSR);
    CHECK (0.5 * (ax.lo + ax.hi) == doctest::Approx (t.highHz));
    CHECK (ax.hi - ax.lo == doctest::Approx (10.0 * t.lowHz));

    // CCIF: from 0 Hz to past its 21 kHz product.
    r.tabs().setHarmonicsShape (pns::ToneCcif);
    const auto bx = r.imd().freqAxisForTest();
    CHECK (bx.lo == 0.0);
    CHECK (bx.hi > 21000.0);
}

TEST_CASE ("IMD (#65): nothing measured says what to do; CCIF under 44.1 kHz says why it can't")
{
    {
        ImdRig r;
        r.tabs().setHarmonicsShape (pns::ToneSmpte);
        CHECK (r.imd().wellMessageForTest().contains ("Pre plays two tones (60 Hz + 7 kHz)"));
    }
    {
        ImdRig r (32000.0);
        r.tabs().setHarmonicsShape (pns::ToneCcif);
        CHECK (r.imd().wellMessageForTest().contains ("44.1 kHz"));
        CHECK (r.e->summaryForTest().text.startsWith ("Can't measure"));
    }
}

TEST_CASE ("IMD (#65): a muted twin tone has nothing to measure against")
{
    ImdRig r;
    r.tabs().setHarmonicsShape (pns::ToneSmpte);
    r.tabs().setMeasureActive (true);
    r.play (1, [] (float) { return 0.0f; });
    CHECK (r.imd().imdTextForTest (true) == "---");
    CHECK (r.e->summaryForTest().text.startsWith ("Can't measure"));
}

TEST_CASE ("IMD (#65): the signal segments sit left of the title, clear of the THD+N band, at the smallest window")
{
    ImdRig r;
    r.e->setSize (960, 600);
    auto& harm = r.tabs().harmonicsView();
    harm.setToneActive (true);   // the band shows with a result
    const auto seg = harm.shapeSegments().getBounds();
    CHECK (seg.getWidth() == harm.shapeSegments().preferredWidth());
    CHECK (seg.getX() < 20);
    // The title, then the badge and the band's caption, sit between them:
    // the title's room is past the segments and short of the band, and not
    // empty (the Harmonics test checks it holds the whole title).
    const auto title = harm.titleAreaForTest();
    CHECK (title.getX() >= (float) (seg.getRight() + ToneShapeSegments::kGapAfter));
    CHECK (title.getWidth() > 0.0f);
    CHECK (title.getRight() < (float) harm.bandButtonForTest (0).getX());
}

TEST_CASE ("IMD (#65): closing the window holds the reading, as the pure tone's is held")
{
    ImdRig r;
    r.tabs().setHarmonicsShape (pns::ToneSmpte);
    r.tabs().setMeasureActive (true);
    r.play (2, [] (float x) { return x + 0.05f * x * x; });
    P::ImdResult before;
    r.p.getImd (before);
    REQUIRE (before.post.valid);

    r.e.reset();                       // the window closes: the tone stops, the average is held
    P::ImdResult held;
    r.p.getImd (held);
    CHECK (held.frames == before.frames);
    CHECK (held.post.ratio == doctest::Approx (before.post.ratio));

    r.e = openPostUi (r.p);            // and it is still there when the window opens again
    CHECK (r.tabs().harmonicsShape() == pns::ToneSmpte);
    P::ImdResult reopened;
    r.p.getImd (reopened);
    CHECK (reopened.frames == before.frames);
}

TEST_CASE ("IMD (#65): leaving the tab holds the reading, as the pure tone's is held")
{
    for (int tab : { (int) E::TabSpectrum, (int) E::TabThd })
    {
        CAPTURE (tab);
        ImdRig r;
        r.tabs().setHarmonicsShape (pns::ToneSmpte);
        r.tabs().setMeasureActive (true);
        r.play (2, [] (float x) { return x + 0.05f * x * x; });
        P::ImdResult before;
        r.p.getImd (before);
        REQUIRE (before.frames == 2);

        r.e->selectTabForTest (tab);
        r.e->selectTabForTest (E::TabHarmonics);
        P::ImdResult after;
        r.p.getImd (after);
        CHECK (after.frames == before.frames);
        CHECK (after.post.ratio == doctest::Approx (before.post.ratio));
    }
}

TEST_CASE ("IMD (#65): the signal survives save and reopen, and a load never starts it")
{
    auto a = std::make_unique<P>();
    a->prepareToPlay (pnst::kSR, pnst::kBlk);
    juce::MemoryBlock blob;
    {
        auto e = openPostUi (*a);
        e->selectTabForTest (E::TabHarmonics);
        e->content().setHarmonicsShape (pns::ToneCcif);
        e->content().setMeasureActive (true);
    }
    blob = stateOf (*a);

    auto b = std::make_unique<P>();
    b->prepareToPlay (pnst::kSR, pnst::kBlk);
    b->setStateInformation (blob.getData(), (int) blob.getSize());
    auto e2 = openPostUi (*b);
    CHECK (e2->activeTabForTest() == E::TabHarmonics);
    CHECK (e2->content().harmonicsShape() == pns::ToneCcif);
    CHECK (e2->content().imdView().isVisible());
    CHECK (e2->content().imdView().shapeSegments().shape() == pns::ToneCcif);
    CHECK_FALSE (e2->isStimulusActiveForTest());
    CHECK (b->lastCommandForTest().testToneActive == 0u);

    // A project from before IMD has no signal saved: the pure tone.
    juce::ValueTree ui ("UI");
    ui.setProperty ("tab", "harmonics", nullptr);
    e2.reset();
    auto c = std::make_unique<P>();
    c->prepareToPlay (pnst::kSR, pnst::kBlk);
    c->setUiStateFromEditor (ui, c->stateGeneration());
    auto e3 = openPostUi (*c);
    CHECK (e3->content().harmonicsShape() == pns::ToneSine);
}
