// What the Compression tab reads off its transfer curves (PnsTransferFit.h,
// kevin-jenkins/biltroy-bench-backlog#108): the knee and ratio, limiting, no
// compression, and hysteresis between the ramp's ways up and down, over the
// range the ramp played.

#include "doctest.h"
#include "PnsTransferFit.h"

#include <cmath>
#include <functional>
#include <random>

namespace
{
using E = pns::TransferEngine;

double binDb (int b) { return E::kMinDb + b * E::kBinW; }

// Fills `curve` from lo to hi dB (input) with out = f(in).
void fill (E::Curves& c, E::Curve curve, double lo, double hi, const std::function<double (double)>& f)
{
    for (int b = 0; b < E::kBins; ++b)
        if (binDb (b) >= lo - 1e-9 && binDb (b) <= hi + 1e-9)
        {
            c.outDb[curve][(size_t) b] = (float) f (binDb (b));
            c.valid[curve][(size_t) b] = true;
        }
}

// A hard-knee compressor.
std::function<double (double)> comp (double threshold, double ratio, double makeup = 0.0)
{
    return [=] (double x) { return makeup + (x <= threshold ? x : threshold + (x - threshold) / ratio); };
}
} // namespace

TEST_CASE ("Transfer fit: nothing, or under 3 bins, is not a measurement")
{
    E::Curves c {};
    CHECK_FALSE (pns::fitTransfer (c).measured);
    fill (c, E::AllWindows, -20.0, -19.5, [] (double x) { return x; });   // 2 bins
    CHECK_FALSE (pns::fitTransfer (c).measured);
    fill (c, E::AllWindows, -20.0, -19.0, [] (double x) { return x; });   // 3 bins
    CHECK (pns::fitTransfer (c).measured);
}

TEST_CASE ("Transfer fit: a 4:1 compressor at -20 dB reads its knee and ratio")
{
    E::Curves c {};
    fill (c, E::AllWindows, -60.0, 0.0, comp (-20.0, 4.0));
    const auto f = pns::fitTransfer (c);
    REQUIRE (f.measured);
    CHECK (f.fromDb == doctest::Approx (-60.0));
    CHECK (f.toDb   == doctest::Approx (0.0));
    REQUIRE (f.compresses);
    CHECK (f.kneeDb == doctest::Approx (-19.0));   // the bin before 1 dB of reduction
    CHECK_FALSE (f.limiting);
    CHECK (f.ratio == doctest::Approx (4.0).epsilon (0.1));
    CHECK_FALSE (f.hysteresis);
}

TEST_CASE ("Transfer fit: make-up gain doesn't read as compression")
{
    E::Curves c {};
    fill (c, E::AllWindows, -60.0, 0.0, [] (double x) { return x + 6.0; });
    const auto f = pns::fitTransfer (c);
    REQUIRE (f.measured);
    CHECK_FALSE (f.compresses);
}

TEST_CASE ("Transfer fit: output that stops rising is limiting")
{
    E::Curves c {};
    fill (c, E::AllWindows, -60.0, 0.0, [] (double x) { return std::min (x, -10.0); });
    const auto f = pns::fitTransfer (c);
    REQUIRE (f.compresses);
    CHECK (f.limiting);
}

TEST_CASE ("Transfer fit: only the ramp's range counts")
{
    // A knee at -20 dB: inside today's -60..0 ramp, above a -90..-30 one.
    E::Curves c {};
    fill (c, E::AllWindows, -100.0, 0.0, comp (-20.0, 4.0));
    auto f = pns::fitTransfer (c, -60.0, 0.0);
    CHECK (f.fromDb == doctest::Approx (-60.0));
    CHECK (f.compresses);
    f = pns::fitTransfer (c, -90.0, -30.0);
    REQUIRE (f.measured);
    CHECK (f.fromDb == doctest::Approx (-90.0));
    CHECK (f.toDb   == doctest::Approx (-30.0));
    CHECK_FALSE (f.compresses);
    f = pns::fitTransfer (c, -30.0, -90.0);   // either way round
    CHECK (f.fromDb == doctest::Approx (-90.0));
}

TEST_CASE ("Transfer fit: a gate that opens at -40 dB and closes at -50 dB shows hysteresis there")
{
    E::Curves c {};
    auto gate = [] (double threshold) { return [=] (double x) { return x < threshold ? x - 40.0 : x; }; };
    fill (c, E::AllWindows, -80.0, 0.0, gate (-45.0));
    fill (c, E::Rising,     -80.0, 0.0, gate (-40.0));
    fill (c, E::Falling,    -80.0, 0.0, gate (-50.0));
    const auto f = pns::fitTransfer (c, -80.0, 0.0);
    REQUIRE (f.hysteresis);
    CHECK (f.hystFromDb == doctest::Approx (-50.0));
    CHECK (f.hystToDb   == doctest::Approx (-40.5));
    CHECK (f.hystMaxDb  == doctest::Approx (40.0));
}

