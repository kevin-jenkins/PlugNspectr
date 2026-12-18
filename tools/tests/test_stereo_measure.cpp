// Two-curve EQ measurement: L/R and Mid/Side responses and crosstalk from one
// run of independent stereo noise.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"

#include <limits>
#include <complex>
#include <functional>
#include <memory>
#include <vector>

using P = PostProcessor;

namespace
{
// How far a measured stereo response may sit from the truth, dB:
constexpr double kGainTolDb = 0.01;   // a channel's gain or crosstalk, from a known matrix
constexpr float  kSideTolDb = 0.2f;   // the whole side curve

const double kPi = 3.14159265358979323846;

// RBJ peaking EQ, double precision, with its exact response for reference.
struct Peak
{
    double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
    Peak (double sr, double f, double q, double db)
    {
        const double A = std::pow (10.0, db / 40.0), w = 2.0 * kPi * f / sr;
        const double al = std::sin (w) / (2.0 * q), c = std::cos (w), a0 = 1.0 + al / A;
        b0 = (1.0 + al * A) / a0; b1 = -2.0 * c / a0; b2 = (1.0 - al * A) / a0;
        a1 = -2.0 * c / a0;       a2 = (1.0 - al / A) / a0;
    }
    float process (float x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }
    double magDb (double f, double sr) const
    {
        const std::complex<double> z = std::polar (1.0, -2.0 * kPi * f / sr);
        const auto h = (b0 + b1 * z + b2 * z * z) / (1.0 + a1 * z + a2 * z * z);
        return 20.0 * std::log10 (std::abs (h));
    }
};

// Drives the engine with independent noise on L and R through `plugin`
// (which maps an input L/R pair to an output pair, sample by sample).
void run (P& proc, int frames, const std::function<void (float, float, float&, float&)>& plugin)
{
    juce::Random rl (1), rr (2);
    const int blk = 4800;
    std::vector<float> pl (blk), pr (blk), ql (blk), qr (blk);
    for (long done = 0; done < (long) frames * P::kEqFftDefault; done += blk)
    {
        for (int i = 0; i < blk; ++i)
        {
            pl[(size_t) i] = 0.25f * (rl.nextFloat() * 2.0f - 1.0f);
            pr[(size_t) i] = 0.25f * (rr.nextFloat() * 2.0f - 1.0f);
            plugin (pl[(size_t) i], pr[(size_t) i], ql[(size_t) i], qr[(size_t) i]);
        }
        proc.injectStereoMeasurementBlock (pl.data(), pr.data(), ql.data(), qr.data(), blk);
    }
}

int binOf (double f) { return scopetest::binAt (f, P::kEqFftDefault); }
} // namespace

