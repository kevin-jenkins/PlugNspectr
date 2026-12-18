// The EQ curve by drive level (kevin-jenkins/biltroy-bench-backlog#62),
// through the real editor: what Measure sends Pre at each level, the family
// read back and drawn in the palette's level colours (the colour-blind-safe
// ones too), the dock's TOP and STEP and the view's count, what survives
// save and reopen, and every way the sweep stops, the Distortion tab taking
// it back among them. The engine's own reading of the curves is held to
// test_drive_family.cpp; the level colours to test_scope_theme.cpp.
#include "doctest.h"
#include "helpers.h"
#include "sweep_helpers.h"
#include "PluginProcessor.h"
#include "post_ui.h"
#include "ScopeUserSettings.h"
#include "well_edges.h"
#include "Theme/ScopePlotStyle.h"

#include <cmath>
#include <functional>
#include <memory>
#include <vector>
#include "waits.h"

using P = PlugNspectrPostProcessor;
using E = PostUi;
namespace tk = biltroy::theme;
using scope::UserSettings;

namespace
{
std::unique_ptr<P> prepared()
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (pnst::kSR, pnst::kBlk);
    p->prepareToPlay (pnst::kSR, pnst::kBlk);
    p->setSweepLength (0);   // the 1 s sweep: the quickest to play
    return p;
}
void runTimer (int ms) { pnst::pumpMessages (ms); }
// Lets what was posted run, then ticks the editor's timer: a fixed wait can
// see no tick at all on a busy machine.
void settle (E& e) { runTimer (50); for (int i = 0; i < 3; ++i) e.tickForTest(); }
juce::MemoryBlock stateOf (P& p) { juce::MemoryBlock mb; p.getStateInformation (mb); return mb; }

// A click as the user makes it (toggle, then onClick), now: triggerClick
// only posts one.
void click (juce::Button& b)
{
    if (b.getClickingTogglesState())
        b.setToggleState (b.getRadioGroupId() != 0 || ! b.getToggleState(), juce::dontSendNotification);
    if (b.onClick) b.onClick();
}

LinearView& eq (E& e) { return e.content().linearView(); }

// The EQ curve tab, by level, as the user picks it.
void byLevel (E& e)
{
    e.selectTabForTest (E::TabLinear);
    click (eq (e).curveButtonForTest (LinearView::CurvesLevels));
}

// Measure in the dock, as the user presses it.
void pressMeasure (E& e) { e.measureButtonForTest().onClick(); }

// Post's response to Pre's sample x at its place `at` in the cycle, when Pre
// plays the sweep at amplitude `amp`.
using Device = std::function<double (int at, double x, double amp)>;

// A filter that starts afresh at each cycle's start, its output mixed with
// Pre's by `mix` (as test_drive_family.cpp).
Device filtered (std::function<pnst::Biquad()> make, std::function<double (double y, double x, double amp)> mix)
{
    auto f = std::make_shared<pnst::Biquad>();
    return [f, make, mix] (int at, double x, double amp)
    {
        if (at == 0) *f = make();
        return mix (f->process (x), x, amp);
    };
}
// A linear EQ: a 6 dB bell at 1 kHz.
Device bell()
{
    return filtered ([] { return pnst::Biquad::peak (pnst::kSR, 1000.0, 1.0, 6.0); },
                     [] (double y, double, double) { return y; });
}
// A dynamic EQ: a low-pass band mixed in by how hard it is driven, so the
// lows rise with level and the highs stay put.
Device dynamicLows()
{
    return filtered ([] { return pnst::Biquad::lowPass (pnst::kSR, 200.0, 0.7071); },
                     [] (double y, double x, double amp) { return x + 4.0 * amp * y; });
}

