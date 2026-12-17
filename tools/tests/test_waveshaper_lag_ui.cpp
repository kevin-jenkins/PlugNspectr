// The Waveform tab's curve (kevin-jenkins/biltroy-bench-backlog#68) through
// the real editor's delay tracking: music on two different channels, through
// a saturator with a delay, draws the saturator's curve once the LagTracker
// has confirmed the delay, and not before, nor after the window reopens
// until the delay is confirmed again.
#include "doctest.h"
#include "helpers.h"
#include "programme.h"
#include "PluginProcessor.h"
#include "PnsNames.h"
#include "post_ui.h"

#include <cmath>
#include <memory>

namespace
{
using P = PlugNspectrPostProcessor;
using E = PostUi;
constexpr double kSr = 48000.0;
constexpr int kLatency = 128;
float saturate (float x) { return std::tanh (3.0f * x); }

struct Rig
{
    P p;
    std::unique_ptr<E> e;
    std::vector<float> preL, preR, postL, postR;

    Rig()
    {
        p.setRateAndBufferSizeDetails (kSr, pnst::kBlk);
        p.prepareToPlay (kSr, pnst::kBlk);
        p.setTestPreActive (true);
        p.lagTracker().setWaitForEstimateForTest (true);   // as real time gives each estimate its time
        open();
        // Two channels of different music (a mix, not dual mono), each through the saturator, late.
        const int n = (int) (12.0 * kSr);
        preL = pnst::programme (n, 11u, kSr);
        preR = pnst::programme (n, 29u, kSr);
        for (auto* v : { &preL, &preR }) for (auto& s : *v) s *= 0.6f;
        postL.assign ((size_t) n, 0.0f);
        postR.assign ((size_t) n, 0.0f);
        for (int i = kLatency; i < n; ++i)
        {
            postL[(size_t) i] = saturate (preL[(size_t) (i - kLatency)]);
            postR[(size_t) i] = saturate (preR[(size_t) (i - kLatency)]);
        }
    }
    void open()
    {
        e = openPostUi (p);
        e->selectTabForTest (E::TabOscilloscope);
        auto& v = view();
        v.displayButtonForTest (1).triggerClick();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (20);
    }
    OscilloscopeView& view() { return e->content().oscilloscopeView(); }

    // One 60 Hz editor tick per 1/60 s of audio, as in a host playing in real time.
    void play (double fromS, double toS)
    {
        const int kTick = (int) (kSr / 60.0);
        for (size_t i = (size_t) (fromS * kSr); i + (size_t) kTick <= (size_t) (toS * kSr); i += (size_t) kTick)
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

TEST_CASE ("Waveform curve (#68): stereo music through a saturator draws its curve within 1 %, once the delay is locked")
{
    Rig r;
    r.play (0.0, 8.0);
    REQUIRE (r.p.lagTracker().locked());
    CHECK (r.p.lagTracker().lagSamples() == kLatency);
    REQUIRE (r.view().curveReady());
    CHECK (r.view().curvePoints().size() > 1000);
    CHECK (r.worst() / std::tanh (3.0 * 0.6) <= 0.01);   // the analysis channel's mix would stray by far more
}

TEST_CASE ("Waveform curve (#68): reopened, the kept delay isn't trusted until it is confirmed again")
{
    Rig r;
    r.play (0.0, 8.0);
    REQUIRE (r.view().curveReady());
    r.e.reset();
    r.open();   // the window reopens: the tracker confirms its kept delay afresh
    CHECK_FALSE (r.p.lagTracker().locked());
    r.play (8.0, 8.5);
    CHECK_FALSE (r.view().curveReady());
    CHECK (r.view().curveMessage() == PnsNames::kCurveWaiting);
    r.play (8.5, 12.0);
    REQUIRE (r.p.lagTracker().locked());
    CHECK (r.view().curveReady());
    CHECK (r.worst() / std::tanh (3.0 * 0.6) <= 0.01);
}
