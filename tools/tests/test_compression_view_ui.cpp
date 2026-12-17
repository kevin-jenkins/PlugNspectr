// The Compression tab in Scope (kevin-jenkins/biltroy-bench-backlog#108, with
// #69's ramp): level in vs out beside the gain change over the ramp's range,
// the ways up and down in two colours, the ramp's settings sent to Pre and
// saved with the project. PlugNspectr Post keeps 1.x's one square plot.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Theme/ScopePlotStyle.h"
#include "Theme/ScopeTheme.h"
#include "Frame/FrameLayout.h"
#include "Views/TransferView.h"
#include "well_edges.h"

#include <cstring>
#include <functional>
#include <limits>
#include <memory>

namespace
{
using P  = PlugNspectrPostProcessor;
using E  = pns::TransferEngine;
using Setting = BiltroyScopeProcessor::RoleSetting;

struct ScopeRig
{
    scope::RoleShared shared;
    BiltroyScopeProcessor p;
    std::unique_ptr<BiltroyScopeEditor> e;

    ScopeRig()
    {
        std::memset ((void*) &shared, 0, sizeof (shared));
        p.attachRoleForTest (&shared);
        p.prepareToPlay (48000.0, 512);
        p.setRoleSetting (Setting::Post);
    }
    TransferView& open()
    {
        e.reset (dynamic_cast<BiltroyScopeEditor*> (p.createEditor()));
        REQUIRE (e != nullptr);
        REQUIRE (e->frameForTest() != nullptr);
        auto& tabs = e->frameForTest()->contentForTest();
        tabs.switchTab (PostTabs::TabTransfer);
        return tabs.transferView();
    }
};

void fill (P::TransferResult& t, E::Curve c, double lo, double hi, const std::function<double (double)>& f)
{
    for (int b = 0; b < E::kBins; ++b)
    {
        const double in = E::kMinDb + b * E::kBinW;
        if (in < lo - 1e-9 || in > hi + 1e-9) continue;
        t.outDb[c][(size_t) b] = (float) f (in);
        t.valid[c][(size_t) b] = true;
    }
}
std::function<double (double)> gate (double threshold) { return [=] (double x) { return x < threshold ? x - 20.0 : x; }; }
std::function<double (double)> comp (double t, double r) { return [=] (double x) { return x <= t ? x : t + (x - t) / r; }; }

int countColour (const juce::Image& img, juce::Colour c, juce::Rectangle<int> in)
{
    int n = 0;
    for (int y = in.getY(); y < in.getBottom(); ++y)
        for (int x = in.getX(); x < in.getRight(); ++x)
            n += img.getPixelAt (x, y).getARGB() == c.getARGB() ? 1 : 0;
    return n;
}
} // namespace

TEST_CASE ("Compression (#108): Scope shows level in vs out beside the gain change")
{
    ScopeRig r;
    auto& tv = r.open();
    for (auto size : { juce::Point<int> (1280, 800), juce::Point<int> (960, 600), juce::Point<int> (2560, 1600) })
    {
        CAPTURE (size.x);
        r.e->setSize (size.x, size.y);
        REQUIRE (tv.isVisible());
        const auto level = tv.levelPlotRectForTest(), gain = tv.gainPlotRectForTest();
        CHECK (level.getWidth() > 150.0f);
        CHECK (level.getRight() < gain.getX());                   // side by side, apart
        CHECK (gain.getWidth() > level.getWidth());               // the gain change is the wider
        CHECK (std::abs (level.getY() - gain.getY()) < 0.5f);     // top-aligned
        CHECK (tv.getLocalBounds().toFloat().contains (level.getUnion (gain)));
    }
}

TEST_CASE ("Compression (#108): the plots span the RMS levels the ramp fills, out to 5 dB")
{
    // A sine's RMS is 3 dB under the peak the ramp is set in.
    P p;
    p.prepareToPlay (48000.0, 512);
    TransferView v (p);
    v.setSize (1100, 500);
    CHECK (v.inputRangeForTest() == juce::Range<float> (-65.0f, 0.0f));
    v.setRamp ({ -95.0, -12.0, 1000.0, 6.0, true });
    CHECK (v.inputRangeForTest() == juce::Range<float> (-100.0f, -15.0f));
    v.setRamp ({ -40.5, -39.5, 1000.0, 6.0, false });
    CHECK (v.inputRangeForTest() == juce::Range<float> (-50.0f, -40.0f));
}

