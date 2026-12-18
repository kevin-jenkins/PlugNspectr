// The dock: its tabs, their actions and knobs, and the keyboard.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Frame/ScopeAbout.h"
#include "Frame/ScopeBrand.h"
#include "Frame/ScopeControls.h"
#include "Views/Plot.h"
#include "Views/ViewOptions.h"
#include "Theme/ScopeTheme.h"
#include "test_window.h"
#include "PnsNames.h"   // Post's names, Scope's build
#include "BiltroyThemeTokens.h"
#include "view_rig.h"

#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "waits.h"

using scope::Role;
using Setting = BiltroyScopeProcessor::RoleSetting;
using pnst::ScopeRig;
using pnst::rendersSomething;
using pnst::textWidth;
using pnst::countShownButtons;

TEST_CASE ("Scope UI: the dock's tabs switch the tab, and the chosen one wears the top bar (#93)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();

    f.tabForTest (PostTabIds::TabStereo).triggerClick();
    pnst::pumpMessages (50);
    CHECK (f.contentForTest().activeTab() == PostTabIds::TabStereo);
    CHECK (f.headlineText().question.startsWith ("LISTEN"));
    for (int i = 0; i < PostTabIds::TabCount; ++i)
        CHECK (f.tabForTest (i).isActive() == (i == PostTabIds::TabStereo));

    const auto img = e.createComponentSnapshot (e.getLocalBounds());
    const auto tb  = f.tabForTest (PostTabIds::TabStereo).getBounds();
    CHECK (img.getPixelAt (tb.getX() + 3, tb.getY()).getARGB() == tk::colour::accent::brand);       // the bar
    CHECK (img.getPixelAt (tb.getX() + 3, tb.getBottom() - 2).getARGB() == tk::colour::selection::tab);   // the lift
    const auto other = f.tabForTest (PostTabIds::TabSpectrum).getBounds();
    CHECK (img.getPixelAt (other.getX() + 3, other.getY()).getARGB() == tk::colour::surface::bar);

    // A TEST tab says so, and shows its knobs and Measure.
    f.tabForTest (PostTabIds::TabHarmonics).triggerClick();
    pnst::pumpMessages (50);
    CHECK (f.headlineText().question.startsWith ("TEST"));
    CHECK (f.knobForTest (1).isVisible());   // TONE
    CHECK (f.knobForTest (2).isVisible());   // LEVEL, beside Measure
    CHECK (f.measureButtonForTest().isVisible());

    // A knob turn reaches the tabs' tone.
    f.knobForTest (1).setValue (2000.0, juce::sendNotificationSync);
    CHECK (f.contentForTest().toneFreq() == doctest::Approx (2000.0));
}

namespace
{
// What a knob pixel is: the nearest of the knob's three colours and the dock.
enum class KnobInk { Arc, Track, Body, Dock };
KnobInk knobInk (juce::Colour c)
{
    namespace tk = biltroy::theme;
    const std::pair<KnobInk, juce::uint32> inks[] = {
        { KnobInk::Arc,   tk::colour::control::knobArc },
        { KnobInk::Track, tk::colour::control::knobTrack },
        { KnobInk::Body,  tk::colour::control::knobBody },
        { KnobInk::Dock,  tk::colour::surface::bar } };
    auto dist = [c] (juce::Colour o)
    {
        const int dr = c.getRed() - o.getRed(), dg = c.getGreen() - o.getGreen(), db = c.getBlue() - o.getBlue();
        return dr * dr + dg * dg + db * db;
    };
    auto best = inks[0];
    for (auto& i : inks)
        if (dist (juce::Colour (i.second)) < dist (juce::Colour (best.second))) best = i;
    return best.first;
}
std::string inkName (KnobInk k)
{
    switch (k) { case KnobInk::Arc: return "arc"; case KnobInk::Track: return "track";
                 case KnobInk::Body: return "body"; case KnobInk::Dock: return "dock"; }
    return "?";
}
} // namespace

