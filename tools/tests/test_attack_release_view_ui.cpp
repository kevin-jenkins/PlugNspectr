// The Attack/Rel tab on the shared plot component (kevin-jenkins/biltroy-bench-
// backlog#109): the plugin's gain over the level step as a cut below 0 dB,
// the steps and the attack marked, every colour from the PlotStyle it is
// given, and in Scope the tab's question and the Biltroy theme.

#include "doctest.h"
#include "Views/Plot.h"
#include "Views/EnvelopeView.h"
#include "well_edges.h"
#include "Theme/ScopePlotStyle.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "PlugNspectrTheme.h"
#include "BiltroyThemeTokens.h"

#include <cmath>
#include <limits>
#include <cstring>
#include <memory>

namespace
{
namespace tk = biltroy::theme;
using Env = PlugNspectrPostProcessor::EnvResult;
constexpr int kBins = PlugNspectrPostProcessor::kEnvBins;

// A compressor's gain reduction over the cycle: cut rising to cutDb with an
// attack of attackMs while the level is up, then falling back with
// releaseMs once it steps down at 500 ms.
Env envResult (float cutDb = 8.0f, float attackMs = 8.0f, float releaseMs = 140.0f)
{
    Env e;
    e.sampleRate = 48000.0;
    const float ta = attackMs / std::log (10.0f), tr = releaseMs / std::log (10.0f);
    for (int b = 0; b < kBins; ++b)
    {
        const float t = (float) b / kBins * 1000.0f;
        e.grDb[(size_t) b] = t < 500.0f ? cutDb * (1.0f - std::exp (-t / ta))
                                        : cutDb * std::exp (-(t - 500.0f) / tr);
        e.valid[(size_t) b] = true;
    }
    return e;
}

struct EnvRig
{
    PlugNspectrPostProcessor p;
    std::unique_ptr<EnvelopeView> v;
    explicit EnvRig (bool measured = true)
    {
        p.setRateAndBufferSizeDetails (48000.0, 512);
        p.prepareToPlay (48000.0, 512);
        v = std::make_unique<EnvelopeView> (p);
        v->setSize (1000, 500);
        if (measured) v->setResultForTest (envResult());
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

TEST_CASE ("Attack/Rel: the window, well, gain curve, step marks and legend come from the plot style (#109)")
{
    // Each field gets a colour nothing else on the tab uses. A view that went
    // back to a 1.x constant for any of them would leave its count at zero.
    EnvRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour window (0xFF006000u), well (0xFF000060u), post (0xFF00FFFFu),
                       marks (0xFFFFFF00u), legend (0xFFFF0000u);
    style.background = window; style.well = well; style.wellBorder = well;
    style.post = post; style.markLine = marks; style.markText = marks; style.legendText = legend;
    style.glow = false;
    r.v->setPlotStyle (style);

    const auto img = r.snap();
    CHECK (img.getPixelAt (2, img.getHeight() - 2) == window);
    CHECK (countExact (img, well) > 600 * 200);
    CHECK (countHue (img, post) > 900);        // the curve across the second
    CHECK (countHue (img, marks) > 300);       // the two steps, dashed, and their names
    CHECK (countHue (img, legend) > 50);       // the legend's name and the attack's
    for (auto old : { PnsTheme::kBgDark, PnsTheme::kBgPanel, PnsTheme::kBorderSubtle, PnsTheme::kGridLine,
                      PnsTheme::kAccentPrimary })
    {
        CAPTURE (old.toDisplayString (true));
        CHECK (countExact (img, old) == 0);
    }
}

TEST_CASE ("Attack/Rel: the gain is drawn as a cut below 0 dB, the steps and the attack marked (#109)")
{
    EnvRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour post (0xFF00FFFFu);
    style.post = post; style.glow = false;
    r.v->setPlotStyle (style);
    const auto img  = r.snap();
    const auto well = r.v->plotRectForTest();
    const auto axis = r.v->gainAxisForTest();
    auto xOf = [&] (float ms) { return (int) std::lround (well.getX() + well.getWidth() * ms / 1000.0f); };
    auto yOf = [&] (double db) { return (int) std::lround (well.getY() + (axis.hi - db) / (axis.hi - axis.lo) * well.getHeight()); };
    auto onCurve = [&] (int x, int y)
    {
        for (int dy = -3; dy <= 3; ++dy)
            if (img.getPixelAt (x, y + dy) == post) return true;
        return false;
    };
    CHECK (onCurve (xOf (300.0f), yOf (-8.0)));      // held at the 8 dB cut
    CHECK_FALSE (onCurve (xOf (300.0f), yOf (8.0 - 8.0)));
    CHECK (onCurve (xOf (900.0f), yOf (0.0)));       // let go: back at 0
    CHECK (r.v->attackLabelForTest() == "Attack 8 ms");
    juce::StringArray names;
    for (const auto& it : r.v->legendForTest()) names.add (it.name);
    CHECK (names == juce::StringArray { "Your plugin" });
    CHECK (juce::String (EnvelopeView::kStepUp) == "Level steps up");
    CHECK (juce::String (EnvelopeView::kStepDown) == "Level steps back down");
}

TEST_CASE ("Attack/Rel: the gain axis runs down past the cut on round steps, with a step over 0 (#109)")
{
    EnvRig r;
    struct Case { float cut, lo, hi; };
    for (auto c : { Case { 8.0f, -10.0f, 2.0f },      // 9.6 dB wanted: 10, in 2s
                    Case { 2.0f, -6.0f, 2.0f },       // under half of 10: down to 6, never under
                    Case { 20.0f, -25.0f, 5.0f },     // in 5s
                    Case { 40.0f, -50.0f, 10.0f },    // in 10s
                    Case { 130.0f, -160.0f, 40.0f } }) // a gate shutting
    {
        CAPTURE (c.cut);
        r.v->setResultForTest (envResult (c.cut));
        const auto a = r.v->gainAxisForTest();
        CHECK (a.scale == pns::plot::Scale::Linear);
        CHECK (a.lo == doctest::Approx (c.lo));
        CHECK (a.hi == doctest::Approx (c.hi));
        // Labelled on its own step, from end to end.
        const auto t = r.v->gainTicksForTest();
        REQUIRE (t.size() >= 4);
        CHECK (t.front().value == doctest::Approx (c.lo));
        CHECK (t.back().value == doctest::Approx (c.hi));
        CHECK (t[1].value - t[0].value == doctest::Approx (c.hi));
    }
}

TEST_CASE ("Attack/Rel: a live cut hovering at a range's edge doesn't make the axis jump (#109)")
{
    EnvRig r;
    r.v->setResultForTest (envResult (10.01f));   // 12.01 wanted: 15
    CHECK (r.v->gainAxisForTest().lo == doctest::Approx (-15.0));
    for (float cut : { 9.99f, 10.01f, 9.99f, 7.0f })
    {
        CAPTURE (cut);
        r.v->setResultForTest (envResult (cut));
        CHECK (r.v->gainAxisForTest().lo == doctest::Approx (-15.0));
    }
    r.v->setResultForTest (envResult (5.0f));      // 6 wanted, under half of 15: down to 6
    CHECK (r.v->gainAxisForTest().lo == doctest::Approx (-6.0));
    r.v->setResultForTest (envResult (13.0f));     // past 15: up to 20
    CHECK (r.v->gainAxisForTest().lo == doctest::Approx (-20.0));
}

TEST_CASE ("Attack/Rel: bins never read at a rate are joined over, so the curve still draws (#109)")
{
    // At 16 kHz the window ends in every other bin only; at 8 kHz every 4th.
    for (int every : { 2, 4 })
    {
        CAPTURE (every);
        EnvRig r;
        auto e = envResult();
        for (int b = 0; b < kBins; ++b) e.valid[(size_t) b] = (b % every) == 0;
        r.v->setResultForTest (e);
        const auto path = r.v->curveForTest();
        const auto box  = path.getBounds();
        const auto well = r.v->plotRectForTest();
        CHECK (box.getWidth() > 0.95f * well.getWidth());
        int subpaths = 0;
        for (juce::Path::Iterator it (path); it.next();)
            subpaths += it.elementType == juce::Path::Iterator::startNewSubPath ? 1 : 0;
        CHECK (subpaths == 1);
        CHECK (r.v->messageForTest().isEmpty());
        // The cursor over a bin never read reads the nearest one that was.
        // 301 ms is bin 75, never read at either rate: it reads the line the
        // curve draws between the read bins either side (74 and 76, or 72
        // and 76).
        const float ms = 301.0f;
        const auto rows = r.v->readoutForTest (ms);
        REQUIRE (rows.size() == 2);
        CHECK (rows[0] == "301 ms");
        const size_t lo = every == 2 ? 74u : 72u, hi = 76u;
        const float t = (ms - 4.0f * (float) lo) / (4.0f * (float) (hi - lo));
        CHECK (rows[1] == "GR " + juce::String (e.grDb[lo] + t * (e.grDb[hi] - e.grDb[lo]), 2) + " dB");
        auto style = scope::theme::plotStyle();
        const juce::Colour boxFill (0xFF0000FFu);
        style.cursorBox = boxFill;
        r.v->setPlotStyle (style);
        // And the box with those rows draws there. Whether it draws, not its
        // size: its width follows the font, which renders narrower on macOS.
        r.v->setCursorForTest ((int) std::lround (well.getX() + well.getWidth() * ms / 1000.0f));
        CHECK (countExact (r.snap(), boxFill) > 0);
    }
}

TEST_CASE ("Attack/Rel: past the axis the dot stays on the line drawn, the readout gives the value (#109)")
{
    // Makeup gain: the gain rises past the axis top (-6 to +2) beside a
    // bin in range. The curve draws the first at +2; halfway the line is at
    // -1, and the dot with it.
    EnvRig r;
    auto e = envResult (4.0f);
    e.grDb[50] = -10.0f;
    e.grDb[51] = 4.0f;
    r.v->setResultForTest (e);
    REQUIRE (r.v->gainAxisForTest().hi == doctest::Approx (2.0));
    const auto dot = r.v->dotGrForTest (202.0f);
    REQUIRE (dot.has_value());
    CHECK (*dot == doctest::Approx (1.0f));
    CHECK (r.v->readoutForTest (202.0f)[1] == "GR -3.00 dB");
}

TEST_CASE ("Attack/Rel: past the bins read so far the cursor reads nothing (#109)")
{
    // Just after Measure the bins fill in from where the cycle is: read to
    // 396 ms only, so far.
    EnvRig r;
    auto e = envResult();
    for (int b = 100; b < kBins; ++b) e.valid[(size_t) b] = false;
    r.v->setResultForTest (e);
    CHECK (r.v->readoutForTest (900.0f).isEmpty());
    CHECK (r.v->readoutForTest (390.0f).size() == 2);
    auto style = scope::theme::plotStyle();
    const juce::Colour boxFill (0xFF0000FFu);
    style.cursorBox = boxFill;
    r.v->setPlotStyle (style);
    const auto well = r.v->plotRectForTest();
    r.v->setCursorForTest ((int) std::lround (well.getX() + well.getWidth() * 0.9f));
    CHECK (countExact (r.snap(), boxFill) == 0);
    // Nor before them: read from 700 ms only.
    e = envResult();
    for (int b = 0; b < 175; ++b) e.valid[(size_t) b] = false;
    r.v->setResultForTest (e);
    CHECK (r.v->readoutForTest (100.0f).isEmpty());
}

TEST_CASE ("Attack/Rel: a bin that isn't a number is left out of the curve (#109)")
{
    EnvRig r;
    auto e = envResult();
    e.grDb[100] = std::numeric_limits<float>::quiet_NaN();
    r.v->setResultForTest (e);
    const auto box  = r.v->curveForTest().getBounds();
    const auto well = r.v->plotRectForTest();
    CHECK (box.getBottom() < well.getBottom() - 10.0f);   // no spike to the floor
    CHECK_FALSE (r.v->readoutForTest (401.0f)[1].contains ("nan"));   // read across it
    // All of them: nothing read, as the well says.
    for (auto& v : e.grDb) v = std::numeric_limits<float>::quiet_NaN();
    r.v->setResultForTest (e);
    CHECK (r.v->messageForTest().isNotEmpty());
}

TEST_CASE ("Attack/Rel: the cursor reads the time and the gain reduction, in the style's box (#109)")
{
    EnvRig r;
    const auto rows = r.v->readoutForTest (303.0f);   // on the line from 300 ms to 304
    REQUIRE (rows.size() == 2);
    CHECK (rows[0] == "303 ms");
    const auto e = envResult();
    CHECK (rows[1] == "GR " + juce::String (e.grDb[75] + 0.75f * (e.grDb[76] - e.grDb[75]), 2) + " dB");
    // On a steep attack the dot is on the drawn line, not a bin's step.
    const auto steep = r.v->readoutForTest (6.0f);
    REQUIRE (steep.size() == 2);
    CHECK (steep[1] == "GR " + juce::String (e.grDb[1] + 0.5f * (e.grDb[2] - e.grDb[1]), 2) + " dB");

    auto style = scope::theme::plotStyle();
    const juce::Colour box (0xFF0000FFu);
    style.cursorBox = box;
    r.v->setPlotStyle (style);
    CHECK (countExact (r.snap(), box) == 0);
    r.v->setCursorForTest ((int) r.v->plotRectForTest().getCentreX() - 100);
    CHECK (countExact (r.snap(), box) > 60 * 30);
}

TEST_CASE ("Attack/Rel: the verdict keeps its readings and adds the cut (#109)")
{
    EnvRig r;
    const auto s = r.v->summary();
    CHECK (s.text == "Grabs in about 8 ms,  lets go in about 140 ms  -  8.0 dB of gain reduction on the step");
    CHECK (s.heroLabel == "Attack");
    CHECK (s.heroValue == "8");
    CHECK (s.heroUnit == "ms");
    // A release too slow to finish by the end of the second.
    r.v->setResultForTest (envResult (8.0f, 8.0f, 2000.0f));
    CHECK (r.v->summary().text == "Grabs in about 8 ms,  lets go in more than 500 ms  -  8.0 dB of gain reduction on the step");
    r.v->setResultForTest (envResult (0.2f));
    CHECK (r.v->summary().text.startsWith ("The test step didn't trigger"));
    CHECK (r.v->attackLabelForTest().isEmpty());
}

TEST_CASE ("Attack/Rel: nothing measured says what Measure does, in the well (#109)")
{
    EnvRig r (false);
    CHECK (r.v->messageForTest().contains ("Pre steps the level up and down"));
    CHECK (r.v->legendForTest().empty());
    auto style = scope::theme::plotStyle();
    const juce::Colour text (0xFFFF0000u);
    style.legendText = text;
    r.v->setPlotStyle (style);
    const auto img = r.snap();
    CHECK (countHue (img.getClippedImage (r.v->plotRectForTest().toNearestInt()), text) > 200);
}

TEST_CASE ("Attack/Rel in Scope: the tab asks how fast it reacts, and draws in the Biltroy theme (#109)")
{
    ScopeRig r;
    auto& f = r.frame();
    f.tabForTest (PostTabIds::TabEnvelope).onClick();
    CHECK (f.headlineText().question.startsWith ("TEST"));
    CHECK (f.headlineText().question.endsWith ("How fast does it react?"));

    auto& v = f.contentForTest().envelopeView();
    REQUIRE (v.isVisible());
    v.setResultForTest (envResult());
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    CHECK (img.getPixelAt (1, img.getHeight() - 2).getARGB() == tk::colour::surface::window);
    CHECK (countExact (img, juce::Colour (tk::colour::surface::plotWell)) > 50000);
    // Not kAccentPrimary: the theme's post colour is the same cyan. The
    // sentinel test above shows the step marks come from the style.
    for (auto old : { PnsTheme::kBgDark, PnsTheme::kBgPanel, PnsTheme::kBorderSubtle, PnsTheme::kGridLine })
    {
        CAPTURE (old.toDisplayString (true));
        CHECK (countExact (img, old) == 0);
    }
}

TEST_CASE ("Attack/Rel in Scope: the 1000 ms gridline and a right-edge cursor sit on the well's last column, nothing outside it (#133)")
{
    namespace we = welledge;
    EnvRig r;
    auto style = scope::theme::plotStyle();
    // Sentinels; Post (the cursor's dot, drawn whole over the edge) apart from the line's.
    const juce::Colour grid (0xFFFF00FFu), line (0xFF00FFFFu);
    style.grid = grid; style.cursorLine = line; style.post = juce::Colour (0xFF0000FFu);
    style.pre = style.second = juce::Colour (0xFF808080u);   // Scope's Pre reads as cyan, its second as magenta
    r.v->setPlotStyle (style);
    const auto plain = r.snap();
    const auto b = we::find (plain, juce::Colour (tk::colour::surface::plotWell), plain.getBounds());
    REQUIRE (b.valid());
    const int rad = (int) std::ceil (style.wellRadius), h = b.y1 - b.y0 + 1 - 2 * rad;
    INFO ("well " << b.x0 << "," << b.y0 << " to " << b.x1 << "," << b.y1);
    CHECK (we::rowsIn (plain, b.x1, b, rad, we::hue (grid)) > h / 4);   // 1000 ms on the last column
    CHECK (we::outside (plain, b, style.wellRadius, we::hue (grid)) == 0);
    r.v->setCursorForTest (5000);   // past the right edge: held on it
    const auto img = r.snap();
    CHECK (we::rowsIn (img, b.x1, b, rad, we::hue (line)) > h / 2);
    CHECK (we::outside (img, b, style.wellRadius, we::hue (line)) == 0);
}

TEST_CASE ("Attack/Rel (#55): a stored gain curve is drawn dashed under the live one, named in the legend, and kept in view")
{
    // One rig at a time: each holds a processor on the test thread's stack.
    auto style = scope::theme::plotStyle();
    style.reference = juce::Colour (0xFF00FF7Fu);   // nothing else on the tab
    std::optional<pns::refs::Curve> kept;
    {
        EnvRig r;
        r.v->setPlotStyle (style);
        r.v->storeForTest();
        REQUIRE (r.v->hasStored());
        kept = r.p.references().slot (pns::refs::Tab::AttackRelease, 0);
        r.v->setResultForTest (envResult (3.0f));   // a smaller cut now
        CHECK (r.v->gainAxisForTest().lo <= -8.0);   // the stored 8 dB still fits
        juce::StringArray names;
        for (const auto& i : r.v->legendForTest()) if (i.dashed) names.add (i.name);
        CHECK (names == juce::StringArray { "Curve 1" });
        const auto img = r.snap().getClippedImage (r.v->plotRectForTest().toNearestInt());
        CHECK (countExact (img, style.reference) > 50);
    }
    {
        // With nothing measured, the stored curve still draws, under the well's message.
        EnvRig empty (false);
        empty.v->setPlotStyle (style);
        REQUIRE (kept.has_value());
        empty.p.references().add (pns::refs::Tab::AttackRelease, *kept);
        empty.v->update();
        CHECK (empty.v->messageForTest().isNotEmpty());
        CHECK (countExact (empty.snap(), style.reference) > 50);
    }
    {
        // Nothing measured: nothing to store.
        EnvRig none (false);
        none.v->update();
        CHECK_FALSE (none.v->slotsForTest().storeButtonForTest().isEnabled());
        none.v->storeForTest();
        CHECK_FALSE (none.v->hasStored());
    }
}

TEST_CASE ("Attack/Rel: zoomed (#57), the step's name keeps clear of the legend, and an attack out of view isn't named")
{
    EnvRig r;
    r.v->storeForTest();                       // "Your plugin" and "Curve 1": the legend at its widest
    r.v->setResultForTest (envResult (12.0f));
    // Unzoomed: the attack named beside its dot.
    CHECK_FALSE (r.v->attackLabelBoxForTest().isEmpty());

    // The step back down near the legend's left edge, the attack (8 ms) out of view.
    for (double hi = 520.0; hi <= 1000.0; hi += 5.0)
    {
        CAPTURE (hi);
        r.v->zoomForTest().setX (std::make_pair (330.0, hi));
        const auto legend = r.v->legendBoxForTest();
        const auto name   = r.v->stepDownNameBoxForTest();
        REQUIRE_FALSE (legend.isEmpty());
        CHECK_FALSE (name.isEmpty());
        CHECK_FALSE (name.intersects (legend));
        CHECK (r.v->plotRectForTest().contains (name));   // whole, not clipped at the well's edge
        const auto well = r.v->plotRectForTest();
        const float gx = well.getX() + (float) ((500.0 - 330.0) / (hi - 330.0)) * well.getWidth();
        CHECK_FALSE ((name.getX() < gx - 1.0f && name.getRight() > gx + 1.0f));   // the mark never runs through it
        CHECK (r.v->attackLabelBoxForTest().isEmpty());
    }
}
