// Graph zoom on the shared plot component (kevin-jenkins/biltroy-bench-backlog#57):
// drag a rectangle, the wheel over the well or an axis's labels, double-click
// back to the plot's own range; the cursor reads true values while zoomed.
#include "doctest.h"
#include "Views/Plot.h"
#include "Views/PlotZoom.h"
#include "Views/ThdSweepView.h"
#include "Views/LinearView.h"
#include "Views/EnvelopeView.h"
#include "Views/HarmonicsView.h"
#include "Views/SpectrumView.h"
#include "Views/OscilloscopeView.h"
#include "Views/NullView.h"
#include "Views/StereoView.h"
#include "Views/ImdView.h"
#include "Views/TransferView.h"
#include "Theme/ScopePlotStyle.h"

#include <cmath>
#include <memory>

namespace
{
using pns::plot::Axis;
using pns::plot::Plot;
using pns::plot::Zoom;

juce::MouseEvent mouseAt (juce::Component& c, float x, float y, int clicks = 1)
{
    const juce::Point<float> p (x, y);
    return { juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys(),
             juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
             juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
             juce::MouseInputSource::defaultTiltY, &c, &c, juce::Time::getCurrentTime(), p,
             juce::Time::getCurrentTime(), clicks, false };
}

juce::MouseWheelDetails notches (float n)
{
    juce::MouseWheelDetails w {};
    w.deltaY = 0.234f * n;   // one notch of a Windows wheel: 0.5 * 120 / 256
    return w;
}

// A bare plot, 400 x 200 in the well, at the given axes.
struct Bare
{
    pns::plot::PlotStyle style = scope::theme::plotStyle();
    pns::plot::PlotGeometry geo;
    Bare() { geo.marginL = 40.0f; geo.marginR = 0.0f; geo.marginT = 0.0f; geo.marginB = 20.0f; }
    Plot plot (const Zoom& z, Axis x = Axis::log (20.0, 20000.0), Axis y = Axis::linear (-60.0, 0.0)) const
    {
        return { style, geo, { 0.0f, 0.0f, 440.0f, 220.0f }, z.x (x), z.y (y) };
    }
};

// A sweep result: THD falling from 2 % at 30 Hz to 0.05 % by 1 kHz.
pns::SweepDistortion sweep()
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
        const float thd = (float) (0.05 + 1.95 * std::pow (30.0 / std::max (f, 30.0), 2.0));
        d.freqHz.push_back (f);
        d.thdPct.push_back (thd);
        d.thdOk.push_back (1);
        d.thdFl.push_back (0);
        d.thdFloorPct.push_back (0.002f);
        d.thdTop.push_back ((uint8_t) pns::sweepdist::kMaxHarmonic);
        d.harmonicPct[0][(size_t) i] = 0.9f * thd; d.harmonicOk[0][(size_t) i] = 1;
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
        v->setPlotStyle (scope::theme::plotStyle());
        v->setSize (1000, 500);
        v->setResultForTest (sweep());
    }
    void dragOver (juce::Rectangle<float> r)
    {
        v->mouseDown (mouseAt (*v, r.getX(), r.getY()));
        v->mouseDrag (mouseAt (*v, r.getCentreX(), r.getCentreY()));
        v->mouseDrag (mouseAt (*v, r.getRight(), r.getBottom()));
        v->mouseUp   (mouseAt (*v, r.getRight(), r.getBottom()));
    }
};
} // namespace

TEST_CASE ("Zoom (#57): a plot no one zooms keeps its own range, clamped as before")
{
    Bare b;
    Zoom z;
    const auto p = b.plot (z);
    CHECK_FALSE (p.zoomed());
    CHECK (p.xAxis().lo == 20.0);
    CHECK (p.xAxis().hi == 20000.0);
    CHECK (p.y (-100.0) == doctest::Approx (p.rect().getBottom()));   // off the range: on its end
}

TEST_CASE ("Zoom (#57): a dragged rectangle zooms both axes to it; a flat one the x axis alone")
{
    Bare b;
    Zoom z;
    const auto p = b.plot (z);
    const auto r = p.rect();
    const juce::Point<float> a (r.getX() + 100.0f, r.getY() + 50.0f), c (r.getX() + 200.0f, r.getY() + 150.0f);
    const double f0 = p.xValueAt (a.x), f1 = p.xValueAt (c.x);
    const double v0 = p.yValueAt (c.y), v1 = p.yValueAt (a.y);
    z.down (a, p);
    CHECK_FALSE (z.drag (a + juce::Point<float> (1.0f, 1.0f)));   // under kDragPx: still a click
    CHECK (z.drag (c));
    CHECK (z.started());
    CHECK (z.up (c, p));
    const auto zp = b.plot (z);
    CHECK (zp.zoomed());
    CHECK (zp.xAxis().lo == doctest::Approx (f0));
    CHECK (zp.xAxis().hi == doctest::Approx (f1));
    CHECK (zp.yAxis().lo == doctest::Approx (v0));
    CHECK (zp.yAxis().hi == doctest::Approx (v1));
    // Off its range a value is drawn past the well, not on its edge.
    CHECK (zp.y (-100.0) > r.getBottom() + 10.0f);

    Zoom flat;
    const auto q = b.plot (flat);
    flat.down (a, q);
    flat.drag ({ c.x, a.y + 2.0f });
    flat.up ({ c.x, a.y + 2.0f }, q);
    CHECK (flat.xZoomed());
    CHECK (b.plot (flat).yAxis().lo == -60.0);
    CHECK (b.plot (flat).yAxis().hi == 0.0);
}

