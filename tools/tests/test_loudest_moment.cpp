// The Waveform tab's moment: the engine on its own, with its
// own clock. The loudest sample of the look-back, the window round it, Pre
// read the delay earlier, the silence gate, the refresh, the input's moment
// when the plugin silences it, and what the curve may pair.

#include "doctest.h"
#include "helpers.h"
#include "Engines/LoudestMoment.h"

#include <cmath>
#include <limits>
#include <vector>

namespace
{
constexpr int    kLongMs = 100, kShowMs = 20;
using M = scope::LoudestMoment;
using Ch = scope::MomentRing::Channel;
constexpr float kQuietDb = -100.0f, kLoudDb = 0.0f;   // the raw output level each tick

// A quiet sine with bursts (sample, peak) on Post; Pre the same, `lag` earlier.
struct Audio { std::vector<float> pre, post; };
Audio bursts (int n, int lag, std::vector<std::pair<int, float>> peaks, float base = 0.01f)
{
    Audio a { std::vector<float> ((size_t) n), std::vector<float> ((size_t) n) };
    for (int i = 0; i < n; ++i) a.post[(size_t) i] = base * (float) std::sin (0.01 * i);
    for (auto [at, v] : peaks) a.post[(size_t) at] = v;
    for (int i = 0; i < n; ++i) a.pre[(size_t) i] = i + lag < n ? a.post[(size_t) (i + lag)] : 0.0f;
    return a;
}

// n samples, `elapsed` since the last push; the raw channels repeat the pair.
void push (M& m, const float* pre, const float* post, int n, uint64_t elapsed)
{
    m.push ({ pre, post, pre, pre, post, post }, n, elapsed);
}

M primed()
{
    M m (kLongMs, kShowMs);
    m.setSampleRate (scopetest::kSR);
    return m;
}

int argMaxAbs (const std::vector<float>& v)
{
    int best = 0;
    for (int i = 1; i < (int) v.size(); ++i)
        if (std::abs (v[(size_t) i]) > std::abs (v[(size_t) best])) best = i;
    return best;
}
} // namespace

TEST_CASE ("loudest moment: nothing before a rate and audio")
{
    M m (kLongMs, kShowMs);
    const float x[4] {};
    push (m, x, x, 4, 4);   // no rate yet: dropped
    CHECK_FALSE (m.hasAudio());
    m.tick (1000.0, kLoudDb, false, false);
    CHECK_FALSE (m.hasMoment());
}

TEST_CASE ("loudest moment: the loudest of the look-back, centred, Pre lined up by the delay")
{
    auto m = primed();
    constexpr int kLag = 300;
    m.setLag (kLag, true, true);
    const int n = (int) (scopetest::kSR * 3.0);
    const auto a = bursts (n, kLag, { { (int) (scopetest::kSR * 0.4), 0.95f },     // out of reach: 2.6 s back
                                      { (int) (scopetest::kSR * 2.2), 0.6f }, { (int) (scopetest::kSR * 2.6), 0.4f } });
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    m.tick (1000.0, kLoudDb, false, false);
    REQUIRE (m.hasMoment());
    const int held = (int) std::lround (scopetest::kSR * kLongMs / 1000.0);
    REQUIRE ((int) m.held (Ch::kPost).size() == held);
    CHECK (argMaxAbs (m.held (Ch::kPost)) == held / 2);
    CHECK (m.held (Ch::kPost)[(size_t) held / 2] == 0.6f);
    CHECK (argMaxAbs (m.held (Ch::kPre)) == held / 2);
    CHECK (m.held (Ch::kPre)[(size_t) held / 2] == 0.6f);
    CHECK (m.shownCount() == (int) std::lround (scopetest::kSR * kShowMs / 1000.0));
    CHECK (m.shapePost().peak == 0.6f);
}

TEST_CASE ("loudest moment: at most one look every kRefreshMs, and rescanNow looks at once")
{
    auto m = primed();
    m.setLag (0, true, true);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n / 2, 0.5f } });
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    m.tick (1000.0, kLoudDb, false, false);
    REQUIRE (m.shapePost().peak == 0.5f);

    auto b = bursts (n, 0, { { n / 2, 0.9f } });
    push (m, b.pre.data(), b.post.data(), n, (uint64_t) n);
    m.tick (1000.0 + M::kRefreshMs - 1.0, kLoudDb, false, false);
    CHECK (m.shapePost().peak == 0.5f);
    m.tick (1000.0 + M::kRefreshMs, kLoudDb, false, false);
    CHECK (m.shapePost().peak == 0.9f);

    auto c = bursts (n, 0, { { n / 2, 0.95f } });
    push (m, c.pre.data(), c.post.data(), n, (uint64_t) n);
    m.rescanNow();
    m.tick (1000.0 + M::kRefreshMs + 1.0, kLoudDb, false, false);
    CHECK (m.shapePost().peak == 0.95f);
}

