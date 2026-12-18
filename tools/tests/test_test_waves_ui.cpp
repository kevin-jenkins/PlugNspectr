// The Waveform tab's test waves in Scope's window: WAVE, TONE and LEVEL
// in the dock, Measure plays the wave, the amber frame says so, and leaving
// the tab or opening a project stops it.
#include "doctest.h"
#include "helpers.h"
#include "post_ui.h"
#include "Pre/TestWave.h"

#include <cmath>
#include <numeric>
#include <memory>
#include <utility>
#include "waits.h"

namespace
{
using P = PostProcessor;

std::unique_ptr<P> prepared (bool preActive = true)
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (scopetest::kSR, 512);
    p->prepareToPlay (scopetest::kSR, 512);
    p->setTestPreActive (preActive);
    return p;
}

struct WaveRig
{
    explicit WaveRig (bool preActive = true) : p (prepared (preActive)), e (openPostUi (*p))
    {
        open();
    }
    // Each estimate its time, as real time gives it: fed as fast as the test
    // can, a busy machine's worker would fall behind the audio.
    void open()
    {
        tabs().lagTrackerForTest().setWaitForEstimateForTest (true);
        e->selectTabForTest (PostTabs::TabOscilloscope);
        e->tickForTest();
    }
    PostTabs& tabs() { return e->contentForTest(); }
    juce::Slider& waveKnob() { return e->knobForTest (0); }
    void measure (bool on) { e->measureButtonForTest().onClick(); e->tickForTest(); (void) on; }
    const scope::CmdBlock& cmd() { return p->lastCommandForTest(); }
    std::unique_ptr<P> p;
    std::unique_ptr<PostUi> e;
};
} // namespace

TEST_CASE ("Test waves in Scope's window: WAVE, TONE and LEVEL in the dock, and Measure names the wave")
{
    WaveRig r;
    auto& panel = r.e->testPanelForTest();
    REQUIRE (panel.knobs.size() == 3);
    CHECK (panel.knobs[0].label == "WAVE");
    CHECK (panel.knobs[1].label == "TONE");
    CHECK (panel.knobs[2].label == "LEVEL");
    for (int k = 0; k < 3; ++k) CHECK (r.e->knobForTest (k).isVisible());
    CHECK (r.e->measureButtonForTest().isVisible());
    CHECK (r.e->measureButtonForTest().signal() == "Sine");
    // It opens as it always did: listening, nothing playing.
    CHECK_FALSE (r.tabs().measureActive());
    CHECK_FALSE (r.e->replacingAudio());
    CHECK (r.cmd().testToneActive == 0);

    // The knob steps through the waves; Measure says which.
    const char* names[] = { "Sine", "Square", "Saw", "Triangle" };
    for (int i = 0; i < 4; ++i)
    {
        r.waveKnob().setValue (i, juce::sendNotificationSync);
        r.e->tickForTest();
        CHECK (r.tabs().wave() == PostTabs::kWaves[i]);
        CHECK (r.e->measureButtonForTest().signal() == names[i]);
        CHECK (panel.knobs[0].text (i) == names[i]);
    }
    // Nothing plays from turning it.
    CHECK (r.cmd().testToneActive == 0);
}

TEST_CASE ("Test waves in Scope's window: Measure plays the wave at TONE and LEVEL, in amber")
{
    WaveRig r;
    r.waveKnob().setValue (2, juce::sendNotificationSync);   // saw
    r.e->knobForTest (1).setValue (440.0, juce::sendNotificationSync);
    r.e->knobForTest (2).setValue (-12.0, juce::sendNotificationSync);
    r.measure (true);
    CHECK (r.tabs().measureActive());
    CHECK (r.cmd().testToneActive == 1);
    CHECK (r.cmd().toneShape == scope::ToneSaw);
    CHECK (r.cmd().testToneFrequency == 440.0);     // the knob's tone: no Harmonics bin to snap to
    CHECK (r.cmd().testToneLevelDb == -12.0);
    // Amber, as on every TEST tab: the frame, the question line, Measure.
    CHECK (r.e->replacingAudio());
    CHECK (r.e->headlineText().warn);
    CHECK (r.e->headlineText().question.contains ("Test signal playing"));
    CHECK (r.e->measureButtonForTest().isAmber());
    // Another wave while it plays: the new one plays on.
    r.waveKnob().setValue (1, juce::sendNotificationSync);
    CHECK (r.cmd().toneShape == scope::ToneSquare);
    CHECK (r.cmd().testToneActive == 1);
    // Measure again: stopped, and no amber.
    r.measure (false);
    CHECK (r.cmd().testToneActive == 0);
    CHECK_FALSE (r.e->replacingAudio());
    CHECK_FALSE (r.e->measureButtonForTest().isAmber());
}

