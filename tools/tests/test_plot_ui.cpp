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
    // The level panel's well, from 1.x's numbers: 8 px inset, 46 / 12 margins, controls row on top.
    CHECK (well.getX() == doctest::Approx (8.0f + 46.0f));
    CHECK (well.getRight() == doctest::Approx (1000.0f - 8.0f - 12.0f));
    const int midY = (int) well.getY() + 28 + 30;   // inside the 4-row box (under the legend, 60 high)
    {
        const float cx = 300.0f;                    // room on the right: box from cx+10, sized to its rows
        v.setCursorForTest ((int) cx);
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        CHECK (img.getPixelAt ((int) cx + 50, midY).getARGB() == tk::colour::surface::tooltip);
        CHECK (img.getPixelAt ((int) cx - 60,  midY).getARGB() != tk::colour::surface::tooltip);
        CHECK (img.getPixelAt ((int) cx, (int) well.getBottom() - 4).getARGB() == tk::colour::text::cursor);
    }
    {
        const float cx = well.getRight() - 20.0f;   // no room: box ends at cx-10
        v.setCursorForTest ((int) cx);
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        CHECK (img.getPixelAt ((int) cx - 50, midY).getARGB() == tk::colour::surface::tooltip);
        CHECK (img.getPixelAt ((int) cx + 12,  midY).getARGB() != tk::colour::surface::tooltip);
        CHECK (img.getPixelAt ((int) cx, (int) well.getBottom() - 4).getARGB() == tk::colour::text::cursor);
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

namespace
{
// A plain 1000 x 400 plot over 20 Hz - 20 kHz and -60 .. 0.
struct PathRig
{
    pns::plot::PlotStyle style = pns::plot::PlotStyle::classic();
    Plot p { style, pns::plot::PlotGeometry {}, { 0.0f, 0.0f, 1000.0f, 400.0f },
             pns::plot::Axis::frequency(), pns::plot::Axis::linear (-60.0, 0.0) };
};
int subPaths (const juce::Path& path)
{
    int n = 0;
    for (juce::Path::Iterator it (path); it.next();)
        if (it.elementType == juce::Path::Iterator::startNewSubPath) ++n;
    return n;
}
} // namespace

TEST_CASE ("Plot curve: low weight breaks the line; points outside the x axis are left out (#96)")
{
    PathRig rig;
    // 200 log-spaced points from 10 Hz to 30 kHz: some below and above the axis.
    const int n = 200;
    auto freq = [] (int i) { return 10.0 * std::pow (3000.0, (double) i / 199.0); };
    auto val  = [] (int)   { return -30.0; };
    auto weak = [&] (int i) { const double f = freq (i); return (f > 500.0 && f < 2000.0) ? 0.1 : 1.0; };

    const auto whole  = pns::plot::curvePath (rig.p, n, freq, val, weak, pns::plot::Reduce::Mean);
    const auto broken = pns::plot::curvePath (rig.p, n, freq, val, weak, pns::plot::Reduce::Mean, 0.5);
    CHECK (subPaths (whole) == 1);
    CHECK (subPaths (broken) == 2);
    const auto b = whole.getBounds();
    CHECK (b.getX() >= rig.p.x (20.0) - 0.5f);
    CHECK (b.getRight() <= rig.p.x (20000.0) + 0.5f);
    // The gap sits where the weak stretch is: one piece ends by 500 Hz, the other starts from 2 kHz.
    std::vector<juce::Rectangle<float>> pieces;
    {
        juce::Path cur;
        for (juce::Path::Iterator it (broken); it.next();)
        {
            if (it.elementType == juce::Path::Iterator::startNewSubPath)
            {
                if (! cur.isEmpty()) pieces.push_back (cur.getBounds());
                cur.clear();
                cur.startNewSubPath (it.x1, it.y1);
            }
            else if (it.elementType == juce::Path::Iterator::lineTo) cur.lineTo (it.x1, it.y1);
        }
        if (! cur.isEmpty()) pieces.push_back (cur.getBounds());
    }
    REQUIRE (pieces.size() == 2);
    CHECK (pieces[0].getRight() <= rig.p.x (500.0) + 1.0f);
    CHECK (pieces[0].getRight() >= rig.p.x (400.0));
    CHECK (pieces[1].getX() >= rig.p.x (2000.0) - 1.0f);
    CHECK (pieces[1].getX() <= rig.p.x (2500.0));
}

TEST_CASE ("Plot curve: phase takes a column's first value; level takes its mean (#96)")
{
    PathRig rig;
    // Four points inside one pixel column at 1 kHz: +170, -170, -170, -170 deg style values.
    const double vals[] = { -10.0, -50.0, -50.0, -50.0 };
    auto freq = [] (int i) { return 1000.0 * (1.0 + 1.0e-5 * i); };
    auto val  = [&] (int i) { return vals[i]; };
    auto one  = [] (int)   { return 1.0; };
    const auto first = pns::plot::curvePath (rig.p, 4, freq, val, one, pns::plot::Reduce::First);
    const auto mean  = pns::plot::curvePath (rig.p, 4, freq, val, one, pns::plot::Reduce::Mean);
    CHECK (first.getBounds().getY() == doctest::Approx (rig.p.y (-10.0)).epsilon (0.001));
    CHECK (mean.getBounds().getY()  == doctest::Approx (rig.p.y (-40.0)).epsilon (0.001));
}

TEST_CASE ("Plot fill: each stretch of a broken curve fills to the floor, the gap stays empty (#96)")
{
    PathRig rig;
    juce::Path path;
    path.startNewSubPath (rig.p.x (50.0),   rig.p.y (-20.0));
    path.lineTo          (rig.p.x (200.0),  rig.p.y (-20.0));
    path.startNewSubPath (rig.p.x (2000.0), rig.p.y (-20.0));
    path.lineTo          (rig.p.x (8000.0), rig.p.y (-20.0));
    juce::Image img (juce::Image::ARGB, 1000, 400, true);
    {
        juce::Graphics g (img);
        rig.p.fillUnder (g, path, juce::Colours::white, 1.0f);
    }
    const int yy = (int) rig.p.y (-40.0);
    CHECK (img.getPixelAt ((int) rig.p.x (100.0),  yy).getAlpha() == 255);
    CHECK (img.getPixelAt ((int) rig.p.x (600.0),  yy).getAlpha() == 0);     // the gap
    CHECK (img.getPixelAt ((int) rig.p.x (4000.0), yy).getAlpha() == 255);
    // The last stretch runs on to the right edge (a diagonal down to the floor, as 1.x's did).
    CHECK (img.getPixelAt ((int) rig.p.x (15000.0), (int) rig.p.rect().getBottom() - 2).getAlpha() == 255);
}

TEST_CASE ("Plot style: classic() is 1.x's look (#96)")
{
    const auto s = pns::plot::PlotStyle::classic();
    CHECK (s.background == PnsTheme::kBgDark);
    CHECK (s.well == PnsTheme::kBgPanel);
    CHECK (s.wellBorder == PnsTheme::kBorderSubtle);
    CHECK (s.grid == PnsTheme::kGridLine);
    CHECK (s.zeroLine == PnsTheme::kZeroLine);
    CHECK (s.tickLabel == PnsTheme::kGridLabel);
    CHECK (s.zeroLabel == PnsTheme::kTextSecondary);
    CHECK (s.pre == PnsTheme::kColorPre);
    CHECK (s.post == PnsTheme::kColorPost);
    CHECK (s.preAlpha == doctest::Approx (PnsTheme::kColorPreAlpha));
    CHECK (s.preStroke == 1.0f);
    CHECK (s.postStroke == 2.0f);
    CHECK (s.postFillAlpha == doctest::Approx (0.10f));
    CHECK (s.preFillAlpha == doctest::Approx (0.05f));
    CHECK (s.glow);
    CHECK (s.squareEdge);
    CHECK_FALSE (scope::theme::plotStyle().squareEdge);
    CHECK (s.tickFont.getHeight() == doctest::Approx (PnsTheme::fontLabel().getHeight()));
    // The LISTEN tabs' extras (#101)
    CHECK (s.preAverage  == PnsTheme::kColorPreAvg);
    CHECK (s.postAverage == PnsTheme::kColorPostAvg);
    CHECK (s.averageAlpha == doctest::Approx (0.75f));
    CHECK (s.gainChange  == PnsTheme::kColorGainRed);
    CHECK (s.ceiling     == PnsTheme::kClipLine);
    CHECK (s.warn        == PnsTheme::kWarn);
    CHECK (s.panel       == PnsTheme::kBgPanel.withAlpha (0.86f));      // PnsTheme::drawFrostedPanel
    CHECK (s.panelBorder == PnsTheme::kBorderSubtle.withAlpha (0.9f));
    CHECK (s.panelRadius == doctest::Approx ((float) PnsTheme::kCornerRadius));
    CHECK (s.panelText   == PnsTheme::kTextPrimary);                 // (#102)
    CHECK (s.chip        == PnsTheme::kBgDark.withAlpha (0.78f));
    CHECK (s.chipBorder  == PnsTheme::kBorderSubtle);
    CHECK (s.chipRadius  == doctest::Approx (8.0f));
    CHECK (s.highlight   == juce::Colours::white);
    CHECK (s.scrim       == PnsTheme::kBgDark);                      // each view lays it on at its own strength
    CHECK (s.readout       == PnsTheme::kBgWidget.withAlpha (0.85f));   // (#104)
    CHECK (s.readoutBorder == PnsTheme::kBorderSubtle);
    CHECK (s.threshold     == PnsTheme::kBorderActive);
    CHECK (s.valueFont.getHeight()   == doctest::Approx (PnsTheme::fontSized (16.0f, true).getHeight()));
    CHECK (s.valueFont.isBold());
    CHECK (s.messageFont.getHeight() == doctest::Approx (PnsTheme::fontPrimary().getHeight()));
    const pns::plot::PlotGeometry tone;   // the default geometry is Tone's
    CHECK (tone.marginL == 44.0f); CHECK (tone.marginR == 12.0f);
    CHECK (tone.marginT == 10.0f); CHECK (tone.marginB == 24.0f);
    CHECK (tone.dottedGrid);
}

TEST_CASE ("Plot style: Scope's Tone draws no 1.x curve colour: curves, legend, dots and border all follow the style (#96)")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    p.setRateAndBufferSizeDetails (48000.0, 512);   // Tone draws its curves only with a rate
    SpectrumView v (p);
    v.setSize (1000, 480);
    v.fillForTest();
    const auto style = scope::theme::plotStyle();
    v.setPlotStyle (style);
    static_cast<juce::Component&> (v).mouseMove (mouseAt (v, 500.0f, 200.0f));   // hairline and its dots on
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    int oldPre = 0, oldPost = 0, newPre = 0, newPost = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
        {
            const auto c = img.getPixelAt (x, y);
            oldPre  += c == PnsTheme::kColorPre  ? 1 : 0;
            oldPost += c == PnsTheme::kColorPost ? 1 : 0;
            newPre  += c == style.pre  ? 1 : 0;
            newPost += c == style.post ? 1 : 0;
        }
    // 1.x's Post cyan and the token's are one value; Pre is where they part.
    REQUIRE (PnsTheme::kColorPre != style.pre);
    CHECK (oldPre == 0);
    (void) oldPost;
    CHECK (newPre > 10);    // the legend swatch, at least
    CHECK (newPost > 10);
    // The hit test follows the plot: just inside the well's left edge hovers, just outside doesn't.
    static_cast<juce::Component&> (v).mouseMove (mouseAt (v, 44.0f + 1.0f, 200.0f));
    const auto in = v.createComponentSnapshot (v.getLocalBounds());
    static_cast<juce::Component&> (v).mouseMove (mouseAt (v, 44.0f - 2.0f, 200.0f));
    const auto out = v.createComponentSnapshot (v.getLocalBounds());
    int differ = 0;
    for (int y = 10; y < 456; ++y)
        differ += in.getPixelAt (45, y) != out.getPixelAt (45, y) ? 1 : 0;
    CHECK (differ > 50);   // the hairline is drawn only in the first
}

