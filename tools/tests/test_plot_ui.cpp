// The shared plot component on screen (kevin-jenkins/biltroy-bench-backlog#96):
// the cursor's hover, lock and flipping box; legend and marks; and the style
// seam, Scope's theme in Scope and 1.x's look in PlugNspectr Post.

#include "doctest.h"
#include "Views/Plot.h"
#include "Views/LinearView.h"
#include "Views/SpectrumView.h"
#include "Theme/ScopePlotStyle.h"
#include "PlugNspectrTheme.h"
#include "BiltroyThemeTokens.h"

namespace
{
namespace tk = biltroy::theme;
using pns::plot::Plot;

juce::MouseEvent mouseAt (juce::Component& c, float x, float y)
{
    const juce::Point<float> p (x, y);
    return { juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys(),
             juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
             juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
             juce::MouseInputSource::defaultTiltY, &c, &c, juce::Time::getCurrentTime(), p,
             juce::Time::getCurrentTime(), 1, false };
}

struct LinearRig
{
    PlugNspectrPostProcessor p;
    std::unique_ptr<LinearView> v;
    LinearRig()
    {
        p.prepareToPlay (48000.0, 512);
        v = std::make_unique<LinearView> (p);
        v->setSize (1000, 600);
        v->fillForTest (48000.0, 32768);
    }
};
} // namespace

TEST_CASE ("Plot cursor: hover follows the mouse, a click locks it, a second click lets go (#96)")
{
    LinearRig r;
    auto& v = *r.v;
    const auto well = v.magPlotRectForTest();
    const float y = well.getCentreY();

    v.mouseMove (mouseAt (v, 400.0f, y));
    CHECK (v.cursorForTest().x == doctest::Approx (400.0f));
    CHECK_FALSE (v.cursorForTest().locked);

    v.mouseDown (mouseAt (v, 400.0f, y));
    CHECK (v.cursorForTest().locked);
    v.mouseMove (mouseAt (v, 600.0f, y));   // locked: stays put
    CHECK (v.cursorForTest().x == doctest::Approx (400.0f));
    v.mouseExit (mouseAt (v, 2000.0f, y));
    CHECK (v.cursorForTest().x == doctest::Approx (400.0f));

    v.mouseDown (mouseAt (v, 500.0f, y));   // a second click lets go
    CHECK_FALSE (v.cursorForTest().locked);
    v.mouseExit (mouseAt (v, 2000.0f, y));
    CHECK (v.cursorForTest().x < 0.0f);

    // Outside the well a click does nothing.
    v.mouseDown (mouseAt (v, 2.0f, y));
    CHECK_FALSE (v.cursorForTest().locked);
}

TEST_CASE ("Plot cursor: the readout box sits right of the line, and flips left near the edge (#96)")
{
    LinearRig r;
    auto& v = *r.v;
    v.setPlotStyle (scope::theme::plotStyle());   // an opaque box, so its colour reads exactly
    const auto well = v.magPlotRectForTest();
    for (float cx : { 300.0f, well.getRight() - 20.0f })
    {
        CAPTURE (cx);
        v.setCursorForTest ((int) cx);
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        const auto box = Plot::cursorBoxBounds (cx, well.getY() + 4.0f, 100.0f, 4, (float) v.getWidth() - 8.0f);
        if (cx < 500.0f) CHECK (box.getX() > cx);
        else             CHECK (box.getRight() < cx);
        CHECK (img.getPixelAt ((int) box.getRight() - 3, (int) box.getCentreY()).getARGB() == tk::colour::surface::tooltip);
        CHECK (img.getPixelAt ((int) cx, (int) well.getBottom() - 4).getARGB() == tk::colour::text::cursor);   // the hairline
    }
}