TEST_CASE ("Transfer fit: ways up and down within 1 dB, or apart in under 3 bins, are not hysteresis")
{
    E::Curves c {};
    fill (c, E::Rising,  -60.0, 0.0, [] (double x) { return x; });
    fill (c, E::Falling, -60.0, 0.0, [] (double x) { return x - 0.9; });
    CHECK_FALSE (pns::fitTransfer (c).hysteresis);

    fill (c, E::Falling, -60.0, 0.0, [] (double x) { return (x >= -30.0 && x <= -29.5) ? x - 6.0 : x; });   // 2 bins
    CHECK_FALSE (pns::fitTransfer (c).hysteresis);
    fill (c, E::Falling, -60.0, 0.0, [] (double x) { return (x >= -30.0 && x <= -29.0) ? x - 6.0 : x; });   // 3 bins
    CHECK (pns::fitTransfer (c).hysteresis);
}

TEST_CASE ("Transfer fit: hysteresis outside the ramp's range doesn't count")
{
    E::Curves c {};
    fill (c, E::Rising,  -100.0, 0.0, [] (double x) { return x; });
    fill (c, E::Falling, -100.0, 0.0, [] (double x) { return x < -70.0 ? x - 10.0 : x; });
    CHECK (pns::fitTransfer (c, -100.0, 0.0).hysteresis);
    CHECK_FALSE (pns::fitTransfer (c, -60.0, 0.0).hysteresis);
}

TEST_CASE ("Transfer fit: compressing already at the ramp's start reads as a knee there, with the ratio over the range")
{
    E::Curves c {};
    fill (c, E::AllWindows, -30.0, 0.0, comp (-40.0, 4.0));
    CHECK (pns::fitTransfer (c, -30.0, 0.0).fromStart);   // 1.x reads it the same way (#121)
    auto f = pns::fitRamp (c, -27.0, 3.0);
    CHECK (f.compresses);
    CHECK (f.fromStart);
    CHECK (f.kneeDb == doctest::Approx (-30.0));
    CHECK (f.ratio == doctest::Approx (4.0));

    // Uncompressed at the start (1:1): the knee rule as before.
    E::Curves d {};
    fill (d, E::AllWindows, -60.0, 0.0, [] (double x) { return x <= -30.0 ? x : -30.0 + (x + 30.0) / 4.0; });
    f = pns::fitRamp (d, -57.0, 3.0);
    CHECK_FALSE (f.fromStart);
    CHECK (f.kneeDb == doctest::Approx (-29.0));
}

TEST_CASE ("Transfer fit: a ramp's peak levels read the RMS bins its sine fills")
{
    E::Curves c {};
    fill (c, E::AllWindows, -23.0, -20.5, [] (double x) { return x; });   // -20..-17 dBFS peak
    CHECK_FALSE (pns::fitTransfer (c, -20.0, -17.0).measured);
    const auto f = pns::fitRamp (c, -20.0, -17.0);
    CHECK (f.measured);
    CHECK (f.fromDb == doctest::Approx (-23.0));
}

TEST_CASE ("Transfer fit: a floor at the start (a gate's silence, a noise floor) is not compression already")
{
    // A gate that outputs silence while closed: the engine reads -140 dB.
    E::Curves g {};
    fill (g, E::AllWindows, -60.0, 0.0, [] (double x) { return x < -40.0 ? -140.0 : x; });
    for (const auto& f : { pns::fitTransfer (g, -60.0, 0.0), pns::fitRamp (g, -57.0, 3.0) })
    {
        CHECK_FALSE (f.fromStart);
        CHECK_FALSE (f.compresses);
        CHECK (f.floor == pns::TransferFit::Floor::Gate);
    }

    // A 4:1 compressor at -20 over a noise floor at -90, from a ramp at -100:
    // the slope climbs out of the floor (0.13, then 0.22 dB/dB).
    auto noisy = [] (double x) { const double y = x <= -20.0 ? x : -20.0 + (x + 20.0) / 4.0;
                                 return 10.0 * std::log10 (std::pow (10.0, y / 10.0) + std::pow (10.0, -9.0)); };
    E::Curves n {};
    fill (n, E::AllWindows, -100.0, 0.0, noisy);
    CHECK_FALSE (pns::fitRamp (n, -97.0, 3.0).fromStart);
}

//==============================================================================
// The knee is read from where the plugin tracks its input, not from the
// quietest point: a gate's silence or a noise floor at the ramp's bottom is
// reported as what it is (kevin-jenkins/biltroy-bench-backlog#121).
namespace
{
// A 4:1 compressor at -20 dB over a noise floor at `floorDb` (power sum).
std::function<double (double)> overNoise (double floorDb, bool compress)
{
    return [=] (double x)
    {
        const double y = (compress && x > -20.0) ? -20.0 + (x + 20.0) / 4.0 : x;
        return 10.0 * std::log10 (std::pow (10.0, y / 10.0) + std::pow (10.0, floorDb / 10.0));
    };
}
} // namespace

