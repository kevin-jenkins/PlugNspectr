// Test helpers for the exponential sine sweep (PnsSweepPlan.h).
#pragma once

#include "helpers.h"
#include "Engines/PnsSweepPlan.h"
#include "Post/PluginProcessor.h"

#include <cmath>
#include <functional>
#include <memory>

namespace pnst
{
// y = x + a2 x² + a3 x³ for x = A w sin phi, written as its harmonics
//   x² = A² w² (1 - cos 2 phi) / 2,   x³ = A³ w³ (3 sin phi - sin 3 phi) / 4
// with each harmonic muted as it nears Nyquist: an oversampled waveshaper.
// Computed sample by sample, a memoryless one at the plain rate folds its
// harmonics above Nyquist back down; a folded harmonic is off the sweep's
// time map and lands anywhere, in the linear window too, whatever the engine.
inline double bandLimitedShaper (const pns::sweep::Plan& p, int i, double A, double a2, double a3)
{
    const double w = pns::sweep::envelope (p, i);
    if (w == 0.0) return 0.0;
    const double ph = pns::sweep::phase (p, i);
    const double f  = p.f1 * std::exp (i / p.sampleRate / p.L);   // instantaneous frequency
    auto mute = [&] (int n)
    {
        const double ny = 0.5 * p.sampleRate, from = 0.95 * ny;
        return n * f <= from ? 1.0 : n * f >= ny ? 0.0 : 0.5 * (1.0 + std::cos (3.14159265358979323846 * (n * f - from) / (ny - from)));
    };
    const double x = A * w * std::sin (ph);
    return x + a2 * A * A * w * w * 0.5 * (1.0 - mute (2) * std::cos (2.0 * ph))
             + a3 * A * A * A * w * w * w * 0.25 * (3.0 * std::sin (ph) - mute (3) * std::sin (3.0 * ph));
}

// Post's processor measuring the sweep at `lengthIndex`, and Pre feeding it.
inline std::unique_ptr<PlugNspectrPostProcessor> sweepPost (int lengthIndex, double sr = pnst::kSR)
{
    auto proc = std::make_unique<PlugNspectrPostProcessor>();
    proc->setRateAndBufferSizeDetails (sr, pnst::kBlk);
    proc->prepareToPlay (sr, pnst::kBlk);
    proc->setSweepLength (lengthIndex);
    proc->setSweepMeasuring (true);
    return proc;
}

// Pre plays `samples` of the sweep from cycle position `pos` (moved on) at
// `amp`; Post gets it through `plugin`, with Pre's report `stim`.
struct SweepFeed
{
    pns::sweep::Plan plan;
    double amp = 0.5;
    int pos = 0;
    PlugNspectrPostProcessor::PreStimulus stim { pns::StimSweep, 0, 0 };
    std::function<double (double)> plugin = [] (double x) { return x; };
    // Or a device that needs the sample's place in the cycle (the
    // band-limited shaper): used instead of `plugin` when set.
    std::function<double (int index, double x)> device;

    void run (PlugNspectrPostProcessor& proc, int samples, int block = pnst::kBlk)
    {
        for (int done = 0; done < samples; done += block)
        {
            const int n = std::min (block, samples - done);
            juce::AudioBuffer<float> pre (1, n), post (1, n);
            for (int i = 0; i < n; ++i)
            {
                const double x = amp * pns::sweep::sample (plan, (pos + i) % plan.cycleSamples);
                pre.setSample (0, i, (float) x);
                const int at = (pos + i) % plan.cycleSamples;
                post.setSample (0, i, (float) (device ? device (at, x) : plugin (x)));
            }
            stim.position = (uint32_t) pos;
            proc.injectProgramBlock (pre, post, stim);
            pos = (pos + n) % plan.cycleSamples;
        }
    }
};

inline SweepFeed feedFor (int lengthIndex)
{
    SweepFeed f;
    f.plan = pns::sweep::planFor (pnst::kSR, pns::sweep::kLengths[lengthIndex].seconds);
    f.stim.sweepLength = (uint32_t) lengthIndex;
    return f;
}
} // namespace pnst
