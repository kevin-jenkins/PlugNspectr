// Distortion against frequency from the exponential sweep: THD and H2..H5 from
// a sweep result (SweepDistortion.h) against closed forms and against the
// single-tone Harmonics engine, and the worker that analyses each capture off
// the message thread (SweepAnalyser.h).

#include "doctest.h"
#include "helpers.h"
#include "sweep_helpers.h"
#include "Engines/SweepDistortion.h"
#include "Engines/SweepAnalyser.h"
#include "Post/PostProcessor.h"

#include <array>
#include <chrono>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <thread>
#include <vector>

namespace sw = scope::sweep;
using P = PostProcessor;

namespace
{
// How far a measured distortion may sit from the truth:
constexpr double kHarmonicTolDb = 0.2;    // THD or a harmonic's level, dB
constexpr double kAbsentPct     = 0.01;   // a harmonic that isn't there reads under this, %

const double kPi = 3.14159265358979323846;
double db (double x) { return 20.0 * std::log10 (std::max (x, 1.0e-15)); }

// The waveshaper y = x + a2 x² + a3 x³ (band-limited, as an oversampled
// plugin), then `after` (a linear stage: a gain or a filter).
struct Shaper
{
    double A = 0.5, a2 = 0.1, a3 = 0.05;
    // Its harmonics against the output fundamental, flat in frequency.
    double h1() const { return 1.0 + 0.75 * a3 * A * A; }
    double pct2() const { return 100.0 * a2 * A / 2.0 / h1(); }
    double pct3() const { return 100.0 * a3 * A * A / 4.0 / h1(); }
};

scope::SweepDistortion sweepDistortion (const sw::Plan& p, const Shaper& s, const std::function<double (double)>& after)
{
    std::vector<float> pre ((size_t) p.cycleSamples), post ((size_t) p.cycleSamples);
    for (int i = 0; i < p.cycleSamples; ++i)
    {
        pre [(size_t) i] = (float) (s.A * sw::sample (p, i));
        post[(size_t) i] = (float) after (scopetest::bandLimitedShaper (p, i, s.A, s.a2, s.a3));
    }
    scope::SweepResult r;
    scope::SweepEngine::analyseCycle (p, pre, post, r);
    REQUIRE (r.valid);
    return scope::distortionFrom (r);
}

// The same device on a single tone, read by Post's Harmonics engine (the
// Harmonics tab): each harmonic as a % of the fundamental at the output.
std::array<double, 4> toneHarmonicsPct (double sr, double hz, const Shaper& s, const std::function<double (double)>& after)
{
    P proc;
    proc.prepareToPlay (sr, 4800);
    const double f0 = proc.setHarmonicsTone (hz, 20.0 * std::log10 (s.A), true);
    const int N = scope::analysis::harmonicsFftSize (sr, hz);
    const long total = (long) N * (4 + P::kHarmWarmup);
    std::vector<float> pre (4800), post (4800);
    double phase = 0.0;
    for (long done = 0; done < total; )
    {
        const int n = (int) std::min<long> (4800, total - done);
        for (int i = 0; i < n; ++i)
        {
            phase += 2.0 * kPi * f0 / sr;
            if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
            const double x = s.A * std::sin (phase);
            pre [(size_t) i] = (float) x;
            post[(size_t) i] = (float) after (x + s.a2 * x * x + s.a3 * x * x * x);
        }
        proc.injectHarmonicsBlock (pre.data(), post.data(), n);
        done += n;
    }
    P::HarmResult r;
    proc.getHarmonics (r);
    std::array<double, 4> pct {};
    for (int n = 2; n <= 5; ++n)
        pct[(size_t) (n - 2)] = 100.0 * r.post.amp[n - 1] / r.post.amp[0];
    return pct;
}

double identity (double x) { return x; }

// One whole cycle of a waveshaper into an engine, from the cycle's start.
void pushCycle (scope::SweepEngine& e, const Shaper& s)
{
    const auto p = e.plan();
    std::vector<float> pre ((size_t) p.cycleSamples), post ((size_t) p.cycleSamples);
    for (int i = 0; i < p.cycleSamples; ++i)
    {
        pre [(size_t) i] = (float) (s.A * sw::sample (p, i));
        post[(size_t) i] = (float) scopetest::bandLimitedShaper (p, i, s.A, s.a2, s.a3);
    }
    for (int pos = 0; pos < p.cycleSamples; pos += 4096)
        e.push (pre.data() + pos, post.data() + pos, std::min (4096, p.cycleSamples - pos), pos, true);
}
} // namespace