TEST_CASE ("Test waves in Scope's window: with no Pre to play it, Measure is on but not amber")
{
    WaveRig r (false);
    r.measure (true);
    CHECK (r.tabs().measureActive());
    CHECK_FALSE (r.e->replacingAudio());
    CHECK_FALSE (r.e->measureButtonForTest().isAmber());
}

TEST_CASE ("Test waves in Scope's window: the wave is no Harmonics tone; it starts no reading and no scan")
{
    WaveRig r;
    // Scan on in Harmonics, then back to Waveform.
    r.e->selectTabForTest (PostTabs::TabHarmonics);
    auto& hv = r.tabs().harmonicsView();
    hv.scanButtonForTest().setToggleState (true, juce::dontSendNotification);
    hv.scanButtonForTest().onClick();
    REQUIRE (hv.scanMode());
    r.e->selectTabForTest (PostTabs::TabOscilloscope);
    r.waveKnob().setValue (3, juce::sendNotificationSync);   // triangle
    r.measure (true);
    CHECK (r.cmd().toneShape == scope::ToneTriangle);
    CHECK_FALSE (hv.scanRunning());
    CHECK_FALSE (r.p->isHarmonicsMeasuringForTest());
    // And a Harmonics tone is the sine (or its twin tone), never the wave.
    r.measure (false);
    r.e->selectTabForTest (PostTabs::TabHarmonics);
    hv.setScanMode (false);
    r.e->setToneActiveForTest (true);
    CHECK (r.cmd().toneShape == scope::ToneSine);
    CHECK (r.p->isHarmonicsMeasuringForTest());
}

TEST_CASE ("Test waves in Scope's window: leaving the tab stops the wave, to any tab")
{
    for (int to : { (int) PostTabs::TabSpectrum, (int) PostTabs::TabNull, (int) PostTabs::TabHarmonics, (int) PostTabs::TabThd })
    {
        CAPTURE (to);
        WaveRig r;
        r.waveKnob().setValue (1, juce::sendNotificationSync);
        r.measure (true);
        REQUIRE (r.cmd().testToneActive == 1);
        r.e->tabForTest (to).onClick();   // as the user leaves: through the frame
        r.e->tickForTest();
        CHECK_FALSE (r.tabs().toneActive());
        CHECK (r.cmd().testToneActive == 0);
        CHECK_FALSE (r.e->replacingAudio());
        // Back again: it stays stopped until Measure.
        r.e->tabForTest (PostTabs::TabOscilloscope).onClick();
        r.e->tickForTest();
        CHECK_FALSE (r.tabs().measureActive());
        CHECK (r.cmd().testToneActive == 0);
    }
    // And the Harmonics tone stops on the way to Waveform: it doesn't play on as a wave.
    WaveRig r;
    r.e->tabForTest (PostTabs::TabHarmonics).onClick();
    r.e->setToneActiveForTest (true);
    REQUIRE (r.cmd().testToneActive == 1);
    r.e->tabForTest (PostTabs::TabOscilloscope).onClick();
    CHECK (r.cmd().testToneActive == 0);
    CHECK_FALSE (r.tabs().measureActive());
}

TEST_CASE ("Test waves in Scope's window: the tabs alone keep the wave to Waveform, and Harmonics' tone off it")
{
    // PostTabs' own rule, under the frame's: a switch with no frame to stop the measure first.
    for (int to : { (int) PostTabs::TabSpectrum, (int) PostTabs::TabDynamics, (int) PostTabs::TabHarmonics })
    {
        CAPTURE (to);
        WaveRig r;
        r.waveKnob().setValue (1, juce::sendNotificationSync);
        r.measure (true);
        REQUIRE (r.cmd().testToneActive == 1);
        const auto frameHears = std::exchange (r.tabs().onTabChanged, nullptr);   // no frame to stop it
        r.tabs().switchTab (to);
        r.tabs().onTabChanged = frameHears;
        CHECK_FALSE (r.tabs().toneActive());
        CHECK (r.cmd().testToneActive == 0);
    }
    WaveRig r;
    r.tabs().switchTab (PostTabs::TabHarmonics);
    r.e->setToneActiveForTest (true);
    REQUIRE (r.cmd().testToneActive == 1);
    const auto frameHears = std::exchange (r.tabs().onTabChanged, nullptr);
    r.tabs().switchTab (PostTabs::TabOscilloscope);
    r.tabs().onTabChanged = frameHears;
    CHECK_FALSE (r.tabs().toneActive());
    CHECK (r.cmd().testToneActive == 0);
}

