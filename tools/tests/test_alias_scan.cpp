// Where aliasing starts (kevin-jenkins/biltroy-bench-backlog#63): the
// stepped-tone scan through known "plugins", each step read by the
// Harmonics engine itself, as Post reads it.
//
// The tone is on its bin and the curves are memoryless, so the plugin's
// output repeats once a frame: one frame, through the curve, is every frame.
// Where each should start is worked out from the curve alone: its harmonics,
// from a finely sampled cycle (nothing folds), summed over those past Nyquist.
#include "doctest.h"
#include "PnsAliasScan.h"
#include "PnsFft.h"

#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace as = pns::aliasscan;
namespace an = pns::analysis;

namespace
{
const double kPi = 3.14159265358979323846;
double kToneAmp = 0.501187;   // -6 dBFS, the Harmonics tab's default level (the sweep moves it)
using Curve = std::function<double (double)>;

// One frame of the step's tone through the curve: naive (at the rate), or
// at `os` times the rate with an ideal filter at 20 kHz, then decimated.
std::vector<float> frameThrough (const Curve& curve, double f0, double sr, int n, int os)
{
    std::vector<float> y ((size_t) n);
    if (os <= 1)
    {
        for (int i = 0; i < n; ++i)
            y[(size_t) i] = (float) curve ((double) (float) (kToneAmp * std::sin (2.0 * kPi * f0 * i / sr)));
        return y;
    }
    const int big = n * os;
    std::vector<double> re ((size_t) big), im ((size_t) big, 0.0);
    for (int i = 0; i < big; ++i) re[(size_t) i] = curve (kToneAmp * std::sin (2.0 * kPi * f0 * i / (sr * os)));
    an::fftInPlace (re, im);
    const double binW = sr * os / big;
    for (int k = 0; k < big; ++k)
    {
        const int f = std::min (k, big - k);
        if (f * binW > 20000.0 + 0.5 * binW) { re[(size_t) k] = 0.0; im[(size_t) k] = 0.0; }
    }
    for (auto& v : im) v = -v;   // inverse: conj, forward, conj, scale
    an::fftInPlace (re, im);
    for (int i = 0; i < n; ++i) y[(size_t) i] = (float) (re[(size_t) (i * os)] / big);
    return y;
}

// The scan run through `curve` at `sr`: every step played, each read once
// the engine has averaged its frames, as the tab runs it.
std::vector<as::Step> scan (const Curve& curve, double sr, int os = 1)
{
    pns::HarmonicsEngine e;
    e.prepare (sr);
    as::Scan s;
    s.start (-6.0, 0.0);
    int guard = 0;
    while (s.running() && ++guard < 100)
    {
        const double hz = e.setTone (s.wantHz(), 20.0 * std::log10 (kToneAmp), true, sr);
        const int n = an::harmonicsFftSize (sr, s.wantHz());
        std::vector<float> pre ((size_t) n);
        for (int i = 0; i < n; ++i) pre[(size_t) i] = (float) (kToneAmp * std::sin (2.0 * kPi * hz * i / sr));
        const auto post = frameThrough (curve, hz, sr, n, os);
        pns::HarmonicsEngine::Result r;
        for (int f = 0; f < pns::HarmonicsEngine::kWarmup + as::kStepFrames + 2 && s.running(); ++f)
        {
            for (int at = 0; at < n; at += 4096)
                e.inject (pre.data() + at, post.data() + at, std::min (4096, n - at));
            e.read (r, sr);
            if (s.offer (r, 0.0)) break;
        }
    }
    return s.steps();
}

// The curve's harmonics over the fundamental, H1..H`orders`.
std::vector<double> harmonicLevels (const Curve& curve, int orders)
{
    const int m = 1 << 15;
    std::vector<double> re ((size_t) m), im ((size_t) m, 0.0);
    for (int i = 0; i < m; ++i) re[(size_t) i] = curve (kToneAmp * std::sin (2.0 * kPi * i / m));
    an::fftInPlace (re, im);
    std::vector<double> l ((size_t) orders + 1, 0.0);
    const double h1 = std::hypot (re[1], im[1]);
    for (int h = 1; h <= orders; ++h) l[(size_t) h] = std::hypot (re[(size_t) h], im[(size_t) h]) / h1;
    return l;
}

// The step where it should start: the first whose harmonics past Nyquist
// sum to kOnsetDb under the tone. -1: none. Run at `os` times the rate, a
// harmonic folds only past that rate's Nyquist, and is heard only where it
// lands inside the filter's 20 kHz.
int expectedOnset (const Curve& curve, double sr, const std::vector<as::Step>& steps, int os = 1)
{
    const auto l = harmonicLevels (curve, 4000);
    const double run = sr * os;
    for (int i = 0; i < (int) steps.size(); ++i)
    {
        const double f = steps[(size_t) i].playedHz;
        double sum = 0.0;
        for (size_t h = 2; h < l.size(); ++h)
            if ((double) h * f > 0.5 * run && (os <= 1 || an::foldedHz ((double) h * f, run) <= 20000.0))
                sum += l[h] * l[h];
        if (sum > 0.0 && 10.0 * std::log10 (sum) >= as::kOnsetDb) return i;
    }
    return -1;
}

double hardClip (double x) { return std::max (-0.45, std::min (0.45, x)); }
double softClip (double x) { return std::tanh (3.0 * x) / 3.0; }
} // namespace

