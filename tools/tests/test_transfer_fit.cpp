// What the Compression tab reads off its transfer curves (PnsTransferFit.h,
// kevin-jenkins/biltroy-bench-backlog#108): the knee and ratio, limiting and
// no compression, over the range the ramp played.

#include "doctest.h"
#include "PnsTransferFit.h"

#include <cmath>
#include <functional>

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
