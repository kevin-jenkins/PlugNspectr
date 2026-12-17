// The EQ curve tab on the shared plot component (kevin-jenkins/biltroy-bench-
// backlog#107): level change and phase shift by frequency, a stored curve
// drawn dashed, the plugin's delay and the readout in words, the FFT size and
// curves as segmented groups in the window's controls look, every colour from
// the PlotStyle it is given, and in Scope the tab's question and theme.

#include "doctest.h"
#include "Views/Plot.h"
#include "Views/LinearView.h"
#include "Theme/ScopePlotStyle.h"
#include "Frame/ScopeControls.h"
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

// The processor on the heap: two of them overflow the test thread's stack.
struct EqRig
{
    std::unique_ptr<PlugNspectrPostProcessor> p = std::make_unique<PlugNspectrPostProcessor>();
    std::unique_ptr<LinearView> v;
    explicit EqRig (int curves = LinearView::CurvesOne, int w = 1000, int h = 600)
    {
        p->setRateAndBufferSizeDetails (48000.0, 512);
        p->prepareToPlay (48000.0, 512);
        v = std::make_unique<LinearView> (*p);
        v->setSize (w, h);
        v->fillForTest (48000.0, 32768, curves);
    }
    juce::Image snap() { return v->createComponentSnapshot (v->getLocalBounds()); }
};

// Pixels within a few steps of a colour: strokes are antialiased, so their
// cores match closely but not always exactly.
int countNear (const juce::Image& img, juce::Colour want, int tol = 24)
{
    int n = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
        {
            const auto c = img.getPixelAt (x, y);
            if (std::abs ((int) c.getRed()   - (int) want.getRed())   <= tol
             && std::abs ((int) c.getGreen() - (int) want.getGreen()) <= tol
             && std::abs ((int) c.getBlue()  - (int) want.getBlue())  <= tol)
                ++n;
        }
    return n;
}

int countExact (const juce::Image& img, juce::Colour want)
{
    int n = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
            if (img.getPixelAt (x, y).getARGB() == want.getARGB()) ++n;
    return n;
}