TEST_CASE ("Test waves in Scope's window: saved with the project, the wave comes back, not playing")
{
    juce::MemoryBlock saved;
    {
        WaveRig r;
        r.waveKnob().setValue (1, juce::sendNotificationSync);   // square
        r.measure (true);
        REQUIRE (r.cmd().testToneActive == 1);
        r.e->pushStateForTest();
        r.p->getStateInformation (saved);
    }
    auto q = prepared();
    q->setStateInformation (saved.getData(), (int) saved.getSize());
    auto e = openPostUi (*q);
    e->tickForTest();
    auto& t = e->contentForTest();
    CHECK (t.activeTab() == PostTabs::TabOscilloscope);
    CHECK (t.wave() == scope::ToneSquare);
    CHECK (e->measureButtonForTest().signal() == "Square");
    CHECK_FALSE (t.measureActive());
    CHECK (q->lastCommandForTest().testToneActive == 0);
    CHECK_FALSE (e->replacingAudio());

    // A project from before the waves, or with a wave it doesn't know: the sine.
    for (const char* key : { (const char*) nullptr, "sawtooth9" })
    {
        auto ui = q->getUiState().createCopy();
        if (key == nullptr) ui.removeProperty ("wave", nullptr);
        else                ui.setProperty ("wave", key, nullptr);
        auto q2 = prepared();
        q2->setUiStateFromEditor (ui, q2->stateGeneration());
        auto e2 = openPostUi (*q2);
        e2->tickForTest();
        CHECK (e2->contentForTest().wave() == scope::ToneSine);
    }
}

namespace
{
// Copies of one knob's set function alive now: a function the frame is
// running must stay alive until it returns.
int g_alive = 0;
int g_aliveInside = -1;   // what the set saw, written through no capture
struct Alive
{
    Alive() { ++g_alive; }
    Alive (const Alive&) { ++g_alive; }
    ~Alive() { --g_alive; }
};
} // namespace

TEST_CASE ("Test waves in Scope's window: a knob whose set renews the dock's panel runs to its end alive")
{
    WaveRig r;
    auto& panel = r.e->testPanelForTest();
    REQUIRE (panel.knobs.size() == 3);
    {
        Alive token;
        panel.knobs[2].set = [token, &panel] (double)
        {
            (void) token;
            panel = PostTabs::TestPanel {};   // the panel renewed, as WAVE's setWave does
            g_aliveInside = g_alive;          // through no capture: this closure may be gone
        };
    }
    REQUIRE (g_alive == 1);   // the one in the panel
    r.e->knobForTest (2).setValue (r.e->knobForTest (2).getValue() - 3.0, juce::sendNotificationSync);
    CHECK (g_aliveInside >= 1);  // the frame ran a copy, still alive
    CHECK (g_alive == 0);
}

TEST_CASE ("Test waves in Scope's window: the wave's TONE and LEVEL are its own; Harmonics' stay put")
{
    WaveRig r;
    const double hz = r.tabs().toneFreq(), db = r.tabs().toneLevel();
    CHECK (r.tabs().waveFreq() == 100.0);
    CHECK (r.tabs().waveLevel() == -6.0);
    r.e->knobForTest (1).setValue (440.0, juce::sendNotificationSync);
    r.e->knobForTest (2).setValue (-12.0, juce::sendNotificationSync);
    CHECK (r.tabs().waveFreq() == 440.0);
    CHECK (r.tabs().waveLevel() == -12.0);
    CHECK (r.tabs().toneFreq() == hz);
    CHECK (r.tabs().toneLevel() == db);
    // And the other way: Harmonics' knobs leave the wave's.
    r.e->tabForTest (PostTabs::TabHarmonics).onClick();
    r.e->knobForTest (1).setValue (2500.0, juce::sendNotificationSync);
    CHECK (r.tabs().toneFreq() == 2500.0);
    CHECK (r.tabs().waveFreq() == 440.0);

    // Saved with the project.
    juce::MemoryBlock saved;
    r.e->pushStateForTest();
    r.p->getStateInformation (saved);
    auto q = prepared();
    q->setStateInformation (saved.getData(), (int) saved.getSize());
    auto e = openPostUi (*q);
    CHECK (e->contentForTest().waveFreq() == 440.0);
    CHECK (e->contentForTest().waveLevel() == -12.0);
    CHECK (e->contentForTest().toneFreq() == 2500.0);
}