// Pre plays one whole cycle at the level Post's last command asked for,
// through `device`; then the editor's timer runs until the family has filed
// it, and the editor ticks twice more, so its view has read it and sent Pre
// the next level however late the timer runs on a busy machine
// (kevin-jenkins/biltroy-bench-backlog#150). Returns the level played.
float playNext (P& p, E& e, const Device& device)
{
    const auto c = p.lastCommandForTest();
    REQUIRE (c.dynMeasureMode == pns::StimSweep);
    auto feed = pnst::feedFor (0);
    feed.amp = std::pow (10.0, c.testToneLevelDb / 20.0);
    feed.device = [&device, &feed] (int at, double x) { return device (at, x, feed.amp); };
    const auto before = p.driveFamilyGeneration();
    feed.run (p, feed.plan.cycleSamples + pnst::kBlk);
    pnst::waitUntil ([&] { return ! (p.driveFamilyGeneration() == before); }, [] { runTimer (50); });
    REQUIRE (p.driveFamilyGeneration() != before);
    // Two ticks: the first sends Pre the next level, and the views update on
    // every other tick (PostTabs::tick), so one of the two reads the family.
    e.tickForTest();
    e.tickForTest();
    return c.testToneLevelDb;
}

// Pixels of the EQ view within 6 of `c` in every channel.
int pixelsOf (E& e, juce::Colour want)
{
    auto& v = eq (e);
    const auto img = v.createComponentSnapshot (v.getLocalBounds());
    int n = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
        {
            const auto px = img.getPixelAt (x, y);
            n += std::abs (px.getRed() - want.getRed()) <= 6 && std::abs (px.getGreen() - want.getGreen()) <= 6
                 && std::abs (px.getBlue() - want.getBlue()) <= 6 ? 1 : 0;
        }
    return n;
}

// Each test starts from, and leaves, the standard palette.
struct StandardAfter
{
    StandardAfter()  { UserSettings::setPaletteName ("standard"); }
    ~StandardAfter() { UserSettings::setPaletteName ("standard"); }
};
} // namespace

TEST_CASE ("EQ curve by level (#62): Measure plays the sweep at each level in turn, without the noise, only while the tab shows")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    byLevel (*e);
    CHECK (e->linearCurvesForTest() == LinearView::CurvesLevels);
    // The dock: the sweeps, with the loudest level and the step.
    CHECK (e->testPanelForTest().signal == "Sine sweeps");
    REQUIRE (e->testPanelForTest().knobs.size() == 2);
    CHECK (e->testPanelForTest().knobs[0].label == "TOP");
    CHECK (e->testPanelForTest().knobs[1].label == "STEP");
    CHECK (e->knobForTest (1).isVisible());
    // The FFT size and the stored curves give way to the count.
    CHECK_FALSE (eq (*e).sizeButtonForTest (0).isVisible());
    CHECK_FALSE (eq (*e).storeButtonForTest().isShowing());
    CHECK (eq (*e).countButtonForTest (0).isVisible());
    CHECK (eq (*e).countButtonForTest (0).getToggleState());   // three levels, the engine's own

    pressMeasure (*e);
    CHECK (p->isDriveFamilyOn());
    CHECK (p->isSweepMeasuring());
    CHECK (e->isStimulusActiveForTest());
    const auto& c = p->lastCommandForTest();
    CHECK (c.dynMeasureMode == pns::StimSweep);
    CHECK (c.measureActive == 0u);                    // no noise with it
    CHECK (c.stimRouting == pns::StimInPhase);        // the analysis channel's routing, as the Distortion tab
    CHECK (c.testToneLevelDb == doctest::Approx (-30.0));   // the quietest first

    // Each capture filed, Pre is sent the next level, and round again.
    CHECK (playNext (*p, *e, bell()) == doctest::Approx (-30.0f));
    CHECK (p->lastCommandForTest().testToneLevelDb == doctest::Approx (-18.0));
    CHECK (playNext (*p, *e, bell()) == doctest::Approx (-18.0f));
    CHECK (p->lastCommandForTest().testToneLevelDb == doctest::Approx (-6.0));
    CHECK (playNext (*p, *e, bell()) == doctest::Approx (-6.0f));
    CHECK (p->lastCommandForTest().testToneLevelDb == doctest::Approx (-30.0));

    // Off: Pre goes quiet, the family off and its curves kept.
    pressMeasure (*e);
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK_FALSE (p->isDriveFamilyOn());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
    settle (*e);
    CHECK (eq (*e).legendForTest().size() == 3);
    CHECK (e->summaryForTest().text.startsWith ("The same curve at every level"));

    // On again, and another tab: Scope stops it, and it doesn't come back
    // when the tab shows again.
    pressMeasure (*e);
    REQUIRE (p->isSweepMeasuring());
    e->selectTabForTest (E::TabSpectrum);
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK_FALSE (p->isDriveFamilyOn());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
    e->selectTabForTest (E::TabLinear);
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);

    // Back to one curve while measuring: the noise takes over from the sweep.
    pressMeasure (*e);
    REQUIRE (p->isSweepMeasuring());
    click (eq (*e).curveButtonForTest (LinearView::CurvesOne));
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK_FALSE (p->isDriveFamilyOn());
    CHECK (p->lastCommandForTest().measureActive == 1u);
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
    CHECK (e->testPanelForTest().signal == "White noise");
    CHECK (e->testPanelForTest().knobs.empty());
    CHECK_FALSE (e->knobForTest (1).isVisible());
    CHECK (eq (*e).sizeButtonForTest (0).isVisible());
}

