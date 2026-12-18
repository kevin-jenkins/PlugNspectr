// Curves clamped to an axis's end are drawn whole, inside the rounded well,
// as the Compression tab's gain curve on its 0 dB floor already is. The cases:
// the EQ curve's level at its top and phase at ±180°, the Waveform at full
// scale, and Spectrum's curves and averages along the floor, corners too.

#include "doctest.h"
#include "helpers.h"
#include "well_edges.h"
#include "Post/PostProcessor.h"
#include "Theme/ScopePlotStyle.h"
#include "Views/LinearView.h"
#include "Views/OscilloscopeView.h"
#include "Views/SpectrumView.h"

#include <memory>

namespace
{
using P = PostProcessor;
namespace we = welledge;

std::unique_ptr<P> processor()
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (scopetest::kSR, scopetest::kBlk);
    p->prepareToPlay (scopetest::kSR, scopetest::kBlk);
    return p;
}

// Pixels of row y across [x0, x0 + w) where `is` holds.
int row (const juce::Image& img, int y, int x0, int w, const we::Is& is)
{
    int n = 0;
    for (int x = x0; x < x0 + w; ++x) n += is (img.getPixelAt (x, y)) ? 1 : 0;
    return n;
}

// kHidePre: fillFlatForTest puts Pre on the same floor as Post, and Pre's line
// (1.6 px, inside the well as Post's 2.4) is drawn over Post's: it covered
// Post's edge row and most of the next. What showed of Post was one row at
// about 40%, just over the colour threshold or not, with the renderer
// (Direct2D on a GPU, or on WARP on a hosted runner). With Pre's line hidden,
// Post's stroke is checked on its own whole rows.

// A curve run along the well's top (or bottom) edge, `width` thick: nothing of
// it past the edge, and its whole stroke inside, on the edge row and the one in.
void alongEdge (const juce::Image& img, juce::Rectangle<float> r, bool top, float width, const we::Is& is)
{
    const int x0 = (int) r.getX() + 24, w = (int) r.getWidth() / 3;
    const int edge = top ? (int) r.getY() : (int) r.getBottom() - 1, in = top ? edge + 1 : edge - 1;
    for (int k = 1; k <= 3; ++k)
        CHECK (row (img, top ? edge - k : edge + k, x0, w, is) == 0);   // nothing outside
    if (width >= 2.0f)
    {
        // Two whole rows of it within the last few inside the edge (a grid
        // line may be drawn on the edge row itself).
        int whole = 0;
        for (int k = 0; k < 4; ++k) whole += row (img, top ? edge + k : edge - k, x0, w, is) > w / 2 ? 1 : 0;
        CHECK (whole >= 2);
    }
    else
    {
        CHECK (row (img, edge, x0, w, is) > w / 2);
        CHECK (row (img, in, x0, w, is) > 0);   // its second half
    }
}
} // namespace

TEST_CASE ("Plot edges: the EQ curve's level at its top and phase at ±180° run inside the well, whole")
{
    auto p = processor();
    LinearView v (*p);
    auto s = scope::theme::plotStyle();
    s.post = juce::Colour (0xff10e020);   // a sentinel nothing else draws
    s.glow = false;
    v.setPlotStyle (s);
    v.setSize (1100, 640);
    v.fillForTest (scopetest::kSR, 4096);
    const auto green = we::hue (s.post);

    for (const bool top : { true, false })
    {
        v.setFlatForTest (top ? 40.0f : -90.0f, top ? 180.0f : -180.0f);
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        for (const auto r : { v.magPlotRectForTest(), v.phasePlotRectForTest() })
        {
            alongEdge (img, r, top, 1.5f, green);
            CHECK (we::outside (img, we::fromRect (r), s.wellRadius, green) == 0);   // the corners too
        }
        // The cursor's dots on those curves are drawn whole, inside.
        const auto mag = v.magPlotRectForTest();
        const int cx = (int) mag.getCentreX();
        v.setCursorForTest (cx);
        const auto dots = v.createComponentSnapshot (v.getLocalBounds());
        for (const auto r : { mag, v.phasePlotRectForTest() })
        {
            const int y0 = top ? (int) r.getY() - 5 : (int) r.getBottom();
            int out = 0;
            for (int y = y0; y < y0 + 5; ++y) out += row (dots, y, cx - 8, 16, green);
            CHECK (out == 0);
        }
        v.setCursorForTest (-1);
    }
}

