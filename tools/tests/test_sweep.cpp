// The exponential sine sweep (backlog #60): the plan, the sweep itself, and
// what the engine (PnsSweep.h) reads from known systems, against closed
// forms; then the engine in Post's processor, fed as Pre feeds it.

#include "doctest.h"
#include "helpers.h"
#include "PnsSweep.h"
#include "PluginProcessor.h"

#include <cmath>
#include <complex>
#include <functional>
#include <memory>
#include <vector>

namespace sw = pns::sweep;

namespace
{
const double kPi = 3.14159265358979323846;

using pnst::Biquad;

// One cycle of the sweep at `amp` (Pre), and what `system` makes of it (Post).
struct Cycle { std::vector<float> pre, post; };
Cycle runCycle (const sw::Plan& p, double amp, const std::function<double (double)>& system)
{
    Cycle c;
    c.pre.resize ((size_t) p.cycleSamples);
    c.post.resize ((size_t) p.cycleSamples);
    for (int i = 0; i < p.cycleSamples; ++i)
    {
        const double x = amp * sw::sample (p, i);
        c.pre [(size_t) i] = (float) x;
        c.post[(size_t) i] = (float) system (x);
    }
    return c;
}

pns::SweepResult analyse (const sw::Plan& p, double amp, const std::function<double (double)>& system)
{
    const auto c = runCycle (p, amp, system);
    pns::SweepResult r;
    pns::SweepEngine::analyseCycle (p, c.pre, c.post, r);
    return r;
}
} // namespace

TEST_CASE ("Sweep: the plan keeps f1 L whole, so the harmonics stay in phase")
{
    for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
        for (const auto& len : sw::kLengths)
        {
            CAPTURE (sr); CAPTURE (len.seconds);
            const auto p = sw::planFor (sr, len.seconds);
            REQUIRE (p.valid);
            const double cycles = p.f1 * p.L;
            CHECK (cycles == doctest::Approx (std::round (cycles)).epsilon (1e-12));
            CHECK (p.f2 == doctest::Approx (sw::kNyquistShare * sr));
            // The sweep lasts L ln(f2/f1), close to what was asked.
            CHECK (p.sweepSamples == (int) std::ceil (p.L * std::log (p.f2 / p.f1) * sr));
            CHECK (std::abs (p.sweepSamples / sr - len.seconds) < 0.5 * std::log (p.f2 / p.f1) / p.f1 + 1e-9);
            CHECK (p.cycleSamples == p.sweepSamples + p.gapSamples);
            CHECK (p.fftSize >= p.cycleSamples);
            CHECK ((p.fftSize & (p.fftSize - 1)) == 0);
        }
    // Longer lengths, longer sweeps.
    const auto a = sw::planFor (48000.0, sw::kLengths[0].seconds), b = sw::planFor (48000.0, sw::kLengths[2].seconds);
    CHECK (b.sweepSamples > 2 * a.sweepSamples);
    CHECK_FALSE (sw::planFor (0.0, 2.0).valid);
}

TEST_CASE ("Sweep: the n-th harmonic of the sweep is the sweep, L ln n earlier")
{
    // sin (n phi(t)) = sin (phi(t + L ln n)): the identity the separation
    // rests on, checked on the closed form at a few instants.
    const auto p = sw::planFor (48000.0, 2.0);
    const double twoPi = 2.0 * kPi;
    auto phi = [&] (double t) { return twoPi * p.f1 * p.L * std::exp (t / p.L); };
    for (int n = 2; n <= sw::kMaxHarmonic; ++n)
        for (double t : { 0.01, 0.3, 0.9 })
        {
            CAPTURE (n); CAPTURE (t);
            CHECK (std::sin (n * phi (t)) == doctest::Approx (std::sin (phi (t + p.L * std::log ((double) n)))).epsilon (1e-6));
        }
    // The generator is that sweep: starts at 0, fades to 0 at its end, then silence.
    CHECK (sw::sample (p, 0) == doctest::Approx (0.0).epsilon (1e-9));
    CHECK (sw::sample (p, 1000) == doctest::Approx (std::sin (phi (1000.0 / 48000.0))).epsilon (1e-12));
    CHECK (std::abs (sw::sample (p, p.sweepSamples - 1)) < 1e-3);
    CHECK (sw::sample (p, p.sweepSamples) == 0.0);
    CHECK (sw::harmonicDelaySamples (p, 2) == doctest::Approx (-p.L * std::log (2.0) * 48000.0));
}