TEST_CASE ("Sweep distortion: a waveshaper's THD and H2..H5, 20 Hz to a quarter of the rate")
{
    const Shaper s;
    for (double sr : { 44100.0, 48000.0, 96000.0 })
    {
        CAPTURE (sr);
        const auto p = sw::planFor (sr, 4.0);
        const auto d = sweepDistortion (p, s, identity);
        REQUIRE (d.valid);
        // The range: the grid from 20 Hz, up to fs/4 (or the grid's 20 kHz top).
        const double hi = std::min (0.25 * sr, sw::gridHiHz (p));
        CHECK (d.freqHz.front() == doctest::Approx (20.0));
        CHECK (d.freqHz.back() <= 0.25 * sr);
        // Each point names the highest harmonic its THD covers: all of H2..H5
        // until H5 passes the sweep's top, then fewer.
        const double top = sw::harmonicTopHz (p);
        for (int i = 0; i < d.size(); ++i)
        {
            if (! d.thdOk[(size_t) i]) { CHECK (d.thdTop[(size_t) i] == 0); continue; }
            int expect = 0;
            for (int n = 2; n <= 5; ++n) if (n * d.freqHz[(size_t) i] <= top) expect = n;
            CHECK (d.thdTop[(size_t) i] == expect);
        }
        CHECK (d.freqHz.back() > hi / 1.02);
        // THD from 20 Hz with the 4 s sweep, and as far up as H2 is read.
        CHECK (d.thdOk[0] != 0);
        const double h2Top = sw::harmonicTopHz (p) / 2.0;
        double worstThd = 0.0, worst2 = 0.0, worst3 = 0.0, worstRest = 0.0, topRead = 0.0;
        for (int i = 0; i < d.size(); ++i)
        {
            const double f = d.freqHz[(size_t) i];
            if (! d.thdOk[(size_t) i]) { CHECK (f > h2Top); continue; }
            topRead = f;
            const bool has3 = 3.0 * f <= sw::harmonicTopHz (p);
            const double want = has3 ? std::hypot (s.pct2(), s.pct3()) : s.pct2();
            worstThd = std::max (worstThd, std::abs (db (d.thdPct[(size_t) i]) - db (want)));
            if (d.ok (2, i)) worst2 = std::max (worst2, std::abs (db (d.pct (2, i)) - db (s.pct2())));
            if (d.ok (3, i)) worst3 = std::max (worst3, std::abs (db (d.pct (3, i)) - db (s.pct3())));
            for (int n = 4; n <= 5; ++n)
                if (d.ok (n, i)) worstRest = std::max (worstRest, (double) d.pct (n, i));
        }
        CHECK (topRead > std::min (h2Top, hi) / 1.02);
        CHECK (worstThd < kHarmonicTolDb);
        CHECK (worst2 < kHarmonicTolDb);
        CHECK (worst3 < kHarmonicTolDb);
        CHECK (worstRest < s.pct3() / 30.0);   // H4 and H5: absent, 30 dB down
    }
}

TEST_CASE ("Sweep distortion: past the sweep a harmonic is absent; unresolved, THD is unknown")
{
    const Shaper s;
    // Absent: where 3f is past the top but 2f isn't, THD is H2 alone.
    const auto p4 = sw::planFor (scopetest::kSR, 4.0);
    const auto d4 = sweepDistortion (p4, s, identity);
    int absent = 0;
    for (int i = 0; i < d4.size(); ++i)
    {
        const double f = d4.freqHz[(size_t) i];
        if (3.0 * f <= sw::harmonicTopHz (p4) || 2.0 * f > sw::harmonicTopHz (p4)) continue;
        ++absent;
        CHECK_FALSE (d4.ok (3, i));
        REQUIRE (d4.thdOk[(size_t) i] != 0);
        CHECK (d4.thdPct[(size_t) i] == doctest::Approx (d4.pct (2, i)));
    }
    CHECK (absent > 10);

    // Unknown: at the bottom of the 1 s sweep a harmonic's window is too
    // short to resolve it, and THD there is not given.
    const auto p1 = sw::planFor (scopetest::kSR, 1.0);
    const auto d1 = sweepDistortion (p1, s, identity);
    int unknown = 0;
    for (int i = 0; i < d1.size(); ++i)
    {
        bool anyUnknown = false;
        for (int n = 2; n <= 5; ++n)
            anyUnknown |= ! d1.ok (n, i) && ! d1.fl (n, i) && n * d1.freqHz[(size_t) i] <= sw::harmonicTopHz (p1);   // not "<fl" (H4, H5 are 0 here)
        const bool h2Read = 2.0 * d1.freqHz[(size_t) i] <= sw::harmonicTopHz (p1);
        if (anyUnknown)  { ++unknown; CHECK (d1.thdOk[(size_t) i] == 0); }
        else if (h2Read) CHECK (d1.thdOk[(size_t) i] != 0);
    }
    CHECK (unknown > 0);
    CHECK (d1.thdOk[0] == 0);   // 20 Hz on the 1 s sweep
}

TEST_CASE ("Sweep distortion: nothing from a sweep that couldn't be read")
{
    scope::SweepResult r;
    CHECK_FALSE (scope::distortionFrom (r).valid);
    const auto p = sw::planFor (scopetest::kSR, 1.0);
    std::vector<float> silent ((size_t) p.cycleSamples, 0.0f), post ((size_t) p.cycleSamples, 0.1f);
    scope::SweepEngine::analyseCycle (p, silent, post, r);
    const auto d = scope::distortionFrom (r);
    CHECK_FALSE (d.valid);
    CHECK (d.freqHz.empty());
}

TEST_CASE ("Sweep distortion: no fundamental at the output (Post silent, the device muting) reads nothing")
{
    // Pre plays; Post carries the sweep at `gain` (0: silence). Below
    // kMinGain (-100 dB) there is no fundamental to divide by, and a sweep
    // with no point read is no result, so the last curve stays up.
    const auto p = sw::planFor (scopetest::kSR, sw::kLengths[sw::kDefaultLength].seconds);
    auto run = [&p] (double gain)
    {
        std::vector<float> pre ((size_t) p.cycleSamples), post ((size_t) p.cycleSamples);
        for (int i = 0; i < p.cycleSamples; ++i)
        {
            pre [(size_t) i] = (float) (0.5 * sw::sample (p, i));
            post[(size_t) i] = (float) (gain * pre[(size_t) i]);
        }
        scope::SweepResult r;
        scope::SweepEngine::analyseCycle (p, pre, post, r);
        return scope::distortionFrom (r);
    };
    CHECK_FALSE (run (0.0).valid);
    CHECK_FALSE (run (1.0e-6).valid);                 // -120 dB
    const auto quiet = run (1.0e-4);                  // -80 dB: read
    CHECK (quiet.valid);
}

