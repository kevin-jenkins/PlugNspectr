// EQ Curve resolution (kevin-jenkins/biltroy-bench-backlog#12): the measurement
// FFT is selectable (16k default, 32k, 64k), fine enough to resolve a narrow
// low bell, and valid across the whole band to 20 kHz.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"

#include <complex>
#include <memory>
#include <vector>

using P = PlugNspectrPostProcessor;

namespace
{
constexpr double kPi = 3.14159265358979323846;

// RBJ cookbook biquad (peaking or high shelf), double precision.
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;

    static Biquad peak (double sr, double f0, double q, double gainDb)
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = 2.0 * kPi * f0 / sr;
        const double al = std::sin (w) / (2.0 * q), a0 = 1.0 + al / A;
        Biquad b;
        b.b0 = (1.0 + al * A) / a0; b.b1 = -2.0 * std::cos (w) / a0; b.b2 = (1.0 - al * A) / a0;
        b.a1 = -2.0 * std::cos (w) / a0; b.a2 = (1.0 - al / A) / a0;
        return b;
    }
    static Biquad highShelf (double sr, double f0, double gainDb)   // shelf slope S = 1
    {
        const double A = std::pow (10.0, gainDb / 40.0), w = 2.0 * kPi * f0 / sr;
        const double cw = std::cos (w), al = std::sin (w) / 2.0 * std::sqrt (2.0);
        const double sA = 2.0 * std::sqrt (A) * al;
        const double a0 = (A + 1) - (A - 1) * cw + sA;
        Biquad b;
        b.b0 =  A * ((A + 1) + (A - 1) * cw + sA) / a0;
        b.b1 = -2 * A * ((A - 1) + (A + 1) * cw) / a0;
        b.b2 =  A * ((A + 1) + (A - 1) * cw - sA) / a0;
        b.a1 =  2 * ((A - 1) - (A + 1) * cw) / a0;
        b.a2 =  ((A + 1) - (A - 1) * cw - sA) / a0;
        return b;
    }
    float process (float xf)
    {
        const double x = xf, y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }
    double magDb (double f, double sr) const
    {
        const auto z = std::polar (1.0, -2.0 * kPi * f / sr);
        return 20.0 * std::log10 (std::abs ((b0 + b1 * z + b2 * z * z) / (1.0 + a1 * z + a2 * z * z)));
    }
};

// White noise through `eq` into the mono EQ engine at the given FFT size.
P::MeasResult measure (Biquad eq, int fftSize, int seconds = 40)
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, pnst::kBlk);
    proc->setTestPreActive (true);
    proc->setEqFftSize (fftSize);
    proc->resetMeasurement();

    juce::Random rng (7);
    std::vector<float> pre ((size_t) pnst::kBlk), post ((size_t) pnst::kBlk);
    for (int b = 0; b < seconds * 10; ++b)
    {
        for (int i = 0; i < pnst::kBlk; ++i)
        {
            pre[(size_t) i]  = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);
            post[(size_t) i] = eq.process (pre[(size_t) i]);
        }
        proc->injectMeasurementBlock (pre.data(), post.data(), pnst::kBlk);
    }
    P::MeasResult r;
    proc->getMeasurement (r);
    return r;
}

// Worst |measured - analytic| over [lo, hi] Hz.
double worstErrDb (const P::MeasResult& r, const Biquad& eq, double lo, double hi)
{
    double worst = 0.0;
    for (int k = pnst::binAt (lo, r.fftSize); k <= pnst::binAt (hi, r.fftSize); ++k)
        worst = std::max (worst, std::abs (r.magDb[(size_t) k]
                                           - eq.magDb ((double) k * pnst::kSR / r.fftSize, pnst::kSR)));
    return worst;
}

// Highest measured level over [lo, hi] Hz.
double maxDb (const P::MeasResult& r, double lo, double hi)
{
    double m = -300.0;
    for (int k = pnst::binAt (lo, r.fftSize); k <= pnst::binAt (hi, r.fftSize); ++k)
        m = std::max (m, (double) r.magDb[(size_t) k]);
    return m;
}
} // namespace

TEST_CASE ("EQ resolution: default FFT is 16k, sizes are selectable and clamped")
{
    P proc;
    proc.prepareToPlay (pnst::kSR, pnst::kBlk);
    CHECK (proc.getEqFftSize() == 16384);

    P::MeasResult r;
    proc.getMeasurement (r);
    CHECK (r.fftSize == 16384);
    CHECK (r.magDb.size() == 16384 / 2 + 1);

    proc.setEqFftSize (65536);
    proc.getMeasurement (r);
    CHECK (r.fftSize == 65536);
    CHECK (r.magDb.size() == 65536 / 2 + 1);

    proc.setEqFftSize (20000);   // rounds up to a power of two
    CHECK (proc.getEqFftSize() == 32768);
    proc.setEqFftSize (1 << 20); // clamps to the largest offered
    CHECK (proc.getEqFftSize() == P::kEqFftMax);

    P::StereoMeasResult s;
    proc.getStereoMeasurement (s, false);
    CHECK (s.fftSize == P::kEqFftMax);
    CHECK (s.magDb[0].size() == (size_t) P::kEqFftMax / 2 + 1);
}

