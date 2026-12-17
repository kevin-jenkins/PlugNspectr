// The shared plot component's arithmetic (kevin-jenkins/biltroy-bench-backlog#96):
// axis mappings, tick choice and labels, and the per-column reduction.

#include "doctest.h"
#include "Views/PlotAxis.h"

#include <chrono>
#include <cmath>
#include <limits>

using namespace pns::plot;

TEST_CASE ("Plot axis: log frequency maps decades evenly and round-trips")
{
    const auto a = Axis::frequency();
    CHECK (a.toUnit (20.0)    == doctest::Approx (0.0));
    CHECK (a.toUnit (200.0)   == doctest::Approx (1.0 / 3.0));
    CHECK (a.toUnit (2000.0)  == doctest::Approx (2.0 / 3.0));
    CHECK (a.toUnit (20000.0) == doctest::Approx (1.0));
    CHECK (a.toUnit (5.0)     == doctest::Approx (0.0));   // clamped
    CHECK (a.toUnit (96000.0) == doctest::Approx (1.0));
    for (double f : { 20.0, 31.5, 440.0, 1000.0, 12345.0, 20000.0 })
        CHECK (a.fromUnit (a.toUnit (f)) == doctest::Approx (f));
    CHECK (a.toPixel (2000.0, 100.0f, 400.0f) == doctest::Approx (300.0f));
    CHECK (a.fromPixel (300.0f, 100.0f, 400.0f) == doctest::Approx (2000.0));
}

TEST_CASE ("Plot axis: a linear y axis runs bottom to top and clamps")
{
    const auto a = Axis::linear (-90.0, 12.0);
    // y: bottom 500 at lo, top 100 at hi
    CHECK (a.toPixel (-90.0, 500.0f, 100.0f) == doctest::Approx (500.0f));
    CHECK (a.toPixel ( 12.0, 500.0f, 100.0f) == doctest::Approx (100.0f));
    CHECK (a.toPixel (-39.0, 500.0f, 100.0f) == doctest::Approx (300.0f));
    CHECK (a.toPixel (-200.0, 500.0f, 100.0f) == doctest::Approx (500.0f));
    CHECK (a.fromPixel (300.0f, 500.0f, 100.0f) == doctest::Approx (-39.0));
}

TEST_CASE ("Plot axis: frequency and value labels")
{
    CHECK (frequencyLabel (20.0)    == "20");
    CHECK (frequencyLabel (500.0)   == "500");
    CHECK (frequencyLabel (1000.0)  == "1k");
    CHECK (frequencyLabel (2500.0)  == "2.5k");
    CHECK (frequencyLabel (20000.0) == "20k");
    CHECK (valueLabel (-12.0, 6.0) == "-12");
    CHECK (valueLabel (6.0, 6.0, true) == "+6");
    CHECK (valueLabel (0.0, 6.0, true) == "0");
    CHECK (valueLabel (-1.0e-12, 0.5) == "0.0");
    CHECK (valueLabel (2.5, 0.5) == "2.5");
}

TEST_CASE ("Plot axis: log ticks follow 1-2-5 and never crowd")
{
    const auto a = Axis::frequency();
    {
        const auto t = logTicks (a, 1200.0f, 30.0f);
        std::vector<double> v;
        for (auto& x : t) v.push_back (x.value);
        CHECK (v == std::vector<double> { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 });
        CHECK (t.back().label == "20k");
    }
    // Narrow: neighbours closer than the spacing drop out, the ends of each run stay even.
    for (float len : { 120.0f, 300.0f, 600.0f, 2400.0f })
    {
        CAPTURE (len);
        const auto t = logTicks (a, len, 40.0f);
        REQUIRE (! t.empty());
        CHECK (t.front().value == doctest::Approx (20.0));
        for (size_t i = 1; i < t.size(); ++i)
            CHECK ((a.toUnit (t[i].value) - a.toUnit (t[i - 1].value)) * len >= 40.0 - 1.0e-6);
    }
}

TEST_CASE ("Plot axis: linear ticks take a nice step and cover the range")
{
    CHECK (niceStep (100.0, 5)  == doctest::Approx (20.0));
    CHECK (niceStep (102.0, 10) == doctest::Approx (20.0));
    CHECK (niceStep (360.0, 4)  == doctest::Approx (100.0));
    CHECK (niceStep (10.0, 4)   == doctest::Approx (2.5));
    CHECK (niceStep (0.9, 3)    == doctest::Approx (0.5));

    const auto t = linearTicks (Axis::linear (-90.0, 12.0), 6, true);
    REQUIRE (t.size() >= 2);
    CHECK (t.front().value == doctest::Approx (-80.0));
    CHECK (t.back().value  == doctest::Approx (0.0));
    CHECK (t.back().label  == "0");
    for (size_t i = 1; i < t.size(); ++i)
        CHECK (t[i].value - t[i - 1].value == doctest::Approx (20.0));
    CHECK ((int) t.size() <= 7);

    const auto z = linearTicks (Axis::linear (-1.0, 1.0), 4);
    bool hasZero = false;
    for (auto& x : z) hasZero |= (x.label == "0.0");
    CHECK (hasZero);
}