TEST_CASE ("Compression (#108): the ways up and down draw in two colours; one way, in Post's alone")
{
    P p;
    p.prepareToPlay (48000.0, 512);
    TransferView v (p);
    auto s = scope::theme::plotStyle();
    s.post = juce::Colour (0xff10e020);          // sentinels nothing else draws
    s.postAverage = juce::Colour (0xffe01090);
    s.glow = false;
    v.setPlotStyle (s);
    v.setSize (1100, 520);

    P::TransferResult t {};
    fill (t, E::AllWindows, -60.0, 0.0, gate (-45.0));
    fill (t, E::Rising,     -60.0, 0.0, gate (-40.0));
    fill (t, E::Falling,    -60.0, 0.0, gate (-50.0));
    v.setTransferForTest (t);
    auto img = v.createComponentSnapshot (v.getLocalBounds());
    const auto level = v.levelPlotRectForTest().toNearestInt(), gain = v.gainPlotRectForTest().toNearestInt();
    CHECK (countColour (img, s.post, level) > 40);
    CHECK (countColour (img, s.postAverage, level) > 40);
    CHECK (countColour (img, s.post, gain) > 40);
    CHECK (countColour (img, s.postAverage, gain) > 40);

    // Only the way up (today's ramp, which jumps back): one curve, in Post's colour.
    P::TransferResult up {};
    fill (up, E::AllWindows, -60.0, 0.0, comp (-20.0, 4.0));
    fill (up, E::Rising,     -60.0, 0.0, comp (-20.0, 4.0));
    v.setTransferForTest (up);
    img = v.createComponentSnapshot (v.getLocalBounds());
    CHECK (countColour (img, s.post, level) > 40);
    CHECK (countColour (img, s.postAverage, v.getLocalBounds()) == 0);
}

TEST_CASE ("Compression (#108): the finding names the knee and ratio, and hysteresis when the ways differ")
{
    P p;
    p.prepareToPlay (48000.0, 512);
    TransferView v (p);
    CHECK (v.summary().text == "Press Measure  -  Pre ramps a tone up in level to map how hard your plugin compresses.");

    P::TransferResult t {};
    fill (t, E::AllWindows, -60.0, 0.0, comp (-20.0, 4.0));
    v.setTransferForTest (t);
    auto s = v.summary();
    CHECK (s.text == "Starts compressing near -19 dB  -  ratio about 4.0:1");
    CHECK (s.heroValue == "4.0");
    CHECK (s.heroUnit == ":1");

    P::TransferResult flat {};
    fill (flat, E::AllWindows, -60.0, 0.0, [] (double x) { return x; });
    v.setTransferForTest (flat);
    // The range the ramp plays, in RMS: the default ramp peaks at 0 dBFS.
    CHECK (v.summary().text == "No compression across the measured range  -  -60 to -3 dB");

    fill (t, E::Rising,  -60.0, 0.0, gate (-40.0));
    fill (t, E::Falling, -60.0, 0.0, gate (-50.0));
    v.setTransferForTest (t);
    s = v.summary();
    CHECK (s.text == "Starts compressing near -19 dB  -  ratio about 4.0:1  -  up to 20.0 dB different coming down (slow release or hysteresis)");
    const auto f = v.fitForTest();   // the input range where the ways differ
    CHECK (f.hystFromDb == doctest::Approx (-50.0));
    CHECK (f.hystToDb < -40.0f);
}

TEST_CASE ("Compression (#69): the ramp's settings are kept to what Pre plays")
{
    using R = TransferView::Ramp;
    auto s = TransferView::sanitize ({ -140.0, 12.0, 20.0, 600.0, true });
    CHECK (s.startDb == -100.0);
    CHECK (s.endDb == 0.0);
    CHECK (s.toneHz == 100.0);
    CHECK (s.seconds == 60.0);
    CHECK (s.back);

    s = TransferView::sanitize ({ -30.0, -29.5, 1000.0, 6.0, false });   // the end pushed up, 1 dB apart
    CHECK (s.startDb == -30.0);
    CHECK (s.endDb == -29.0);
    s = TransferView::sanitize ({ 0.0, 0.0, 1000.0, 6.0, false });        // at the top, the start moves down
    CHECK (s.startDb == -1.0);
    CHECK (s.endDb == 0.0);

    const double nan = std::numeric_limits<double>::quiet_NaN();
    s = TransferView::sanitize ({ nan, nan, nan, nan, false });
    CHECK (s == R {});
}

TEST_CASE ("Compression (#69): Measure sends the ramp's settings to Pre, and new ones go at once")
{
    ScopeRig r;
    auto& tv = r.open();
    auto& post = r.p.postProcessor();
    tv.setRamp ({ -90.0, -6.0, 250.0, 12.0, true });
    tv.setMeasureForTest (true);
    auto c = post.lastCommandForTest();
    CHECK (c.dynMeasureMode == (uint32_t) pns::StimLevelRamp);
    CHECK (c.rampStartDb == -90.0);
    CHECK (c.rampEndDb == -6.0);
    CHECK (c.rampToneHz == 250.0);
    CHECK (c.rampSeconds == 12.0);
    CHECK (c.rampBack == 1u);

    const auto id = c.stimulusId;
    tv.setRamp ({ -70.0, -6.0, 250.0, 12.0, true });
    c = post.lastCommandForTest();
    CHECK (c.rampStartDb == -70.0);
    CHECK (c.stimulusId != id);   // Post averages again once Pre plays them

    tv.setMeasureForTest (false);
    CHECK (post.lastCommandForTest().dynMeasureMode == 0u);
}