TEST_CASE ("Sweep distortion: each harmonic within 1 dB of the single-tone Harmonics tab")
{
    // Acceptance. The waveshaper, then a 2 kHz low-pass at half gain: its
    // harmonics against the fundamental change with frequency, and the
    // output fundamental is not the input's, so only a ratio to the output
    // fundamental matches the tab.
    const double sr = scopetest::kSR;
    const Shaper s;
    const auto p = sw::planFor (sr, 2.0);
    auto lp = scopetest::Biquad::lowPass (sr, 2000.0, 0.7071);
    const auto d = sweepDistortion (p, s, [&] (double x) { return 0.5 * lp.process (x); });
    for (double hz : { 100.0, 1000.0, 3000.0 })
    {
        CAPTURE (hz);
        auto lpTone = scopetest::Biquad::lowPass (sr, 2000.0, 0.7071);
        const auto tone = toneHarmonicsPct (sr, hz, s, [&] (double x) { return 0.5 * lpTone.process (x); });
        int i = 0;
        while (i + 1 < d.size() && d.freqHz[(size_t) i + 1] <= hz) ++i;
        const int j = std::abs (d.freqHz[(size_t) i + 1] - hz) < std::abs (d.freqHz[(size_t) i] - hz) ? i + 1 : i;
        // The sweep's grid point next to `hz`, and the tone at it.
        for (int n = 2; n <= 3; ++n)
        {
            CAPTURE (n);
            REQUIRE (d.ok (n, j));
            CHECK (std::abs (db (d.pct (n, j)) - db (tone[(size_t) (n - 2)])) < 1.0);
        }
        // The low-pass makes H2 fall against the fundamental as f rises:
        // the tab and the sweep both see it.
        if (hz > 500.0) CHECK (tone[0] < 0.8 * s.pct2());
    }
}

TEST_CASE ("Sweep analyser: each new capture is analysed once and published")
{
    scope::SweepEngine e;
    e.prepare (scopetest::kSR);
    e.setLength (0);
    scope::SweepAnalyser a (e);
    CHECK_FALSE (a.analysePending());                 // nothing captured yet
    CHECK (a.generation() == 0u);

    const Shaper s;
    pushCycle (e, s);
    REQUIRE (e.captures() == 1u);
    CHECK (a.analysePending());
    CHECK (a.generation() == 1u);
    scope::SweepDistortion d;
    a.read (d);
    REQUIRE (d.valid);
    CHECK (d.capture == 1u);
    CHECK_FALSE (a.analysePending());                 // the same capture again: nothing
    CHECK (a.generation() == 1u);

    // A capture that can't be read (silent Pre) moves the generation but
    // leaves the last good result published, for a reader that comes later
    // (an editor reopened).
    const auto p = e.plan();
    std::vector<float> zero ((size_t) p.cycleSamples, 0.0f);
    for (int pos = 0; pos < p.cycleSamples; pos += 4096)
        e.push (zero.data() + pos, zero.data() + pos, std::min (4096, p.cycleSamples - pos), pos, true);
    CHECK (a.analysePending());
    CHECK (a.generation() == 2u);
    a.read (d);
    CHECK (d.valid);
    CHECK (d.capture == 1u);
    CHECK_FALSE (a.analysePending());                 // and it isn't analysed again
}

TEST_CASE ("Sweep analyser: started, it analyses on its own thread; stopped, it doesn't")
{
    scope::SweepEngine e;
    e.prepare (scopetest::kSR);
    e.setLength (0);
    scope::SweepAnalyser a (e);
    a.start();
    CHECK (a.running());
    pushCycle (e, Shaper {});
    // A guard against a hang only: a busy machine can leave the thread
    // waiting for seconds.
    const double deadline = juce::Time::getMillisecondCounterHiRes() + scopetest::kWorkerWaitMs;
    while (a.generation() == 0u && juce::Time::getMillisecondCounterHiRes() < deadline)
        std::this_thread::sleep_for (std::chrono::milliseconds (10));
    CHECK (a.generation() == 1u);
    a.stop();
    CHECK_FALSE (a.running());
    pushCycle (e, Shaper {});
    std::this_thread::sleep_for (std::chrono::milliseconds (300));
    CHECK (a.generation() == 1u);
    // The capture was there, waiting: analysing it by hand moves the
    // generation, so the check above saw a stopped analyser, not an empty one.
    CHECK (a.analysePending());
    CHECK (a.generation() == 2u);
}

TEST_CASE ("Sweep analyser: Post's processor analyses its captures once the editor starts it")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 4800);
    CHECK_FALSE (proc.sweepInBackground());
    proc.startSweepBackground();
    CHECK (proc.sweepInBackground());
    CHECK (proc.sweepDistortionGeneration() == 0u);
    scope::SweepDistortion d;
    proc.getSweepDistortion (d);
    CHECK_FALSE (d.valid);
}