TEST_CASE ("Sweep: a wire reads 0 dB and 0 degrees, and no harmonics")
{
    const auto p = sw::planFor (48000.0, 1.0);
    const auto r = analyse (p, 0.5, [] (double x) { return x; });
    REQUIRE (r.valid);
    REQUIRE (r.freqHz.size() == (size_t) sw::kGridPoints);
    CHECK (r.freqHz.front() == doctest::Approx (20.0));
    CHECK (r.freqHz.back()  == doctest::Approx (20000.0));
    for (int i = 0; i < sw::kGridPoints; ++i)
    {
        CAPTURE (r.freqHz[(size_t) i]);
        CHECK (std::abs (r.linearDb (i)) < 0.01);
        CHECK (std::abs (r.phaseDeg (i)) < 0.5);
        for (int n = 2; n <= sw::kMaxHarmonic; ++n)
            if (r.harmonicOk (n, i)) CHECK (r.harmonicDb (n, i) < -100.0);
    }
}

TEST_CASE ("Sweep: a gain reads as that gain, whatever level Pre plays")
{
    const auto p = sw::planFor (48000.0, 1.0);
    for (double amp : { 0.05, 0.5, 1.0 })
    {
        CAPTURE (amp);
        const auto r = analyse (p, amp, [] (double x) { return 0.5 * x; });
        REQUIRE (r.valid);
        for (int i = 0; i < sw::kGridPoints; i += 17)
            CHECK (r.linearDb (i) == doctest::Approx (20.0 * std::log10 (0.5)).epsilon (0.001));
    }
}

TEST_CASE ("Sweep: an EQ reads within 0.2 dB of its exact response, 20 Hz to 20 kHz")
{
    // Acceptance: a known EQ, by sweep, within 0.2 dB from 20 Hz to 20 kHz
    // (against its exact response; the noise-measured curve of the same EQ
    // is compared in the processor's tests).
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (const auto& len : sw::kLengths)
        {
            CAPTURE (sr); CAPTURE (len.seconds);
            auto shelf = Biquad::highShelf (sr, 6000.0, 5.0);
            auto bell  = Biquad::peak (sr, 350.0, 1.0, -4.0);
            const auto ref = std::make_pair (shelf, bell);
            const auto p = sw::planFor (sr, len.seconds);
            const auto r = analyse (p, 0.5, [&] (double x) { return bell.process (shelf.process (x)); });
            REQUIRE (r.valid);
            CHECK (r.freqHz.back() == doctest::Approx (20000.0));
            double worst = 0.0, worstPh = 0.0;
            for (int i = 0; i < sw::kGridPoints; ++i)
            {
                const double f = r.freqHz[(size_t) i];
                const auto want = ref.first.response (f, sr) * ref.second.response (f, sr);
                worst = std::max (worst, std::abs (r.linearDb (i) - pns::SweepResult::db (want)));
                worstPh = std::max (worstPh, std::abs (std::arg (r.linear[(size_t) i] / want)) * 180.0 / kPi);
            }
            CHECK (worst < 0.2);
            CHECK (worstPh < 2.0);
        }
}

// y = x + a2 x² + a3 x³ for x = A w sin phi, written as its harmonics
//   x² = A² w² (1 - cos 2 phi) / 2,   x³ = A³ w³ (3 sin phi - sin 3 phi) / 4
// with each harmonic muted as it nears Nyquist: an oversampled waveshaper.
// Computed sample by sample, a memoryless one at the plain rate folds its
// harmonics above Nyquist back down; a folded harmonic is off the sweep's
// time map and lands anywhere, in the linear window too, whatever the engine.
double bandLimitedShaper (const sw::Plan& p, int i, double A, double a2, double a3)
{
    const double w = sw::envelope (p, i);
    if (w == 0.0) return 0.0;
    const double ph = sw::phase (p, i);
    const double f  = p.f1 * std::exp (i / p.sampleRate / p.L);   // instantaneous frequency
    auto mute = [&] (int n)
    {
        const double ny = 0.5 * p.sampleRate, from = 0.95 * ny;
        return n * f <= from ? 1.0 : n * f >= ny ? 0.0 : 0.5 * (1.0 + std::cos (kPi * (n * f - from) / (ny - from)));
    };
    const double x = A * w * std::sin (ph);
    return x + a2 * A * A * w * w * 0.5 * (1.0 - mute (2) * std::cos (2.0 * ph))
             + a3 * A * A * A * w * w * w * 0.25 * (3.0 * std::sin (ph) - mute (3) * std::sin (3.0 * ph));
}