TEST_CASE ("Transfer fit (#121): a compressor with a gate below -70 dB reports its real knee, and the gate")
{
    E::Curves c {};
    fill (c, E::AllWindows, -100.0, 0.0, [] (double x) { return x < -70.0 ? -140.0 : comp (-20.0, 4.0) (x); });
    const auto f = pns::fitTransfer (c, -100.0, 0.0);
    CHECK (f.compresses);
    CHECK_FALSE (f.fromStart);
    CHECK (f.kneeDb == doctest::Approx (-19.0));
    CHECK (f.ratio == doctest::Approx (4.0).epsilon (0.02));
    CHECK (f.floor == pns::TransferFit::Floor::Gate);
    CHECK (f.floorToDb == doctest::Approx (-70.0).epsilon (0.02));
}

TEST_CASE ("Transfer fit (#121): a noise floor at the ramp's bottom isn't compression")
{
    E::Curves c {};
    fill (c, E::AllWindows, -100.0, 0.0, overNoise (-90.0, false));
    const auto f = pns::fitTransfer (c, -100.0, 0.0);
    CHECK (f.measured);
    CHECK_FALSE (f.compresses);
    CHECK (f.floor == pns::TransferFit::Floor::Raised);
    CHECK (f.floorToDb > -90.0f);   // up to where the output tracks its input again
    CHECK (f.floorToDb < -75.0f);

    E::Curves n {};   // ... and over it, a compressor's knee as without it
    fill (n, E::AllWindows, -100.0, 0.0, overNoise (-90.0, true));
    const auto g = pns::fitTransfer (n, -100.0, 0.0);
    CHECK (g.compresses);
    CHECK (g.kneeDb > -21.0f);
    CHECK (g.kneeDb < -18.0f);
    CHECK (g.floor == pns::TransferFit::Floor::Raised);
}

TEST_CASE ("Transfer fit (#121): a clean compressor's knee is unchanged, with no floor")
{
    E::Curves c {};
    fill (c, E::AllWindows, -60.0, 0.0, comp (-20.0, 4.0));
    const auto f = pns::fitTransfer (c, -60.0, 0.0);
    CHECK (f.kneeDb == doctest::Approx (-19.0));
    CHECK (f.ratio == doctest::Approx (4.0).epsilon (0.02));
    CHECK (f.floor == pns::TransferFit::Floor::None);
}

//==============================================================================
// #121, after review: the fit is three straight segments (an optional floor,
// a stretch tracking the input, a compression segment), so it holds up under
// jitter, sparse bins and the curves below.
namespace
{
std::function<double (double)> softKnee (double t, double r, double w)
{
    return [=] (double x)
    {
        if (x < t - w / 2) return x;
        if (x > t + w / 2) return t + (x - t) / r;
        const double d = x - t + w / 2;
        return x + (1.0 / r - 1.0) * d * d / (2.0 * w);
    };
}
// Fills with f plus uniform jitter of +-j dB, dropping each bin with probability `drop`.
void fillJitter (E::Curves& c, double lo, double hi, const std::function<double (double)>& f,
                 double j, unsigned seed, double drop = 0.0)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<double> u (-j, j), p (0.0, 1.0);
    for (int b = 0; b < E::kBins; ++b)
        if (binDb (b) >= lo - 1e-9 && binDb (b) <= hi + 1e-9)
        {
            const double jitter = u (rng);
            if (p (rng) < drop) continue;
            c.outDb[E::AllWindows][(size_t) b] = (float) (f (binDb (b)) + jitter);
            c.valid[E::AllWindows][(size_t) b] = true;
        }
}
} // namespace

TEST_CASE ("Transfer fit (#121): with +-0.3 dB jitter, a noise floor is never a knee, and a real knee stays put")
{
    int falseKnee = 0, wrongKnee = 0;
    for (unsigned seed = 0; seed < 100; ++seed)
    {
        E::Curves lin {}, cmp {};
        fillJitter (lin, -100.0, -3.0, overNoise (-90.0, false), 0.3, seed);
        fillJitter (cmp, -100.0, -3.0, overNoise (-90.0, true), 0.3, seed + 1000);
        const auto a = pns::fitTransfer (lin, -100.0, -3.0), b = pns::fitTransfer (cmp, -100.0, -3.0);
        falseKnee += a.compresses ? 1 : 0;
        wrongKnee += (b.compresses && b.kneeDb > -22.0f && b.kneeDb < -17.0f && std::abs (b.ratio - 4.0f) < 0.6f) ? 0 : 1;
    }
    CHECK (falseKnee == 0);
    CHECK (wrongKnee == 0);
}