TEST_CASE ("Compression (#69): the ramp's settings survive save and reopen")
{
    juce::MemoryBlock blob;
    {
        ScopeRig a;
        a.open().setRamp ({ -84.0, -3.0, 2000.0, 20.0, true });
        a.e.reset();   // closing the editor hands its state to the processor
        a.p.getStateInformation (blob);
    }
    ScopeRig b;
    b.p.setStateInformation (blob.getData(), (int) blob.getSize());
    const auto& got = b.open().ramp();
    CHECK (got == TransferView::Ramp { -84.0, -3.0, 2000.0, 20.0, true });
}

TEST_CASE ("Compression (#108, #55): a frozen curve saved by 1.x (-60..0 dB) comes in as the first slot, in place")
{
    auto pp = std::make_unique<P>();   // on the heap: two processors overflow the test thread's stack
    auto& p = *pp;
    p.prepareToPlay (48000.0, 512);
    p.references().allowLegacy (p.stateGeneration());   // as a version-1 state does
    TransferView v (p);
    std::array<float, P::kDynBins> old {};
    std::array<bool,  P::kDynBins> valid {};
    for (int b = 0; b < P::kDynBins; ++b) { old[(size_t) b] = -60.0f + 0.5f * (float) b - 1.0f; valid[(size_t) b] = b % 2 == 0; }
    juce::ValueTree t ("Compression");
    t.setProperty ("frozen", true, nullptr);
    t.setProperty ("frozenCurve", pns::state::encodeFloats (old.data(), old.size()), nullptr);
    t.setProperty ("frozenValid", pns::state::encodeBools (valid), nullptr);
    v.loadState (t);
    REQUIRE (v.hasFrozen());
    CHECK (v.ramp() == TransferView::Ramp {});   // no ramp saved: the default

    const auto c = p.references().slot (pns::refs::Tab::Compression, 0);
    REQUIRE (c.has_value());
    CHECK (c->name == "Frozen");
    const auto& curve = *c->get ("out");
    const auto& bits  = *c->get ("valid");
    REQUIRE (curve.size() == (size_t) E::kBins);
    const int from = (int) ((-60.0f - E::kMinDb) / E::kBinW);
    for (int b = 0; b < from; ++b) CHECK (bits[(size_t) b] == 0.0f);
    for (int b = 0; b < P::kDynBins; ++b)
    {
        CHECK (curve[(size_t) (from + b)] == old[(size_t) b]);
        CHECK ((bits[(size_t) (from + b)] == 1.0f) == valid[(size_t) b]);
    }

    // Saved again, the old keys are gone: the store has it.
    juce::ValueTree saved ("Compression");
    v.saveState (saved);
    for (auto key : { "frozen", "frozenCurve", "frozenValid", "frozenCurveFull", "frozenValidFull" })
        CHECK_FALSE (saved.hasProperty (key));

    // Neither length: dropped.
    auto q = std::make_unique<P>();
    q->references().allowLegacy (q->stateGeneration());
    TransferView w (*q);
    t.setProperty ("frozenCurve", pns::state::encodeFloats (old.data(), 50), nullptr);
    w.loadState (t);
    CHECK_FALSE (w.hasFrozen());
}

TEST_CASE ("Compression (#108): render the Scope tab for a look (PNS_RENDER_DIR)")
{
    const auto dir = juce::SystemStats::getEnvironmentVariable ("PNS_RENDER_DIR", {});
    if (dir.isEmpty()) return;
    ScopeRig r;
    auto& tv = r.open();
    tv.setRamp ({ -80.0, 0.0, 1000.0, 6.0, true });
    P::TransferResult t {};
    // A compressor whose release holds some reduction on the way down.
    fill (t, E::AllWindows, -80.0, 0.0, comp (-22.0, 4.0));
    fill (t, E::Rising,     -80.0, 0.0, comp (-20.0, 4.0));
    fill (t, E::Falling,    -80.0, 0.0, comp (-26.0, 4.0));
    tv.setTransferForTest (t);
    tv.setCursorForTest ((int) tv.gainPlotRectForTest().getCentreX());
    for (auto size : { juce::Point<int> (1280, 800), juce::Point<int> (960, 600) })
    {
        r.e->setSize (size.x, size.y);
        tv.setTransferForTest (t);
        tv.setCursorForTest ((int) tv.gainPlotRectForTest().getCentreX());
        const auto img = r.e->createComponentSnapshot (r.e->getLocalBounds());
        juce::File f = juce::File (dir).getChildFile ("compression-" + juce::String (size.x) + ".png");
        f.deleteFile();
        juce::FileOutputStream os (f);
        juce::PNGImageFormat().writeImageToStream (img, os);
    }
}

//==============================================================================
// Review fixes (#108)
namespace
{
constexpr double kSineRms = 3.0103;   // a sine's RMS under its peak: the ramp is set in peak dBFS, the bins are RMS
struct ScopeView
{
    P p;
    std::unique_ptr<TransferView> v;
    ScopeView()
    {
        p.prepareToPlay (48000.0, 512);
        v = std::make_unique<TransferView> (p);
        v->setSize (1100, 520);
    }
};
} // namespace

