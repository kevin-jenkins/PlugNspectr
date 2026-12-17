/*
  ==============================================================================
    PnsPhaseDelay.h
    The EQ Curve's phase and group delay from a measured transfer function's
    raw phase.

    A pure Pre-to-Post delay of L samples is a linear phase ramp
    (-2*pi*k*L/N). phaseAndGroupDelay de-rotates it, so the phase and group
    delay drawn are the plugin's own, with the bulk delay reported apart.
    Group delay is the central difference of the unwrapped phase, in ms.

    No allocation beyond the result; no JUCE.
  ==============================================================================
*/

#pragma once
#include <cmath>
#include <optional>
#include <vector>

namespace pns::phase
{

struct PhaseAndDelay
{
    std::vector<float> phaseDeg;   // per bin, wrapped to [-180, 180]
    std::vector<float> groupMs;    // per bin
};

// The bins of an fftSize-point FFT at sampleRate, with `latency` samples of
// bulk delay left in them. Fewer than 3 bins: nothing (no slope to read).
inline std::optional<PhaseAndDelay> phaseAndGroupDelay (const std::vector<float>& phaseRad, int latency,
                                                        int fftSize, double sampleRate)
{
    const int N = fftSize, L = latency;
    const int kBins = (int) phaseRad.size();
    if (kBins < 3) return std::nullopt;
    const double pi = 3.14159265358979323846;
    auto wrap = [&] (double a) { while (a >  pi) a -= 2.0 * pi;
                                 while (a < -pi) a += 2.0 * pi; return a; };

    std::vector<double> cph ((size_t) kBins);   // own phase, wrapped
    for (size_t k = 0; k < (size_t) kBins; ++k)
        cph[k] = wrap (phaseRad[k] + 2.0 * pi * (double) k * L / N);

    PhaseAndDelay out;
    out.phaseDeg.resize ((size_t) kBins);
    out.groupMs .resize ((size_t) kBins);
    for (size_t k = 0; k < (size_t) kBins; ++k)
        out.phaseDeg[k] = (float) (cph[k] * 180.0 / pi);

    std::vector<double> uw ((size_t) kBins);   // unwrapped
    double off = 0.0, prev = cph[0];
    uw[0] = cph[0];
    for (size_t k = 1; k < (size_t) kBins; ++k)
    {
        const double d = cph[k] - prev;
        if      (d >  pi) off -= 2.0 * pi;
        else if (d < -pi) off += 2.0 * pi;
        prev  = cph[k];
        uw[k] = cph[k] + off;
    }

    const double df = sampleRate / N;
    for (int k = 0; k < kBins; ++k)
    {
        const int k0 = k - 1 > 0 ? k - 1 : 0, k1 = k + 1 < kBins - 1 ? k + 1 : kBins - 1;
        const double slope = (uw[(size_t) k1] - uw[(size_t) k0]) / (2.0 * pi * df * (k1 - k0));
        out.groupMs[(size_t) k] = (float) (-slope * 1000.0);
    }
    return out;
}

} // namespace pns::phase
