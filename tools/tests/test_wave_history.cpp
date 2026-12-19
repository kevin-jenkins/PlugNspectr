// The Dynamics tab's audio history: absolute positions through a
// stall, the column envelope with Pre read the delay back, and the aligned
// copy the cut is measured on.

#include "doctest.h"
#include "Engines/WaveHistory.h"

#include <limits>
#include <memory>
#include <vector>

namespace
{
using H = scope::WaveHistory;
constexpr int kCols = scope::WaveEnvelope::kCols;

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
    scope::WaveEnvelope env;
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
    scope::WaveEnvelope env;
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
    scope::WaveEnvelope env;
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

// The Dynamics tab scans its columns every frame: whole bins are kept,
// so a frame scans the bins that are new, not 12 s of audio.
namespace
{
// The columns, kept and scanned afresh, are the same, and so are the peak,
// the fill and whether there is data.
void checkSameAsScanningAll (const H& h, int display, int lag)
{
    scope::WaveEnvelope kept, all;
    const float a = h.envelope (display, lag, kept);
    const float b = h.envelopeScanningAllForTest (display, lag, all);
    CHECK (a == b);
    CHECK (kept.scrollFrac == all.scrollFrac);
    CHECK (kept.colsValid == all.colsValid);
    int differ = 0;
    for (int c = 0; c < kCols; ++c)
        differ += (kept.preTop[(size_t) c] != all.preTop[(size_t) c]) + (kept.preBot[(size_t) c] != all.preBot[(size_t) c])
                + (kept.postTop[(size_t) c] != all.postTop[(size_t) c]) + (kept.postBot[(size_t) c] != all.postBot[(size_t) c]);
    CHECK (differ == 0);
}
} // namespace

TEST_CASE ("wave history: the kept columns are the ones a full scan gives")
{
    auto h = history();
    juce::Random rng (163);
    std::vector<float> pre, post;
    int lag = 0, display = H::kLen;
    for (int tick = 0; tick < 2500; ++tick)
    {
        CAPTURE (tick);
        // Mostly a frame's audio; now and then a stall, a long block, a ring
        // and more in one go, the delay or the zoom moving, or a clear.
        const int roll = rng.nextInt (1000);
        int n = 400 + rng.nextInt (1200);
        if (roll < 5)       n = H::kLen + 1000 + rng.nextInt (5000);
        else if (roll < 30) n = 20000 + rng.nextInt (60000);
        const uint64_t elapsed = (uint64_t) n + (roll >= 30 && roll < 60 ? (uint64_t) rng.nextInt (30000) : 0u)
                               + (roll >= 60 && roll < 63 ? (uint64_t) H::kLen + 7 : 0u);
        // Delays up to the most the view takes; zooms whose bins do and don't
        // divide the ring (12 s and 6 s at 48 kHz, 12 s at 44.1 kHz), and one
        // sample a bin.
        if (roll >= 100 && roll < 110) lag = roll < 105 ? rng.nextInt (3000) : rng.nextInt (H::kLen / 2);
        if (roll >= 110 && roll < 116)
        {
            const int zooms[] { H::kLen, H::kLen / 2, 529200, kCols };
            display = zooms[rng.nextInt (4)];
        }
        if (roll == 999 || tick == 1234) h->clear();
        pre.resize ((size_t) n);
        post.resize ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            pre [(size_t) i] = rng.nextFloat() * 2.0f - 1.0f;
            post[(size_t) i] = 0.5f * (rng.nextFloat() * 2.0f - 1.0f);
        }
        h->push (pre.data(), post.data(), n, elapsed);
        checkSameAsScanningAll (*h, display, lag);
        if (tick % 10 == 0) checkSameAsScanningAll (*h, display, lag);   // twice on the same audio
    }
}

TEST_CASE ("wave history: a frame scans the new audio, not the whole history")
{
    auto h = history();
    std::vector<float> x (800, 0.25f);
    scope::WaveEnvelope env;
    const int bin = H::kLen / kCols;
    for (const int lag : { 0, 1234, 48000 })             // 48000: 250 ms at 192 kHz
    {
        CAPTURE (lag);
        h->clear();
        for (int i = 0; i < H::kLen / 800 + 5; ++i) h->push (x.data(), x.data(), 800, 800);
        h->envelope (H::kLen, lag, env);                     // first: every column
        CHECK (h->scannedForTest() > H::kLen / 2);
        for (int frame = 0; frame < 120; ++frame)            // 2 s of 60 frames a second
        {
            h->push (x.data(), x.data(), 800, 800);
            h->envelope (H::kLen, lag, env);
            // The newest bins, and the oldest whose Pre, the delay back, the
            // ring is writing over.
            CHECK (h->scannedForTest() <= 3 * bin + lag);
        }
    }
}

TEST_CASE ("wave history: after a clear, the same bins hold the new audio")
{
    auto h = history();
    std::vector<float> loud (12000, 0.9f), quiet (12000, 0.1f);
    scope::WaveEnvelope env;
    h->push (loud.data(), loud.data(), 12000, 12000);
    h->envelope (kCols * 100, 0, env);
    h->clear();
    h->push (quiet.data(), quiet.data(), 12000, 12000);
    CHECK (h->envelope (kCols * 100, 0, env) == 0.1f);
    checkSameAsScanningAll (*h, kCols * 100, 0);
}

// With the history full and Pre read a delay back, the oldest columns' Pre
// is from before the oldest audio held: silence, not the newest audio that
// has taken its slots. Their peak feeds the waveform's auto-zoom too.
TEST_CASE ("wave history: Pre from before the oldest audio held is silence, not the newest")
{
    auto h = history();
    const int lag = 48000;                                 // 250 ms at 192 kHz
    std::vector<float> quiet ((size_t) H::kLen, 0.01f), loud ((size_t) lag, 0.9f), post ((size_t) H::kLen, 0.01f);
    h->push (quiet.data(), post.data(), H::kLen, H::kLen);
    h->push (loud.data(), post.data(), lag, lag);         // Pre's newest: a loud burst
    scope::WaveEnvelope env, all;
    const float peak    = h->envelope (H::kLen, lag, env);
    const float peakAll = h->envelopeScanningAllForTest (H::kLen, lag, all);
    for (int col = 0; col < kCols; ++col)
    {
        CAPTURE (col);
        // The burst is Pre's newest lag samples: read the delay back, no column shows it.
        CHECK (env.preTop[(size_t) col] <= 0.01f);
        CHECK (all.preTop[(size_t) col] == env.preTop[(size_t) col]);
    }
    CHECK (peak    <= 0.01f);
    CHECK (peakAll <= 0.01f);
}
