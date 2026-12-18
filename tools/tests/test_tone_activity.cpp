// The Tone tab's sense of what is playing: the warm-up, the
// markers' cadence, and silence starting it all again.

#include "doctest.h"
#include "Engines/PnsToneActivity.h"

#include <cmath>

using T = pns::ToneActivity;

namespace
{
constexpr float playing() { return 0.1f; }
constexpr float silent()  { return 0.0f; }
} // namespace

TEST_CASE ("tone activity: loudest leaves DC out")
{
    const float mag[] { 9.0f, 0.5f, 0.25f, 0.75f };
    CHECK (T::loudest (mag, 4) == 0.75f);
    CHECK (T::loudest (mag, 1) == 0.0f);
}

TEST_CASE ("tone activity: the markers are picked right after the warm-up, then every kMarkerUpdateFrames")
{
    T t;
    for (int i = 0; i < T::kWarmupFrames - 1; ++i)
        CHECK_FALSE (t.step (playing()).markersDue);
    CHECK_FALSE (t.warmedUp());
    CHECK (t.step (playing()).markersDue);
    CHECK (t.warmedUp());
    for (int i = 0; i < T::kMarkerUpdateFrames - 1; ++i)
        CHECK_FALSE (t.step (playing()).markersDue);
    CHECK (t.step (playing()).markersDue);
}

TEST_CASE ("tone activity: silent frames don't warm up, and kSilenceFrames in a row start it again")
{
    T t;
    for (int i = 0; i < T::kWarmupFrames; ++i) t.step (playing());
    REQUIRE (t.warmedUp());
    for (int i = 0; i < T::kSilenceFrames - 1; ++i) CHECK_FALSE (t.step (silent()).silenceReset);
    CHECK (t.warmedUp());
    t.step (playing());   // a sound breaks the run
    for (int i = 0; i < T::kSilenceFrames - 1; ++i) t.step (silent());
    CHECK (t.warmedUp());
    const auto s = t.step (silent());
    CHECK (s.silenceReset);
    CHECK_FALSE (s.markersDue);
    CHECK_FALSE (t.warmedUp());
}

TEST_CASE ("tone activity: silence is Post under kSilentMag")
{
    T t;
    for (int i = 0; i < T::kWarmupFrames; ++i) t.step (T::kSilentMag);
    CHECK (t.warmedUp());
    T u;
    for (int i = 0; i < T::kWarmupFrames; ++i) u.step (std::nextafter (T::kSilentMag, 0.0f));
    CHECK_FALSE (u.warmedUp());
}

TEST_CASE ("tone activity: a short pause doesn't hold the markers' cadence back")
{
    T t;
    for (int i = 0; i < T::kWarmupFrames; ++i) t.step (playing());   // the first pick
    const int pause = T::kSilenceFrames / 2;
    for (int i = 0; i < pause; ++i) CHECK_FALSE (t.step (silent()).markersDue);
    for (int i = 0; i < T::kMarkerUpdateFrames - pause - 1; ++i) CHECK_FALSE (t.step (playing()).markersDue);
    CHECK (t.step (playing()).markersDue);   // kMarkerUpdateFrames after the last, the pause counted
}

TEST_CASE ("tone activity: reset starts the warm-up again")
{
    T t;
    for (int i = 0; i < T::kWarmupFrames; ++i) t.step (playing());
    REQUIRE (t.warmedUp());
    t.reset();
    CHECK_FALSE (t.warmedUp());
}

TEST_CASE ("tone activity: reset starts a silent run over too")
{
    T t;
    for (int i = 0; i < T::kSilenceFrames - 1; ++i) t.step (silent());
    t.reset();
    for (int i = 0; i < T::kSilenceFrames - 1; ++i) CHECK_FALSE (t.step (silent()).silenceReset);
    CHECK (t.step (silent()).silenceReset);
}
