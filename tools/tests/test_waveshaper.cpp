// The plugin's transfer curve (kevin-jenkins/biltroy-bench-backlog#68): each
// sample out of the plugin against the sample into it that made it.

#include "doctest.h"
#include "PnsWaveshaper.h"

#include <cmath>
#include <vector>

using namespace pns::waveshaper;

namespace
{
constexpr double kPi = 3.14159265358979323846;

std::vector<float> sine (int n, float amp, double cycles)
{
    std::vector<float> v ((size_t) n);
    for (int i = 0; i < n; ++i) v[(size_t) i] = amp * (float) std::sin (2.0 * kPi * cycles * i / n);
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
    const int n = 4800;   // more than kMaxPoints: decimated
    const auto in = sine (n, 0.9f, 4.0);
    const double drive = 3.0;
    std::vector<float> out ((size_t) n);
    for (int i = 0; i < n; ++i) out[(size_t) i] = (float) std::tanh (drive * in[(size_t) i]);
    std::vector<Point> pts;
    pairSamples (in.data(), out.data(), n, 0, pts);
    CHECK ((int) pts.size() <= kMaxPoints);
    CHECK ((int) pts.size() >= kMaxPoints / 2);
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
    pairSamples (in.data(), in.data(), 0, 0, pts);
    CHECK (pts.empty());
    pairSamples (nullptr, in.data(), 100, 0, pts);
    CHECK (pts.empty());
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