TEST_CASE ("EQ curve by level (#62): a linear EQ draws the same curve at every level; a level-dependent one distinct curves, each in its level's colour")
{
    StandardAfter guard;
    auto p = prepared();
    auto e = openPostUi (*p);
    byLevel (*e);
    eq (*e).setCursorForTest (600);
    pressMeasure (*e);
    for (int k = 0; k < 3; ++k) playNext (*p, *e, bell());
    REQUIRE (eq (*e).legendForTest().size() == 3);

    const auto summary = e->summaryForTest();
    CHECK (summary.text.startsWith ("The same curve at every level read"));
    CHECK (summary.heroLabel == "Tone spread");
    CHECK (std::abs (summary.heroValue.getDoubleValue()) < 0.15);   // the engine reads it within 0.1 dB
    const auto readout = eq (*e).readoutForTest (1000.0);
    REQUIRE (readout.size() == 4);                    // the frequency, then each level, loudest first
    CHECK (readout[1].startsWith ("-6 dBFS"));
    CHECK (readout[3].startsWith ("-30 dBFS"));
    CHECK (readout[1].fromFirstOccurrenceOf ("dBFS", false, false).trim().getDoubleValue() == doctest::Approx (6.0).epsilon (0.04));

    // The legend names each level in the palette's ramp, the quietest and
    // the loudest at its ends; every curve is drawn in its colour.
    const auto& std5 = tk::palette::standard;
    auto checkColours = [&] (const tk::DataPalette& d)
    {
        const auto legend = eq (*e).legendForTest();
        REQUIRE (legend.size() == 3);
        CHECK (legend[0].name == "-30 dBFS");
        CHECK (legend[1].name == "-18 dBFS");
        CHECK (legend[2].name == "-6 dBFS");
        CHECK (legend[0].colour == juce::Colour (d.level1));
        CHECK (legend[1].colour == juce::Colour (d.level3));
        CHECK (legend[2].colour == juce::Colour (d.level5));
        // The loudest is drawn last, over the others where they match; the
        // others show in the legend's swatches and the cursor's dots at
        // least, and the loudest along its whole curve.
        for (auto c : { d.level1, d.level3 }) CHECK (pixelsOf (*e, juce::Colour (c)) > 10);
        CHECK (pixelsOf (*e, juce::Colour (d.level5)) > 300);
    };
    checkColours (std5);

    // In the colour-blind-safe palette, its own ramp.
    UserSettings::setPaletteName ("colourBlindSafe");
    settle (*e);
    checkColours (tk::palette::colourBlindSafe);
    UserSettings::setPaletteName ("standard");

    // A level-dependent device: each level its own curve, apart at the lows
    // and the same at the top, so each colour is seen along its own curve.
    pressMeasure (*e);   // off
    pressMeasure (*e);   // on again: the curves start over
    CHECK (eq (*e).legendForTest().size() == 3);
    for (int k = 0; k < 3; ++k) playNext (*p, *e, dynamicLows());
    const auto dyn = e->summaryForTest();
    CHECK (dyn.text.startsWith ("The tone changes with level"));
    CHECK (dyn.heroLabel == "Tone spread");
    CHECK (dyn.heroValue.getDoubleValue() > 3.0);
    for (auto c : { std5.level1, std5.level3, std5.level5 }) CHECK (pixelsOf (*e, juce::Colour (c)) > 100);
    const auto lows = eq (*e).readoutForTest (30.0);
    REQUIRE (lows.size() == 4);
    auto valueOf = [] (const juce::String& row) { return row.fromFirstOccurrenceOf ("dBFS", false, false).trim().getDoubleValue(); };
    CHECK (valueOf (lows[1]) > valueOf (lows[2]) + 1.0);   // louder, more of the lows
    CHECK (valueOf (lows[2]) > valueOf (lows[3]) + 1.0);

    // Exported: each level a column.
    const auto t = eq (*e).exportTable();
    CHECK (t.columns.size() == 3);
}

