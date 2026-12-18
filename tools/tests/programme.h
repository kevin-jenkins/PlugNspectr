// A synthetic mix for the delay tests (an EQ that never settles, and a filter's
// low-frequency phase shift), and the render harness's "eq" to put it through.
#pragma once
#include "helpers.h"

#include <array>
#include <cmath>
#include <random>
#include <vector>

namespace scopetest
{
constexpr double kTwoPi = 6.283185307179586476925;

// Music with movement, its energy in the low mids as in a mix: dull
// drum-like hits (decaying low-passed noise) on an uneven grid, a bass line
// and a chord that change with each hit.
inline std::vector<float> programme (int n, unsigned seed, double sr)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> u (-1.0f, 1.0f);
    std::uniform_int_distribution<int> gap ((int) (0.12 * sr), (int) (0.4 * sr));
    std::vector<float> x ((size_t) n);
    int next = 0;
    double env = 0.0, lp = 0.0, lpCoef = 0.1;
    std::array<double, 4> ph {}, hz { 55.0, 220.0, 277.0, 330.0 };
    const double decay = std::exp (-1.0 / (0.08 * sr));
    for (int i = 0; i < n; ++i)
    {
        if (i == next)
        {
            env = 0.5 + 0.5 * std::abs (u (rng));
            lpCoef = 1.0 - std::exp (-kTwoPi * (300.0 + 1500.0 * std::abs (u (rng))) / sr);
            const double root = 196.0 * std::pow (2.0, std::floor (std::abs (u (rng)) * 12.0) / 12.0);
            hz = { root * 0.5, root, root * 1.25, root * 1.5 };
            next = i + gap (rng);
        }
        env *= decay;
        lp += lpCoef * (u (rng) - lp);
        double tones = 0.0;
        for (size_t k = 0; k < hz.size(); ++k)
        {
            ph[k] += kTwoPi * hz[k] / sr;
            tones += 0.12 * std::sin (ph[k]);
        }
        x[(size_t) i] = (float) (0.4 * env * lp + (0.3 + 0.7 * env) * tones);
    }
    return x;
}

// The render harness's "eq": +5 dB shelf at 6 kHz, -4 dB bell at 350 Hz;
// optionally a 12 dB/oct high-pass at 80 Hz too, which scatters the delay
// estimates evenly over a few tenths of a millisecond.
inline std::vector<float> eq (const std::vector<float>& x, double sr, bool highPass = false)
{
    auto shelf = Biquad::highShelf (sr, 6000.0, 5.0);
    auto bell  = Biquad::peak (sr, 350.0, 1.0, -4.0);
    auto hp    = Biquad::highPass (sr, 80.0, 0.7071);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i)
    {
        const float v = bell.process (shelf.process (x[i]));
        y[i] = highPass ? hp.process (v) : v;
    }
    return y;
}
}