TEST_CASE ("loudest moment: frozen, the moment stays; silence under kSilentPeak keeps it too")
{
    auto m = primed();
    m.setLag (0, true, true);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n / 2, 0.5f } });
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    m.tick (0.0 + M::kRefreshMs, kLoudDb, false, false);
    REQUIRE (m.hasMoment());
    auto b = bursts (n, 0, { { n / 2, 0.9f } });
    push (m, b.pre.data(), b.post.data(), n, (uint64_t) n);
    m.tick (10000.0, kLoudDb, true, false);
    CHECK (m.shapePost().peak == 0.5f);

    std::vector<float> quiet ((size_t) (3 * n), M::kSilentPeak);
    push (m, quiet.data(), quiet.data(), 3 * n, (uint64_t) (3 * n));
    m.tick (20000.0, kLoudDb, false, false);
    CHECK (m.shapePost().peak == 0.5f);
    CHECK (m.isHeldFromEarlier (false));
    CHECK_FALSE (m.isHeldFromEarlier (true));
}

TEST_CASE ("loudest moment: with the delay unknown, an output with audio waits")
{
    auto m = primed();
    m.setLag (0, false, false);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n / 2, 0.5f } });
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    m.tick (1000.0, kLoudDb, false, false);
    CHECK_FALSE (m.hasMoment());
    m.setLag (0, true, true);   // found: the next tick looks at once
    m.tick (1000.0, kLoudDb, false, false);
    CHECK (m.hasMoment());
}

TEST_CASE ("loudest moment: a silenced loud input shows the input's moment once the raw output has been quiet a look-back")
{
    auto m = primed();
    m.setLag (0, false, false);   // a mute: no delay to find
    const int n = (int) scopetest::kSR;
    std::vector<float> pre ((size_t) n, 0.0f), post ((size_t) n, 0.0f);
    pre[(size_t) n / 2] = 0.5f;
    push (m, pre.data(), post.data(), n, (uint64_t) n);
    m.tick (1000.0, kLoudDb, false, false);   // the raw output was heard just now
    CHECK_FALSE (m.hasMoment());
    m.tick (1000.0 + M::kLookBackSeconds * 1000.0 + 1.0, kQuietDb, false, false);
    REQUIRE (m.hasMoment());
    CHECK (m.shapePre().peak == 0.5f);
    CHECK (m.outputSilent());
}

TEST_CASE ("loudest moment: an input under kLoudInputPeak silenced is not worth showing")
{
    auto m = primed();
    const int n = (int) scopetest::kSR;
    std::vector<float> pre ((size_t) n, 0.0f), post ((size_t) n, 0.0f);
    pre[(size_t) n / 2] = M::kLoudInputPeak * 0.9f;
    push (m, pre.data(), post.data(), n, (uint64_t) n);
    m.tick (1.0e6, kQuietDb, false, false);
    CHECK_FALSE (m.hasMoment());
}

TEST_CASE ("loudest moment: a stall goes in as silence, and Inf or huge levels as nothing")
{
    auto m = primed();
    m.setLag (0, true, true);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n / 2, 0.5f } });
    a.post[(size_t) n / 4] = std::numeric_limits<float>::infinity();
    a.post[(size_t) n / 3] = 1.0e6f;
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n + 4800);   // 0.1 s lost before it
    m.tick (1000.0, kLoudDb, false, false);
    REQUIRE (m.hasMoment());
    CHECK (m.shapePost().peak == 0.5f);
}

TEST_CASE ("loudest moment: the audio lost to a stall is silence between the chunks, in Pre and Post alike")
{
    // The loudest sample ends one chunk; 0.1 s is lost; the next chunk is
    // loud all through. The held moment after the peak is the lost audio:
    // silence, not the next chunk pulled in early.
    auto m = primed();
    m.setLag (0, true, true);
    const int n1 = 4000, n2 = 2000, lost = 4800;
    auto a = bursts (n1, 0, { { n1 - 1, 0.5f } });
    push (m, a.pre.data(), a.post.data(), n1, (uint64_t) n1);
    std::vector<float> loud ((size_t) n2, 0.3f);
    push (m, loud.data(), loud.data(), n2, (uint64_t) (n2 + lost));
    m.tick (1000.0, kLoudDb, false, false);
    REQUIRE (m.hasMoment());
    const auto& post = m.held (Ch::kPost);
    const auto& pre  = m.held (Ch::kPre);
    const int at = argMaxAbs (post);
    REQUIRE (post[(size_t) at] == 0.5f);
    REQUIRE (at + 1 < (int) post.size());
    for (int i = at + 1; i < (int) post.size(); ++i)
    {
        CHECK (post[(size_t) i] == 0.0f);
        CHECK (pre [(size_t) i] == 0.0f);
    }
}