TEST_CASE ("EQ curve by level (#62): the dock's TOP and STEP and the view's count set the levels, saved with the project")
{
    auto p = prepared();
    {
        auto e = openPostUi (*p);
        byLevel (*e);
        pressMeasure (*e);
        playNext (*p, *e, bell());
        REQUIRE (p->lastCommandForTest().testToneLevelDb == doctest::Approx (-18.0));

        // TOP: the loudest, the step kept. A new set starts over, at its quietest.
        e->knobForTest (1).setValue (-10.0, juce::sendNotificationSync);
        CHECK (p->getDriveLevels() == std::vector<float> { -34.0f, -22.0f, -10.0f });
        CHECK (p->lastCommandForTest().testToneLevelDb == doctest::Approx (-34.0));
        settle (*e);
        CHECK (eq (*e).legendForTest()[2].name == "-10 dBFS");
        // STEP.
        e->knobForTest (2).setValue (6.0, juce::sendNotificationSync);
        CHECK (p->getDriveLevels() == std::vector<float> { -22.0f, -16.0f, -10.0f });
        // Five levels.
        click (eq (*e).countButtonForTest (2));
        CHECK (p->getDriveLevels() == std::vector<float> { -34.0f, -28.0f, -22.0f, -16.0f, -10.0f });
        CHECK (e->knobForTest (2).getValue() == doctest::Approx (6.0));
        // A step too wide to fit is closed up over the lowest level the
        // engine takes, and shown as it is; TOP back up gives the step asked for.
        e->knobForTest (2).setValue (20.0, juce::sendNotificationSync);
        CHECK (p->getDriveLevels() == std::vector<float> { -60.0f, -47.5f, -35.0f, -22.5f, -10.0f });
        CHECK (e->knobForTest (2).getValue() == doctest::Approx (12.5));   // the knob shows the step used
        // Four levels, closed up onto the knob's half-dB grid: 50 / 3 is 16.5.
        click (eq (*e).countButtonForTest (1));
        CHECK (p->getDriveLevels() == std::vector<float> { -59.5f, -43.0f, -26.5f, -10.0f });
        // Four colours: the ramp's ends, and the steps nearest a third and two thirds along.
        settle (*e);
        const auto& d = tk::palette::standard;
        CHECK (eq (*e).levelColourForTest (0) == juce::Colour (d.level1));
        CHECK (eq (*e).levelColourForTest (1) == juce::Colour (d.level2));
        CHECK (eq (*e).levelColourForTest (2) == juce::Colour (d.level4));
        CHECK (eq (*e).levelColourForTest (3) == juce::Colour (d.level5));
        click (eq (*e).countButtonForTest (2));
        e->knobForTest (1).setValue (0.0, juce::sendNotificationSync);
        CHECK (p->getDriveLevels() == std::vector<float> { -60.0f, -45.0f, -30.0f, -15.0f, 0.0f });
        e->knobForTest (1).setValue (-40.0, juce::sendNotificationSync);
        CHECK (p->getDriveLevels() == std::vector<float> { -60.0f, -55.0f, -50.0f, -45.0f, -40.0f });
        CHECK (e->knobForTest (2).getValue() == doctest::Approx (5.0));
        e->knobForTest (1).setValue (-20.0, juce::sendNotificationSync);
        CHECK (p->getDriveLevels() == std::vector<float> { -60.0f, -50.0f, -40.0f, -30.0f, -20.0f });   // 20 asked, 10 fits
        // Back to three, the step asked for kept.
        click (eq (*e).countButtonForTest (0));
        CHECK (p->getDriveLevels() == std::vector<float> { -60.0f, -40.0f, -20.0f });
        CHECK (e->knobForTest (1).getTextFromValue (e->knobForTest (1).getValue()).isNotEmpty());
        e->pushStateForTest();
    }
    // Reopened from the project: by level, with its levels, its knobs, and not measuring.
    const auto saved = stateOf (*p);
    auto q = prepared();
    q->setStateInformation (saved.getData(), (int) saved.getSize());
    auto e = openPostUi (*q);
    e->selectTabForTest (E::TabLinear);
    CHECK (e->linearCurvesForTest() == LinearView::CurvesLevels);
    CHECK (q->getDriveLevels() == std::vector<float> { -60.0f, -40.0f, -20.0f });
    CHECK (eq (*e).countButtonForTest (0).getToggleState());
    REQUIRE (e->testPanelForTest().knobs.size() == 2);
    CHECK (e->knobForTest (1).getValue() == doctest::Approx (-20.0));
    CHECK (e->knobForTest (2).getValue() == doctest::Approx (20.0));
    CHECK_FALSE (q->isSweepMeasuring());
    CHECK_FALSE (q->isDriveFamilyOn());
    CHECK (q->lastCommandForTest().dynMeasureMode == pns::StimOff);
}

