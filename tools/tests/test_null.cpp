// Null (difference) measurement: kevin-jenkins/biltroy-bench-backlog#51.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsNull.h"

#include <complex>
#include <random>

namespace
{
constexpr double kSr = 48000.0;

std::vector<float> noise (int n, unsigned seed, float amp = 0.25f)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-amp, amp);
    std::vector<float> v ((size_t) n);
    for (auto& s : v) s = d (rng);
    return v;
}

// RBJ peaking EQ.
struct Bell
{
    double b0, b1, b2, a1, a2;
    Bell (double f0, double q, double gainDb, double sr)
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = 2.0 * juce::MathConstants<double>::pi * f0 / sr;
        const double al = std::sin (w) / (2.0 * q), a0 = 1.0 + al / A;
        b0 = (1.0 + al * A) / a0; b1 = -2.0 * std::cos (w) / a0; b2 = (1.0 - al * A) / a0;
        a1 = -2.0 * std::cos (w) / a0; a2 = (1.0 - al / A) / a0;
    }
    std::vector<float> run (const std::vector<float>& x) const
    {
        std::vector<float> y (x.size());
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (size_t i = 0; i < x.size(); ++i)
        {
            const double o = b0 * x[i] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x[i]; y2 = y1; y1 = o; y[i] = (float) o;
        }
        return y;
    }
    std::complex<double> at (double f, double sr) const
    {
        const auto z1 = std::polar (1.0, -2.0 * juce::MathConstants<double>::pi * f / sr), z2 = z1 * z1;
        return (b0 + b1 * z1 + b2 * z2) / (1.0 + a1 * z1 + a2 * z2);
    }
};

void feed (pns::NullEngine& e, const std::vector<float>& pre, const std::vector<float>& post,
           int lag = 0, std::vector<float>* diff = nullptr)
{
    constexpr int blk = 512;
    if (diff) diff->assign (post.size(), 0.0f);
    for (size_t i = 0; i + blk <= pre.size(); i += blk)
        e.push (pre.data() + i, post.data() + i, blk, lag, diff ? diff->data() + i : nullptr);
}

float binDb (const std::vector<float>& v, double hz)
{
    return v[(size_t) std::lround (hz * pns::NullEngine::kFftSize / kSr)];
}
} // namespace

TEST_CASE ("Null: identical Pre and Post null below -90 dB")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000 * 2, 1);
    std::vector<float> diff;
    feed (e, x, x, 0, &diff);

    pns::NullEngine::Result r; e.getResult (r);
    REQUIRE (r.frames > 10);
    CHECK (r.gain == doctest::Approx (1.0).epsilon (1e-9));
    CHECK (r.nullDepthDb < -90.0);
    CHECK (r.residualDbfs < -90.0);
    for (double hz : { 50.0, 1000.0, 10000.0, 19000.0 })
        CHECK (binDb (r.relativeDb, hz) < -90.0f);
    float diffMax = 0.0f;
    for (float d : diff) diffMax = juce::jmax (diffMax, std::abs (d));
    CHECK (diffMax < 1e-6f);
}

TEST_CASE ("Null: a pure gain change is matched and still nulls")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000 * 2, 2);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = 0.5f * x[i];   // -6.02 dB
    std::vector<float> diff;
    feed (e, x, y, 0, &diff);

    pns::NullEngine::Result r; e.getResult (r);
    CHECK (r.gainDb == doctest::Approx (-6.0206).epsilon (1e-4));
    CHECK (r.nullDepthDb < -90.0);
    // The live difference uses the fitted gain once a frame is in.
    float tailMax = 0.0f;
    for (size_t i = diff.size() / 2; i < diff.size(); ++i) tailMax = juce::jmax (tailMax, std::abs (diff[i]));
    CHECK (tailMax < 1e-5f);
}

TEST_CASE ("Null: a polarity flip is matched, and reported")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 7);
    std::vector<float> y (x.size());
    for (size_t i = 0; i < x.size(); ++i) y[i] = -x[i];
    feed (e, x, y);
    pns::NullEngine::Result r; e.getResult (r);
    CHECK (r.polarityInverted);
    CHECK (r.gainDb == doctest::Approx (0.0).epsilon (1e-6));
    CHECK (r.nullDepthDb < -90.0);
}

TEST_CASE ("Null: a known EQ gives its curve, |H - g|")
{
    pns::NullEngine e; e.prepare (kSr);
    const Bell bell (1000.0, 1.0, 6.0, kSr);
    const auto x = noise (48000 * 8, 3);
    const auto y = bell.run (x);
    feed (e, x, y);

    pns::NullEngine::Result r; e.getResult (r);
    REQUIRE (r.frames > 50);
    // A boost pulls the least-squares gain a little above 1.
    CHECK (r.gain > 1.0);
    CHECK (r.gain < 1.2);
    for (double hz : { 500.0, 700.0, 1000.0, 1400.0, 2000.0 })
    {
        const double want = 20.0 * std::log10 (std::abs (bell.at (hz, kSr) - r.gain));
        INFO ("at " << hz << " Hz");
        CHECK (std::abs (binDb (r.relativeDb, hz) - want) < 0.5);
    }
    // An EQ does not null.
    CHECK (r.nullDepthDb > -30.0);
}

TEST_CASE ("Null: a change of alignment lag restarts the average")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 4);
    feed (e, x, x, 0);
    pns::NullEngine::Result r; e.getResult (r);
    const int before = r.frames;
    REQUIRE (before > 3);
    feed (e, std::vector<float> (x.begin(), x.begin() + 4096), std::vector<float> (x.begin(), x.begin() + 4096), 12);
    e.getResult (r);
    CHECK (r.alignLag == 12);
    CHECK (r.frames < before);
}

TEST_CASE ("Null: reset clears the average; no frames reads as no result")
{
    pns::NullEngine e; e.prepare (kSr);
    const auto x = noise (48000, 5);
    feed (e, x, x);
    e.reset();
    pns::NullEngine::Result r;
    feed (e, std::vector<float> (512, 0.0f), std::vector<float> (512, 0.0f));
    e.getResult (r);
    CHECK (r.frames == 0);
    CHECK (r.gain == 1.0);
    CHECK (r.relativeDb.size() == (size_t) pns::NullEngine::kNumBins);
}

TEST_CASE ("Null through the processor: uses the existing alignment lag")
{
    constexpr int lag = 37;
    const auto x = noise (48000 * 2, 6);
    std::vector<float> y (x.size(), 0.0f);
    for (size_t i = lag; i < x.size(); ++i) y[i] = x[i - lag];   // a plugin with 37 samples of delay

    auto run = [&] (int alignLag)
    {
        PlugNspectrPostProcessor p;
        p.prepareToPlay (kSr, 512);
        p.setTestPreActive (true);
        p.setAlignLag (alignLag);
        p.setNullActive (true);
        juce::AudioBuffer<float> pre (2, (int) x.size()), post (2, (int) x.size());
        for (int c = 0; c < 2; ++c)
        {
            pre.copyFrom  (c, 0, x.data(), (int) x.size());
            post.copyFrom (c, 0, y.data(), (int) y.size());
        }
        p.injectProgramBlock (pre, post);
        pns::NullEngine::Result r;
        p.getNull (r);
        return r;
    };

    const auto aligned = run (lag);
    REQUIRE (aligned.frames > 5);
    CHECK (aligned.alignLag == lag);
    // Aligned Pre is exactly Post here, leading zeros included.
    CHECK (aligned.nullDepthDb < -90.0);

    const auto wrong = run (0);
    CHECK (wrong.nullDepthDb > -10.0);
}