TEST_CASE ("Plot: legend at top right, dashed marks, the reference dashed (#96)")
{
    const auto style = scope::theme::plotStyle();
    juce::Image img (juce::Image::ARGB, 600, 300, true);
    const Plot p (style, pns::plot::PlotGeometry {}, { 0.0f, 0.0f, 600.0f, 300.0f },
                  pns::plot::Axis::frequency(), pns::plot::Axis::linear (-60.0, 0.0));
    {
        juce::Graphics g (img);   // flushed into the image when it goes
        p.drawWell (g);
        p.drawLegend (g, { { "Pre", style.pre }, { "Post", style.post } });
        p.drawMark (g, 1000.0, "threshold");
        juce::Path ref;
        ref.startNewSubPath (p.rect().getX(), p.y (-30.0));
        ref.lineTo (p.rect().getRight(), p.y (-30.0));
        p.strokeReference (g, ref);
    }

    // Legend: both swatches, in the right half and the top band of the well.
    auto findColour = [&] (juce::Colour c, juce::Rectangle<int> in)
    {
        for (int y = in.getY(); y < in.getBottom(); ++y)
            for (int x = in.getX(); x < in.getRight(); ++x)
                if (img.getPixelAt (x, y) == c) return true;
        return false;
    };
    const auto topRight = p.rect().toNearestInt().withTrimmedLeft ((int) p.rect().getWidth() / 2).withHeight (24);
    CHECK (findColour (style.post, topRight));
    CHECK (findColour (style.pre,  topRight));

    // Mark: on at some heights, off at others (dashed), at 1 kHz.
    const int mx = juce::roundToInt (p.x (1000.0));
    int on = 0, off = 0;
    for (int y = (int) p.rect().getY() + 30; y < (int) p.rect().getBottom() - 4; ++y)
        (img.getPixelAt (mx, y).getBrightness() > style.well.getBrightness() + 0.1f ? on : off)++;
    CHECK (on > 10);
    CHECK (off > 10);

    // Reference: dashed too.
    const int ry = juce::roundToInt (p.y (-30.0));
    int ron = 0, roff = 0;
    for (int x = (int) p.rect().getX() + 2; x < (int) p.rect().getRight() - 2; ++x)
        (img.getPixelAt (x, ry).getBrightness() > style.well.getBrightness() + 0.1f ? ron : roff)++;
    CHECK (ron > 20);
    CHECK (roff > 20);
}

TEST_CASE ("Plot style: Tone and EQ curve draw in 1.x's look by default and in the Biltroy theme when given it (#96)")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    const auto scopeStyle = scope::theme::plotStyle();
    auto wellPixel = [] (juce::Component& c, juce::Rectangle<float> well)
    {
        const auto img = c.createComponentSnapshot (c.getLocalBounds());
        return img.getPixelAt ((int) well.getX() + 10, (int) well.getY() + 3).getARGB();
    };
    {
        SpectrumView v (p);
        v.setSize (1000, 480);
        const juce::Rectangle<float> well (44.0f, 10.0f, 1000.0f - 56.0f, 480.0f - 34.0f);
        CHECK (wellPixel (v, well) == PnsTheme::kBgPanel.getARGB());
        CHECK (v.createComponentSnapshot (v.getLocalBounds()).getPixelAt (1, 1).getARGB() == PnsTheme::kBgDark.getARGB());
        v.setPlotStyle (scopeStyle);
        CHECK (wellPixel (v, well) == tk::colour::surface::plotWell);
        CHECK (v.createComponentSnapshot (v.getLocalBounds()).getPixelAt (1, 1).getARGB() == tk::colour::surface::window);
    }
    {
        LinearView v (p);
        v.setSize (1000, 600);
        CHECK (wellPixel (v, v.magPlotRectForTest()) == PnsTheme::kBgPanel.getARGB());
        CHECK (v.createComponentSnapshot (v.getLocalBounds()).getPixelAt (1, v.getHeight() - 2).getARGB() == PnsTheme::kBgDark.getARGB());
        v.setPlotStyle (scopeStyle);
        CHECK (wellPixel (v, v.magPlotRectForTest()) == tk::colour::surface::plotWell);
        CHECK (v.createComponentSnapshot (v.getLocalBounds()).getPixelAt (1, v.getHeight() - 2).getARGB() == tk::colour::surface::window);
    }
}