TEST_CASE ("EQ curve by level (#62): the Distortion tab's Measure takes the sweep back; the EQ curve's Measure follows the sweep stopping")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    // The sweep busy with the family, as a project saved mid-measurement
    // left it: the Distortion tab says so, and its Measure is off.
    p->setDriveFamilyOn (true);
    p->setSweepMeasuring (true);
    e->selectTabForTest (E::TabThd);
    settle (*e);
    auto& thd = e->thdViewForTest();
    CHECK_FALSE (thd.isMeasureActive());
    CHECK (thd.statusForTest().contains ("busy measuring drive levels"));
    // Its Measure: the family off first, then the sweep is its own, at the tone level.
    e->setToneLevelForTest (-12.0);
    thd.clickMeasureForTest();
    CHECK_FALSE (p->isDriveFamilyOn());
    CHECK (p->isSweepMeasuring());
    CHECK (thd.isMeasureActive());
    CHECK (p->lastCommandForTest().testToneLevelDb == doctest::Approx (-12.0));
    CHECK_FALSE (thd.statusForTest().contains ("busy"));
    thd.clickMeasureForTest();
    REQUIRE_FALSE (p->isSweepMeasuring());

    // By level measuring, the sweep stopped from elsewhere (a host load, the
    // transport): the EQ curve's Measure goes off with it, and Pre goes quiet.
    byLevel (*e);
    pressMeasure (*e);
    REQUIRE (eq (*e).isMeasureActive());
    p->setSweepMeasuring (false);
    pnst::waitUntil ([&] { return ! (eq (*e).isMeasureActive()); }, [] { runTimer (50); });
    CHECK_FALSE (eq (*e).isMeasureActive());
    CHECK_FALSE (e->measureButtonForTest().getToggleState());
    CHECK_FALSE (p->isDriveFamilyOn());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
}

TEST_CASE ("EQ curve by level (#62): closing the editor stops the sweep and turns the family off")
{
    auto p = prepared();
    {
        auto e = openPostUi (*p);
        byLevel (*e);
        pressMeasure (*e);
        REQUIRE (p->isDriveFamilyOn());
    }
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK_FALSE (p->isDriveFamilyOn());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
}