float numberIn (const juce::String& row)
{
    return row.fromFirstOccurrenceOf (" ", false, false).getFloatValue();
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

TEST_CASE ("EQ curve: the well, both live curves, the stored curve and the legend come from the plot style (#107)")
{
    // Each field gets a colour nothing else on the tab uses; a view that went
    // back to a 1.x constant (or the old magenta) for one would count zero.
    EqRig r (LinearView::CurvesLR);
    auto style = scope::theme::plotStyle();
    style.well       = juce::Colour (0xFF202020u);
    style.post       = juce::Colour (0xFF00FF00u);
    style.second     = juce::Colour (0xFFFF00FFu);
    style.reference  = juce::Colour (0xFFFFFF00u);
    style.legendText = juce::Colour (0xFFFF0000u);
    style.glow = false;
    r.v->setPlotStyle (style);
    const auto img = r.snap();
    const auto plots = img.getClippedImage (r.v->magPlotRectForTest().getUnion (r.v->phasePlotRectForTest()).toNearestInt());
    CHECK (countExact (plots, style.well) > 50000);
    CHECK (countNear (plots, style.post)      > 300);
    CHECK (countNear (plots, style.second)    > 300);
    CHECK (countNear (img,   style.legendText, 60) > 50);   // the legend's names
    CHECK (countNear (img, juce::Colour (232, 121, 249), 8) == 0);

    // One stored curve: the reference colour, where the live one has moved off it.
    EqRig one;
    one.v->freezeForTest();
    one.v->fillForTest (48000.0, 32768, LinearView::CurvesOne, 9.0f);
    one.v->setPlotStyle (style);
    const auto img1 = one.snap().getClippedImage (one.v->magPlotRectForTest().toNearestInt());
    CHECK (countNear (img1, style.reference) > 300);
}

TEST_CASE ("EQ curve: a stored curve is dashed, named in the legend, and cleared from its slots' menu (#107, #55)")
{
    EqRig r;
    auto& b = r.v->storeButtonForTest();
    CHECK (b.isEnabled());   // a trusted measurement to keep
    CHECK (b.getButtonText() == ReferenceSlots::kStoreText);
    CHECK (b.getProperties()[ReferenceSlots::kDashedProperty] == juce::var (true));
    CHECK_FALSE (r.v->hasFrozen());
    CHECK_FALSE (r.v->slotsForTest().slotsButtonForTest().isVisible());

    r.v->clickStoreForTest();
    CHECK (r.v->hasFrozen());
    CHECK (b.isVisible());   // room for more
    auto& slots = r.v->slotsForTest().slotsButtonForTest();
    CHECK (slots.isVisible());
    CHECK (slots.getButtonText() == "Stored 1");

    auto style = scope::theme::plotStyle();
    style.reference = juce::Colour (0xFFFFFF00u);
    r.v->setPlotStyle (style);
    const auto legend = r.v->legendForTest();
    REQUIRE (legend.size() == 2);
    CHECK (legend[0].name == LinearView::kPostName);
    CHECK (legend[1].name == "Curve 1");
    CHECK (legend[1].dashed);
    CHECK (legend[1].dash == 0);
    CHECK (legend[1].colour == style.reference);

    r.v->slotsForTest().choose (ReferenceSlots::kClear + 0);
    CHECK_FALSE (r.v->hasFrozen());
    CHECK_FALSE (slots.isVisible());
    CHECK (r.v->legendForTest().size() == 1);
}

TEST_CASE ("EQ curve: two curves name L and R, or Mid and Side, in the legend and the readout (#107)")
{
    EqRig r (LinearView::CurvesLR);
    auto names = [&r]
    {
        juce::StringArray s;
        for (const auto& i : r.v->legendForTest()) s.add (i.name);
        return s;
    };
    CHECK (names() == juce::StringArray { "L", "R" });
    r.v->freezeForTest();
    CHECK (names() == juce::StringArray { "L", "R", "Curve 1" });
    // One entry per slot, in the legend's text colour: the live entries say
    // which colour is L and which R, and the stored curves draw in those.
    const auto items = r.v->legendForTest();
    const auto style = scope::theme::plotStyle();
    CHECK (items[2].colour == style.legendText);
    CHECK (items[2].dashed);
    CHECK_FALSE (items[0].dashed);
    CHECK (items[1].colour == style.second);

    EqRig m (LinearView::CurvesMS);
    const auto rows = m.v->readoutForTest (1000.0);
    REQUIRE (rows.size() == 4);
    CHECK (rows[0] == "1.00 kHz  (Mid / Side)");
    CHECK (rows[1].contains (" / "));
    // Side is the test fill's Mid, 12 dB down.
    const auto pair = rows[1].fromFirstOccurrenceOf ("level ", false, false).upToFirstOccurrenceOf (" dB", false, false);
    const float a = pair.upToFirstOccurrenceOf (" / ", false, false).getFloatValue();
    const float b = pair.fromFirstOccurrenceOf (" / ", false, false).getFloatValue();
    CHECK (a - b == doctest::Approx (12.0f).epsilon (0.01));
}

TEST_CASE ("EQ curve: the readout gives level, phase and delay at the cursor's bin (#107)")
{
    EqRig r;
    const auto rows = r.v->readoutForTest (1000.0);
    REQUIRE (rows.size() == 4);
    CHECK (rows[0] == "1.00 kHz");
    // The test fill at the bin nearest 1 kHz.
    const int k = (int) std::lround (1000.0 * 32768 / 48000.0);
    const double f = k * 48000.0 / 32768;
    const double s = f / (f + 1000.0);
    CHECK (rows[1].startsWith ("level "));
    CHECK (rows[1].endsWith (" dB"));
    CHECK (std::abs (numberIn (rows[1]) - (6.0 * s - 3.0 + std::sin (k * 0.37))) <= 0.05);   // one decimal
    CHECK (rows[2].startsWith ("phase "));
    CHECK (rows[2].endsWith (juce::String::fromUTF8 ("\xc2\xb0")));
    CHECK (rows[3].startsWith ("delay "));
    CHECK (rows[3].endsWith (" ms"));
    CHECK (r.v->readoutForTest (250.0)[0] == "250 Hz");

    // Over 15 kHz the test fill's coherence is 0.2: the curve draws faint
    // there, and the readout has no value to give.
    const auto faint = r.v->readoutForTest (17000.0);
    CHECK (faint[1] == "level --- dB");
    CHECK (faint[3] == "delay --- ms");
    // Both curves, each its own value or none.
    EqRig two (LinearView::CurvesLR);
    CHECK (two.v->readoutForTest (17000.0)[1] == "level --- / --- dB");

    // Nothing measured: no readout, and the message says how to start.
    EqRig empty;
    auto p = std::make_unique<PlugNspectrPostProcessor>();
    p->prepareToPlay (48000.0, 512);
    LinearView fresh (*p);
    fresh.setSize (1000, 600);
    CHECK (fresh.readoutForTest (1000.0).isEmpty());
    CHECK (fresh.messageForTest().contains ("Pre plays noise through your plugin"));
    CHECK (fresh.legendForTest().empty());
    CHECK (fresh.delayNoteForTest().isEmpty());
    CHECK_FALSE (fresh.storeButtonForTest().isEnabled());   // nothing measured: nothing to store
    CHECK (empty.v->messageForTest().isEmpty());
}

TEST_CASE ("EQ curve: the plugin's delay and the crosstalk read in words over the plot (#107)")
{
    EqRig r;
    CHECK (r.v->delayNoteForTest().isEmpty());   // nothing to line up: nothing to say
    r.v->setLatencyForTest (64);
    CHECK (r.v->delayNoteForTest() == "Plugin delay 64 samples (1.33 ms), lined up");
    CHECK (r.v->crosstalkNoteForTest().isEmpty());   // one curve: nothing crosses

    EqRig two (LinearView::CurvesLR);
    two.v->setCrosstalkForTest (-40.4f, -120.0f);
    CHECK (two.v->crosstalkNoteForTest() == "Crosstalk  L > R -40 dB   R > L ---");
}

TEST_CASE ("EQ curve: level lines every 12 dB and phase every 90 degrees, fewer when the panel is short (#107)")
{
    auto values = [] (const std::vector<pns::plot::Tick>& t)
    {
        std::vector<float> v;
        for (const auto& x : t) v.push_back ((float) x.value);
        return v;
    };
    {
        EqRig r;
        CHECK (values (r.v->magTicksForTest())   == std::vector<float> { 12, 0, -12, -24, -36, -48 });
        CHECK (values (r.v->phaseTicksForTest()) == std::vector<float> { 180, 90, 0, -90, -180 });
    }
    {
        EqRig r (LinearView::CurvesOne, 700, 300);
        CHECK (values (r.v->phaseTicksForTest()) == std::vector<float> { 180, 0, -180 });
    }
    // At any size the labels have room and the ends stay labelled.
    for (int h : { 120, 160, 200, 260, 300, 360, 420, 520, 700, 1000 })
    {
        CAPTURE (h);
        EqRig r (LinearView::CurvesOne, 900, h);
        for (auto [ticks, rect, lo, hi] : { std::tuple { r.v->magTicksForTest(),   r.v->magPlotRectForTest(),   -48.0f, 12.0f },
                                            std::tuple { r.v->phaseTicksForTest(), r.v->phasePlotRectForTest(), -180.0f, 180.0f } })
        {
            if (rect.getHeight() < 18.0f) continue;   // no room for two labels: the view is too short to draw at all
            REQUIRE (ticks.size() >= 2);
            CHECK (ticks.front().value == hi);
            CHECK (ticks.back().value == lo);
            const float gap = rect.getHeight() * (float) (ticks[0].value - ticks[1].value) / (hi - lo);
            CHECK (gap >= 18.0f);
        }
    }
}

TEST_CASE ("EQ curve: the curves mode comes back with the project, and a stored curve shows in its own mode (#107, #55)")
{
    juce::ValueTree saved ("Linear");
    EqRig r (LinearView::CurvesLR);
    r.v->clickStoreForTest();
    REQUIRE (r.v->hasFrozen());
    r.v->saveState (saved);
    CHECK_FALSE (saved.getChildWithName ("Frozen").isValid());   // the processor's store keeps it

    EqRig back;
    back.v->loadState (saved);
    CHECK (back.v->curvesMode() == LinearView::CurvesLR);
    CHECK (back.v->curveButtonForTest (LinearView::CurvesLR).getToggleState());

    // An L/R curve isn't drawn over one curve: it waits for its mode.
    auto storedNames = [&r]
    {
        juce::StringArray s;
        for (const auto& i : r.v->legendForTest()) if (i.dashed) s.add (i.name);
        return s;
    };
    CHECK (storedNames() == juce::StringArray { "Curve 1" });
    r.v->selectCurvesForTest (LinearView::CurvesOne);
    CHECK (storedNames().isEmpty());
    CHECK (r.v->hasFrozen());   // still kept
    r.v->selectCurvesForTest (LinearView::CurvesLR);
    CHECK (storedNames() == juce::StringArray { "Curve 1" });
}

TEST_CASE ("EQ curve in Scope: the tab asks how it shapes the frequencies, with its controls in the window's look (#107)")
{
    using L = scope::ControlsLookAndFeel;
    ScopeRig r;
    auto& f = r.frame();
    f.tabForTest (PostTabIds::TabLinear).onClick();
    CHECK (f.headlineText().question.startsWith ("TEST"));
    CHECK (f.headlineText().question.endsWith ("How does it shape the frequencies?"));

    auto& v = f.contentForTest().linearView();
    REQUIRE (v.isVisible());
    v.fillForTest (48000.0, 32768);

    // The FFT sizes (three) and the curves (four, by level the last, #62):
    // two segmented groups, joined, at the segment height.
    for (int i = 0; i < 4; ++i)
        for (auto* b : { &v.sizeButtonForTest (juce::jmin (i, 2)), &v.curveButtonForTest (i) })
        {
            const int last = b == &v.curveButtonForTest (i) ? 3 : 2;
            CAPTURE (b->getButtonText());
            CHECK (L::kindOf (*b) == L::Kind::Segment);
            CHECK (b->getHeight() == tk::size::segmentHeight);
            CHECK (b->isConnectedOnLeft()  == (juce::jmin (i, last) > 0));
            CHECK (b->isConnectedOnRight() == (juce::jmin (i, last) < last));
            CHECK (dynamic_cast<L*> (&b->getLookAndFeel()) != nullptr);
            juce::GlyphArrangement ga;
            ga.addLineOfText (b->getLookAndFeel().getTextButtonFont (*b, b->getHeight()), b->getButtonText(), 0.0f, 0.0f);
            CHECK ((float) b->getWidth() - 16.0f >= std::ceil (ga.getBoundingBox (0, -1, true).getWidth()));   // drawButtonText's 8 px each side
        }
    // The chosen segment fills with selection.segment, the rest with the control colour.
    auto fillOf = [] (juce::Component& c) { return c.createComponentSnapshot (c.getLocalBounds()).getPixelAt (5, 5).getARGB(); };
    CHECK (fillOf (v.curveButtonForTest (LinearView::CurvesOne)) == tk::colour::selection::segment);
    CHECK (fillOf (v.curveButtonForTest (LinearView::CurvesLR))  == tk::colour::surface::control);

    // Store: dashed while it offers; the slots' menu beside it, plain.
    CHECK (juce::String (ReferenceSlots::kDashedProperty) == juce::String (L::kDashed));
    auto& store = v.storeButtonForTest();
    CHECK (L::kindOf (store) == L::Kind::Dashed);
    auto fits = [] (juce::TextButton& b)
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (b.getLookAndFeel().getTextButtonFont (b, b.getHeight()), b.getButtonText(), 0.0f, 0.0f);
        CAPTURE (b.getButtonText());
        CHECK ((float) b.getWidth() - 16.0f >= std::ceil (ga.getBoundingBox (0, -1, true).getWidth()));
    };
    fits (store);
    CHECK (store.getHeight() == tk::size::controlHeight);
    v.clickStoreForTest();
    auto& stored = v.slotsForTest().slotsButtonForTest();
    CHECK (L::kindOf (stored) == L::Kind::Plain);
    fits (stored);
    CHECK (stored.getHeight() == tk::size::controlHeight);
    v.slotsForTest().choose (ReferenceSlots::kClearAll);

    // The theme, and none of 1.x's colours. Not kAccentPrimary: the theme's
    // post colour is the same cyan.
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    CHECK (countExact (img, juce::Colour (tk::colour::surface::plotWell)) > 50000);
    for (auto old : { PnsTheme::kBgDark, PnsTheme::kBgPanel, PnsTheme::kBorderSubtle, PnsTheme::kGridLine, PnsTheme::kWarn })
    {
        CAPTURE (old.toDisplayString (true));
        CHECK (countExact (img, old) == 0);
    }
}

