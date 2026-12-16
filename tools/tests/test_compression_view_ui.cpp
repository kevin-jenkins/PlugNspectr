// The Compression tab in Scope (kevin-jenkins/biltroy-bench-backlog#108, with
// #69's ramp): level in vs out beside the gain change over the ramp's range,
// the ways up and down in two colours, the ramp's settings sent to Pre and
// saved with the project. PlugNspectr Post keeps 1.x's one square plot.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Theme/ScopePlotStyle.h"
#include "Views/TransferView.h"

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
        REQUIRE (tv.isScopeLayout());
        REQUIRE (tv.isVisible());
        const auto level = tv.levelPlotRectForTest(), gain = tv.gainPlotRectForTest();
        CHECK (level.getWidth() > 150.0f);
        CHECK (level.getRight() < gain.getX());                   // side by side, apart
        CHECK (gain.getWidth() > level.getWidth());               // the gain change is the wider
        CHECK (std::abs (level.getY() - gain.getY()) < 0.5f);     // top-aligned
        CHECK (tv.getLocalBounds().toFloat().contains (level.getUnion (gain)));
    }
}

TEST_CASE ("Compression (#108): PlugNspectr Post keeps its one square plot")
{
    P p;
    p.prepareToPlay (48000.0, 512);
    TransferView v (p);
    v.setSize (1000, 600);
    CHECK_FALSE (v.isScopeLayout());
    const auto r = v.levelPlotRectForTest();
    CHECK (r.getWidth() == doctest::Approx (r.getHeight() - 16.0f));   // 1.x's margins round a square
    CHECK (v.gainPlotRectForTest().isEmpty());
}

TEST_CASE ("Compression (#108): the plots span the ramp's range, out to the grid")
{
    P p;
    p.prepareToPlay (48000.0, 512);
    TransferView v (p);
    v.setScopeLayout (true);
    v.setSize (1100, 500);
    CHECK (v.inputRangeForTest() == juce::Range<float> (-60.0f, 0.0f));
    v.setRamp ({ -95.0, -12.0, 1000.0, 6.0, true });
    CHECK (v.inputRangeForTest() == juce::Range<float> (-100.0f, -10.0f));
    v.setRamp ({ -40.5, -39.5, 1000.0, 6.0, false });
    CHECK (v.inputRangeForTest() == juce::Range<float> (-50.0f, -30.0f));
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
    v.setScopeLayout (true);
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

    // In 1.x's layout, every window's curve only.
    v.setScopeLayout (false);
    v.setTransferForTest (t);
    img = v.createComponentSnapshot (v.getLocalBounds());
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
    CHECK (v.summary().text == "No compression across the measured range  -  -60 to 0 dB");

    fill (t, E::Rising,  -60.0, 0.0, gate (-40.0));
    fill (t, E::Falling, -60.0, 0.0, gate (-50.0));
    v.setTransferForTest (t);
    s = v.summary();
    CHECK (s.text.startsWith ("Starts compressing near -19 dB  -  ratio about 4.0:1  -  on the way down it differs by up to 20.0 dB"));
    CHECK (s.text.contains ("dB, -50 to -4"));   // the input range where the ways differ
    CHECK (s.text.endsWith (" dB in (hysteresis)"));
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

    s = TransferView::sanitize ({ -30.0, -30.5, 1000.0, 6.0, false });   // the end pushed up, 1 dB apart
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

TEST_CASE ("Compression (#108): a frozen curve saved by 1.x (-60..0 dB) loads in place")
{
    P p;
    p.prepareToPlay (48000.0, 512);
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

    juce::ValueTree saved ("Compression");
    v.saveState (saved);
    std::vector<float> curve;
    REQUIRE (pns::state::decodeFloats (saved["frozenCurve"].toString(), curve, (size_t) E::kBins));
    const juce::String bits = saved["frozenValid"].toString();
    const int from = (int) ((-60.0f - E::kMinDb) / E::kBinW);
    CHECK (bits.substring (0, from).containsOnly ("0"));
    for (int b = 0; b < P::kDynBins; ++b)
    {
        CHECK (curve[(size_t) (from + b)] == old[(size_t) b]);
        CHECK ((bits[from + b] == '1') == valid[(size_t) b]);
    }

    t.setProperty ("frozenCurve", pns::state::encodeFloats (old.data(), 50), nullptr);   // neither length: dropped
    v.loadState (t);
    CHECK_FALSE (v.hasFrozen());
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