TEST_CASE ("loudest moment: a window of another length is a slice of the same moment")
{
    auto m = primed();
    m.setLag (0, true, true);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n / 2, 0.5f } });
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    m.tick (1000.0, kLoudDb, false, false);
    for (int ms : { 5, 100, 20 })
    {
        m.setWindowMs (ms);
        CHECK (m.shownCount() == (int) std::lround (scopetest::kSR * ms / 1000.0));
        CHECK (m.shownFirst() == ((int) m.held (Ch::kPost).size() - m.shownCount()) / 2);
        CHECK (m.shapePost().peak == 0.5f);
        // The shape is measured again on the new slice: its RMS depends on it.
        const auto& held = m.held (Ch::kPost);
        const auto want = scope::analysis::measureShape (held.data() + m.shownFirst(), m.shownCount());
        CHECK (m.shapePost().rms == want.rms);
    }
    // Unequal on purpose: a window that kept its old shape would show.
    m.setWindowMs (5);
    const float rms5 = m.shapePost().rms;
    m.setWindowMs (100);
    CHECK (m.shapePost().rms != rms5);
}

TEST_CASE ("loudest moment: a new rate drops the moment and starts the ring again")
{
    auto m = primed();
    m.setLag (0, true, true);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n / 2, 0.5f } });
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    m.tick (1000.0, kLoudDb, false, false);
    REQUIRE (m.hasMoment());
    m.setSampleRate (scopetest::kSR);   // the same rate: nothing changes
    CHECK (m.hasMoment());
    m.setSampleRate (96000.0);
    CHECK_FALSE (m.hasMoment());
    CHECK_FALSE (m.hasAudio());
    CHECK (m.sampleRate() == 96000.0);
}

TEST_CASE ("loudest moment: the raw channels are held with the pair, Pre's read the delay earlier")
{
    auto m = primed();
    constexpr int kLag = 120;
    m.setLag (kLag, true, true);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, kLag, { { n / 2, 0.5f } });
    std::vector<float> preR (a.pre), postR (a.post);
    for (auto& v : preR)  v *= -0.5f;
    for (auto& v : postR) v *= -0.5f;
    m.push ({ a.pre.data(), a.post.data(), a.pre.data(), preR.data(), a.post.data(), postR.data() }, n, (uint64_t) n);
    REQUIRE (m.tick (1000.0, kLoudDb, false, false));
    const int mid = (int) m.held (Ch::kPost).size() / 2;
    CHECK (m.held (Ch::kPreL) [(size_t) mid] == 0.5f);
    CHECK (m.held (Ch::kPostL)[(size_t) mid] == 0.5f);
    CHECK (m.held (Ch::kPreR) [(size_t) mid] == -0.25f);
    CHECK (m.held (Ch::kPostR)[(size_t) mid] == -0.25f);
}

TEST_CASE ("loudest moment: setLag says when a delay other than the last confirmed one is confirmed")
{
    auto m = primed();
    CHECK_FALSE (m.setLag (40, true, false));   // aligned by a kept delay, not confirmed
    CHECK_FALSE (m.locked());
    CHECK (m.setLag (40, true, true));
    CHECK (m.locked());
    CHECK_FALSE (m.setLag (40, true, true));    // the same one again
    CHECK_FALSE (m.setLag (40, true, false));   // lost
    CHECK_FALSE (m.setLag (40, true, true));    // and confirmed again: the same delay
    CHECK (m.setLag (55, true, true));          // another
}

TEST_CASE ("loudest moment: a moment held before the lock can't be paired; one heard since can")
{
    auto m = primed();
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n / 2, 0.5f } });
    m.setLag (0, true, false);   // aligned, not confirmed
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    REQUIRE (m.tick (1000.0, kLoudDb, false, false));
    CHECK_FALSE (m.heldForCurve());

    m.setLag (0, true, true);    // confirmed now: what is in the ring came before
    REQUIRE (m.tick (1000.0, kLoudDb, false, false));
    CHECK_FALSE (m.heldForCurve());

    auto louder = bursts (n, 0, { { n / 2, 0.6f } });   // heard since, and the loudest of the look-back
    push (m, louder.pre.data(), louder.post.data(), n, (uint64_t) n);
    m.rescanNow();
    REQUIRE (m.tick (1000.0, kLoudDb, false, false));
    CHECK (m.shapePost().peak == 0.6f);
    CHECK (m.heldForCurve());
    CHECK (m.heldLag() == 0);
}