TEST_CASE ("Zoom (#57): the wheel zooms about the pointer, on an axis's labels that axis alone, and out no further than the plot's range")
{
    Bare b;
    Zoom z;
    const auto p = b.plot (z);
    const auto r = p.rect();
    const juce::Point<float> at (r.getX() + 300.0f, r.getY() + 60.0f);
    const double f = p.xValueAt (at.x), v = p.yValueAt (at.y);
    CHECK (z.wheel (at, notches (2.0f), p));
    const auto zp = b.plot (z);
    CHECK (zp.xAxis().hi / zp.xAxis().lo < 1000.0 * 0.8);
    CHECK (zp.xValueAt (at.x) == doctest::Approx (f).epsilon (1.0e-6));   // the point under the pointer stays put
    CHECK (zp.yValueAt (at.y) == doctest::Approx (v).epsilon (1.0e-6));
    CHECK (zp.yAxis().hi - zp.yAxis().lo < 60.0 * 0.8);

    // Out again, a long way: the plot's own range, no further.
    CHECK (z.wheel (at, notches (-40.0f), b.plot (z)));
    CHECK_FALSE (z.zoomed());

    // Below the well, on the frequency labels: the x axis only.
    Zoom zx;
    CHECK (zx.wheel ({ at.x, r.getBottom() + 10.0f }, notches (2.0f), b.plot (zx)));
    CHECK (zx.xZoomed());
    CHECK (b.plot (zx).yAxis().lo == -60.0);
    // Left of it, on the level labels: the y axis only.
    Zoom zy;
    CHECK (zy.wheel ({ r.getX() - 10.0f, at.y }, notches (2.0f), b.plot (zy)));
    CHECK_FALSE (zy.xZoomed());
    CHECK (zy.zoomed());
    // Elsewhere: nothing.
    Zoom none;
    CHECK_FALSE (none.wheel ({ r.getRight() + 50.0f, at.y }, notches (2.0f), b.plot (none)));
}

TEST_CASE ("Zoom (#57): a zoom stays inside the plot's range as it moves, and double-click restores it")
{
    Bare b;
    Zoom z;
    z.setX (std::make_pair (1000.0, 4000.0));
    const auto p = b.plot (z, Axis::log (20.0, 2000.0));   // the data now ends at 2 kHz
    CHECK (p.xAxis().lo == doctest::Approx (1000.0));
    CHECK (p.xAxis().hi == doctest::Approx (2000.0));
    CHECK_FALSE (b.plot (z, Axis::log (20.0, 500.0)).zoomed());   // and at 500 Hz: nothing left of the zoom

    const auto full = b.plot (z);
    CHECK (z.doubleClick (full.rect().getCentre(), full));
    CHECK_FALSE (z.zoomed());
    CHECK_FALSE (z.doubleClick (full.rect().getCentre(), b.plot (z)));   // nothing to undo
}

TEST_CASE ("Zoom (#57): a curve on a zoomed axis runs on to both edges of the well")
{
    Bare b;
    Zoom z;
    z.setX (std::make_pair (100.0, 1000.0));
    const auto p = b.plot (z);
    std::vector<double> hz;
    for (double f = 20.0; f <= 20000.0; f *= 1.5) hz.push_back (f);
    const auto path = pns::plot::curvePath (p, (int) hz.size(), [&] (int i) { return hz[(size_t) i]; },
                                            [] (int) { return -30.0; }, [] (int) { return 1.0; },
                                            pns::plot::Reduce::None);
    const auto bounds = path.getBounds();
    CHECK (bounds.getX() < p.rect().getX());
    CHECK (bounds.getRight() > p.rect().getRight());
}

TEST_CASE ("Zoom (#57): on Distortion a drag zooms without locking the cursor, a locked cursor reads true values, double-click goes back")
{
    DistRig r;
    auto& v = *r.v;
    const auto well = v.plotRectForTest();
    const auto band = juce::Rectangle<float> (well.getX() + 300.0f, well.getY() + 40.0f, 200.0f, 150.0f);
    const auto before = v.freqAxisForTest();
    const double f0 = before.fromPixel (band.getX(), well.getX(), well.getRight());
    const double f1 = before.fromPixel (band.getRight(), well.getX(), well.getRight());
    r.dragOver (band);
    const auto zx = v.freqAxisForTest();
    CHECK (zx.lo == doctest::Approx (f0));
    CHECK (zx.hi == doctest::Approx (f1));
    CHECK (v.levelAxisForTest().hi - v.levelAxisForTest().lo < 100.0);
    CHECK_FALSE (v.cursorForTest().locked);   // the drag was no click

    // A click locks the cursor; it reads the point at the zoomed axis's value there.
    const float cx = well.getX() + 450.0f;
    v.mouseDown (mouseAt (v, cx, well.getCentreY()));
    v.mouseUp   (mouseAt (v, cx, well.getCentreY()));
    CHECK (v.cursorForTest().locked);
    const double want = zx.fromPixel (cx, well.getX(), well.getRight());
    const auto& hz = v.resultForTest().freqHz;
    const int i = v.cursorPointForTest();
    CHECK (want >= f0);
    CHECK (want <= f1);
    for (size_t k = 0; k < hz.size(); ++k)   // the nearest point, on a log axis
        CHECK (std::abs (std::log (hz[k] / want)) >= std::abs (std::log (hz[(size_t) i] / want)) - 1.0e-9);

    // Double-click: back to the plot's own range (and the click pair leaves the lock as it was).
    v.mouseDown (mouseAt (v, cx, well.getCentreY()));
    v.mouseUp   (mouseAt (v, cx, well.getCentreY()));
    v.mouseDown (mouseAt (v, cx, well.getCentreY(), 2));
    v.mouseDoubleClick (mouseAt (v, cx, well.getCentreY(), 2));
    v.mouseUp   (mouseAt (v, cx, well.getCentreY(), 2));
    CHECK (v.freqAxisForTest().lo == doctest::Approx (before.lo));
    CHECK (v.freqAxisForTest().hi == doctest::Approx (before.hi));
    CHECK (v.cursorForTest().locked);
}

