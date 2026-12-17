// Where aliasing starts (kevin-jenkins/biltroy-bench-backlog#63), through
// Scope's window: Scan on the Harmonics tab, Measure, and the tone Pre is
// told to play, each step, through a known "plugin" into Post's Harmonics
// engine, until the scan stops itself; then the verdict, a step that can't
// be read, and the project saved and opened again.
#include "doctest.h"
#include "helpers.h"
#include "post_ui.h"
#include "PnsAliasScan.h"
#include "BiltroyThemeTokens.h"
#include "Theme/ScopePlotStyle.h"

#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace
{
using P = PlugNspectrPostProcessor;
namespace as = pns::aliasscan;
const double kPi = 3.14159265358979323846;

std::unique_ptr<P> prepared()
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (pnst::kSR, pnst::kBlk);
    p->prepareToPlay (pnst::kSR, pnst::kBlk);
    p->setTestPreActive (true);
    return p;
}
juce::MemoryBlock stateOf (P& p) { juce::MemoryBlock mb; p.getStateInformation (mb); return mb; }

// A toggle clicked as the user clicks it: its state flips, then its action.
void toggle (juce::Button& b) { b.setToggleState (! b.getToggleState(), juce::dontSendNotification); if (b.onClick) b.onClick(); }

double hardClip (double x) { return std::max (-0.45, std::min (0.45, x)); }
double softClip (double x) { return std::tanh (3.0 * x) / 3.0; }

struct ScanRig
{
    std::unique_ptr<P> p = prepared();
    std::unique_ptr<PostUi> e = openPostUi (*p);
    ScanRig() { e->selectTabForTest (PostTabs::TabHarmonics); }
    HarmonicsView& view() { return e->content().harmonicsView(); }

    // One frame of whatever tone Pre is told to play, at the level it is
    // told, alone and through `curve`, into Post's Harmonics engine; then
    // the window's ticks. False once Pre is told to stop.
    bool frame (const std::function<double (double)>& curve)
    {
        const auto& c = p->lastCommandForTest();
        if (c.testToneActive == 0) return false;
        const double hz = c.testToneFrequency, amp = std::pow (10.0, c.testToneLevelDb / 20.0);
        const int n = pns::analysis::harmonicsFftSize (pnst::kSR, view().scanRunning() ? view().scanHz() : hz);
        std::vector<float> pre ((size_t) n), post ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            pre[(size_t) i] = (float) (amp * std::sin (2.0 * kPi * hz * i / pnst::kSR));
            post[(size_t) i] = (float) curve (pre[(size_t) i]);
        }
        for (int at = 0; at < n; at += 4096)
            p->injectHarmonicsBlock (pre.data() + at, post.data() + at, std::min (4096, n - at));
        e->tickForTest();
        e->tickForTest();
        return true;
    }
    // Scan on, Measure, and frames until the scan stops the tone.
    void scan (const std::function<double (double)>& curve)
    {
        if (! view().scanMode()) toggle (view().scanButtonForTest());
        e->setToneActiveForTest (true);
        for (int i = 0; i < 400 && frame (curve); ++i) {}
    }
};
} // namespace

TEST_CASE ("Alias scan in Scope's window (#63): Measure plays the steps, and the panel says where aliasing starts")
{
    ScanRig r;
    REQUIRE_FALSE (r.view().scanMode());
    toggle (r.view().scanButtonForTest());
    REQUIRE (r.view().scanMode());
    r.e->setToneActiveForTest (true);
    // Pre is told the first step's tone, on its bin, not the TONE knob's.
    CHECK (r.p->lastCommandForTest().testToneActive == 1u);
    CHECK (r.p->lastCommandForTest().testToneFrequency
           == doctest::Approx (pns::HarmonicsEngine::toneHz (as::kStartHz, pnst::kSR)));
    CHECK (r.view().scanStatus() == "Step 1 of " + juce::String ((int) as::planHz().size()) + ": 500 Hz");

    int frames = 0;
    while (frames < 400 && r.frame (hardClip)) ++frames;
    // The scan stopped the tone itself once every step was read.
    CHECK_FALSE (r.view().scanRunning());
    CHECK_FALSE (r.e->isStimulusActiveForTest());
    CHECK (r.p->lastCommandForTest().testToneActive == 0u);
    REQUIRE (r.view().scanSteps().size() == as::planHz().size());
    for (const auto& s : r.view().scanSteps()) CHECK (s.state != as::StepState::Pending);
    CHECK (r.view().scanVerdict() == "Aliasing starts at 1.0 kHz");
    CHECK (r.view().scanStatus() == "Tone at -6.0 dBFS; counted from -60 dB below it");
    // The TONE knob's tone is the user's still.
    CHECK (r.e->toneFreqForTest() == doctest::Approx (pns::analysis::kDefaultToneHz));
    // The banner says it too, with where it starts as the figure.
    const auto sum = r.view().summary();
    CHECK (sum.text.startsWith ("Aliasing starts at 1.0 kHz"));
    CHECK (sum.heroLabel == "Aliasing from");
    CHECK (sum.heroValue == "1.0");
    CHECK (sum.heroUnit == "kHz");
    // It draws.
    const auto img = r.e->createComponentSnapshot (r.e->getLocalBounds());
    CHECK (img.isValid());
}