TEST_CASE ("EQ curve in Scope: the row and both panels fit the smallest window (#107)")
{
    ScopeRig r;
    r.e->setSize (tk::size::windowMinW, tk::size::windowMinH);
    auto& f = r.frame();
    f.tabForTest (PostTabIds::TabLinear).onClick();
    auto& v = f.contentForTest().linearView();
    REQUIRE (v.isVisible());
    v.fillForTest (48000.0, 32768, LinearView::CurvesLR);
    v.setLatencyForTest (12345);
    v.setCrosstalkForTest (-40.0f, -41.0f);
    v.setCursorForTest ((int) v.magPlotRectForTest().getRight() - 4);
    v.createComponentSnapshot (v.getLocalBounds());
    // The delay note fits left of the controls, in the plot style's font.
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (scope::theme::plotStyle().legendFont, v.delayNoteForTest(), 0.0f, 0.0f);
        CHECK (8.0f + ga.getBoundingBox (0, -1, true).getWidth() <= (float) v.sizeButtonForTest (0).getX() - 10.0f);
    }
    // Every control inside the view, none on top of another.
    std::vector<juce::Rectangle<int>> boxes;
    for (int i = 0; i < 3; ++i) { boxes.push_back (v.sizeButtonForTest (i).getBounds()); boxes.push_back (v.curveButtonForTest (i).getBounds()); }
    boxes.push_back (v.curveButtonForTest (LinearView::CurvesLevels).getBounds());
    boxes.push_back (v.storeButtonForTest().getBounds());
    for (size_t i = 0; i < boxes.size(); ++i)
    {
        CHECK (v.getLocalBounds().contains (boxes[i]));
        for (size_t j = i + 1; j < boxes.size(); ++j)
            CHECK_FALSE (boxes[i].intersects (boxes[j]));
    }
    const auto mag = v.magPlotRectForTest(), ph = v.phasePlotRectForTest();
    CHECK (mag.getHeight() >= 80.0f);
    CHECK (ph.getHeight()  >= 30.0f);
    CHECK (mag.getBottom() < ph.getY());
    CHECK (ph.getBottom() <= (float) v.getHeight());
    for (const auto& b : boxes) CHECK ((float) b.getBottom() <= mag.getY());
}

