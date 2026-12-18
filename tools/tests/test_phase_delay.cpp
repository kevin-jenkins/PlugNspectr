// The EQ Curve's phase and group delay: the bulk delay comes out of
// the phase, the phase unwraps across +-180 degrees, and group delay is the
// slope of what is left, central inside and one-sided at the ends.

#include "doctest.h"
#include "helpers.h"
#include "Dsp/PhaseDelay.h"

#include <cmath>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr int    kN  = 1024;
constexpr double kDf = scopetest::kSR / kN;

// A phase per bin, wrapped as an FFT reports it.
template <typename F>
std::vector<float> phaseOf (int bins, F&& phi)
{
    std::vector<float> ph ((size_t) bins);
    for (int k = 0; k < bins; ++k) ph[(size_t) k] = (float) std::remainder (phi (k), 2.0 * kPi);
    return ph;
}

// The raw phase of a pure delay of d samples.
std::vector<float> delayPhase (double d, int bins)
{
    return phaseOf (bins, [d] (int k) { return -2.0 * kPi * k * d / kN; });
}

struct Out { std::vector<float> phaseDeg, groupMs; bool ok; };
Out run (const std::vector<float>& ph, int latency)
{
    Out o;
    o.ok = scope::phase::phaseAndGroupDelay (ph, latency, kN, scopetest::kSR, o.phaseDeg, o.groupMs);
    return o;
}
} // namespace

TEST_CASE ("phaseAndGroupDelay: under three bins there is no slope, and the last curve is kept")
{
    std::vector<float> deg { 1.0f, 2.0f, 3.0f, 4.0f }, ms { 5.0f, 6.0f, 7.0f, 8.0f };
    for (const std::vector<float>& ph : { std::vector<float> {}, std::vector<float> { 0.1f, 0.2f } })
    {
        CHECK_FALSE (scope::phase::phaseAndGroupDelay (ph, 0, kN, scopetest::kSR, deg, ms));
        CHECK (deg == std::vector<float> { 1.0f, 2.0f, 3.0f, 4.0f });
        CHECK (ms == std::vector<float> { 5.0f, 6.0f, 7.0f, 8.0f });
    }
    CHECK (scope::phase::phaseAndGroupDelay ({ 0.1f, 0.2f, 0.3f }, 0, kN, scopetest::kSR, deg, ms));
    CHECK (deg.size() == 3);
    CHECK (ms.size() == 3);
}

TEST_CASE ("phaseAndGroupDelay: a delay the latency names comes out whole")
{
    const auto o = run (delayPhase (37.0, kN / 2 + 1), 37);
    REQUIRE (o.ok);
    REQUIRE (o.phaseDeg.size() == (size_t) (kN / 2 + 1));
    REQUIRE (o.groupMs.size() == o.phaseDeg.size());
    for (size_t k = 0; k < o.phaseDeg.size(); ++k)
    {
        CHECK (std::abs (o.phaseDeg[k]) < 1.0e-3f);
        CHECK (std::abs (o.groupMs[k]) < 1.0e-4f);
    }
}

TEST_CASE ("phaseAndGroupDelay: the delay left over reads as group delay in every bin, across many wraps")
{
    // 48 samples of delay, 10 of them named: 38 samples, 0.7917 ms, left.
    const int bins = kN / 2 + 1;
    const auto o = run (delayPhase (48.0, bins), 10);
    REQUIRE (o.ok);
    for (size_t k = 0; k < (size_t) bins; ++k)
        CHECK (o.groupMs[k] == doctest::Approx (1000.0 * 38.0 / scopetest::kSR).epsilon (1.0e-4));
}

TEST_CASE ("phaseAndGroupDelay: group delay is a central difference inside, one-sided at the ends")
{
    // A quadratic phase, -a*k^2: its group delay rises with k. The central
    // difference reads a*2k / (2*pi*df) exactly; a one-sided one would read
    // a*(2k+1) / (2*pi*df), half a bin off.
    constexpr double a = 0.002;
    const int bins = 200;
    const auto o = run (phaseOf (bins, [a] (int k) { return -a * k * k; }), 0);
    REQUIRE (o.ok);
    const double perBin = 1000.0 * a / (2.0 * kPi * kDf);   // ms per unit of the difference
    for (int k : { 1, 50, 150, bins - 2 })
        CHECK (o.groupMs[(size_t) k] == doctest::Approx (perBin * 2.0 * k).epsilon (1.0e-4));
    CHECK (o.groupMs[0] == doctest::Approx (perBin * 1.0).epsilon (1.0e-4));                       // bins 0..1
    CHECK (o.groupMs[(size_t) bins - 1] == doctest::Approx (perBin * (2.0 * bins - 3.0)).epsilon (1.0e-4));   // bins n-2..n-1
}

TEST_CASE ("phaseAndGroupDelay: the phase is wrapped to +-180 degrees and in degrees")
{
    const int bins = 64;
    const auto o = run (delayPhase (3.0, bins), 0);
    REQUIRE (o.ok);
    for (int k = 0; k < bins; ++k)
    {
        CHECK (o.phaseDeg[(size_t) k] >= -180.0f);
        CHECK (o.phaseDeg[(size_t) k] <= 180.0f);
        const double deg = std::remainder (-360.0 * k * 3.0 / kN, 360.0);
        if (std::abs (std::abs (deg) - 180.0) > 1.0e-3)   // +-180 may land either side
            CHECK (o.phaseDeg[(size_t) k] == doctest::Approx (deg).epsilon (1.0e-4));
    }
}

TEST_CASE ("phaseAndGroupDelay: a negative leftover (more named than measured) reads negative")
{
    const auto o = run (delayPhase (5.0, 100), 9);
    REQUIRE (o.ok);
    CHECK (o.groupMs[50] == doctest::Approx (-1000.0 * 4.0 / scopetest::kSR).epsilon (1.0e-4));
}

TEST_CASE ("group delay: under two bins there is no slope to read")
{
    std::vector<float> out { 9.0f, 9.0f };
    scope::phase::groupDelayMs ({ 1.0 }, kDf, out);
    CHECK (out == std::vector<float> { 0.0f });
    scope::phase::groupDelayMs ({}, kDf, out);
    CHECK (out.empty());
}

TEST_CASE ("phase unwrap: a jump over pi is taken back, either way")
{
    using scope::phase::unwrap;
    const auto up = unwrap ({ 3.0, -3.0, -2.9 });     // +0.28 across the wrap
    CHECK (up[1] == doctest::Approx (-3.0 + 2.0 * kPi));
    CHECK (up[2] == doctest::Approx (-2.9 + 2.0 * kPi));
    const auto down = unwrap ({ -3.0, 3.0 });
    CHECK (down[1] == doctest::Approx (3.0 - 2.0 * kPi));
    CHECK (unwrap ({}).empty());
}