TEST_CASE ("Alias scan (#63): 1/3-octave steps from 500 Hz to the top of the tone's range")
{
    const auto hz = as::planHz();
    REQUIRE (hz.size() >= 17);
    CHECK (hz.front() == doctest::Approx (500.0));
    CHECK (hz.back() == doctest::Approx (as::kTopHz));
    for (size_t i = 1; i + 1 < hz.size(); ++i)
        CHECK (hz[i] / hz[i - 1] == doctest::Approx (std::pow (2.0, 1.0 / 3.0)));
    CHECK (hz.back() / hz[hz.size() - 2] < std::pow (2.0, 1.0 / 3.0) * 1.01);
}

TEST_CASE ("Alias scan (#63): a clean plugin reads no aliasing up to the top")
{
    const auto steps = scan ([] (double x) { return 0.8 * x; }, 48000.0);
    const auto v = as::verdictOf (steps);
    CHECK (v.complete);
    CHECK (v.onset == -1);
    CHECK (v.numRead > 0);
    CHECK (v.text == "No aliasing found up to " + as::hzText (steps[(size_t) v.lastClean].hz));
}

TEST_CASE ("Alias scan (#63): a naive hard clipper's aliasing starts within one step of where its harmonics say")
{
    for (double sr : { 48000.0, 96000.0 })
    {
        CAPTURE (sr);
        const auto steps = scan (hardClip, sr);
        const auto v = as::verdictOf (steps);
        const int expect = expectedOnset (hardClip, sr, steps);
        MESSAGE ("hard clip at " << sr << ": " << v.text << " (expected step " << expect << ", "
                 << (expect >= 0 ? steps[(size_t) expect].hz : 0.0) << " Hz)");
        REQUIRE (expect >= 0);
        REQUIRE (v.onset >= 0);
        CHECK (std::abs (v.onset - expect) <= 1);
        CHECK (v.text.startsWith ("Aliasing starts"));
    }
}

TEST_CASE ("Alias scan (#63): a naive tanh saturator's aliasing starts within one step of where its harmonics say")
{
    const double sr = 48000.0;
    const auto steps = scan (softClip, sr);
    const auto v = as::verdictOf (steps);
    const int expect = expectedOnset (softClip, sr, steps);
    MESSAGE ("tanh at 48 kHz: " << v.text << " (expected step " << expect << ")");
    REQUIRE (expect >= 0);
    REQUIRE (v.onset >= 0);
    CHECK (std::abs (v.onset - expect) <= 1);
}

TEST_CASE ("Alias scan (#63): the same tanh run at 8x reads no aliasing up to the top")
{
    const auto steps = scan (softClip, 48000.0, 8);
    const auto v = as::verdictOf (steps);
    CHECK (v.complete);
    CHECK (v.onset == -1);
    CHECK (v.text.startsWith ("No aliasing found up to"));
}

