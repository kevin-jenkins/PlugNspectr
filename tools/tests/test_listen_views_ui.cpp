// The LISTEN tabs on the shared plot component: each draws everything from the
// PlotStyle it is given, so PlugNspectr Post keeps 1.x's look and Scope draws
// the Biltroy theme.

#include "doctest.h"
#include "Views/Plot.h"
#include "Views/SpectrumView.h"
#include "Views/DynamicsView.h"
#include "Views/StereoView.h"
#include "Views/NullView.h"
#include "well_edges.h"
#include "Theme/ScopePlotStyle.h"
#include "Views/ViewTheme.h"
#include "BiltroyThemeTokens.h"
#include "view_rig.h"
using scopetest::countExact;
using scopetest::countHue;

#include <cmath>
#include <memory>
#include <vector>

namespace
{
namespace tk = biltroy::theme;

juce::uint32 argb (juce::Colour c) { return c.getARGB(); }

struct ToneRig
{
    PostProcessor p;
    std::unique_ptr<SpectrumView> v;
    ToneRig()
    {
        p.prepareToPlay (scopetest::kSR, 512);
        p.setRateAndBufferSizeDetails (scopetest::kSR, 512);   // Tone draws its curves only with a rate
        v = std::make_unique<SpectrumView> (p);
        v->setSize (1000, 600);
        v->fillForTest();
        v->addPeakMarkersForTest();
    }
    juce::Image snap() { return v->createComponentSnapshot (v->getLocalBounds()); }
};

// Tone's legend panel, from its paint: top right under the controls row,
// 88 wide, one 13 px row per entry (Pre, Post, Pre Avg, Post Avg).
struct ToneLegend
{
    float left, top;
    explicit ToneLegend (int width)
        : left ((float) width - (float) ViewTheme::kPaddingMid - 88.0f),
          top ((float) (ViewTheme::kPaddingSmall + ViewTheme::kButtonHeight) + 8.0f) {}
    juce::Point<int> swatch (int row) const   // the middle of a row's 8 px swatch
    {
        return { (int) (left + (float) ViewTheme::kPaddingSmall + 4.0f),
                 (int) (top + (float) ViewTheme::kPaddingSmall + 13.0f * (float) row + 4.0f) };
    }
    juce::Point<int> blank() const { return { (int) (left + 84.0f), (int) (top + 9.0f) }; }   // panel, right of the labels
};
} // namespace

TEST_CASE ("Plot style: Scope takes the LISTEN tabs' extras from the theme tokens")
{
    const auto s = scope::theme::plotStyle();
    const auto& pal = tk::palette::standard;
    CHECK (s.preAverage.getARGB()  == pal.preAverage);
    CHECK (s.postAverage.getARGB() == pal.postAverage);
    CHECK (pal.postAverage != pal.post);   // "Post Avg" must not read as the live Post curve
    CHECK (s.gainChange.getARGB()  == pal.postAverage);   // a cut, paler than a boost's Post
    CHECK (s.averageAlpha == 1.0f);
    CHECK (s.ceiling.getARGB()     == pal.reference);
    CHECK (s.warn.getARGB()        == tk::colour::text::primary);   // not amber: amber only means the audio is replaced
    CHECK (s.panel.getARGB()       == tk::colour::surface::tooltip);
    CHECK (s.panelBorder.getARGB() == tk::colour::surface::hairline);
}

TEST_CASE ("Tone: the legend's panel and average swatches follow the plot style")
{
    ToneRig r;
    const ToneLegend legend (r.v->getWidth());

    SUBCASE ("the Biltroy theme by default")
    {
        const auto img = r.snap();
        CHECK (img.getPixelAt (legend.swatch (1).x, legend.swatch (1).y).getARGB() == tk::palette::standard.post);
        CHECK (img.getPixelAt (legend.swatch (2).x, legend.swatch (2).y).getARGB() == tk::palette::standard.preAverage);
        CHECK (img.getPixelAt (legend.swatch (3).x, legend.swatch (3).y).getARGB() == tk::palette::standard.postAverage);
        CHECK (img.getPixelAt (legend.blank().x, legend.blank().y).getARGB() == tk::colour::surface::tooltip);
    }
    SUBCASE ("a style given it")
    {
        auto s = scope::theme::plotStyle();   // sentinels
        s.post = juce::Colour (0xff10e020u); s.preAverage = juce::Colour (0xffe01090u);
        s.postAverage = juce::Colour (0xff2040f0u); s.panel = juce::Colour (0xff303132u);
        r.v->setPlotStyle (s);
        const auto img = r.snap();
        CHECK (img.getPixelAt (legend.swatch (1).x, legend.swatch (1).y).getARGB() == s.post.getARGB());
        CHECK (img.getPixelAt (legend.swatch (2).x, legend.swatch (2).y).getARGB() == s.preAverage.getARGB());
        CHECK (img.getPixelAt (legend.swatch (3).x, legend.swatch (3).y).getARGB() == s.postAverage.getARGB());
        CHECK (img.getPixelAt (legend.blank().x, legend.blank().y).getARGB() == s.panel.getARGB());
    }
}