TEST_CASE ("Transfer fit (#121): compression that never tracks its input, or tracks briefly, still reads")
{
    auto knee = [] (const std::function<double (double)>& fn, double lo = -60.0, double hi = 0.0)
    {
        E::Curves c {};
        fill (c, E::AllWindows, lo, hi, fn);
        return pns::fitTransfer (c, lo, hi);
    };
    for (const double t : { -59.0, -58.0, -57.5 })   // a hard knee in the window's first 3 dB
    {
        CAPTURE (t);
        const auto f = knee (comp (t, 4.0));
        CHECK (f.compresses);
        CHECK (f.ratio == doctest::Approx (4.0).epsilon (0.05));
        CHECK (knee (comp (t, 4.0, 12.0)).compresses);   // with make-up gain
    }
    for (const double r : { 10.0, 20.0 })            // steep, below the start
    {
        CAPTURE (r);
        const auto f = knee (comp (-70.0, r));
        CHECK (f.compresses);
        CHECK (f.fromStart);
    }
    CHECK (knee (comp (-70.0, 1000.0)).limiting);    // a limiter below the start
    for (const double r : { 1.15, 1.2 })             // gentle, from the start
    {
        CAPTURE (r);
        const auto f = knee (comp (-70.0, r));
        CHECK (f.compresses);
        CHECK (f.ratio == doctest::Approx (r).epsilon (0.03));
    }
    for (const double r : { 2.0, 4.0 })               // a soft knee straddling the start
    {
        CAPTURE (r);
        const auto f = knee (softKnee (-50.0, r, 30.0));
        CHECK (f.compresses);
        CHECK (f.kneeDb < -50.0f);
        CHECK (f.floor == pns::TransferFit::Floor::None);
    }

    // A gate opening 2 dB under the threshold: both read.
    const auto g = knee ([] (double x) { return x < -40.0 ? -140.0 : comp (-38.0, 4.0) (x); });
    CHECK (g.compresses);
    CHECK (g.kneeDb > -40.5f);
    CHECK (g.kneeDb < -35.0f);
    CHECK (g.floor == pns::TransferFit::Floor::Gate);
}

TEST_CASE ("Transfer fit (#121): a gate with a range is a gate, and the knee above it is the compressor's")
{
    for (const double range : { 10.0, 20.0, 40.0 })
    {
        CAPTURE (range);
        E::Curves c {};
        fill (c, E::AllWindows, -100.0, -3.0, [=] (double x) { return x < -70.0 ? x - range : comp (-20.0, 4.0) (x); });
        const auto f = pns::fitTransfer (c, -100.0, -3.0);
        CHECK (f.floor == pns::TransferFit::Floor::Gate);
        CHECK (f.floorToDb == doctest::Approx (-70.0).epsilon (0.02));
        CHECK (f.compresses);
        CHECK (f.kneeDb == doctest::Approx (-19.0));
    }
}

TEST_CASE ("Transfer fit (#121): below the tracking line, an expander, upward compression and a gate over noise read as such")
{
    auto fit = [] (const std::function<double (double)>& fn)
    {
        E::Curves c {};
        fill (c, E::AllWindows, -100.0, -3.0, fn);
        return pns::fitTransfer (c, -100.0, -3.0);
    };
    // A 1:2 expander below -50, then 4:1 at -20.
    auto e = fit ([] (double x) { return x < -50.0 ? -50.0 + 2.0 * (x + 50.0) : comp (-20.0, 4.0) (x); });
    CHECK (e.floor == pns::TransferFit::Floor::Expander);
    CHECK (e.floorToDb == doctest::Approx (-50.0).epsilon (0.02));
    CHECK (e.kneeDb == doctest::Approx (-19.0));
    // 2:1 upward compression below -40.
    auto u = fit ([] (double x) { return x < -40.0 ? -40.0 + (x + 40.0) / 2.0 : comp (-20.0, 4.0) (x); });
    CHECK (u.floor == pns::TransferFit::Floor::Raised);
    CHECK (u.kneeDb == doctest::Approx (-19.0));
    // A gate silent below -70, over the plugin's own noise at -90.
    auto n = fit ([] (double x) { return x < -70.0 ? -90.0 : x; });
    CHECK (n.floor == pns::TransferFit::Floor::Gate);
    CHECK_FALSE (n.compresses);
}

