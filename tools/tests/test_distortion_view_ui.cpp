// The Distortion tab on the shared plot component (kevin-jenkins/biltroy-bench-
// backlog#110): THD by frequency over the measurement's own floor, every
// colour from the PlotStyle it is given, the level in dB below the tone, and
// in Scope the tab's question and the Biltroy theme.

#include "doctest.h"
#include "Views/Plot.h"
#include "Views/ThdSweepView.h"
#include "well_edges.h"
#include "Views/HarmonicsView.h"
#include "Views/EnvelopeView.h"
#include "Theme/ScopePlotStyle.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Frame/ScopeControls.h"
#include "PlugNspectrTheme.h"
#include "BiltroyThemeTokens.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

namespace
{
namespace tk = biltroy::theme;

// A sweep's result as the processor hands it over: THD worstPct at 30 Hz,
// falling to 0.05 % by 1 kHz, mostly H2, over a floor of 0.002 %.
pns::SweepDistortion sweepResult (float worstPct = 2.0f)
{
    pns::SweepDistortion d;
    d.valid = true;
    d.status = pns::SweepStatus::Read;
    d.sampleRate = 48000.0;
    constexpr int n = 200;
    for (auto& v : d.harmonicPct) v.assign (n, 0.0f);
    for (auto& v : d.harmonicOk)  v.assign (n, 0);
    for (auto& v : d.harmonicFl)  v.assign (n, 0);
    for (int i = 0; i < n; ++i)
    {
        const double f = 20.0 * std::pow (12000.0 / 20.0, (double) i / (n - 1));
        const float thd = (float) (0.05 + (worstPct - 0.05) * std::pow (30.0 / std::max (f, 30.0), 2.0));
        d.freqHz.push_back (f);
        d.thdPct.push_back (thd);
        d.thdOk.push_back (1);
        d.thdFl.push_back (0);
        d.thdFloorPct.push_back (0.002f);
        d.thdTop.push_back ((uint8_t) pns::sweepdist::kMaxHarmonic);
        d.harmonicPct[0][(size_t) i] = 0.9f * thd; d.harmonicOk[0][(size_t) i] = 1;
        d.harmonicPct[1][(size_t) i] = 0.3f * thd; d.harmonicOk[1][(size_t) i] = 1;
    }
    return d;
}

struct DistRig
{
    PlugNspectrPostProcessor p;
    std::unique_ptr<ThdSweepView> v;
    DistRig()
    {
        p.setRateAndBufferSizeDetails (48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        v = std::make_unique<ThdSweepView> (p);
        v->setSize (1000, 500);
        v->setResultForTest (sweepResult());
    }
    juce::Image snap() { return v->createComponentSnapshot (v->getLocalBounds()); }
};

int countExact (const juce::Image& img, juce::Colour want)
{
    int n = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
            n += img.getPixelAt (x, y) == want ? 1 : 0;
    return n;
}

// Pixels whose lit channels match want's: a pure-primary sentinel colour,
// blended over the well or antialiased, still counts.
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

struct ScopeRig
{
    scope::RoleShared shared;
    BiltroyScopeProcessor p;
    std::unique_ptr<BiltroyScopeEditor> e;
    ScopeRig()
    {
        std::memset ((void*) &shared, 0, sizeof (shared));
        p.attachRoleForTest (&shared);
        p.prepareToPlay (48000.0, 512);
        p.setRoleSetting (BiltroyScopeProcessor::RoleSetting::Post);
        e.reset (dynamic_cast<BiltroyScopeEditor*> (p.createEditor()));
        REQUIRE (e != nullptr);
        REQUIRE (e->frameForTest() != nullptr);
    }
    scope::ScopeFrame& frame() { return *e->frameForTest(); }
};
} // namespace

TEST_CASE ("Distortion: the window, well, floor, THD and its fill, the frozen curve and the legend come from the plot style (#110)")
{
    // Each field gets a colour nothing else on the tab uses. A view that went
    // back to a 1.x constant for any of them would leave its count at zero.
    DistRig r;
    r.v->freezeForTest();
    r.v->setResultForTest (sweepResult (0.5f));   // a new curve under the frozen one
    auto style = scope::theme::plotStyle();
    const juce::Colour window (0xFF006000u), well (0xFF000060u), floorLine (0xFFFF00FFu),
                       thd (0xFF00FFFFu), frozen (0xFFFFFF00u), legend (0xFFFF0000u);
    style.background = window; style.well = well; style.wellBorder = well;
    style.pre = floorLine; style.post = thd; style.reference = frozen; style.legendText = legend;
    r.v->setPlotStyle (style);

    const auto img = r.snap();
    CHECK (img.getPixelAt (2, 2) == window);
    CHECK (countExact (img, well) > 900 * 200);      // the well, round the curves
    CHECK (countHue (img, floorLine) > 800);         // the floor across the sweep
    CHECK (countHue (img, thd) > 1500);              // THD's line
    CHECK (countHue (img, frozen) > 300);            // the frozen curve, dashed
    CHECK (countHue (img, legend) > 50);             // the legend's names
    // No 1.x colour in the plot (1.x's Post cyan is Scope's too, and its
    // harmonic colours are this test's sentinels: the Scope test checks those).
    const auto plotImg = img.getClippedImage (r.v->plotRectForTest().toNearestInt().expanded (40, 0));
    for (auto old : { PnsTheme::kBgDark, PnsTheme::kBgPanel, PnsTheme::kBorderSubtle, PnsTheme::kGridLine })
    {
        CAPTURE (old.toDisplayString (true));
        CHECK (countExact (plotImg, old) == 0);
    }
}

TEST_CASE ("Distortion: the sweep lengths are one segmented group and Freeze a plain button, in Scope's controls look (#110, #125)")
{
    using Look = scope::ControlsLookAndFeel;
    ScopeRig r;
    auto& f = r.frame();
    f.tabForTest (PostTabIds::TabThd).onClick();
    auto& v = f.contentForTest().thdView();
    v.setResultForTest (sweepResult());
    v.clickLengthForTest (1);

    // The three lengths sit side by side, joined: one segmented group.
    auto& seg = v.lengthButtonForTest (1);
    CHECK (v.lengthButtonForTest (0).getRight() == seg.getX());
    CHECK (seg.getRight() == v.lengthButtonForTest (2).getX());
    CHECK (seg.isConnectedOnLeft());
    CHECK (seg.isConnectedOnRight());
    CHECK (Look::kindOf (seg) == Look::Kind::Segment);
    auto& freeze = v.freezeButtonForTest();   // "+ Store curve": an offer, dashed
    CHECK (Look::kindOf (freeze) == Look::Kind::Dashed);
    const auto inView = [&v] (juce::Component& b) { return v.getLocalArea (&b, b.getLocalBounds()); };

    // Drawn by the frame's look: the chosen segment lifted, the others in
    // the control fill.
    auto fillOf = [] (Look::Kind k, bool on) { return Look::coloursFor (k, on, false, false, false, true).fill; };
    auto img = v.createComponentSnapshot (v.getLocalBounds());
    CHECK (img.getPixelAt (seg.getBounds().getCentreX(), seg.getY() + 6) == fillOf (Look::Kind::Segment, true));
    const auto& other = v.lengthButtonForTest (0);
    CHECK (img.getPixelAt (other.getBounds().getCentreX(), other.getY() + 6) == fillOf (Look::Kind::Segment, false));

    // Their sizes and their look are the frame's: segments at the segment
    // height, Store at the controls', both drawn by the frame's look, the
    // lengths' labels fitting inside the look's text inset.
    CHECK (ThdSweepView::kSegmentH == biltroy::theme::size::segmentHeight);
    CHECK (ThdSweepView::kControlH == biltroy::theme::size::controlHeight);
    CHECK (seg.getHeight() == biltroy::theme::size::segmentHeight);
    CHECK (freeze.getHeight() == biltroy::theme::size::controlHeight);
    CHECK (seg.getBounds().getCentreY() == inView (freeze).getCentreY());
    for (int i = 0; i < pns::sweep::kNumLengths; ++i)
    {
        auto& b = v.lengthButtonForTest (i);
        CAPTURE (b.getButtonText());
        CHECK (dynamic_cast<Look*> (&b.getLookAndFeel()) != nullptr);
        juce::GlyphArrangement ga;
        ga.addLineOfText (b.getLookAndFeel().getTextButtonFont (b, b.getHeight()), b.getButtonText(), 0.0f, 0.0f);
        CHECK (ga.getBoundingBox (0, -1, true).getWidth() <= (float) b.getWidth() - 16.0f);
    }
    CHECK (dynamic_cast<const Look*> (&freeze.getLookAndFeel()) != nullptr);

    // A curve stored: its slots' menu beside Store, a plain button in the control fill.
    v.freezeForTest();
    auto& stored = v.slotsForTest().slotsButtonForTest();
    REQUIRE (stored.isVisible());
    CHECK (Look::kindOf (stored) == Look::Kind::Plain);
    CHECK (stored.getHeight() == biltroy::theme::size::controlHeight);
    img = v.createComponentSnapshot (v.getLocalBounds());
    const auto sr = inView (stored);
    CHECK (img.getPixelAt (sr.getCentreX(), sr.getY() + 4) == fillOf (Look::Kind::Plain, false));
    CHECK (inView (stored).getRight() < inView (freeze).getX());
}

TEST_CASE ("Distortion, Harmonics and Attack/Rel: the plot starts at the same height on each tab (#110, #106, #109)")
{
    ScopeRig r;
    r.e->setSize (1280, 800);
    auto& c = r.frame().contentForTest();
    r.frame().tabForTest (PostTabIds::TabThd).onClick();
    const float distTop = c.thdView().plotRectForTest().getY();
    r.frame().tabForTest (PostTabIds::TabHarmonics).onClick();
    const float harmTop = c.harmonicsView().plotRectForTest().getY();
    r.frame().tabForTest (PostTabIds::TabEnvelope).onClick();
    const float envTop = c.envelopeView().plotRectForTest().getY();
    CHECK (distTop == harmTop);
    CHECK (distTop == envTop);
    // Laid out, not all at 0: under the row's top gap, the row and its gap.
    CHECK (distTop >= 44.0f);

    // At Scope's smallest window the Harmonics readouts' panel still fits whole.
    r.e->setSize (biltroy::theme::size::windowMinW, biltroy::theme::size::windowMinH);
    r.frame().tabForTest (PostTabIds::TabHarmonics).onClick();
    CHECK (c.harmonicsView().getHeight() < 400);   // it did shrink
    CHECK (c.harmonicsView().panelForTest().getHeight() == HarmonicsView::kPanelH);
    CHECK (c.harmonicsView().panelForTest().getBottom() <= c.harmonicsView().getHeight());
}

TEST_CASE ("Distortion: in 1.x its controls keep the window's look, none of their own (#110, #125)")
{
    DistRig r;
    r.v->setPlotStyle (scope::theme::plotStyle());
    for (int i = 0; i < pns::sweep::kNumLengths; ++i)
        CHECK (&r.v->lengthButtonForTest (i).getLookAndFeel() == &juce::LookAndFeel::getDefaultLookAndFeel());
    CHECK (&r.v->freezeButtonForTest().getLookAndFeel() == &juce::LookAndFeel::getDefaultLookAndFeel());
}

TEST_CASE ("Distortion: the legend names the plugin's THD, the measurement floor and the frozen curve (#110)")
{
    DistRig r;
    auto names = [&r]
    {
        juce::StringArray out;
        for (const auto& it : r.v->legendForTest()) out.add (it.name);
        return out;
    };
    CHECK (names() == juce::StringArray { "Measurement floor", "Through your plugin" });
    r.v->freezeForTest();
    CHECK (names() == juce::StringArray { "Measurement floor", "Through your plugin", "Curve 1" });
    CHECK (r.v->legendForTest().back().dashed);
    CHECK (r.v->plotTitleForTest() == "Distortion by frequency");
}

TEST_CASE ("Distortion: the level axis is in dB below the tone, 80 dB tall, topped a decade over the worst reading (#110)")
{
    DistRig r;
    struct Case { float worstPct, lo, hi; };
    for (auto c : { Case { 2.0f, -100.0f, -20.0f },     // 2 % (-34 dB): the top at 10 %
                    Case { 30.0f, -80.0f, 0.0f },       // never above 100 %
                    Case { 0.0f, -120.0f, -40.0f } })   // a clean device: never under 1 %
    {
        CAPTURE (c.worstPct);
        r.v->setResultForTest (sweepResult (c.worstPct));
        const auto a = r.v->levelAxisForTest();
        CHECK (a.scale == pns::plot::Scale::Linear);
        CHECK (a.lo == doctest::Approx (c.lo));
        CHECK (a.hi == doctest::Approx (c.hi));
    }
}

TEST_CASE ("Distortion: the cursor reads THD in % and dB below the tone, then H2 and H3 (#110)")
{
    DistRig r;
    const auto rows = r.v->readoutForTest (0);   // 20 Hz: 2 % and over
    REQUIRE (rows.size() == 4);
    CHECK (rows[0] == "20 Hz");
    const auto thd = r.v->resultForTest().thdPct[0];
    CHECK (rows[1] == "THD " + PnsTheme::fmtPct (thd) + " ("
                      + juce::String (juce::roundToInt (20.0f * std::log10 (thd / 100.0f))) + " dB)");
    CHECK (rows[2].startsWith ("H2 "));
    CHECK (rows[3].startsWith ("H3 "));

    // Locked over the plot, the readout box draws in the style's colours.
    auto style = scope::theme::plotStyle();
    const juce::Colour box (0xFF0000FFu);
    style.cursorBox = box;
    r.v->setPlotStyle (style);
    CHECK (countExact (r.snap(), box) == 0);
    r.v->setCursorForTest ((int) r.v->plotRectForTest().getCentreX());
    CHECK (countExact (r.snap(), box) > 60 * 40);
}

TEST_CASE ("Distortion: nothing measured says what Measure does, in the well (#110)")
{
    DistRig r;
    r.v->setResultForTest ({});
    CHECK (r.v->statusForTest().contains ("Pre plays a sweep from 20 Hz up"));
    CHECK (r.v->legendForTest().empty());
    auto style = scope::theme::plotStyle();
    const juce::Colour text (0xFFFF0000u);
    style.legendText = text;
    r.v->setPlotStyle (style);
    CHECK (countHue (r.snap(), text) > 200);
}

TEST_CASE ("Distortion in Scope: the tab asks where it distorts, and draws in the Biltroy theme (#110)")
{
    ScopeRig r;
    auto& f = r.frame();
    f.tabForTest (PostTabIds::TabThd).onClick();
    CHECK (f.headlineText().question.startsWith ("TEST"));
    CHECK (f.headlineText().question.endsWith ("Where does it distort?"));

    auto& v = f.contentForTest().thdView();
    REQUIRE (v.isVisible());
    v.setResultForTest (sweepResult());
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    CHECK (img.getPixelAt (1, 1).getARGB() == tk::colour::surface::window);
    const auto well = v.plotRectForTest();
    CHECK (img.getPixelAt ((int) well.getX() + 20, (int) well.getBottom() - 4).getARGB() != tk::colour::surface::window);
    CHECK (countExact (img, juce::Colour (tk::colour::surface::plotWell)) > 100000);
    // 1.x's own: its window and cards, its H2 and H3 curves (Post's cyan is shared).
    for (auto old : { PnsTheme::kBgDark, PnsTheme::kBgPanel, PnsTheme::kColorHarmLow, PnsTheme::kColorHarmHigh,
                      PnsTheme::kBorderSubtle, PnsTheme::kGridLine })
    {
        CAPTURE (old.toDisplayString (true));
        CHECK (countExact (img, old) == 0);
    }
}

namespace
{
// The x of frequency f on the view's log axis.
int xOfHz (const ThdSweepView& v, double f)
{
    const auto well = v.plotRectForTest();
    const double lo = 20.0, hi = v.axisTopHzForTest();
    return (int) std::lround (well.getX() + well.getWidth() * std::log (f / lo) / std::log (hi / lo));
}

// Pixels in column x, between the legend's row and the bottom edge, that
// aren't the well's colour.
int marksInColumn (const ThdSweepView& v, const juce::Image& img, int x, juce::Colour well)
{
    const auto r = v.plotRectForTest();
    int n = 0;
    for (int y = (int) r.getY() + 30; y < (int) r.getBottom() - 3; ++y)
    {
        // A colour blended over its own well rounds by a step: count marks only.
        const auto c = img.getPixelAt (x, y);
        n += std::abs (c.getRed() - well.getRed()) + std::abs (c.getGreen() - well.getGreen())
                 + std::abs (c.getBlue() - well.getBlue()) > 6 ? 1 : 0;
    }
    return n;
}

// A style where only THD (and its fill) or only the floor shows on the well.
pns::plot::PlotStyle onlyOne (bool thd, juce::Colour well, juce::Colour mark)
{
    auto s = scope::theme::plotStyle();
    s.well = s.wellBorder = s.grid = s.zeroLine = well;
    s.pre  = thd ? well : mark;
    s.post = thd ? mark : well;
    s.reference = well;
    s.glow = false;
    return s;
}
} // namespace

TEST_CASE ("Distortion: THD under the floor breaks the line and leaves no fill, to the axis's end too (#110)")
{
    DistRig r;
    auto d = sweepResult();
    for (int i = 0; i < d.size(); ++i)
    {
        const double f = d.freqHz[(size_t) i];
        if ((f > 200.0 && f < 800.0) || f > 2000.0) d.thdFl[(size_t) i] = 1;   // clean there
    }
    r.v->setResultForTest (d);
    const juce::Colour well (0xFF000060u), thd (0xFF00FFFFu);
    r.v->setPlotStyle (onlyOne (true, well, thd));
    const auto img = r.snap();
    CHECK (marksInColumn (*r.v, img, xOfHz (*r.v, 100.0), well) > 0);    // read: line and fill
    CHECK (marksInColumn (*r.v, img, xOfHz (*r.v, 400.0), well) == 0);   // the gap
    CHECK (marksInColumn (*r.v, img, xOfHz (*r.v, 1200.0), well) > 0);
    CHECK (marksInColumn (*r.v, img, xOfHz (*r.v, 6000.0), well) == 0);  // past the last reading
    CHECK (marksInColumn (*r.v, img, xOfHz (*r.v, 11000.0), well) == 0);
}

TEST_CASE ("Distortion: a floor with no finite level there breaks its line (#110)")
{
    DistRig r;
    auto d = sweepResult();
    for (int i = 0; i < d.size(); ++i)
        if (d.freqHz[(size_t) i] > 200.0 && d.freqHz[(size_t) i] < 800.0)
            d.thdFloorPct[(size_t) i] = std::numeric_limits<float>::quiet_NaN();
    r.v->setResultForTest (d);
    const juce::Colour well (0xFF000060u), floorLine (0xFFFF00FFu);
    r.v->setPlotStyle (onlyOne (false, well, floorLine));
    const auto img = r.snap();
    CHECK (marksInColumn (*r.v, img, xOfHz (*r.v, 100.0), well) > 0);
    CHECK (marksInColumn (*r.v, img, xOfHz (*r.v, 400.0), well) == 0);
}

TEST_CASE ("Distortion: the status line sits under the legend, the cursor's THD reads in dB when % rounds to nothing (#110)")
{
    DistRig r;
    const auto well = r.v->plotRectForTest();
    CHECK (r.v->statusRectForTest().getY() >= well.getY() + 20.0f);   // a result: the legend's row is taken
    r.v->setResultForTest ({});
    CHECK (r.v->statusRectForTest().getY() < well.getY() + 10.0f);

    auto d = sweepResult();
    d.thdPct[0] = 0.0003f;   // -110 dB
    d.harmonicPct[0][0] = 0.0002f;
    d.harmonicPct[1][0] = 0.02f;
    r.v->setResultForTest (d);
    const auto rows = r.v->readoutForTest (0);
    CHECK (rows[1] == "THD -110 dB");
    CHECK (rows[2] == "H2 -114 dB");
    CHECK (rows[3] == "H3 0.020% (-74 dB)");
}

TEST_CASE ("Distortion: the floor's legend key is as strong as its line (#110)")
{
    DistRig r;
    auto style = scope::theme::plotStyle();
    style.preAlpha = 0.5f;
    r.v->setPlotStyle (style);
    CHECK (r.v->legendForTest().front().colour == style.pre.withMultipliedAlpha (0.5f));
}

TEST_CASE ("Distortion: a sweep cleaner than 0.0005 % gives its worst in dB, not 0.000 % (#110)")
{
    DistRig r;
    auto d = sweepResult();
    for (auto& v : d.thdPct) v = 0.0003f;   // -110 dB everywhere
    for (auto& v : d.thdFloorPct) v = 0.0f;
    r.v->setResultForTest (d);
    const auto s = r.v->summary();
    CHECK (s.heroValue == "-110");
    CHECK (s.heroUnit == "dB");
    d.thdPct.assign (d.thdPct.size(), 0.0005f);   // the boundary: 0.001 % still reads
    r.v->setResultForTest (d);
    CHECK (r.v->summary().heroUnit == "%");
    CHECK (r.v->summary().heroValue == "0.001");
    d.thdPct.assign (d.thdPct.size(), 0.0f);      // a bit-exact path
    r.v->setResultForTest (d);
    CHECK (r.v->summary().heroValue == "<-180");
}

TEST_CASE ("Distortion in Scope: the grid and a right-edge cursor sit inside the well, the cursor on its last column (#133)")
{
    namespace we = welledge;
    DistRig r;
    auto style = scope::theme::plotStyle();
    // Sentinels; Post (the cursor's dot, drawn whole over the edge) apart from the line's.
    const juce::Colour grid (0xFFFF00FFu), line (0xFF00FFFFu);
    style.grid = grid; style.cursorLine = line; style.post = juce::Colour (0xFF0000FFu);
    style.pre = style.second = juce::Colour (0xFF808080u);   // Scope's Pre reads as cyan, its second as magenta
    r.v->setPlotStyle (style);
    const auto plain = r.snap();
    const auto b = we::fromRect (r.v->plotRectForTest());   // the curves' area hides part of the fill
    REQUIRE (b.valid());
    const int rad = (int) std::ceil (style.wellRadius), h = b.y1 - b.y0 + 1 - 2 * rad;
    INFO ("well " << b.x0 << "," << b.y0 << " to " << b.x1 << "," << b.y1);
    CHECK (we::outside (plain, b, style.wellRadius, we::hue (grid)) == 0);
    r.v->setCursorForTest (5000);   // past the right edge: held on it
    const auto img = r.snap();
    CHECK (we::rowsIn (img, b.x1, b, rad, we::hue (line)) > h / 2);
    CHECK (we::outside (img, b, style.wellRadius, we::hue (line)) == 0);
}