TEST_CASE ("Alias scan in Scope's window (#63): a step that can't be read says n/a, and the verdict doesn't pass over it")
{
    ScanRig r;
    r.scan (softClip);
    const auto& steps = r.view().scanSteps();
    REQUIRE (steps.size() == as::planHz().size());
    // At 4 kHz, a twelfth of 48 kHz, the folds land on harmonics: as the Alias column, "n/a".
    int at4k = -1;
    for (int i = 0; i < (int) steps.size(); ++i)
        if (std::abs (steps[(size_t) i].hz - 4000.0) < 1.0) at4k = i;
    REQUIRE (at4k > 0);
    CHECK (steps[(size_t) at4k].state == as::StepState::Blind);
    CHECK (steps[(size_t) at4k - 1].state == as::StepState::Read);
    CHECK_FALSE (steps[(size_t) at4k - 1].aliases());
    CHECK (steps[(size_t) at4k + 1].aliases());
    // So it may start at 4 kHz, or at 5 kHz: the verdict says between, the figure "by".
    CHECK (r.view().scanVerdict() == "Aliasing starts between 3.2 kHz and 5.0 kHz");
    CHECK (r.view().summary().heroLabel == "Aliasing by");
    CHECK (r.view().summary().heroValue == "5.0");
}

TEST_CASE ("Alias scan in Scope's window (#63): a clean plugin reads no aliasing up to the top")
{
    ScanRig r;
    r.scan ([] (double x) { return 0.7 * x; });
    // The top two steps' folds land on the tone or at Nyquist ("n/a"): the
    // verdict goes as far as a step was read, and no further.
    const auto& steps = r.view().scanSteps();
    REQUIRE (steps.size() >= 3);
    CHECK (steps.back().state == as::StepState::Blind);
    CHECK (steps[steps.size() - 2].state == as::StepState::Blind);
    CHECK (r.view().scanVerdict() == "No aliasing found up to " + as::hzText (steps[steps.size() - 3].hz));
    CHECK (r.view().scanVerdict() == "No aliasing found up to 13 kHz");
    CHECK (r.view().summary().heroLabel == "No aliasing up to");
    CHECK (r.view().summary().heroValue == "13");
}

TEST_CASE ("Alias scan in Scope's window (#63): saved with the project, the scan and its verdict come back")
{
    juce::MemoryBlock saved;
    std::vector<as::Step> steps;
    {
        ScanRig r;
        r.scan (hardClip);
        steps = r.view().scanSteps();
        REQUIRE (r.view().scanVerdict() == "Aliasing starts at 1.0 kHz");
        r.e->pushStateForTest();
        saved = stateOf (*r.p);
    }
    auto q = prepared();
    q->setStateInformation (saved.getData(), (int) saved.getSize());
    auto e = openPostUi (*q);
    auto& v = e->content().harmonicsView();
    CHECK (v.scanMode());
    CHECK (v.scanButtonForTest().getToggleState());
    CHECK_FALSE (v.scanRunning());
    CHECK (q->lastCommandForTest().testToneActive == 0u);   // a load never starts a tone
    REQUIRE (v.scanSteps().size() == steps.size());
    for (size_t i = 0; i < steps.size(); ++i)
    {
        CAPTURE (i);
        CHECK (v.scanSteps()[i].state == steps[i].state);
        CHECK (v.scanSteps()[i].aliasDb == doctest::Approx (steps[i].aliasDb).epsilon (1e-4));
    }
    CHECK (v.scanVerdict() == "Aliasing starts at 1.0 kHz");

    // A project from before the scan: Scan off, nothing kept.
    auto old = prepared();
    auto eo = openPostUi (*old);
    CHECK_FALSE (eo->content().harmonicsView().scanMode());
    CHECK (eo->content().harmonicsView().scanSteps().empty());
}