TEST_CASE ("Scope UI: a dock knob is a disc with a ring, and its arc and pointer follow the value")
{
    namespace tk = biltroy::theme;
    using L = scope::ControlsLookAndFeel;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    for (const int slot : { PostTabs::kMaxTestKnobs - 2, PostTabs::kMaxTestKnobs - 1 })
    {
        CHECK (f.knobForTest (slot).getRotaryParameters().startAngleRadians == doctest::Approx (L::kKnobStart));
        CHECK (f.knobForTest (slot).getRotaryParameters().endAngleRadians   == doctest::Approx (L::kKnobEnd));
    }

    // TONE has a skewed range, LEVEL a straight one.
    for (const int slot : { PostTabs::kMaxTestKnobs - 2, PostTabs::kMaxTestKnobs - 1 })
    for (const double at : { 0.0, 0.5, 1.0 })
    {
        CAPTURE (slot);
        CAPTURE (at);
        auto& knob = f.knobForTest (slot);
        REQUIRE (knob.isVisible());
        const auto box    = e.getLocalArea (&knob, knob.getLocalBounds()).toFloat();
        REQUIRE (box.getWidth() == doctest::Approx ((float) tk::size::knob));
        const auto c      = box.getCentre();
        const float ringR = L::knobRingRadius (box);           // the ring's centre line
        const float discR = L::knobDiscRadius (box);
        const float tipR  = ringR - tk::stroke::knob;          // the pointer's end, the centre of its round cap
        const float sweep = L::kKnobEnd - L::kKnobStart;
        knob.setValue (knob.proportionOfLengthToValue (at), juce::dontSendNotification);
        const auto img = e.createComponentSnapshot (e.getLocalBounds());
        auto inkAt = [&] (float radius, float angle)
        {
            const auto pt = c.getPointOnCircumference (radius, angle);
            return knobInk (img.getPixelAt ((int) std::floor (pt.x), (int) std::floor (pt.y)));
        };
        auto expectInk = [&] (const char* where, float radius, float angle, KnobInk want)
        {
            const auto got = inkAt (radius, angle);
            const auto msg = std::string (where) + ": " + inkName (got) + ", want " + inkName (want);
            INFO (msg);
            CHECK (got == want);
        };
        const float a = L::kKnobStart + (float) at * sweep;
        // The pointer runs along the value's angle; across the centre is the bare disc.
        expectInk ("pointer, half way out", discR * 0.6f, a, KnobInk::Arc);
        expectInk ("pointer, at its end", tipR, a, KnobInk::Arc);
        expectInk ("disc, opposite the pointer", discR * 0.6f, a + juce::MathConstants<float>::pi, KnobInk::Body);
        // The arc fills the ring up to the value; the track shows past it.
        if (at > 0.0)  expectInk ("ring below the value", ringR, L::kKnobStart + 0.5f * (a - L::kKnobStart), KnobInk::Arc);
        if (at < 1.0)  expectInk ("ring above the value", ringR, a + 0.5f * (L::kKnobEnd - a), KnobInk::Track);
        // The ring is open at the bottom.
        expectInk ("the gap", ringR, juce::MathConstants<float>::pi, KnobInk::Dock);
    }
}

// Writes the dock with two knobs at both window widths, to look at: set
// PNS_RENDER_DIR to a folder.
TEST_CASE ("Scope UI: render the dock's knobs at 960 and 1280 wide")
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("PNS_RENDER_DIR", {});
    if (dir.isEmpty()) return;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();   // TONE and LEVEL
    auto write = [&dir] (const juce::Image& img, const juce::String& name)
    {
        juce::File file = juce::File (dir).getChildFile (name);
        file.deleteFile();
        juce::FileOutputStream os (file);
        juce::PNGImageFormat().writeImageToStream (img, os);
    };
    for (auto size : { juce::Point<int> (960, 600), juce::Point<int> (1280, 800) })
    {
        e.setSize (size.x, size.y);
        const auto w = juce::String (size.x);
        write (e.createComponentSnapshot (e.getLocalBounds()), "dock-knobs-" + w + ".png");
        // The dock's right end, three times over, to see the knobs close up.
        const auto dock = e.getLocalArea (&f, f.layoutForTest().dock);
        write (e.createComponentSnapshot (dock.withLeft (dock.getRight() - 420), true, 3.0f), "dock-knobs-" + w + "-zoom.png");
    }
}

TEST_CASE ("Scope UI: each dock tab selects its tab and shows its group's actions (#94)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();

    for (int i = 0; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        CHECK (f.contentForTest().activeTab() == i);
        CHECK_FALSE (f.tabForTest (i).iconForTest().isEmpty());
        // TEST, and Waveform's test wave (#67): the test-signal panel, naming
        // the tab's signal. The other LISTEN tabs: none of it.
        const bool isTest = i >= PostTabIds::kFirstMeasTab || i == PostTabIds::TabOscilloscope;
        CHECK (PostTabs::hasTestSignal (i) == isTest);
        CHECK (f.measureButtonForTest().isVisible() == isTest);
        CHECK (f.measureButtonForTest().signal() == f.contentForTest().testPanel (i).signal);
        CHECK (f.measureButtonForTest().signal().isNotEmpty() == isTest);
        if (! isTest)
            for (int k = 0; k < PostTabs::kMaxTestKnobs; ++k)
                CHECK_FALSE (f.knobForTest (k).isVisible());
    }
}