TEST_CASE ("EQ curve by level (#62): nothing heard at a level says so, and the levels read are still drawn")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    byLevel (*e);
    pressMeasure (*e);
    // A gate shut at the quietest level: Post silent there.
    const Device gate = [] (int, double x, double amp) { return amp < 0.1 ? 0.0 : x; };
    for (int k = 0; k < 3; ++k) playNext (*p, *e, gate);
    CHECK (eq (*e).statusForTest().contains ("Nothing heard at -30 dBFS"));
    CHECK (e->summaryForTest().text.startsWith ("The same curve at every level read"));
    CHECK (eq (*e).readoutForTest (1000.0)[3].endsWith ("---"));   // -30 dBFS: no point
}

TEST_CASE ("EQ curve by level (#62): a level-only change, as a compressor's, is the overall level changing, not the tone")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    byLevel (*e);
    pressMeasure (*e);
    // 6 dB down above -24 dBFS, flat: the gain moves with level, the shape doesn't.
    const Device squash = [] (int, double x, double amp) { return amp > 0.063 ? 0.5 * x : x; };
    for (int k = 0; k < 3; ++k) playNext (*p, *e, squash);
    const auto s = e->summaryForTest();
    CHECK (s.text.startsWith ("The same tone at every level read  -  only the overall level changes"));
    CHECK (s.heroLabel == "Level change");
    CHECK (s.heroValue.getDoubleValue() == doctest::Approx (6.0).epsilon (0.03));
    // A bell, squashed the same way: the bell is there at every level, so still the same tone.
    pressMeasure (*e); pressMeasure (*e);
    const auto bellSquash = bell();
    const Device both = [bellSquash] (int at, double x, double amp) { return (amp > 0.063 ? 0.5 : 1.0) * bellSquash (at, x, amp); };
    for (int k = 0; k < 3; ++k) playNext (*p, *e, both);
    CHECK (e->summaryForTest().text.startsWith ("The same tone at every level read"));
    // A level-dependent tone with a level change too: both named.
    pressMeasure (*e); pressMeasure (*e);
    const auto lows = dynamicLows();
    const Device dynSquash = [lows] (int at, double x, double amp) { return (amp > 0.063 ? 0.5 : 1.0) * lows (at, x, amp); };
    for (int k = 0; k < 3; ++k) playNext (*p, *e, dynSquash);
    const auto t = e->summaryForTest().text;
    CHECK (t.startsWith ("The tone changes with level"));
    CHECK (t.contains ("overall level by 6."));
}

namespace
{
// The frame's finding and the line under it, each fits its place in the
// headline at its own font, without shrinking or an ellipsis. Settles first:
// the frame's headline is refreshed on the tick, not by a click.
void checkHeadlineFits (E& e, const juce::String& finding)
{
    settle (e);
    const auto t = e.headlineText();
    CHECK (t.finding == finding);
    const auto& L = e.layoutForTest();
    CAPTURE (t.finding);
    CAPTURE (t.subline);
    CHECK (t.finding.isNotEmpty());
    CHECK (scope::theme::textWidth (scope::theme::font (tk::font::headline), t.finding) <= L.finding.getWidth());
    CHECK (scope::theme::textWidth (scope::theme::font (tk::font::subline), t.subline) <= L.subline.getWidth());
}
} // namespace