TEST_CASE ("Alias scan in Scope's window (#63): stopped part-way it keeps what it read; Scan off, Measure plays the TONE knob's tone")
{
    ScanRig r;
    toggle (r.view().scanButtonForTest());
    r.e->setToneActiveForTest (true);
    for (int i = 0; i < 100 && r.view().scanRunning() && ! r.view().scanStatus().startsWith ("Step 4 "); ++i)
        if (! r.frame (hardClip)) break;
    REQUIRE (r.view().scanStatus().startsWith ("Step 4 "));
    r.e->setToneActiveForTest (false);
    CHECK_FALSE (r.view().scanRunning());
    CHECK (r.view().scanStatus() == "Stopped after 3 of " + juce::String ((int) as::planHz().size()) + " steps");
    CHECK (r.view().scanVerdict().isEmpty());   // no onset among them, and no "none found" yet

    // Turning Scan off while measuring stops the tone; Measure then plays the knob's tone.
    toggle (r.view().scanButtonForTest());
    r.e->setToneActiveForTest (true);
    REQUIRE (r.p->lastCommandForTest().testToneActive == 1u);
    CHECK (r.p->lastCommandForTest().testToneFrequency
           == doctest::Approx (pns::HarmonicsEngine::toneHz (pns::analysis::kDefaultToneHz, pnst::kSR)));
    toggle (r.view().scanButtonForTest());   // Scan on, mid-measure: the tone stops
    CHECK_FALSE (r.e->isStimulusActiveForTest());
    CHECK (r.p->lastCommandForTest().testToneActive == 0u);
}

TEST_CASE ("Alias scan in Scope's window (#63): Scan sits in the readout panel, clear of its title and its first row, at any size")
{
    for (auto [w, h] : { std::pair { 1280, 800 }, std::pair { biltroy::theme::size::windowMinW, biltroy::theme::size::windowMinH } })
    {
        CAPTURE (w);
        ScanRig r;
        r.e->setSize (w, h);
        r.e->setToneActiveForTest (true);
        for (int i = 0; i < 4; ++i) r.frame (hardClip);   // a result: the panel and the band show
        auto& v = r.view();
        const auto btn = v.scanButtonForTest().getBounds();
        const auto panel = v.panelForTest();
        CHECK (v.scanButtonForTest().isVisible());
        CHECK (panel.contains (btn));
        // The first section's title, in the readouts' font, ends left of it...
        juce::GlyphArrangement ga;
        ga.addLineOfText (scope::theme::plotStyle().legendFont, "DISTORTION (THD)", 0.0f, 0.0f);
        const float titleRight = (float) (panel.getX() + HarmonicsView::kPanelPad) + ga.getBoundingBox (0, -1, true).getWidth();
        CHECK ((float) btn.getX() >= titleRight + 2.0f);
        // ...and the first value row (drawn from 1 px over y + 22) starts under it.
        CHECK (btn.getBottom() <= panel.getY() + 8 + 14 - 1);
        // The title row is as it was: the THD+N band and the title keep their room.
        CHECK_FALSE (btn.intersects (v.bandButtonForTest (0).getBounds()));
    }
}

TEST_CASE ("Alias scan in Scope's window (#63): leaving the tab stops a scan, and the tone with it")
{
    ScanRig r;
    toggle (r.view().scanButtonForTest());
    r.e->setToneActiveForTest (true);
    for (int i = 0; i < 40 && r.view().scanStepIndexForTest() < 1; ++i) REQUIRE (r.frame (hardClip));
    REQUIRE (r.view().scanStepIndexForTest() == 1);
    r.e->selectTabForTest (PostTabs::TabSpectrum);
    CHECK_FALSE (r.view().scanRunning());
    CHECK (r.p->lastCommandForTest().testToneActive == 0);
    CHECK (r.view().scanStatus() == "Stopped after 1 of 17 steps");
}

TEST_CASE ("Alias scan in Scope's window (#63): a new LEVEL mid-scan starts it over, and the verdict says the level")
{
    ScanRig r;
    toggle (r.view().scanButtonForTest());
    r.e->setToneActiveForTest (true);
    for (int i = 0; i < 40 && r.view().scanStepIndexForTest() < 2; ++i) REQUIRE (r.frame (hardClip));
    REQUIRE (r.view().scanStepIndexForTest() == 2);
    r.e->setToneLevelForTest (-12.0);
    CHECK (r.view().scanRunning());
    CHECK (r.view().scanStepIndexForTest() == 0);
    for (int i = 0; i < 400 && r.frame (hardClip); ++i) {}
    CHECK_FALSE (r.view().scanRunning());
    CHECK (r.view().scanStatus() == "Tone at -12.0 dBFS; counted from -60 dB below it");
    CHECK (r.view().summary().text.contains ("-12.0 dBFS"));
    // Saved with it.
    juce::ValueTree v ("Harmonics");
    r.view().saveState (v);
    ScanRig again;
    again.view().loadState (v);
    CHECK (again.view().scanStatus() == "Tone at -12.0 dBFS; counted from -60 dB below it");
}

