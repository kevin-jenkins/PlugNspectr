// Shared constants + tiny numeric helpers for the PlugNspectr unit tests.
#pragma once
#include <cmath>
#include <complex>

namespace pnst
{
constexpr double kSR  = 48000.0;   // sample rate used across the suite
constexpr int    kBlk = 4800;      // 0.1 s injection block (matches the harness)
// How long a test waits for a background worker (the EQ or THD+N thread).
// Only a guard against a hang: a low-priority thread on a machine busy with
// other builds can go seconds without running, so this is generous.
constexpr int    kWorkerWaitMs = 60000;

// FFT bin index for a frequency, given an FFT size.
inline int binAt (double f, int fftSize)
{
    return (int) std::lround (f * (double) fftSize / kSR);
}

inline double radToDeg (double r) { return r * 180.0 / 3.14159265358979323846; }

// RBJ cookbook biquad (peaking, high shelf, low- or high-pass), double precision, with its
// exact response: the "plugin under test" for the EQ and sweep tests.
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

    static Biquad peak (double sr, double f0, double q, double gainDb)
    {
        constexpr double pi = 3.14159265358979323846;
        const double A = std::pow (10.0, gainDb / 40.0), w = 2.0 * pi * f0 / sr;
        const double al = std::sin (w) / (2.0 * q), a0 = 1.0 + al / A;
        Biquad b;
        b.b0 = (1.0 + al * A) / a0; b.b1 = -2.0 * std::cos (w) / a0; b.b2 = (1.0 - al * A) / a0;
        b.a1 = -2.0 * std::cos (w) / a0; b.a2 = (1.0 - al / A) / a0;
        return b;
    }
    static Biquad lowPass (double sr, double f0, double q)
    {
        constexpr double pi = 3.14159265358979323846;
        const double w = 2.0 * pi * f0 / sr, cw = std::cos (w), al = std::sin (w) / (2.0 * q), a0 = 1.0 + al;
        Biquad b;
        b.b0 = (1.0 - cw) / 2.0 / a0; b.b1 = (1.0 - cw) / a0; b.b2 = b.b0;
        b.a1 = -2.0 * cw / a0; b.a2 = (1.0 - al) / a0;
        return b;
    }
    static Biquad highPass (double sr, double f0, double q)
    {
        constexpr double pi = 3.14159265358979323846;
        const double w = 2.0 * pi * f0 / sr, cw = std::cos (w), al = std::sin (w) / (2.0 * q), a0 = 1.0 + al;
        Biquad b;
        b.b0 = (1.0 + cw) / 2.0 / a0; b.b1 = -(1.0 + cw) / a0; b.b2 = b.b0;
        b.a1 = -2.0 * cw / a0; b.a2 = (1.0 - al) / a0;
        return b;
    }
    static Biquad highShelf (double sr, double f0, double gainDb)   // shelf slope S = 1
    {
        constexpr double pi = 3.14159265358979323846;
        const double A = std::pow (10.0, gainDb / 40.0), w = 2.0 * pi * f0 / sr;
        const double cw = std::cos (w), al = std::sin (w) / 2.0 * std::sqrt (2.0);
        const double sA = 2.0 * std::sqrt (A) * al;
        const double a0 = (A + 1) - (A - 1) * cw + sA;
        Biquad b;
        b.b0 =  A * ((A + 1) + (A - 1) * cw + sA) / a0;
        b.b1 = -2 * A * ((A - 1) + (A + 1) * cw) / a0;
        b.b2 =  A * ((A + 1) + (A - 1) * cw - sA) / a0;
        b.a1 =  2 * ((A - 1) - (A + 1) * cw) / a0;
        b.a2 =  ((A + 1) - (A - 1) * cw - sA) / a0;
        return b;
    }
    double process (double x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
    float process (float x) { return (float) process ((double) x); }
    std::complex<double> response (double f, double sr) const
    {
        const auto z = std::polar (1.0, -2.0 * 3.14159265358979323846 * f / sr);
        return (b0 + b1 * z + b2 * z * z) / (1.0 + a1 * z + a2 * z * z);
    }
    double magDb (double f, double sr) const { return 20.0 * std::log10 (std::abs (response (f, sr))); }
};
} // namespace pnst