TEST_CASE ("Compression review: a ramp's peak levels read as the RMS bins it fills")
{
    ScopeView s;
    s.v->setRamp ({ -20.0, -17.0, 1000.0, 6.0, false });
    P::TransferResult t {};
    fill (t, E::AllWindows, -20.0 - kSineRms, -17.0 - kSineRms, [] (double x) { return x; });
    s.v->setTransferForTest (t);
    const auto f = s.v->fitForTest();
    CHECK (f.measured);
    CHECK (f.fromDb == doctest::Approx (-23.0).epsilon (0.02));
    CHECK (s.v->summary().text.startsWith ("No compression"));
}

TEST_CASE ("Compression review: a ramp that starts above the threshold says so, not a knee at its start")
{
    ScopeView s;
    s.v->setRamp ({ -30.0, 0.0, 1000.0, 6.0, false });
    P::TransferResult t {};
    fill (t, E::AllWindows, -30.0 - kSineRms, -kSineRms, comp (-40.0, 4.0));
    s.v->setTransferForTest (t);
    const auto text = s.v->summary().text;
    CAPTURE (text);
    CHECK (text.startsWith ("Already compressing at -33 dB, where the ramp starts"));
}

TEST_CASE ("Compression review: a way down that differs is named as a slow release or hysteresis")
{
    ScopeView s;
    P::TransferResult t {};
    fill (t, E::AllWindows, -63.0, -3.0, comp (-20.0, 4.0));
    fill (t, E::Rising,     -63.0, -3.0, comp (-20.0, 4.0));
    fill (t, E::Falling,    -63.0, -3.0, comp (-26.0, 4.0));
    s.v->setTransferForTest (t);
    const auto text = s.v->summary().text;
    CAPTURE (text);
    CHECK (text.endsWith ("(slow release or hysteresis)"));
    CHECK (text.length() < 125);   // the headline's supporting line stays short
}

TEST_CASE ("Compression review: the gain plot's ticks always include 0 dB")
{
    ScopeView s;
    P::TransferResult t {};
    fill (t, E::AllWindows, -60.0, 0.0, [] (double x) { return x + 3.2 - 17.7 * std::max (0.0, (x + 60.0) / 60.0); });
    s.v->setTransferForTest (t);
    const auto a = s.v->gainAxisForTest();
    CAPTURE (a.lo); CAPTURE (a.hi); CAPTURE (a.step);
    CHECK (a.lo <= -14.5f);
    CHECK (a.hi >= 3.2f);
    CHECK (std::fmod (std::abs (a.lo), a.step) == doctest::Approx (0.0));   // ticks from lo by step land on 0
}

TEST_CASE ("Compression review: curves are read over the ramp they were measured with, not new settings")
{
    // New settings reach Pre (and empty the curves) only when Measure sends
    // them; a host load or a knob before that leaves the old curves.
    ScopeView s;
    std::vector<float> pre (4096), post (4096);
    for (int k = 0; k < 20; ++k)   // a ramp of blocks, -50 to -12 dBFS peak
    {
        const float a = juce::Decibels::decibelsToGain (-50.0f + 2.0f * (float) k);
        for (size_t i = 0; i < pre.size(); ++i) pre[i] = post[i] = a * (float) std::sin (0.13 * (double) i);
        s.p.injectDynamicsBlock (pre.data(), post.data(), (int) pre.size());
    }
    s.v->update();
    REQUIRE (s.v->fitForTest().measured);
    const auto before = s.v->inputRangeForTest();

    s.v->setRamp ({ -30.0, 0.0, 1000.0, 6.0, false });
    s.v->update();
    CHECK (s.v->inputRangeForTest() == before);
    CHECK (s.v->fitForTest().measured);
}

TEST_CASE ("Compression review (#55): an older project's whole -100..0 dB curve comes in, and 1.x's slice when it's unreadable")
{
    ScopeView s;
    std::array<float, E::kBins> out {};
    std::array<bool,  E::kBins> valid {};
    for (int b = 0; b < E::kBins; ++b) { out[(size_t) b] = E::kMinDb + (float) b * E::kBinW - 1.0f; valid[(size_t) b] = true; }
    std::array<bool, P::kDynBins> slice {};
    slice.fill (true);
    const int from = E::kBins - P::kDynBins;
    juce::ValueTree saved ("Compression");
    saved.setProperty ("frozen", true, nullptr);
    saved.setProperty ("frozenCurve", pns::state::encodeFloats (out.data() + from, (size_t) P::kDynBins), nullptr);
    saved.setProperty ("frozenValid", pns::state::encodeBools (slice), nullptr);
    saved.setProperty ("frozenCurveFull", pns::state::encodeFloats (out.data(), out.size()), nullptr);
    saved.setProperty ("frozenValidFull", pns::state::encodeBools (valid), nullptr);

    auto firstValid = [] (const pns::refs::Curve& c)
    {
        const auto& v = *c.get ("valid");
        for (size_t b = 0; b < v.size(); ++b) if (v[b] == 1.0f) return (int) b;
        return -1;
    };
    for (bool full : { true, false })
    {
        CAPTURE (full);
        if (! full) saved.setProperty ("frozenCurveFull", "not a curve", nullptr);   // unreadable: 1.x's slice still loads
        auto p = std::make_unique<P>();   // on the heap, beside ScopeView's
        p->references().allowLegacy (p->stateGeneration());
        TransferView v (*p);
        v.loadState (saved);
        REQUIRE (v.hasFrozen());
        CHECK (firstValid (*p->references().slot (pns::refs::Tab::Compression, 0)) == (full ? 0 : from));
    }
}