TEST_CASE ("Alias scan in Scope's window (#63): a step with no reading in time is skipped, and the scan ends with the tone off")
{
    ScanRig r;
    double now = 1000.0;
    r.view().setClockForTest ([&now] { return now; });
    toggle (r.view().scanButtonForTest());
    r.e->setToneActiveForTest (true);
    // A plugin putting out NaN: every frame dropped, nothing ever read.
    const auto nanOut = [] (double) { return std::numeric_limits<double>::quiet_NaN(); };
    for (int i = 0; i < 2000 && r.frame (nanOut); ++i) now += 1.0;
    CHECK_FALSE (r.view().scanRunning());
    CHECK (r.p->lastCommandForTest().testToneActive == 0);
    CHECK (r.view().scanVerdict() == "No step could be read");
    for (const auto& st : r.view().scanSteps()) CHECK (st.state == pns::aliasscan::StepState::NoReading);
    // Said as what it is: no clean reading came in, from either side; not a
    // plugin burying the tone.
    CHECK (r.view().summary().text.contains ("no clean reading of the tone came in time"));
    CHECK_FALSE (r.view().summary().text.contains ("isn't coming through"));
}

TEST_CASE ("Alias scan in Scope's window (#63): Export gives the scan's steps, and Store is off while Scan shows")
{
    // Before any scan: the level is LEVEL's.
    {
        ScanRig r0;
        r0.e->setToneLevelForTest (-12.0);
        toggle (r0.view().scanButtonForTest());
        bool level = false;
        for (const auto& kv : r0.view().exportTable().settings)
            if (kv.first == "Tone level (dBFS)") level = kv.second == "-12.0";
        CHECK (level);
        juce::ValueTree v ("Harmonics");
        r0.view().saveState (v);
        CHECK_FALSE (v.hasProperty ("aliasScanLevelDb"));
    }
    // Mid-scan, with the bars' reading in hand: still not a curve to store.
    {
        ScanRig r1;
        for (int i = 0; i < 6; ++i) { r1.e->setToneActiveForTest (true); r1.frame (hardClip); }
        REQUIRE (r1.view().storableForTest());   // Scan off: the bars store, as before
        r1.e->setToneActiveForTest (false);
        toggle (r1.view().scanButtonForTest());
        r1.e->setToneActiveForTest (true);
        for (int i = 0; i < 40 && r1.view().scanStepIndexForTest() < 2; ++i) r1.frame (hardClip);
        REQUIRE (r1.view().scanRunning());
        CHECK_FALSE (r1.view().storableForTest());
    }
    ScanRig r;
    r.scan (hardClip);
    REQUIRE_FALSE (r.view().scanRunning());
    CHECK_FALSE (r.view().storableForTest());
    const auto t = r.view().exportTable();
    REQUIRE (t.x.size() == 17);
    CHECK (t.x.front() == doctest::Approx (500.0));
    CHECK (t.xName == "Tone (Hz)");
    REQUIRE (t.columns.size() == 4);
    CHECK (std::isfinite (t.columns[0].values[3]));   // 1 kHz read
    // The verdict rebuilds from the table: the first step that counts is where it starts.
    int first = -1;
    for (size_t i = 0; i < t.x.size() && first < 0; ++i) if (t.columns[2].values[i] == 1.0) first = (int) i;
    CHECK (first == 3);
    bool hasVerdict = false;
    for (const auto& kv : t.settings) if (kv.second == "Aliasing starts at 1.0 kHz") hasVerdict = true;
    CHECK (hasVerdict);
    // Scan off: the bars' own table and Store, as before.
    toggle (r.view().scanButtonForTest());
    CHECK (r.view().exportTable().xName != "Tone (Hz)");
}

TEST_CASE ("Alias scan in Scope's window (#63): aliasing from the first step says at or below it, in the verdict and the banner")
{
    ScanRig r;
    r.scan ([] (double x) { return std::max (-0.2, std::min (0.2, x)); });
    REQUIRE_FALSE (r.view().scanRunning());
    CHECK (r.view().scanVerdict() == "Aliasing starts at or below 500 Hz");
    CHECK (r.view().summary().heroLabel == "Aliasing by");
    CHECK (r.view().summary().heroValue == "500");
}