TEST_CASE ("Transfer fit (#121): parallel compression reads where it acts, not a knee at the top")
{
    // 50/50 dry and 10:1 at -60: the curve leaves the line 3 dB lower by
    // -45 dB and tracks it there, which the curve alone can't tell from
    // upward compression below -45 dB. Either reading is about the bottom.
    E::Curves c {};
    fill (c, E::AllWindows, -60.0, 0.0, [] (double x)
          { const double w = comp (-60.0, 10.0) (x);
            return 10.0 * std::log10 (0.5 * std::pow (10.0, x / 10.0) + 0.5 * std::pow (10.0, w / 10.0)); });
    const auto f = pns::fitTransfer (c, -60.0, 0.0);
    CAPTURE (f.kneeDb);
    CAPTURE (f.floorToDb);
    const bool lowKnee = f.compresses && f.kneeDb < -45.0f;
    const bool raised  = ! f.compresses && f.floor == pns::TransferFit::Floor::Raised && f.floorToDb > -55.0f && f.floorToDb < -35.0f;
    CHECK ((lowKnee || raised));
}

TEST_CASE ("Transfer fit (#121): sparse, jittered bins don't invent a knee mid-curve")
{
    int wrong = 0;
    for (unsigned seed = 0; seed < 100; ++seed)
    {
        E::Curves c {};
        fillJitter (c, -60.0, 0.0, comp (-70.0, 1.5), 0.3, seed, 0.5);
        const auto f = pns::fitTransfer (c, -60.0, 0.0);
        wrong += (f.compresses && f.kneeDb < -55.0f) ? 0 : 1;
    }
    CHECK (wrong == 0);
}

TEST_CASE ("Transfer fit (#121): a wide or smooth knee reads where it reduces 1 dB, with no floor")
{
    auto logSum = [] (double t, double r)   // an RMS/opto-style knee
    { return [=] (double x) { return x - (1.0 - 1.0 / r) * 10.0 * std::log10 (1.0 + std::pow (10.0, (x - t) / 10.0)); }; };
    struct Case { std::function<double (double)> fn; double lo, hi; };
    const Case cases[] = {
        { softKnee (-20.0, 4.0, 20.0), -60.0, 0.0 },  { softKnee (-30.0, 4.0, 30.0), -60.0, 0.0 },
        { softKnee (-30.0, 2.0, 40.0), -100.0, -3.0 }, { softKnee (-20.0, 10.0, 40.0), -60.0, 0.0 },
        { softKnee (-40.0, 3.0, 60.0), -100.0, -3.0 }, { logSum (-30.0, 4.0), -60.0, 0.0 },
        { logSum (-40.0, 3.0), -100.0, -3.0 },
        { [] (double x) { return softKnee (-20.0, 4.0, 24.0) (x) + 6.0; }, -60.0, 0.0 },
    };
    for (const auto& k : cases)
    {
        double truth = k.hi;   // the curve's own 1 dB point, to 0.1 dB
        for (double x = k.lo; x <= k.hi; x += 0.1)
            if (x - (k.fn (x) - k.fn (k.lo) + k.lo) > 1.0) { truth = x; break; }
        CAPTURE (truth);
        E::Curves c {};
        fill (c, E::AllWindows, k.lo, k.hi, k.fn);
        const auto f = pns::fitTransfer (c, k.lo, k.hi);
        CAPTURE (f.kneeDb);
        CHECK (f.compresses);
        CHECK (std::abs (f.kneeDb - truth) <= 1.5 + 1e-3);   // a bin and a half; truth is to 0.1 dB
        CHECK (f.floor == pns::TransferFit::Floor::None);
    }
}

TEST_CASE ("Transfer fit (#121): a gate closed onto the plugin's own noise is a gate, wherever the noise crosses the line")
{
    for (const double gate : { -70.0, -75.0, -80.0, -85.0 })
        for (const double noise : { -90.0, -95.0 })
        {
            CAPTURE (gate);
            CAPTURE (noise);
            E::Curves c {};
            fill (c, E::AllWindows, -100.0, -3.0, [=] (double x)
                  { const double y = x < gate ? -140.0 : x;
                    return 10.0 * std::log10 (std::pow (10.0, y / 10.0) + std::pow (10.0, noise / 10.0)); });
            const auto f = pns::fitTransfer (c, -100.0, -3.0);
            CHECK (f.floor == pns::TransferFit::Floor::Gate);
            CHECK (f.floorToDb == doctest::Approx (gate).epsilon (0.03));
            CHECK_FALSE (f.compresses);
        }
    E::Curves r {};   // a range gate with nothing above it
    fill (r, E::AllWindows, -100.0, -3.0, [] (double x) { return x < -70.0 ? x - 20.0 : x; });
    CHECK (pns::fitTransfer (r, -100.0, -3.0).floor == pns::TransferFit::Floor::Gate);
}

TEST_CASE ("Transfer fit (#121): a brickwall or soft limiter reads as limiting, under jitter too")
{
    int notLimiting = 0;
    for (unsigned seed = 0; seed < 100; ++seed)
    {
        E::Curves c {};
        fillJitter (c, -60.0, 0.0, comp (-10.0, 1e9), 0.3, seed);
        notLimiting += pns::fitTransfer (c, -60.0, 0.0).limiting ? 0 : 1;
    }
    CHECK (notLimiting == 0);
    E::Curves s {};
    fill (s, E::AllWindows, -60.0, 0.0, softKnee (-10.0, 1e9, 6.0));
    CHECK (pns::fitTransfer (s, -60.0, 0.0).limiting);
}

