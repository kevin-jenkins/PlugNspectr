/*
  ==============================================================================
    PnsFft.h  —  the FFT behind the Harmonics, sweep and delay measurements.
    Free of JUCE so the unit tests can call it directly.
  ==============================================================================
*/

#pragma once

#include <cmath>
#include <utility>
#include <vector>

namespace pns::analysis
{
    // In-place iterative radix-2 complex FFT, double precision. n = 2^m.
    // Allocates its twiddle tables: not for the audio thread.
    inline void fftInPlace (std::vector<double>& re, std::vector<double>& im)
    {
        const size_t n = re.size();
        for (size_t i = 1, j = 0; i < n; ++i)
        {
            size_t bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) { std::swap (re[i], re[j]); std::swap (im[i], im[j]); }
        }
        constexpr double pi = 3.14159265358979323846;
        std::vector<double> wr, wi;
        for (size_t len = 2; len <= n; len <<= 1)
        {
            // Twiddles from cos/sin directly (not by recurrence) so the
            // rounding error stays at double epsilon for any N. One table per
            // stage, then one pass over the array, so a large N stays in cache.
            const double ang = -2.0 * pi / (double) len;
            const size_t half = len >> 1;
            wr.resize (half);
            wi.resize (half);
            for (size_t k = 0; k < half; ++k)
            {
                wr[k] = std::cos (ang * (double) k);
                wi[k] = std::sin (ang * (double) k);
            }
            for (size_t s = 0; s < n; s += len)
                for (size_t k = 0; k < half; ++k)
                {
                    const size_t a = s + k, b = a + half;
                    const double xr = re[b] * wr[k] - im[b] * wi[k];
                    const double xi = re[b] * wi[k] + im[b] * wr[k];
                    re[b] = re[a] - xr;  im[b] = im[a] - xi;
                    re[a] += xr;         im[a] += xi;
                }
        }
    }
}