TEST_CASE ("Sweep: a polynomial waveshaper gives its H2 and H3")
{
    // Acceptance: y = x + a2 x² + a3 x³ with x = A sin: H2 = a2 A / 2 and
    // H3 = a3 A² / 4 of the input tone, flat in frequency; the fundamental
    // gains 3/4 a3 A²; H4 and up are absent.
    const double A = 0.5, a2 = 0.1, a3 = 0.05;
    const double h2 = 20.0 * std::log10 (a2 * A / 2.0), h3 = 20.0 * std::log10 (a3 * A * A / 4.0);
    const double h1 = 20.0 * std::log10 (1.0 + 0.75 * a3 * A * A);
    for (const auto& len : sw::kLengths)
    {
        CAPTURE (len.seconds);
        const auto p = sw::planFor (48000.0, len.seconds);
        std::vector<float> pre ((size_t) p.cycleSamples), post ((size_t) p.cycleSamples);
        for (int i = 0; i < p.cycleSamples; ++i)
        {
            pre [(size_t) i] = (float) (A * sw::sample (p, i));
            post[(size_t) i] = (float) bandLimitedShaper (p, i, A, a2, a3);
        }
        pns::SweepResult r;
        pns::SweepEngine::analyseCycle (p, pre, post, r);
        REQUIRE (r.valid);
        double worst1 = 0.0, worst2 = 0.0, worst3 = 0.0, worstRest = -300.0;
        int read2 = 0, read3 = 0;
        for (int i = 0; i < sw::kGridPoints; ++i)
        {
            worst1 = std::max (worst1, std::abs (r.linearDb (i) - h1));
            if (r.harmonicOk (2, i)) { worst2 = std::max (worst2, std::abs (r.harmonicDb (2, i) - h2)); ++read2; }
            if (r.harmonicOk (3, i)) { worst3 = std::max (worst3, std::abs (r.harmonicDb (3, i) - h3)); ++read3; }
            for (int n = 4; n <= sw::kMaxHarmonic; ++n)
                if (r.harmonicOk (n, i)) worstRest = std::max (worstRest, r.harmonicDb (n, i));
        }
        CHECK (worst1 < 0.05);
        CHECK (worst2 < 0.2);
        // Their phases too: a2 x² adds -a2 A²/2 cos 2 phi, H2 at -90 degrees;
        // a3 x³ adds -a3 A³/4 sin 3 phi, H3 at 180 degrees.
        double worstPh2 = 0.0, worstPh3 = 0.0;
        for (int i = 0; i < sw::kGridPoints; ++i)
        {
            const auto ph = [&] (int n) { return std::arg (r.harmonic[(size_t) (n - 2)][(size_t) i]) * 180.0 / kPi; };
            if (r.harmonicOk (2, i)) worstPh2 = std::max (worstPh2, std::abs (ph (2) + 90.0));
            if (r.harmonicOk (3, i)) worstPh3 = std::max (worstPh3, 180.0 - std::abs (ph (3)));
        }
        CHECK (worstPh2 < 2.0);
        CHECK (worstPh3 < 2.0);
        CHECK (worst3 < 0.2);
        CHECK (worstRest < h3 - 30.0);
        CHECK (read2 > sw::kGridPoints / 2);
        CHECK (read3 > sw::kGridPoints / 3);
    }
}

TEST_CASE ("Sweep: latency left after alignment is found, and every window follows it")
{
    // 25 ms of uncompensated latency on the 1 s sweep (L = 0.1 s): H3 sits
    // 20 ms from H2's window, so fixed windows read H3 in H2's. Both ways:
    // Post late (a look-ahead) and Pre late (alignment overshooting).
    const double A = 0.5, a2 = 0.1, a3 = 0.05;
    const double h2 = 20.0 * std::log10 (a2 * A / 2.0), h3 = 20.0 * std::log10 (a3 * A * A / 4.0);
    const auto p = sw::planFor (48000.0, 1.0);
    for (int delay : { 1200, -1200 })
    {
        CAPTURE (delay);
        std::vector<float> pre ((size_t) p.cycleSamples, 0.0f), post ((size_t) p.cycleSamples, 0.0f);
        for (int i = 0; i < p.cycleSamples; ++i)
        {
            const int ip = delay < 0 ? i + delay : i, io = delay > 0 ? i - delay : i;
            if (ip >= 0) pre [(size_t) i] = (float) (A * sw::sample (p, ip));
            if (io >= 0) post[(size_t) i] = (float) bandLimitedShaper (p, io, A, a2, a3);
        }
        pns::SweepResult r;
        pns::SweepEngine::analyseCycle (p, pre, post, r);
        REQUIRE (r.valid);
        CHECK (r.delaySamples == delay);
        double worst2 = 0.0, worst3 = 0.0, worstPh = 0.0, worstPh2 = 0.0;
        for (int i = 0; i < sw::kGridPoints; ++i)
        {
            if (r.harmonicOk (2, i))
            {
                worst2 = std::max (worst2, std::abs (r.harmonicDb (2, i) - h2));
                // H2 at -90 deg plus the delay's ramp at 2f
                const double w2 = 2.0 * kPi * 2.0 * r.freqHz[(size_t) i] * delay / p.sampleRate;
                const auto  h   = r.harmonic[0][(size_t) i] * std::polar (1.0, w2) * std::polar (1.0, kPi / 2.0);
                worstPh2 = std::max (worstPh2, std::abs (std::arg (h)) * 180.0 / kPi);
            }
            if (r.harmonicOk (3, i)) worst3 = std::max (worst3, std::abs (r.harmonicDb (3, i) - h3));
            const double w = 2.0 * kPi * r.freqHz[(size_t) i] * delay / p.sampleRate;   // the delay's phase
            if (r.freqHz[(size_t) i] < 15000.0)
                worstPh = std::max (worstPh, std::abs (std::arg (r.linear[(size_t) i] * std::polar (1.0, w))) * 180.0 / kPi);
        }
        CHECK (worst2 < 0.2);
        CHECK (worst3 < 0.2);
        CHECK (worstPh < 2.0);   // phase from Pre as aligned: the delay's own ramp
        CHECK (worstPh2 < 2.0);  // and the harmonics' too
    }
}

