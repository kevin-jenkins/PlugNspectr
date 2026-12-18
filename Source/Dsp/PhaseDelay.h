/*
  ==============================================================================
    PhaseDelay.h
    The EQ Curve's phase and group delay from a measured transfer function's
    raw phase, in three stages:

    1. ownPhase: a pure Pre-to-Post delay of L samples is a linear phase
       ramp (-2*pi*k*L/N); de-rotating it leaves the plugin's own phase,
       wrapped, with the bulk delay reported apart.
    2. unwrap: the phase made continuous across the +-pi wraps.
    3. groupDelayMs: minus the slope of the unwrapped phase, a central
       difference (one-sided at the two ends), in ms.

    Scratch vectors are allocated per call.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <cmath>
#include <vector>

namespace scope::phase
{

inline constexpr double kPi = juce::MathConstants<double>::pi;

inline double wrap (double a)
{
    while (a >  kPi) a -= 2.0 * kPi;
    while (a < -kPi) a += 2.0 * kPi;
    return a;
}

// Bin k's phase with `latency` samples of delay taken out, wrapped.
inline std::vector<double> ownPhase (const std::vector<float>& phaseRad, int latency, int fftSize)
{
    const int N = fftSize, L = latency;
    std::vector<double> cph (phaseRad.size());
    for (size_t k = 0; k < phaseRad.size(); ++k)
        cph[k] = wrap (phaseRad[k] + 2.0 * kPi * (double) k * L / N);
    return cph;
}

inline std::vector<double> unwrap (const std::vector<double>& wrapped)
{
    std::vector<double> uw (wrapped.size());
    if (wrapped.empty()) return uw;
    double off = 0.0, prev = wrapped[0];
    uw[0] = wrapped[0];
    for (size_t k = 1; k < wrapped.size(); ++k)
    {
        const double d = wrapped[k] - prev;
        if      (d >  kPi) off -= 2.0 * kPi;
        else if (d < -kPi) off += 2.0 * kPi;
        prev  = wrapped[k];
        uw[k] = wrapped[k] + off;
    }
    return uw;
}

// Minus the phase's slope per bin, in ms, bins df Hz apart. Under 2 bins
// there is no slope: 0.
inline void groupDelayMs (const std::vector<double>& uw, double df, std::vector<float>& out)
{
    const int kBins = (int) uw.size();
    if (kBins < 2) { out.assign (uw.size(), 0.0f); return; }
    out.resize (uw.size());
    for (int k = 0; k < kBins; ++k)
    {
        const int k0 = k - 1 > 0 ? k - 1 : 0, k1 = k + 1 < kBins - 1 ? k + 1 : kBins - 1;
        const double slope = (uw[(size_t) k1] - uw[(size_t) k0]) / (2.0 * kPi * df * (k1 - k0));
        out[(size_t) k] = (float) (-slope * 1000.0);
    }
}

// The bins of an fftSize-point FFT at sampleRate, with `latency` samples of
// bulk delay left in them, into phaseDeg and groupMs (resized in place).
// Under 3 bins there is no slope to read: both are left as they were, and
// false comes back.
inline bool phaseAndGroupDelay (const std::vector<float>& phaseRad, int latency, int fftSize, double sampleRate,
                                std::vector<float>& phaseDeg, std::vector<float>& groupMs)
{
    if (phaseRad.size() < 3) return false;
    const auto cph = ownPhase (phaseRad, latency, fftSize);
    phaseDeg.resize (cph.size());
    for (size_t k = 0; k < cph.size(); ++k)
        phaseDeg[k] = (float) (cph[k] * 180.0 / kPi);
    groupDelayMs (unwrap (cph), sampleRate / fftSize, groupMs);
    return true;
}

} // namespace scope::phase