TEST_CASE ("EQ curve: Store opens only when every curve has something trusted to keep (#107)")
{
    EqRig r;
    CHECK (r.v->storeEnabledForTest());
    r.v->setCoherenceForTest (0, 0, 1u << 20, 0.2f);   // noise everywhere: nothing to keep
    CHECK_FALSE (r.v->storeEnabledForTest());
    r.v->setCoherenceForTest (0, 600, 700, 0.85f);        // bright on the plot, but not what the headline judges by
    CHECK_FALSE (r.v->storeEnabledForTest());
    r.v->setCoherenceForTest (0, 600, 700, 0.95f);
    CHECK (r.v->storeEnabledForTest());
    CHECK (r.v->summary().text != "Measuring... keep playback running.");   // the verdict judges it too

    // Two curves: one solved and one not (a stereo measurement that solved nothing on R).
    EqRig two (LinearView::CurvesLR);
    CHECK (two.v->storeEnabledForTest());
    two.v->setCoherenceForTest (1, 0, 1u << 20, 0.0f);
    CHECK_FALSE (two.v->storeEnabledForTest());

    // Above the top the curve is judged to, a trusted bin doesn't count.
    EqRig high;
    high.v->setCoherenceForTest (0, 0, 1u << 20, 0.2f);
    high.v->setCoherenceForTest (0, 16300, 16385, 0.95f);   // 23.9 kHz and up at 48 kHz / 32k
    CHECK_FALSE (high.v->storeEnabledForTest());
}