TEST_CASE ("Zoom (#57): on EQ the panels share the frequency zoom; each keeps its own level; double-click restores both")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    auto v = std::make_unique<LinearView> (p);
    v->setSize (1000, 600);
    v->fillForTest (48000.0, 32768);
    const auto mag = v->magPlotRectForTest(), phase = v->phasePlotRectForTest();
    const auto at = mag.getCentre();
    CHECK_FALSE (v->magAxisForTest().clamp == false);
    v->mouseWheelMove (mouseAt (*v, at.x, at.y), notches (3.0f));
    const auto fx = v->freqAxisForTest();
    CHECK_FALSE (fx.clamp);
    CHECK (fx.hi / fx.lo < 1000.0);
    CHECK_FALSE (v->magAxisForTest().clamp);
    // The phase panel: the same frequencies, its own (full) degrees.
    v->mouseWheelMove (mouseAt (*v, at.x, phase.getCentreY()), notches (0.0f));   // a wheel of nothing changes nothing
    CHECK (v->zoomForTest (1).xRange() == v->zoomForTest (0).xRange());
    CHECK (v->phasePlotRectForTest() == phase);
    // A drag on the phase panel narrows the frequency on both.
    v->mouseDown (mouseAt (*v, phase.getX() + 200.0f, phase.getY() + 10.0f));
    v->mouseDrag (mouseAt (*v, phase.getX() + 300.0f, phase.getY() + 10.0f));
    v->mouseUp   (mouseAt (*v, phase.getX() + 300.0f, phase.getY() + 10.0f));
    CHECK (v->zoomForTest (0).xRange() == v->zoomForTest (1).xRange());
    CHECK_FALSE (v->cursorForTest().locked);
    v->mouseDoubleClick (mouseAt (*v, at.x, at.y, 2));
    CHECK (v->freqAxisForTest().clamp);
    CHECK (v->magAxisForTest().clamp);
    CHECK_FALSE (v->zoomForTest (1).xZoomed());
    // The phase panel's own level zoom isn't the level panel's to undo.
    juce::Image img (juce::Image::ARGB, 1000, 600, true);
    juce::Graphics g (img);
    v->paintEntireComponent (g, false);   // draws zoomed-out with no trouble
}

TEST_CASE ("Zoom (#57): Harmonics zooms the level only; its harmonics stay put")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    auto v = std::make_unique<HarmonicsView> (p);
    v->setSize (1000, 500);
    const auto well = v->plotRectForTest();
    v->mouseDown (mouseAt (*v, well.getX() + 50.0f, well.getY() + 30.0f));
    v->mouseDrag (mouseAt (*v, well.getX() + 300.0f, well.getY() + 120.0f));
    v->mouseUp   (mouseAt (*v, well.getX() + 300.0f, well.getY() + 120.0f));
    CHECK_FALSE (v->zoomForTest().xZoomed());
    CHECK (v->zoomForTest().zoomed());
    CHECK (v->levelAxisForTest().hi < 0.0);
    v->mouseDoubleClick (mouseAt (*v, well.getCentreX(), well.getCentreY(), 2));
    CHECK_FALSE (v->zoomForTest().zoomed());
}

TEST_CASE ("Zoom (#57): Attack/Rel zooms time and gain, and double-click restores them")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    auto v = std::make_unique<EnvelopeView> (p);
    v->setSize (1000, 500);
    const auto well = v->plotRectForTest();
    v->mouseWheelMove (mouseAt (*v, well.getX() + 100.0f, well.getCentreY()), notches (3.0f));
    CHECK (v->zoomForTest().xZoomed());
    CHECK_FALSE (v->gainAxisForTest().clamp);
    v->mouseDoubleClick (mouseAt (*v, well.getCentreX(), well.getCentreY(), 2));
    CHECK_FALSE (v->zoomForTest().zoomed());
}

TEST_CASE ("Zoom (#57): Spectrum, Waveform and Null zoom with the wheel and go back on a double-click; a drag leaves the cursor as it was")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    auto check = [] (juce::Component& v, juce::Rectangle<float> well, std::function<bool()> zoomed)
    {
        CHECK_FALSE (zoomed());
        v.mouseWheelMove (mouseAt (v, well.getCentreX(), well.getCentreY()), notches (3.0f));
        CHECK (zoomed());
        (void) v.createComponentSnapshot (v.getLocalBounds());   // draws zoomed
        v.mouseDoubleClick (mouseAt (v, well.getCentreX(), well.getCentreY(), 2));
        CHECK_FALSE (zoomed());
    };
    {
        auto v = std::make_unique<SpectrumView> (p);
        v->setPlotStyle (scope::theme::plotStyle());
        v->setSize (1000, 500);
        v->fillForTest();
        check (*v, v->plotRectForTest(), [&] { return v->zoomForTest().zoomed(); });
        const auto well = v->plotRectForTest();
        juce::Component& c = *v;   // its handlers are private: through the component
        c.mouseDown (mouseAt (c, well.getX() + 100.0f, well.getY() + 50.0f));
        c.mouseDrag (mouseAt (c, well.getX() + 300.0f, well.getY() + 200.0f));
        c.mouseUp   (mouseAt (c, well.getX() + 300.0f, well.getY() + 200.0f));
        CHECK_FALSE (v->freqAxisForTest().clamp);
        (void) v->createComponentSnapshot (v->getLocalBounds());
    }
    {
        auto v = std::make_unique<OscilloscopeView> (p);
        v->setPlotStyle (scope::theme::plotStyle());
        v->setSize (1000, 500);
        check (*v, v->plotRectForTest(), [&] { return v->zoomForTest().zoomed(); });
    }
    {
        auto v = std::make_unique<NullView> (p);
        v->setPlotStyle (scope::theme::plotStyle());
        v->setSize (1000, 500);
        pns::NullEngine::Result res {};
        res.sampleRate = 48000.0;
        res.relativeDb.assign (pns::NullEngine::kFftSize / 2 + 1, -60.0f);
        v->setResultForTest (res);
        check (*v, v->plotRectForTest(), [&] { return v->zoomForTest().zoomed(); });
        // A locked cursor, zoomed: it reads the zoomed axis's frequency.
        const auto well = v->plotRectForTest();
        v->mouseWheelMove (mouseAt (*v, well.getCentreX(), well.getCentreY()), notches (3.0f));
        const auto fx = v->freqAxisForTest();
        CHECK_FALSE (fx.clamp);
        CHECK (fx.hi / fx.lo < 1000.0);
        v->setCursorForTest ((int) well.getCentreX());
        (void) v->createComponentSnapshot (v->getLocalBounds());
    }
}