TEST_CASE ("Compression review: an upside-down or unreadable saved ramp plays the default")
{
    CHECK (TransferView::sanitize ({ -10.0, -50.0, 1000.0, 6.0, false }) == TransferView::Ramp {});
    ScopeView s;
    juce::ValueTree t ("Compression");
    t.setProperty ("rampStartDb", "abc", nullptr);
    t.setProperty ("rampEndDb", "", nullptr);
    t.setProperty ("rampToneHz", "x1", nullptr);
    s.v->loadState (t);
    CHECK (s.v->ramp() == TransferView::Ramp {});
}

TEST_CASE ("Compression review: a locked cursor left between the plots by a resize reads the nearer plot")
{
    ScopeView s;
    P::TransferResult t {};
    fill (t, E::AllWindows, -63.0, -3.0, comp (-20.0, 4.0));
    s.v->setTransferForTest (t);
    const auto l = s.v->levelPlotRectForTest(), g = s.v->gainPlotRectForTest();
    s.v->setCursorForTest ((int) (g.getX() - 3.0f));   // in the gap, nearer the gain plot
    CHECK (s.v->cursorInputDbForTest() == doctest::Approx (s.v->inputRangeForTest().getStart()).epsilon (0.01));
    s.v->setCursorForTest ((int) (l.getRight() + 3.0f));   // nearer the level plot
    CHECK (s.v->cursorInputDbForTest() == doctest::Approx (s.v->inputRangeForTest().getEnd()).epsilon (0.01));
}

TEST_CASE ("Compression review: a stored curve alone still gets its legend")
{
    ScopeView s;
    P::TransferResult t {};
    fill (t, E::AllWindows, -63.0, -3.0, comp (-20.0, 4.0));
    s.v->setTransferForTest (t);
    s.v->freezeForTest();
    s.v->setTransferForTest ({});
    const auto items = s.v->legendForTest();
    REQUIRE (items.size() == 2);
    CHECK (items[1].name == "Curve 1");
    CHECK (items[1].dashed);
    CHECK (items[1].dash == 1);   // "No change" keeps the first pattern
    CHECK (items[0].dash == 0);
}

//==============================================================================
// The ramp's controls (#69): FROM and TONE in the dock, the way back and the
// speed in the tab's toolbar. The defaults are today's ramp.
TEST_CASE ("Compression (#69): the dock's knobs are FROM and TONE, and turn the ramp")
{
    ScopeRig r;
    auto& tv = r.open();
    auto& tabs = r.e->frameForTest()->contentForTest();
    auto panel = tabs.testPanel (PostTabs::TabTransfer);
    CHECK (panel.signal == "Level ramp");
    REQUIRE (panel.knobs.size() == 2);
    CHECK (panel.knobs[0].label == "FROM");
    CHECK (panel.knobs[1].label == "TONE");
    CHECK (panel.knobs[0].get() == -60.0);
    CHECK (panel.knobs[1].get() == 1000.0);
    CHECK (panel.knobs[0].range.start == -100.0);
    CHECK (panel.knobs[0].range.end == -1.0);   // every start sanitize allows below a 0 dBFS end
    CHECK (panel.knobs[1].range.convertFrom0to1 (0.5) == doctest::Approx (1000.0));
    CHECK (panel.knobs[0].text (-80.0) == "-80 dB");
    CHECK (panel.knobs[1].text (2000.0) == "2.0 kHz");

    tv.setMeasureForTest (true);
    panel.knobs[0].set (-80.0);
    panel.knobs[1].set (2000.0);
    CHECK (tv.ramp().startDb == -80.0);
    CHECK (tv.ramp().toneHz == 2000.0);
    const auto c = r.p.postProcessor().lastCommandForTest();   // straight to Pre while measuring
    CHECK (c.rampStartDb == -80.0);
    CHECK (c.rampToneHz == 2000.0);
    tv.setMeasureForTest (false);
}

TEST_CASE ("Compression (#69): the toolbar sets the way back and the speed; the defaults are today's ramp")
{
    ScopeRig r;
    auto& tv = r.open();
    CHECK (tv.rampControlsShownForTest());
    CHECK (tv.ramp() == TransferView::Ramp {});
    CHECK (tv.wayForTest() == 0);     // up only
    CHECK (tv.speedForTest() == 1);   // fast: 6 s

    tv.clickWayForTest (1);
    CHECK (tv.ramp().back);
    tv.clickSpeedForTest (0);
    CHECK (tv.ramp().seconds == TransferView::kSlowRampSeconds);
    CHECK (tv.wayForTest() == 1);
    CHECK (tv.speedForTest() == 0);

    tv.setRamp ({ -60.0, 0.0, 1000.0, 12.0, false });   // a saved length neither names
    CHECK (tv.speedForTest() == -1);
    CHECK (tv.wayForTest() == 0);
}