TEST_CASE ("Test waves in Scope's window: a click of WAVE tells the host of the project with the new wave")
{
    WaveRig r;
    juce::String seen;
    int told = 0;
    r.e->onProjectChanged = [&] { ++told; seen = r.p->getUiState()["wave"].toString(); };
    r.waveKnob().setValue (2, juce::sendNotificationSync);   // a click or a wheel step: no drag
    CHECK (told == 1);
    CHECK (seen == "saw");
}

namespace
{
// Pre's wave on both sides of a plugin that delays it `delay` samples (and
// flips it, if asked), a UI tick's audio at a time, as a fresh session hears
// it: nothing before the wave to find the delay from.
void playThrough (WaveRig& r, uint32_t shape, double hz, double db, int delay, double seconds, float gain = 1.0f)
{
    const double sr = scopetest::kSR;
    const int tick = 800;
    scope::TestWaveGenerator g;
    float none = 0.0f;
    g.render (&none, 0, shape, hz, sr, 1.0);
    g.build();
    const double amp = std::pow (10.0, db / 20.0);
    std::vector<float> history ((size_t) delay, 0.0f);   // what the plugin holds
    for (int t = 0; t < (int) (seconds * sr / tick); ++t)
    {
        juce::AudioBuffer<float> a (2, tick), b (2, tick);
        g.render (a.getWritePointer (0), tick, shape, hz, sr, amp);
        a.copyFrom (1, 0, a, 0, 0, tick);
        for (int i = 0; i < tick; ++i)
        {
            history.push_back (a.getSample (0, i));
            const float out = gain * history.front();
            history.erase (history.begin());
            b.setSample (0, i, out);
            b.setSample (1, i, out);
        }
        r.p->injectProgramBlock (a, b);
        r.e->tickForTest();
        auto& v = r.tabs().oscilloscopeView();
        v.rescanNowForTest();   // the tab's refresh, which real time would have reached
        v.update();
    }
}
// Music-like audio (noise in bursts) through the same plugin, so the
// delay tracker can find the delay from it.
void playMusic (WaveRig& r, int delay, double seconds)
{
    const int tick = 800;   // the music's tick, in samples
    juce::Random rng (7);
    std::vector<float> history ((size_t) delay, 0.0f);
    for (int t = 0; t < (int) (seconds * scopetest::kSR / tick); ++t)
    {
        juce::AudioBuffer<float> a (2, tick), b (2, tick);
        const float burst = (t / 6) % 2 == 0 ? 0.5f : 0.1f;
        for (int i = 0; i < tick; ++i)
        {
            const float x = burst * (rng.nextFloat() * 2.0f - 1.0f);
            a.setSample (0, i, x); a.setSample (1, i, x);
            history.push_back (x);
            const float out = history.front();
            history.erase (history.begin());
            b.setSample (0, i, out); b.setSample (1, i, out);
        }
        r.p->injectProgramBlock (a, b);
        r.e->tickForTest();
    }
}
} // namespace

TEST_CASE ("Test waves in Scope's window: the rig finds the delay from music however slow the tracker's worker is")
{
    // A busy machine can leave the worker behind the music, which the test
    // feeds far faster than real time: a slow worker stands in for it. The
    // rig waits for each estimate, so the delay locks all the same, and every
    // estimate that falls due runs: the first once the window is full (at a
    // tick's end), then one every interval.
    WaveRig r;
    r.tabs().lagTrackerForTest().setEstimateHookForTest ([] { juce::Thread::sleep (300); });
    const double seconds = 6.0;
    playMusic (r, 200, seconds);
    REQUIRE (r.tabs().lagTrackerForTest().locked());
    CHECK (r.tabs().lagTrackerForTest().lagSamples() == 200);
    const int tick = 800;   // playMusic's
    const int fed = (int) (seconds * scopetest::kSR / tick) * tick;
    const int firstDue = (scope::analysis::requiredLagSamples (scopetest::kSR) + tick - 1) / tick * tick;
    const int interval = (int) (scopetest::kSR * scope::analysis::kLagEstimateIntervalMs * 1.0e-3);
    REQUIRE (interval % tick == 0);   // else each estimate falls due a part-tick late
    CHECK (r.tabs().lagTrackerForTest().estimatesForTest() == 1 + (fed - firstDue) / interval);
}