TEST_CASE ("Scope UI: on every TEST tab the knobs and Measure sit in one place, and no other Measure shows (#94)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();

    f.tabForTest (PostTabIds::kFirstMeasTab).onClick();
    const auto measureAt = f.measureButtonForTest().getBounds();
    const auto slot0At   = f.knobForTest (1).getBounds();
    const auto slot1At   = f.knobForTest (2).getBounds();
    CHECK (measureAt.getRight() == f.layoutForTest().dock.getRight() - biltroy::theme::size::margin);   // far right
    for (int i = PostTabIds::kFirstMeasTab; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        CHECK (f.measureButtonForTest().isVisible());
        CHECK (f.measureButtonForTest().getBounds() == measureAt);
        CHECK (f.knobForTest (1).getBounds() == slot0At);
        CHECK (f.knobForTest (2).getBounds() == slot1At);
        // The views' own Measure buttons are hidden: the dock's is the only one.
        CHECK (countShownButtons (f.contentForTest(), "Measure") == 0);
        CHECK (countShownButtons (f, "Measure") == 1);

        // Measure starts this tab's signal and says so; again stops it.
        f.measureButtonForTest().onClick();
        CHECK (f.contentForTest().measureActive());
        CHECK (f.contentForTest().isStimulusActive());
        CHECK (f.measureButtonForTest().getToggleState());
        CHECK (f.measureButtonForTest().label() == "Measuring");
        f.measureButtonForTest().onClick();
        CHECK_FALSE (f.contentForTest().measureActive());
        CHECK (f.measureButtonForTest().label() == "Measure");
    }
    CHECK_FALSE (f.contentForTest().isStimulusActive());
}

TEST_CASE ("Scope UI: no test signal plays on a LISTEN tab (#94)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).onClick();
    f.measureButtonForTest().onClick();
    REQUIRE (f.contentForTest().isStimulusActive());
    f.tabForTest (PostTabIds::TabSpectrum).onClick();   // in 1.x the tone plays on here
    CHECK_FALSE (f.contentForTest().isStimulusActive());
}

TEST_CASE ("Scope UI: leaving a TEST tab stops its signal, and coming back doesn't restart it (#94)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    for (int i = PostTabIds::kFirstMeasTab; i < PostTabIds::TabCount; ++i)
        for (int away : { (int) PostTabIds::TabSpectrum, i == PostTabIds::TabCount - 1 ? i - 1 : i + 1 })
        {
            CAPTURE (i);
            CAPTURE (away);
            f.tabForTest (i).onClick();
            f.measureButtonForTest().onClick();
            REQUIRE (f.contentForTest().measureActive());
            f.tabForTest (away).onClick();
            CHECK_FALSE (f.contentForTest().isStimulusActive());
            f.tabForTest (i).onClick();
            CHECK_FALSE (f.contentForTest().measureActive());
            CHECK_FALSE (f.contentForTest().isStimulusActive());
            CHECK_FALSE (f.measureButtonForTest().getToggleState());
        }
}

