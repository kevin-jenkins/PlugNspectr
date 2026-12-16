// Distortion against frequency from the exponential sweep (backlog #61):
// THD and H2..H5 from a sweep result (PnsSweepDistortion.h) against closed
// forms and against the single-tone Harmonics engine, and the worker that
// analyses each capture off the message thread (PnsSweepAnalyser.h).

#include "doctest.h"
#include "helpers.h"
#include "sweep_helpers.h"
#include "PnsSweepDistortion.h"
#include "PnsSweepAnalyser.h"
#include "PluginProcessor.h"

#include <chrono>
#include <cmath>
#include <functional>
#include <thread>
#include <vector>

namespace sw = pns::sweep;
using P = PlugNspectrPostProcessor;

namespace
{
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

pns::SweepDistortion sweepDistortion (const sw::Plan& p, const Shaper& s, const std::function<double (double)>& after)
{
    std::vector<float> pre ((size_t) p.cycleSamples), post ((size_t) p.cycleSamples);
    for (int i = 0; i < p.cycleSamples; ++i)
    {
        pre [(size_t) i] = (float) (s.A * sw::sample (p, i));
        post[(size_t) i] = (float) after (pnst::bandLimitedShaper (p, i, s.A, s.a2, s.a3));
    }
    pns::SweepResult r;
    pns::SweepEngine::analyseCycle (p, pre, post, r);
    REQUIRE (r.valid);
    return pns::distortionFrom (r);
}

// The same device on a single tone, read by Post's Harmonics engine (the
// Harmonics tab): each harmonic as a % of the fundamental at the output.
std::array<double, 4> toneHarmonicsPct (double sr, double hz, const Shaper& s, const std::function<double (double)>& after)
{
    P proc;
    proc.prepareToPlay (sr, 4800);
    const double f0 = proc.setHarmonicsTone (hz, 20.0 * std::log10 (s.A), true);
    const int N = pns::analysis::harmonicsFftSize (sr, hz);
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
void pushCycle (pns::SweepEngine& e, const Shaper& s)
{
    const auto p = e.plan();
    std::vector<float> pre ((size_t) p.cycleSamples), post ((size_t) p.cycleSamples);
    for (int i = 0; i < p.cycleSamples; ++i)
    {
        pre [(size_t) i] = (float) (s.A * sw::sample (p, i));
        post[(size_t) i] = (float) pnst::bandLimitedShaper (p, i, s.A, s.a2, s.a3);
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
        CHECK (worstThd < 0.2);
        CHECK (worst2 < 0.2);
        CHECK (worst3 < 0.2);
        CHECK (worstRest < s.pct3() / 30.0);   // H4 and H5: absent, 30 dB down
    }
}

TEST_CASE ("Sweep distortion: past the sweep a harmonic is absent; unresolved, THD is unknown")
{
    const Shaper s;
    // Absent: where 3f is past the top but 2f isn't, THD is H2 alone.
    const auto p4 = sw::planFor (48000.0, 4.0);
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
    const auto p1 = sw::planFor (48000.0, 1.0);
    const auto d1 = sweepDistortion (p1, s, identity);
    int unknown = 0;
    for (int i = 0; i < d1.size(); ++i)
    {
        bool anyUnknown = false;
        for (int n = 2; n <= 5; ++n)
            anyUnknown |= ! d1.ok (n, i) && n * d1.freqHz[(size_t) i] <= sw::harmonicTopHz (p1);
        const bool h2Read = 2.0 * d1.freqHz[(size_t) i] <= sw::harmonicTopHz (p1);
        if (anyUnknown)  { ++unknown; CHECK (d1.thdOk[(size_t) i] == 0); }
        else if (h2Read) CHECK (d1.thdOk[(size_t) i] != 0);
    }
    CHECK (unknown > 0);
    CHECK (d1.thdOk[0] == 0);   // 20 Hz on the 1 s sweep
}

TEST_CASE ("Sweep distortion: nothing from a sweep that couldn't be read")
{
    pns::SweepResult r;
    CHECK_FALSE (pns::distortionFrom (r).valid);
    const auto p = sw::planFor (48000.0, 1.0);
    std::vector<float> silent ((size_t) p.cycleSamples, 0.0f), post ((size_t) p.cycleSamples, 0.1f);
    pns::SweepEngine::analyseCycle (p, silent, post, r);
    const auto d = pns::distortionFrom (r);
    CHECK_FALSE (d.valid);
    CHECK (d.freqHz.empty());
}

TEST_CASE ("Sweep distortion: no fundamental at the output (Post silent, the device muting) reads nothing")
{
    // Pre plays; Post carries the sweep at `gain` (0: silence). Below
    // kMinGain (-100 dB) there is no fundamental to divide by, and a sweep
    // with no point read is no result, so the last curve stays up.
    const auto p = sw::planFor (48000.0, sw::kLengths[sw::kDefaultLength].seconds);
    auto run = [&p] (double gain)
    {
        std::vector<float> pre ((size_t) p.cycleSamples), post ((size_t) p.cycleSamples);
        for (int i = 0; i < p.cycleSamples; ++i)
        {
            pre [(size_t) i] = (float) (0.5 * sw::sample (p, i));
            post[(size_t) i] = (float) (gain * pre[(size_t) i]);
        }
        pns::SweepResult r;
        pns::SweepEngine::analyseCycle (p, pre, post, r);
        return pns::distortionFrom (r);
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
    const double sr = 48000.0;
    const Shaper s;
    const auto p = sw::planFor (sr, 2.0);
    auto lp = pnst::Biquad::lowPass (sr, 2000.0, 0.7071);
    const auto d = sweepDistortion (p, s, [&] (double x) { return 0.5 * lp.process (x); });
    for (double hz : { 100.0, 1000.0, 3000.0 })
    {
        CAPTURE (hz);
        auto lpTone = pnst::Biquad::lowPass (sr, 2000.0, 0.7071);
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
    pns::SweepEngine e;
    e.prepare (48000.0);
    e.setLength (0);
    pns::SweepAnalyser a (e);
    CHECK_FALSE (a.analysePending());                 // nothing captured yet
    CHECK (a.generation() == 0u);

    const Shaper s;
    pushCycle (e, s);
    REQUIRE (e.captures() == 1u);
    CHECK (a.analysePending());
    CHECK (a.generation() == 1u);
    pns::SweepDistortion d;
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
    pns::SweepEngine e;
    e.prepare (48000.0);
    e.setLength (0);
    pns::SweepAnalyser a (e);
    a.start();
    CHECK (a.running());
    pushCycle (e, Shaper {});
    for (int i = 0; i < 100 && a.generation() == 0u; ++i)
        std::this_thread::sleep_for (std::chrono::milliseconds (50));
    CHECK (a.generation() == 1u);
    a.stop();
    CHECK_FALSE (a.running());
    pushCycle (e, Shaper {});
    std::this_thread::sleep_for (std::chrono::milliseconds (300));
    CHECK (a.generation() == 1u);
}

TEST_CASE ("Sweep analyser: Post's processor analyses its captures once the editor starts it")
{
    P proc;
    proc.prepareToPlay (48000.0, 4800);
    CHECK_FALSE (proc.sweepInBackground());
    proc.startSweepBackground();
    CHECK (proc.sweepInBackground());
    CHECK (proc.sweepDistortionGeneration() == 0u);
    pns::SweepDistortion d;
    proc.getSweepDistortion (d);
    CHECK_FALSE (d.valid);
}

TEST_CASE ("Sweep distortion: agrees with 1.3.0's stepped THD sweep, and with the closed form")
{
    // The stepped sweep's readings, recorded from its engine before it was
    // removed (#61), for the waveshaper then a 2 kHz low-pass at half gain,
    // at 48 kHz: what mixers read on 1.3.0's Distortion tab.
    struct Ref { double hz, steppedPct; };
    const Ref refs[] = { { 100.0, 2.85889 }, { 1000.0, 1.80957 }, { 5000.0, 0.490265 } };
    const double sr = 48000.0;
    const Shaper s;
    auto lpRef = pnst::Biquad::lowPass (sr, 2000.0, 0.7071);
    for (int len = 0; len < sw::kNumLengths; ++len)
    {
        CAPTURE (len);
        const auto p = sw::planFor (sr, sw::kLengths[len].seconds);
        auto lp = pnst::Biquad::lowPass (sr, 2000.0, 0.7071);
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
        pns::SweepEngine e;
        e.prepare (sr);
        pushCycle (e, Shaper {});
        pns::SweepAnalyser a (e);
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
            auto lp = pnst::Biquad::lowPass (sr, 2000.0, 0.7071);
            const auto d = sweepDistortion (p, s, [&] (double x) { return 0.5 * lp.process (x); });
            auto closed = [&] (double f)
            {
                auto ref = pnst::Biquad::lowPass (sr, 2000.0, 0.7071);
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