TEST_CASE ("Transfer fit (#121): a noise floor just under the ramp's start leaves the compressor above it alone")
{
    for (const double nf : { -100.0, -102.0, -104.0, -105.0, -106.0, -108.0, -110.0 })
    {
        CAPTURE (nf);
        E::Curves c {};
        fill (c, E::AllWindows, -100.0, -3.0, overNoise (nf, true));
        const auto f = pns::fitTransfer (c, -100.0, -3.0);
        CHECK (f.kneeDb == doctest::Approx (-19.0));
        CHECK (f.ratio == doctest::Approx (4.0).epsilon (0.02));
        CHECK (f.floor != pns::TransferFit::Floor::Gate);
    }
}

TEST_CASE ("Transfer fit (#121): gentle expanders and upward compression are floors, under the right compressor")
{
    auto fit = [] (const std::function<double (double)>& fn)
    {
        E::Curves c {};
        fill (c, E::AllWindows, -100.0, -3.0, fn);
        return pns::fitTransfer (c, -100.0, -3.0);
    };
    for (const double e : { 1.1, 1.2, 1.25, 1.5 })
    {
        CAPTURE (e);
        auto ex = [e] (double x) { return x < -50.0 ? -50.0 + e * (x + 50.0) : x; };
        const auto f = fit ([=] (double x) { return comp (-20.0, 4.0) (ex (x)); });
        CHECK (f.floor == pns::TransferFit::Floor::Expander);
        CHECK (f.kneeDb == doctest::Approx (-19.0));
        CHECK (fit (ex).floor == pns::TransferFit::Floor::Expander);
    }
    for (const double r : { 1.1, 1.2, 1.33 })
    {
        CAPTURE (r);
        const auto f = fit ([=] (double x) { return comp (-20.0, 4.0) (x < -40.0 ? -40.0 + (x + 40.0) / r : x); });
        CHECK (f.floor == pns::TransferFit::Floor::Raised);
        CHECK (f.kneeDb == doctest::Approx (-19.0));
    }
}

TEST_CASE ("Transfer fit (#121): a small-range gate, or one right under the threshold, leaves the knee where it is")
{
    for (const double r : { 1.5, 2.0, 2.5 })
    {
        CAPTURE (r);
        E::Curves c {};
        fill (c, E::AllWindows, -100.0, -3.0, [=] (double x) { return x < -60.0 ? x - r : comp (-20.0, 4.0) (x); });
        const auto f = pns::fitTransfer (c, -100.0, -3.0);
        CHECK (f.kneeDb == doctest::Approx (-19.0));
        CHECK (f.floor == pns::TransferFit::Floor::Gate);
    }
    for (const double r : { 3.0, 10.0 })
    {
        CAPTURE (r);
        E::Curves c {};
        fill (c, E::AllWindows, -100.0, -3.0, [=] (double x) { return x < -30.0 ? x - r : comp (-30.0, 4.0) (x); });
        const auto f = pns::fitTransfer (c, -100.0, -3.0);
        CHECK (f.floor == pns::TransferFit::Floor::Gate);
        CHECK (f.floorToDb == doctest::Approx (-30.0));
        CHECK (f.ratio == doctest::Approx (4.0).epsilon (0.02));
    }
}

TEST_CASE ("Transfer fit (#121): a threshold near the ramp's top reads its ratio, not limiting")
{
    for (const double r : { 4.0, 6.0, 10.0 })
        for (const double t : { -5.0, -6.0, -9.0 })
        {
            CAPTURE (r);
            CAPTURE (t);
            E::Curves c {};
            fill (c, E::AllWindows, -100.0, -3.0, comp (t, r));
            const auto f = pns::fitTransfer (c, -100.0, -3.0);
            CHECK (f.compresses);
            CHECK_FALSE (f.limiting);
        }
}