TEST_CASE ("Plot grid: with zeroLine off, a 0 tick is an ordinary grid line (1.x's transfer plot, #108)")
{
    auto s = pns::plot::PlotStyle::classic();
    s.well = juce::Colours::black;
    s.wellBorder = juce::Colours::transparentBlack;
    s.grid = juce::Colour (0xff00ff00);       // sentinels
    s.zeroLine = juce::Colour (0xffff0000);
    pns::plot::PlotGeometry geo;
    geo.dottedGrid = false;
    const std::vector<pns::plot::Tick> ticks { { -60.0, "-60" }, { -30.0, "-30" }, { 0.0, "0" } };

    for (const bool zeroLine : { true, false })
    {
        CAPTURE (zeroLine);
        geo.zeroLine = zeroLine;
        juce::Image img (juce::Image::ARGB, 400, 300, true);
        const pns::plot::Plot p (s, geo, { 0.0f, 0.0f, 400.0f, 300.0f },
                                 pns::plot::Axis::linear (-60.0, 0.0), pns::plot::Axis::linear (-60.0, 0.0));
        {
            juce::Graphics g (img);
            p.drawWell (g);
            p.drawYGrid (g, ticks);
        }
        const int x = (int) p.rect().getCentreX();
        auto at = [&] (double v) { return img.getPixelAt (x, juce::roundToInt (p.y (v))).getARGB(); };
        CHECK (at (-30.0) == s.grid.getARGB());
        CHECK (at (0.0) == (zeroLine ? s.zeroLine : s.grid).getARGB());
    }
}