TEST_CASE ("Sweep: a filter that peaks after its start keeps its own phase")
{
    // Two 200 Hz low-pass sections (4th order): no latency, but the impulse
    // response peaks ~100 samples in. The windows follow the peak; the
    // phase must still be the filter's own, not the peak taken out.
    const auto p = sw::planFor (48000.0, 2.0);
    auto s1 = Biquad::lowPass (p.sampleRate, 200.0, 0.7071), s2 = s1;
    const auto ref = s1;
    std::vector<float> pre ((size_t) p.cycleSamples), post ((size_t) p.cycleSamples);
    for (int i = 0; i < p.cycleSamples; ++i)
    {
        const double x = 0.5 * sw::sample (p, i);
        pre [(size_t) i] = (float) x;
        post[(size_t) i] = (float) s2.process (s1.process (x));
    }
    pns::SweepResult r;
    pns::SweepEngine::analyseCycle (p, pre, post, r);
    REQUIRE (r.valid);
    CHECK (r.delaySamples > 50);
    double worst = 0.0, worstPh = 0.0;
    for (int i = 0; i < sw::kGridPoints && r.freqHz[(size_t) i] <= 1000.0; ++i)
    {
        const auto want = ref.response (r.freqHz[(size_t) i], p.sampleRate) * ref.response (r.freqHz[(size_t) i], p.sampleRate);
        worst   = std::max (worst, std::abs (r.linearDb (i) - 20.0 * std::log10 (std::abs (want))));
        worstPh = std::max (worstPh, std::abs (std::arg (r.linear[(size_t) i] / want)) * 180.0 / kPi);
    }
    CHECK (worst < 0.2);
    CHECK (worstPh < 2.0);
}

TEST_CASE ("Sweep: silent Pre gives no result, not NaN")
{
    const auto p = sw::planFor (48000.0, 1.0);
    std::vector<float> silent ((size_t) p.cycleSamples, 0.0f), post ((size_t) p.cycleSamples, 0.1f);
    pns::SweepResult r;
    r.valid = true;
    pns::SweepEngine::analyseCycle (p, silent, post, r);
    CHECK_FALSE (r.valid);
    CHECK (pns::SweepResult::db (std::complex<double> (std::nan (""), 0.0)) == doctest::Approx (-300.0));

    pns::SweepEngine e;
    e.prepare (48000.0);
    e.setLength (0);
    const auto q = e.plan();
    std::vector<float> zero ((size_t) q.cycleSamples, 0.0f);
    for (int pos = 0; pos < q.cycleSamples; pos += 4096)
        e.push (zero.data() + pos, zero.data() + pos, std::min (4096, q.cycleSamples - pos), pos, true);
    REQUIRE (e.captures() == 1u);
    CHECK_FALSE (e.analyse (r));
}

TEST_CASE ("Sweep: a harmonic past the swept range is not read")
{
    const auto p = sw::planFor (48000.0, 4.0);
    const auto r = analyse (p, 0.5, [] (double x) { return x; });
    const double top = p.f2 * std::pow (2.0, -sw::kEdgeOctaves);
    for (int i = 0; i < sw::kGridPoints; ++i)
        for (int n = 2; n <= sw::kMaxHarmonic; ++n)
            if (r.freqHz[(size_t) i] > 200.0)
                CHECK (r.harmonicOk (n, i) == (n * r.freqHz[(size_t) i] <= top));
}

TEST_CASE ("Sweep: a harmonic is read only where its window resolves it")
{
    // Harmonic n starts at n f1 (where the sweep starts) and is read from
    // kMinWindowCycles of its window's frequency step above that. H3's
    // window is L (ln 4/3 + ln 3/2) / 2: 35 ms for the 1 s sweep (L = 0.1 s),
    // which reads H3 of 28 Hz 0.5 dB off.
    auto lowestRead = [] (double seconds, int n)
    {
        const auto p = sw::planFor (48000.0, seconds);
        const auto r = analyse (p, 0.5, [] (double x) { return x; });
        for (int i = 0; i < sw::kGridPoints; ++i)
            if (r.harmonicOk (n, i)) return r.freqHz[(size_t) i];
        return 0.0;
    };
    const auto p1 = sw::planFor (48000.0, 1.0);
    const double win3 = p1.L * 0.5 * (std::log (4.0 / 3.0) + std::log (3.0 / 2.0));
    CHECK (lowestRead (1.0, 3) == doctest::Approx (p1.f1 + sw::kMinWindowCycles / win3 / 3.0).epsilon (0.03));
    CHECK (lowestRead (1.0, 3) > 40.0);
    CHECK (lowestRead (1.0, 2) > 30.0);
    // Longer sweeps read lower: the 4 s one to the bottom of the grid.
    CHECK (lowestRead (2.0, 3) < 30.0);
    for (int n = 2; n <= 3; ++n)
        CHECK (lowestRead (4.0, n) == doctest::Approx (sw::kGridLoHz));
}