TEST_CASE ("Alias scan (#63): a step that can't be read says so, and the verdict doesn't pass over it")
{
    auto step = [] (double hz, as::StepState st, double db = -300.0)
    {
        as::Step s; s.hz = hz; s.playedHz = hz; s.state = st; s.aliasDb = db; return s;
    };
    using S = as::StepState;
    // Read clean, then n/a, then aliasing: it may start at the n/a step.
    std::vector<as::Step> steps { step (500, S::Read, -100), step (630, S::Blind), step (800, S::Read, -40) };
    CHECK (as::verdictOf (steps).text == "Aliasing starts between 500 Hz and 800 Hz");
    steps = { step (500, S::Blind), step (630, S::Read, -40) };
    CHECK (as::verdictOf (steps).text == "Aliasing starts at or below 630 Hz");
    steps = { step (500, S::Read, -100), step (630, S::Read, -59.5) };
    CHECK (as::verdictOf (steps).text == "Aliasing starts at 630 Hz");
    // Under the threshold, or no louder than the tone's own: not aliasing.
    steps = { step (500, S::Read, -61), step (630, S::Blind) };
    CHECK (as::verdictOf (steps).text == "No aliasing found up to 500 Hz");
    auto own = step (500, S::Read, -50); own.preAliasDb = -51.0;
    CHECK_FALSE (own.aliases());
    // Nothing read: no verdict to give.
    steps = { step (500, S::NoTone), step (630, S::Blind) };
    CHECK (as::verdictOf (steps).text == "No step could be read");
    // Unfinished: an onset found is said; "none" waits for the end.
    steps = { step (500, S::Read, -100), step (630, S::Pending) };
    CHECK (as::verdictOf (steps).text.isEmpty());
    // Aliasing from the first step: nothing under it was read, so it may start lower.
    steps = { step (500, S::Read, -30), step (630, S::Pending) };
    CHECK (as::verdictOf (steps).text == "Aliasing starts at or below 500 Hz");
    steps = { step (500, S::Read, -30), step (630, S::Read, -20) };
    CHECK (as::verdictOf (steps).text == "Aliasing starts at or below 500 Hz");
}

TEST_CASE ("Alias scan (#63): the steps survive being saved, and anything malformed reads as no scan")
{
    const auto steps = scan (hardClip, 48000.0);
    const auto back = as::fromString (as::toString (steps));
    REQUIRE (back.size() == steps.size());
    for (size_t i = 0; i < steps.size(); ++i)
    {
        CAPTURE (i);
        CHECK (back[i].state == steps[i].state);
        CHECK (back[i].hz == doctest::Approx (steps[i].hz));
        CHECK (back[i].aliasDb == doctest::Approx (steps[i].aliasDb).epsilon (1e-4));
    }
    CHECK (as::verdictOf (back).text == as::verdictOf (steps).text);
    // A value just under the threshold, or the margin over the tone's own, reads back the same side of it.
    {
        auto edge = steps;
        edge[0].state = as::StepState::Read; edge[0].aliasDb = as::kOnsetDb - 0.0004; edge[0].preAliasDb = -300.0;
        edge[1].state = as::StepState::Read; edge[1].aliasDb = -40.0; edge[1].preAliasDb = -40.0 - as::kOverPreDb + 0.0004;
        const auto again = as::fromString (as::toString (edge));
        REQUIRE (again.size() == edge.size());
        CHECK (again[0].aliases() == edge[0].aliases());
        CHECK (again[1].aliases() == edge[1].aliases());
        CHECK (again[0].aliasDb == edge[0].aliasDb);
    }
    {
        const auto nr = as::fromString ("500,500,4,-300,-300");
        REQUIRE (nr.size() == 1);
        CHECK (nr[0].state == as::StepState::NoReading);
    }
    for (const char* bad : { "x", "500,500,1,-40", "500,500,9,-40,-300", "500,500,5,-40,-300", "-5,500,1,-40,-300", "500,500,1,nan,-300" })
    {
        CAPTURE (bad);
        CHECK (as::fromString (bad).empty());
    }
}

TEST_CASE ("Alias scan (#63): a reading of another tone, or too few frames, isn't taken as the step's")
{
    pns::HarmonicsEngine::Result r;
    r.sampleRate = 48000.0;
    r.frames = r.preFrames = as::kStepFrames;
    as::Scan s;
    s.start (-6.0, 0.0);
    r.toneHz = pns::HarmonicsEngine::toneHz (s.wantHz() * 1.26, 48000.0);
    CHECK_FALSE (s.offer (r, 0.0));
    r.toneHz = pns::HarmonicsEngine::toneHz (s.wantHz(), 48000.0);
    r.frames = as::kStepFrames - 1;
    CHECK_FALSE (s.offer (r, 0.0));
    r.frames = as::kStepFrames;
    CHECK (s.offer (r, 0.0));
    CHECK (s.stepIndex() == 1);
    CHECK (s.steps()[0].state == as::StepState::NoTone);   // nothing in it: no tone
}

