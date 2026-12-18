// The Waveform tab's history ring (#144, #103): the count, the wrap, the
// loudest sample read a delay earlier, and a stall's silence, capped at the
// ring's length, marking where the last gap ended.

#include "doctest.h"
#include "PnsMomentRing.h"

#include <vector>

namespace
{
using R = pns::MomentRing;

R::Frame frame (float pre, float post) { return { pre, post, pre, pre, post, post }; }
} // namespace

TEST_CASE ("moment ring: counts every sample, keeps the last length of them, and wraps")
{
    R r;
    r.reset (8);
    for (int i = 0; i < 11; ++i) r.push (frame ((float) i, (float) (100 + i)));
    CHECK (r.written() == 11);
    CHECK (r.available() == 8);
    CHECK (r.oldest() == 3);
    for (uint64_t i = r.oldest(); i < r.written(); ++i)
    {
        CHECK (r.at (R::kPre,  i) == (float) i);
        CHECK (r.at (R::kPost, i) == (float) (100 + i));
        CHECK (r.at (R::kPostR, i) == (float) (100 + i));
    }
}

TEST_CASE ("moment ring: the loudest over a span, read a delay earlier, the first of equals")
{
    R r;
    r.reset (16);
    const std::vector<float> pre { 0.1f, -0.7f, 0.2f, 0.7f, 0.0f, 0.3f, 0.0f, 0.0f, 0.0f, 0.0f };
    for (size_t i = 0; i < pre.size(); ++i) r.push (frame (pre[i], 0.0f));
    const auto p = r.loudest (R::kPre, 3, 6, 2);   // samples 1..4
    CHECK (p.at == 3);                             // the -0.7 at sample 1, two earlier
    CHECK (p.level == 0.7f);
    CHECK (r.loudest (R::kPost, 3, 6, 0).level == 0.0f);
}

TEST_CASE ("moment ring: a stall goes in as silence, a ring's length at most, and marks where it ended")
{
    R r;
    r.reset (8);
    r.push (frame (0.5f, 0.5f));
    CHECK (r.gapEnd() == 0);
    r.pushGap (3);
    CHECK (r.written() == 4);
    CHECK (r.gapEnd() == 4);
    CHECK (r.at (R::kPre, 3) == 0.0f);
    r.pushGap (1000000);   // a host paused for long: no more than the ring holds
    CHECK (r.written() == 12);
    CHECK (r.gapEnd() == 12);
    r.pushGap (0);
    CHECK (r.written() == 12);
}

TEST_CASE ("moment ring: a reset empties it and starts the count and the gap again")
{
    R r;
    r.reset (4);
    r.push (frame (1.0f, 1.0f));
    r.pushGap (2);
    r.reset (6);
    CHECK (r.length() == 6);
    CHECK (r.available() == 0);
    CHECK (r.written() == 0);
    CHECK (r.gapEnd() == 0);
}