TEST_CASE ("Tone: averages, peak pills, the cut pill and both panels draw in the style's fields")
{
    // Each field gets a colour nothing else uses, drawn opaque, so every pixel
    // in it was painted from that field: a view that went back to a 1.x
    // constant for any of them would leave its count at zero.
    ToneRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour preAvg (0xFFFF00FFu), postAvg (0xFF00FF00u), cut (0xFFFF0000u),
                       panel (0xFF0000FFu), border (0xFFFFFF00u);
    style.preAverage = preAvg; style.postAverage = postAvg; style.gainChange = cut;
    style.panel = panel; style.panelBorder = border; style.averageAlpha = 1.0f;
    r.v->setPlotStyle (style);

    auto count = [] (const juce::Image& img, juce::Colour c)
    {
        int n = 0;
        for (int y = 0; y < img.getHeight(); ++y)
            for (int x = 0; x < img.getWidth(); ++x)
                n += img.getPixelAt (x, y) == c ? 1 : 0;
        return n;
    };
    const auto still = r.snap();
    CHECK (count (still, preAvg) > 600);     // the line across the plot, not just its 8x8 swatch
    CHECK (count (still, postAvg) > 900);    // its line, and the two markers' stems, dots and pills
    const int legendPanel = count (still, panel);
    CHECK (legendPanel > 3000);              // the legend

    // Hover across the plot until the readout's change pill shows a cut.
    int cutPixels = 0, readoutPanel = 0;
    for (float x = 100.0f; x < 980.0f && cutPixels == 0; x += 10.0f)
    {
        const juce::Point<float> at { x, 300.0f };
        static_cast<juce::Component&> (*r.v).mouseMove (
            juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(),
                              juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                              juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                              juce::MouseInputSource::defaultTiltY, r.v.get(), r.v.get(), juce::Time::getCurrentTime(),
                              at, juce::Time::getCurrentTime(), 1, false));
        const auto img = r.snap();
        cutPixels    = count (img, cut);
        readoutPanel = count (img, panel) - legendPanel;
    }
    CHECK (cutPixels > 10);       // the cut pill's text and edge
    CHECK (readoutPanel > 1500);  // the readout's own panel
    // The edge is a 1 px antialiased stroke, so it never lands exactly: count its yellow.
    int edge = 0;
    for (int y = 0; y < still.getHeight(); ++y)
        for (int x = 0; x < still.getWidth(); ++x)
        {
            const auto c = still.getPixelAt (x, y);
            edge += (c.getRed() > c.getBlue() + 60 && c.getGreen() > c.getBlue() + 60) ? 1 : 0;
        }
    CHECK (edge > 100);
}


//==============================================================================
// Dynamics
namespace
{
struct DynRig
{
    PostProcessor p;
    std::unique_ptr<DynamicsView> v;   // ~4.6 MB of sample ring: not on the stack
    DynRig()
    {
        p.prepareToPlay (scopetest::kSR, 512);
        p.setRateAndBufferSizeDetails (scopetest::kSR, 512);
        v = std::make_unique<DynamicsView> (p);
        v->setSize (1000, 600);
        v->fillForTest();
    }
    juce::Image snap() { return v->createComponentSnapshot (v->getLocalBounds()); }
};

bool samePixels (const juce::Image& a, const juce::Image& b)
{
    if (a.getBounds() != b.getBounds()) return false;
    for (int y = 0; y < a.getHeight(); ++y)
        for (int x = 0; x < a.getWidth(); ++x)
            if (a.getPixelAt (x, y) != b.getPixelAt (x, y)) return false;
    return true;
}
} // namespace

TEST_CASE ("Dynamics: Start over flashes the chips for 200 ms of the view's clock")
{
    PostProcessor p;
    p.prepareToPlay (scopetest::kSR, 512);
    double nowMs = 1.0e6;
    auto v = std::make_unique<DynamicsView> (p, [&nowMs] { return nowMs; });
    v->setSize (1000, 600);
    v->fillForTest();
    auto snap = [&] { return v->createComponentSnapshot (v->getLocalBounds()); };
    const auto steady = snap();
    v->reset();
    v->fillForTest();
    CHECK_FALSE (samePixels (snap(), steady));   // flashing
    nowMs += 199.0;
    CHECK_FALSE (samePixels (snap(), steady));
    nowMs += 2.0;
    CHECK (samePixels (snap(), steady));         // over, on the clock alone
}