// The onset as read against where the curve says it is: within one step; or,
// where steps before it couldn't be read, a bracket holding it; or, where
// the steps from it on can't be read, "none" only below it.
static void checkOnset (const std::string& name, const Curve& curve, double sr, double amp, int os = 1)
{
    kToneAmp = amp;
    const auto steps = scan (curve, sr, os);
    const auto v = as::verdictOf (steps);
    const int expect = expectedOnset (curve, sr, steps, os);
    kToneAmp = 0.501187;
    MESSAGE (name << " at " << sr << " Hz, " << juce::roundToInt (20.0 * std::log10 (amp)) << " dBFS: " << v.text
             << " (expected step " << expect << ", " << (expect >= 0 ? as::hzText (steps[(size_t) expect].hz) : juce::String ("none")) << ")");
    CHECK (v.complete);
    if (expect < 0) { CHECK (v.onset == -1); return; }
    // Never "none" past where it starts: no step at or after it was read clean.
    if (v.onset < 0) { CHECK (v.lastClean < expect); return; }
    // "Between": the true onset inside the bracket.
    if (v.gapBefore) { CHECK (v.lastClean < expect); CHECK (expect <= v.onset + 1); return; }
    CHECK (std::abs (v.onset - expect) <= 1);
}

TEST_CASE ("Alias scan (#63) sweep: hard clippers at every rate and depth start within a step of where their harmonics say")
{
    for (double sr : { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
        for (double c : { 0.2, 0.45 })
        {
            CAPTURE (sr); CAPTURE (c);
            checkOnset ("hard clip", [c] (double x) { return std::max (-c, std::min (c, x)); }, sr, 0.501187);
        }
}

TEST_CASE ("Alias scan (#63) sweep: tanh at every drive and level, an odd cubic and an asymmetric curve")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        CAPTURE (sr);
        for (double drive : { 1.0, 3.0, 10.0 })
            for (double amp : { 0.251189, 0.891251 })   // -12 and -1 dBFS
            {
                CAPTURE (drive); CAPTURE (amp);
                checkOnset ("tanh", [drive] (double x) { return std::tanh (drive * x) / drive; }, sr, amp);
            }
        // H3 alone: its fold arrives at a sixth of the rate.
        checkOnset ("cubic", [] (double x) { return x - 0.3 * x * x * x; }, sr, 0.501187);
        // Even and odd: a square term as well.
        checkOnset ("asymmetric", [] (double x) { return std::tanh (2.0 * x + 0.3 * x * x) / 2.0; }, sr, 0.501187);
    }
}

// At 8x, a soft clipper's harmonics are gone long before 8x Nyquist: none.
// A hard clipper's fall only as 1/n, and at 44.1 kHz the 22nd of a 16 kHz
// tone folds about 8x the rate to under 1 kHz: 8x is not enough there, and
// the scan says so where the curve says it should.
TEST_CASE ("Alias scan (#63) sweep: run at 8x, a soft clipper reads none, and a hard clipper only where 8x itself folds")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        CAPTURE (sr);
        checkOnset ("tanh at 8x", softClip, sr, 0.501187, 8);
        checkOnset ("hard clip at 8x", hardClip, sr, 0.501187, 8);
    }
}

TEST_CASE ("Alias scan (#63): a step with no reading in time is skipped as not read, and the scan goes on")
{
    const double sr = 48000.0;
    as::Scan s;
    s.start (-6.0, 100.0);
    const double frameSec = pns::analysis::harmonicsFftSize (sr, s.wantHz()) / sr;
    // Within its frames: still waiting.
    CHECK_FALSE (s.expire (100.0 + (as::kTimeoutFrames - 1) * frameSec, sr));
    CHECK (s.stepIndex() == 0);
    // Past them: not read, and the next step's clock starts then.
    const double t = 100.0 + as::kTimeoutFrames * frameSec + 0.01;
    CHECK (s.expire (t, sr));
    CHECK (s.stepIndex() == 1);
    CHECK (s.steps()[0].state == as::StepState::NoReading);
    CHECK_FALSE (s.expire (t + 0.1, sr));
    // Every step timing out: the scan ends, with nothing read.
    double now = t;
    for (int i = 0; i < 100 && s.running(); ++i) { now += 60.0; s.expire (now, sr); }
    CHECK_FALSE (s.running());
    CHECK (as::verdictOf (s.steps()).text == "No step could be read");
    CHECK (s.levelDb() == -6.0);
}