TEST_CASE ("Sweep: the engine records a whole cycle from its start, and shows progress")
{
    pns::SweepEngine e;
    e.prepare (48000.0);
    e.setLength (0);
    const auto p = e.plan();
    REQUIRE (p.valid);
    auto bell = Biquad::peak (48000.0, 1000.0, 1.0, 6.0);
    const auto c = runCycle (p, 0.5, [&] (double x) { return bell.process (x); });
    constexpr int kBlock = 512;
    // Start mid-cycle: nothing recorded until the cycle comes round to 0.
    const int startAt = p.cycleSamples / 2;
    int pos = startAt;
    auto feed = [&] (int samples)
    {
        for (int done = 0; done < samples; )
        {
            const int n = std::min (kBlock, std::min (samples - done, p.cycleSamples - pos));
            e.push (c.pre.data() + pos, c.post.data() + pos, n, pos, true);
            pos = (pos + n) % p.cycleSamples;
            done += n;
        }
    };
    feed (p.cycleSamples - startAt);
    CHECK (e.captures() == 0u);
    CHECK (e.progress() == 0.0f);
    feed (p.cycleSamples / 2);
    CHECK (e.progress() == doctest::Approx (0.5).epsilon (0.02));
    CHECK (e.captures() == 0u);
    pns::SweepResult r;
    CHECK_FALSE (e.analyse (r));
    feed (p.cycleSamples - p.cycleSamples / 2);
    CHECK (e.captures() == 1u);
    REQUIRE (e.analyse (r));
    CHECK (r.capture == 1u);
    const int i1k = (int) std::lround ((sw::kGridPoints - 1) * std::log (1000.0 / 20.0) / std::log (1000.0));
    CHECK (r.linearDb (i1k) == doctest::Approx (6.0).epsilon (0.02));
}

TEST_CASE ("Sweep: a block of Pre that isn't real drops the cycle it is in")
{
    pns::SweepEngine e;
    e.prepare (48000.0);
    e.setLength (0);
    const auto p = e.plan();
    const auto c = runCycle (p, 0.5, [] (double x) { return x; });
    auto feedCycle = [&] (int badBlock)
    {
        int block = 0;
        for (int pos = 0; pos < p.cycleSamples; pos += 512, ++block)
        {
            const int n = std::min (512, p.cycleSamples - pos);
            e.push (c.pre.data() + pos, c.post.data() + pos, n, pos, block != badBlock);
        }
    };
    feedCycle (10);
    CHECK (e.captures() == 0u);
    feedCycle (-1);
    CHECK (e.captures() == 1u);
    // A jump in position (a skipped block) drops it too.
    int block = 0;
    for (int pos = 0; pos < p.cycleSamples; pos += 512, ++block)
        if (block != 20)
            e.push (c.pre.data() + pos, c.post.data() + pos, std::min (512, p.cycleSamples - pos), pos, true);
    CHECK (e.captures() == 1u);
}

TEST_CASE ("Sweep: a new sample rate forgets the last capture")
{
    // Its buffers are sized for the new rate: a lower rate's are shorter
    // than the last capture at the old one.
    pns::SweepEngine e;
    e.prepare (96000.0);
    e.setLength (2);
    const auto p = e.plan();
    const auto c = runCycle (p, 0.5, [] (double x) { return x; });
    for (int pos = 0; pos < p.cycleSamples; pos += 4096)
        e.push (c.pre.data() + pos, c.post.data() + pos, std::min (4096, p.cycleSamples - pos), pos, true);
    REQUIRE (e.captures() == 1u);
    e.prepare (44100.0);
    pns::SweepResult r;
    CHECK_FALSE (e.analyse (r));
    CHECK (e.plan().sampleRate == 44100.0);
}