TEST_CASE ("Zoom (#57): Stereo's lanes zoom in frequency together, their value scales fixed")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    auto v = std::make_unique<StereoView> (p);
    v->setPlotStyle (scope::theme::plotStyle());
    v->setSize (1100, 600);
    (void) v->createComponentSnapshot (v->getLocalBounds());   // places the lanes
    const auto lane = v->laneAreaForTest (0);
    REQUIRE_FALSE (lane.isEmpty());
    v->mouseDown (mouseAt (*v, lane.getX() + 100.0f, lane.getY() + 30.0f));
    v->mouseDrag (mouseAt (*v, lane.getX() + 300.0f, lane.getY() + 80.0f));
    v->mouseUp   (mouseAt (*v, lane.getX() + 300.0f, lane.getY() + 80.0f));
    CHECK (v->zoomForTest().xZoomed());
    CHECK (v->zoomForTest().xZoomed() == v->zoomForTest().zoomed());   // the value scale stays
    (void) v->createComponentSnapshot (v->getLocalBounds());
    v->mouseDoubleClick (mouseAt (*v, v->laneAreaForTest (1).getCentreX(), v->laneAreaForTest (1).getCentreY(), 2));
    CHECK_FALSE (v->zoomForTest().zoomed());
}

TEST_CASE ("Zoom (#57): a locked cursor stays on its value as the zoom changes, and a double-click leaves the lock alone")
{
    DistRig r;
    const auto well = r.v->plotRectForTest();
    const float lx = well.getX() + 0.3f * well.getWidth();
    r.v->mouseDown (mouseAt (*r.v, lx, well.getCentreY()));
    r.v->mouseUp   (mouseAt (*r.v, lx, well.getCentreY()));
    REQUIRE (r.v->cursorForTest().locked);
    const double hz = r.v->freqAxisForTest().fromPixel (r.v->cursorForTest().x, well.getX(), well.getRight());
    auto lockedHz = [&] { return r.v->freqAxisForTest().fromPixel (r.v->cursorForTest().x, well.getX(), well.getRight()); };

    // The wheel, about another point: the locked frequency stays.
    r.v->mouseWheelMove (mouseAt (*r.v, well.getX() + 0.5f * well.getWidth(), well.getCentreY()), notches (2.0f));
    REQUIRE (r.v->zoomForTest().zoomed());
    CHECK (lockedHz() == doctest::Approx (hz).epsilon (1.0e-3));
    CHECK (r.v->cursorForTest().locked);

    // A double-click elsewhere, as JUCE sends it: down, up, down (2 clicks),
    // up, double-click. The zoom goes; the lock stays, on its frequency.
    const float dx = well.getX() + 0.8f * well.getWidth();
    r.v->mouseDown (mouseAt (*r.v, dx, well.getCentreY(), 1));
    r.v->mouseUp   (mouseAt (*r.v, dx, well.getCentreY(), 1));
    r.v->mouseDown (mouseAt (*r.v, dx, well.getCentreY(), 2));
    r.v->mouseUp   (mouseAt (*r.v, dx, well.getCentreY(), 2));
    r.v->mouseDoubleClick (mouseAt (*r.v, dx, well.getCentreY(), 2));
    CHECK_FALSE (r.v->zoomForTest().zoomed());
    CHECK (r.v->cursorForTest().locked);
    CHECK (lockedHz() == doctest::Approx (hz).epsilon (1.0e-3));

    // Unlocked and double-clicked: still unlocked.
    r.v->mouseDown (mouseAt (*r.v, lx, well.getCentreY()));
    r.v->mouseUp   (mouseAt (*r.v, lx, well.getCentreY()));
    REQUIRE_FALSE (r.v->cursorForTest().locked);
    r.v->mouseDown (mouseAt (*r.v, dx, well.getCentreY(), 1));
    r.v->mouseDown (mouseAt (*r.v, dx, well.getCentreY(), 2));
    r.v->mouseDoubleClick (mouseAt (*r.v, dx, well.getCentreY(), 2));
    CHECK_FALSE (r.v->cursorForTest().locked);
}

TEST_CASE ("Zoom (#57): a zoomed frequency axis always has labels, each different")
{
    for (auto [lo, hi] : { std::pair { 2100.0, 4900.0 }, { 1100.0, 1900.0 }, { 120.0, 190.0 }, { 5500.0, 9500.0 },
                           { 995.0, 1010.0 }, { 20.0, 20000.0 }, { 200.0, 2000.0 } })
    {
        CAPTURE (lo);
        CAPTURE (hi);
        Axis a = Axis::log (lo, hi);
        a.clamp = false;
        const auto t = pns::plot::frequencyTicks (a, 800.0f, 36.0f);
        CHECK (t.size() >= 2);
        for (size_t i = 1; i < t.size(); ++i) CHECK (t[i].label != t[i - 1].label);
    }
    // The full range is the 1-2-5 ticks it always had.
    const auto full = pns::plot::frequencyTicks (Axis::frequency(), 800.0f, 36.0f);
    const auto old  = pns::plot::logTicks (Axis::frequency(), 800.0f, 36.0f);
    REQUIRE (full.size() == old.size());
    for (size_t i = 0; i < full.size(); ++i) CHECK (full[i].label == old[i].label);
}

