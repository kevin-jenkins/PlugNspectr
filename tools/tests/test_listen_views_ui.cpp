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

TEST_CASE ("Plot style: classic() keeps 1.x's colours for the LISTEN tabs' extras (#101)")
{
    const auto s = pns::plot::PlotStyle::classic();
    CHECK (argb (s.preAverage)  == argb (PnsTheme::kColorPreAvg));
    CHECK (argb (s.postAverage) == argb (PnsTheme::kColorPostAvg));
    CHECK (argb (s.gainChange)  == argb (PnsTheme::kColorGainRed));
    CHECK (argb (s.ceiling)     == argb (PnsTheme::kClipLine));
    CHECK (argb (s.warn)        == argb (PnsTheme::kWarn));
    // PnsTheme::drawFrostedPanel's fill, edge and corner
    CHECK (argb (s.panel)       == argb (PnsTheme::kBgPanel.withAlpha (0.86f)));
    CHECK (argb (s.panelBorder) == argb (PnsTheme::kBorderSubtle.withAlpha (0.9f)));
    CHECK (s.panelRadius == doctest::Approx ((float) PnsTheme::kCornerRadius));
}

TEST_CASE ("Plot style: Scope takes the LISTEN tabs' extras from the theme tokens (#101)")
{
    const auto s = scope::theme::plotStyle();
    const auto& pal = tk::palette::standard;
    CHECK (s.preAverage.getARGB()  == pal.reference);
    CHECK (s.postAverage.getARGB() == pal.post);
    CHECK (s.gainChange.getARGB()  == pal.post);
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
        CHECK (img.getPixelAt (legend.swatch (2).x, legend.swatch (2).y).getARGB() == tk::palette::standard.reference);
        CHECK (img.getPixelAt (legend.swatch (3).x, legend.swatch (3).y).getARGB() == tk::palette::standard.post);
        CHECK (img.getPixelAt (legend.blank().x, legend.blank().y).getARGB() == tk::colour::surface::tooltip);
    }
}

TEST_CASE ("Tone in Scope: no 1.x colour left in the averages, readout panel or pills (#101)")
{
    ToneRig r;
    const auto style = scope::theme::plotStyle();
    r.v->setPlotStyle (style);
    // Hover the plot, so the readout panel and its change pill are drawn too.
    static_cast<juce::Component&> (*r.v).mouseMove (
        juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), { 300.0f, 300.0f }, juce::ModifierKeys(),
                          juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                          juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                          juce::MouseInputSource::defaultTiltY, r.v.get(), r.v.get(), juce::Time::getCurrentTime(),
                          { 300.0f, 300.0f }, juce::Time::getCurrentTime(), 1, false));
    const auto img = r.snap();
    int old = 0, panel = 0, average = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
        {
            const auto c = img.getPixelAt (x, y).getARGB();
            old += (c == argb (PnsTheme::kColorPreAvg) || c == argb (PnsTheme::kColorPostAvg)
                    || c == argb (PnsTheme::kColorGainRed) || c == argb (PnsTheme::kBgPanel)) ? 1 : 0;
            panel   += c == tk::colour::surface::tooltip ? 1 : 0;
            average += c == tk::palette::standard.reference ? 1 : 0;
        }
    CHECK (old == 0);
    CHECK (panel > 2000);    // the legend and the readout, opaque
    CHECK (average > 20);    // the Pre average's swatch and line
}
