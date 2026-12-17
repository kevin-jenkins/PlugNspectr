// Settings kept only in the UI tree mark the project changed
// (kevin-jenkins/biltroy-bench-backlog#137): the tone and its level, the
// Compression tab's ramp and the EQ curve's curves. No host parameter carries
// them, so without a note to the host it would close the project without
// asking to save. A load, a tab switch or a resize changes nothing of yours.

#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "post_ui.h"

#include <memory>

namespace
{
using P = PlugNspectrPostProcessor;

struct Rig
{
    std::unique_ptr<P> owned = std::make_unique<P>();   // two at once: too big for the stack
    P& p = *owned;
    std::unique_ptr<PostUi> ui;
    int changed = 0;
    Rig()
    {
        p.setRateAndBufferSizeDetails (pnst::kSR, pnst::kBlk);
        p.prepareToPlay (pnst::kSR, pnst::kBlk);
        ui = std::make_unique<PostUi> (p);
        ui->onProjectChanged = [this] { ++changed; };
    }
    // A turn of the dock's knob `slot` of a tab's two (the columns beside Measure), as a drag ends on `v`.
    void turn (int slot, double v) { ui->knobForTest (slot + 1).setValue (v, juce::sendNotificationSync); }
    double knob (int slot) { return ui->knobForTest (slot + 1).getValue(); }
    // A click on the EQ curve's curves button `i`.
    void pickCurves (int i)
    {
        auto& b = ui->content().linearView().curveButtonForTest (i);
        b.setToggleState (true, juce::dontSendNotification);   // the radio group, as a click leaves it
        b.onClick();
    }
    juce::ValueTree saved() const { return p.getUiState().createCopy(); }
};
} // namespace

TEST_CASE ("Project changed (#137): the tone, its level, the ramp and the curves each tell the host, saved at once")
{
    Rig r;
    auto& f = *r.ui;

    SUBCASE ("tone")
    {
        f.selectTabForTest (PostTabs::TabHarmonics);
        const auto before = r.saved();
        r.turn (0, 2500.0);
        CHECK (r.changed == 1);
        CHECK ((double) r.p.getUiState()["toneHz"] == doctest::Approx (f.toneFreqForTest()));
        CHECK (! r.p.getUiState().isEquivalentTo (before));
    }
    SUBCASE ("level")
    {
        f.selectTabForTest (PostTabs::TabHarmonics);
        const auto before = r.saved();
        r.turn (1, r.knob (1) - 6.0);
        CHECK (r.changed == 1);
        CHECK (! r.p.getUiState().isEquivalentTo (before));
    }
    SUBCASE ("ramp")
    {
        f.selectTabForTest (PostTabs::TabTransfer);
        const auto from = f.content().transferView().ramp().startDb;
        const auto before = r.saved();
        r.turn (0, from - 6.0);
        CHECK (f.content().transferView().ramp().startDb == doctest::Approx (from - 6.0));
        CHECK (r.changed == 1);
        CHECK (! r.p.getUiState().isEquivalentTo (before));
    }
    SUBCASE ("curves")
    {
        f.selectTabForTest (PostTabs::TabLinear);
        const auto before = r.saved();
        r.pickCurves (1);
        CHECK (f.linearCurvesForTest() == 1);
        CHECK (r.changed == 1);
        CHECK (! r.p.getUiState().isEquivalentTo (before));
        r.pickCurves (1);   // the curves already shown: nothing changed
        CHECK (r.changed == 1);
    }
}

TEST_CASE ("Project changed (#137): switching tabs, resizing and loading a project don't mark it changed")
{
    // A project with other settings on each, saved.
    juce::MemoryBlock state;
    {
        auto ra = std::make_unique<Rig>();
        auto& a = *ra;
        a.ui->selectTabForTest (PostTabs::TabTransfer);
        a.turn (0, a.knob (0) - 10.0);
        a.ui->selectTabForTest (PostTabs::TabLinear);
        a.pickCurves (2);
        a.ui->selectTabForTest (PostTabs::TabHarmonics);
        a.turn (0, 3300.0);
        a.turn (1, a.knob (1) - 9.0);
        a.p.getStateInformation (state);
    }

    auto rig = std::make_unique<Rig>();
    auto& r = *rig;
    auto& f = *r.ui;
    const auto ramp = f.content().transferView().ramp().startDb;
    for (int t = 0; t < PostTabs::TabCount; ++t) f.selectTabForTest (t);
    f.setSize (1100, 700);
    f.setSize (1280, 800);
    for (int i = 0; i < 12; ++i) f.tickForTest();
    CHECK (r.changed == 0);

    r.p.setStateInformation (state.getData(), (int) state.getSize());
    f.tickForTest();   // the window takes the loaded project
    CHECK (f.linearCurvesForTest() == 2);
    CHECK (f.toneFreqForTest() == doctest::Approx (3300.0).epsilon (0.01));
    CHECK (f.content().transferView().ramp().startDb == doctest::Approx (ramp - 10.0));
    CHECK (r.changed == 0);
}

