// The analysis FFTs spread over blocks, not piled into one.
#include "doctest.h"
#include "helpers.h"
#include "Engines/Null.h"
#include "Dsp/PairFft.h"
#include "Engines/StereoImage.h"
#include "Engines/ToneSpectrum.h"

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

TEST_CASE ("FFT spread: two real frames through one staged complex FFT match their own real FFTs")
{
    for (int order : { 11, 13 })
    {
        CAPTURE (order);
        const int n = 1 << order;
        const auto a = noise (n, 1), b = noise (n, 2, 0.1f);
        scope::StagedPairFft pair (order);
        for (int i = 0; i < n; ++i) pair.input()[i] = scope::Cf (a[(size_t) i], b[(size_t) i]);
        pair.start();
        int steps = 0;
        while (! pair.step()) ++steps;
        CHECK (steps + 1 == scope::StagedPairFft::kStages);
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
            scope::unpackPair (pair.result(), n, k, ar, ai, br, bi);
            peak  = std::max ({ peak, std::hypot ((double) ra[(size_t) (2 * k)], (double) ra[(size_t) (2 * k + 1)]),
                                      std::hypot ((double) rb[(size_t) (2 * k)], (double) rb[(size_t) (2 * k + 1)]) });
            worst = std::max ({ worst, std::hypot (ar - ra[(size_t) (2 * k)], ai - ra[(size_t) (2 * k + 1)]),
                                       std::hypot (br - rb[(size_t) (2 * k)], bi - rb[(size_t) (2 * k + 1)]) });
        }
        CHECK (worst < 1.0e-5 * peak);   // float rounding, nothing more
    }
}

TEST_CASE ("FFT spread: Null transforms at most a quarter frame in a small block, and still keeps up")
{
    for (int blk : { 64, 256, 512 })
    {
        CAPTURE (blk);
        scope::NullEngine e; e.prepare (scopetest::kSR);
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
        CHECK (most <= scope::NullEngine::kFftSize / 4);
        scope::NullEngine::Result r; e.getResult (r);
        // Every frame but the last one, still in flight: 2 s at a 4096 hop.
        CHECK (r.frames >= (int) (x.size() - scope::NullEngine::kFftSize) / scope::NullEngine::kHop);
        CHECK (r.gain == doctest::Approx (0.5).epsilon (1e-5));
    }
}

TEST_CASE ("FFT spread: Stereo transforms at most a frame's worth per block across both sides, and keeps up")
{
    for (int blk : { 64, 256, 512 })
    {
        CAPTURE (blk);
        scope::StereoImage st;
        const int total = 48000;
        const auto l = noise (total, 4), r = noise (total, 5);
        long long most = 0;
        for (int i = 0; i + blk <= total; i += blk)
        {
            const long long before = st.transformPointsForTest();
            st.push (scope::StereoImage::Pre,  l.data() + i, r.data() + i, blk);
            st.push (scope::StereoImage::Post, r.data() + i, l.data() + i, blk);
            most = std::max (most, st.transformPointsForTest() - before);
        }
        // One transform's worth for both sides together; before, two whole
        // ones (a side's frames fill in the same block).
        CHECK (most <= scope::StereoImage::kSize);
        // Every frame but the last one, still in flight.
        const int pushed = total / blk * blk;
        CHECK (st.framesPublishedForTest() >= pushed / scope::StereoImage::kSize - 1);
    }
}

TEST_CASE ("FFT spread: a plugin that leaves the stereo image alone reads the same before and after, every block")
{
    // Width that changes over time, so a Pre and a Post read from different
    // moments would differ.
    const int total = 48000 * 2;
    auto l = noise (total, 8), r = noise (total, 9);
    for (int i = 0; i < total; ++i)
        if ((i / 4800) % 2 == 0) r[(size_t) i] = 0.9f * l[(size_t) i] + 0.1f * r[(size_t) i];
    for (int blk : { 64, 256, 1024 })
    {
        CAPTURE (blk);
        scope::StereoImage st;
        int reads = 0, differ = 0;
        for (int i = 0; i + blk <= total; i += blk)
        {
            st.push (scope::StereoImage::Post, l.data() + i, r.data() + i, blk);
            st.push (scope::StereoImage::Pre,  l.data() + i, r.data() + i, blk);
            scope::StereoImage::Result res;
            st.read (res);
            ++reads;
            bool same = res.bbWidthPre == res.bbWidthPost && res.bbCorrPre == res.bbCorrPost
                     && res.monoLossPre == res.monoLossPost;
            for (int k = 0; k < scope::StereoImage::kBins; ++k)
                same = same && res.widthPre[(size_t) k] == res.widthPost[(size_t) k]
                            && res.corrPre[(size_t) k]  == res.corrPost[(size_t) k];
            if (! same) ++differ;
        }
        CHECK (differ == 0);
        CHECK (st.framesPublishedForTest() > 10);
    }
}

TEST_CASE ("FFT spread: the Tone spectra transform at most a frame's worth per block across all three, and keep up")
{
    for (int blk : { 64, 256, 512 })
    {
        CAPTURE (blk);
        scope::ToneSpectrum tone (0);
        const int total = 48000;
        const auto pre = noise (total, 6), post = noise (total, 7);
        long long most = 0;
        for (int i = 0; i + blk <= total; i += blk)
        {
            const long long before = tone.transformPointsForTest();
            tone.push (scope::ToneSpectrum::Post,   post.data() + i, blk, false);
            tone.push (scope::ToneSpectrum::Pre,    pre.data()  + i, blk, false);
            tone.push (scope::ToneSpectrum::PreRef, pre.data()  + i, blk, false);
            most = std::max (most, tone.transformPointsForTest() - before);
        }
        // Half what the three whole transforms cost in the block their frames
        // filled, before.
        CHECK (most <= 3 * scope::ToneSpectrum::kSize / 2);
        scope::ToneSpectrum::Spectrum a {}, b {}, c {};
        tone.read (a, b, c);
        CHECK (*std::max_element (a.begin(), a.end()) > 0.0f);   // Pre publishes
        CHECK (*std::max_element (b.begin(), b.end()) > 0.0f);   // and Post
    }
}

TEST_CASE ("FFT spread: a plugin that changes nothing reads the same Tone spectrum before and after, every block")
{
    const int total = 48000;
    auto x = noise (total, 10);
    for (int i = 0; i < total; ++i) x[(size_t) i] *= (i / 3000) % 2 == 0 ? 1.0f : 0.01f;   // bursts
    for (int blk : { 64, 256, 1024 })
    {
        CAPTURE (blk);
        scope::ToneSpectrum tone (0);
        tone.setChannel (1);   // off L+R, and a change: the frames start over
        int differ = 0, published = 0;
        for (int i = 0; i + blk <= total; i += blk)
        {
            tone.setChannel (1);
            tone.push (scope::ToneSpectrum::Post,   x.data() + i, blk, false);
            tone.push (scope::ToneSpectrum::Pre,    x.data() + i, blk, false);
            tone.push (scope::ToneSpectrum::PreRef, x.data() + i, blk, false);
            scope::ToneSpectrum::Spectrum a {}, b {}, c {};
            tone.read (a, b, c);
            if (a != b || a != c) ++differ;
            if (*std::max_element (b.begin(), b.end()) > 0.0f) ++published;
        }
        CHECK (differ == 0);
        CHECK (published > 0);
    }
}