TEST_CASE ("Sweep distortion: agrees with 1.3.0's stepped THD sweep, and with the closed form")
{
    // The stepped sweep's readings, recorded from its engine before it was
    // removed, for the waveshaper then a 2 kHz low-pass at half gain,
    // at 48 kHz: what mixers read on 1.3.0's Distortion tab.
    struct Ref { double hz, steppedPct; };
    const Ref refs[] = { { 100.0, 2.85889 }, { 1000.0, 1.80957 }, { 5000.0, 0.490265 } };
    const double sr = scopetest::kSR;
    const Shaper s;
    auto lpRef = scopetest::Biquad::lowPass (sr, 2000.0, 0.7071);
    for (int len = 0; len < sw::kNumLengths; ++len)
    {
        CAPTURE (len);
        const auto p = sw::planFor (sr, sw::kLengths[len].seconds);
        auto lp = scopetest::Biquad::lowPass (sr, 2000.0, 0.7071);
        const auto d = sweepDistortion (p, s, [&] (double x) { return 0.5 * lp.process (x); });
        for (const auto& ref : refs)
        {
            CAPTURE (ref.hz);
            int j = 0;
            for (int i = 0; i < d.size(); ++i)
                if (std::abs (std::log (d.freqHz[(size_t) i] / ref.hz)) < std::abs (std::log (d.freqHz[(size_t) j] / ref.hz))) j = i;
            REQUIRE (d.thdOk[(size_t) j] != 0);
            const double f = d.freqHz[(size_t) j];
            const double g1 = std::abs (lpRef.response (f, sr));
            const double want = std::hypot (100.0 * s.a2 * s.A / 2.0 * std::abs (lpRef.response (2.0 * f, sr)),
                                            100.0 * s.a3 * s.A * s.A / 4.0 * std::abs (lpRef.response (3.0 * f, sr)))
                              / (s.h1() * g1);
            CHECK (std::abs (db (d.thdPct[(size_t) j]) - db (want)) < 0.05);
            // Within 1 dB of the stepped sweep at 1 kHz and 5 kHz. At 100 Hz
            // the stepped sweep read 1.2 dB high (its 4096-point frame is
            // short there; its own test allowed 50% at 100 Hz): the sweep
            // reads the closed form there, checked above.
            if (ref.hz >= 1000.0)
                CHECK (std::abs (db (d.thdPct[(size_t) j]) - db (ref.steppedPct)) < 1.0);
            else
                CHECK (db (ref.steppedPct) - db (d.thdPct[(size_t) j]) == doctest::Approx (1.18).epsilon (0.05));
        }
    }
}

TEST_CASE ("Sweep distortion: at the default length a result is in well before the stepped sweep finished")
{
    // 1.3.0's stepped sweep held 100 frequencies for 0.15 s each: 15 s to
    // cover its range once. The sweep at the default length takes one cycle
    // from Measure (Pre starts it at its beginning), then one analysis.
    constexpr double kSteppedSeconds = 100 * 0.15;
    for (double sr : { 48000.0, 96000.0, 192000.0 })
    {
        CAPTURE (sr);
        const auto p = sw::planFor (sr, sw::kLengths[sw::kDefaultLength].seconds);
        scope::SweepEngine e;
        e.prepare (sr);
        pushCycle (e, Shaper {});
        scope::SweepAnalyser a (e);
        const auto t0 = std::chrono::steady_clock::now();
        REQUIRE (a.analysePending());
        const double analyse = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        const double total = (double) p.cycleSamples / sr + analyse;
        MESSAGE ("sweep at " << sr << " Hz: cycle " << (double) p.cycleSamples / sr << " s + analysis " << analyse
                 << " s = " << total << " s; stepped: " << kSteppedSeconds << " s");
        CHECK (total < kSteppedSeconds / 2.0);
    }
}

TEST_CASE ("Sweep distortion: the closed form at the ends of the new range, 30 Hz and near fs/4")
{
    // The stepped sweep stopped at 50 Hz and 5 kHz; the sweep reads from
    // 20 Hz to where H2 is still read, just under fs/4. At both ends, within
    // 0.05 dB of the closed form for the waveshaper then a 2 kHz low-pass.
    const Shaper s;
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (int len = sw::kDefaultLength; len < sw::kNumLengths; ++len)   // 2 s and 4 s read 30 Hz
        {
            CAPTURE (sr);
            CAPTURE (len);
            const auto p = sw::planFor (sr, sw::kLengths[len].seconds);
            auto lp = scopetest::Biquad::lowPass (sr, 2000.0, 0.7071);
            const auto d = sweepDistortion (p, s, [&] (double x) { return 0.5 * lp.process (x); });
            auto closed = [&] (double f)
            {
                auto ref = scopetest::Biquad::lowPass (sr, 2000.0, 0.7071);
                const auto top = sw::harmonicTopHz (p);
                const double h2 = 100.0 * s.a2 * s.A / 2.0 * std::abs (ref.response (2.0 * f, sr));
                const double h3 = 3.0 * f <= top ? 100.0 * s.a3 * s.A * s.A / 4.0 * std::abs (ref.response (3.0 * f, sr)) : 0.0;
                return std::hypot (h2, h3) / (s.h1() * std::abs (ref.response (f, sr)));
            };
            // 30 Hz: the grid point next to it.
            int lo = 0;
            for (int i = 0; i < d.size(); ++i)
                if (std::abs (std::log (d.freqHz[(size_t) i] / 30.0)) < std::abs (std::log (d.freqHz[(size_t) lo] / 30.0))) lo = i;
            REQUIRE (d.thdOk[(size_t) lo] != 0);
            // At 96 kHz the 2 s sweep's windows are shorter in time (f2, and
            // so ln (f2 / f1), is larger): 30 Hz is the first point it reads,
            // at its resolution edge, where it holds 0.1 dB; one step up,
            // 0.01 dB. Everywhere else 30 Hz is well inside.
            const bool edge = sr > 48000.0 && len == sw::kDefaultLength;
            CHECK (std::abs (db (d.thdPct[(size_t) lo]) - db (closed (d.freqHz[(size_t) lo]))) < (edge ? 0.1 : 0.05));
            // The top: the highest point THD is read at, within a grid step
            // of half the harmonic top (just under fs/4), or of the grid's
            // 20 kHz top at 96 kHz.
            int hi = -1;
            for (int i = 0; i < d.size(); ++i) if (d.thdOk[(size_t) i]) hi = i;
            REQUIRE (hi >= 0);
            const double fTop = d.freqHz[(size_t) hi];
            const double reach = std::min (sw::harmonicTopHz (p) / 2.0, sw::gridHiHz (p));
            CHECK (fTop > reach / 1.02);
            CHECK (fTop > std::min (0.22 * sr, 0.98 * sw::kGridHiHz));
            CHECK (std::abs (db (d.thdPct[(size_t) hi]) - db (closed (fTop))) < 0.05);
        }
}