TEST_CASE ("EQ curve: the readout trusts a bin as the line drawn there is, over its pixel column (#107)")
{
    EqRig r;
    const double f = 1000.0;
    const auto k = (size_t) std::lround (f * 32768 / 48000.0);
    // A bright column with one weak bin at the cursor: the line is bright, so it reads.
    r.v->setCoherenceForTest (0, k - 20, k + 21, 0.9f);
    r.v->setCoherenceForTest (0, k, k + 1, 0.3f);
    CHECK (r.v->readoutForTest (f, f * 0.99, f * 1.01)[1] != "level --- dB");
    // A faint column with one strong bin: faint, so it doesn't.
    r.v->setCoherenceForTest (0, k - 20, k + 21, 0.2f);
    r.v->setCoherenceForTest (0, k, k + 1, 0.95f);
    CHECK (r.v->readoutForTest (f, f * 0.99, f * 1.01)[1] == "level --- dB");
    // The delay's slope reads the bins either side: one strong bin between weak ones isn't enough.
    CHECK (r.v->readoutForTest (f)[3] == "delay --- ms");
}

TEST_CASE ("EQ curve: a stored curve keeps its coherence; a project's one frozen curve comes in as the first slot, with or without it (#107, #55)")
{
    EqRig r;
    r.v->clickStoreForTest();
    const auto c = r.p->references().slot (pns::refs::Tab::Eq, 0);
    REQUIRE (c.has_value());
    for (auto key : { "mag0", "phase0", "group0", "coh0" }) CHECK (c->get (key) != nullptr);
    CHECK ((int) c->settings["fftSize"] == 32768);

    // The 1.x/#107 shape: one Frozen child, the curve's coherence optional.
    auto frozenTree = [] (const pns::refs::Curve& from, bool coh)
    {
        juce::ValueTree v ("Linear"), fz ("Frozen"), cv ("Curve");
        v.setProperty ("curves", "One", nullptr);
        fz.setProperty ("fftSize", from.settings["fftSize"], nullptr);
        fz.setProperty ("sampleRate", from.settings["sampleRate"], nullptr);
        cv.setProperty ("mag",   pns::state::encodeFloats (*from.get ("mag0")),   nullptr);
        cv.setProperty ("phase", pns::state::encodeFloats (*from.get ("phase0")), nullptr);
        cv.setProperty ("group", pns::state::encodeFloats (*from.get ("group0")), nullptr);
        if (coh) cv.setProperty ("coh", pns::state::encodeFloats (*from.get ("coh0")), nullptr);
        fz.appendChild (cv, nullptr);
        v.appendChild (fz, nullptr);
        return v;
    };
    for (bool coh : { true, false })
    {
        CAPTURE (coh);
        EqRig back;
        back.p->references().allowLegacy (back.p->stateGeneration());   // as a version-1 state does
        back.v->loadState (frozenTree (*c, coh));
        REQUIRE (back.v->hasFrozen());
        const auto got = back.p->references().slot (pns::refs::Tab::Eq, 0);
        CHECK (got->name == "Frozen");
        CHECK ((got->get ("coh0") != nullptr) == coh);
        back.v->createComponentSnapshot (back.v->getLocalBounds());   // draws either way

        // Once: the editor reloading the same tree doesn't add it again.
        back.v->loadState (frozenTree (*c, coh));
        CHECK (back.p->references().count (pns::refs::Tab::Eq) == 1);
    }
    // Without a version-1 state behind it, a stray Frozen child is ignored.
    EqRig fresh;
    fresh.v->loadState (frozenTree (*c, true));
    CHECK_FALSE (fresh.v->hasFrozen());
}