TEST_CASE ("Scope UI: arrow keys move between dock tabs, Enter and Space select, focus shows (#94)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    pnst::TestWindow w (e);
    auto& first = f.tabForTest (0);
    first.grabKeyboardFocus();
    // A mouse click never leaves a tab or Measure holding the focus, so the
    // host keeps Space and the arrows, and no focus ring follows the mouse.
    for (int i = 0; i < PostTabIds::TabCount; ++i)
        CHECK_FALSE (f.tabForTest (i).getMouseClickGrabsKeyboardFocus());
    CHECK_FALSE (f.measureButtonForTest().getMouseClickGrabsKeyboardFocus());
    REQUIRE (first.hasKeyboardFocus (false));
    CHECK (first.getWantsKeyboardFocus());

    // Focus shows: the focused tab draws differently from the same tab unfocused.
    const auto focused = first.createComponentSnapshot (first.getLocalBounds());

    CHECK (first.keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
    CHECK (f.tabForTest (1).hasKeyboardFocus (false));
    CHECK (f.contentForTest().activeTab() == 0);   // moving focus doesn't select
    const auto unfocused = first.createComponentSnapshot (first.getLocalBounds());
    bool differs = false;
    for (int y = 0; y < focused.getHeight() && ! differs; ++y)
        for (int x = 0; x < focused.getWidth() && ! differs; ++x)
            differs = focused.getPixelAt (x, y) != unfocused.getPixelAt (x, y);
    CHECK (differs);

    CHECK (f.tabForTest (1).keyPressed (juce::KeyPress (juce::KeyPress::returnKey)));
    CHECK (f.contentForTest().activeTab() == 1);
    CHECK (f.tabForTest (1).keyPressed (juce::KeyPress (juce::KeyPress::rightKey)));
    CHECK (f.tabForTest (2).keyPressed (juce::KeyPress (juce::KeyPress::spaceKey)));
    CHECK (f.contentForTest().activeTab() == 2);
    CHECK (f.tabForTest (2).keyPressed (juce::KeyPress (juce::KeyPress::leftKey)));
    CHECK (f.tabForTest (1).hasKeyboardFocus (false));

    // The ends hold: no wrap past the first or last tab.
    auto& last = f.tabForTest (PostTabIds::TabCount - 1);
    last.grabKeyboardFocus();
    last.keyPressed (juce::KeyPress (juce::KeyPress::rightKey));
    CHECK (last.hasKeyboardFocus (false));
}

TEST_CASE ("Scope UI: the selected tab survives save and reopen (#94)")
{
    juce::MemoryBlock saved;
    {
        ScopeRig r;
        r.p.setRoleSetting (Setting::Post);
        auto& e = r.open();
        e.frameForTest()->tabForTest (PostTabIds::TabEnvelope).onClick();
        r.close();
        r.p.getStateInformation (saved);
    }
    ScopeRig r;
    r.p.setStateInformation (saved.getData(), (int) saved.getSize());
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    CHECK (f.contentForTest().activeTab() == PostTabIds::TabEnvelope);
    CHECK (f.tabForTest (PostTabIds::TabEnvelope).isActive());
    CHECK (f.measureButtonForTest().signal() == "Tone bursts");
}

TEST_CASE ("Scope UI: the dock shows the knobs each TEST tab describes, the last beside Measure (#94)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    for (int i = PostTabIds::kFirstMeasTab; i < PostTabIds::TabCount; ++i)
    {
        CAPTURE (i);
        f.tabForTest (i).onClick();
        auto panel = f.contentForTest().testPanel (i);
        CHECK (panel.signal.isNotEmpty());
        const int n = (int) panel.knobs.size();
        REQUIRE (n <= PostTabs::kMaxTestKnobs);
        for (int slot = 0; slot < PostTabs::kMaxTestKnobs; ++slot)
        {
            CAPTURE (slot);
            const int k = slot - (PostTabs::kMaxTestKnobs - n);
            auto& knob = f.knobForTest (slot);
            CHECK (knob.isVisible() == (k >= 0));
            if (k < 0) continue;
            auto& spec = panel.knobs[(size_t) k];
            CHECK (knob.getTitle() == spec.label);
            CHECK (knob.getValue() == doctest::Approx (spec.get()));
            CHECK (knob.getMinimum() == doctest::Approx (spec.range.start));
            CHECK (knob.getMaximum() == doctest::Approx (spec.range.end));
            // A turn of the dock's knob reaches the tab.
            const double to = spec.range.convertFrom0to1 (0.25);
            knob.setValue (to, juce::sendNotificationSync);
            CHECK (spec.get() == doctest::Approx (to).epsilon (0.01));
        }
    }
    CHECK (f.contentForTest().testPanel (PostTabIds::TabSpectrum).signal.isEmpty());
    CHECK (f.contentForTest().testPanel (PostTabIds::TabSpectrum).knobs.empty());
}

TEST_CASE ("Scope UI: a knob turned past what its tab keeps shows the kept value (#125)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    f.tabForTest (PostTabIds::TabHarmonics).triggerClick();
    pnst::pumpMessages (50);
    auto& panel = f.testPanelForTest();
    REQUIRE (! panel.knobs.empty());
    // The knob beside Measure: a tab that holds it at most 1000.
    double kept = 500.0;
    auto& spec = panel.knobs.back();
    spec.range = juce::NormalisableRange<double> (20.0, 20000.0);
    spec.get = [&kept] { return kept; };
    spec.set = [&kept] (double v) { kept = juce::jmin (v, 1000.0); };
    auto& knob = f.knobForTest (PostTabs::kMaxTestKnobs - 1);
    knob.setNormalisableRange (spec.range);
    knob.setValue (5000.0, juce::sendNotificationSync);
    CHECK (kept == doctest::Approx (1000.0));
    CHECK (knob.getValue() == doctest::Approx (kept));
}
