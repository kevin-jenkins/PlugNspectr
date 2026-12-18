// The Dynamics tab's audio history (#144): absolute positions through a
// stall, the column envelope with Pre read the delay back, and the aligned
// copy the cut is measured on.

#include "doctest.h"
#include "PnsWaveHistory.h"

#include <limits>
#include <memory>
#include <vector>

namespace
{
using H = pns::WaveHistory;
constexpr int kCols = pns::WaveEnvelope::kCols;

std::unique_ptr<H> history() { return std::make_unique<H>(); }   // 4.6 MB: not on the stack

std::vector<float> ramp (int n, float from)
{
    std::vector<float> v ((size_t) n);
    for (int i = 0; i < n; ++i) v[(size_t) i] = from + (float) i;
    return v;
}
} // namespace

TEST_CASE ("wave history: a stall's lost audio is blanked where it was, and counted")
{
    auto h = history();
    const auto a = ramp (10, 1.0f);
    h->push (a.data(), a.data(), 10, 10);
    const auto b = ramp (5, 100.0f);
    h->push (b.data(), b.data(), 5, 25);   // 20 lost before these 5
    CHECK (h->total() == 35);
    CHECK (h->stored() == 35);
    std::vector<float> pre, post;
    REQUIRE (h->alignedCopy (35, 0, pre, post));
    CHECK (post[9] == 10.0f);
    for (int i = 10; i < 30; ++i) CHECK (post[(size_t) i] == 0.0f);
    CHECK (post[30] == 100.0f);
}

TEST_CASE ("wave history: NaN, Inf and runaway levels go in as silence")
{
    auto h = history();
    const float x[] { 0.5f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 1.0e6f };
    h->push (x, x, 4, 4);
    std::vector<float> pre, post;
    REQUIRE (h->alignedCopy (4, 0, pre, post));
    CHECK (post == std::vector<float> { 0.5f, 0.0f, 0.0f, 0.0f });
    CHECK (pre == post);
}

TEST_CASE ("wave history: a missing channel is silence")
{
    auto h = history();
    const float x[] { 0.5f, 0.25f };
    h->push (nullptr, x, 2, 2);
    std::vector<float> pre, post;
    REQUIRE (h->alignedCopy (2, 0, pre, post));
    CHECK (pre == std::vector<float> { 0.0f, 0.0f });
}

TEST_CASE ("wave history: the aligned copy reads Pre the delay back, and needs it all in the ring")
{
    auto h = history();
    const auto a = ramp (100, 0.0f);
    h->push (a.data(), a.data(), 100, 100);
    std::vector<float> pre, post;
    CHECK_FALSE (h->alignedCopy (90, 11, pre, post));   // 101 > 100 stored
    CHECK_FALSE (h->alignedCopy (0, 0, pre, post));
    REQUIRE (h->alignedCopy (90, 10, pre, post));
    CHECK (post.front() == 10.0f);
    CHECK (pre.front() == 0.0f);
    CHECK (post.back() == 99.0f);
    CHECK (pre.back() == 89.0f);
}

TEST_CASE ("wave history: more than a ring-full in one push keeps the newest")
{
    auto h = history();
    std::vector<float> a ((size_t) H::kLen + 10, 0.0f);
    a.back() = 0.75f;
    h->push (a.data(), a.data(), (int) a.size(), a.size());
    CHECK (h->stored() == H::kLen);
    std::vector<float> pre, post;
    REQUIRE (h->alignedCopy (1, 0, pre, post));
    CHECK (post[0] == 0.75f);
}

TEST_CASE ("wave history: each column is its bin's min and max, the newest on the right")
{
    auto h = history();
    // 10 samples per column: 1200 on show.
    std::vector<float> a (1205, 0.1f);
    a[1199] = 0.9f;   // the last full bin (column 119 is bin 120, partial)
    a[1100] = -0.6f;  // bin 110: column 109
    h->push (a.data(), a.data(), 1205, 1205);
    pns::WaveEnvelope env;
    const float peak = h->envelope (kCols * 10, 0, env);
    CHECK (peak == 0.9f);
    CHECK (env.colsValid == kCols);
    CHECK (env.scrollFrac == doctest::Approx (0.5f));
    CHECK (env.postTop[kCols - 2] == 0.9f);
    CHECK (env.postBot[kCols - 11] == -0.6f);
    CHECK (env.postTop[kCols - 1] == 0.1f);   // the partial bin: 1200..1204
    // Pre read 100 back: its dip lands 10 bins later, in the partial bin at 1200.
    const float peak2 = h->envelope (kCols * 10, 100, env);
    CHECK (peak2 == 0.9f);   // Post's peak still counts
    CHECK (env.preBot[kCols - 1] == -0.6f);
    CHECK (env.preBot[kCols - 11] == 0.0f);
}

TEST_CASE ("wave history: the same audio keeps its column as the window scrolls")
{
    auto h = history();
    std::vector<float> a (1000, 0.0f);
    a[505] = 0.5f;
    h->push (a.data(), a.data(), 1000, 1000);
    pns::WaveEnvelope env;
    h->envelope (kCols * 10, 0, env);
    const int col = kCols - 1 - (100 - 50);   // bin 50 of 100
    CHECK (env.postTop[(size_t) col] == 0.5f);
    std::vector<float> more (3, 0.0f);
    h->push (more.data(), more.data(), 3, 3);   // within the same bin: nothing moves
    h->envelope (kCols * 10, 0, env);
    CHECK (env.postTop[(size_t) col] == 0.5f);
    CHECK (env.scrollFrac == doctest::Approx (0.3f));
}

TEST_CASE ("wave history: with nothing stored the columns stay as they were")
{
    auto h = history();
    pns::WaveEnvelope env;
    CHECK (h->envelope (1200, 0, env) == 0.0f);
    CHECK (env.colsValid == 0);
    env.clear();
    CHECK (env.colsValid == 0);
}

TEST_CASE ("wave history: clear forgets everything")
{
    auto h = history();
    const auto a = ramp (10, 1.0f);
    h->push (a.data(), a.data(), 10, 10);
    h->clear();
    CHECK (h->total() == 0);
    CHECK (h->stored() == 0);
    std::vector<float> pre, post;
    CHECK_FALSE (h->alignedCopy (1, 0, pre, post));
}