//==============================================================================
// The noise floor.
namespace
{
// Pre plays the sweep at amplitude 0.5; Post is `post (i, x)` for sample i
// of the cycle, x being Pre's sample there.
scope::SweepResult analysedWith (const sw::Plan& p, const std::function<double (int, double)>& post)
{
    std::vector<float> pre ((size_t) p.cycleSamples), out ((size_t) p.cycleSamples);
    for (int i = 0; i < p.cycleSamples; ++i)
    {
        pre[(size_t) i] = (float) (0.5 * sw::sample (p, i));
        out[(size_t) i] = (float) post (i, pre[(size_t) i]);
    }
    scope::SweepResult r;
    scope::SweepEngine::analyseCycle (p, pre, out, r);
    return r;
}

// White noise of rms `rms`, from its own seed.
std::function<double (int, double)> noiseOnly (double rms, juce::int64 seed)
{
    auto rng = std::make_shared<juce::Random> (seed);
    return [rng, rms] (int, double) { return rms * std::sqrt (3.0) * (2.0 * rng->nextDouble() - 1.0); };
}

// Programme material that has nothing to do with Pre: a few tones that come
// and go, over low-passed noise.
std::function<double (int, double)> unrelatedProgramme (double sr, juce::int64 seed)
{
    auto rng = std::make_shared<juce::Random> (seed);
    auto lp  = std::make_shared<scopetest::Biquad> (scopetest::Biquad::lowPass (sr, 3000.0, 0.7071));
    return [rng, lp, sr] (int i, double)
    {
        const double t = i / sr;
        double y = 0.0;
        const double tones[][2] = { { 110.0, 0.2 }, { 440.0, 0.1 }, { 1318.5, 0.05 }, { 2637.0, 0.03 } };
        for (const auto& tn : tones)
            y += tn[1] * (0.6 + 0.4 * std::sin (2.0 * kPi * 0.7 * t + tn[0])) * std::sin (2.0 * kPi * tn[0] * t);
        return y + lp->process (0.2 * (2.0 * rng->nextDouble() - 1.0));
    };
}
} // namespace

TEST_CASE ("Sweep floor: a response of noise alone reads its floor (calibration)")
{
    // Post holds only white noise: each response, over its floor, has an rms
    // of 1, octave by octave, at every length and rate (the 1 s sweep's
    // stretches are short: every band must still be measured). Three noises
    // pooled: one octave of one noise scatters by about 3 dB. A floor read
    // low would pass noise as distortion: never more than 3 dB; one read
    // high only says "<fl" sooner (the 1 s sweep's lowest octave, from few
    // pieces): never more than 4 dB.
    // Over all octaves the mean is within 1.5 dB.
    auto checkCalibrated = [] (double overFloorDb) { CHECK (overFloorDb < 3.0); CHECK (overFloorDb > -4.0); };
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (int len = 0; len < sw::kNumLengths; ++len)
        {
            CAPTURE (sr);
            CAPTURE (len);
            const auto p = sw::planFor (sr, sw::kLengths[len].seconds);
            constexpr int kOctaves = 14;
            std::array<double, kOctaves> s1 {}, s2 {};
            std::array<int, kOctaves> n1 {}, n2 {};
            for (int seed = 0; seed < 3; ++seed)
            {
                const auto r = analysedWith (p, noiseOnly (0.05, 11 + 3 * len + seed));
                REQUIRE (r.valid);
                for (int i = 0; i < (int) r.freqHz.size(); ++i)
                {
                    const auto o = (size_t) std::floor (std::log2 (r.freqHz[(size_t) i] / 20.0));
                    if (o >= (size_t) kOctaves) continue;
                    REQUIRE (r.linearFloor[(size_t) i] > 0.0);
                    s1[o] += std::norm (r.linear[(size_t) i]) / (r.linearFloor[(size_t) i] * r.linearFloor[(size_t) i]); ++n1[o];
                    if (! r.harmonicOk (2, i)) continue;
                    s2[o] += std::norm (r.harmonic[0][(size_t) i]) / (r.harmonicFloor[0][(size_t) i] * r.harmonicFloor[0][(size_t) i]); ++n2[o];
                }
            }
            double meanDb = 0.0;
            int octaves = 0;
            for (size_t o = 0; o < (size_t) kOctaves; ++o)
            {
                CAPTURE (20.0 * std::pow (2.0, (double) o));
                for (const auto [s, n] : { std::pair { s1[o], n1[o] }, std::pair { s2[o], n2[o] } })
                {
                    if (n < 30) continue;
                    checkCalibrated (10.0 * std::log10 (s / n));
                    meanDb += 10.0 * std::log10 (s / n);
                    ++octaves;
                }
            }
            REQUIRE (octaves > 10);
            CHECK (std::abs (meanDb / octaves) < 1.5);
        }
}