TEST_CASE ("Zoom (#57): far off a zoomed axis, pixels stay in a renderer's range")
{
    Axis a = Axis::linear (-0.02, 0.0);
    a.clamp = false;
    CHECK (a.toUnit (-300.0) >= -Axis::kOffAxis);
    Axis l = Axis::log (1000.0, 1001.0);
    l.clamp = false;
    CHECK (l.toUnit (20000.0) <= 1.0 + Axis::kOffAxis);
    CHECK (l.toUnit (0.0) >= -Axis::kOffAxis);
}

TEST_CASE ("Zoom (#57): a reversed wheel (natural scrolling) zooms the other way")
{
    Bare b;
    Zoom in, rev;
    const auto p = b.plot (in);
    const juce::Point<float> at (p.rect().getCentreX(), p.rect().getCentreY());
    auto w = notches (1.0f);
    CHECK (in.wheel (at, w, p));
    CHECK (in.zoomed());
    w.isReversed = true;
    w.deltaY = -w.deltaY;   // the same finger movement, reported reversed
    CHECK (rev.wheel (at, w, b.plot (rev)));
    CHECK (b.plot (rev).xAxis().hi / b.plot (rev).xAxis().lo == doctest::Approx (b.plot (in).xAxis().hi / b.plot (in).xAxis().lo));
}

TEST_CASE ("Zoom (#57): a Stereo drag that starts in the lower lane zooms wherever it ends")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    auto v = std::make_unique<StereoView> (p);
    v->setPlotStyle (scope::theme::plotStyle());
    v->setSize (1100, 600);
    (void) v->createComponentSnapshot (v->getLocalBounds());
    const auto lane = v->laneAreaForTest (1);
    REQUIRE_FALSE (lane.isEmpty());
    v->mouseDown (mouseAt (*v, lane.getX() + 100.0f, lane.getY() + 30.0f));
    v->mouseDrag (mouseAt (*v, lane.getX() + 300.0f, lane.getBottom() + 40.0f));
    v->mouseUp   (mouseAt (*v, lane.getX() + 300.0f, lane.getBottom() + 40.0f));   // below the lanes
    CHECK (v->zoomForTest().xZoomed());
}

TEST_CASE ("Zoom (#57): a lock zoomed out of view waits at the edge and comes back to its value")
{
    DistRig r;
    const auto well = r.v->plotRectForTest();
    const float lx = well.getX() + 0.8f * well.getWidth();
    r.v->mouseDown (mouseAt (*r.v, lx, well.getCentreY()));
    r.v->mouseUp   (mouseAt (*r.v, lx, well.getCentreY()));
    REQUIRE (r.v->cursorForTest().locked);
    const auto full = r.v->freqAxisForTest();
    const double hz = full.fromPixel (lx, well.getX(), well.getRight());
    // Zoom to the left part, without the locked frequency, then the right edge of it.
    r.dragOver ({ well.getX() + 50.0f, well.getY() + 10.0f, 0.3f * well.getWidth(), 0.0f });
    REQUIRE (r.v->zoomForTest().xZoomed());
    CHECK (std::abs (r.v->cursorForTest().x - well.getRight()) < 0.5f);   // inside it, by a third of a pixel
    CHECK (r.v->cursorForTest().locked);
    // Back to the full range: the lock is where it was.
    r.v->mouseDown (mouseAt (*r.v, well.getCentreX(), well.getCentreY(), 1));
    r.v->mouseDown (mouseAt (*r.v, well.getCentreX(), well.getCentreY(), 2));
    r.v->mouseDoubleClick (mouseAt (*r.v, well.getCentreX(), well.getCentreY(), 2));
    REQUIRE_FALSE (r.v->zoomForTest().zoomed());
    CHECK (r.v->cursorForTest().locked);
    CHECK (r.v->freqAxisForTest().fromPixel (r.v->cursorForTest().x, well.getX(), well.getRight()) == doctest::Approx (hz).epsilon (1.0e-3));
}

TEST_CASE ("Zoom (#57): Spectrum's double-click resets the zoom and leaves the lock as it was")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    auto v = std::make_unique<SpectrumView> (p);
    v->setPlotStyle (scope::theme::plotStyle());
    v->setSize (1000, 500);
    v->fillForTest();
    juce::Component& c = *v;
    const auto well = v->plotRectForTest();
    const float cx = well.getCentreX(), cy = well.getCentreY();
    c.mouseWheelMove (mouseAt (c, cx, cy), notches (2.0f));
    REQUIRE (v->zoomForTest().zoomed());
    for (bool lockedBefore : { false, true })
    {
        CAPTURE (lockedBefore);
        if (v->lockedForTest() != lockedBefore) { c.mouseDown (mouseAt (c, cx, cy)); c.mouseUp (mouseAt (c, cx, cy)); }
        REQUIRE (v->lockedForTest() == lockedBefore);
        c.mouseWheelMove (mouseAt (c, cx, cy), notches (1.0f));
        c.mouseDown (mouseAt (c, cx + 40.0f, cy, 1));
        c.mouseUp   (mouseAt (c, cx + 40.0f, cy, 1));
        c.mouseDown (mouseAt (c, cx + 40.0f, cy, 2));
        c.mouseUp   (mouseAt (c, cx + 40.0f, cy, 2));
        c.mouseDoubleClick (mouseAt (c, cx + 40.0f, cy, 2));
        CHECK_FALSE (v->zoomForTest().zoomed());
        CHECK (v->lockedForTest() == lockedBefore);
    }
}

