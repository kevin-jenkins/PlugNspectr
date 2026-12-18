// The Harmonics tab on the shared plot component (kevin-jenkins/biltroy-bench-
// backlog#106): a bar per harmonic in dB below the tone, the tone alone beside
// what came through the plugin, every colour from the PlotStyle it is given,
// the THD+N band as segments in the title row, and in Scope the tab's question
// and the Biltroy theme.

#include "doctest.h"
#include "Views/Plot.h"
#include "Views/HarmonicsView.h"
#include "Theme/ScopePlotStyle.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Frame/ScopeControls.h"
#include "PlugNspectrTheme.h"
#include "BiltroyThemeTokens.h"

#include <cmath>
#include <cstring>
#include <memory>

namespace
{
namespace tk = biltroy::theme;

double belowTone (double tone, double db) { return tone * std::pow (10.0, db / 20.0); }

// A 1 kHz tone at -6 dBFS: the tone alone clean over a -150 dBFS floor; through
// the plugin the 2nd at -38 dB and the 3rd at -60 dB below it, the 4th under its
// -130 dBFS floor, the 8th past Nyquist.
PlugNspectrPostProcessor::HarmResult harmResult (double preFloorDb = -150.0, double postFloorDb = -130.0)
{
    PlugNspectrPostProcessor::HarmResult r;
    r.frames = r.preFrames = 16;
    r.toneHz = 1000.0;
    for (auto* h : { &r.pre, &r.post })
    {
        h->amp[0] = 0.5;
        for (auto& b : h->inBand) b = true;
        h->inBand[7] = false;
    }
    r.pre.floorDb  = preFloorDb;
    r.post.floorDb = postFloorDb;
    r.post.amp[1] = belowTone (0.5, -38.0);
    r.post.amp[2] = belowTone (0.5, -60.0);
    r.post.thdPct = 100.0 * std::hypot (r.post.amp[1], r.post.amp[2]) / 0.5;
    return r;
}

struct HarmRig
{
    PlugNspectrPostProcessor p;
    std::unique_ptr<HarmonicsView> v;
    explicit HarmRig (bool measured = true)
    {
        p.setRateAndBufferSizeDetails (48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        v = std::make_unique<HarmonicsView> (p);
        v->setSize (1000, 500);
        if (measured)
        {
            v->setToneActive (true);
            v->setResultForTest (harmResult());
        }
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

TEST_CASE ("Harmonics: the window, well, both sides' bars, the floor, the legend and the readout panel come from the plot style (#106)")
{
    // Each field gets a colour nothing else on the tab uses. A view that went
    // back to a 1.x constant for any of them would leave its count at zero.
    HarmRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour window (0xFF006000u), well (0xFF000060u), pre (0xFFFF00FFu), post (0xFF00FFFFu),
                       legend (0xFFFF0000u), floorLine (0xFFFFFF00u), panel (0xFF600000u);
    style.background = window; style.well = well; style.wellBorder = well;
    style.pre = pre; style.post = post; style.legendText = legend; style.markLine = floorLine;
    style.panel = panel; style.panelBorder = panel;
    r.v->setPlotStyle (style);

    const auto img = r.snap();
    CHECK (img.getPixelAt (2, img.getHeight() - 2) == window);
    CHECK (countExact (img, well) > 400 * 200);     // the well, round the bars
    CHECK (countExact (img, pre)  > 10 * 300);      // the tone alone: its own 0 dB bar
    CHECK (countExact (img, post) > 25 * 300);      // through the plugin: the tone and the 2nd
    CHECK (countHue (img, floorLine) > 300);        // the plugin's floor, dashed across
    CHECK (countHue (img, legend) > 50);            // the legend's names, the labels, the badge
    CHECK (countExact (img, panel) > 100 * 200);    // the readouts' panel
    // No 1.x colour under the title row (1.x's Post cyan is Scope's too).
    const auto body = img.getClippedImage (img.getBounds().withTrimmedTop (r.v->panelForTest().getY()));
    // (1.x's harmonic colours are this test's sentinels: the Scope test checks those.)
    for (auto old : { PnsTheme::kBgDark, PnsTheme::kBgPanel, PnsTheme::kBorderSubtle, PnsTheme::kGridLine,
                      PnsTheme::kColorPreAvg })
    {
        CAPTURE (old.toDisplayString (true));
        CHECK (countExact (body, old) == 0);
    }
}

TEST_CASE ("Harmonics: the THD+N band is one segmented group right of the title, in Scope's controls look (#106, #125)")
{
    HarmRig r;
    r.v->selectBandForTest (1);
    auto& seg = r.v->bandButtonForTest (1);
    CHECK (seg.isConnectedOnLeft());
    CHECK (seg.isConnectedOnRight());
    // The stored curves' buttons at the row's right end, the band left of them.
    const auto& slots = r.v->slotsForTest();
    CHECK (slots.getRight() <= r.v->getWidth());
    CHECK (slots.getRight() >= r.v->getWidth() - 10);
    CHECK (r.v->bandButtonForTest (2).getRight() <= slots.getX());
    CHECK ((float) seg.getBottom() <= r.v->plotRectForTest().getY());

    // In Scope the frame's look draws them: the chosen one lifted.
    using Look = scope::ControlsLookAndFeel;
    ScopeRig s;
    auto& f = s.frame();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    auto& v = f.contentForTest().harmonicsView();
    v.setToneActive (true);
    v.setResultForTest (harmResult());
    v.selectBandForTest (1);
    REQUIRE (v.bandButtonForTest (1).isVisible());
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    auto fillOf = [] (bool on) { return Look::coloursFor (Look::Kind::Segment, on, false, false, false, true).fill; };
    auto& chosen = v.bandButtonForTest (1);
    CHECK (Look::kindOf (chosen) == Look::Kind::Segment);
    CHECK (img.getPixelAt (chosen.getBounds().getCentreX(), chosen.getY() + 6) == fillOf (true));
    const auto& other = v.bandButtonForTest (0);
    CHECK (img.getPixelAt (other.getBounds().getCentreX(), other.getY() + 6) == fillOf (false));
    // At the segment height, in the frame's look, each label inside the
    // look's text inset.
    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
    {
        auto& btn = v.bandButtonForTest (b);
        CAPTURE (btn.getButtonText());
        CHECK (btn.getHeight() == biltroy::theme::size::segmentHeight);
        CHECK (dynamic_cast<Look*> (&btn.getLookAndFeel()) != nullptr);
        juce::GlyphArrangement ga;
        ga.addLineOfText (btn.getLookAndFeel().getTextButtonFont (btn, btn.getHeight()), btn.getButtonText(), 0.0f, 0.0f);
        CHECK (ga.getBoundingBox (0, -1, true).getWidth() <= (float) btn.getWidth() - 16.0f);
    }
}

TEST_CASE ("Harmonics: in 1.x the band's segments keep the window's look, none of their own (#106, #125)")
{
    HarmRig r;
    r.v->setPlotStyle (scope::theme::plotStyle());
    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
        CHECK (&r.v->bandButtonForTest (b).getLookAndFeel() == &juce::LookAndFeel::getDefaultLookAndFeel());
}

TEST_CASE ("Harmonics: a bar per harmonic from the tone to the 8th, the tone alone beside the plugin's (#106)")
{
    HarmRig r;
    juce::StringArray names;
    for (const auto& it : r.v->legendForTest()) names.add (it.name);
    CHECK (names == juce::StringArray { "Test tone alone", "Through your plugin" });

    // Over the plugin's bars: its level below the tone; under the floor, past Nyquist.
    CHECK (r.v->barLabelForTest (0).isEmpty());
    CHECK (r.v->barLabelForTest (1) == "-38");
    CHECK (r.v->barLabelForTest (2) == "-60");
    CHECK (r.v->barLabelForTest (3) == "<fl");
    CHECK (r.v->barLabelForTest (7) == "n/a");

    // The plugin's 2nd reaches 38 dB below the top; the tone alone has none there.
    auto style = scope::theme::plotStyle();
    const juce::Colour pre (0xFFFF00FFu), post (0xFF00FFFFu);
    style.pre = pre; style.post = post;
    r.v->setPlotStyle (style);
    const auto img  = r.snap();
    const auto well = r.v->plotRectForTest();
    const auto axis = r.v->levelAxisForTest();
    const float colW = well.getWidth() / 8.0f;
    auto rowOf = [&] (double db) { return (int) (well.getY() + (axis.hi - db) / (axis.hi - axis.lo) * well.getHeight()); };
    auto colHas = [&] (int h, juce::Colour c, int y)
    {
        for (int x = (int) (well.getX() + colW * (float) h); x < (int) (well.getX() + colW * (float) (h + 1)); ++x)
            if (img.getPixelAt (x, y) == c) return true;
        return false;
    };
    CHECK (colHas (0, pre,  rowOf (-3.0)));
    CHECK (colHas (0, post, rowOf (-3.0)));
    CHECK (colHas (1, post, rowOf (-41.0)));
    CHECK_FALSE (colHas (1, post, rowOf (-35.0)));
    CHECK_FALSE (colHas (1, pre, rowOf (-41.0)));
    CHECK (colHas (2, post, rowOf (-63.0)));
    CHECK_FALSE (colHas (3, post, rowOf (-100.0)));   // under the floor: no bar
}

TEST_CASE ("Harmonics: the level axis is dB below the tone, from 0 down past the lower floor (#106)")
{
    HarmRig r;
    struct Case { double preFloor, postFloor, lo; };
    for (auto c : { Case { -150.0, -130.0, -160.0 },   // the tone alone's floor, 144 dB down
                    Case { -60.0, -60.0, -100.0 },     // never shallower than -100 (else -80)
                    Case { -260.0, -260.0, -200.0 } }) // never deeper than -200
    {
        CAPTURE (c.preFloor);
        r.v->setResultForTest (harmResult (c.preFloor, c.postFloor));
        const auto a = r.v->levelAxisForTest();
        CHECK (a.scale == pns::plot::Scale::Linear);
        CHECK (a.hi == doctest::Approx (0.0));
        CHECK (a.lo == doctest::Approx (c.lo));
    }
    // Nothing read yet: the default range.
    r.v->setResultForTest ({});
    CHECK (r.v->levelAxisForTest().lo == doctest::Approx (-120.0));
}

TEST_CASE ("Harmonics: hovering a column reads it, both sides, in the style's readout box (#106)")
{
    HarmRig r;
    const auto rows = r.v->readoutForTest (1);
    REQUIRE (rows.size() == 3);
    CHECK (rows[0] == "2nd harmonic  2.00 kHz");
    CHECK (rows[1] == "Through your plugin  -38 dB  (-44 dBFS)");
    CHECK (rows[2] == "Test tone alone  <fl");
    CHECK (r.v->readoutForTest (7)[1] == "Through your plugin  n/a");

    auto style = scope::theme::plotStyle();
    const juce::Colour box (0xFF0000FFu);
    style.cursorBox = box;
    r.v->setPlotStyle (style);
    CHECK (countExact (r.snap(), box) == 0);
    r.v->hoverForTest (1);
    CHECK (countExact (r.snap(), box) > 100 * 40);
}

TEST_CASE ("Harmonics: the readouts keep their values, drawn in the style's fonts (#106)")
{
    // The panel's widest value fits beside the at-floor mark in Scope's font too.
    for (const char* text : { "-300.0 dB", "-151.0 dB", "-24.9 dB" })
    {
        CAPTURE (text);
        juce::GlyphArrangement ga;
        ga.addLineOfText (HarmonicsView::readoutValueFont (scope::theme::plotStyle()), text, 0.0f, 0.0f);
        CHECK (ga.getBoundingBox (0, -1, true).getWidth() <= (float) HarmonicsView::kMarkedValueW);
    }
    HarmRig r;
    CHECK (r.v->panelForTest().getRight() <= r.v->getWidth());
    CHECK ((float) r.v->panelForTest().getX() >= r.v->plotRectForTest().getRight());
    CHECK (r.v->panelForTest().getBottom() <= r.v->getHeight());
    // Scope's smallest window leaves the tab 298 px: the whole panel still fits.
    r.v->setSize (912, 298);
    CHECK (r.v->panelForTest().getHeight() == HarmonicsView::kPanelH);
    CHECK (r.v->panelForTest().getBottom() <= r.v->getHeight());
}

TEST_CASE ("Harmonics: the floor reads below the tone and in dBFS, as the panel does (#106)")
{
    HarmRig r;
    CHECK (r.v->floorLabelForTest() == "floor -124 dB  (-130 dBFS)");
}

TEST_CASE ("Harmonics: a tone the plugin mutes or buries draws no plugin bars and says why (#106)")
{
    HarmRig r;
    CHECK (r.v->wellMessageForTest().isEmpty());
    auto res = harmResult();
    res.post.amp[0] = belowTone (1.0, -125.0);   // 5 dB over its -130 dBFS floor
    r.v->setResultForTest (res);
    CHECK (r.v->wellMessageForTest().contains ("isn't coming through your plugin"));
    CHECK (r.v->summary().text.startsWith ("Can't measure"));   // not "Clean"
    CHECK (r.v->thdPostTextForTest() == "---");
    // THD+N too, though the engine read one: there is no tone to take it against.
    for (auto& t : res.thdnPostBand) { t.valid = true; t.db = 28.4; }
    for (auto& t : res.thdnPreBand)  { t.valid = true; t.db = -120.0; }
    for (auto& m : res.thdnAtFloorBand) m = true;   // as the engine would mark Post near Pre's
    r.v->setResultForTest (res);
    CHECK (r.v->thdnLabel().post == "---");
    CHECK (r.v->thdnLabel().mark.isEmpty());
    CHECK (r.v->thdnLabel().pre == "-120.0 dB");   // the tone alone is still clear

    // Pre's tone buried instead: its THD+N and the mark against it go.
    auto preBuried = harmResult();
    preBuried.pre.amp[0] = belowTone (1.0, -145.0);   // 5 dB over its -150 dBFS floor
    for (auto& t : preBuried.thdnPreBand)  { t.valid = true; t.db = -3.0; }
    for (auto& t : preBuried.thdnPostBand) { t.valid = true; t.db = -5.0; }
    for (auto& m : preBuried.thdnAtFloorBand) m = true;
    r.v->setResultForTest (preBuried);
    CHECK (r.v->thdnLabel().pre == "---");
    CHECK (r.v->thdnLabel().post == "-5.0 dB");
    CHECK (r.v->thdnLabel().mark.isEmpty());
    r.v->setResultForTest (res);                      // back to Post's tone buried
    CHECK (r.v->barLabelForTest (1).isEmpty());
    CHECK (r.v->floorLabelForTest().isEmpty());
    CHECK (r.v->readoutForTest (1)[1] == "Through your plugin  -44 dBFS");   // the level alone
    auto style = scope::theme::plotStyle();
    const juce::Colour post (0xFF00FFFFu);
    style.post = post;
    r.v->setPlotStyle (style);
    const auto bars = r.v->plotRectForTest().toNearestInt().withTrimmedTop (30);   // under the legend
    CHECK (countExact (r.snap().getClippedImage (bars), post) == 0);
}

TEST_CASE ("Harmonics: a harmonic over the tone reads signed (#106)")
{
    HarmRig r;
    auto res = harmResult();
    res.post.amp[1] = belowTone (0.5, 12.0);
    r.v->setResultForTest (res);
    CHECK (r.v->barLabelForTest (1) == "+12");
    CHECK (r.v->readoutForTest (1)[1].startsWith ("Through your plugin  +12 dB"));
}

TEST_CASE ("Harmonics: the band's segments show labels, not the key a project saves (#106)")
{
    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
        CHECK (HarmonicsView::bandLabel (b).isNotEmpty());
    CHECK (HarmonicsView::bandLabel (2) != pns::analysis::kThdnBands[2].key);
}

TEST_CASE ("Harmonics: nothing measured says what to do, in the well (#106)")
{
    HarmRig r (false);
    CHECK (r.v->legendForTest().size() == 2);
    auto style = scope::theme::plotStyle();
    const juce::Colour text (0xFFFF0000u);
    style.legendText = text;
    r.v->setPlotStyle (style);
    const auto img = r.snap();
    const auto well = r.v->plotRectForTest().toNearestInt();
    CHECK (countHue (img.getClippedImage (well), text) > 200);
    for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
        CHECK_FALSE (r.v->bandButtonForTest (b).isVisible());
}

TEST_CASE ("Harmonics in Scope: the tab asks what harmonics it adds, and draws in the Biltroy theme (#106)")
{
    ScopeRig r;
    auto& f = r.frame();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    CHECK (f.headlineText().question.startsWith ("TEST"));
    CHECK (f.headlineText().question.endsWith ("What harmonics does it add?"));

    auto& v = f.contentForTest().harmonicsView();
    REQUIRE (v.isVisible());
    v.setToneActive (true);
    v.setResultForTest (harmResult());
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    CHECK (img.getPixelAt (1, img.getHeight() - 2).getARGB() == tk::colour::surface::window);
    CHECK (countExact (img, juce::Colour (tk::colour::surface::plotWell)) > 50000);
    // 1.x's own: its window and cards, its Pre average and harmonic colours.
    for (auto old : { PnsTheme::kBgDark, PnsTheme::kBgPanel, PnsTheme::kColorPreAvg, PnsTheme::kColorHarmLow,
                      PnsTheme::kColorHarmHigh, PnsTheme::kBorderSubtle, PnsTheme::kGridLine })
    {
        CAPTURE (old.toDisplayString (true));
        CHECK (countExact (img, old) == 0);
    }
    // The band's segments in Scope's controls look: the chosen one is the segment colour.
    auto& seg = v.bandButtonForTest (v.shownBandForTest());
    CHECK (img.getPixelAt (seg.getBounds().getCentreX(), seg.getY() + 6).getARGB() == tk::colour::selection::segment);
}

TEST_CASE ("Harmonics: a clean plugin's hero reads in dB below the tone, not 0.000 % (#106)")
{
    HarmRig r;
    auto res = harmResult();
    res.post.amp[1] = belowTone (0.5, -110.0);
    res.post.amp[2] = 0.0;
    res.post.thdPct = 100.0 * res.post.amp[1] / 0.5;   // 0.0003 %
    r.v->setResultForTest (res);
    auto s = r.v->summary();
    CHECK (s.text.startsWith ("Clean"));
    CHECK (s.heroValue == "-110");
    CHECK (s.heroUnit == "dB");
    res.post.thdPct = 0.0;                               // bit-exact
    r.v->setResultForTest (res);
    CHECK (r.v->summary().heroValue == "<-180");
    r.v->setResultForTest (harmResult());                // 1.26 %
    s = r.v->summary();
    CHECK (s.heroUnit == "%");
    CHECK (s.heroValue == PnsTheme::fmtPct ((float) harmResult().post.thdPct).dropLastCharacters (1));
}

TEST_CASE ("Harmonics (#55): a stored reading is a dashed line over the plugin's bars, H2 to H8, broken where one wasn't read")
{
    HarmRig r;
    auto style = scope::theme::plotStyle();
    style.reference = juce::Colour (0xFF00FF7Fu);   // nothing else on the tab
    r.v->setPlotStyle (style);
    r.v->storeForTest();
    REQUIRE (r.v->hasStored());
    const auto c = r.p.references().slot (pns::refs::Tab::Harmonics, 0);
    REQUIRE (c.has_value());
    CHECK ((*c->get ("db"))[1] == doctest::Approx (-38.0f).epsilon (0.001));
    CHECK ((*c->get ("valid"))[3] == 0.0f);   // the 4th under its floor: not read
    // The 2nd and 3rd joined; the rest not read, so nothing past them.
    const auto path = r.v->storedPathForTest (0);
    int points = 0;
    for (juce::Path::Iterator it (path); it.next();) ++points;
    CHECK (points == 2);

    auto names = [&r]
    {
        juce::StringArray s;
        for (const auto& i : r.v->legendForTest()) if (i.dashed) s.add (i.name);
        return s;
    };
    CHECK (names() == juce::StringArray { "Curve 1" });
    CHECK (countExact (r.snap(), style.reference) > 20);
}

TEST_CASE ("Harmonics (#55): no tone yet, nothing to store")
{
    HarmRig none (false);
    none.v->update();
    CHECK_FALSE (none.v->slotsForTest().storeButtonForTest().isEnabled());
    none.v->storeForTest();
    CHECK_FALSE (none.v->hasStored());
}

TEST_CASE ("Harmonics (#55): a stored reading keeps the tone it was measured at, not the one set since")
{
    HarmRig r;
    r.v->setToneFreq (440.0);   // changed after the 1 kHz reading
    r.v->storeForTest();
    const auto c = r.p.references().slot (pns::refs::Tab::Harmonics, 0);
    REQUIRE (c.has_value());
    CHECK ((double) c->settings["toneHz"] == doctest::Approx (1000.0));
}

TEST_CASE ("Harmonics: the title keeps its full width beside the signal segments, at 1000 px and at the smallest window (#65)")
{
    // In Scope: its title font, and its controls' font for the segments.
    ScopeRig s;
    auto& f = s.frame();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    auto& v = f.contentForTest().harmonicsView();
    v.setToneActive (true);
    v.setResultForTest (harmResult());
    REQUIRE (v.bandButtonForTest (0).isVisible());
    juce::GlyphArrangement ga;
    ga.addLineOfText (scope::theme::plotStyle().titleFont, juce::String (HarmonicsView::kPlotTitle).toUpperCase(), 0.0f, 0.0f);
    const float titleW = ga.getBoundingBox (0, -1, true).getWidth();
    // 1000 px, and the tab Scope's smallest window leaves (912 x 298).
    for (auto [w, h] : { std::pair { 1000, 500 }, std::pair { 912, 298 } })
    {
        CAPTURE (w);
        v.setSize (w, h);
        const auto area = v.titleAreaForTest();
        CHECK (area.getWidth() >= titleW + 4.0f);   // the plot draws it 2 px in
        CHECK (area.getX() >= (float) v.shapeSegments().getRight());
        CHECK (area.getRight() <= (float) v.bandButtonForTest (0).getX());
        // Each signal segment still fits its label inside the look's inset.
        for (int i = 0; i < ToneShapeSegments::kNumShapes; ++i)
        {
            auto& b = v.shapeSegments().buttonForTest (i);
            CAPTURE (b.getButtonText());
            juce::GlyphArrangement lg;
            lg.addLineOfText (b.getLookAndFeel().getTextButtonFont (b, b.getHeight()), b.getButtonText(), 0.0f, 0.0f);
            CHECK (lg.getBoundingBox (0, -1, true).getWidth() <= (float) b.getWidth() - 16.0f);
        }
    }
}

namespace
{
// harmResult with the plugin folding two harmonics back: H7 to 13 kHz at
// -70 dB and H5 to 23 kHz at -64 dB under the tone (a 5 kHz clip's).
PlugNspectrPostProcessor::HarmResult aliasResult()
{
    auto r = harmResult();
    r.pre.aliasRead = r.post.aliasRead = true;
    r.post.alias[0] = { 23000.0, belowTone (0.5, -64.0), 5 };
    r.post.alias[1] = { 13000.0, belowTone (0.5, -70.0), 7 };
    r.post.numAlias = 2;
    r.post.aliasAmp = std::hypot (r.post.alias[0].amp, r.post.alias[1].amp);
    return r;
}
} // namespace

TEST_CASE ("Harmonics (#66): the aliasing column, its label, its hover and the headline")
{
    HarmRig r;
    // Read, and none over a quiet floor: "none" over the column, nothing in the headline.
    auto none = harmResult (-150.0, -170.0);
    none.pre.aliasRead = none.post.aliasRead = true;
    r.v->setResultForTest (none);
    CHECK (r.v->barLabelForTest (HarmonicsView::kAliasCol) == "none");
    CHECK_FALSE (r.v->summary().text.contains ("aliasing"));

    r.v->setResultForTest (aliasResult());
    const double total = 20.0 * std::log10 (aliasResult().post.aliasAmp / 0.5);
    CHECK (r.v->barLabelForTest (HarmonicsView::kAliasCol) == juce::String (juce::roundToInt (total)));
    CHECK (r.v->summary().text.endsWith ("aliasing " + juce::String (juce::roundToInt (total)) + " dB"));
    const auto rows = r.v->readoutForTest (HarmonicsView::kAliasCol);
    REQUIRE (rows.size() == 5);
    CHECK (rows[1].contains (juce::String (juce::roundToInt (total)) + " dB"));
    CHECK (rows[3].contains ("from H5"));
    CHECK (rows[3].endsWith ("-64 dB"));
    CHECK (rows[4].contains ("from H7"));

    // Drawn in its own colour: the column holds it, the harmonics' columns don't.
    const auto img = r.snap();
    const auto well = r.v->plotRectForTest();
    const float colW = well.getWidth() / (float) HarmonicsView::kCols;
    auto inCol = [&] (int col)
    {
        const auto c = juce::Rectangle<float> (well.getX() + col * colW, well.getY(), colW, well.getHeight()).toNearestInt();
        int n = 0;
        for (int y = c.getY(); y < c.getBottom(); ++y)
            for (int x = c.getX(); x < c.getRight(); ++x)
                n += img.getPixelAt (x, y) == scope::theme::plotStyle().warn ? 1 : 0;
        return n;
    };
    CHECK (inCol (HarmonicsView::kAliasCol) > 100);
    for (int h = 1; h < HarmonicsView::kNumH; ++h) CHECK (inCol (h) == 0);

    // Nothing read: no label.
    r.v->setResultForTest (harmResult());
    CHECK (r.v->barLabelForTest (HarmonicsView::kAliasCol).isEmpty());
}

TEST_CASE ("Harmonics (#66): aliasing when the tone's folds hide, when it's all there is, and when Pre has it too")
{
    HarmRig r;
    // Blind: "n/a", and the hover says why and what to do.
    auto blind = harmResult();
    blind.pre.aliasRead = blind.post.aliasRead = true;
    blind.post.aliasBlind = true;
    r.v->setResultForTest (blind);
    CHECK (r.v->barLabelForTest (HarmonicsView::kAliasCol) == "n/a");
    auto rows = r.v->readoutForTest (HarmonicsView::kAliasCol);
    CHECK (rows.joinIntoString ("|").contains ("Through your plugin  n/a"));
    CHECK (rows.joinIntoString ("|").contains ("move the tone a few percent"));
    CHECK_FALSE (r.v->summary().text.contains ("alias"));

    // Blind though some folds were read: still "n/a", no bar, no number in
    // the headline, and never "Clean" when there are no harmonics in band.
    auto partly = aliasResult();
    partly.post.aliasBlind = true;
    partly.post.amp[1] = partly.post.amp[2] = 0.0;
    partly.post.thdPct = 0.0;
    r.v->setResultForTest (partly);
    CHECK (r.v->barLabelForTest (HarmonicsView::kAliasCol) == "n/a");
    CHECK_FALSE (r.v->readoutForTest (HarmonicsView::kAliasCol).joinIntoString ("|").contains ("from H"));
    CHECK_FALSE (r.v->summary().text.contains ("Clean"));
    CHECK (r.v->summary().text.contains ("move the tone a few percent"));
    // A bass tone stays blind for tens of Hz: sent up instead.
    auto bass = partly;
    bass.toneHz = 50.0;
    r.v->setResultForTest (bass);
    CHECK (r.v->summary().text.contains ("1 kHz or more"));
    CHECK (r.v->exportTable().settings.back().second.endsWith ("n/a"));

    // No harmonics in band (a symmetric clip at 10 kHz makes none under
    // 24 kHz), all of it folded: the headline isn't "Clean".
    auto only = aliasResult();
    only.post.amp[1] = only.post.amp[2] = 0.0;
    only.post.thdPct = 0.0;
    r.v->setResultForTest (only);
    const auto head = r.v->summary().text;
    CHECK (head.startsWith ("No harmonics added in band, but it aliases"));
    CHECK_FALSE (head.contains ("Clean"));

    // The tone alone folds about as much (the host's own path): not the plugin's.
    auto both = aliasResult();
    both.pre.alias[0] = both.post.alias[0];
    both.pre.numAlias = 1;
    both.pre.aliasAmp = both.post.aliasAmp * 0.9;
    r.v->setResultForTest (both);
    CHECK_FALSE (r.v->summary().text.contains ("alias"));

    // Nothing stood out, over a floor high enough to hide faint folds: "<fl", not "none".
    auto noisy = harmResult (-150.0, -90.0);
    noisy.pre.aliasRead = noisy.post.aliasRead = true;
    r.v->setResultForTest (noisy);
    CHECK (r.v->barLabelForTest (HarmonicsView::kAliasCol) == "<fl");
    CHECK (r.v->readoutForTest (HarmonicsView::kAliasCol).joinIntoString ("|").contains ("Test tone alone  none"));

    // The export carries both sides' totals.
    r.v->setResultForTest (aliasResult());
    const auto t = r.v->exportTable();
    bool found = false;
    for (const auto& kv : t.settings)
        if (kv.first.startsWith ("Aliasing"))
        {
            found = true;
            CHECK (kv.second == "none / " + juce::String (juce::roundToInt (aliasResult().post.aliasDb())) + " dB");
        }
    CHECK (found);
}

TEST_CASE ("Harmonics: the floor's label never sits on the labels over the bars, a floor near the axis's bottom included")
{
    // A floor 1 dB over the axis's bottom (-200, its deepest): no room under
    // the line, where its label goes. It used to be pushed up onto the line,
    // over the "<fl", "n/a" and aliasing labels sitting there.
    HarmRig r;
    for (double floorDb : { -205.0, -203.0, -130.0 })
    {
        CAPTURE (floorDb);
        r.v->setResultForTest (harmResult (floorDb, floorDb));
        const auto labels = r.v->barLabelsForTest();
        REQUIRE (labels.size() >= 4);
        const auto box = r.v->floorLabelBoxForTest();
        for (const auto& l : labels)
        {
            CAPTURE (l.text);
            CHECK_FALSE (box.intersects (l.box));
        }
        CHECK (box.getBottom() <= r.v->plotRectForTest().getBottom());
        if (floorDb > -150.0) CHECK_FALSE (box.isEmpty());   // with room: under its line
        else                  CHECK (box.isEmpty());         // none: left off, not pushed up
    }

    // Zoomed (#57) so the floor's line runs near the top, under the legend,
    // where the labels on the line move: clear of the legend and of them.
    r.v->setResultForTest (harmResult());
    for (double hi : { -100.0, -110.0, -115.0, -118.0, -120.0, -122.0 })
    {
        CAPTURE (hi);
        r.v->zoomForTest().setY (std::make_pair (-200.0, hi));
        const auto box = r.v->floorLabelBoxForTest();
        CHECK_FALSE (box.intersects (r.v->legendBoxForTest()));
        for (const auto& l : r.v->barLabelsForTest()) CHECK_FALSE (box.intersects (l.box));
    }
}

TEST_CASE ("Harmonics: a bar reaching the legend's row puts its label under the legend, loud or zoomed (#57)")
{
    HarmRig r;
    auto res = harmResult();
    r.v->setResultForTest (res);
    // A harmonic in a column under the legend, 2 dB below the tone.
    int under = -1;
    for (const auto& l : r.v->barLabelsForTest())
        if (l.h < HarmonicsView::kAliasCol && r.v->legendBoxForTest().getHorizontalRange().contains (l.box.getCentreX()))
            under = l.h;
    REQUIRE (under > 0);
    res.post.amp[under] = belowTone (0.5, -2.0);
    res.post.inBand[under] = true;
    r.v->setResultForTest (res);
    auto check = [&r]
    {
        const auto legend = r.v->legendBoxForTest();
        REQUIRE_FALSE (legend.isEmpty());
        for (const auto& l : r.v->barLabelsForTest())
        {
            CAPTURE (l.h);
            CHECK_FALSE (l.box.intersects (legend));
            CHECK (r.v->plotRectForTest().contains (l.box));
        }
    };
    check();
    bool moved = false;
    for (const auto& l : r.v->barLabelsForTest()) moved = moved || (l.h == under && l.onPanel);
    CHECK (moved);

    // Zoomed to -60..-20: every bar over -20 runs off the top.
    r.v->zoomForTest().setY (std::make_pair (-60.0, -20.0));
    check();

    // Zoomed to -60..-45: the 2nd (-38 dB) runs off the top, its label held
    // on the bar: on a panel, to read over it.
    r.v->zoomForTest().setY (std::make_pair (-60.0, -45.0));
    check();
    bool second = false;
    for (const auto& l : r.v->barLabelsForTest()) second = second || (l.h == 1 && l.onPanel);
    CHECK (second);
}

TEST_CASE ("Harmonics: THD with no harmonic over the floor reads <fl, as the rows do, not -300 dB")
{
    HarmRig r;
    auto res = harmResult();
    res.post.amp[1] = res.post.amp[2] = 0.0;
    res.post.thdPct = 0.0;
    r.v->setResultForTest (res);
    CHECK (r.v->thdPostTextForTest() == "<fl");

    // A tone with no harmonic in band (over a quarter of the rate): THD is
    // not measured, "n/a" as each row reads, not "<fl".
    for (auto& b : res.post.inBand) b = false;
    res.post.inBand[0] = true;
    r.v->setResultForTest (res);
    CHECK (r.v->thdPostTextForTest() == "n/a");
}

namespace
{
// Backlog #106, as read in Cubase: a -8 dBFS tone through a plugin adding
// 9 % THD, Pre clean down to a -206 dBFS floor, Post's floor -171 dBFS.
PlugNspectrPostProcessor::HarmResult clippedResult()
{
    PlugNspectrPostProcessor::HarmResult r;
    r.frames = r.preFrames = 16;
    r.toneHz = 1000.0;
    const double tone = std::pow (10.0, -8.0 / 20.0);
    for (auto* h : { &r.pre, &r.post })
    {
        h->amp[0] = tone;
        for (auto& b : h->inBand) b = true;
    }
    r.pre.floorDb  = -206.0;
    r.post.floorDb = -171.0;
    r.pre.amp[7] = std::pow (10.0, -193.0 / 20.0);
    const double below[] = { -24.0, -24.0, -32.0, -46.0, -72.0, -66.0, -67.0 };
    double sum = 0.0;
    for (int k = 1; k < 8; ++k)
    {
        r.post.amp[k] = belowTone (tone, below[k - 1]);
        sum += r.post.amp[k] * r.post.amp[k];
    }
    r.post.thdPct = 100.0 * std::sqrt (sum) / tone;
    return r;
}

juce::MouseEvent harmMouseAt (juce::Component& c, float x, float y, int clicks = 1)
{
    const juce::Point<float> p (x, y);
    return { juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys(),
             juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
             juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
             juce::MouseInputSource::defaultTiltY, &c, &c, juce::Time::getCurrentTime(), p,
             juce::Time::getCurrentTime(), clicks, false };
}

juce::MouseWheelDetails harmNotch()
{
    juce::MouseWheelDetails w {};
    w.deltaY = 0.234f;   // one notch of a Windows wheel
    return w;
}

// The zoom note is drawn: the panel under its left edge, not the well beside it.
bool noteDrawn (HarmRig& r)
{
    const auto box = r.v->zoomNoteBoxForTest();
    if (box.isEmpty()) return false;
    const auto img = r.snap();
    int differ = 0, rows = 0;
    for (int y = (int) box.getY() + 4; y < (int) box.getBottom() - 4; ++y, ++rows)
        differ += img.getPixelAt ((int) box.getX() + 3, y) != img.getPixelAt ((int) box.getX() - 3, y) ? 1 : 0;
    return rows > 0 && differ * 2 > rows;
}
} // namespace

TEST_CASE ("Harmonics (#106): the wheel can't zoom the level to a sliver, and a zoomed well says so")
{
    HarmRig r (false);
    r.v->setToneActive (true);
    r.v->setResultForTest (clippedResult());
    CHECK (r.v->levelAxisForTest().lo == doctest::Approx (-200.0));
    CHECK (r.v->levelAxisForTest().hi == doctest::Approx (0.0));
    CHECK (r.v->zoomNoteForTest().isEmpty());

    // A free-spinning wheel over the middle of the well: about -100 dB.
    const auto well = r.v->plotRectForTest();
    for (int i = 0; i < 60; ++i)
        r.v->mouseWheelMove (harmMouseAt (*r.v, well.getCentreX(), well.getCentreY()), harmNotch());
    const auto a = r.v->levelAxisForTest();
    CHECK (a.hi - a.lo == doctest::Approx (HarmonicsView::kMinZoomDb));   // was 0.4 dB: -100.0 to -99.6
    CHECK (a.lo <= -100.0);
    CHECK (a.hi >= -100.0);
    CHECK (r.v->zoomNoteForTest() == HarmonicsView::kZoomNote);
    const auto note = r.v->zoomNoteBoxForTest();
    CHECK_FALSE (note.isEmpty());
    CHECK (well.contains (note));
    for (const auto& l : r.v->barLabelsForTest())
        CHECK_FALSE (note.intersects (l.box));
    CHECK_FALSE (note.intersects (r.v->legendBoxForTest()));
    CHECK (noteDrawn (r));

    // A double-click goes back, and the note goes with the zoom.
    r.v->mouseDoubleClick (harmMouseAt (*r.v, well.getCentreX(), well.getCentreY(), 2));
    CHECK (r.v->levelAxisForTest().hi == doctest::Approx (0.0));
    CHECK (r.v->zoomNoteForTest().isEmpty());
    CHECK (r.v->zoomNoteBoxForTest().isEmpty());

    // A zoom held from a deeper axis, which the new floors cut to a sliver
    // at the bottom of a -100..0 one: drawn unzoomed, not 0.4 dB tall.
    r.v->zoomForTest().setY (std::make_pair (-120.0, -99.6));
    CHECK (r.v->levelAxisForTest().hi == doctest::Approx (-99.6));
    auto loud = clippedResult();
    loud.pre.floorDb = loud.post.floorDb = -90.0;   // -82 dB below the tone: the axis stops at -100
    r.v->setResultForTest (loud);
    CHECK (r.v->levelAxisForTest().lo == doctest::Approx (-100.0));
    CHECK (r.v->levelAxisForTest().hi == doctest::Approx (0.0));
    CHECK (r.v->zoomNoteForTest().isEmpty());
    // ...and held, as any zoom is while the data moves (a tone restarted
    // reads nothing for a moment): the floors deepening again bring it back,
    // and the note with it.
    r.v->setResultForTest (clippedResult());
    CHECK (r.v->levelAxisForTest().lo == doctest::Approx (-120.0));
    CHECK (r.v->levelAxisForTest().hi == doctest::Approx (-99.6));
    CHECK (r.v->zoomNoteForTest() == HarmonicsView::kZoomNote);
}

TEST_CASE ("Harmonics (#106): at 10 dB, more wheel-in off the middle stays put, the pointer's level under it")
{
    HarmRig r (false);
    r.v->setToneActive (true);
    r.v->setResultForTest (clippedResult());
    const auto well = r.v->plotRectForTest();
    for (const float u : { 0.75f, 0.95f, 0.1f })
    {
        r.v->zoomForTest().reset();
        const float y = well.getBottom() - u * well.getHeight();
        const auto at = harmMouseAt (*r.v, well.getCentreX(), y);
        for (int i = 0; i < 30; ++i) r.v->mouseWheelMove (at, harmNotch());
        const auto a = r.v->levelAxisForTest();
        CHECK (a.hi - a.lo == doctest::Approx (HarmonicsView::kMinZoomDb));
        for (int i = 0; i < 30; ++i) r.v->mouseWheelMove (at, harmNotch());
        const auto b = r.v->levelAxisForTest();
        CHECK (b.lo == doctest::Approx (a.lo));   // no walk: was 0.5 dB a notch towards the pointer
        CHECK (b.hi == doctest::Approx (a.hi));
        // The level under the pointer: where it was at the first notch, within a notch's zoom.
        const double before = -200.0 + 200.0 * u;
        CHECK (std::abs ((a.lo + u * (a.hi - a.lo)) - before) < 1.0);
    }
}

TEST_CASE ("Harmonics (#106): a drag narrower than 10 dB zooms to 10 dB about its middle")
{
    HarmRig r (false);
    r.v->setToneActive (true);
    r.v->setResultForTest (clippedResult());
    const auto well = r.v->plotRectForTest();
    const float y = well.getY() + well.getHeight() * 0.5f;   // -100 dB on -200..0
    r.v->mouseDown (harmMouseAt (*r.v, well.getX() + 100.0f, y - 6.0f));
    r.v->mouseDrag (harmMouseAt (*r.v, well.getX() + 300.0f, y + 6.0f));
    r.v->mouseUp   (harmMouseAt (*r.v, well.getX() + 300.0f, y + 6.0f));
    const auto a = r.v->levelAxisForTest();
    CHECK (a.hi - a.lo == doctest::Approx (HarmonicsView::kMinZoomDb));
    CHECK (0.5 * (a.lo + a.hi) == doctest::Approx (-100.0).epsilon (0.01));
}

TEST_CASE ("Harmonics (#106): the zoom note keeps above a label near the bottom")
{
    HarmRig r (false);
    r.v->setToneActive (true);
    r.v->setResultForTest (clippedResult());
    // H2 at -24 dB just inside a -25..-5 zoom: its label sits where the note starts.
    r.v->zoomForTest().setY (std::make_pair (-25.0, -5.0));
    const auto well = r.v->plotRectForTest();
    const auto note = r.v->zoomNoteBoxForTest();
    bool h2 = false;
    for (const auto& l : r.v->barLabelsForTest())
    {
        CHECK_FALSE (note.intersects (l.box));
        if (l.h == 1) { h2 = true; CHECK (l.box.getBottom() > well.getBottom() - 30.0f); }
    }
    CHECK (h2);
    CHECK (note.getBottom() < well.getBottom() - 30.0f);   // moved up past it
    CHECK (well.contains (note));
    CHECK (noteDrawn (r));
}

// One rig a test: the processor is too big for two on the stack.
TEST_CASE ("Harmonics (#106): with nothing measured (stored curves only), a zoomed level still says so")
{
    HarmRig idle (false);
    const auto w2 = idle.v->plotRectForTest();
    for (int i = 0; i < 5; ++i)
        idle.v->mouseWheelMove (harmMouseAt (*idle.v, w2.getCentreX(), w2.getCentreY()), harmNotch());
    REQUIRE (idle.v->zoomForTest().zoomed());
    CHECK (noteDrawn (idle));
}

TEST_CASE ("Harmonics (#106): the wheel over the scan plot doesn't zoom the bars hidden under it")
{
    HarmRig r;
    auto& scan = r.v->scanButtonForTest();
    scan.setToggleState (true, juce::dontSendNotification);
    scan.onClick();
    REQUIRE (r.v->scanMode());
    const auto well = r.v->plotRectForTest();
    for (int i = 0; i < 10; ++i)
        r.v->mouseWheelMove (harmMouseAt (*r.v, well.getCentreX(), well.getCentreY()), harmNotch());
    r.v->mouseDown (harmMouseAt (*r.v, well.getX() + 50.0f, well.getY() + 30.0f));
    r.v->mouseDrag (harmMouseAt (*r.v, well.getX() + 300.0f, well.getY() + 150.0f));
    r.v->mouseUp   (harmMouseAt (*r.v, well.getX() + 300.0f, well.getY() + 150.0f));
    CHECK_FALSE (r.v->zoomForTest().zoomed());
}
