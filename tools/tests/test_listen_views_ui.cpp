// The LISTEN tabs on the shared plot component (kevin-jenkins/biltroy-bench-
// backlog#101 to #105): each draws everything from the PlotStyle it is given,
// so PlugNspectr Post keeps 1.x's look and Scope draws the Biltroy theme.

#include "doctest.h"
#include "Views/Plot.h"
#include "Views/SpectrumView.h"
#include "Theme/ScopePlotStyle.h"
#include "PlugNspectrTheme.h"
#include "BiltroyThemeTokens.h"

#include <memory>

namespace
{
namespace tk = biltroy::theme;

juce::uint32 argb (juce::Colour c) { return c.getARGB(); }

struct ToneRig
{
    PlugNspectrPostProcessor p;
    std::unique_ptr<SpectrumView> v;
    ToneRig()
    {
        p.prepareToPlay (48000.0, 512);
        p.setRateAndBufferSizeDetails (48000.0, 512);   // Tone draws its curves only with a rate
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
        : left ((float) width - (float) PnsTheme::kPaddingMid - 88.0f),
          top ((float) (PnsTheme::kPaddingSmall + PnsTheme::kButtonHeight) + 8.0f) {}
    juce::Point<int> swatch (int row) const   // the middle of a row's 8 px swatch
    {
        return { (int) (left + (float) PnsTheme::kPaddingSmall + 4.0f),
                 (int) (top + (float) PnsTheme::kPaddingSmall + 13.0f * (float) row + 4.0f) };
    }
    juce::Point<int> blank() const { return { (int) (left + 84.0f), (int) (top + 9.0f) }; }   // panel, right of the labels
};
} // namespace

TEST_CASE ("Plot style: Scope takes the LISTEN tabs' extras from the theme tokens (#101)")
{
    const auto s = scope::theme::plotStyle();
    const auto& pal = tk::palette::standard;
    CHECK (s.preAverage.getARGB()  == pal.preAverage);
    CHECK (s.postAverage.getARGB() == pal.postAverage);
    CHECK (pal.postAverage != pal.post);   // "Post Avg" must not read as the live Post curve
    CHECK (s.gainChange.getARGB()  == pal.postAverage);   // a cut, paler than a boost's Post
    CHECK (s.averageAlpha == 1.0f);
    CHECK (s.ceiling.getARGB()     == pal.reference);
    CHECK (s.warn.getARGB()        == tk::colour::accent::warning);
    CHECK (s.panel.getARGB()       == tk::colour::surface::tooltip);
    CHECK (s.panelBorder.getARGB() == tk::colour::surface::hairline);
}

TEST_CASE ("Tone: the legend's panel and average swatches follow the plot style (#101)")
{
    ToneRig r;
    const ToneLegend legend (r.v->getWidth());

    SUBCASE ("1.x's look in PlugNspectr Post")
    {
        const auto img = r.snap();
        CHECK (img.getPixelAt (legend.swatch (2).x, legend.swatch (2).y).getARGB() == argb (PnsTheme::kColorPreAvg));
        CHECK (img.getPixelAt (legend.swatch (3).x, legend.swatch (3).y).getARGB() == argb (PnsTheme::kColorPostAvg));
    }
    SUBCASE ("the Biltroy theme in Scope")
    {
        r.v->setPlotStyle (scope::theme::plotStyle());
        const auto img = r.snap();
        CHECK (img.getPixelAt (legend.swatch (1).x, legend.swatch (1).y).getARGB() == tk::palette::standard.post);
        CHECK (img.getPixelAt (legend.swatch (2).x, legend.swatch (2).y).getARGB() == tk::palette::standard.preAverage);
        CHECK (img.getPixelAt (legend.swatch (3).x, legend.swatch (3).y).getARGB() == tk::palette::standard.postAverage);
        CHECK (img.getPixelAt (legend.blank().x, legend.blank().y).getARGB() == tk::colour::surface::tooltip);
    }
}

TEST_CASE ("Tone: averages, peak pills, the cut pill and both panels draw in the style's fields (#101)")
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

