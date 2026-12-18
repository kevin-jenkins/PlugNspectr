// The plugin's transfer curve: each sample out of the plugin against the sample
// into it that made it.

#include "doctest.h"
#include "helpers.h"
#include "Engines/Waveshaper.h"

#include <cmath>
#include <vector>

using namespace scope::waveshaper;

namespace
{
constexpr double kPi = 3.14159265358979323846;

// Started off zero: an input of exactly zero is left out (a missed Pre block).
std::vector<float> sine (int n, float amp, double cycles)
{
    std::vector<float> v ((size_t) n);
    for (int i = 0; i < n; ++i) v[(size_t) i] = amp * (float) std::sin (2.0 * kPi * cycles * i / n + 0.3);
    return v;
}

// The worst distance of the points from f, as a share of f's full scale.
template <typename F>
double worstShare (const std::vector<Point>& pts, F f, double fullScale)
{
    double worst = 0.0;
    for (const auto& p : pts) worst = std::max (worst, std::abs ((double) p.out - f ((double) p.in)));
    return worst / fullScale;
}
} // namespace

TEST_CASE ("Waveshaper: a plugin that changes nothing pairs every sample with itself: the diagonal")
{
    const auto in = sine (960, 0.8f, 2.0);
    std::vector<Point> pts;
    pairSamples (in.data(), in.data(), (int) in.size(), 0, pts);
    REQUIRE (pts.size() == in.size());   // under kMaxPoints: every sample
    for (const auto& p : pts) CHECK (p.out == p.in);
}

TEST_CASE ("Waveshaper: a tanh saturator's points lie on tanh, within 1 % of full scale")
{
    const int n = 4800;   // the longest window at 48 kHz: every sample kept
    const auto in = sine (n, 0.9f, 4.0);
    const double drive = 3.0;
    std::vector<float> out ((size_t) n);
    for (int i = 0; i < n; ++i) out[(size_t) i] = (float) std::tanh (drive * in[(size_t) i]);
    std::vector<Point> pts;
    pairSamples (in.data(), out.data(), n, 0, pts);
    CHECK ((int) pts.size() == n);
    const double fullScale = std::tanh (drive * 0.9);
    CHECK (worstShare (pts, [=] (double x) { return std::tanh (drive * x); }, fullScale) <= 0.01);
    // The points span the input's whole swing, not one part of the window.
    float lo = 0.0f, hi = 0.0f;
    for (const auto& p : pts) { lo = std::min (lo, p.in); hi = std::max (hi, p.in); }
    CHECK (lo < -0.89f);
    CHECK (hi >  0.89f);
}

TEST_CASE ("Waveshaper: the trim pairs each output with the input that many samples further back")
{
    const int n = 1000, late = 3;
    const auto in = sine (n, 0.7f, 5.0);
    std::vector<float> out ((size_t) n, 0.0f);
    for (int i = late; i < n; ++i) out[(size_t) i] = in[(size_t) (i - late)];   // a delay found 3 samples short
    std::vector<Point> pts;
    pairSamples (in.data(), out.data(), n, late, pts);
    CHECK ((int) pts.size() == n - late);
    CHECK (worstShare (pts, [] (double x) { return x; }, 0.7) < 1.0e-6);
    // Untrimmed, the same audio draws a loop, not the diagonal.
    pairSamples (in.data(), out.data(), n, 0, pts);
    CHECK (worstShare (pts, [] (double x) { return x; }, 0.7) > 0.05);
    // A negative trim reads the input later: the output early.
    pairSamples (out.data(), in.data(), n, -late, pts);
    CHECK ((int) pts.size() == n - late);
    CHECK (worstShare (pts, [] (double x) { return x; }, 0.7) < 1.0e-6);
}

TEST_CASE ("Waveshaper: the trim is kept within kMaxTrim, and nothing to pair gives no points")
{
    const auto in = sine (100, 0.5f, 1.0);
    std::vector<Point> pts;
    pairSamples (in.data(), in.data(), 100, 10 * kMaxTrim, pts);
    CHECK ((int) pts.size() == 100 - kMaxTrim);
    pairSamples (in.data(), in.data(), 100, -10 * kMaxTrim, pts);
    CHECK ((int) pts.size() == 100 - kMaxTrim);
    pairSamples (in.data(), in.data(), kMaxTrim, kMaxTrim, pts);   // a window no longer than the trim
    CHECK (pts.empty());
    std::vector<float> zeros (100, 0.0f);
    pairSamples (zeros.data(), in.data(), 100, 0, pts);   // a Pre block that never came: zeros
    CHECK (pts.empty());
    pairSamples (in.data(), in.data(), 0, 0, pts);
    CHECK (pts.empty());
    pairSamples (nullptr, in.data(), 100, 0, pts);
    CHECK (pts.empty());
}

TEST_CASE ("Waveshaper: every sample up to 192 kHz's longest window; past that, evenly fewer")
{
    CHECK (strideFor (19200) == 1);   // 100 ms at 192 kHz
    CHECK (strideFor (19201) == 2);
    CHECK (strideFor (38400) == 2);   // 100 ms at 384 kHz
    const auto in = sine (38400, 0.5f, 10.0);
    std::vector<Point> pts;
    pairSamples (in.data(), in.data(), 38400, 0, pts);
    CHECK ((int) pts.size() == 19200);
}

