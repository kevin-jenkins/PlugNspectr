// The Distortion tab on the shared plot component (kevin-jenkins/biltroy-bench-
// backlog#110): THD by frequency over the measurement's own floor, every
// colour from the PlotStyle it is given, the level in dB below the tone, and
// in Scope the tab's question and the Biltroy theme.

#include "doctest.h"
#include "Views/Plot.h"
#include "Views/ThdSweepView.h"
#include "Theme/ScopePlotStyle.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "PlugNspectrTheme.h"
#include "BiltroyThemeTokens.h"

#include <cmath>
#include <cstring>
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
    style.toolbar.reset();   // the controls aren't the plot's: counted on their own below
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

TEST_CASE ("Distortion: the sweep lengths are one segmented group and Freeze a plain button, in the toolbar style (#110)")
{
    DistRig r;
    auto style = scope::theme::plotStyle();
    REQUIRE (style.toolbar.has_value());
    const juce::Colour fill (0xFF0000FFu), chosen (0xFFFF00FFu), border (0xFFFFFF00u);
    style.toolbar->fill = fill; style.toolbar->selected = chosen; style.toolbar->border = border;
    r.v->setPlotStyle (style);
    r.v->clickLengthForTest (1);

    const auto img = r.snap();
    // The three lengths sit side by side, joined, the chosen one lifted.
    auto& seg = r.v->lengthButtonForTest (1);
    CHECK (r.v->lengthButtonForTest (0).getRight() == seg.getX());
    CHECK (seg.getRight() == r.v->lengthButtonForTest (2).getX());
    CHECK (seg.isConnectedOnLeft());
    CHECK (seg.isConnectedOnRight());
    CHECK (img.getPixelAt (seg.getBounds().getCentreX(), seg.getY() + 6) == chosen);
    const auto& other = r.v->lengthButtonForTest (0);
    CHECK (img.getPixelAt (other.getBounds().getCentreX(), other.getY() + 6) == fill);
    const auto& freeze = r.v->freezeButtonForTest();
    CHECK (img.getPixelAt (freeze.getBounds().getCentreX(), freeze.getY() + 4) == fill);
    CHECK (countExact (img, border) > 300);   // the group's and Freeze's edges

    // A style without a toolbar look leaves them to the window's (1.x's) look.
    r.v->setPlotStyle (pns::plot::PlotStyle::classic());
    CHECK (countExact (r.snap(), chosen) == 0);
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
    CHECK (names() == juce::StringArray { "Measurement floor", "Through your plugin", "Frozen" });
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