TEST_CASE ("Sweep floor: Post holding only noise is not a reading: Post isn't hearing Pre")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (int len = 0; len < sw::kNumLengths; ++len)
            for (double rms : { 1.0e-4, 0.05, 0.5 })
            {
                CAPTURE (sr);
                CAPTURE (len);
                CAPTURE (rms);
                const auto p = sw::planFor (sr, sw::kLengths[len].seconds);
                const auto d = scope::distortionFrom (analysedWith (p, noiseOnly (rms, 3 + len)));
                CHECK_FALSE (d.valid);
                CHECK (d.status == scope::SweepStatus::NotHearingPre);
            }
}

TEST_CASE ("Sweep floor: Post fed unrelated programme material is not a reading either")
{
    for (double sr : { 48000.0, 96000.0 })
        for (int len = 0; len < sw::kNumLengths; ++len)
        {
            CAPTURE (sr);
            CAPTURE (len);
            const auto p = sw::planFor (sr, sw::kLengths[len].seconds);
            const auto d = scope::distortionFrom (analysedWith (p, unrelatedProgramme (sr, 5 + len)));
            CHECK_FALSE (d.valid);
            CHECK (d.status == scope::SweepStatus::NotHearingPre);
        }
}

TEST_CASE ("Sweep floor: a clean device at a low level reads under the floor, and what is clear of it is right")
{
    const auto p = sw::planFor (scopetest::kSR, sw::kLengths[sw::kDefaultLength].seconds);
    // A clean device 40 dB down, over a -100 dB noise floor: H1 is read,
    // every harmonic is under the floor, and so is THD.
    {
        auto noise = noiseOnly (1.0e-5, 21);
        const auto d = scope::distortionFrom (analysedWith (p, [&] (int i, double x) { return 0.01 * x + noise (i, x); }));
        REQUIRE (d.valid);
        CHECK (d.status == scope::SweepStatus::Read);
        int read = 0, under = 0;
        for (int i = 0; i < d.size(); ++i)
        {
            if (! d.thdOk[(size_t) i]) continue;
            ++read;
            under += d.thdFl[(size_t) i];
            CHECK (d.thdFloorPct[(size_t) i] > 0.0f);
            for (int n = 2; n <= 5; ++n) CHECK_FALSE (d.ok (n, i));
        }
        CHECK (read > 300);
        CHECK (under > 0.95 * read);           // the odd noise peak may clear 10 dB
    }
    // A device 20 dB down with H2 at 1% (x + 0.04 x², A = 0.5), over a
    // -120 dB floor: H2 is about 50 dB clear of it (so noise moves it well
    // under 0.1 dB) and reads the closed form from 25 Hz (20-25 Hz is the
    // 2 s sweep's resolution edge); H3 is under the floor and THD is H2.
    {
        auto noise = noiseOnly (1.0e-6, 22);
        const double a2 = 0.04, A = 0.5, h2 = 100.0 * a2 * A / 2.0;
        const auto d = scope::distortionFrom (analysedWith (p, [&] (int i, double x)
                         { return 0.1 * scopetest::bandLimitedShaper (p, i, A, a2, 0.0) + noise (i, x); }));
        REQUIRE (d.valid);
        int read = 0;
        for (int i = 0; i < d.size(); ++i)
        {
            if (! d.thdOk[(size_t) i]) continue;
            CAPTURE (d.freqHz[(size_t) i]);
            REQUIRE (d.ok (2, i));
            ++read;
            if (d.freqHz[(size_t) i] >= 25.0) CHECK (std::abs (db (d.pct (2, i)) - db (h2)) < 0.1);
            if (3.0 * d.freqHz[(size_t) i] <= sw::harmonicTopHz (p)) CHECK (d.fl (3, i));
            CHECK (d.thdPct[(size_t) i] == doctest::Approx (d.pct (2, i)).epsilon (0.01));
        }
        CHECK (read > 300);
    }
}

TEST_CASE ("Sweep floor: a device's higher harmonics are not taken for noise")
{
    // H2 at 1% and every odd harmonic up to H9 at 3% each (all where the
    // sweep reads them), no noise: the floor is measured past where those
    // land (it stops before H20's place), so H2 stays clear of it and reads
    // 1% wherever H2..H5 are all read.
    const auto p = sw::planFor (scopetest::kSR, sw::kLengths[sw::kDefaultLength].seconds);
    const auto d = scope::distortionFrom (analysedWith (p, [&p] (int i, double x)
    {
        const double w = sw::envelope (p, i), ph = sw::phase (p, i);
        const double f = p.f1 * std::exp (i / p.sampleRate / p.L);
        double y = x + 0.5 * 0.01 * w * std::cos (2.0 * ph);
        for (int n = 3; n <= 9; n += 2)
            if (n * f < 0.95 * p.f2) y += 0.5 * 0.03 * w * std::sin (n * ph);
        return y;
    }));
    REQUIRE (d.valid);
    int read = 0;
    for (int i = 0; i < d.size(); ++i)
    {
        if (d.thdTop[(size_t) i] != 5 || d.freqHz[(size_t) i] < 30.0) continue;
        CAPTURE (d.freqHz[(size_t) i]);
        ++read;
        CHECK (d.ok (2, i));
        CHECK (std::abs (db (d.pct (2, i)) - db (1.0)) < kHarmonicTolDb);
    }
    CHECK (read > 200);
}