TEST_CASE ("Sweep: a length change drops the capture under way and plans the new length")
{
    pns::SweepEngine e;
    e.prepare (48000.0);
    e.setLength (0);
    const auto p0 = e.plan();
    const auto c = runCycle (p0, 0.5, [] (double x) { return x; });
    e.push (c.pre.data(), c.post.data(), 4096, 0, true);
    CHECK (e.progress() > 0.0f);
    e.setLength (2);
    CHECK (e.length() == 2);
    const auto p2 = e.plan();
    CHECK (p2.sweepSamples > p0.sweepSamples);
    // The old cycle's remaining samples don't finish a capture of the new length.
    for (int pos = 4096; pos < p0.cycleSamples; pos += 4096)
        e.push (c.pre.data() + pos, c.post.data() + pos, std::min (4096, p0.cycleSamples - pos), pos, true);
    CHECK (e.captures() == 0u);
    CHECK (e.progress() == 0.0f);
}

//==============================================================================
// Through Post's processor: Pre's sweep as Pre publishes it (its mode, its
// cycle position, its length), through a "plugin", into analyseBlock.
namespace
{
using P = PlugNspectrPostProcessor;

std::unique_ptr<P> sweepPost (int lengthIndex, double sr = pnst::kSR)
{
    auto proc = std::make_unique<P>();
    proc->setRateAndBufferSizeDetails (sr, pnst::kBlk);
    proc->prepareToPlay (sr, pnst::kBlk);
    proc->setSweepLength (lengthIndex);
    proc->setSweepMeasuring (true);
    return proc;
}

// Pre plays `samples` of the sweep from cycle position `pos` (moved on) at
// `amp`; Post gets it through `plugin`, with Pre's report `stim`.
struct SweepFeed
{
    sw::Plan plan;
    double amp = 0.5;
    int pos = 0;
    P::PreStimulus stim { pns::StimSweep, 0, 0 };
    std::function<double (double)> plugin = [] (double x) { return x; };

    void run (P& proc, int samples, int block = pnst::kBlk)
    {
        for (int done = 0; done < samples; done += block)
        {
            const int n = std::min (block, samples - done);
            juce::AudioBuffer<float> pre (1, n), post (1, n);
            for (int i = 0; i < n; ++i)
            {
                const double x = amp * sw::sample (plan, (pos + i) % plan.cycleSamples);
                pre.setSample (0, i, (float) x);
                post.setSample (0, i, (float) plugin (x));
            }
            stim.position = (uint32_t) pos;
            proc.injectProgramBlock (pre, post, stim);
            pos = (pos + n) % plan.cycleSamples;
        }
    }
};

SweepFeed feedFor (int lengthIndex)
{
    SweepFeed f;
    f.plan = sw::planFor (pnst::kSR, sw::kLengths[lengthIndex].seconds);
    f.stim.sweepLength = (uint32_t) lengthIndex;
    return f;
}

// White noise through `eq` into the EQ engine (64k frames: fine at 20 Hz).
P::MeasResult noiseMeasured (std::function<float (float)> eq)
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, pnst::kBlk);
    proc->setEqFftSize (65536);
    juce::Random rng (11);
    std::vector<float> pre ((size_t) pnst::kBlk), post ((size_t) pnst::kBlk);
    for (int b = 0; b < 600; ++b)
    {
        for (int i = 0; i < pnst::kBlk; ++i)
        {
            pre[(size_t) i]  = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);
            post[(size_t) i] = eq (pre[(size_t) i]);
        }
        proc->injectMeasurementBlock (pre.data(), post.data(), pnst::kBlk);
    }
    P::MeasResult r;
    proc->getMeasurement (r);
    return r;
}

double noiseDbAt (const P::MeasResult& r, double f)
{
    const double b = f * r.fftSize / pnst::kSR;
    const int k = (int) b;
    const double a = b - k;
    return r.magDb[(size_t) k] * (1.0 - a) + r.magDb[(size_t) k + 1] * a;
}
} // namespace

TEST_CASE ("Sweep in Post: an EQ matches its noise-measured curve within 0.2 dB, 20 Hz to 20 kHz")
{
    // Acceptance: the same EQ, measured by sweep and by the noise
    // measurement, within 0.2 dB across 20 Hz..20 kHz.
    const auto shelf = Biquad::highShelf (pnst::kSR, 6000.0, 5.0);
    const auto bell  = Biquad::peak (pnst::kSR, 350.0, 1.0, -4.0);
    auto s0 = shelf; auto b0 = bell;
    const auto noise = noiseMeasured ([&] (float x) { return b0.process (s0.process (x)); });
    auto proc = sweepPost (1);
    auto feed = feedFor (1);
    auto s1 = shelf; auto b1 = bell;
    feed.plugin = [&] (double x) { return b1.process (s1.process (x)); };
    feed.run (*proc, 2 * feed.plan.cycleSamples);
    pns::SweepResult r;
    REQUIRE (proc->analyseSweep (r));
    double worst = 0.0, worstAt = 0.0;
    for (int i = 0; i < sw::kGridPoints; ++i)
    {
        const double f = r.freqHz[(size_t) i];
        const double want = noiseDbAt (noise, f);
        const double err = std::abs (r.linearDb (i) - want);
        if (err > worst) { worst = err; worstAt = f; }
    }
    MESSAGE ("sweep against noise: worst " << worst << " dB, at " << worstAt << " Hz");
    CHECK (worst < 0.2);
    CHECK (r.freqHz.front() == doctest::Approx (20.0));
    CHECK (r.freqHz.back()  == doctest::Approx (20000.0));
}