TEST_CASE ("Transfer fit (#121): a gate's range or an expander over the plugin's noise, or the engine's -140 dB clamp, is named, and the compressor after it read")
{
    auto withNoise = [] (double y, double nf)   // nf 0: no noise, the engine's clamp
    { return nf == 0.0 ? std::max (-140.0, y) : 10.0 * std::log10 (std::pow (10.0, y / 10.0) + std::pow (10.0, nf / 10.0)); };
    for (const double nf : { 0.0, -110.0, -100.0, -90.0 })
    {
        CAPTURE (nf);
        for (const double t : { -60.0, -50.0, -40.0 })
            for (const double range : { 10.0, 20.0, 40.0, 60.0 })
                for (const bool compressor : { false, true })
                {
                    CAPTURE (t);
                    CAPTURE (range);
                    CAPTURE (compressor);
                    E::Curves c {};
                    fill (c, E::AllWindows, -100.0, -3.0, [=] (double x)
                          { const double open = compressor ? comp (-20.0, 4.0) (x) : x;
                            return withNoise (x < t ? x - range : open, nf); });
                    const auto f = pns::fitTransfer (c, -100.0, -3.0);
                    CHECK (f.floor == pns::TransferFit::Floor::Gate);
                    CHECK (std::abs (f.floorToDb - t) <= 2.0f);
                    CHECK (f.compresses == compressor);
                    if (compressor) CHECK (f.kneeDb == doctest::Approx (-19.0));
                }
        for (const double t : { -50.0, -40.0, -30.0 })
            for (const double r : { 1.5, 2.0, 4.0 })
                for (const bool compressor : { false, true })
                {
                    CAPTURE (t);
                    CAPTURE (r);
                    CAPTURE (compressor);
                    E::Curves c {};
                    fill (c, E::AllWindows, -100.0, -3.0, [=] (double x)
                          { const double open = compressor ? comp (-20.0, 4.0) (x) : x;
                            return withNoise (x < t ? t + (x - t) * r : open, nf); });
                    const auto f = pns::fitTransfer (c, -100.0, -3.0);
                    CHECK (f.floor == pns::TransferFit::Floor::Expander);
                    CHECK (std::abs (f.floorToDb - t) <= 2.0f);
                    CHECK (f.compresses == compressor);
                    if (compressor) CHECK (f.kneeDb == doctest::Approx (-19.0));
                }
    }
}

TEST_CASE ("Transfer fit (#121): wide and opto knees read where they reduce 1 dB under +-0.3 dB jitter too")
{
    auto logSum = [] (double t, double r)
    { return std::function<double (double)> ([=] (double x) { return x - (1.0 - 1.0 / r) * 10.0 * std::log10 (1.0 + std::pow (10.0, (x - t) / 10.0)); }); };
    struct Case { const char* name; std::function<double (double)> fn; int allowedOff; };
    const Case cases[] = {
        { "soft 4:1 at -20, 24 dB wide", softKnee (-20.0, 4.0, 24.0), 0 },
        { "soft 3:1 at -25, 18 dB wide", softKnee (-25.0, 3.0, 18.0), 0 },
        { "opto 2:1 at -20",             logSum (-20.0, 2.0), 0 },
        { "opto 4:1 at -30",             logSum (-30.0, 4.0), 6 },   // 1.x's window starts 30 dB under: main misses as many
    };
    for (const auto& k : cases)
        for (const double lo : { -60.0, -100.0 })
        {
            const double hi = lo < -60.5 ? -3.0 : 0.0;
            double truth = hi;
            for (double x = lo; x <= hi; x += 0.1)
                if (x - k.fn (x) > 1.0) { truth = x; break; }
            int off = 0;
            for (unsigned seed = 0; seed < 40; ++seed)
            {
                E::Curves c {};
                fillJitter (c, lo, hi, k.fn, 0.3, seed);
                const auto f = pns::fitTransfer (c, lo, hi);
                off += (f.compresses && std::abs (f.kneeDb - truth) <= 2.0 + 1e-3) ? 0 : 1;
            }
            CAPTURE (k.name);
            CAPTURE (lo);
            CHECK (off <= (lo < -60.5 ? 0 : k.allowedOff));
        }
}

TEST_CASE ("Transfer fit (#121): a soft-knee expander before a compressor keeps its own threshold")
{
    auto softExp = [] (double t, double r, double w)
    {
        return [=] (double x)
        {
            if (x >= t + w / 2) return x;
            if (x <= t - w / 2) return t + (x - t) * r;
            const double d = t + w / 2 - x;
            return x - (r - 1.0) * d * d / (2.0 * w);
        };
    };
    for (const double r : { 2.0, 3.0, 4.0 })
        for (const double w : { 6.0, 12.0 })
            for (const double nf : { 0.0, -100.0 })
            {
                CAPTURE (r);
                CAPTURE (w);
                CAPTURE (nf);
                E::Curves c {};
                fill (c, E::AllWindows, -100.0, -3.0, [=] (double x)
                      { const double y = comp (-20.0, 4.0) (softExp (-30.0, r, w) (x));
                        return nf == 0.0 ? std::max (-140.0, y) : 10.0 * std::log10 (std::pow (10.0, y / 10.0) + std::pow (10.0, nf / 10.0)); });
                const auto f = pns::fitTransfer (c, -100.0, -3.0);
                CHECK (f.floor == pns::TransferFit::Floor::Expander);
                CHECK (f.floorToDb >= -34.0f);
                CHECK (f.floorToDb <= -24.0f);   // within the knee's own width of -30
                CHECK (f.kneeDb == doctest::Approx (-19.0).epsilon (0.08));
            }
}