TEST_CASE ("Project changed (#137): the Harmonics signal and each tab's saved options tell the host too")
{
    auto rig = std::make_unique<Rig>();
    auto& r = *rig;
    auto& f = *r.ui;
    auto& c = f.content();

    f.selectTabForTest (PostTabs::TabHarmonics);
    c.harmonicsView().shapeSegments().onChange (pns::ToneSmpte);
    CHECK (c.harmonicsShape() == pns::ToneSmpte);
    CHECK (r.changed == 1);
    c.imdView().shapeSegments().onChange (pns::ToneSmpte);   // the signal already playing
    CHECK (r.changed == 1);

    f.selectTabForTest (PostTabs::TabSpectrum);
    auto& so = c.spectrumView().optionsForTest();
    so.clickForTest (0, (so.selected (0) + 1) % 2);
    CHECK (r.changed == 2);
    so.clickForTest (0, so.selected (0));   // the choice already shown
    CHECK (r.changed == 2);

    f.selectTabForTest (PostTabs::TabDynamics);
    auto& dop = c.dynamicsView().optionsForTest();
    dop.clickForTest (0, (dop.selected (0) + 1) % 2);
    CHECK (r.changed == 3);

    f.selectTabForTest (PostTabs::TabOscilloscope);
    auto& ov = c.oscilloscopeView();
    auto click = [] (juce::TextButton& b) { b.setToggleState (true, juce::dontSendNotification); b.onClick(); };
    const auto win = ov.windowMs();
    click (ov.windowButtonForTest (0) .getToggleState() ? ov.windowButtonForTest (1) : ov.windowButtonForTest (0));
    CHECK (ov.windowMs() != win);
    CHECK (r.changed == 4);
    click (ov.levelButtonForTest (1));
    CHECK (r.changed == 5);
    click (ov.levelButtonForTest (1));   // as played already
    CHECK (r.changed == 5);
}

TEST_CASE ("Project changed (#137): a knob dragged tells the host once, as the drag ends")
{
    auto rig = std::make_unique<Rig>();
    auto& r = *rig;
    r.ui->selectTabForTest (PostTabs::TabHarmonics);
    auto& k = r.ui->knobForTest (1);
    k.onDragStart();
    for (double hz : { 1200.0, 1500.0, 1900.0, 2400.0 }) r.turn (0, hz);
    CHECK (r.changed == 0);
    k.onDragEnd();
    CHECK (r.changed == 1);
    CHECK ((double) r.p.getUiState()["toneHz"] == doctest::Approx (r.ui->toneFreqForTest()));
    k.onDragStart();
    k.onDragEnd();   // a click that moved nothing
    CHECK (r.changed == 1);

    // A long drag: the window's own save, every few ticks, keeps the new
    // tone before the drag ends. The host is still told.
    k.onDragStart();
    r.turn (0, 3100.0);
    for (int i = 0; i < 12; ++i) r.ui->tickForTest();
    CHECK ((double) r.p.getUiState()["toneHz"] == doctest::Approx (r.ui->toneFreqForTest()));
    k.onDragEnd();
    CHECK (r.changed == 2);
}

TEST_CASE ("Project changed (#137): a change the host's fresh load refuses doesn't mark the project changed")
{
    auto rig = std::make_unique<Rig>();
    auto& r = *rig;
    r.ui->selectTabForTest (PostTabs::TabHarmonics);
    r.ui->pushStateForTest();   // the project saved on this tab
    juce::MemoryBlock state;
    r.p.getStateInformation (state);
    r.p.setStateInformation (state.getData(), (int) state.getSize());   // no tick yet: the window hasn't taken it
    r.turn (0, 1700.0);
    CHECK (r.changed == 0);
    r.ui->tickForTest();
    REQUIRE (r.ui->activeTabForTest() == PostTabs::TabHarmonics);

    // A drag across a load: what it changed before the load went with it.
    auto& k = r.ui->knobForTest (1);
    k.onDragStart();
    r.turn (0, 2200.0);
    r.p.setStateInformation (state.getData(), (int) state.getSize());
    r.ui->tickForTest();
    k.onDragEnd();
    CHECK (r.changed == 0);
    r.turn (0, 2900.0);
    CHECK (r.changed == 1);
}