TEST_CASE ("EQ curve by level (#167): every headline fits at the default and the smallest window")
{
    for (auto [w, h] : { std::pair { 1280, 800 }, std::pair { tk::size::windowMinW, tk::size::windowMinH } })
    {
        CAPTURE (w);
        auto p = prepared();
        auto e = openPostUi (*p);
        e->setSize (w, h);
        byLevel (*e);
        checkHeadlineFits (*e, "Press Measure");
        pressMeasure (*e);
        checkHeadlineFits (*e, "Measuring by level");
        // Each verdict with a level still to read, its longest form, then whole.
        const auto lows = dynamicLows();
        const Device dynSquash = [lows] (int at, double x, double amp) { return (amp > 0.063 ? 0.5 : 1.0) * lows (at, x, amp); };
        const Device squash = [] (int, double x, double amp) { return amp > 0.063 ? 0.5 * x : x; };
        const Device bellOnly = bell();
        const Device silent = [] (int, double, double) { return 0.0; };
        const std::pair<Device, juce::String> verdicts[] = {
            { dynSquash, "The tone changes with level" },
            { squash,    "The same tone at every level read" },
            { bellOnly,  "The same curve at every level read" },
            { silent,    "Nothing heard at any level read" },
        };
        for (const auto& [device, finding] : verdicts)
        {
            CAPTURE (finding);
            playNext (*p, *e, device);
            checkHeadlineFits (*e, finding == "Nothing heard at any level read" ? finding : juce::String ("Read at -30 dBFS"));
            playNext (*p, *e, device);
            checkHeadlineFits (*e, finding);
            playNext (*p, *e, device);
            checkHeadlineFits (*e, finding);
            pressMeasure (*e); pressMeasure (*e);   // measure again, for the next
        }
    }
}

TEST_CASE ("EQ curve by level (#62): a project saved mid-measurement, loaded while the Distortion tab measures, leaves nothing playing")
{
    auto p = prepared();
    // A project saved with the family on.
    p->setDriveFamilyOn (true);
    const auto saved = stateOf (*p);
    p->setDriveFamilyOn (false);
    auto e = openPostUi (*p);
    e->selectTabForTest (E::TabThd);
    e->thdViewForTest().clickMeasureForTest();
    REQUIRE (p->isSweepMeasuring());
    // The host loads it (an undo, a preset): the family comes back on with
    // the sweep running, and no view owns them.
    p->setStateInformation (saved.getData(), (int) saved.getSize());
    pnst::waitUntil ([&] { return ! ((p->isSweepMeasuring() || p->isDriveFamilyOn())); }, [] { runTimer (50); });
    CHECK_FALSE (p->isSweepMeasuring());
    CHECK_FALSE (p->isDriveFamilyOn());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
    CHECK_FALSE (e->isStimulusActiveForTest());
    byLevel (*e);
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
    // Nor does an editor opened on such a project start the sweep.
    e.reset();
    p->setStateInformation (saved.getData(), (int) saved.getSize());
    auto reopened = openPostUi (*p);
    CHECK_FALSE (p->isDriveFamilyOn());
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimOff);
}

TEST_CASE ("EQ curve by level (#62): another analysis channel starts the curves over")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    byLevel (*e);
    pressMeasure (*e);
    playNext (*p, *e, bell());
    playNext (*p, *e, bell());
    REQUIRE (eq (*e).statusForTest().contains ("2 of 3"));
    p->setChannelMode (P::ChanL);
    // The editor's ticks, driven here rather than timed (a slow machine may
    // tick only once in a fixed wait): the first sees the new channel, clears
    // the family and sends Pre the quietest level; the views update on every
    // other tick (PostTabs::tick), so one of the next two shows it.
    e->tickForTest();
    e->tickForTest();
    e->tickForTest();
    pns::DriveFamilyResult r;
    p->getDriveFamily (r);
    CHECK (r.validCount() == 0);
    CHECK (p->lastCommandForTest().testToneLevelDb == doctest::Approx (-30.0));   // from the quietest again
    CHECK (eq (*e).statusForTest().contains ("0 of 3"));
}

TEST_CASE ("EQ curve by level (#62): a project's levels are its own: the step asked for before it is forgotten")
{
    auto p = prepared();
    p->setDriveLevels ({ -24.0f, -18.0f, -12.0f });
    const auto project = stateOf (*p);
    p->setDriveLevels ({ -30.0f, -18.0f, -6.0f });
    auto e = openPostUi (*p);
    byLevel (*e);
    e->knobForTest (2).setValue (20.0, juce::sendNotificationSync);   // closes up to 20 at -6: {-46, -26, -6}
    p->setStateInformation (project.getData(), (int) project.getSize());
    pnst::waitUntil ([&] { return ! (p->getDriveLevels().front() != -24.0f); }, [] { runTimer (50); });
    settle (*e);
    REQUIRE (p->getDriveLevels() == std::vector<float> { -24.0f, -18.0f, -12.0f });
    byLevel (*e);   // the project was saved showing one curve
    e->knobForTest (1).setValue (-10.0, juce::sendNotificationSync);
    CHECK (p->getDriveLevels() == std::vector<float> { -22.0f, -16.0f, -10.0f });
}