TEST_CASE ("Plot edges: a Waveform trace at full scale runs inside the well, whole")
{
    auto p = processor();
    OscilloscopeView v (*p);
    auto s = scope::theme::plotStyle();
    s.pre  = juce::Colour (0xff2040f0);
    s.post = juce::Colour (0xff10e020);
    s.preAlpha = 1.0f;
    s.glow = false;
    v.setPlotStyle (s);
    v.setSize (944, 400);
    REQUIRE (s.postStroke >= 2.0f);
    // Over full scale for the first half of the window, under it after.
    const int n = (int) (scopetest::kSR * v.windowMs() / 1000.0);
    std::vector<float> x ((size_t) n);
    for (int i = 0; i < n; ++i) x[(size_t) i] = i < n / 2 ? 1.5f : -1.5f;
    v.setSnapshotForTest (x, x);
    const auto r = v.plotRectForTest();
    REQUIRE (v.yForTest (1.0f) == doctest::Approx (r.getY()));   // full scale is the well's top
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    const auto green = we::hue (s.post);
    const int x0 = (int) r.getX() + 24, w = (int) r.getWidth() / 3;
    CHECK (row (img, (int) r.getY(), x0, w, green) > w / 2);
    CHECK (row (img, (int) r.getY() + 1, x0, w, green) > w / 2);   // the stroke whole, not half
    for (int k = 1; k <= 3; ++k) CHECK (row (img, (int) r.getY() - k, x0, w, green) == 0);
    const int bx = (int) r.getRight() - 24 - w, bottom = (int) r.getBottom() - 1;
    CHECK (row (img, bottom, bx, w, green) > w / 2);
    CHECK (row (img, bottom - 1, bx, w, green) > w / 2);
    CHECK (we::outside (img, we::fromRect (r), s.wellRadius, green) == 0);
}

TEST_CASE ("Plot edges: Spectrum's curves and averages on the floor run inside the well, corners too")
{
    auto p = processor();
    SpectrumView v (*p);
    auto s = scope::theme::plotStyle();
    s.post        = juce::Colour (0xff10e020);
    s.postAverage = juce::Colour (0xffe01090);
    s.postFillAlpha = s.preFillAlpha = 0.0f;
    s.preAlpha = 0.0f;   // see kHidePre
    s.glow = false;
    v.setPlotStyle (s);
    v.setSize (1100, 520);
    v.fillFlatForTest (1.0e-9f);       // -180 dB: on the -90 dB floor
    const auto r = v.plotRectForTest();
    const int x0 = (int) r.getX() + 24, w = (int) r.getWidth() / 3, bottom = (int) r.getBottom() - 1;

    v.optionsForTest().select (1, 0);   // the live curves alone first
    auto img = v.createComponentSnapshot (v.getLocalBounds());
    alongEdge (img, r, false, s.postStroke, we::hue (s.post));
    CHECK (we::outside (img, we::fromRect (r), s.wellRadius, we::hue (s.post)) == 0);

    s.preAlpha = 1.0f;                  // the averages over both lines, as drawn
    v.setPlotStyle (s);
    v.optionsForTest().select (1, 1);   // Long-term average: on, drawn over them
    img = v.createComponentSnapshot (v.getLocalBounds());
    CHECK (we::outside (img, we::fromRect (r), s.wellRadius, we::hue (s.postAverage)) == 0);
    CHECK (row (img, bottom + 1, x0, w, we::hue (s.postAverage)) == 0);
    CHECK (row (img, bottom - 1, x0, w, we::hue (s.postAverage)) > 0);
}