TEST_CASE ("Dynamics: the window, chips, ceiling, cut trace and empty-plot cover come from the plot style")
{
    // Each field gets a colour nothing else on the tab uses. A view that went
    // back to a 1.x constant for any of them would leave that count at zero.
    DynRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour window (0xFF006000u), chip (0xFF0000FFu), ceiling (0xFFFFFF00u),
                       cut (0xFFFF0000u), scrim (0xFFFF00FFu), chipBorder (0xFFFF8000u);
    style.background = window; style.chip = chip; style.chipBorder = chipBorder;
    style.ceiling = ceiling; style.gainChange = cut; style.scrim = scrim;
    r.v->setPlotStyle (style);

    const auto img = r.snap();
    CHECK (img.getPixelAt (2, 2) == window);
    CHECK (countExact (img, chip) > 4 * 100 * 30);   // four readout chips
    CHECK (countExact (img, chipBorder) > 4 * 200);  // their edges' straight runs
    CHECK (countExact (img, ceiling) > 2 * 800);     // both clip lines, at full scale
    CHECK (countHue (img, cut) > 5000);              // the cut lane's fill and trace, and "Cut now"
    const int uncovered = countHue (img, scrim);   // a few: red text antialiased on the blue chips

    r.v->setPreConnectedForTest (false);
    CHECK (countHue (r.snap(), scrim) > uncovered + 800 * 150);   // the cut lane, covered
}

TEST_CASE ("Plot style: Scope's readout chips and empty-plot cover are theme tokens")
{
    const auto s = scope::theme::plotStyle();
    CHECK (s.panelText.getARGB()  == tk::colour::text::primary);
    CHECK (s.chip.getARGB()       == tk::colour::surface::tooltip);
    CHECK (s.chipBorder.getARGB() == tk::colour::surface::hairline);
    CHECK (s.chipRadius == (float) tk::size::radiusWell);
    CHECK (s.highlight.getARGB()  == tk::palette::standard.post);   // not the chips' own text colour
    CHECK (s.highlight != s.panelText);
    CHECK (s.scrim.getARGB()      == tk::colour::surface::plotWell);
    CHECK (s.valueFont.getHeight() == doctest::Approx (scope::theme::font (tk::font::measure).getHeight()));
}

TEST_CASE ("Dynamics in Scope: wells, labels and chips are the theme's")
{
    DynRig r;
    r.v->setPlotStyle (scope::theme::plotStyle());
    const auto img = r.snap();
    CHECK (img.getPixelAt (2, 2).getARGB() == tk::colour::surface::window);
    // Inside the cut lane's well, below the deepest cut (-4 dB on a -6 dB lane): the plot well.
    const int laneBottom = 600 - 20;
    CHECK (img.getPixelAt (500, laneBottom - 3).getARGB() == tk::colour::surface::plotWell);
    // A readout chip, left of its text: the tooltip surface.
    CHECK (countExact (img, juce::Colour (tk::colour::surface::tooltip)) > 4 * 100 * 30);
    // No 1.x colour drawn opaque anywhere.
    for (auto old : { ViewTheme::kBgDark, ViewTheme::kBgPanel, ViewTheme::kClipLine, ViewTheme::kZeroLine,
                      ViewTheme::kBorderSubtle, ViewTheme::kColorGainRed })
        CHECK (countExact (img, old) == 0);
}

TEST_CASE ("Dynamics in Scope: nothing drawn past the rounded well")
{
    DynRig r;
    r.v->setPlotStyle (scope::theme::plotStyle());
    const auto img = r.snap();
    const juce::Colour window (tk::colour::surface::window), ceiling (tk::palette::standard.reference);
    // The level plot's well runs from y 20 to 312 (x 42 to 988), at full scale.
    CHECK (img.getPixelAt (500, 20)  == ceiling);   // the top clip line, inside
    CHECK (img.getPixelAt (500, 311) == ceiling);   // the bottom one, moved up inside
    CHECK (img.getPixelAt (500, 312) == window);    // nothing on the row below
    // The rounded corners stay the window, not a square end of a line or fill.
    for (auto c : { juce::Point<int> { 42, 20 }, juce::Point<int> { 987, 20 }, juce::Point<int> { 42, 311 }, juce::Point<int> { 987, 311 } })
        CHECK (img.getPixelAt (c.x, c.y) != ceiling);
}