TEST_CASE ("Compression (#69): the toolbar's labels fit their segments")
{
    ScopeRig r;
    auto& tv = r.open();
    for (const auto& b : tv.rampButtonsForTest())
    {
        CAPTURE (b->getButtonText());
        // In the font the frame's look draws them in, 8 px in each side
        // (scope::ControlsLookAndFeel::drawButtonText).
        juce::GlyphArrangement ga;
        ga.addLineOfText (b->getLookAndFeel().getTextButtonFont (*b, b->getHeight()), b->getButtonText(), 0.0f, 0.0f);
        CHECK (ga.getBoundingBox (0, -1, true).getWidth() + 16.0f <= (float) b->getWidth());
    }
}

TEST_CASE ("Compression (#69): the toolbar is the TEST tabs' row, in the frame's look (#119, #125)")
{
    ScopeRig r;
    auto& tv = r.open();
    auto& laf = r.e->frameForTest()->controlsLookForTest();
    CHECK (TransferView::kSegmentH == biltroy::theme::size::segmentHeight);
    CHECK (TransferView::kControlH == biltroy::theme::size::controlHeight);
    for (const auto& b : tv.rampButtonsForTest())
    {
        CAPTURE (b->getButtonText());
        CHECK (&b->getLookAndFeel() == &laf);
        CHECK (b->getHeight() == biltroy::theme::size::segmentHeight);
    }
    const auto mid = tv.rampButtonsForTest()[0]->getBounds().getCentreY();
    for (auto* b : tv.toolbarButtonsForTest())   // Store, and Measure where the dock doesn't hold it
    {
        CAPTURE (b->getButtonText());
        CHECK (b->getHeight() == biltroy::theme::size::controlHeight);
        CHECK (tv.getLocalArea (b, b->getLocalBounds()).getCentreY() == mid);
    }

    // Where Distortion has its row: Store doesn't move between the tabs, and
    // the plots (here two, each under its own title) start at the same height.
    auto& c = r.e->frameForTest()->contentForTest();
    r.e->frameForTest()->tabForTest (PostTabIds::TabThd).onClick();
    auto& distStore = c.thdView().freezeButtonForTest();
    const auto distFreeze = c.thdView().getLocalArea (&distStore, distStore.getLocalBounds());
    const float distTop = c.thdView().plotRectForTest().getY();
    r.e->frameForTest()->tabForTest (PostTabIds::TabTransfer).onClick();
    auto* store = tv.toolbarButtonsForTest()[0];
    CHECK (tv.getLocalArea (store, store->getLocalBounds()) == distFreeze);
    CHECK (tv.levelPlotAreaForTest().getY() == distTop);
}

TEST_CASE ("Compression (#69): the dock's readouts fit beside their knobs, over the whole range")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.open();
    auto panel = r.e->frameForTest()->contentForTest().testPanel (PostTabs::TabTransfer);
    const auto f = scope::theme::font (tk::font::knobValue);
    const float room = (float) (scope::frame::kKnobColumnW - tk::size::knob - tk::size::gapSmall);
    for (const auto& k : panel.knobs)
        for (double t = 0.0; t <= 1.0; t += 0.05)
        {
            const auto text = k.text (k.range.convertFrom0to1 (t));
            CAPTURE (text);
            juce::GlyphArrangement ga;
            ga.addLineOfText (f, text, 0.0f, 0.0f);
            CHECK (ga.getBoundingBox (0, -1, true).getWidth() <= room);
        }
}

TEST_CASE ("Compression review (#69): FROM stops 1 dB under the ramp's end, never resetting it")
{
    ScopeRig r;
    auto& tv = r.open();
    tv.setRamp ({ -80.0, -50.0, 1000.0, 6.0, false });   // a saved end below FROM's top
    auto panel = r.e->frameForTest()->contentForTest().testPanel (PostTabs::TabTransfer);
    for (const double v : { -49.0, -47.0, -30.0, -1.0 })   // a fast drag past the end
    {
        CAPTURE (v);
        panel.knobs[0].set (v);
        CHECK (tv.ramp().endDb == -50.0);
        CHECK (tv.ramp().startDb == -51.0);
    }
    panel.knobs[0].set (-70.0);
    CHECK (tv.ramp() == TransferView::Ramp { -70.0, -50.0, 1000.0, 6.0, false });
}

TEST_CASE ("Compression review (#69): a stored curve keeps its whole range when the ramp narrows")
{
    ScopeRig r;
    auto& tv = r.open();
    P::TransferResult t {};
    fill (t, E::AllWindows, -63.0, -3.0, comp (-20.0, 4.0));
    tv.setTransferForTest (t);
    tv.freezeForTest();
    tv.setTransferForTest ({});
    tv.setRamp ({ -30.0, 0.0, 1000.0, 6.0, false });
    CHECK (tv.inputRangeForTest().getStart() <= -63.0f);
}

