// The Waveform tab's curve through the real editor's delay tracking: music on
// two different channels, through a saturator with a delay, draws the
// saturator's curve once the LagTracker has confirmed the delay, and not
// before, nor after the window reopens until the delay is confirmed again.
#include "doctest.h"
#include "helpers.h"
#include "programme.h"
#include "Post/PostProcessor.h"
#include "Post/Names.h"
#include "post_ui.h"

#include <cmath>
#include <memory>
#include "waits.h"

namespace
{
using P = PostProcessor;
using E = PostUi;
constexpr int kLatency = 128;
float saturate (float x) { return std::tanh (3.0f * x); }

struct Rig
{
    P p;
    std::unique_ptr<E> e;
    std::vector<float> preL, preR, postL, postR;

    // `later` samples of delay from `changeAt` seconds on (a lookahead or
    // oversampling switched mid-play), over `seconds` of audio.
    explicit Rig (int later = kLatency, double changeAt = 1.0e9, double seconds = 12.0)
    {
        p.setRateAndBufferSizeDetails (scopetest::kSR, scopetest::kBlk);
        p.prepareToPlay (scopetest::kSR, scopetest::kBlk);
        p.setTestPreActive (true);
        p.lagTracker().setWaitForEstimateForTest (true);   // as real time gives each estimate its time
        open();
        // Two channels of different music (a mix, not dual mono), each through the saturator, late.
        const int n = (int) (seconds * scopetest::kSR);
        preL = scopetest::programme (n, 11u, scopetest::kSR);
        preR = scopetest::programme (n, 29u, scopetest::kSR);
        for (auto* v : { &preL, &preR }) for (auto& s : *v) s *= 0.6f;
        postL.assign ((size_t) n, 0.0f);
        postR.assign ((size_t) n, 0.0f);
        for (int i = 0; i < n; ++i)
        {
            const int d = i < (int) (changeAt * scopetest::kSR) ? kLatency : later;
            if (i < d) continue;
            postL[(size_t) i] = saturate (preL[(size_t) (i - d)]);
            postR[(size_t) i] = saturate (preR[(size_t) (i - d)]);
        }
    }
    void open()
    {
        e = openPostUi (p);
        e->selectTabForTest (E::TabOscilloscope);
        auto& v = view();
        v.displayButtonForTest (1).triggerClick();
        scopetest::pumpMessages (20);
    }
    OscilloscopeView& view() { return e->content().oscilloscopeView(); }

    // One 60 Hz editor tick per 1/60 s of audio, as in a host playing in real time.
    void play (double fromS, double toS)
    {
        const int kTick = (int) (scopetest::kSR / 60.0);
        for (size_t i = (size_t) (fromS * scopetest::kSR); i + (size_t) kTick <= (size_t) (toS * scopetest::kSR); i += (size_t) kTick)
        {
            juce::AudioBuffer<float> a (2, kTick), b (2, kTick);
            a.copyFrom (0, 0, preL.data() + i, kTick);   a.copyFrom (1, 0, preR.data() + i, kTick);
            b.copyFrom (0, 0, postL.data() + i, kTick);  b.copyFrom (1, 0, postR.data() + i, kTick);
            p.injectProgramBlock (a, b);
            e->tickForTest();
            view().rescanNowForTest();   // the tab's refresh, which real time would have reached
            view().update();
        }
    }
    // How far the drawn points stray from the saturator, at worst.
    double worst()
    {
        double w = 0.0;
        for (const auto& pt : view().curvePoints()) w = std::max (w, (double) std::abs (pt.out - saturate (pt.in)));
        return w;
    }
};
} // namespace

TEST_CASE ("Waveform curve: stereo music through a saturator draws its curve within 1 %, once the delay is locked")
{
    Rig r;
    r.play (0.0, 8.0);
    REQUIRE (r.p.lagTracker().locked());
    CHECK (r.p.lagTracker().lagSamples() == kLatency);
    REQUIRE (r.view().curveReady());
    CHECK (r.view().curvePoints().size() > 1000);
    CHECK (r.worst() / std::tanh (3.0 * 0.6) <= 0.01);   // the analysis channel's mix would stray by far more
}

TEST_CASE ("Waveform curve: reopened, the kept delay isn't trusted until it is confirmed again")
{
    Rig r;
    r.play (0.0, 8.0);
    REQUIRE (r.view().curveReady());
    r.e.reset();
    r.open();   // the window reopens: the tracker confirms its kept delay afresh
    CHECK_FALSE (r.p.lagTracker().locked());
    r.play (8.0, 8.5);
    CHECK_FALSE (r.view().curveReady());
    CHECK (r.view().curveMessage() == Names::kCurveWaiting);
    r.play (8.5, 12.0);
    REQUIRE (r.p.lagTracker().locked());
    CHECK (r.view().curveReady());
    CHECK (r.worst() / std::tanh (3.0 * 0.6) <= 0.01);
}

TEST_CASE ("Waveform curve: when the plugin's delay changes mid-play, no curve drawn by the old one goes unflagged")
{
    // Each under the hold's jump band, so the tracker takes seconds to follow;
    // a change just after an estimate and one just before it.
    int later = 0;
    double at = 0.0;
    SUBCASE ("7 samples, at 8.0 s")   { later = kLatency + 7;  at = 8.0; }
    SUBCASE ("7 samples, at 8.25 s")  { later = kLatency + 7;  at = 8.25; }
    SUBCASE ("32 samples, at 8.0 s")  { later = kLatency + 32; at = 8.0; }
    SUBCASE ("32 samples, at 8.25 s") { later = kLatency + 32; at = 8.25; }
    CAPTURE (later);
    CAPTURE (at);
    const int kLater = later;
    Rig r (kLater, at, 24.0);
    r.play (0.0, 8.0);
    REQUIRE (r.view().curveReady());
    // From each tick on: a curve drawn is the saturator's, never a loop paired by the old delay.
    int drawn = 0, wrong = 0, flagged = 0;
    const int kTick = (int) (scopetest::kSR / 60.0);
    for (double s = 8.0; s + 1.0 / 60.0 <= 24.0; s += 1.0 / 60.0)
    {
        r.play (s, s + (double) kTick / scopetest::kSR);
        if (! r.view().curveReady()) continue;
        ++drawn;
        if (r.worst() / std::tanh (3.0 * 0.6) <= 0.01) continue;
        // Paired by the old delay: the curve must say so, and name the trim that pairs it right.
        if (r.view().curveNote().isEmpty() || r.view().thinnerTrimForTest() != kLater - kLatency) ++wrong;
        else ++flagged;
    }
    CHECK (wrong == 0);
    CHECK (flagged > 0);   // the change was seen
    // And it follows: the new delay locked, the curve is drawn again.
    CHECK (r.p.lagTracker().lagSamples() == kLater);
    CHECK (r.view().curveReady());
    CHECK (drawn > 0);
}
