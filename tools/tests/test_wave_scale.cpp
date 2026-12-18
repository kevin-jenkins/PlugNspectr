// The Dynamics waveform's zoom (#144): it follows the start of playback,
// locks after kCalibSeconds of audio, holds through quiet passages, widens
// for audio past its edges, and calibrates again after a stop.

#include "doctest.h"
#include "PnsWaveScale.h"

using S = pns::WaveScale;

namespace
{
constexpr double kSr = 48000.0;
constexpr int    kTick = 800;   // samples a tick at 60 Hz
} // namespace

TEST_CASE ("wave scale: before any signal, the opening guess")
{
    S s;
    s.follow (0.0f, kTick, kSr);
    CHECK (s.scale() == S::kInitial);
    CHECK_FALSE (s.locked());
}

TEST_CASE ("wave scale: the first tick with signal jumps to the target, then eases as the peak grows")
{
    S s;
    s.follow (0.13f, kTick, kSr);
    CHECK (s.scale() == doctest::Approx (S::kFill / 0.13f));
    const float eased = 5.0f + (S::kFill / 0.18f - 5.0f) * S::kEase;
    s.follow (0.18f, kTick, kSr);   // louder, still inside the edges
    CHECK (s.scale() == doctest::Approx (eased));
    s.follow (0.1f, kTick, kSr);    // a quieter tick: the peak stays, the target too
    CHECK (s.scale() < eased);
}

TEST_CASE ("wave scale: locks on the target after kCalibSeconds of audio with signal, and holds")
{
    S s;
    const int ticks = (int) (kSr * S::kCalibSeconds) / kTick;
    for (int i = 0; i < ticks - 1; ++i) s.follow (0.325f, kTick, kSr);
    CHECK_FALSE (s.locked());
    s.follow (0.325f, kTick, kSr);
    CHECK (s.locked());
    CHECK (s.scale() == doctest::Approx (2.0f));
    s.follow (0.45f, kTick, kSr);   // locked: a louder passage inside the edges doesn't move it
    CHECK (s.scale() == doctest::Approx (2.0f));
}

TEST_CASE ("wave scale: audio past the edges widens it at once, locked or not, and it doesn't narrow back")
{
    S s;
    s.follow (0.65f / 8.0f, (int) (kSr * S::kCalibSeconds), kSr);
    REQUIRE (s.locked());
    REQUIRE (s.scale() == doctest::Approx (8.0f));
    s.follow (0.5f, kTick, kSr);    // 0.5 at 8x is past the edge
    CHECK (s.scale() == doctest::Approx (S::kFill / 0.5f));
    CHECK (s.locked());
    s.follow (0.05f, kTick, kSr);   // quieter again: held
    CHECK (s.scale() == doctest::Approx (S::kFill / 0.5f));

    S calibrating;
    calibrating.follow (0.13f, kTick, kSr);   // 5x
    calibrating.follow (0.5f, kTick, kSr);    // would ease; past the edge, so at once
    CHECK (calibrating.scale() == doctest::Approx (S::kFill / 0.5f));
    CHECK_FALSE (calibrating.locked());

    S full;
    full.follow (4.0f, kTick, kSr);           // over full scale: no wider than kMinScale
    CHECK (full.scale() == S::kMinScale);
}

TEST_CASE ("wave scale: silent ticks don't count towards the calibration")
{
    S s;
    for (int i = 0; i < 1000; ++i) s.follow (S::kSilence, kTick, kSr);
    CHECK_FALSE (s.locked());
    CHECK (s.scale() == S::kInitial);
}

TEST_CASE ("wave scale: limited to kMinScale..kMaxScale")
{
    S loud, quiet;
    loud.follow (1.0f, kTick, kSr);
    quiet.follow (0.002f, kTick, kSr);
    CHECK (loud.scale() == S::kMinScale);
    CHECK (quiet.scale() == S::kMaxScale);
}

TEST_CASE ("wave scale: kRearmTicks silent ticks in a row re-arm it; a sound in between resets the count")
{
    S s;
    s.follow (0.65f, (int) (kSr * S::kCalibSeconds), kSr);
    REQUIRE (s.locked());
    for (int i = 0; i < S::kRearmTicks - 1; ++i) s.follow (0.0f, kTick, kSr);
    s.follow (0.5f, kTick, kSr);
    for (int i = 0; i < S::kRearmTicks - 1; ++i) s.follow (0.0f, kTick, kSr);
    CHECK (s.locked());
    s.follow (0.0f, kTick, kSr);
    CHECK_FALSE (s.locked());
    // The next play calibrates from scratch: its first tick jumps.
    s.follow (0.13f, kTick, kSr);
    CHECK (s.scale() == doctest::Approx (5.0f));
}
