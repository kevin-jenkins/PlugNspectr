// The Stereo tab's fractional-octave smoothing (#144): a constant-ratio
// window, bins with no energy left out, and a bin with none around it kept.

#include "doctest.h"
#include "PnsOctaveSmooth.h"

#include <cmath>

namespace
{
constexpr int kBins = 64;
using Smoother = pns::OctaveSmoother<kBins>;

Smoother::Valid allValid() { Smoother::Valid v; v.fill (true); return v; }
} // namespace

TEST_CASE ("octave smoothing: a flat curve stays flat")
{
    Smoother s (1.0 / 6.0);
    Smoother::Curve in, out;
    in.fill (-7.5f);
    s.apply (in, allValid(), out);
    for (float v : out) CHECK (v == doctest::Approx (-7.5f));
}

TEST_CASE ("octave smoothing: the window is bins floor(k/r) to ceil(k*r), r = 2^(octaves/2)")
{
    // One octave: r = sqrt2. Bin 40 averages bins floor(40/1.414) = 28 to
    // ceil(40*1.414) = 57, 30 bins, so a spike at bin 50 shows there, 1/30 of it.
    Smoother s (1.0);
    Smoother::Curve in {}, out;
    in[50] = 30.0f;
    s.apply (in, allValid(), out);
    CHECK (out[40] == doctest::Approx (1.0f));
    CHECK (out[35] == doctest::Approx (30.0f / 27.0f));   // 24..50: the spike is the last bin
    CHECK (out[34] == 0.0f);                              // 24..49: out of its window
    // Bin 0's window is bin 0 alone.
    in = {}; in[1] = 4.0f;
    s.apply (in, allValid(), out);
    CHECK (out[0] == 0.0f);
    CHECK (out[1] == doctest::Approx (4.0f / 3.0f));       // bins 0..2
}

TEST_CASE ("octave smoothing: bins that are not valid are left out of every window")
{
    Smoother s (1.0);
    Smoother::Curve in, out;
    in.fill (1.0f);
    auto valid = allValid();
    for (int k = 30; k < 50; ++k) { valid[(size_t) k] = false; in[(size_t) k] = 100.0f; }
    s.apply (in, valid, out);
    CHECK (out[40] == doctest::Approx (1.0f));   // its valid neighbours only
}

TEST_CASE ("octave smoothing: a bin with no valid bin in its window keeps its own value")
{
    Smoother s (1.0 / 6.0);
    Smoother::Curve in, out;
    for (int k = 0; k < kBins; ++k) in[(size_t) k] = (float) k;
    Smoother::Valid none {};
    s.apply (in, none, out);
    for (int k = 0; k < kBins; ++k) CHECK (out[(size_t) k] == (float) k);
}

TEST_CASE ("octave smoothing: the top window stops at the last bin")
{
    Smoother s (2.0);
    Smoother::Curve in, out;
    in.fill (3.0f);
    s.apply (in, allValid(), out);
    CHECK (out[kBins - 1] == doctest::Approx (3.0f));
}