TEST_CASE ("Test waves in Scope's window: a delay found from music before the wave stays, and the wave is shown by it")
{
    WaveRig r;
    playMusic (r, 200, 6.0);
    REQUIRE (r.tabs().lagTrackerForTest().locked());
    REQUIRE (r.tabs().lagTrackerForTest().lagSamples() == 200);
    r.tabs().setWave (scope::ToneSaw);
    r.tabs().setWaveFreq (440.0);
    r.measure (true);
    playThrough (r, scope::ToneSaw, 440.0, r.tabs().waveLevel(), 200, 3.0);
    CHECK (r.tabs().lagTrackerForTest().locked());
    CHECK (r.tabs().lagTrackerForTest().lagSamples() == 200);   // the wave didn't move it
    auto& v = r.tabs().oscilloscopeView();
    REQUIRE (v.hasSnapshot());
    const auto pre = v.shownForTest (false), post = v.shownForTest (true);
    float worst = 0.0f;
    for (size_t i = 0; i < pre.size(); ++i) worst = std::max (worst, std::abs (pre[i] - post[i]));
    CHECK (worst < 0.01f);
}

TEST_CASE ("Test waves in Scope's window: on a fresh session the Waveform tab shows the wave, Post beside the Pre that made it")
{
    for (uint32_t shape : { (uint32_t) scope::ToneSquare, (uint32_t) scope::ToneSaw, (uint32_t) scope::ToneTriangle })
        for (double hz : { 100.0, 440.0, 1000.0 })
        {
            CAPTURE (shape); CAPTURE (hz);
            WaveRig r;
            r.tabs().setWave (shape);
            r.tabs().setWaveFreq (hz);
            r.measure (true);
            REQUIRE (r.tabs().measureActive());
            playThrough (r, shape, hz, r.tabs().waveLevel(), 96, 3.0);
            // 96, or 96 less whole repeats of the wave: the same picture, never before it began.
            const int repeat = 48000 / std::gcd (48000, (int) hz);
            CHECK (r.tabs().waveLagForTest() >= 0);
            CHECK (r.tabs().waveLagForTest() <= 96);
            CHECK ((96 - r.tabs().waveLagForTest()) % repeat == 0);
            CHECK_FALSE (r.tabs().lagTrackerForTest().locked());   // a steady wave never locks the music tracker
            CHECK (r.tabs().delayNote().contains ("found from the test wave"));
            auto& v = r.tabs().oscilloscopeView();
            REQUIRE (v.hasSnapshot());
            const auto pre = v.shownForTest (false), post = v.shownForTest (true);
            REQUIRE (pre.size() == post.size());
            REQUIRE (pre.size() > 100);
            float worst = 0.0f;
            for (size_t i = 0; i < pre.size(); ++i) worst = std::max (worst, std::abs (pre[i] - post[i]));
            CHECK (worst < 0.01f);   // lined up: a clean plugin's Post on its Pre
            CHECK_FALSE (v.summary().warn);
        }
}

TEST_CASE ("Test waves in Scope's window: the wave's LEVEL stops at -1 dBFS, so a clean plugin never reads as clipping")
{
    WaveRig r;
    r.e->knobForTest (2).setValue (0.0, juce::sendNotificationSync);
    CHECK (r.tabs().waveLevel() == -1.0);
    r.tabs().setWaveLevel (5.0);
    CHECK (r.tabs().waveLevel() == -1.0);
    r.tabs().setWave (scope::ToneSquare);
    r.measure (true);
    playThrough (r, scope::ToneSquare, 100.0, r.tabs().waveLevel(), 96, 3.0);
    auto& v = r.tabs().oscilloscopeView();
    REQUIRE (v.hasSnapshot());
    CHECK_FALSE (v.summary().text.contains ("clipping"));
    CHECK_FALSE (v.summary().warn);
}

namespace
{
float worstPair (OscilloscopeView& v, float sign)
{
    const auto pre = v.shownForTest (false), post = v.shownForTest (true);
    if (pre.size() < 100 || pre.size() != post.size()) return 1.0e9f;
    float worst = 0.0f;
    for (size_t i = 0; i < pre.size(); ++i) worst = std::max (worst, std::abs (sign * pre[i] - post[i]));
    return worst;
}
} // namespace