TEST_CASE ("Waveshaper: an input of exactly zero is left out, but a zero output is kept")
{
    const std::vector<float> pre { 0.5f, 0.0f, -0.5f, 0.25f }, post { 0.0f, 0.7f, 0.0f, 0.0f };
    std::vector<Point> pts;
    pairSamples (pre.data(), post.data(), 4, 0, pts);
    REQUIRE (pts.size() == 3);   // (0, 0.7) is a missed Pre block's line up the output axis
    CHECK (pts[0].out == 0.0f);  // a gate's silence is the plugin's own: drawn
    CHECK (pts[1].in == -0.5f);
}

TEST_CASE ("Waveshaper: the axes reach past full scale rather than flatten it into a clip")
{
    std::vector<Point> pts { { 0.3f, 0.4f } };
    CHECK (rangeFor (pts) == 0.5f);
    pts = { { 0.7f, 1.0f } };
    CHECK (rangeFor (pts) == 1.0f);
    pts = { { 0.7f, 1.416f } };   // +6 dB of gain on a -3 dBFS input
    CHECK (rangeFor (pts) == 2.0f);
    pts = { { 0.01f, -0.02f } };
    CHECK (rangeFor (pts) == kMinRange);
    pts = { { 1.0f, 100.0f } };   // +40 dB: still on the plot
    CHECK (rangeFor (pts) == 128.0f);
    pts = { { 1.0f, 1.0e6f } };   // past what counts as valid output: the edge
    CHECK (rangeFor (pts) == kMaxRange);
    CHECK (rangeFor ({}) == kMinRange);
}

TEST_CASE ("Waveshaper: the points go in the buffer reserved for them, which never grows")
{
    const auto in = sine (48000, 0.5f, 10.0);
    std::vector<Point> pts;
    pts.reserve ((size_t) kMaxPoints);
    const auto* before = pts.data();
    for (int trim : { 0, 7, -7 })
    {
        pairSamples (in.data(), in.data(), (int) in.size(), trim, pts);
        CHECK ((int) pts.size() <= kMaxPoints);
        CHECK (pts.data() == before);
    }
}

namespace
{
std::vector<float> noise (int n, unsigned seed)
{
    std::vector<float> v ((size_t) n);
    unsigned s = seed;
    for (auto& x : v) { s = s * 1664525u + 1013904223u; x = (float) ((s >> 8) & 0xffff) / 32768.0f - 1.0f; }
    return v;
}
std::vector<float> late (const std::vector<float>& x, int d, float (*f) (float))
{
    std::vector<float> y (x.size(), 0.0f);
    for (size_t i = (size_t) std::max (0, d); i < x.size(); ++i) y[i] = f (x[i - (size_t) d]);
    return y;
}
float tanh3 (float x) { return std::tanh (3.0f * x); }
} // namespace

// The trim that pairs one channel thinnest, from `trim`, as the view checks it.
int thinnerOf (const std::vector<float>& in, const std::vector<float>& out, int trim = 0)
{
    float reach = 0.0f;
    for (float x : in) reach = std::max (reach, std::abs (x));
    return thinnerTrim ([&] (int s)
    {
        Spread acc;
        addSpread (in.data(), out.data(), (int) in.size(), s, reach, acc);
        return spreadOf (acc);
    }, trim);
}
float negTanh3 (float x) { return -std::tanh (3.0f * x); }
float rectify (float x) { return std::abs (x); }
float biased (float x) { return 2.0f + 0.1f * std::tanh (3.0f * x); }

TEST_CASE ("Waveshaper check: the trim a memoryless plugin pairs thinnest at, any way round")
{
    const auto in = noise (960, 7u);
    for (auto* f : { tanh3, negTanh3, rectify, biased })
        for (int d : { 0, 7, -12, 40, kMaxTrim - 1 })
        {
            CAPTURE (d);
            CHECK (thinnerOf (in, late (in, d, f)) == d);
            CHECK (thinnerOf (in, late (in, d, f), d) == d);   // trimmed there: nothing thinner
        }
}

TEST_CASE ("Waveshaper check: a saturator behind a DC blocker still pairs clearly thinnest at its delay")
{
    const auto in = noise (960, 7u);
    auto out = late (in, 7, tanh3);
    float prevIn = 0.0f, y = 0.0f;
    for (auto& v : out) { const float x = v; y = 0.999f * (y + x - prevIn); prevIn = x; v = y; }   // ~8 Hz high-pass
    CHECK (thinnerOf (in, out) == 7);
}

TEST_CASE ("Waveshaper check: a plugin with memory, or a delay past the reach, suggests nothing")
{
    const auto in = noise (960, 7u);
    std::vector<float> lowPassed (in.size());
    float y = 0.0f;
    for (size_t i = 0; i < in.size(); ++i) lowPassed[i] = y += 0.2f * (in[i] - y);   // a one-pole low-pass
    CHECK (thinnerOf (in, lowPassed) == 0);
    CHECK (thinnerOf (in, late (in, 3 * kMaxTrim, tanh3)) == 0);
}

TEST_CASE ("Waveshaper check: a steady tone's equal pairings go to the trim in force")
{
    std::vector<float> in (960);
    for (int i = 0; i < 960; ++i) in[(size_t) i] = 0.5f * (float) std::sin (2.0 * kPi * 1000.0 * i / scopetest::kSR + 0.3);
    CHECK (thinnerOf (in, late (in, 0, tanh3)) == 0);
    std::vector<float> out (960);   // the tone 40 samples late, all through (no silence at the start)
    for (int i = 0; i < 960; ++i) out[(size_t) i] = tanh3 (0.5f * (float) std::sin (2.0 * kPi * 1000.0 * (i - 40) / scopetest::kSR + 0.3));
    CHECK (thinnerOf (in, out) == -8);   // a period (48) from 40 pairs it the same: the nearer one
}
