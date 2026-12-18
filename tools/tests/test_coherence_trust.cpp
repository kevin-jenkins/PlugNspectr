// Which bins of the EQ Curve are believed: the bright line's bar on a
// pixel column's mean, the verdict's stricter bar on single bins, and no bin
// at all before enough frames.

#include "doctest.h"
#include "helpers.h"
#include "Engines/CoherenceTrust.h"

#include <cmath>
#include <vector>

using namespace scope::coherence;

namespace
{
// 48 kHz and a 480-point FFT: bin k is 100*k Hz.
constexpr JudgeBand kBand { scopetest::kSR, 480, 20000.0 };
} // namespace

TEST_CASE ("coherence trust: no bin is trusted before kMinTrustFrames frames")
{
    const std::vector<float> coh (16, 1.0f);
    CHECK_FALSE (trusted (coh, kMinTrustFrames - 1, 5, 5, 5));
    CHECK (trusted (coh, kMinTrustFrames, 5, 5, 5));
}

TEST_CASE ("coherence trust: a bin past the curve is not trusted")
{
    const std::vector<float> coh (16, 1.0f);
    CHECK_FALSE (trusted (coh, 10, 16, 16, 16));
}

TEST_CASE ("coherence trust: the mean over the column and the bins either side, against kTrustCoh")
{
    // Bin 5 alone is 1.0, but its neighbours pull the mean of 4..6 down.
    std::vector<float> coh (16, 0.0f);
    coh[5] = 1.0f;
    CHECK_FALSE (trusted (coh, 10, 5, 5, 5));              // (0 + 1 + 0) / 3
    coh[4] = 0.5f;
    CHECK (trusted (coh, 10, 5, 5, 5));                    // (0.5 + 1 + 0) / 3 = kTrustCoh
    // A wider column takes its own bins in too.
    CHECK_FALSE (trusted (coh, 10, 5, 2, 8));              // 1.5 / 7
    // At the ends the window stops at the curve: bin 0 reads 0..1, the last
    // bin n-2..n-1. One bin further either way would bring a 0 in.
    const std::vector<float> edge { 0.6f, 0.4f, 0.0f, 0.0f, 0.4f, 0.6f };
    CHECK (trusted (edge, 10, 0, 0, 0));    // (0.6 + 0.4) / 2
    CHECK (trusted (edge, 10, 5, 5, 5));
    CHECK_FALSE (trusted (edge, 10, 1, 1, 1));   // 0..2: (0.6 + 0.4 + 0) / 3
}

TEST_CASE ("coherence trust: the verdict judges a curve from one bin at kJudgeCoh in the band")
{
    std::vector<float> mag (240, 0.0f), coh (240, 0.89f);
    CHECK_FALSE (judged (mag, coh, kBand));                // nothing reaches kJudgeCoh
    coh[0] = 1.0f;
    CHECK_FALSE (judged (mag, coh, kBand));                // DC is never read
    coh[201] = 1.0f;
    CHECK_FALSE (judged (mag, coh, kBand));                // 20.1 kHz: over the top
    coh[200] = kJudgeCoh;
    CHECK (judged (mag, coh, kBand));                      // 20 kHz, the top itself
    CHECK_FALSE (judged (mag, coh, { 0.0, 480, 20000.0 }));
    CHECK_FALSE (judged (mag, coh, { scopetest::kSR, 0, 20000.0 }));
}

TEST_CASE ("coherence trust: under kJudgeLoHz the verdict does not look")
{
    // 4800-point FFT: bin k is 10*k Hz, so bin 2 is 20 Hz and bin 3 is 30 Hz.
    const JudgeBand fine { scopetest::kSR, 4800, 20000.0 };
    std::vector<float> mag (100, 0.0f), coh (100, 0.0f);
    coh[2] = 1.0f;
    CHECK_FALSE (judged (mag, coh, fine));
    coh[3] = 1.0f;
    CHECK (judged (mag, coh, fine));
}

TEST_CASE ("coherence trust: extremes are the biggest boost and cut over the bins judged")
{
    std::vector<float> mag (240, 0.0f), coh (240, 1.0f);
    mag[10] = 6.0f;                      // 1 kHz boost
    mag[50] = -4.0f;                     // 5 kHz cut
    mag[60] = 20.0f; coh[60] = 0.5f;     // louder, but not judged
    mag[230] = -30.0f;                   // past the top
    const auto e = extremes (mag, coh, kBand);
    CHECK (e.hiV == 6.0f);
    CHECK (e.hiF == doctest::Approx (1000.0));
    CHECK (e.loV == -4.0f);
    CHECK (e.loF == doctest::Approx (5000.0));
}

TEST_CASE ("coherence trust: extremes and judged read the same bins, at the band's edges too")
{
    // 4800-point FFT: bin 3 is 30 Hz exactly. kJudgeCoh exactly counts.
    const JudgeBand fine { scopetest::kSR, 4800, 20000.0 };
    std::vector<float> mag (100, 0.0f), coh (100, 0.0f);
    mag[3] = 4.0f; coh[3] = kJudgeCoh;
    CHECK (judged (mag, coh, fine));
    const auto e = extremes (mag, coh, fine);
    CHECK (e.hiV == 4.0f);
    CHECK (e.hiF == doctest::Approx (30.0));
    // Just under the bar, neither reads it.
    coh[3] = std::nextafter (kJudgeCoh, 0.0f);
    CHECK_FALSE (judged (mag, coh, fine));
    CHECK (extremes (mag, coh, fine).hiV < extremes (mag, coh, fine).loV);
}

TEST_CASE ("coherence trust: with no usable band, extremes find nothing, as judged")
{
    std::vector<float> mag (10, 3.0f), coh (10, 1.0f);
    for (const JudgeBand& b : { JudgeBand { 0.0, 480, 20000.0 }, JudgeBand { scopetest::kSR, 0, 20000.0 } })
    {
        CHECK_FALSE (judged (mag, coh, b));
        const auto e = extremes (mag, coh, b);
        CHECK (e.hiV < e.loV);
    }
}

TEST_CASE ("coherence trust: with no bin judged, extremes say so (hiV under loV)")
{
    std::vector<float> mag (240, 3.0f), coh (240, 0.2f);
    const auto e = extremes (mag, coh, kBand);
    CHECK (e.hiV < e.loV);
}