TEST_CASE ("Test waves in Scope's window: reopened, with a kept delay not yet confirmed, the wave still lines up and Out vs in draws")
{
    WaveRig r;
    playMusic (r, 200, 6.0);
    REQUIRE (r.tabs().lagTrackerForTest().locked());
    r.e.reset();
    r.e = openPostUi (*r.p);   // the window reopens: the kept delay waits for music to confirm it
    r.open();
    REQUIRE_FALSE (r.tabs().lagTrackerForTest().locked());
    REQUIRE (r.tabs().lagTrackerForTest().aligning());
    auto& v = r.tabs().oscilloscopeView();
    v.displayButtonForTest (1).triggerClick();   // Out vs in
    scopetest::pumpMessages (20);
    REQUIRE ((int) v.display() == 1);
    r.tabs().setWave (scope::ToneSaw);
    r.tabs().setWaveFreq (440.0);
    r.measure (true);
    playThrough (r, scope::ToneSaw, 440.0, r.tabs().waveLevel(), 200, 3.0);
    CHECK (r.tabs().waveLagForTest() == 200);
    CHECK (r.tabs().waveLagShown());
    CHECK (worstPair (v, 1.0f) < 0.01f);
    CHECK (v.curveReady());
}

TEST_CASE ("Test waves in Scope's window: a turn of TONE or WAVE keeps the delay found; it is the plugin's")
{
    WaveRig r;
    r.tabs().setWave (scope::ToneSaw);
    r.measure (true);
    playThrough (r, scope::ToneSaw, 100.0, r.tabs().waveLevel(), 96, 3.0);
    REQUIRE (r.tabs().waveLagForTest() == 96);
    r.tabs().setWaveFreq (110.0);
    CHECK (r.tabs().waveLagForTest() == 96);
    CHECK (r.tabs().waveLagShown());
    r.tabs().setWave (scope::ToneSquare);
    CHECK (r.tabs().waveLagForTest() == 96);
    r.measure (false);   // stopped: found again next time
    CHECK (r.tabs().waveLagForTest() == -1);
}

TEST_CASE ("Test waves in Scope's window: a plugin that flips the wave over is lined up flipped")
{
    WaveRig r;
    r.tabs().setWave (scope::ToneSaw);
    r.measure (true);
    playThrough (r, scope::ToneSaw, 100.0, r.tabs().waveLevel(), 96, 3.0, -1.0f);
    CHECK (r.tabs().waveLagForTest() == 96);
    auto& v = r.tabs().oscilloscopeView();
    REQUIRE (v.hasSnapshot());
    CHECK (worstPair (v, -1.0f) < 0.01f);
}

TEST_CASE ("Test waves in Scope's window: a clean plugin is never drawn flipped, whatever its delay against the wave's half cycle")
{
    struct Case { uint32_t shape; double hz; int delay; };
    for (auto c : { Case { scope::ToneSquare, 100.0, 300 }, Case { scope::ToneTriangle, 100.0, 300 },
                    Case { scope::ToneSquare, 1000.0, 30 }, Case { scope::ToneTriangle, 1000.0, 30 },
                    Case { scope::ToneSaw, 100.0, 300 },
                    // a cycle that isn't a whole number of samples
                    Case { scope::ToneTriangle, 997.0, 0 }, Case { scope::ToneTriangle, 997.0, 91 },
                    Case { scope::ToneTriangle, 997.0, 104 }, Case { scope::ToneTriangle, 997.0, 300 },
                    Case { scope::ToneSquare, 997.0, 91 }, Case { scope::ToneSaw, 997.0, 91 } })
    {
        CAPTURE (c.shape); CAPTURE (c.hz); CAPTURE (c.delay);
        WaveRig r;
        r.tabs().setWave (c.shape);
        r.tabs().setWaveFreq (c.hz);
        r.measure (true);
        playThrough (r, c.shape, c.hz, r.tabs().waveLevel(), c.delay, 3.0);
        auto& v = r.tabs().oscilloscopeView();
        REQUIRE (v.hasSnapshot());
        CHECK (worstPair (v, 1.0f) < 0.02f);   // the same way up, lined up
        CHECK (r.tabs().waveLagForTest() <= c.delay);
    }
}