TEST_CASE ("loudest moment: the curve's moment is looked for only after the lock, the louder one before it passed over")
{
    auto m = primed();
    const int n = (int) scopetest::kSR;
    auto before = bursts (n, 0, { { n / 2, 0.9f } });
    auto after  = bursts (n, 0, { { n / 2, 0.4f } });
    m.setLag (0, true, false);
    push (m, before.pre.data(), before.post.data(), n, (uint64_t) n);
    m.setLag (0, true, true);
    push (m, after.pre.data(), after.post.data(), n, (uint64_t) n);

    REQUIRE (m.tick (1000.0, kLoudDb, false, true));
    CHECK (m.shapePost().peak == 0.4f);
    CHECK (m.heldForCurve());
    m.rescanNow();
    REQUIRE (m.tick (1000.0, kLoudDb, false, false));   // over time: the loudest of the look-back
    CHECK (m.shapePost().peak == 0.9f);
}

TEST_CASE ("loudest moment: nothing is paired across a stall's silence")
{
    auto m = primed();
    m.setLag (0, true, true);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n - 5000, 0.9f } });
    auto b = bursts (n, 0, { { 1000, 0.6f }, { n / 2, 0.4f } });
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    push (m, b.pre.data(), b.post.data(), n, (uint64_t) n + 4800);   // 0.1 s lost before it

    // Over time, the loudest of the look-back, before the stall: not pairable.
    REQUIRE (m.tick (1000.0, kLoudDb, false, false));
    CHECK (m.shapePost().peak == 0.9f);
    CHECK_FALSE (m.heldForCurve());
    // The curve's: half a window past the stall at least, so 0.6 (1000 samples in) is passed over too.
    m.rescanNow();
    REQUIRE (m.tick (1000.0, kLoudDb, false, true));
    CHECK (m.shapePost().peak == 0.4f);
    CHECK (m.heldForCurve());
}

TEST_CASE ("loudest moment: a new rate forgets the lock's start and the last gap")
{
    auto m = primed();
    m.setLag (0, true, true);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n / 2, 0.5f } });
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n + 4800);
    REQUIRE (m.setSampleRate (96000.0));
    CHECK_FALSE (m.setSampleRate (96000.0));
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);   // the count starts again: all heard since the lock
    REQUIRE (m.tick (1000.0, kLoudDb, false, true));
    CHECK (m.heldForCurve());
}

TEST_CASE ("loudest moment: a test's moment is all window, both channels alike, and pairable")
{
    M m (kLongMs, kShowMs);
    m.setMomentForTest ({ 0.1f, -0.2f, 0.3f }, { 0.2f, -0.4f, 0.6f, 9.0f });
    REQUIRE (m.hasMoment());
    CHECK (m.shownCount() == 3);
    CHECK (m.shownFirst() == 0);
    CHECK (m.held (Ch::kPreR) == m.held (Ch::kPre));
    CHECK (m.held (Ch::kPostR) == m.held (Ch::kPost));
    CHECK (m.held (Ch::kPost).size() == 3);
    CHECK (m.heldForCurve());
    CHECK (m.shapePost().peak == 0.6f);
    m.setMomentForTest ({ 0.1f }, { 0.2f });   // one sample is no moment
    CHECK_FALSE (m.hasMoment());
}

TEST_CASE ("loudest moment: the first look, and a look asked for, happen at once whatever the clock reads")
{
    auto m = primed();
    m.setLag (0, true, true);
    const int n = (int) scopetest::kSR;
    auto a = bursts (n, 0, { { n / 2, 0.5f } });
    push (m, a.pre.data(), a.post.data(), n, (uint64_t) n);
    REQUIRE (m.tick (0.0, kLoudDb, false, false));    // a clock that starts at zero
    auto b = bursts (n, 0, { { n / 2, 0.9f } });
    push (m, b.pre.data(), b.post.data(), n, (uint64_t) n);
    CHECK_FALSE (m.tick (1.0, kLoudDb, false, false));
    m.rescanNow();
    REQUIRE (m.tick (2.0, kLoudDb, false, false));
    CHECK (m.shapePost().peak == 0.9f);
}

TEST_CASE ("loudest moment: its ring reaches the tracker's longest delay")
{
    CHECK (M::kMaxLagSeconds * 1000.0 == (double) scope::analysis::kMaxLagMs);
}