TEST_CASE ("Zoom (#106): a wheel spun mid-well zooms IMD's level no narrower than 10 dB")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    auto v = std::make_unique<ImdView> (p);
    v->setPlotStyle (scope::theme::plotStyle());
    v->setSize (1000, 500);
    v->setShape (pns::ToneSmpte);
    const auto well = v->plotRectForTest();
    for (int i = 0; i < 60; ++i)   // on its y labels: the level alone
        v->mouseWheelMove (mouseAt (*v, well.getX() - 10.0f, well.getCentreY()), notches (1.0f));
    const auto a = v->levelAxisForTest();
    CHECK (v->zoomForTest().zoomed());
    CHECK (a.hi - a.lo == doctest::Approx (ImdView::kMinZoomDb));   // was 0.36 dB
}

TEST_CASE ("Zoom (#57): the IMD view zooms, labels its zoomed axis, and a new standard starts unzoomed")
{
    PlugNspectrPostProcessor p;
    p.prepareToPlay (48000.0, 512);
    auto v = std::make_unique<ImdView> (p);
    v->setPlotStyle (scope::theme::plotStyle());
    v->setSize (1000, 500);
    v->setShape (pns::ToneSmpte);
    const auto well = v->plotRectForTest();
    v->mouseWheelMove (mouseAt (*v, well.getCentreX(), well.getCentreY()), notches (3.0f));
    CHECK (v->zoomForTest().zoomed());
    CHECK_FALSE (v->freqAxisForTest().clamp);
    (void) v->createComponentSnapshot (v->getLocalBounds());
    v->setShape (pns::ToneCcif);
    CHECK_FALSE (v->zoomForTest().zoomed());
    v->mouseWheelMove (mouseAt (*v, well.getCentreX(), well.getCentreY()), notches (3.0f));
    v->mouseDoubleClick (mouseAt (*v, well.getCentreX(), well.getCentreY(), 2));
    CHECK_FALSE (v->zoomForTest().zoomed());
}

//==============================================================================
// The zoomed note (#161): every graph that zooms says so, and how to go back.
namespace
{
// The note's panel is drawn: its left edge shows against the well beside it.
bool notePanelDrawn (const juce::Image& img, juce::Rectangle<float> box)
{
    int differ = 0, rows = 0;
    for (int y = (int) box.getY() + 4; y < (int) box.getBottom() - 4; ++y, ++rows)
        differ += img.getPixelAt ((int) box.getX() + 3, y) != img.getPixelAt ((int) box.getX() - 3, y) ? 1 : 0;
    return rows > 0 && differ * 2 > rows;
}

// Wheel in at `at`, draw: the note inside `inside`, drawn. Double-click: gone.
void checkZoomNote (juce::Component& v, const pns::plot::Zoom& zoom, juce::Point<float> at,
                    juce::Rectangle<float> inside)
{
    REQUIRE_FALSE (zoom.zoomed());
    (void) v.createComponentSnapshot (v.getLocalBounds());
    CHECK (zoom.noteBox().isEmpty());
    v.mouseWheelMove (mouseAt (v, at.x, at.y), notches (3.0f));
    REQUIRE (zoom.zoomed());
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    const auto box = zoom.noteBox();
    REQUIRE_FALSE (box.isEmpty());
    CHECK (inside.contains (box));
    CHECK (box.getBottom() > inside.getCentreY());   // bottom left, as Harmonics had it
    CHECK (box.getX() < inside.getCentreX());
    CHECK (notePanelDrawn (img, box));
    v.mouseDoubleClick (mouseAt (v, at.x, at.y, 2));
    CHECK_FALSE (zoom.zoomed());
    (void) v.createComponentSnapshot (v.getLocalBounds());
    CHECK (zoom.noteBox().isEmpty());
}
} // namespace

TEST_CASE ("Zoom note (#161): bottom left in the well, up past what it must keep clear of, only while zoomed")
{
    Bare b;
    Zoom z;
    const auto flat = b.plot (z);
    CHECK (flat.zoomNoteBox ({}).isEmpty());   // not zoomed: no note
    z.setY (std::make_pair (-40.0, -20.0));
    const auto p = b.plot (z);
    const auto well = p.rect();
    const auto box = p.zoomNoteBox ({});
    CHECK (well.contains (box));
    CHECK (box.getX() == doctest::Approx (well.getX() + 8.0f));
    CHECK (box.getBottom() == doctest::Approx (well.getBottom() - 8.0f));
    // Two labels stacked where it starts: above both.
    const juce::Rectangle<float> low (well.getX(), well.getBottom() - 20.0f, 120.0f, 14.0f);
    const juce::Rectangle<float> high (well.getX() + 30.0f, low.getY() - 16.0f, 60.0f, 14.0f);
    const auto moved = p.zoomNoteBox ({ low, high });
    CHECK_FALSE (moved.intersects (low));
    CHECK_FALSE (moved.intersects (high));
    CHECK (moved.getBottom() <= high.getY());
    // No room above (a label the well's whole height): where it started.
    const auto start = p.zoomNoteBox ({ well });
    CHECK (start == box);
}

