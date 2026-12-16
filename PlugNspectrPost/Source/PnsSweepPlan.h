/*
  ==============================================================================
    PnsSweepPlan.h - the exponential sine sweep both plugins agree on
    (kevin-jenkins/biltroy-bench-backlog#60): its constants, its plan for a
    sample rate and length, and its samples. Pre plays it; Post's
    SweepEngine (PnsSweep.h) records and analyses it. Plain C++, no JUCE,
    so Pre includes it from here.

    The sweep runs from kLoHz to a fraction of Nyquist:

        x(t) = sin (2 pi f1 L e^(t/L)),   L = round (f1 T / ln (f2/f1)) / f1

    With f1 L a whole number, the n-th harmonic of the sweep is the sweep
    itself, L ln n earlier: sin (n phi(t)) = sin (phi(t + L ln n)).
  ==============================================================================
*/
#pragma once

#include <algorithm>
#include <cmath>

namespace pns
{
namespace sweep
{
    inline constexpr double kLoHz         = 10.0;   // f1: under the 20 Hz the result starts at
    inline constexpr double kNyquistShare = 0.49;   // f2 as a share of the sample rate
    inline constexpr double kGapSeconds   = 0.5;    // silence after the sweep: the response's tail
    inline constexpr double kFadeSeconds  = 0.005;  // half-cosine fade at the sweep's end (no click)
    inline constexpr double kEdgeOctaves  = 1.0 / 12.0;   // the inverse fades out over this below f2
    inline constexpr double kGridLoHz     = 20.0;
    inline constexpr double kGridHiHz     = 20000.0;
    inline constexpr int    kGridPoints   = 400;    // log-spaced result points
    inline constexpr int    kMaxHarmonic  = 7;      // H2 .. H7
    inline constexpr int    kNumHarmonics = kMaxHarmonic - 1;
    inline constexpr double kRegularise   = 1.0e-8; // of the peak |Pre|², in the inverse
    inline constexpr float  kDefaultLevelDb = -12.0f;   // what Pre plays it at unless set
    // A harmonic is read only this many of its window's frequency steps
    // (1 / window length) above where it starts, n f1. Its window is short
    // (about 35 ms for H3 of a 1 s sweep), and the sweep starts abruptly at
    // f1 (a fade-in would change the harmonics' levels where it fades).
    inline constexpr double kMinWindowCycles = 4.0;

    // The selectable lengths (requested; the plan rounds L, so the sweep
    // itself is a little shorter or longer). `key` is what a project saves.
    struct Length { const char* key; const char* name; double seconds; };
    inline constexpr Length kLengths[] = {
        { "1s", "1 s", 1.0 },
        { "2s", "2 s", 2.0 },
        { "4s", "4 s", 4.0 },
    };
    inline constexpr int kNumLengths = (int) (sizeof (kLengths) / sizeof (kLengths[0]));
    inline constexpr int kDefaultLength = 1;   // 2 s

    // Everything Pre and Post must agree on, for one sample rate and length.
    struct Plan
    {
        bool   valid = false;
        double sampleRate = 0.0;
        double f1 = 0.0, f2 = 0.0;   // Hz
        double L  = 0.0;             // seconds: the sweep's rate constant
        int    sweepSamples = 0, gapSamples = 0, cycleSamples = 0;
        int    fftSize = 0;          // deconvolution length (2^m >= cycle)
    };

    inline int nextPow2 (int n) { int m = 1; while (m < n) m <<= 1; return m; }

    inline Plan planFor (double sampleRate, double seconds)
    {
        Plan p;
        if (sampleRate <= 0.0 || seconds <= 0.0) return p;
        p.sampleRate = sampleRate;
        p.f1 = kLoHz;
        p.f2 = kNyquistShare * sampleRate;
        const double octaves = std::log (p.f2 / p.f1);
        const double cycles  = std::max (1.0, std::round (p.f1 * seconds / octaves));   // f1 L, whole
        p.L = cycles / p.f1;
        p.sweepSamples = (int) std::ceil (p.L * octaves * sampleRate);
        p.gapSamples   = (int) std::ceil (kGapSeconds * sampleRate);
        p.cycleSamples = p.sweepSamples + p.gapSamples;
        p.fftSize      = nextPow2 (p.cycleSamples);
        p.valid = true;
        return p;
    }

    // The sweep's phase at sample n: 2 pi f1 L e^(t/L).
    inline double phase (const Plan& p, int n)
    {
        constexpr double twoPi = 6.283185307179586476925;
        return twoPi * p.f1 * p.L * std::exp (n / p.sampleRate / p.L);
    }

    // Its envelope: 0 outside the sweep, otherwise 1 but for a half-cosine
    // fade over its last kFadeSeconds.
    inline double envelope (const Plan& p, int n)
    {
        if (! p.valid || n < 0 || n >= p.sweepSamples) return 0.0;
        const int fadeN = std::max (1, (int) std::lround (kFadeSeconds * p.sampleRate));
        const int fromEnd = p.sweepSamples - 1 - n;
        if (fromEnd >= fadeN) return 1.0;
        return 0.5 * (1.0 - std::cos (3.14159265358979323846 * fromEnd / fadeN));
    }

    // Sample n of the unit sweep (0 in the gap). Pre plays this, scaled.
    inline double sample (const Plan& p, int n)
    {
        const double e = envelope (p, n);
        return e == 0.0 ? 0.0 : e * std::sin (phase (p, n));
    }

    // Where the n-th harmonic's impulse response lands, in samples (< 0).
    inline double harmonicDelaySamples (const Plan& p, int n) { return -p.L * std::log ((double) n) * p.sampleRate; }

    // The highest frequency a harmonic is read at: kEdgeOctaves under f2,
    // where the inverse's top fade begins.
    inline double harmonicTopHz (const Plan& p) { return p.f2 * std::pow (2.0, -kEdgeOctaves); }
    // The result's frequencies: kGridLoHz up to kGridHiHz, or below the
    // inverse's fade at f2 if that is lower.
    inline double gridHiHz (const Plan& p) { return std::min (kGridHiHz, harmonicTopHz (p)); }
}
} // namespace pns