//==============================================================================
// Stereo
namespace
{
struct StereoRig
{
    PostProcessor p;
    std::unique_ptr<StereoView> v;
    StereoRig()
    {
        p.prepareToPlay (scopetest::kSR, 512);
        p.setRateAndBufferSizeDetails (scopetest::kSR, 512);
        v = std::make_unique<StereoView> (p);
        v->setSize (1000, 600);
        v->fillForTest();
        v->setCursorForTest (300);
    }
    juce::Image snap() { return v->createComponentSnapshot (v->getLocalBounds()); }
};
} // namespace

TEST_CASE ("Stereo: update() feeds the goniometer Post and Pre, each from its own capture channels")
{
    PostProcessor p;
    p.prepareToPlay (scopetest::kSR, 512);
    StereoView v (p);
    // Post: left only. Pre: more left than right. One chunk, constant.
    using P = PostProcessor;
    constexpr int n = 64;
    CaptureChunk c;
    c.pre .setSize (P::kCaptureChannels, n);
    c.post.setSize (P::kCaptureChannels, n);
    c.pre.clear(); c.post.clear();
    for (int i = 0; i < n; ++i)
    {
        c.post.setSample (P::kCapL, i, 0.5f);
        c.pre .setSample (P::kCapL, i, 0.3f);
        c.pre .setSample (P::kCapR, i, 0.1f);
    }
    c.n = n; c.elapsed = n;
    v.consumeCapture (c);
    v.update();
    const auto& g = v.gonioForTest();
    constexpr float kRot = 0.70710678f;
    REQUIRE (g.fill() == n);
    CHECK (g.xPost()[0] == doctest::Approx (0.5f * kRot));   // left only: a diagonal
    CHECK (g.yPost()[0] == doctest::Approx (0.5f * kRot));
    CHECK (g.xPre()[0] == doctest::Approx (0.2f * kRot));     // left of centre: L - R
    CHECK (g.yPre()[0] == doctest::Approx (0.4f * kRot));
    CHECK (g.peak() == 0.5f);                                 // the gain follows Post
    // The queue is spent: a second update adds nothing.
    v.update();
    CHECK (g.fill() == n);
}

TEST_CASE ("Stereo: update() smooths each lane from its own measurement, Pre and Post")
{
    // Pre's right is minus half its left: correlation -1, width +9.5 dB.
    // Post's right is plus half: correlation +1, width -9.5 dB.
    PostProcessor p;
    p.prepareToPlay (scopetest::kSR, 512);
    StereoView v (p);
    constexpr int n = PostProcessor::kFftSize;
    std::vector<float> l ((size_t) n), half ((size_t) n), minusHalf ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        l[(size_t) i]         = 0.3f * (float) std::sin (2.0 * 3.14159265358979323846 * 1000.0 * i / scopetest::kSR);
        half[(size_t) i]      =  0.5f * l[(size_t) i];
        minusHalf[(size_t) i] = -0.5f * l[(size_t) i];
    }
    for (int b = 0; b < 40; ++b)
        p.injectStereoBlock (l.data(), minusHalf.data(), l.data(), half.data(), n);
    v.update();
    const int bin = juce::roundToInt (1000.0 * n / scopetest::kSR);
    const float wide = (float) (20.0 * std::log10 (3.0));
    CHECK (v.corrForTest (false, bin) < -0.9f);
    CHECK (v.corrForTest (true,  bin) >  0.9f);
    CHECK (v.widthForTest (false, bin) == doctest::Approx ( wide).epsilon (0.05));
    CHECK (v.widthForTest (true,  bin) == doctest::Approx (-wide).epsilon (0.05));
}

TEST_CASE ("Stereo: the readout box, warnings, zero line and mono cover come from the plot style")
{
    StereoRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour readout (0xFF0000FFu), edge (0xFFFF00FFu), threshold (0xFFFFFF00u),
                       warn (0xFFFF0000u), scrim (0xFF00FF00u);
    style.readout = readout; style.readoutBorder = edge; style.threshold = threshold;
    style.warn = warn; style.scrim = scrim;
    r.v->setPlotStyle (style);

    const auto img = r.snap();
    CHECK (countExact (img, readout) > 150 * 50);   // the readout table's box
    CHECK (countHue (img, edge) > 300);             // its edge
    CHECK (countExact (img, threshold) > 2 * 300);  // zero on both lanes
    // Post's phase and mono loss, past their limits: the values and the line
    // under the table that names the limits.
    const int warnPx = countHue (img, warn);
    CHECK (warnPx > 30);
    const int uncovered = countHue (img, scrim);

    // Not colour alone: each value past its limit has the limit in words
    // under it ("· below 0", "· below -3 dB"), so the warning colour covers
    // far more than two short numbers would.
    CHECK (warnPx > 250);

    r.v->setStereoSourceForTest (false);
    CHECK (countHue (r.snap(), scrim) > uncovered + 900 * 500);   // a mono track: everything covered
}