TEST_CASE ("Plot (#55): each stored curve's dash pattern is its own, in the legend as on the plot")
{
    const auto style = scope::theme::plotStyle();
    // The on/off pattern along one dashed line, as a string of 0s and 1s.
    auto runOf = [&] (int dash)
    {
        juce::Image img (juce::Image::ARGB, 400, 60, true);
        const Plot p (style, pns::plot::PlotGeometry {}, { 0.0f, 0.0f, 400.0f, 60.0f },
                      pns::plot::Axis::linear (0.0, 1.0), pns::plot::Axis::linear (0.0, 1.0));
        {
            juce::Graphics g (img);
            juce::Path ref;
            ref.startNewSubPath (p.rect().getX(), p.y (0.5));
            ref.lineTo (p.rect().getRight(), p.y (0.5));
            p.strokeReference (g, ref, juce::Colours::white, dash);
        }
        juce::String bits;
        const int y = juce::roundToInt (Plot (style, pns::plot::PlotGeometry {}, { 0.0f, 0.0f, 400.0f, 60.0f },
                                              pns::plot::Axis::linear (0.0, 1.0), pns::plot::Axis::linear (0.0, 1.0)).y (0.5));
        for (int x = 60; x < 300; ++x) bits << (img.getPixelAt (x, y).getAlpha() > 128 ? '1' : '0');
        return bits;
    };
    juce::StringArray seen;
    for (int d = 0; d < pns::plot::kNumDashes; ++d)
    {
        const auto bits = runOf (d);
        CAPTURE (d);
        CHECK (bits.containsChar ('1'));
        CHECK (bits.containsChar ('0'));   // dashed, not solid
        CHECK_FALSE (seen.contains (bits));
        seen.add (bits);
    }
    CHECK (runOf (pns::plot::kNumDashes + 3) == runOf (pns::plot::kNumDashes - 1));   // past the last: the last
}

TEST_CASE ("Plot (#55): a stored curve's break stays open, whatever the dash pattern")
{
    const auto style = scope::theme::plotStyle();
    for (int dash = 0; dash < pns::plot::kNumDashes; ++dash)
    {
        CAPTURE (dash);
        juce::Image img (juce::Image::ARGB, 400, 60, true);
        const Plot p (style, pns::plot::PlotGeometry {}, { 0.0f, 0.0f, 400.0f, 60.0f },
                      pns::plot::Axis::linear (0.0, 1.0), pns::plot::Axis::linear (0.0, 1.0));
        const float y = p.y (0.5);
        {
            // Two runs on one line, a gap between them.
            juce::Path two;
            two.startNewSubPath (60.0f, y);  two.lineTo (150.0f, y);
            two.startNewSubPath (250.0f, y); two.lineTo (340.0f, y);
            juce::Graphics g (img);
            p.strokeReference (g, two, juce::Colours::white, dash);
        }
        int lit = 0;
        for (int x = 160; x < 240; ++x)
            for (int dy = -3; dy <= 3; ++dy)
                lit += img.getPixelAt (x, juce::roundToInt (y) + dy).getAlpha() > 0 ? 1 : 0;
        CHECK (lit == 0);
    }
}