namespace
{
// A linear device: `stages` cascaded 2nd-order Butterworth sections, low-
// or high-pass at fc.
std::function<double (int, double)> filtered (const sw::Plan& p, bool lowPass, double fc, int stages)
{
    auto bq = std::make_shared<std::vector<scopetest::Biquad>>();
    for (int k = 0; k < stages; ++k)
        bq->push_back (lowPass ? scopetest::Biquad::lowPass (p.sampleRate, fc, 0.7071)
                               : scopetest::Biquad::highPass (p.sampleRate, fc, 0.7071));
    return [bq] (int, double x)
    {
        double y = x;
        for (auto& b : *bq) y = b.process (y);
        return y;
    };
}
} // namespace

TEST_CASE ("Sweep floor: a steep filter is read where it passes, not taken for a routing mistake")
{
    // An 8th-order low-pass at 300 Hz or high-pass at 2 kHz cuts most of the
    // range under any floor; what it passes is still a reading.
    for (double sr : { 44100.0, 96000.0 })
        for (bool lowPass : { true, false })
        {
            CAPTURE (sr);
            CAPTURE (lowPass);
            const auto p = sw::planFor (sr, sw::kLengths[sw::kDefaultLength].seconds);
            auto noise = noiseOnly (1.0e-6, 21);
            auto filter = filtered (p, lowPass, lowPass ? 300.0 : 2000.0, 4);
            const auto d = scope::distortionFrom (analysedWith (p, [&] (int i, double x) { return filter (i, x) + noise (i, x); }));
            CHECK (d.valid);
            CHECK (d.status == scope::SweepStatus::Read);
        }
}

TEST_CASE ("Sweep floor: a tail longer than the gap leaves a device's distortion readable")
{
    // A feedback comb (a crude reverb) after a waveshaper with H2 at 1%:
    // RT60 1.2 times the gap on the 1 s sweep, twice it on the 2 s one,
    // three times it on the 4 s one.
    // H2 stays clear of the floor at most points, and the capture is read.
    for (auto [len, rt60] : { std::pair<int, double> { 0, 0.6 }, std::pair<int, double> { 1, 1.0 }, std::pair<int, double> { 2, 1.5 } })
    {
        CAPTURE (len);
        const auto p = sw::planFor (scopetest::kSR, sw::kLengths[len].seconds);
        const int D = (int) (0.037 * p.sampleRate);
        const double g = std::pow (10.0, -3.0 * 0.037 / rt60);
        auto line = std::make_shared<std::vector<double>> ((size_t) D, 0.0);
        const auto d = scope::distortionFrom (analysedWith (p, [&p, line, D, g] (int i, double)
        {
            const double x = scopetest::bandLimitedShaper (p, i, 0.5, 0.04, 0.0);
            double& z = (*line)[(size_t) (i % D)];
            const double y = x + g * z;
            z = y;
            return y;
        }));
        REQUIRE (d.valid);
        int clear = 0, read = 0;
        for (int i = 0; i < d.size(); ++i)
        {
            if (d.freqHz[(size_t) i] < 30.0 || ! d.thdOk[(size_t) i]) continue;
            ++read;
            clear += d.ok (2, i) ? 1 : 0;
        }
        CHECK (clear > 0.9 * read);
    }
}

TEST_CASE ("Sweep floor: a hard clipper's high harmonics don't hide its low ones")
{
    // Odd harmonics at 1/n up to H99 (a square wave's, band-limited): H3
    // and H5 read within 1 dB of 33% and 20% wherever both are read, over a
    // floor (THD's) under 6%.
    const auto p = sw::planFor (scopetest::kSR, sw::kLengths[sw::kDefaultLength].seconds);
    const auto d = scope::distortionFrom (analysedWith (p, [&p] (int i, double)
    {
        const double w = sw::envelope (p, i), ph = sw::phase (p, i);
        const double f = p.f1 * std::exp (i / p.sampleRate / p.L);
        double y = 0.5 * w * std::sin (ph);
        for (int n = 3; n <= 99 && n * f < 0.95 * p.f2; n += 2) y += 0.5 * w * std::sin (n * ph) / n;
        return y;
    }));
    REQUIRE (d.valid);
    int read = 0;
    for (int i = 0; i < d.size(); ++i)
    {
        if (d.thdTop[(size_t) i] < 5 || d.freqHz[(size_t) i] < 30.0) continue;
        CAPTURE (d.freqHz[(size_t) i]);
        ++read;
        for (int n : { 3, 5 })
        {
            CAPTURE (n);
            CHECK (d.ok (n, i));
            CHECK (std::abs (db (d.pct (n, i)) - db (100.0 / n)) < 1.0);
        }
        CHECK (d.thdFloorPct[(size_t) i] < 6.0);   // H51 up, in the stretch before, raise it a little
    }
    CHECK (read > 200);
}