TEST_CASE ("EQ resolution: a narrow 40 Hz bell is resolved at 16k, smeared at the old 4k")
{
    const auto bell = Biquad::peak (pnst::kSR, 40.0, 4.0, 6.0);

    const auto r16 = measure (bell, 16384);
    const auto r4  = measure (bell, 4096);
    const double peak16 = maxDb (r16, 20.0, 200.0);
    const double peak4  = maxDb (r4,  20.0, 200.0);
    const double err16  = worstErrDb (r16, bell, 20.0, 200.0);
    const double err4   = worstErrDb (r4,  bell, 20.0, 200.0);
    INFO ("peak (true +6 dB): 16k " << peak16 << " dB, 4k " << peak4 << " dB; worst err 20-200 Hz: 16k "
          << err16 << " dB, 4k " << err4 << " dB");
    CHECK (peak16 > 5.0);         // within 1 dB of the true +6 dB peak
    CHECK (err16 < 0.75);
    CHECK (peak4 < 4.0);          // the old 4k frame lost a third of the boost

    const auto r64 = measure (bell, 65536, 80);
    const double err64 = worstErrDb (r64, bell, 20.0, 200.0);
    INFO ("64k: peak " << maxDb (r64, 20.0, 200.0) << " dB, worst err 20-200 Hz " << err64 << " dB");
    CHECK (maxDb (r64, 20.0, 200.0) > 5.8);
    CHECK (err64 < 0.15);
}

TEST_CASE ("EQ resolution: a 16 kHz air shelf reads correctly up to 20 kHz")
{
    const auto shelf = Biquad::highShelf (pnst::kSR, 16000.0, 6.0);
    const auto r = measure (shelf, 16384);

    const int k20 = pnst::binAt (20000.0, r.fftSize);
    const double err = worstErrDb (r, shelf, 1000.0, 20000.0);
    float cohMin = 1.0f;
    for (int k = pnst::binAt (1000.0, r.fftSize); k <= k20; ++k)
        cohMin = std::min (cohMin, r.coh[(size_t) k]);
    INFO ("shelf @16k " << r.magDb[(size_t) pnst::binAt (16000.0, r.fftSize)] << " dB (want "
          << shelf.magDb (16000.0, pnst::kSR) << "), @20k " << r.magDb[(size_t) k20] << " dB (want "
          << shelf.magDb (20000.0, pnst::kSR) << "), worst err " << err << " dB, min coh " << cohMin);
    CHECK (err < 0.1);
    CHECK (cohMin > 0.99f);
}

TEST_CASE ("EQ resolution: the live path does its FFTs off the audio thread")
{
    // processBlock (here injectProgramBlock) only gathers samples and hands
    // finished frames to the EQ worker. The result matches the inline seam,
    // and no audio callback pays for a 64k frame's FFTs.
    constexpr int blk = 128;
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, blk);
    proc->setTestPreActive (true);
    proc->setEqFftSize (65536);
    proc->setLinearMeasuring (true);
    proc->setStereoMeasuring (true);
    proc->resetMeasurement();
    proc->resetStereoMeasurement();

    juce::AudioBuffer<float> pre (2, blk), post (2, blk);
    juce::Random rng (11);
    double worstMs = 0.0;
    const int blocks = 6 * 65536 / blk;
    for (int b = 0; b < blocks; ++b)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < blk; ++i)
            {
                const float x = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);
                pre.setSample (ch, i, x);
                post.setSample (ch, i, 0.5f * x);
            }
        const auto t0 = juce::Time::getHighResolutionTicks();
        proc->injectProgramBlock (pre, post);
        const auto t1 = juce::Time::getHighResolutionTicks();
        worstMs = std::max (worstMs, 1000.0 * juce::Time::highResolutionTicksToSeconds (t1 - t0));
        // Give the worker time for each frame, as real time would (a 64k
        // frame lands every 0.68 s), so none is dropped here.
        if ((b + 1) % (32768 / blk) == 0) REQUIRE (proc->waitForEqWorkerForTest (5000));
    }
    REQUIRE (proc->waitForEqWorkerForTest (5000));

    P::MeasResult m;
    proc->getMeasurement (m);
    REQUIRE (m.frames > 0);
    const int k = pnst::binAt (1000.0, m.fftSize);
    CHECK (std::abs (m.magDb[(size_t) k] - (-6.02f)) < 0.2f);

    P::StereoMeasResult s;
    proc->getStereoMeasurement (s, false);
    REQUIRE (s.frames > 0);
    CHECK (std::abs (s.magDb[0][(size_t) k] - (-6.02f)) < 0.3f);

    // Every frame was processed on the worker, none on the calling (audio)
    // thread. Timing is only reported: wall-clock limits fail on a loaded
    // machine. A 128-sample callback at 48 kHz has 2.67 ms; inline FFTs took
    // 9 ms (16.6 ms on this path) at 64k on the development machine, the
    // worker version about 0.5 ms.
    CHECK (proc->eqFramesOnWorkerForTest() > 0);
    CHECK (proc->eqFramesElsewhereForTest() == 0);
    MESSAGE ("worst callback " << worstMs << " ms");
}
