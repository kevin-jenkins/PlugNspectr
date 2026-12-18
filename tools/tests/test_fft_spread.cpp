// The analysis FFTs spread over blocks, not piled into one
// (kevin-jenkins/biltroy-bench-backlog#163).
#include "doctest.h"
#include "PnsNull.h"
#include "PnsPairFft.h"
#include "PnsStereoImage.h"
#include "PnsToneSpectrum.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

namespace
{
std::vector<float> noise (int n, unsigned seed, float amp = 0.25f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-amp, amp);
    std::vector<float> v ((size_t) n);
    for (auto& s : v) s = d (rng);
    return v;
}
} // namespace

TEST_CASE ("FFT spread: two real frames through one staged complex FFT match their own real FFTs (#163)")
{
    for (int order : { 11, 13 })
    {
        CAPTURE (order);
        const int n = 1 << order;
        const auto a = noise (n, 1), b = noise (n, 2, 0.1f);
        pns::StagedPairFft pair (order);
        for (int i = 0; i < n; ++i) pair.input()[i] = pns::Cf (a[(size_t) i], b[(size_t) i]);
        pair.start();
        int steps = 0;
        while (! pair.step()) ++steps;
        CHECK (steps + 1 == pns::StagedPairFft::kStages);
        CHECK (pair.stagesLeft() == 0);

        juce::dsp::FFT fft (order);
        std::vector<float> ra ((size_t) (2 * n), 0.0f), rb ((size_t) (2 * n), 0.0f);
        std::copy (a.begin(), a.end(), ra.begin());
        std::copy (b.begin(), b.end(), rb.begin());
        fft.performRealOnlyForwardTransform (ra.data(), true);
        fft.performRealOnlyForwardTransform (rb.data(), true);

        double peak = 0.0, worst = 0.0;
        for (int k = 0; k <= n / 2; ++k)
        {
            double ar, ai, br, bi;
            pns::unpackPair (pair.result(), n, k, ar, ai, br, bi);
            peak  = std::max ({ peak, std::hypot ((double) ra[(size_t) (2 * k)], (double) ra[(size_t) (2 * k + 1)]),
                                      std::hypot ((double) rb[(size_t) (2 * k)], (double) rb[(size_t) (2 * k + 1)]) });
            worst = std::max ({ worst, std::hypot (ar - ra[(size_t) (2 * k)], ai - ra[(size_t) (2 * k + 1)]),
                                       std::hypot (br - rb[(size_t) (2 * k)], bi - rb[(size_t) (2 * k + 1)]) });
        }
        CHECK (worst < 1.0e-5 * peak);   // float rounding, nothing more
    }
}

TEST_CASE ("FFT spread: Null transforms at most a quarter frame in a small block, and still keeps up (#163)")
{
    for (int blk : { 64, 256, 512 })
    {
        CAPTURE (blk);
        pns::NullEngine e; e.prepare (48000.0);
        const auto x = noise (48000 * 2, 3);
        std::vector<float> y (x.size());
        for (size_t i = 0; i < x.size(); ++i) y[i] = 0.5f * x[i];
        long long most = 0;
        for (size_t i = 0; i + (size_t) blk <= x.size(); i += (size_t) blk)
        {
            const long long before = e.transformPointsForTest();
            e.push (x.data() + i, y.data() + i, blk, 0, true, nullptr);
            most = std::max (most, e.transformPointsForTest() - before);
        }
        CHECK (most <= pns::NullEngine::kFftSize / 4);
        pns::NullEngine::Result r; e.getResult (r);
        // Every frame but the last one, still in flight: 2 s at a 4096 hop.
        CHECK (r.frames >= (int) (x.size() - pns::NullEngine::kFftSize) / pns::NullEngine::kHop);
        CHECK (r.gain == doctest::Approx (0.5).epsilon (1e-5));
    }
}

TEST_CASE ("FFT spread: Stereo transforms at most one frame per block, one FFT for both channels of a side (#163)")
{
    pns::StereoImage st;
    const int blk = 256, total = 48000;
    const auto l = noise (total, 4), r = noise (total, 5);
    int most = 0;
    for (int i = 0; i + blk <= total; i += blk)
    {
        const int before = st.fftsForTest();
        st.push (pns::StereoImage::Pre,  l.data() + i, r.data() + i, blk);
        st.push (pns::StereoImage::Post, r.data() + i, l.data() + i, blk);
        most = std::max (most, st.fftsForTest() - before);
    }
    CHECK (most <= 1);
    // A transform a frame a side: 2 x (total / 2048), less Pre's first.
    const int pushed = total / blk * blk;
    CHECK (st.fftsForTest() <= 2 * (pushed / pns::StereoImage::kSize));
    CHECK (st.framesPublishedForTest() == pushed / pns::StereoImage::kSize);
}

TEST_CASE ("FFT spread: the Tone spectra transform at most one frame per block (#163)")
{
    pns::ToneSpectrum tone (0);
    const int blk = 256, total = 48000;
    const auto pre = noise (total, 6), post = noise (total, 7);
    int most = 0;
    for (int i = 0; i + blk <= total; i += blk)
    {
        const int before = tone.fftsForTest();
        tone.push (pns::ToneSpectrum::Post,   post.data() + i, blk, false);
        tone.push (pns::ToneSpectrum::Pre,    pre.data()  + i, blk, false);
        tone.push (pns::ToneSpectrum::PreRef, pre.data()  + i, blk, false);
        most = std::max (most, tone.fftsForTest() - before);
    }
    CHECK (most <= 1);
    pns::ToneSpectrum::Spectrum a {}, b {}, c {};
    tone.read (a, b, c);
    CHECK (*std::max_element (a.begin(), a.end()) > 0.0f);   // Pre still publishes
    CHECK (*std::max_element (b.begin(), b.end()) > 0.0f);   // and Post
}