TEST_CASE ("Plot axis: the column reducer keeps one point per pixel, or its extremes")
{
    std::vector<std::pair<float, double>> out;
    auto emit = [&] (float x, double v, double) { out.push_back ({ x, v }); };

    // Four points in column 10, two in column 11.
    const float  xs[] = { 10.1f, 10.4f, 10.6f, 10.9f, 11.2f, 11.8f };
    const double vs[] = { 1.0, 5.0, -3.0, 1.0, 2.0, 4.0 };
    for (auto mode : { Reduce::Mean, Reduce::First, Reduce::MinMax })
    {
        out.clear();
        ColumnReducer r;
        for (int i = 0; i < 6; ++i) r.add (xs[i], vs[i], 1.0, mode, emit);
        r.flush (mode, emit);
        if (mode == Reduce::Mean)
        {
            REQUIRE (out.size() == 2);
            CHECK (out[0].second == doctest::Approx (1.0));
            CHECK (out[1].second == doctest::Approx (3.0));
            CHECK (out[0].first  == doctest::Approx (10.5f));
        }
        if (mode == Reduce::First)
        {
            REQUIRE (out.size() == 2);
            CHECK (out[0].second == doctest::Approx (1.0));
            CHECK (out[1].second == doctest::Approx (2.0));
        }
        if (mode == Reduce::MinMax)
        {
            REQUIRE (out.size() == 4);   // the spike to 5 and the dip to -3 survive
            CHECK (out[0].second == doctest::Approx (-3.0));
            CHECK (out[1].second == doctest::Approx (5.0));
        }
    }
}

TEST_CASE ("Plot axis: a 64k-point curve reduces to a few thousand points well inside a frame")
{
    const auto a = Axis::frequency();
    constexpr int kN = 65536;
    std::vector<float> curve ((size_t) kN);
    for (int k = 0; k < kN; ++k) curve[(size_t) k] = (float) std::sin (k * 0.01);

    const auto t0 = std::chrono::steady_clock::now();
    int points = 0;
    for (int rep = 0; rep < 10; ++rep)
    {
        points = 0;
        ColumnReducer r;
        auto emit = [&] (float, double, double) { ++points; };
        for (int k = 1; k < kN; ++k)
        {
            const double f = k * 48000.0 / (2.0 * kN);
            if (f < 20.0) continue;
            r.add (a.toPixel (f, 0.0f, 2560.0f), curve[(size_t) k], 1.0, Reduce::MinMax, emit);
        }
        r.flush (Reduce::MinMax, emit);
    }
    const double msPerCurve = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count() / 10.0;
    MESSAGE ("64k-point reduction: " << msPerCurve << " ms, " << points << " points");
    CHECK (points <= 2 * 2561);
    // ~1-2 ms here. Not a frame budget, which a loaded machine can miss
    // (#150): a bound no load reaches, that a reduction gone quadratic
    // over 64k points would still blow.
    CHECK (msPerCurve < 500.0);
}

TEST_CASE ("Plot axis: an unusable range or a non-finite value maps to 0, never NaN")
{
    using namespace pns::plot;
    CHECK (Axis::linear (5.0, 5.0).toUnit (5.0) == 0.0);
    CHECK (Axis::log (0.0, 100.0).toUnit (10.0) == 0.0);
    CHECK (Axis::log (-1.0, 100.0).toUnit (10.0) == 0.0);
    CHECK (Axis::linear (0.0, 1.0).toUnit (std::nan ("")) == 0.0);
    CHECK (Axis::frequency().toUnit (std::numeric_limits<double>::infinity()) == 0.0);
    CHECK (std::isfinite (Axis::linear (0.0, 1.0).fromPixel (5.0f, 3.0f, 3.0f)));
    CHECK_FALSE (Axis::linear (2.0, 2.0).isValid());
    CHECK (Axis::frequency().isValid());
}

TEST_CASE ("Plot axis: linear ticks end on a span below the values' precision, or an empty one")
{
    using namespace pns::plot;
    const auto a = linearTicks (Axis::linear (1.0, std::nextafter (1.0, 2.0)), 5);
    CHECK (a.size() <= 7);
    for (size_t i = 1; i < a.size(); ++i) CHECK (a[i].value > a[i - 1].value);   // no stacked repeats
    const auto b = linearTicks (Axis::linear (1.0e16, 1.0e16 + 2.0), 5);
    CHECK (b.size() <= 7);
    CHECK (linearTicks (Axis::linear (3.0, 3.0), 5).empty());
}

TEST_CASE ("Plot axis: the reducer starts afresh after a flush, and drops non-finite points")
{
    using namespace pns::plot;
    std::vector<std::pair<float, double>> out;
    auto emit = [&] (float x, double v, double) { out.push_back ({ x, v }); };
    ColumnReducer r;
    r.add (10.2f, 1.0, 1.0, Reduce::Mean, emit);
    r.add (10.4f, 3.0, 1.0, Reduce::Mean, emit);
    r.flush (Reduce::Mean, emit);
    r.add (10.6f, 7.0, 1.0, Reduce::Mean, emit);              // same pixel column, after the flush
    r.add (10.8f, std::nan (""), 1.0, Reduce::Mean, emit);    // dropped
    r.flush (Reduce::Mean, emit);
    REQUIRE (out.size() == 2);
    CHECK (out[0].second == doctest::Approx (2.0));
    CHECK (out[1].first  == doctest::Approx (10.6f));
    CHECK (out[1].second == doctest::Approx (7.0));
}

TEST_CASE ("Plot axis: a NaN weight counts as untrusted")
{
    using namespace pns::plot;
    std::vector<double> weights;
    ColumnReducer r;
    auto emit = [&] (float, double, double w) { weights.push_back (w); };
    r.add (3.0f, 1.0, std::nan (""), Reduce::Mean, emit);
    r.flush (Reduce::Mean, emit);
    REQUIRE (weights.size() == 1);
    CHECK (weights[0] == 0.0);
}