TEST_CASE ("Compression review (#69): the toolbar's segments are a radio group that toggles on click")
{
    ScopeRig r;
    auto& tv = r.open();
    for (auto* b : tv.rampButtonsForTest())
    {
        CHECK (b->getClickingTogglesState());
        CHECK (b->getRadioGroupId() != 0);
    }
}

TEST_CASE ("Compression (#121): the finding names a gate or a noise floor under the ramp, not a knee there")
{
    ScopeView s;
    s.v->setRamp ({ -97.0, 0.0, 1000.0, 6.0, false });   // RMS -100..-3
    P::TransferResult t {};
    fill (t, E::AllWindows, -100.0, -3.0, [] (double x) { return x < -70.0 ? -140.0 : comp (-20.0, 4.0) (x); });
    s.v->setTransferForTest (t);
    CHECK (s.v->summary().text == "Starts compressing near -19 dB  -  ratio about 4.0:1  -  gated below -70 dB");

    P::TransferResult n {};
    fill (n, E::AllWindows, -100.0, -3.0, [] (double x)
          { return 10.0 * std::log10 (std::pow (10.0, x / 10.0) + std::pow (10.0, -9.0)); });
    s.v->setTransferForTest (n);
    const auto text = s.v->summary().text;
    CAPTURE (text);
    CHECK (text.startsWith ("No compression across the measured range"));
    CHECK (text.contains ("  -  noise floor or upward compression below -8"));

    P::TransferResult e {};   // a 1:2 expander below -50, then 4:1 at -20
    fill (e, E::AllWindows, -100.0, -3.0, [] (double x) { return x < -50.0 ? -50.0 + 2.0 * (x + 50.0) : comp (-20.0, 4.0) (x); });
    s.v->setTransferForTest (e);
    CHECK (s.v->summary().text == "Starts compressing near -19 dB  -  ratio about 4.0:1  -  expanding below -50 dB");
}

TEST_CASE ("Compression in Scope: a curve on the gain plot's floor or top is drawn whole, inside the well (#134)")
{
    namespace we = welledge;
    P p;
    p.prepareToPlay (48000.0, 512);
    TransferView v (p);
    auto s = scope::theme::plotStyle();
    s.post = juce::Colour (0xff10e020);          // sentinels nothing else draws
    s.postAverage = juce::Colour (0xffe01090);
    s.reference = juce::Colour (0xff2040f0);     // the unity line
    s.glow = false;
    v.setPlotStyle (s);
    v.setSize (1100, 520);
    REQUIRE (s.postStroke >= 2.0f);   // two whole rows of it inside the well

    // Curves over the engine's whole range, so each starts at the left edge,
    // in a corner; the cursor's dot on the flat stretch, at the edge.
    auto check = [&] (const std::function<double (double)>& f, bool floor)
    {
        P::TransferResult t {};
        fill (t, E::AllWindows, E::kMinDb, 0.0, f);
        fill (t, E::Rising,     E::kMinDb, 0.0, f);
        v.setTransferForTest (t);
        REQUIRE ((floor ? v.gainAxisForTest().lo : v.gainAxisForTest().hi) == 0.0f);
        const auto gain = v.gainPlotRectForTest(), level = v.levelPlotRectForTest();
        const int left = (int) gain.getX() + 12, w = (int) gain.getWidth() / 3;
        const int top = (int) gain.getY(), bottom = (int) gain.getBottom();

        auto img = v.createComponentSnapshot (v.getLocalBounds());
        if (floor)
        {
            CHECK (countColour (img, s.post, { left, bottom, w, 4 }) == 0);       // nothing under the well
            CHECK (countColour (img, s.post, { left, bottom - 1, w, 1 }) > 50);   // the last row, the zero line's...
            CHECK (countColour (img, s.post, { left, bottom - 2, w, 1 }) > 50);   // ...and the one above: the whole stroke
        }
        else
        {
            CHECK (countColour (img, s.post, { left, top - 4, w, 4 }) == 0);      // nothing above the well
            CHECK (countColour (img, s.post, { left, top, w, 1 }) > 50);
            CHECK (countColour (img, s.post, { left, top + 1, w, 1 }) > 50);
        }
        // Nor in the corners, where the curves and the unity line start and end.
        CHECK (we::outside (img, we::fromRect (gain),  s.wellRadius, we::hue (s.post)) == 0);
        CHECK (we::outside (img, we::fromRect (level), s.wellRadius, we::hue (s.post)) == 0);
        CHECK (we::outside (img, we::fromRect (level), s.wellRadius, we::hue (s.reference)) == 0);

        v.setCursorForTest (left + 20);
        img = v.createComponentSnapshot (v.getLocalBounds());
        const juce::Rectangle<int> past = floor ? juce::Rectangle<int> (left, bottom, w, 4) : juce::Rectangle<int> (left, top - 4, w, 4);
        int dot = 0;
        for (int y = past.getY(); y < past.getBottom(); ++y)
            for (int x = past.getX(); x < past.getRight(); ++x)
                dot += we::hue (s.post) (img.getPixelAt (x, y)) ? 1 : 0;
        CHECK (dot == 0);   // the cursor's dot whole, inside
        v.setCursorForTest (-1);
    };
    // Only ever more gain (upward expansion above -30 dB): the gain plot's
    // floor is 0 dB, and below -30 the curve runs along it.
    check ([] (double x) { return x < -30.0 ? x : x + 0.3 * (x + 30.0); }, true);
    // A compressor: never more gain, so 0 dB is the top, and below the
    // threshold the curve runs along it.
    check (comp (-20.0, 4.0), false);
}