// One continuous stream, as a host plays it: the tone moves on the moment a
// step is read, and the plugin's output lags it by `delay` samples, with an
// echo of itself fed back at `echo` gain. The last step's tone is still
// coming out while the next step is read.
static std::vector<as::Step> scanStream (const Curve& curve, double sr, int delay, double echo)
{
    pns::HarmonicsEngine e;
    e.prepare (sr);
    as::Scan s;
    s.start (-6.0, 0.0);
    std::vector<double> in ((size_t) delay + 1, 0.0), out ((size_t) delay + 1, 0.0);   // rings
    size_t w = 0;
    double phase = 0.0, hz = e.setTone (s.wantHz(), -6.0, true, sr);
    const int blk = 4096;
    std::vector<float> pre ((size_t) blk), post ((size_t) blk);
    pns::HarmonicsEngine::Result r;
    for (int guard = 0; s.running() && guard < 20000; ++guard)
    {
        for (int i = 0; i < blk; ++i)
        {
            const double x = kToneAmp * std::sin (phase);
            phase = std::fmod (phase + 2.0 * kPi * hz / sr, 2.0 * kPi);
            const size_t rd = (w + 1) % in.size();   // `delay` samples ago
            const double y = curve (in[rd]) + echo * out[rd];
            in[w] = x; out[w] = y; w = rd;
            pre[(size_t) i] = (float) x; post[(size_t) i] = (float) y;
        }
        e.inject (pre.data(), post.data(), blk);
        e.read (r, sr);
        if (s.offer (r, 0.0) && s.running()) hz = e.setTone (s.wantHz(), -6.0, true, sr);
    }
    return s.steps();
}

// Each step alone: the plugin settled on that tone (its echo built up,
// nothing of another tone left), then read by a fresh engine. What the scan
// would read if the last step left nothing behind.
static std::vector<as::Step> scanIsolated (const Curve& curve, double sr, int delay, double echo)
{
    std::vector<as::Step> out;
    for (double want : as::planHz())
    {
        pns::HarmonicsEngine e;
        e.prepare (sr);
        const double hz = e.setTone (want, -6.0, true, sr);
        std::vector<double> in ((size_t) delay + 1, 0.0), o ((size_t) delay + 1, 0.0);
        size_t w = 0;
        double phase = 0.0;
        const int blk = 4096;
        std::vector<float> pre ((size_t) blk), post ((size_t) blk);
        pns::HarmonicsEngine::Result r;
        const int settle = (int) (4.0 * sr / blk);   // ~4 s: an echo at -6 dB a repeat is down past -60
        for (int b = 0; b < settle + 400; ++b)
        {
            for (int i = 0; i < blk; ++i)
            {
                const double x = kToneAmp * std::sin (phase);
                phase = std::fmod (phase + 2.0 * kPi * hz / sr, 2.0 * kPi);
                const size_t rd = (w + 1) % in.size();
                const double y = curve (in[rd]) + echo * o[rd];
                in[w] = x; o[w] = y; w = rd;
                pre[(size_t) i] = (float) x; post[(size_t) i] = (float) y;
            }
            if (b < settle) continue;
            e.inject (pre.data(), post.data(), blk);
            e.read (r, sr);
            if (r.frames >= as::kStepFrames && r.preFrames >= as::kStepFrames) break;
        }
        out.push_back (as::readStep (want, r));
    }
    return out;
}

TEST_CASE ("Alias scan (#63): a plugin's latency, or an echo of the last step, doesn't move where aliasing starts")
{
    const double sr = 48000.0;
    const auto hard = [] (double x) { return std::max (-0.45, std::min (0.45, x)); };
    const auto dry = as::verdictOf (scanStream (hard, sr, 64, 0.0));
    REQUIRE (dry.onset >= 0);
    for (int delay : { 4800, 24000 })   // 0.1 s, 0.5 s
    {
        CAPTURE (delay);
        const auto v = as::verdictOf (scanStream (hard, sr, delay, 0.0));
        CHECK (v.text == dry.text);
    }
    // Feedback echo at 0.3 s, -6 dB a repeat: the last step's tone is still
    // -27 dB at the end of the warm-up. The echo's comb moves the plugin's
    // own aliasing, so the truth is each step read alone, with nothing of
    // the last left; the scan reads that, step for step.
    const auto stream = scanStream (hard, sr, 14400, 0.5);
    const auto alone = scanIsolated (hard, sr, 14400, 0.5);
    REQUIRE (stream.size() == alone.size());
    for (size_t i = 0; i < stream.size(); ++i)
    {
        CAPTURE (stream[i].hz);
        CHECK (stream[i].state == alone[i].state);
        CHECK (stream[i].aliasDb == doctest::Approx (alone[i].aliasDb).epsilon (0.02));
    }
    CHECK (as::verdictOf (stream).text == as::verdictOf (alone).text);
    // A clean echo: no aliasing to find, and none made up.
    const auto clean = as::verdictOf (scanStream ([] (double x) { return 0.7 * x; }, sr, 14400, 0.5));
    CHECK (clean.onset == -1);
}