TEST_CASE ("Stereo EQ: an M/S EQ boosting only the side reads the boost on S, flat on M")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 4800);
    Peak side (scopetest::kSR, 2000.0, 1.0, 6.0);
    run (proc, 80, [&] (float l, float r, float& ol, float& orr)
    {
        const float m = 0.5f * (l + r), s = side.process (0.5f * (l - r));
        ol = m + s; orr = m - s;
    });

    P::StereoMeasResult ms;
    proc.getStereoMeasurement (ms, true);
    REQUIRE (ms.frames > 0);
    float midDev = 0.0f, sideErr = 0.0f, xtalk = -200.0f, cohMin = 1.0f;
    std::vector<float> xt;
    for (int k = binOf (30.0); k <= binOf (20000.0); ++k)
    {
        const double f = (double) k * scopetest::kSR / P::kEqFftDefault;
        midDev  = juce::jmax (midDev,  std::abs (ms.magDb[0][(size_t) k]));
        sideErr = juce::jmax (sideErr, (float) std::abs (ms.magDb[1][(size_t) k] - side.magDb (f, scopetest::kSR)));
        xtalk   = juce::jmax (xtalk, juce::jmax (ms.xtalkDb[0][(size_t) k], ms.xtalkDb[1][(size_t) k]));
        xt.push_back (ms.xtalkDb[0][(size_t) k]);
        cohMin  = juce::jmin (cohMin, juce::jmin (ms.coh[0][(size_t) k], ms.coh[1][(size_t) k]));
    }
    std::nth_element (xt.begin(), xt.begin() + (long) xt.size() / 2, xt.end());
    const float xtMedian = xt[xt.size() / 2];
    INFO ("mid dev " << midDev << " dB, side err " << sideErr << " dB, S@2k "
          << ms.magDb[1][(size_t) binOf (2000.0)] << " dB, crosstalk worst " << xtalk
          << " median " << xtMedian << " dB, coh " << cohMin);
    CHECK (midDev < 0.05f);                                            // Mid flat
    CHECK (std::abs (ms.magDb[1][(size_t) binOf (2000.0)] - 6.0f) < 0.1f);   // Side +6 dB at 2 kHz
    CHECK (sideErr < kSideTolDb);                                            // and the whole side curve
    // No M↔S leakage. Single bins scatter with the estimator's variance
    // (1 - coherence over the averaged frames), so the readout uses the median.
    CHECK (xtMedian < -60.0f);
    CHECK (xtalk < -40.0f);
    CHECK (scope::analysis::medianCrosstalkDb (ms.xtalkDb[0].data(), P::kEqFftDefault, scopetest::kSR) < -60.0f);
    CHECK (cohMin > 0.99f);

    // The same measurement in L/R: each side carries half the boost, and the
    // side EQ shows up as L↔R crosstalk.
    P::StereoMeasResult lr;
    proc.getStereoMeasurement (lr, false);
    const auto k2 = (size_t) binOf (2000.0);
    const double g = std::pow (10.0, 6.0 / 20.0);                      // side gain at 2 kHz
    INFO ("L@2k " << lr.magDb[0][k2] << "  L->R@2k " << lr.xtalkDb[0][k2]);
    CHECK (std::abs (lr.magDb[0][k2] - 20.0 * std::log10 ((1.0 + g) / 2.0)) < 0.1);
    CHECK (std::abs (lr.xtalkDb[0][k2] - 20.0 * std::log10 ((g - 1.0) / 2.0)) < 0.1);
}

TEST_CASE ("Stereo EQ: L and R gains and both crosstalk paths")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 4800);
    run (proc, 40, [] (float l, float r, float& ol, float& orr)
    {
        ol  = 0.7f  * l + 0.01f * r;     // R→L at -40 dB
        orr = 0.1f  * l + 1.25f * r;     // L→R at -20 dB
    });
    P::StereoMeasResult lr;
    proc.getStereoMeasurement (lr, false);
    for (double f : { 50.0, 1000.0, 12000.0 })
    {
        const auto k = (size_t) binOf (f);
        INFO ("f " << f << "  L " << lr.magDb[0][k] << "  R " << lr.magDb[1][k]
                   << "  L->R " << lr.xtalkDb[0][k] << "  R->L " << lr.xtalkDb[1][k]);
        CHECK (std::abs (lr.magDb[0][k]   - 20.0 * std::log10 (0.7))  < kGainTolDb);
        CHECK (std::abs (lr.magDb[1][k]   - 20.0 * std::log10 (1.25)) < kGainTolDb);
        CHECK (std::abs (lr.xtalkDb[0][k] - (-20.0)) < kGainTolDb);
        CHECK (std::abs (lr.xtalkDb[1][k] - (-40.0)) < kGainTolDb);
    }
}

TEST_CASE ("Stereo EQ: identical L and R (a mono source) can't be split and says so")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 4800);
    juce::Random rng (3);
    std::vector<float> x (4800);
    for (int b = 0; b < 20; ++b)
    {
        for (auto& v : x) v = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);
        proc.injectStereoMeasurementBlock (x.data(), x.data(), x.data(), x.data(), 4800);
    }
    P::StereoMeasResult r;
    proc.getStereoMeasurement (r, false);
    REQUIRE (r.frames > 0);
    CHECK (r.coh[0][(size_t) binOf (1000.0)] == 0.0f);
    CHECK (r.magDb[0][(size_t) binOf (1000.0)] == -120.0f);
}

namespace
{
// A per-channel delay line for the latency tests.
struct Delay
{
    std::vector<float> buf; size_t w = 0;
    explicit Delay (int d) : buf ((size_t) d + 1, 0.0f) {}
    float operator() (float x) { buf[w] = x; w = (w + 1) % buf.size(); return buf[w]; }
};
} // namespace