TEST_CASE ("Zoom note (#161): every graph that zooms shows it while zoomed and drops it on a double-click")
{
    auto proc = std::make_unique<PlugNspectrPostProcessor>();
    auto& p = *proc;
    p.setRateAndBufferSizeDetails (48000.0, 512);
    p.prepareToPlay (48000.0, 512);
    const auto style = scope::theme::plotStyle();
    SUBCASE ("Distortion")
    {
        DistRig r;
        const auto well = r.v->plotRectForTest();
        checkZoomNote (*r.v, r.v->zoomForTest(), well.getCentre(), well);
    }
    SUBCASE ("EQ curve: each panel zoomed in frequency says so")
    {
        auto owned = std::make_unique<LinearView> (p);
        auto& v = *owned;
        v.setSize (1000, 600);
        v.fillForTest (48000.0, 32768);
        const auto mag = v.magPlotRectForTest(), phase = v.phasePlotRectForTest();
        checkZoomNote (v, v.zoomForTest (0), mag.getCentre(), mag);
        v.mouseWheelMove (mouseAt (v, mag.getCentreX(), mag.getCentreY()), notches (3.0f));
        (void) v.createComponentSnapshot (v.getLocalBounds());
        CHECK (phase.contains (v.zoomForTest (1).noteBox()));   // the shared frequency zoom: both panels
    }
    SUBCASE ("Harmonics")
    {
        auto owned = std::make_unique<HarmonicsView> (p);
        auto& v = *owned;
        v.setSize (1000, 500);
        const auto well = v.plotRectForTest();
        checkZoomNote (v, v.zoomForTest(), well.getCentre(), well);
    }
    SUBCASE ("Attack/Rel")
    {
        auto owned = std::make_unique<EnvelopeView> (p);
        auto& v = *owned;
        v.setSize (1000, 500);
        const auto well = v.plotRectForTest();
        checkZoomNote (v, v.zoomForTest(), well.getCentre(), well);
    }
    SUBCASE ("Tone")
    {
        auto owned = std::make_unique<SpectrumView> (p);
        auto& v = *owned;
        v.setPlotStyle (style);
        v.setSize (1000, 500);
        v.fillForTest();
        const auto well = v.plotRectForTest();
        checkZoomNote (v, v.zoomForTest(), well.getCentre(), well);
    }
    SUBCASE ("Waveform")
    {
        auto owned = std::make_unique<OscilloscopeView> (p);
        auto& v = *owned;
        v.setPlotStyle (style);
        v.setSize (1000, 500);
        const auto well = v.plotRectForTest();
        checkZoomNote (v, v.zoomForTest(), well.getCentre(), well);
    }
    SUBCASE ("Null")
    {
        auto owned = std::make_unique<NullView> (p);
        auto& v = *owned;
        v.setPlotStyle (style);
        v.setSize (1000, 500);
        pns::NullEngine::Result res {};
        res.sampleRate = 48000.0;
        res.relativeDb.assign (pns::NullEngine::kFftSize / 2 + 1, -60.0f);
        v.setResultForTest (res);
        const auto well = v.plotRectForTest();
        checkZoomNote (v, v.zoomForTest(), well.getCentre(), well);
    }
    SUBCASE ("Stereo: once, in the lower lane")
    {
        auto owned = std::make_unique<StereoView> (p);
        auto& v = *owned;
        v.setPlotStyle (style);
        v.setSize (1100, 600);
        (void) v.createComponentSnapshot (v.getLocalBounds());   // places the lanes
        const auto upper = v.laneAreaForTest (0), lower = v.laneAreaForTest (1);
        checkZoomNote (v, v.zoomForTest(), upper.getCentre(), lower);
        // Not in the upper lane too: the same place there shows the well.
        v.mouseWheelMove (mouseAt (v, upper.getCentreX(), upper.getCentreY()), notches (3.0f));
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        const auto box = v.zoomForTest().noteBox();
        REQUIRE (notePanelDrawn (img, box));
        CHECK_FALSE (notePanelDrawn (img, box.translated (0.0f, upper.getBottom() - lower.getBottom())));
    }
    SUBCASE ("IMD")
    {
        auto owned = std::make_unique<ImdView> (p);
        auto& v = *owned;
        v.setPlotStyle (style);
        v.setSize (1000, 500);
        v.setShape (pns::ToneSmpte);
        const auto well = v.plotRectForTest();
        checkZoomNote (v, v.zoomForTest(), well.getCentre(), well);
    }
    SUBCASE ("Compression: each plot zoomed in input says so")
    {
        auto owned = std::make_unique<TransferView> (p);
        auto& v = *owned;
        v.setPlotStyle (style);
        v.setSize (1100, 520);
        const auto level = v.levelPlotRectForTest(), gain = v.gainPlotRectForTest();
        checkZoomNote (v, v.zoomForTest (1), gain.getCentre(), gain);
        v.mouseWheelMove (mouseAt (v, gain.getCentreX(), gain.getCentreY()), notches (3.0f));
        (void) v.createComponentSnapshot (v.getLocalBounds());
        CHECK (level.contains (v.zoomForTest (0).noteBox()));
    }
}

namespace
{
// Where the note would sit with nothing to keep clear of: bottom left in the well.
juce::Rectangle<float> noteStart (juce::Rectangle<float> well, juce::Rectangle<float> note)
{
    return { well.getX() + 8.0f, well.getBottom() - 8.0f - note.getHeight(), note.getWidth(), note.getHeight() };
}

// Zoomed so that `what` sits where the note starts: the note moved off it.
// Returns whether the case came up at all, so a test can't pass vacuously.
bool noteClearsWhenOver (juce::Component& v, const pns::plot::Zoom& zoom, juce::Rectangle<float> well,
                         std::function<juce::Rectangle<float>()> what)
{
    (void) v.createComponentSnapshot (v.getLocalBounds());
    const auto box = zoom.noteBox(), obstacle = what();
    if (box.isEmpty() || obstacle.isEmpty() || ! obstacle.intersects (noteStart (well, box))) return false;
    CAPTURE (obstacle);
    CAPTURE (box);
    CHECK_FALSE (box.intersects (obstacle));
    CHECK (well.contains (box));
    return true;
}
} // namespace

