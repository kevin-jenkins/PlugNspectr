// Spectrum bins onto pixel columns: power-averaged per column, the
// band's ends kept, a point per column the bins reach.

#include "doctest.h"
#include "Dsp/PowerColumns.h"

#include <cmath>
#include <vector>

namespace
{
// Bin k at 10*k Hz; a column per 100 Hz.
constexpr double kBinHz = 10.0;
auto per100 = [] (double f) { return (int) std::floor (f / 100.0); };
} // namespace

TEST_CASE ("power columns: bins in a column are averaged as power, not dB")
{
    std::vector<float> db (30, -100.0f);
    db[10] = 0.0f;            // 100 Hz, column 1, with nine bins at -100
    const auto cols = scope::powerColumns (db, kBinHz, 0.0, 1.0e9, per100);
    REQUIRE (cols.size() == 3);
    CHECK (cols[0].column == 0);
    CHECK (cols[1].column == 1);
    // (1 + 9e-10) / 10 in power: -10 dB, where a dB mean would read -90.
    CHECK (cols[1].db == doctest::Approx (-10.0f).epsilon (1.0e-4));
    CHECK (cols[0].db == doctest::Approx (-100.0f));
}

TEST_CASE ("power columns: DC is never read, and the band's ends are kept")
{
    std::vector<float> db (100, -20.0f);
    db[0] = 50.0f;
    const auto all = scope::powerColumns (db, kBinHz, 0.0, 1.0e9, per100);
    CHECK (all.front().db == doctest::Approx (-20.0f));   // bin 0 left out
    const auto band = scope::powerColumns (db, kBinHz, 200.0, 500.0, per100);
    REQUIRE (band.size() == 4);   // 200..299, 300..399, 400..499, 500
    CHECK (band.front().column == 2);
    CHECK (band.back().column == 5);
}

TEST_CASE ("power columns: columns the bins skip make no point")
{
    // Wide columns at the top, bins wider than columns at the bottom: the
    // log axis's two ends. Only the columns a bin lands in appear.
    std::vector<float> db (5, 0.0f);
    const auto cols = scope::powerColumns (db, 100.0, 0.0, 1.0e9, [] (double f) { return (int) (f / 25.0); });
    REQUIRE (cols.size() == 4);
    CHECK (cols[0].column == 4);
    CHECK (cols[1].column == 8);
    CHECK (cols[3].column == 16);
}

TEST_CASE ("power columns: nothing in the band, nothing out")
{
    CHECK (scope::powerColumns ({}, kBinHz, 0.0, 1.0e9, per100).empty());
    CHECK (scope::powerColumns (std::vector<float> (10, 0.0f), kBinHz, 500.0, 1.0e9, per100).empty());
}

TEST_CASE ("power columns: a column of total silence reads the floor, not minus infinity")
{
    std::vector<float> db (20, -1000.0f);
    const auto cols = scope::powerColumns (db, kBinHz, 0.0, 1.0e9, per100);
    REQUIRE_FALSE (cols.empty());
    CHECK (cols[0].db == doctest::Approx (-300.0f));
}