TEST_CASE ("Plot style: Scope's readout box and threshold line are theme tokens")
{
    const auto s = scope::theme::plotStyle();
    CHECK (s.readout.getARGB()       == tk::colour::surface::tooltip);
    CHECK (s.readoutBorder.getARGB() == tk::colour::surface::hairline);
    CHECK (s.threshold.getARGB()     == tk::colour::surface::zeroLine);
}

TEST_CASE ("Stereo in Scope: wells, cursor and readouts are the theme's")
{
    StereoRig r;
    r.v->setPlotStyle (scope::theme::plotStyle());
    const auto img = r.snap();
    CHECK (countExact (img, juce::Colour (tk::colour::surface::tooltip)) > 150 * 50);   // readouts and cursor box
    CHECK (countExact (img, juce::Colour (tk::colour::surface::plotWell)) > 100000);
    // (Not kAccentPrimary, which is Scope's Post cyan too, nor kGridLine, one
    // step off the well, which antialiased edges land on.)
    for (auto old : { ViewTheme::kBgPanel, ViewTheme::kBorderSubtle, ViewTheme::kBorderActive, ViewTheme::kWarn })
        CHECK (countExact (img, old) == 0);
}

TEST_CASE ("Stereo in Scope: the goniometer's diagonals stay inside its rounded well")
{
    StereoRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour grid (0xFFFF00FFu);
    style.grid = grid;
    r.v->setPlotStyle (style);
    const auto img = r.snap();
    // The goniometer is the square at the top of the right column; find its
    // well by colour and look at its four corner pixels.
    int x0 = 1000, y0 = 600, x1 = 0, y1 = 0;
    for (int y = 0; y < 300; ++y)
        for (int x = 745; x < 1000; ++x)   // right of the lanes
            if (img.getPixelAt (x, y) == juce::Colour (tk::colour::surface::plotWell))
            { x0 = juce::jmin (x0, x); y0 = juce::jmin (y0, y); x1 = juce::jmax (x1, x); y1 = juce::jmax (y1, y); }
    REQUIRE (x1 - x0 > 100);
    for (auto c : { juce::Point<int> { x0, y0 }, juce::Point<int> { x1, y0 }, juce::Point<int> { x0, y1 }, juce::Point<int> { x1, y1 } })
    {
        const auto px = img.getPixelAt (c.x, c.y);
        CHECK (! (px.getRed() > 0x80 && px.getBlue() > 0x80 && px.getGreen() < 0x60));   // no grid magenta in a corner
    }
}

TEST_CASE ("Stereo in Scope: lane gridlines stay inside the rounded wells; the scale tags are the axis labels' colour")
{
    StereoRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour grid (0xFFFF00FFu), tags (0xFF00FF00u);
    style.grid = grid; style.tickLabel = tags;
    r.v->setPlotStyle (style);
    const auto img = r.snap();
    // The upper lane's well: from its plot-well pixels left of the right column.
    int x0 = 1000, y0 = 600, x1 = 0, y1 = 0;
    for (int y = 0; y < 300; ++y)
        for (int x = 0; x < 740; ++x)
            if (img.getPixelAt (x, y) == juce::Colour (tk::colour::surface::plotWell))
            { x0 = juce::jmin (x0, x); y0 = juce::jmin (y0, y); x1 = juce::jmax (x1, x); y1 = juce::jmax (y1, y); }
    REQUIRE (x1 - x0 > 300);
    y0 = 24;   // the lane's top: 6 + 2 above it, then its 16 px title row (the caution tint hides the well colour there)
    // The outer gridlines sit 2 px inside the well's edge, where its 6 px
    // corners are still curving: the corner pixels of those rows stay clear.
    // (The well's bounding box starts one row above the first well-coloured
    // row in the middle, and the corner columns are its outermost ones.)
    for (int y : { y0 + 1, y0 + 2, y1 - 2, y1 - 1 })
        for (int x : { x0, x1 })
            CHECK (img.getPixelAt (x, y) != grid);
    // The SIDE tag, top left inside the well (the axis labels are left of it).
    int tag = 0;
    for (int y = y0; y < y0 + 16; ++y)
        for (int x = x0 + 4; x < x0 + 60; ++x)
        {
            const auto c = img.getPixelAt (x, y);
            tag += (c.getGreen() > 0x80 && c.getRed() < 0x60 && c.getBlue() < 0x60) ? 1 : 0;
        }
    CHECK (tag > 10);
}

