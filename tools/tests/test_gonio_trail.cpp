// The Stereo tab's goniometer trail (#144): the rotation, the ring in time
// order, the decimation, and the auto-gain that follows a decaying peak.

#include "doctest.h"
#include "PnsGonioTrail.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace
{
constexpr int kPoints = 8;
using Trail = pns::GonioTrail<kPoints>;
constexpr float kRot = 0.70710678f;

// Post only, Pre silent.
template <int P>
void pushPost (pns::GonioTrail<P>& t, const float* l, const float* r, int n)
{
    const std::vector<float> z ((size_t) std::max (n, 1), 0.0f);
    t.push (l, r, z.data(), z.data(), n);
}
} // namespace

TEST_CASE ("goniometer trail: mono draws a vertical line, one side a diagonal")
{
    Trail t;
    const float l[] = { 0.5f, 0.3f }, r[] = { 0.5f, 0.0f };
    pushPost (t, l, r, 2);
    CHECK (t.xPost()[0] == 0.0f);
    CHECK (t.yPost()[0] == doctest::Approx (1.0f * kRot));
    CHECK (t.xPost()[1] == doctest::Approx (0.3f * kRot));
    CHECK (t.yPost()[1] == doctest::Approx (0.3f * kRot));
    CHECK (t.fill() == 2);
    CHECK (t.pos() == 2);
}

TEST_CASE ("goniometer trail: Pre is rotated the same way, into its own ring")
{
    Trail t;
    const float one[] = { 1.0f }, zero[] = { 0.0f };
    t.push (zero, zero, one, zero, 1);
    CHECK (t.xPre()[0] == doctest::Approx (kRot));
    CHECK (t.yPre()[0] == doctest::Approx (kRot));
    CHECK (t.xPost()[0] == 0.0f);
    CHECK (t.yPost()[0] == 0.0f);
}

TEST_CASE ("goniometer trail: the ring wraps, and the oldest point is at pos once full")
{
    Trail t;
    std::vector<float> l (kPoints + 3), r (kPoints + 3, 0.0f);
    for (size_t i = 0; i < l.size(); ++i) l[i] = (float) i * 0.01f;
    pushPost (t, l.data(), r.data(), kPoints - 1);
    CHECK (t.oldest() == 0);
    pushPost (t, l.data() + kPoints - 1, r.data(), 4);
    CHECK (t.fill() == kPoints);
    CHECK (t.pos() == 3);
    CHECK (t.oldest() == 3);
    // The newest point is just before the oldest.
    CHECK (t.xPost()[2] == doctest::Approx (0.01f * (kPoints + 2) * kRot));
}

TEST_CASE ("goniometer trail: a long chunk is decimated to kMaxPointsPerChunk or so")
{
    pns::GonioTrail<4096> t;
    std::vector<float> l (5000, 0.1f), r (5000, 0.0f);
    pushPost (t, l.data(), r.data(), (int) l.size());
    // step = 5000 / 512 = 9: points at 0, 9, ... 4995.
    CHECK (t.fill() == 556);
}

TEST_CASE ("goniometer trail: the gain follows the points drawn, not the samples skipped")
{
    // A loud sample between two kept points moves neither the envelope nor
    // the gain: only what is drawn has to fit the square.
    pns::GonioTrail<4096> t;
    std::vector<float> l (5000, 0.45f), r (5000, 0.0f);
    l[4] = 0.95f;    // step 9: sample 4 is not drawn
    pushPost (t, l.data(), r.data(), (int) l.size());
    CHECK (t.peak() == 0.45f);
    CHECK (t.scale() == doctest::Approx (2.0f));
}

TEST_CASE ("goniometer trail: the gain follows Post alone, however loud Pre is")
{
    Trail t;
    const float post[] = { 0.45f }, pre[] = { 0.95f }, z[] = { 0.0f };
    t.push (post, z, pre, pre, 1);
    CHECK (t.peak() == 0.45f);
    CHECK (t.scale() == doctest::Approx (2.0f));
}

TEST_CASE ("goniometer trail: the gain eases towards filling the square and holds through silence")
{
    Trail t;
    CHECK (t.scale() == Trail::kInitialScale);
    const float l[] = { 0.45f }, r[] = { 0.0f };
    pushPost (t, l, r, 1);
    // Target 0.9 / 0.45 = 2: no move. Louder, the target is 1.
    CHECK (t.scale() == doctest::Approx (2.0f));
    const float loud[] = { 0.9f };
    pushPost (t, loud, r, 1);
    CHECK (t.peak() == 0.9f);
    CHECK (t.scale() == doctest::Approx (2.0f + (1.0f - 2.0f) * Trail::kScaleFollow));
    // Silence, and a chunk at kSilence exactly, leave the gain and the envelope alone.
    const float s = t.scale();
    for (float q : { 0.0f, Trail::kSilence })
    {
        const float quiet[] = { q };
        pushPost (t, quiet, r, 1);
        CHECK (t.scale() == s);
        CHECK (t.peak() == 0.9f);
    }
}