TEST_CASE ("EQ curve by level (#62): picking By level while the noise measures hands Measure to the sweep")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    e->selectTabForTest (E::TabLinear);
    pressMeasure (*e);
    REQUIRE (p->lastCommandForTest().measureActive == 1u);
    click (eq (*e).curveButtonForTest (LinearView::CurvesLevels));
    CHECK (p->isDriveFamilyOn());
    CHECK (p->isSweepMeasuring());
    CHECK (p->lastCommandForTest().measureActive == 0u);
    CHECK (p->lastCommandForTest().dynMeasureMode == pns::StimSweep);
    settle (*e);   // the view's tick doesn't take it for a sweep stopped elsewhere
    CHECK (eq (*e).isMeasureActive());
    CHECK (p->isSweepMeasuring());
}

TEST_CASE ("EQ curve by level (#62): a level's curve on the level axis's top or floor runs inside the well, whole (#153)")
{
    for (const bool top : { true, false })
    {
        CAPTURE (top);
        // The family read straight from the engine: +18 dB (past the top) or -90 dB (past the floor).
        auto p = prepared();
        p->setDriveLevels ({ -40.0f, -30.0f, -20.0f });
        p->setDriveFamilyOn (true);
        p->setSweepMeasuring (true);
        const double gain = top ? 8.0 : 3.0e-5;
        for (int k = 0; k < 3; ++k)
        {
            auto feed = pnst::feedFor (0);
            feed.amp = std::pow (10.0, p->withSweepCommand ({}).testToneLevelDb / 20.0);
            feed.plugin = [gain] (double x) { return gain * x; };
            feed.run (*p, feed.plan.cycleSamples + pnst::kBlk);
            p->analyseSweepPendingForTest();
        }
        pns::DriveFamilyResult r;
        p->getDriveFamily (r);
        REQUIRE (r.validCount() == 3);

        LinearView v (*p);
        auto s = scope::theme::plotStyle();
        s.levels.fill (juce::Colour (0xff10e020));   // a sentinel nothing else draws
        v.setPlotStyle (s);
        v.setSize (1100, 640);
        v.setCurvesForTest (LinearView::CurvesLevels);
        v.update();
        const auto green = welledge::hue (juce::Colour (0xff10e020));
        const auto img = v.createComponentSnapshot (v.getLocalBounds());
        const auto well = v.magPlotRectForTest();
        CHECK (welledge::outside (img, welledge::fromRect (well), s.wellRadius, green) == 0);   // nothing past it, corners too
        // Whole: the stroke's rows inside the edge, under the legend's row.
        const int x0 = (int) well.getX() + 24, w = (int) well.getWidth() / 3;
        const int edge = top ? (int) well.getY() : (int) well.getBottom() - 1;
        int rows = 0;
        for (int k = 0; k < 4; ++k)
        {
            const int y = top ? edge + k : edge - k;
            int n = 0;
            for (int x = x0; x < x0 + w; ++x) n += green (img.getPixelAt (x, y)) ? 1 : 0;
            rows += n > w / 2 ? 1 : 0;
        }
        CHECK (rows >= 1);
        for (int k = 1; k <= 3; ++k)   // and none of it past the edge
        {
            const int y = top ? edge - k : edge + k;
            int n = 0;
            for (int x = x0; x < x0 + w; ++x) n += green (img.getPixelAt (x, y)) ? 1 : 0;
            CHECK (n == 0);
        }
        // The cursor's dots on it, whole and inside.
        v.setCursorForTest ((int) well.getCentreX());
        const auto dots = v.createComponentSnapshot (v.getLocalBounds());
        CHECK (welledge::outside (dots, welledge::fromRect (well), s.wellRadius, green) == 0);
    }
}