//==============================================================================
// Null
namespace
{
struct NullRig
{
    PostProcessor p;
    std::unique_ptr<NullView> v;
    NullRig()
    {
        p.prepareToPlay (scopetest::kSR, 512);
        p.setRateAndBufferSizeDetails (scopetest::kSR, 512);
        v = std::make_unique<NullView> (p);
        v->setSize (1000, 600);
    }
    // A plugin that leaves the lows alone and changes the highs: the
    // difference climbs from -70 dB to -20 dB above 1 kHz.
    void fill()
    {
        scope::NullEngine::Result r;
        r.frames = 40; r.signalPresent = true; r.sampleRate = scopetest::kSR;
        r.nullDepthDb = -32.0;
        r.relativeDb.resize ((size_t) scope::NullEngine::kNumBins);
        for (size_t k = 0; k < r.relativeDb.size(); ++k)
        {
            const double f = (double) k * scopetest::kSR / scope::NullEngine::kFftSize;
            r.relativeDb[k] = (float) (f < 1000.0 ? -70.0 : -70.0 + 50.0 * std::log10 (f / 1000.0) / 1.3);
        }
        v->setResultForTest (r);
        v->setCursorForTest (600);
    }
    juce::Image snap() { return v->createComponentSnapshot (v->getLocalBounds()); }
};
} // namespace

TEST_CASE ("Null: the window, well, grid, trace, cursor and empty message come from the plot style")
{
    NullRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour window (0xFF006000u), well (0xFF000080u), grid (0xFF808000u),
                       post (0xFFFF0000u), cursorBox (0xFF00FFFFu), message (0xFFFF00FFu);
    style.background = window; style.well = well; style.wellBorder = well; style.grid = grid;
    style.post = post; style.cursorBox = cursorBox; style.legendText = message;
    r.v->setPlotStyle (style);

    // Nothing measured yet: the message, in the style's text colour.
    const auto empty = r.snap();
    CHECK (empty.getPixelAt (2, 2) == window);
    CHECK (countExact (empty, well) > 500 * 300);
    CHECK (countExact (empty, grid) > 1000);
    CHECK (countHue (empty, message) > 100);

    r.fill();
    const auto img = r.snap();
    CHECK (countHue (img, post) > 400);          // the difference trace, and the cursor's dot
    CHECK (countExact (img, cursorBox) > 2000);  // the cursor's readout
}

TEST_CASE ("Null in Scope: the theme's well and cursor, no 1.x colour")
{
    NullRig r;
    r.v->setPlotStyle (scope::theme::plotStyle());
    r.fill();
    const auto img = r.snap();
    CHECK (img.getPixelAt (2, 2).getARGB() == tk::colour::surface::window);
    CHECK (countExact (img, juce::Colour (tk::colour::surface::plotWell)) > 300000);
    CHECK (countExact (img, juce::Colour (tk::colour::surface::tooltip)) > 2000);   // cursor box
    for (auto old : { ViewTheme::kBgDark, ViewTheme::kBgPanel, ViewTheme::kZeroLine, ViewTheme::kBorderSubtle })
        CHECK (countExact (img, old) == 0);
}

TEST_CASE ("Null in Scope: the grid stays inside the rounded well")
{
    NullRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour grid (0xFFFF00FFu);
    style.grid = grid;
    r.v->setPlotStyle (style);
    const auto img = r.snap();
    int x0 = 1000, y0 = 600, x1 = 0, y1 = 0;
    for (int y = 0; y < 600; ++y)
        for (int x = 0; x < 1000; ++x)
            if (img.getPixelAt (x, y) == juce::Colour (tk::colour::surface::plotWell))
            { x0 = juce::jmin (x0, x); y0 = juce::jmin (y0, y); x1 = juce::jmax (x1, x); y1 = juce::jmax (y1, y); }
    REQUIRE (x1 - x0 > 500);
    // The well ends at y 572 (600 - 8 padding - 20 for the labels): the -150 dB
    // line on that edge moves one row up into it, and nothing lies on the edge.
    CHECK (img.getPixelAt (500, 571) == grid);
    CHECK (img.getPixelAt (500, 572) != grid);
    for (auto c : { juce::Point<int> { x0, y0 }, juce::Point<int> { x1, y0 }, juce::Point<int> { x0, y1 }, juce::Point<int> { x1, y1 } })
        CHECK (img.getPixelAt (c.x, c.y) != grid);   // the 20 Hz and 20 kHz lines stop short of the corners
}

