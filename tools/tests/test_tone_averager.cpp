// The Tone tab's curves: the display average at the Smoothing
// option's speed, the slow long-term averages, Pre's L+R only when asked
// for, and the seed and clear a reset and a channel change use.

#include "doctest.h"
#include "Engines/PnsToneAverager.h"

namespace
{
using A = pns::ToneAverager<8>;
A::Spectrum flat (float v) { A::Spectrum s; s.fill (v); return s; }
} // namespace

TEST_CASE ("tone averager: the display curve moves (1 - decay) of the way a frame")
{
    A a;
    a.decay = A::kFastDecay;
    a.add (flat (1.0f), flat (2.0f), flat (0.0f), false);
    CHECK (a.pre[3]  == doctest::Approx (1.0f - A::kFastDecay));
    CHECK (a.post[3] == doctest::Approx (2.0f * (1.0f - A::kFastDecay)));
    a.add (flat (1.0f), flat (2.0f), flat (0.0f), false);
    CHECK (a.pre[3] == doctest::Approx (1.0f - A::kFastDecay * A::kFastDecay));
}

TEST_CASE ("tone averager: the long-term average is about 300 frames, whatever the smoothing")
{
    for (float d : { A::kFastDecay, A::kSlowDecay })
    {
        A a;
        a.decay = d;
        for (int i = 0; i < 300; ++i) a.add (flat (1.0f), flat (1.0f), flat (1.0f), true);
        // 1 - (299/300)^300: about 1 - 1/e.
        CHECK (a.avgPre[0] == doctest::Approx (0.632f).epsilon (0.01));
        CHECK (a.avgPost[7] == a.avgPre[0]);
        CHECK (a.avgPreRef[4] == a.avgPre[0]);
    }
}

TEST_CASE ("tone averager: Pre's L+R average moves only while there is one")
{
    A a;
    a.add (flat (1.0f), flat (1.0f), flat (5.0f), false);
    CHECK (a.avgPreRef[0] == 0.0f);
    a.add (flat (1.0f), flat (1.0f), flat (5.0f), true);
    CHECK (a.avgPreRef[0] == doctest::Approx (5.0f * (1.0f - A::kAvgDecay)));
}

TEST_CASE ("tone averager: seed takes every curve from one frame; clearAverages zeroes the long-term ones")
{
    A a;
    a.seed (flat (1.0f), flat (2.0f), flat (3.0f));
    CHECK (a.pre[0] == 1.0f);
    CHECK (a.avgPre[0] == 1.0f);
    CHECK (a.post[0] == 2.0f);
    CHECK (a.avgPost[0] == 2.0f);
    CHECK (a.avgPreRef[0] == 3.0f);
    a.clearAverages();
    CHECK (a.avgPre[0] == 0.0f);
    CHECK (a.avgPost[0] == 0.0f);
    CHECK (a.avgPreRef[0] == 0.0f);
    CHECK (a.pre[0] == 1.0f);   // the display curves carry on
}