TEST_CASE ("Sweep in Post: progress climbs through a cycle and a capture lands at its end")
{
    auto proc = sweepPost (0);
    auto feed = feedFor (0);
    const int cycle = feed.plan.cycleSamples;
    CHECK (proc->getSweepProgress() == 0.0f);
    feed.run (*proc, cycle / 4);
    CHECK (proc->getSweepProgress() == doctest::Approx (0.25).epsilon (0.05));
    feed.run (*proc, cycle / 2);
    CHECK (proc->getSweepProgress() == doctest::Approx (0.75).epsilon (0.05));
    CHECK (proc->sweepCaptures() == 0u);
    feed.run (*proc, cycle - cycle / 4 - cycle / 2);
    CHECK (proc->sweepCaptures() == 1u);
    feed.run (*proc, cycle);
    CHECK (proc->sweepCaptures() == 2u);
}

TEST_CASE ("Sweep in Post: nothing is recorded unless Pre plays this sweep, at this rate, while measuring")
{
    auto capturesAfterACycle = [] (std::function<void (P&, SweepFeed&)> change)
    {
        auto proc = sweepPost (0);
        auto feed = feedFor (0);
        change (*proc, feed);
        feed.run (*proc, feed.plan.cycleSamples + pnst::kBlk);
        return proc->sweepCaptures();
    };
    CHECK (capturesAfterACycle ([] (P&, SweepFeed&) {}) == 1u);
    CHECK (capturesAfterACycle ([] (P& p, SweepFeed&) { p.setSweepMeasuring (false); }) == 0u);
    CHECK (capturesAfterACycle ([] (P&, SweepFeed& f) { f.stim.mode = pns::StimLevelStep; }) == 0u);
    // Pre still plays the old length (its command not through yet).
    CHECK (capturesAfterACycle ([] (P&, SweepFeed& f) { f.stim.sweepLength = 1; }) == 0u);
    // Pre at another rate than Post.
    CHECK (capturesAfterACycle ([] (P& p, SweepFeed&) { p.setRateAndBufferSizeDetails (44100.0, pnst::kBlk); }) == 0u);
}

TEST_CASE ("Sweep in Post: it says whether Pre plays this sweep, and progress drops when it stops")
{
    auto proc = sweepPost (0);
    auto feed = feedFor (0);
    CHECK_FALSE (proc->isSweepRunning());
    feed.run (*proc, feed.plan.cycleSamples / 2);
    CHECK (proc->isSweepRunning());
    CHECK (proc->getSweepProgress() > 0.4f);
    proc->setSweepMeasuring (false);               // stopped mid-cycle
    feed.run (*proc, pnst::kBlk);
    CHECK (proc->getSweepProgress() == 0.0f);
    proc->setSweepMeasuring (true);
    feed.stim.sweepLength = 2;                     // Pre still on another length
    feed.run (*proc, pnst::kBlk);
    CHECK_FALSE (proc->isSweepRunning());
    feed.stim = { pns::StimLevelStep, 0, 0 };      // another stimulus has the command
    feed.run (*proc, pnst::kBlk);
    CHECK_FALSE (proc->isSweepRunning());
}

TEST_CASE ("Sweep in Post: host blocks larger than Post's analysis pieces are placed right")
{
    // Post analyses a host block in 4096-sample pieces, each at its offset
    // into Pre's block; Pre reports the position of the block's start.
    for (int block : { 8192, 20000 })
    {
        CAPTURE (block);
        auto proc = sweepPost (0);
        auto feed = feedFor (0);
        auto bell = Biquad::peak (pnst::kSR, 1000.0, 1.0, 6.0);
        feed.plugin = [&] (double x) { return bell.process (x); };
        feed.run (*proc, 2 * feed.plan.cycleSamples + block, block);
        pns::SweepResult r;
        REQUIRE (proc->analyseSweep (r));
        double worst = 0.0;
        for (int i = 0; i < sw::kGridPoints; ++i)
            worst = std::max (worst, std::abs (r.linearDb (i) - Biquad::peak (pnst::kSR, 1000.0, 1.0, 6.0).magDb (r.freqHz[(size_t) i], pnst::kSR)));
        CHECK (worst < 0.05);
        CHECK (r.delaySamples == 0);
    }
}