TEST_CASE ("Compression (#57): the two plots zoom on one input range; each its own level; the cursor reads the zoomed input")
{
    P p;
    p.prepareToPlay (48000.0, 512);
    TransferView v (p);
    v.setPlotStyle (scope::theme::plotStyle());
    v.setSize (1100, 520);
    P::TransferResult t {};
    fill (t, E::AllWindows, -60.0, 0.0, gate (-45.0));
    v.setTransferForTest (t);
    auto mouse = [&v] (float x, float y, int clicks = 1)
    {
        const juce::Point<float> at (x, y);
        return juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(),
                                 juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                 juce::MouseInputSource::defaultRotation, juce::MouseInputSource::defaultTiltX,
                                 juce::MouseInputSource::defaultTiltY, &v, &v, juce::Time::getCurrentTime(), at,
                                 juce::Time::getCurrentTime(), clicks, false);
    };
    const auto level = v.levelPlotRectForTest(), gain = v.gainPlotRectForTest();
    const auto full = v.inAxisForTest();

    // A drag across the gain plot: the input range on both plots, the gain on that one.
    v.mouseDown (mouse (gain.getX() + 100.0f, gain.getY() + 20.0f));
    v.mouseDrag (mouse (gain.getX() + 300.0f, gain.getY() + 150.0f));
    v.mouseUp   (mouse (gain.getX() + 300.0f, gain.getY() + 150.0f));
    const auto in = v.inAxisForTest();
    CHECK_FALSE (in.clamp);
    CHECK (in.hi - in.lo < full.hi - full.lo);
    CHECK (v.zoomForTest (0).xRange() == v.zoomForTest (1).xRange());
    CHECK_FALSE (v.gainLevelAxisForTest().clamp);
    CHECK (v.zoomForTest (0).xZoomed());

    // A cursor at the gain plot's centre reads the zoomed axis's input there.
    const int cx = (int) gain.getCentreX();
    v.setCursorForTest (cx);
    const double want = v.gainPlotRectForTest().getX() == gain.getX()
                      ? in.fromPixel ((float) cx, gain.getX(), gain.getRight()) : 0.0;
    CHECK (v.cursorInputDbForTest() == doctest::Approx (want).epsilon (1.0e-4));
    (void) v.createComponentSnapshot (v.getLocalBounds());   // draws zoomed

    // Double-click on the level plot: the input range back on both.
    v.mouseDoubleClick (mouse (level.getCentreX(), level.getCentreY(), 2));
    CHECK (v.inAxisForTest().clamp);
    CHECK (v.inAxisForTest().lo == full.lo);

    // A cursor locked on the gain plot, at a level the next zoom leaves out:
    // it waits at the gain plot's edge, still on that plot, and the reset
    // brings it back to the level it was locked at.
    const float lx = gain.getX() + 0.1f * gain.getWidth();
    // The cursor above is locked: one click unlocks it, the next locks it here.
    v.mouseDown (mouse (lx, gain.getCentreY()));
    v.mouseUp   (mouse (lx, gain.getCentreY()));
    v.mouseDown (mouse (lx, gain.getCentreY()));
    v.mouseUp   (mouse (lx, gain.getCentreY()));
    const float locked = v.cursorInputDbForTest();
    v.mouseDown (mouse (gain.getX() + 0.6f * gain.getWidth(), gain.getY() + 10.0f));
    v.mouseDrag (mouse (gain.getRight() - 5.0f, gain.getY() + 10.0f));
    v.mouseUp   (mouse (gain.getRight() - 5.0f, gain.getY() + 10.0f));
    REQUIRE (v.zoomForTest (1).xZoomed());
    CHECK (v.inAxisForTest().lo > locked);
    CHECK (v.cursorInputDbForTest() == doctest::Approx (v.inAxisForTest().lo).epsilon (1.0e-3));   // its edge, on the gain plot
    v.mouseDown (mouse (level.getCentreX(), level.getCentreY(), 1));
    v.mouseDown (mouse (level.getCentreX(), level.getCentreY(), 2));
    v.mouseDoubleClick (mouse (level.getCentreX(), level.getCentreY(), 2));
    CHECK (v.inAxisForTest().clamp);
    CHECK (v.cursorInputDbForTest() == doctest::Approx (locked).epsilon (1.0e-3));
}