TEST_CASE ("Null in Scope: the edges: 20 kHz line, a null at the floor and a cursor at the right edge are drawn inside the well")
{
    // At 1000 x 600 the well runs from x 52 to 980 (exclusive) and ends at y 572.
    NullRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour grid (0xFFFF00FFu), post (0xFFFF0000u), line (0xFF00FF00u);
    style.grid = grid; style.post = post; style.cursorLine = line;
    r.v->setPlotStyle (style);
    r.fill();
    {
        // A perfect null: every bin far below the floor.
        scope::NullEngine::Result res;
        res.frames = 40; res.signalPresent = true; res.sampleRate = scopetest::kSR; res.nullDepthDb = -200.0;
        res.relativeDb.assign ((size_t) scope::NullEngine::kNumBins, -200.0f);
        r.v->setResultForTest (res);
    }
    // The 20 kHz line is the well's last column, not its clipped edge.
    {
        const auto noCursorThere = r.snap();   // fill() put the cursor mid-plot
        CHECK (noCursorThere.getPixelAt (979, 300) == grid);
        CHECK (noCursorThere.getPixelAt (980, 300) != grid);
    }
    r.v->setCursorForTest (995);   // past the right edge: held on it
    const auto img = r.snap();
    auto isPost = [&] (int x, int y) { const auto c = img.getPixelAt (x, y); return c.getRed() > 0xC0 && c.getGreen() < 0x60 && c.getBlue() < 0x60; };

    // The trace lies whole on the floor: its 2 px stroke fills the last two
    // rows inside the well, and nothing of it reaches the edge row.
    for (int x : { 100, 300, 500, 700, 900 })
    {
        CHECK (isPost (x, 570));
        CHECK (isPost (x, 571));
        CHECK_FALSE (isPost (x, 572));
    }
    // The cursor, held at the right edge, draws its line there (over the
    // 20 kHz line) and its dot on the trace; its readout flips left, whole.
    CHECK (img.getPixelAt (979, 400) == line);
    // The dot is drawn whole, its centre its radius inside the floor
    // (y 569): the rounded corner doesn't cut it.
    for (int x : { 977, 979, 981 })
        CHECK (isPost (x, 569));
    CHECK (isPost (979, 567));
    CHECK (isPost (979, 571));
    CHECK (countExact (img, juce::Colour (tk::colour::surface::tooltip)) > 2000);

    // Mid-plot the same: the dot's top (y 567) clears the 2 px trace below it.
    r.v->setCursorForTest (500);
    const auto mid = r.snap();
    CHECK (mid.getPixelAt (500, 567).getRed() > 0xC0);
    CHECK (mid.getPixelAt (500, 567).getGreen() < 0x60);
}

TEST_CASE ("Null: the -150 dB and 20 Hz labels at the bottom-left corner don't overlap")
{
    // "-150" ends 4 px left of the well (x 52) and "20" starts at it: the
    // columns between, beside the floor, hold no label ink.
    {
        auto style = scope::theme::plotStyle();
        const juce::Colour window (0xFF102030u), label (0xFFFFFF00u);
        style.background = window; style.tickLabel = label;
        NullRig r;
        r.v->setPlotStyle (style);
        const auto img = r.snap();
        int ink = 0, labelInk = 0;
        for (int y = 560; y < 590; ++y)
        {
            for (int x = 49; x <= 50; ++x)
                ink += img.getPixelAt (x, y) != window ? 1 : 0;
            for (int x = 40; x < 49; ++x)   // "-150" itself, so the check sees the label at all
                labelInk += img.getPixelAt (x, y) != window ? 1 : 0;
        }
        CHECK (labelInk > 5);
        CHECK (ink == 0);
    }
}

TEST_CASE ("Tone in Scope: the 20 kHz gridline and the hairline at the right edge sit on the well's last column, nothing of the grid outside it")
{
    namespace we = welledge;
    ToneRig r;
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
    CHECK (we::rowsIn (plain, b.x1, b, rad, we::hue (grid)) > h / 4);   // 20 kHz on the last column
    CHECK (we::outside (plain, b, style.wellRadius, we::hue (grid)) == 0);

    // Tone's own hairline (in Post's colour), locked on the right edge.
    r.v->setCursorForTest ((float) b.x1 + 1.0f);
    const auto img = r.snap();
    const auto postHue = we::hue (style.post);
    CHECK (we::rowsIn (img, b.x1, b, rad, postHue) > h / 2);
    int beyond = 0;
    for (int y = b.y0; y <= b.y1; ++y) beyond += postHue (img.getPixelAt (b.x1 + 1, y)) ? 1 : 0;
    CHECK (beyond < 30);   // only the readout's dots, drawn whole
}