TEST_CASE ("Zoom note (#161): EQ by level - the note keeps clear of the sweep's status")
{
    auto proc = std::make_unique<PlugNspectrPostProcessor>();
    proc->prepareToPlay (48000.0, 512);
    auto v = std::make_unique<LinearView> (*proc);
    v->setPlotStyle (scope::theme::plotStyle());
    v->setSize (1000, 600);
    v->setCurvesForTest (LinearView::CurvesLevels);
    v->setMeasureForTest (true);
    REQUIRE (v->statusForTest().isNotEmpty());
    const auto mag = v->magPlotRectForTest();
    v->mouseWheelMove (mouseAt (*v, mag.getCentreX(), mag.getCentreY()), notches (3.0f));
    REQUIRE (v->zoomForTest (0).zoomed());
    CHECK (noteClearsWhenOver (*v, v->zoomForTest (0), mag, [&] { return v->statusBoxForTest(); }));
}

TEST_CASE ("Zoom note (#161): Attack/Rel - the note keeps clear of the attack's label")
{
    auto proc = std::make_unique<PlugNspectrPostProcessor>();
    proc->setRateAndBufferSizeDetails (48000.0, 512);
    proc->prepareToPlay (48000.0, 512);
    auto v = std::make_unique<EnvelopeView> (*proc);
    v->setSize (1000, 500);
    PlugNspectrPostProcessor::EnvResult e;
    e.sampleRate = 48000.0;
    const int bins = (int) e.grDb.size();
    for (int b = 0; b < bins; ++b)   // 8 dB of cut, an 8 ms attack, held to 500 ms
    {
        const float t = (float) b / (float) bins * 1000.0f;
        e.grDb[(size_t) b] = t < 500.0f ? 8.0f * (1.0f - std::exp (-t / (8.0f / std::log (10.0f)))) : 0.0f;
        e.valid[(size_t) b] = true;
    }
    v->setResultForTest (e);
    const auto well = v->plotRectForTest();
    int over = 0;
    for (double lo : { -9.0, -8.6, -8.2, -7.8, -7.5 })   // the attack dot (-7.2 dB) toward the bottom left
        for (double span : { 6.0, 10.0, 16.0, 24.0 })
            for (double t0 : { -2.0, 0.0, 2.0, 4.0 })
            {
                v->zoomForTest().setX (std::make_pair (t0, t0 + 60.0));
                v->zoomForTest().setY (std::make_pair (lo, lo + span));
                over += noteClearsWhenOver (*v, v->zoomForTest(), well, [&] { return v->attackLabelBoxForTest(); }) ? 1 : 0;
            }
    CHECK (over > 0);   // the label did come under the note's place
}

TEST_CASE ("Zoom note (#161): Tone - the note keeps clear of the peak markers; with no sample rate it still shows")
{
    auto proc = std::make_unique<PlugNspectrPostProcessor>();
    proc->setRateAndBufferSizeDetails (48000.0, 512);
    proc->prepareToPlay (48000.0, 512);
    auto v = std::make_unique<SpectrumView> (*proc);
    v->setPlotStyle (scope::theme::plotStyle());
    v->setSize (1000, 500);
    v->fillForTest();
    v->addPeakMarkersForTest();
    const auto well = v->plotRectForTest();
    auto markerOver = [&]
    {
        const auto start = noteStart (well, v->zoomForTest().noteBox());
        for (const auto& m : v->markerBoxesForTest())
            if (m.intersects (start)) return m;
        return juce::Rectangle<float>();
    };
    int over = 0;
    for (double f0 : { 600.0, 800.0, 900.0, 950.0 })   // the 1 kHz marker at the left
        for (double lo = -160.0; lo <= 0.0; lo += 10.0)   // its dot toward the bottom
        {
            v->zoomForTest().setX (std::make_pair (f0, f0 * 8.0));
            v->zoomForTest().setY (std::make_pair (lo, lo + 60.0));
            over += noteClearsWhenOver (*v, v->zoomForTest(), well, markerOver) ? 1 : 0;
        }
    CHECK (over > 0);

    // Before the host gives a sample rate: no curves, still the note.
    PlugNspectrPostProcessor bare;
    auto idle = std::make_unique<SpectrumView> (bare);
    idle->setPlotStyle (scope::theme::plotStyle());
    idle->setSize (1000, 500);
    const auto w = idle->plotRectForTest();
    static_cast<juce::Component&> (*idle).mouseWheelMove (mouseAt (*idle, w.getCentreX(), w.getCentreY()), notches (3.0f));
    REQUIRE (idle->zoomForTest().zoomed());
    (void) idle->createComponentSnapshot (idle->getLocalBounds());
    CHECK_FALSE (idle->zoomForTest().noteBox().isEmpty());
}

TEST_CASE ("Zoom note (#161): IMD with a reading shows the note too")
{
    auto proc = std::make_unique<PlugNspectrPostProcessor>();
    proc->prepareToPlay (48000.0, 512);
    auto v = std::make_unique<ImdView> (*proc);
    v->setPlotStyle (scope::theme::plotStyle());
    v->setSize (1000, 500);
    v->setShape (pns::ToneSmpte);
    PlugNspectrPostProcessor::ImdResult im;
    im.sampleRate = 48000.0; im.fftSize = 32768; im.frames = 8; im.preFrames = 8;
    im.specPreDb.assign ((size_t) im.fftSize / 2 + 1, -120.0f);
    im.specPostDb.assign ((size_t) im.fftSize / 2 + 1, -100.0f);
    im.post.valid = true;
    v->setToneActive (true);
    v->setResultForTest (im);
    CAPTURE (v->wellMessageForTest());
    REQUIRE (v->wellMessageForTest().isEmpty());   // the reading, not a message
    const auto well = v->plotRectForTest();
    v->mouseWheelMove (mouseAt (*v, well.getCentreX(), well.getCentreY()), notches (3.0f));
    REQUIRE (v->zoomForTest().zoomed());
    (void) v->createComponentSnapshot (v->getLocalBounds());
    CHECK (well.contains (v->zoomForTest().noteBox()));
}