TEST_CASE ("Sweep in Post: many Pre glitches with the null off don't mark later Pre stale")
{
    // The list of stale ranges holds 8; once full, its last range stretches
    // over everything since. It must be emptied as the ranges age out, null
    // on or not, or a glitch long after the first eight drops a cycle whose
    // Pre was all real.
    constexpr int kLag = 20000;
    auto proc = sweepPost (0);
    proc->setAlignLag (kLag);
    auto feed = feedFor (0);
    for (int g = 0; g < 9; ++g)                    // nine glitches, a clean block apart
    {
        proc->missPreBlockForTest();
        feed.run (*proc, 2 * pnst::kBlk);
    }
    feed.run (*proc, 3 * feed.plan.cycleSamples);  // well clear of them
    const int cycle = feed.plan.cycleSamples;
    // The next block whose aligned Pre holds a cycle's end: a glitch there
    // marks only Pre that alignment reads later, not this block.
    for (;;)
    {
        const int alignedStart = ((feed.pos - kLag) % cycle + cycle) % cycle;
        if (alignedStart + pnst::kBlk >= cycle && alignedStart < cycle) break;
        feed.run (*proc, pnst::kBlk);
    }
    const auto before = proc->sweepCaptures();
    proc->missPreBlockForTest();
    feed.run (*proc, pnst::kBlk);
    CHECK (proc->sweepCaptures() == before + 1u);
}

TEST_CASE ("Sweep in Post: a missed Pre block drops the cycle it falls in")
{
    auto proc = sweepPost (0);
    auto feed = feedFor (0);
    const int cycle = feed.plan.cycleSamples;
    feed.run (*proc, cycle / 2);
    proc->missPreBlockForTest();
    feed.run (*proc, cycle - cycle / 2);
    CHECK (proc->sweepCaptures() == 0u);
    feed.run (*proc, cycle);
    CHECK (proc->sweepCaptures() == 1u);
}

TEST_CASE ("Sweep in Post: with a chain delay longer than the gap, the first sweep reads right once aligned")
{
    // The aligned Pre is alignLag samples older than Pre's report, so it sits
    // that far earlier in the cycle. Counted from the report alone, the first
    // capture after silence would start `delay` early and miss the end of
    // the sweep. (Later cycles hide it: back to back, a capture that starts
    // early is the same periodic cycle, rotated.)
    constexpr int kDelay = 30000;   // 0.625 s; the gap is 0.5 s
    auto proc = sweepPost (1);
    proc->setAlignLag (kDelay);
    std::vector<double> line ((size_t) kDelay, 0.0);
    size_t at = 0;
    auto delay = [&] (double x) { const double y = line[at]; line[at] = x; at = (at + 1) % line.size(); return y; };
    {   // Silence first: real Pre, no stimulus, through the delay.
        juce::AudioBuffer<float> pre (1, pnst::kBlk), post (1, pnst::kBlk);
        pre.clear();
        for (int b = 0; b < 2 * kDelay / pnst::kBlk; ++b)
        {
            for (int i = 0; i < pnst::kBlk; ++i) post.setSample (0, i, (float) delay (0.0));
            proc->injectProgramBlock (pre, post);
        }
    }
    auto feed = feedFor (1);
    feed.plugin = delay;
    feed.run (*proc, feed.plan.cycleSamples + kDelay + pnst::kBlk);
    REQUIRE (proc->sweepCaptures() == 1u);
    pns::SweepResult r;
    REQUIRE (proc->analyseSweep (r));
    double worst = 0.0, worstPh = 0.0;
    for (int i = 0; i < sw::kGridPoints; ++i)
    {
        worst   = std::max (worst, std::abs (r.linearDb (i)));
        worstPh = std::max (worstPh, std::abs (r.phaseDeg (i)));
    }
    CHECK (worst < 0.05);
    CHECK (worstPh < 1.0);
}

TEST_CASE ("Sweep in Post: the command asks Pre for the sweep only when nothing else is playing")
{
    auto proc = sweepPost (2);
    proc->setSweepLevelDb (-18.0f);
    pns::PNS_CmdBlock idle;
    auto c = proc->withSweepCommand (idle);
    CHECK (c.dynMeasureMode == pns::StimSweep);
    CHECK (c.sweepLength == 2u);
    CHECK (c.testToneLevelDb == doctest::Approx (-18.0));

    pns::PNS_CmdBlock tone;  tone.testToneActive = 1u; tone.testToneLevelDb = -6.0;
    pns::PNS_CmdBlock noise; noise.measureActive = 1u;
    pns::PNS_CmdBlock thd;   thd.dynMeasureMode = pns::StimThdSweep;
    for (const auto& other : { tone, noise, thd })
    {
        const auto o = proc->withSweepCommand (other);
        CHECK (o.dynMeasureMode == other.dynMeasureMode);
        CHECK (o.testToneLevelDb == doctest::Approx (other.testToneLevelDb));
    }
    proc->setSweepMeasuring (false);
    CHECK (proc->withSweepCommand (idle).dynMeasureMode == pns::StimOff);
    // The default level.
    CHECK (sweepPost (0)->withSweepCommand (idle).testToneLevelDb == doctest::Approx (sw::kDefaultLevelDb));
}