TEST_CASE ("Stereo EQ: latency is found on plugins whose direct paths cancel")
{
    // Summing L->L and R->R cancels on a plugin that flips one channel, and is
    // empty on one that swaps L and R or encodes M/S; the estimate must still
    // land on the plugin's delay.
    constexpr int D = 100;
    struct Case { const char* name; std::function<void (float, float, float&, float&)> f; };
    Delay dl (D), dr (D);
    const Case cases[] = {
        { "R flipped", [&] (float l, float r, float& ol, float& orr) { ol = dl (l);  orr = -dr (r); } },
        { "L/R swap",  [&] (float l, float r, float& ol, float& orr) { ol = dl (r);  orr =  dr (l); } },
        { "M/S encode",[&] (float l, float r, float& ol, float& orr) { ol = dl (0.5f * (l + r)); orr = dr (0.5f * (l - r)); } },
    };
    for (const auto& c : cases)
    {
        auto proc = std::make_unique<P>();
        proc->prepareToPlay (scopetest::kSR, 4800);
        proc->resetStereoMeasurement();
        dl = Delay (D); dr = Delay (D);
        run (*proc, 24, c.f);
        P::StereoMeasResult r;
        proc->getStereoMeasurement (r, false);
        INFO (c.name << ": latency " << r.latencySamples);
        CHECK (r.latencySamples == D);
    }
}

TEST_CASE ("Stereo EQ: a mono Pre or Post bus is reported, not silently ignored")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (scopetest::kSR, 4800);
    proc->setTestPreActive (true);
    proc->setStereoMeasuring (true);

    juce::AudioBuffer<float> preMono (1, 4800), preStereo (2, 4800), post (2, 4800);
    juce::Random rng (3);
    for (auto* b : { &preMono, &preStereo })
        for (int ch = 0; ch < b->getNumChannels(); ++ch)
            for (int i = 0; i < 4800; ++i) b->setSample (ch, i, rng.nextFloat() - 0.5f);

    post.makeCopyOf (preStereo);
    proc->injectProgramBlock (preMono, post);
    CHECK (proc->isStereoMeasureBlocked());

    post.makeCopyOf (preStereo);
    proc->injectProgramBlock (preStereo, post);
    CHECK_FALSE (proc->isStereoMeasureBlocked());

    proc->setStereoMeasuring (false);
    proc->injectProgramBlock (preMono, post);
    CHECK_FALSE (proc->isStereoMeasureBlocked());
}

TEST_CASE ("Channel selector: a change restarts the averages that read it")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (scopetest::kSR, 4800);
    proc->setTestPreActive (true);

    std::vector<float> x (4800);
    juce::Random rng (4);
    for (int b = 0; b < 40; ++b)
    {
        for (auto& v : x) v = rng.nextFloat() - 0.5f;
        proc->injectMeasurementBlock (x.data(), x.data(), 4800);
    }
    P::MeasResult m;
    proc->getMeasurement (m);
    REQUIRE (m.frames > 0);

    proc->setChannelMode (proc->getChannelMode());     // no change: kept
    proc->getMeasurement (m);
    CHECK (m.frames > 0);

    proc->setChannelMode (P::ChanSide);                // change: restarted
    proc->getMeasurement (m);
    CHECK (m.frames == 0);
}

// A NaN or Inf from the plugin: the two-curve average leaves its frame
// out instead of staying NaN for good.
TEST_CASE ("Stereo EQ: a non-finite Post sample doesn't poison the average")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 4800);
    long n = 0;
    run (proc, 40, [&n] (float l, float r, float& ol, float& orr)
    {
        ol  = 0.7f  * l;
        orr = 1.25f * r;
        ++n;
        if (n == 100000) ol  = std::numeric_limits<float>::quiet_NaN();
        if (n == 300000) orr = std::numeric_limits<float>::infinity();
        if (n == 500000) ol  = 1.0e20f;   // a runaway level, finite
    });
    P::StereoMeasResult lr;
    proc.getStereoMeasurement (lr, false);
    const auto k = (size_t) binOf (1000.0);
    INFO ("L " << lr.magDb[0][k] << "  R " << lr.magDb[1][k]);
    CHECK (std::abs (lr.magDb[0][k] - 20.0 * std::log10 (0.7))  < kGainTolDb);
    CHECK (std::abs (lr.magDb[1][k] - 20.0 * std::log10 (1.25)) < kGainTolDb);
}
