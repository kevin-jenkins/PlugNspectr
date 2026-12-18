/*
  ==============================================================================
    CoherenceTrust.h
    Which bins of the EQ Curve's measurement are believed, from their
    coherence.

    Two bars. A stretch of the curve is trusted, drawn bright and read by the
    cursor, at kTrustCoh. The verdict and Store judge a curve only from bins
    at kJudgeCoh, in the judged band: a single noisy bin at 0.6 can still
    read 10 dB off, and one is enough to hijack a "biggest boost". Coherence
    from fewer than kMinTrustFrames frames means nothing (one frame reads
    exactly 1 in every bin), so no bin is trusted before then.

    Pure functions over the bins; no JUCE.
  ==============================================================================
*/

#pragma once
#include <algorithm>
#include <cstddef>
#include <vector>

namespace scope::coherence
{

inline constexpr float  kTrustCoh = 0.5f;
inline constexpr float  kJudgeCoh = 0.9f;
inline constexpr int    kMinTrustFrames = 4;
inline constexpr double kJudgeLoHz = 30.0;   // the verdict reads from here up

// The band the verdict reads: an fftSize-point FFT's bins from kJudgeLoHz
// to topHz.
struct JudgeBand { double sampleRate; int fftSize; double topHz; };

// Biggest boost and cut over the bins the verdict reads. hiV < loV when
// there is none.
struct Extremes { float hiV = -1.0e9f, loV = 1.0e9f; double hiF = 0.0, loF = 0.0; };

// The one test the verdict, Store and the extremes share: bin k (k >= 1)
// of a curve, in the band at kJudgeCoh or more. Its frequency in f.
inline bool judgedBin (const std::vector<float>& coh, size_t k, const JudgeBand& b, double& f)
{
    f = (double) k * b.sampleRate / b.fftSize;
    return f >= kJudgeLoHz && f <= b.topHz && coh[k] >= kJudgeCoh;
}

inline bool validBand (const JudgeBand& b) { return b.sampleRate > 0.0 && b.fftSize > 0; }

inline Extremes extremes (const std::vector<float>& magDb, const std::vector<float>& coh, const JudgeBand& b)
{
    Extremes e;
    if (! validBand (b)) return e;
    for (size_t k = 1; k < magDb.size() && k < coh.size(); ++k)
    {
        double f;
        if (! judgedBin (coh, k, b, f)) continue;
        const float v = magDb[k];
        if (v > e.hiV) { e.hiV = v; e.hiF = f; }
        if (v < e.loV) { e.loV = v; e.loF = f; }
    }
    return e;
}

// A curve the verdict can judge: what extremes would find a bin in.
inline bool judged (const std::vector<float>& magDb, const std::vector<float>& coh, const JudgeBand& b)
{
    if (! validBand (b)) return false;
    double f;
    for (size_t k = 1; k < magDb.size() && k < coh.size(); ++k)
        if (judgedBin (coh, k, b, f)) return true;
    return false;
}

// Bin k as the bright line there is trusted: the mean coherence over the
// bins lo..hi a pixel column covers, with the bin either side of k (which
// the delay's slope reads), at least kTrustCoh.
inline bool trusted (const std::vector<float>& coh, int frames, size_t k, size_t lo, size_t hi)
{
    if (frames < kMinTrustFrames || k >= coh.size()) return false;
    lo = std::min ({ lo, k, k > 0 ? k - 1 : k });
    hi = std::min (coh.size() - 1, std::max ({ hi, k, k + 1 }));
    double sum = 0.0;
    for (size_t b = lo; b <= hi; ++b) sum += coh[b];
    return sum / (double) (hi - lo + 1) >= kTrustCoh;
}

} // namespace scope::coherence