TEST_CASE ("Sweep floor: hum at Post is not read as harmonics, and doesn't hide the device's")
{
    // A device with H2 at 0.1%; Post also hears 50 Hz hum with its 2nd and
    // 3rd harmonics, and a steady 1 kHz tone, well over a quiet noise floor.
    // Hum lands in the harmonic windows (H2 of 25 Hz, H3 of 33 Hz...) and
    // the tone in H3..H5 of 200..333 Hz: none of it may read as the device's
    // H3..H5 (there are none), and H2 stays readable at most points.
    const auto p = sw::planFor (scopetest::kSR, sw::kLengths[sw::kDefaultLength].seconds);
    auto noise = noiseOnly (1.0e-6, 31);
    const auto d = scope::distortionFrom (analysedWith (p, [&] (int i, double x)
    {
        const double t = i / p.sampleRate;
        double hum = 0.0;
        for (int k = 1; k <= 3; ++k) hum += 1.0e-3 / k * std::sin (2.0 * kPi * 50.0 * k * t + k);
        const double h2 = 0.5 * 0.001 * sw::envelope (p, i) * std::cos (2.0 * sw::phase (p, i));
        return x + h2 + hum + 1.0e-3 * std::sin (2.0 * kPi * 1000.0 * t) + noise (i, x);
    }));
    REQUIRE (d.valid);
    int read = 0, h2 = 0;
    for (int i = 0; i < d.size(); ++i)
    {
        if (d.thdTop[(size_t) i] < 2 || d.freqHz[(size_t) i] < 30.0) continue;
        CAPTURE (d.freqHz[(size_t) i]);
        ++read;
        h2 += d.ok (2, i) ? 1 : 0;
        for (int n = 3; n <= scope::sweepdist::kMaxHarmonic; ++n)
        {
            CAPTURE (n);
            if (d.ok (n, i)) CHECK (d.pct (n, i) < kAbsentPct);
        }
    }
    CHECK (h2 > 0.85 * read);
}

TEST_CASE ("Sweep floor: hum doesn't raise the floor beside it")
{
    // Post holds noise and 50 or 60 Hz hum, up to 0 dBFS: away from the
    // hum, H2 over its floor still has an rms of 1, within 3 dB (its skirt
    // lifts the floor about 1-2 dB next to the strongest).
    for (double sr : { 44100.0, 48000.0 })
        for (double mains : { 50.0, 60.0 })
            for (double level : { 1.0e-3, 3.0e-2, 0.3, 1.0 })
            {
                CAPTURE (sr);
                CAPTURE (mains);
                CAPTURE (level);
                const auto p = sw::planFor (sr, sw::kLengths[sw::kDefaultLength].seconds);
                double s = 0.0;
                int n = 0;
                for (int seed = 0; seed < 3; ++seed)
                {
                    auto noise = noiseOnly (0.05, 41 + seed);
                    const auto r = analysedWith (p, [&] (int i, double x)
                    {
                        return noise (i, x) + level * std::sin (2.0 * kPi * mains * i / sr + seed);
                    });
                    for (int i = 0; i < (int) r.freqHz.size(); ++i)
                    {
                        const double f2 = 2.0 * r.freqHz[(size_t) i];
                        if (f2 < 30.0 || f2 > 160.0 || std::abs (f2 - mains) < 8.0 || ! r.harmonicOk (2, i)) continue;
                        s += std::norm (r.harmonic[0][(size_t) i]) / std::pow (r.harmonicFloor[0][(size_t) i], 2);
                        ++n;
                    }
                }
                REQUIRE (n > 30);
                CHECK (std::abs (10.0 * std::log10 (s / n)) < 3.0);
            }
}

TEST_CASE ("Sweep floor: a device that blows up is not taken for a routing mistake")
{
    const auto p = sw::planFor (scopetest::kSR, sw::kLengths[sw::kDefaultLength].seconds);
    const auto d = scope::distortionFrom (analysedWith (p, [] (int i, double x)
    {
        return i % 4000 == 7 ? std::numeric_limits<double>::infinity() : x;
    }));
    CHECK_FALSE (d.valid);
    CHECK (d.status != scope::SweepStatus::NotHearingPre);
}

TEST_CASE ("Sweep floor: why a capture gives nothing is said: Pre silent, no fundamental, not hearing Pre")
{
    const auto p = sw::planFor (scopetest::kSR, 1.0);
    scope::SweepResult none;
    CHECK (scope::distortionFrom (none).status == scope::SweepStatus::PreSilent);
    CHECK (scope::distortionFrom (analysedWith (p, [] (int, double) { return 0.0; })).status == scope::SweepStatus::NoFundamental);
    CHECK (scope::distortionFrom (analysedWith (p, noiseOnly (0.05, 9))).status == scope::SweepStatus::NotHearingPre);
    CHECK (scope::distortionFrom (analysedWith (p, [] (int, double x) { return x; })).status == scope::SweepStatus::Read);

    // The analyser keeps the last good result and says what the last capture gave.
    scope::SweepEngine e;
    e.prepare (scopetest::kSR);
    e.setLength (0);
    scope::SweepAnalyser a (e);
    CHECK (a.status() == scope::SweepStatus::None);
    pushCycle (e, Shaper {});
    a.analysePending();
    CHECK (a.status() == scope::SweepStatus::Read);
    const auto ep = e.plan();
    std::vector<float> pre ((size_t) ep.cycleSamples), post ((size_t) ep.cycleSamples);
    auto noise = noiseOnly (0.05, 4);
    for (int i = 0; i < ep.cycleSamples; ++i) { pre[(size_t) i] = (float) (0.5 * sw::sample (ep, i)); post[(size_t) i] = (float) noise (i, 0.0); }
    for (int pos = 0; pos < ep.cycleSamples; pos += 4096)
        e.push (pre.data() + pos, post.data() + pos, std::min (4096, ep.cycleSamples - pos), pos, true);
    a.analysePending();
    CHECK (a.status() == scope::SweepStatus::NotHearingPre);
    scope::SweepDistortion d;
    a.read (d);
    CHECK (d.valid);                                  // the last good curve
    CHECK (d.capture == 1u);
}
