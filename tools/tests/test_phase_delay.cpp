// The EQ Curve's phase and group delay (#144): the bulk delay comes out of
// the phase, the phase unwraps across +-180 degrees, and group delay is the
// slope of what is left.

#include "doctest.h"
#include "PnsPhaseDelay.h"

#include <cmath>
#include <vector>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr double kSr = 48000.0;
constexpr int    kN  = 1024;

// The raw phase of a pure delay of d samples, wrapped as an FFT reports it.
std::vector<float> delayPhase (double d, int bins)
{
    std::vector<float> ph ((size_t) bins);
    for (int k = 0; k < bins; ++k)
        ph[(size_t) k] = (float) std::remainder (-2.0 * kPi * k * d / kN, 2.0 * kPi);
    return ph;
}
} // namespace

TEST_CASE ("phaseAndGroupDelay: under three bins there is no slope, so nothing")
{
    CHECK_FALSE (pns::phase::phaseAndGroupDelay ({}, 0, kN, kSr).has_value());
    CHECK_FALSE (pns::phase::phaseAndGroupDelay ({ 0.1f, 0.2f }, 0, kN, kSr).has_value());
    CHECK (pns::phase::phaseAndGroupDelay ({ 0.1f, 0.2f, 0.3f }, 0, kN, kSr).has_value());
}

TEST_CASE ("phaseAndGroupDelay: a delay the latency names comes out whole")
{
    const auto pd = pns::phase::phaseAndGroupDelay (delayPhase (37.0, kN / 2 + 1), 37, kN, kSr);
    REQUIRE (pd.has_value());
    REQUIRE (pd->phaseDeg.size() == (size_t) (kN / 2 + 1));
    REQUIRE (pd->groupMs.size() == pd->phaseDeg.size());
    for (size_t k = 0; k < pd->phaseDeg.size(); ++k)
    {
        CHECK (std::abs (pd->phaseDeg[k]) < 1.0e-3f);
        CHECK (std::abs (pd->groupMs[k]) < 1.0e-4f);
    }
}

TEST_CASE ("phaseAndGroupDelay: the delay left over reads as group delay in every bin")
{
    // 48 samples of delay, 10 of them named: 38 samples, 0.7917 ms, left. The
    // phase wraps many times over the band; unwrapped, the slope is constant,
    // the end bins included (one-sided there).
    const int bins = kN / 2 + 1;
    const auto pd = pns::phase::phaseAndGroupDelay (delayPhase (48.0, bins), 10, kN, kSr);
    REQUIRE (pd.has_value());
    const double want = 1000.0 * 38.0 / kSr;
    for (size_t k = 0; k < (size_t) bins; ++k)
        CHECK (pd->groupMs[k] == doctest::Approx (want).epsilon (1.0e-4));
}

TEST_CASE ("phaseAndGroupDelay: the phase is wrapped to +-180 degrees and in degrees")
{
    const int bins = 64;
    const auto pd = pns::phase::phaseAndGroupDelay (delayPhase (3.0, bins), 0, kN, kSr);
    REQUIRE (pd.has_value());
    for (int k = 0; k < bins; ++k)
    {
        CHECK (pd->phaseDeg[(size_t) k] >= -180.0f);
        CHECK (pd->phaseDeg[(size_t) k] <= 180.0f);
        const double deg = std::remainder (-360.0 * k * 3.0 / kN, 360.0);
        if (std::abs (std::abs (deg) - 180.0) > 1.0e-3)   // +-180 may land either side
            CHECK (pd->phaseDeg[(size_t) k] == doctest::Approx (deg).epsilon (1.0e-4));
    }
}

TEST_CASE ("phaseAndGroupDelay: a negative leftover (more named than measured) reads negative")
{
    const auto pd = pns::phase::phaseAndGroupDelay (delayPhase (5.0, 100), 9, kN, kSr);
    REQUIRE (pd.has_value());
    CHECK (pd->groupMs[50] == doctest::Approx (-1000.0 * 4.0 / kSr).epsilon (1.0e-4));
}