TEST_CASE ("Plot edges: zoomed onto the edge the data sits on, a curve is still drawn whole")
{
    SUBCASE ("Spectrum zoomed onto its floor, in silence")
    {
        auto p = processor();
        SpectrumView v (*p);
        auto s = scope::theme::plotStyle();
        s.post = juce::Colour (0xff10e020);
        s.postFillAlpha = s.preFillAlpha = 0.0f;
        s.preAlpha = 0.0f;   // see kHidePre
        s.glow = false;
        v.setPlotStyle (s);
        v.setSize (1100, 520);
        v.optionsForTest().select (1, 0);
        v.fillFlatForTest (1.0e-9f);
        v.zoomForTest().setY (std::make_pair (-90.0, -60.0));   // a band dragged down to the floor
        const auto r = v.plotRectForTest();
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        alongEdge (img, r, false, s.postStroke, we::hue (s.post));
    }
    SUBCASE ("EQ curve's phase zoomed onto ±180°")
    {
        auto p = processor();
        LinearView v (*p);
        auto s = scope::theme::plotStyle();
        s.post = juce::Colour (0xff10e020);
        s.glow = false;
        v.setPlotStyle (s);
        v.setSize (1100, 640);
        v.fillForTest (scopetest::kSR, 4096);
        v.setFlatForTest (0.0f, 180.0f);
        v.zoomForTest (1).setY (std::make_pair (90.0, 180.0));
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        alongEdge (img, v.phasePlotRectForTest(), true, 1.5f, we::hue (s.post));
    }
    SUBCASE ("Waveform zoomed onto a hard clip's flat top")
    {
        auto p = processor();
        OscilloscopeView v (*p);
        auto s = scope::theme::plotStyle();
        s.pre = juce::Colour (0xff2040f0); s.post = juce::Colour (0xff10e020);
        s.preAlpha = 1.0f; s.glow = false;
        v.setPlotStyle (s);
        v.setSize (944, 400);
        const int n = (int) (scopetest::kSR * v.windowMs() / 1000.0);
        std::vector<float> x ((size_t) n);
        for (int i = 0; i < n; ++i) x[(size_t) i] = i < n / 2 ? 1.0f : -1.0f;   // exactly full scale
        v.setSnapshotForTest (x, x);
        v.zoomForTest().setY (std::make_pair (0.5, 1.0));
        const auto r = v.plotRectForTest();
        REQUIRE (v.yForTest (1.0f) == doctest::Approx (r.getY()));
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        alongEdge (img, r, true, s.postStroke, we::hue (s.post));
    }
}

TEST_CASE ("Plot edges: a stored EQ curve on an edge stays inside the well's corners")
{
    auto p = processor();
    LinearView v (*p);
    auto s = scope::theme::plotStyle();
    s.post      = juce::Colour (0xff10e020);
    s.reference = juce::Colour (0xff2040f0);
    s.glow = false;
    v.setPlotStyle (s);
    v.setSize (1100, 640);
    v.fillForTest (scopetest::kSR, 4096);
    v.setFlatForTest (-90.0f, -180.0f);   // a high-pass's floor, an inverted polarity
    v.clickStoreForTest();
    v.setFlatForTest (0.0f, 0.0f);        // live, mid-well
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    const auto blue = we::hue (s.reference);
    for (const auto r : { v.magPlotRectForTest(), v.phasePlotRectForTest() })
    {
        const int x0 = (int) r.getX() + 24, w = (int) r.getWidth() / 3, bottom = (int) r.getBottom() - 1;
        int drawn = 0;
        for (int k = 0; k < 3; ++k) drawn += row (img, bottom - k, x0, w, blue);
        CHECK (drawn > 0);   // the stored curve is there, on the floor
        CHECK (we::outside (img, we::fromRect (r), s.wellRadius, blue) == 0);
    }
}

TEST_CASE ("Plot edges: Spectrum's hairline dots on the floor are drawn inside the well")
{
    auto p = processor();
    SpectrumView v (*p);
    auto s = scope::theme::plotStyle();
    s.post = juce::Colour (0xff10e020);
    s.pre  = juce::Colour (0xff2040f0);
    s.preAlpha = 1.0f;
    s.postFillAlpha = s.preFillAlpha = 0.0f;
    s.glow = false;
    v.setPlotStyle (s);
    v.setSize (1100, 520);
    v.optionsForTest().select (1, 1);   // the dots mark the averages
    v.fillFlatForTest (1.0e-9f);
    const auto r = v.plotRectForTest();
    const int cx = (int) r.getCentreX();
    v.setCursorForTest ((float) cx);
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    int out = 0;
    for (int y = (int) r.getBottom(); y < (int) r.getBottom() + 6; ++y) out += row (img, y, cx - 8, 16, we::hue (s.post)) + row (img, y, cx - 8, 16, we::hue (s.pre));
    CHECK (out == 0);
}