TEST_CASE ("Stereo in Scope: the lanes' value grid is the plot's, its ends on the well's edges")
{
    namespace we = welledge;
    StereoRig r;
    auto style = scope::theme::plotStyle();
    const juce::Colour grid (0xFFFF00FFu);
    style.grid = grid;
    r.v->setPlotStyle (style);
    r.v->setCursorForTest (-1);
    const auto img = r.snap();
    auto b = we::find (img, juce::Colour (tk::colour::surface::plotWell), { 0, 0, 740, 300 });
    b.y0 = 24;   // the lane's top (the caution tint hides the well colour there)
    REQUIRE (b.valid());
    INFO ("well " << b.x0 << "," << b.y0 << " to " << b.x1 << "," << b.y1);
    // The width lane runs 10 dB at the top to -40 dB at the bottom: the plot
    // puts those ticks on the well's first and last rows (as every tab's
    // grid), not a lane's own inset scale 2 px inside them.
    auto gridAcross = [&] (int y)
    {
        int n = 0;
        for (int x = b.x0; x <= b.x1; ++x) n += we::hue (grid) (img.getPixelAt (x, y)) ? 1 : 0;
        return n;
    };
    // The well's colour ends a row short at the bottom when the tick covers its last row.
    const int w = b.x1 - b.x0 + 1;
    CHECK (gridAcross (b.y0) > w / 2);
    CHECK (gridAcross (b.y1) + gridAcross (b.y1 + 1) > w / 2);
    CHECK (gridAcross (b.y0 + 2) < w / 10);
    CHECK (gridAcross (b.y1 - 2) < w / 10);
}

TEST_CASE ("Stereo in Scope: a right-edge cursor sits on the lane's last column, its dot whole")
{
    namespace we = welledge;
    StereoRig r;
    auto style = scope::theme::plotStyle();
    // Sentinels; Post (the cursor's dot, drawn whole over the edge) apart from the line's.
    const juce::Colour grid (0xFFFF00FFu), line (0xFF00FFFFu);
    style.grid = grid; style.cursorLine = line; style.post = juce::Colour (0xFF0000FFu);
    style.pre = style.second = juce::Colour (0xFF808080u);   // Scope's Pre reads as cyan, its second as magenta
    r.v->setPlotStyle (style);
    const auto plain = r.snap();
    auto b = we::find (plain, juce::Colour (tk::colour::surface::plotWell), { 0, 0, 740, 300 });
    b.y0 = 24;   // the lane's top (the caution tint hides the well colour there)
    REQUIRE (b.valid());
    const int rad = (int) std::ceil (style.wellRadius), h = b.y1 - b.y0 + 1 - 2 * rad;
    INFO ("well " << b.x0 << "," << b.y0 << " to " << b.x1 << "," << b.y1);
    r.v->setCursorForTest (5000);   // past the right edge: held on it
    const auto img = r.snap();
    CHECK (we::rowsIn (img, b.x1, b, rad, we::hue (line)) > h / 2);
    // Nothing of the line you can see where the well doesn't reach: no line
    // pixel at an eighth's cover or more where, without the cursor, the view
    // shows its background. Judged on the drawn corner, not an ideal arc: the
    // rounded clip lets a trace (2% cover) through on the arc's last pixel,
    // where the well's fill rounds to nothing.
    const auto background = plain.getPixelAt (b.x1 + 3, (b.y0 + b.y1) / 2);
    constexpr juce::uint8 kSeen = 32;
    int past = 0;
    for (int y = b.y0 - 3; y <= b.y1 + 3; ++y)
        for (int x = b.x1 - rad; x <= b.x1 + 3; ++x)
        {
            const auto px = img.getPixelAt (x, y);
            past += we::hue (line) (px) && px.getAlpha() >= kSeen && plain.getPixelAt (x, y) == background ? 1 : 0;
        }
    CHECK (past == 0);
    // Its dot is drawn whole, over the lane's edge, not cut by the curves' clip.
    int dot = 0;
    for (int y = b.y0; y <= b.y1; ++y)
        for (int x = b.x1 + 1; x <= b.x1 + 2; ++x)
            dot += we::hue (style.post) (img.getPixelAt (x, y)) ? 1 : 0;
    CHECK (dot > 0);
}