TEST_CASE ("Transfer fit (#121): a gate opening into a compressor already acting keeps both")
{
    for (const double gT : { -50.0, -40.0, -30.0 })
        for (const double below : { 3.0, 10.0 })
            for (const double range : { 0.0, 20.0, 60.0 })   // 0: a silent gate
                for (const double nf : { 0.0, -100.0 })      // 0: the engine's -140 dB clamp
                {
                    CAPTURE (gT);
                    CAPTURE (below);
                    CAPTURE (range);
                    CAPTURE (nf);
                    E::Curves c {};
                    fill (c, E::AllWindows, -100.0, -3.0, [=] (double x)
                          { const double y = x < gT ? (range > 0.0 ? x - range : -140.0) : comp (gT - below, 4.0) (x);
                            return nf == 0.0 ? std::max (-140.0, y) : 10.0 * std::log10 (std::pow (10.0, y / 10.0) + std::pow (10.0, nf / 10.0)); });
                    const auto f = pns::fitTransfer (c, -100.0, -3.0);
                    CHECK (f.floor == pns::TransferFit::Floor::Gate);
                    CHECK (std::abs (f.floorToDb - gT) <= 2.0);
                    CHECK (f.compresses);
                    CHECK (std::abs (f.kneeDb - gT) <= 2.5);
                }
}

TEST_CASE ("Transfer fit (#121): a range gate over noise into a compressor reads past the noise's skirt")
{
    auto overNoise = [] (double y, double nf) { return 10.0 * std::log10 (std::pow (10.0, y / 10.0) + std::pow (10.0, nf / 10.0)); };
    for (const bool series : { false, true })
        for (const double gT : { -50.0, -40.0, -30.0 })
            for (const double cT : { gT - 3.0, gT + 2.0, -20.0 })
                for (const double range : { 10.0, 15.0, 20.0, 30.0 })
                    for (const double nf : { -110.0, -100.0, -95.0, -90.0 })
                    {
                        CAPTURE (series);
                        CAPTURE (gT);
                        CAPTURE (cT);
                        CAPTURE (range);
                        CAPTURE (nf);
                        E::Curves c {};
                        fill (c, E::AllWindows, -100.0, -3.0, [=] (double x)
                              { return series ? overNoise (comp (cT, 4.0) (x < gT ? x - range : x), nf)
                                              : overNoise (x < gT ? x - range : comp (cT, 4.0) (x), nf); });
                        const auto f = pns::fitTransfer (c, -100.0, -3.0);
                        const double knee = cT < gT ? gT : cT + 1.0;
                        CHECK (f.floor == pns::TransferFit::Floor::Gate);
                        CHECK (std::abs (f.floorToDb - gT) <= 2.0);
                        CHECK (f.compresses);
                        CHECK (std::abs (f.kneeDb - knee) <= 2.5);
                    }
}

TEST_CASE ("Transfer fit (#121): wide and opto knees low in 1.x's window read under +-0.3 dB jitter, with no floor")
{
    auto logSum = [] (double t, double r)
    { return std::function<double (double)> ([=] (double x) { return x - (1.0 - 1.0 / r) * 10.0 * std::log10 (1.0 + std::pow (10.0, (x - t) / 10.0)); }); };
    struct Case { const char* name; std::function<double (double)> fn; };
    const Case cases[] = {
        { "opto 2:1 at -40", logSum (-40.0, 2.0) }, { "opto 4:1 at -40", logSum (-40.0, 4.0) }, { "opto 10:1 at -40", logSum (-40.0, 10.0) },
        { "soft 2:1 at -40, 24 dB wide", softKnee (-40.0, 2.0, 24.0) }, { "soft 4:1 at -40, 24 dB wide", softKnee (-40.0, 4.0, 24.0) },
        { "soft 10:1 at -40, 24 dB wide", softKnee (-40.0, 10.0, 24.0) },
    };
    for (const auto& k : cases)
    {
        double truth = 0.0;
        for (double x = -60.0; x <= 0.0; x += 0.1)
            if (x - k.fn (x) > 1.0) { truth = x; break; }
        int off = 0, floors = 0;
        for (unsigned seed = 0; seed < 40; ++seed)
        {
            E::Curves c {};
            fillJitter (c, -60.0, 0.0, k.fn, 0.3, seed);
            const auto f = pns::fitTransfer (c, -60.0, 0.0);
            off    += (f.compresses && std::abs (f.kneeDb - truth) <= 3.0 + 1e-3) ? 0 : 1;
            floors += f.floor != pns::TransferFit::Floor::None ? 1 : 0;
        }
        CAPTURE (k.name);
        CHECK (off == 0);      // within 3 dB in every seed: main is off by up to 3.5
        CHECK (floors == 0);   // no noise floor where there is no noise
    }
}
