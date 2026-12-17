// The Stereo tab's goniometer trail (#144): the rotation, the ring in time
// order, the decimation, and the auto-gain that follows a decaying peak.

#include "doctest.h"
#include "PnsGonioTrail.h"

#include <vector>

namespace
{
constexpr int kPoints = 8;
using Trail = pns::GonioTrail<kPoints>;
constexpr float kRot = 0.70710678f;
} // namespace

TEST_CASE ("goniometer trail: mono draws a vertical line, one side a diagonal")
{
    Trail t;
    const float l[] = { 0.5f, 0.3f }, r[] = { 0.5f, 0.0f };
    t.push (l, r, nullptr, nullptr, 2);
    CHECK (t.xPost[0] == 0.0f);
    CHECK (t.yPost[0] == doctest::Approx (1.0f * kRot));
    CHECK (t.xPost[1] == doctest::Approx (0.3f * kRot));
    CHECK (t.yPost[1] == doctest::Approx (0.3f * kRot));
    CHECK (t.fill == 2);
    CHECK (t.pos == 2);
}

TEST_CASE ("goniometer trail: with no Pre, the Pre points stay as they were")
{
    Trail t;
    const float one[] = { 1.0f }, zero[] = { 0.0f };
    t.push (one, zero, zero, one, 1);
    CHECK (t.xPre[0] == doctest::Approx (-kRot));
    t.pos = 0;
    t.push (zero, zero, nullptr, nullptr, 1);
    CHECK (t.xPre[0] == doctest::Approx (-kRot));
}

TEST_CASE ("goniometer trail: the ring wraps, and the oldest point is at pos once full")
{
    Trail t;
    std::vector<float> l (kPoints + 3), r (kPoints + 3, 0.0f);
    for (size_t i = 0; i < l.size(); ++i) l[i] = (float) i * 0.01f;
    t.push (l.data(), r.data(), nullptr, nullptr, kPoints - 1);
    CHECK (t.oldest() == 0);
    t.push (l.data() + kPoints - 1, r.data(), nullptr, nullptr, 4);
    CHECK (t.fill == kPoints);
    CHECK (t.pos == 3);
    CHECK (t.oldest() == 3);
    // The newest point is just before the oldest.
    CHECK (t.xPost[2] == doctest::Approx (0.01f * (kPoints + 2) * kRot));
}

TEST_CASE ("goniometer trail: a long chunk is decimated to kMaxPointsPerChunk or so")
{
    pns::GonioTrail<4096> t;
    std::vector<float> l (5000, 0.1f), r (5000, 0.0f);
    t.push (l.data(), r.data(), nullptr, nullptr, (int) l.size());
    // step = 5000 / 512 = 9: points at 0, 9, ... 4995.
    CHECK (t.fill == 556);
}

TEST_CASE ("goniometer trail: the gain eases towards filling the square and holds through silence")
{
    Trail t;
    CHECK (t.scale == 2.0f);
    const float l[] = { 0.45f }, r[] = { 0.0f };
    t.push (l, r, nullptr, nullptr, 1);
    // Target 0.9 / 0.45 = 2: no move. Louder, the target is 1.
    CHECK (t.scale == doctest::Approx (2.0f));
    const float loud[] = { 0.9f };
    t.push (loud, r, nullptr, nullptr, 1);
    CHECK (t.peak == 0.9f);
    CHECK (t.scale == doctest::Approx (2.0f + (1.0f - 2.0f) * Trail::kScaleFollow));
    // Silence leaves the gain and the envelope alone.
    const float quiet[] = { 0.0f };
    const float s = t.scale;
    t.push (quiet, r, nullptr, nullptr, 1);
    CHECK (t.scale == s);
    CHECK (t.peak == 0.9f);
}

TEST_CASE ("goniometer trail: the envelope decays slowly after a transient")
{
    Trail t;
    const float big[] = { 0.9f }, small[] = { 0.1f }, z[] = { 0.0f };
    t.push (big, z, nullptr, nullptr, 1);
    t.push (small, z, nullptr, nullptr, 1);
    CHECK (t.peak == doctest::Approx (0.9f * Trail::kPeakDecay));
}

TEST_CASE ("goniometer trail: the gain is limited to kMinScale..kMaxScale")
{
    Trail t;
    const float tiny[] = { 0.001f }, huge[] = { 100.0f }, z[] = { 0.0f };
    for (int i = 0; i < 200; ++i) t.push (tiny, z, nullptr, nullptr, 1);
    CHECK (t.scale == doctest::Approx (Trail::kMaxScale));
    for (int i = 0; i < 200; ++i) t.push (huge, z, nullptr, nullptr, 1);
    CHECK (t.scale == doctest::Approx (Trail::kMinScale));
}

TEST_CASE ("goniometer trail: clear forgets the points, not the gain")
{
    Trail t;
    const float l[] = { 0.9f }, r[] = { 0.0f };
    t.push (l, r, l, r, 1);
    const float s = t.scale;
    t.clear();
    CHECK (t.fill == 0);
    CHECK (t.pos == 0);
    CHECK (t.xPost[0] == 0.0f);
    CHECK (t.xPre[0] == 0.0f);
    CHECK (t.scale == s);
}

TEST_CASE ("goniometer trail: an empty chunk changes nothing")
{
    Trail t;
    t.push (nullptr, nullptr, nullptr, nullptr, 0);
    CHECK (t.fill == 0);
    CHECK (t.scale == 2.0f);
}