TEST_CASE ("goniometer trail: a sample that isn't a number is held as silence, so the gain never freezes (#159)")
{
    const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
    for (float bad : { inf, -inf, nan })
    {
        CAPTURE (bad);
        Trail t, clean;
        const float quiet[] = { 0.45f }, loud[] = { 0.9f }, z[] = { 0.0f };
        pushPost (t, quiet, z, 1);
        pushPost (clean, quiet, z, 1);
        const float badL[] = { bad, 0.2f }, badR[] = { 0.1f, bad }, silenceL[] = { 0.0f, 0.2f }, silenceR[] = { 0.1f, 0.0f };
        t.push (badL, badR, badL, badR, 2);   // Pre too
        clean.push (silenceL, silenceR, silenceL, silenceR, 2);
        CHECK (std::isfinite (t.peak()));
        CHECK (t.peak() == clean.peak());
        CHECK (t.scale() == clean.scale());
        for (int i = 0; i < kPoints; ++i)
        {
            CHECK (t.xPost()[(size_t) i] == clean.xPost()[(size_t) i]);
            CHECK (t.yPost()[(size_t) i] == clean.yPost()[(size_t) i]);
            CHECK (t.xPre()[(size_t) i] == clean.xPre()[(size_t) i]);
            CHECK (t.yPre()[(size_t) i] == clean.yPre()[(size_t) i]);
        }
        // The gain still follows the music after it.
        for (int i = 0; i < 20; ++i) { pushPost (t, loud, z, 1); pushPost (clean, loud, z, 1); }
        CHECK (t.scale() == doctest::Approx (clean.scale()));
        CHECK (t.scale() < 1.5f);
    }
}

TEST_CASE ("goniometer trail: a runaway finite sample recovers like any transient (#159)")
{
    Trail t;
    const float runaway[] = { std::numeric_limits<float>::max() }, quiet[] = { 0.45f }, z[] = { 0.0f };
    pushPost (t, runaway, z, 1);
    CHECK (t.peak() == Trail::kMaxPeak);
    // Back to filling the square once the envelope decays below the music:
    // kMaxPeak to 0.45 at kPeakDecay a chunk is under 300 chunks (a few seconds).
    for (int i = 0; i < 400; ++i) pushPost (t, quiet, z, 1);
    CHECK (t.scale() == doctest::Approx (Trail::kFillTarget / 0.45f).epsilon (0.01));
}

TEST_CASE ("goniometer trail: the envelope decays slowly after a transient")
{
    Trail t;
    const float big[] = { 0.9f }, small[] = { 0.1f }, z[] = { 0.0f };
    pushPost (t, big, z, 1);
    pushPost (t, small, z, 1);
    CHECK (t.peak() == doctest::Approx (0.9f * Trail::kPeakDecay));
}

TEST_CASE ("goniometer trail: the gain is limited to kMinScale..kMaxScale")
{
    Trail t;
    const float tiny[] = { 0.001f }, huge[] = { 100.0f }, z[] = { 0.0f };
    for (int i = 0; i < 200; ++i) pushPost (t, tiny, z, 1);
    CHECK (t.scale() == doctest::Approx (Trail::kMaxScale));
    for (int i = 0; i < 200; ++i) pushPost (t, huge, z, 1);
    CHECK (t.scale() == doctest::Approx (Trail::kMinScale));
}

TEST_CASE ("goniometer trail: clear forgets the points, not the gain")
{
    Trail t;
    const float l[] = { 0.9f }, r[] = { 0.0f };
    t.push (l, r, l, r, 1);
    const float s = t.scale();
    t.clear();
    CHECK (t.fill() == 0);
    CHECK (t.pos() == 0);
    CHECK (t.xPost()[0] == 0.0f);
    CHECK (t.xPre()[0] == 0.0f);
    CHECK (t.scale() == s);
}

TEST_CASE ("goniometer trail: an empty chunk changes nothing")
{
    Trail t;
    t.push (nullptr, nullptr, nullptr, nullptr, 0);
    CHECK (t.fill() == 0);
    CHECK (t.scale() == Trail::kInitialScale);
}

TEST_CASE ("goniometer trail: the test picture fills the ring, oldest first, at its own gain")
{
    Trail t;
    t.fillForTest ([] (int i, float& xPost, float& yPost, float& xPre, float& yPre)
                   { xPost = (float) i; yPost = 1.0f; xPre = -(float) i; yPre = 2.0f; }, 1.0f);
    CHECK (t.fill() == kPoints);
    CHECK (t.oldest() == 0);
    CHECK (t.scale() == 1.0f);
    CHECK (t.xPost()[kPoints - 1] == (float) (kPoints - 1));
    CHECK (t.xPre()[3] == -3.0f);
    CHECK (t.peak() == 0.0f);
}
