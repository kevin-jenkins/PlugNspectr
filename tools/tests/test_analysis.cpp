// Editor-side signal measurements (PnsAnalysis.h): Pre->Post latency, delay-
// aligned gain reduction, and waveform-shape classification. These drive the
// Dynamics and Waveform headlines, so each is checked against a case with a
// known answer.
#include "doctest.h"
#include "helpers.h"
#include "PnsAnalysis.h"
#include "programme.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <map>
#include <random>
#include <vector>
#include <sstream>

namespace an = pns::analysis;

namespace
{
constexpr double kSR = 48000.0;
const double     kPi = 3.14159265358979323846;

// Drum-like programme: a decaying noise hit every 250 ms over a quiet bed.
std::vector<float> hits (int n, unsigned seed = 7)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> u (-1.0f, 1.0f);
    std::vector<float> x ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        const float t = (float) (i % 12000) / (float) kSR;
        x[(size_t) i] = 0.6f * std::exp (-t * 30.0f) * u (rng) + 0.02f * u (rng);
    }
    return x;
}

// y[i] = gain * x[i - delay] (zeros before the start).
std::vector<float> delayed (const std::vector<float>& x, int delay, float gain = 1.0f)
{
    std::vector<float> y (x.size(), 0.0f);
    for (size_t i = (size_t) delay; i < x.size(); ++i) y[i] = gain * x[i - (size_t) delay];
    return y;
}

std::vector<float> sine (int n, double hz, float amp)
{
    std::vector<float> x ((size_t) n);
    for (int i = 0; i < n; ++i) x[(size_t) i] = amp * (float) std::sin (2.0 * kPi * hz * i / kSR);
    return x;
}
}

TEST_CASE ("Analysis: latency of a delayed copy is found to the sample")
{
    const int n = an::requiredLagSamples (kSR) + 4800;
    const auto pre = hits (n);
    for (int d : { 0, 64, 2048, 9000 })
    {
        const auto post = delayed (pre, d);
        CHECK (an::estimateLag (pre.data(), post.data(), n, kSR) == d);
    }
}

TEST_CASE ("Analysis: latency survives a polarity flip and a level change")
{
    const int n = an::requiredLagSamples (kSR) + 4800;
    const auto pre  = hits (n, 11);
    const auto post = delayed (pre, 2048, -0.5f);
    CHECK (an::estimateLag (pre.data(), post.data(), n, kSR) == 2048);
}

TEST_CASE ("Analysis: no confident latency from silence, a steady tone, or too little audio")
{
    const int n = an::requiredLagSamples (kSR) + 4800;
    std::vector<float> silent ((size_t) n, 0.0f);
    CHECK (an::estimateLag (silent.data(), silent.data(), n, kSR) == -1);

    const auto tone = sine (n, 1000.0, 0.5f);   // flat envelope: nothing to align
    CHECK (an::estimateLag (tone.data(), tone.data(), n, kSR) == -1);

    const auto pre = hits (n);
    CHECK (an::estimateLag (pre.data(), pre.data(), n / 2, kSR) == -1);
}

// kevin-jenkins/biltroy-bench-backlog#89: the lag the views line up with.
namespace
{
int feedAll (an::LagHold& h, std::initializer_list<int> estimates)
{
    int held = -1;
    for (int e : estimates) held = h.offer (e);
    return held;
}
}

TEST_CASE ("Analysis: LagHold takes the first estimate and holds it through an EQ's scatter")
{
    an::LagHold h (kSR);
    CHECK (h.offer (128) == 128);
    // The estimates the render harness logged on an EQ'd mix...
    CHECK (feedAll (h, { 132, 128, 127, 128, 126, 130, 128, 132, 131, 128, 129 }) == 128);
    // ...and a low bell's, which mostly add delay: one-off values never move it.
    CHECK (feedAll (h, { 143, 137, 135, 142, 128, 135, 138, 132, 137, 128, 136, 141, 133, 139, 128, 134 }) == 128);
}

TEST_CASE ("Analysis: LagHold follows a real jump once three estimates agree on it")
{
    an::LagHold h (kSR);
    CHECK (h.jumpSamples() == 48);   // 1 ms
    h.offer (128);
    // One or two stray estimates are not enough...
    CHECK (h.offer (600) == 128);
    CHECK (h.offer (604) == 128);
    CHECK (h.offer (128) == 128);
    // ...nor far ones that disagree (a window straddling the change)...
    CHECK (h.offer (52) == 128);
    CHECK (h.offer (608) == 128);
    CHECK (h.offer (606) == 128);
    // ...but three in a row within 1 ms of each other are: their median.
    CHECK (h.offer (612) == 608);
}

TEST_CASE ("Analysis: LagHold moves to a value seen four times, three more than the held lag")
{
    SUBCASE ("a first estimate that landed well off the true delay")
    {
        an::LagHold h (kSR);
        h.offer (143);
        CHECK (feedAll (h, { 128, 131, 128, 129, 128 }) == 143);   // 128 three times: not yet
        CHECK (h.offer (128) == 128);
    }
    SUBCASE ("within 0.3 ms, not while the held lag is still a common answer")
    {
        an::LagHold h (kSR);
        CHECK (h.nearSamples() == 14);
        // A high-pass's even scatter: 124 six times, but 128 twice too.
        CHECK (feedAll (h, { 128, 124, 120, 124, 117, 124, 128, 119, 124, 122, 124, 126, 124 }) == 128);
    }
    SUBCASE ("within 0.3 ms, once the held lag has become rare: a low bell's off-centre first lock")
    {
        // The true delay (128) is the most common answer but only a third of
        // them; the first estimate (131) never comes back.
        an::LagHold h (kSR);
        h.offer (131);
        CHECK (feedAll (h, { 128, 135, 141, 128, 133, 138 }) == 131);   // 128 twice
        CHECK (feedAll (h, { 128, 143, 136 }) == 131);                   // three times
        CHECK (h.offer (128) == 128);                                     // four, against one
    }
    SUBCASE ("a jump's median that landed off the true delay")
    {
        an::LagHold h (kSR);
        h.offer (128);
        CHECK (feedAll (h, { 612, 615, 608 }) == 612);
        CHECK (feedAll (h, { 608, 619, 608, 622, 616 }) == 612);   // 608 three times, 612 once
        CHECK (h.offer (608) == 608);
    }
    SUBCASE ("a small real change on a plugin that doesn't shift phase")
    {
        an::LagHold h (kSR);
        CHECK (feedAll (h, { 128, 128, 128 }) == 128);
        int held = 0;
        for (int i = 0; i < 14; ++i) held = h.offer (131);
        CHECK (held == 128);            // 128 still in the window twice...
        CHECK (h.offer (131) == 131);   // ...until it has aged out to once
    }
}

TEST_CASE ("Analysis: LagHold's bands are times, so an EQ's scatter at 96 kHz doesn't jump")
{
    an::LagHold h (2.0 * kSR);
    CHECK (h.jumpSamples() == 96);
    CHECK (h.nearSamples() == 29);
    h.offer (128);
    // 74 samples late three times: a jump at 48 kHz, inside the band at 96 kHz.
    CHECK (feedAll (h, { 202, 202, 202 }) == 128);
    an::LagHold h48 (kSR);
    h48.offer (128);
    CHECK (feedAll (h48, { 202, 202, 202 }) == 202);
}

// kevin-jenkins/biltroy-bench-backlog#90: a filter's low-frequency phase
// shift must not move the estimates. A mix through each EQ, estimated every
// kLagEstimateIntervalMs for a minute as the Null tab does, through a LagHold.
namespace
{
struct LagRun
{
    std::map<int, int> estimates;   // estimate -> how often
    int held = -1, heldChanges = 0;   // changes after the first lock
};

LagRun estimateOverTime (const std::vector<float>& pre, const std::vector<float>& post, double sr)
{
    LagRun run;
    an::LagHold hold (sr);
    const int need = an::requiredLagSamples (sr);
    const int step = (int) std::lround (an::kLagEstimateIntervalMs * 1.0e-3 * sr);
    for (int end = need; end <= (int) pre.size(); end += step)
    {
        const int e = an::estimateLag (pre.data() + end - need, post.data() + end - need, need, sr);
        if (e < 0) continue;
        ++run.estimates[e];
        const int h = hold.offer (e);
        if (run.held >= 0 && h != run.held) ++run.heldChanges;
        run.held = h;
    }
    return run;
}

// The render harness's eq, then a 24 dB/oct low cut at 80 Hz (two 12 dB/oct
// sections) and +6 dB at 100 Hz.
std::vector<float> lowCutAndBell (const std::vector<float>& x, double sr)
{
    auto hp1 = pnst::Biquad::highPass (sr, 80.0, 0.7071), hp2 = hp1;
    auto bell = pnst::Biquad::peak (sr, 100.0, 0.7, 6.0);
    auto y = pnst::eq (x, sr);
    for (auto& v : y) v = bell.process (hp2.process (hp1.process (v)));
    return y;
}

constexpr int kTrueDelay = 128;
}

TEST_CASE ("Analysis: a low cut and a low bell give one cluster of delay estimates, at the true delay")
{
    for (unsigned seed : { 89u, 90u })
    {
        CAPTURE (seed);
        const auto x   = pnst::programme ((int) (60.0 * kSR), seed, kSR);
        const auto run = estimateOverTime (x, delayed (lowCutAndBell (x, kSR), kTrueDelay), kSR);
        int total = 0, atTrue = 0, far = 0;
        for (auto [e, count] : run.estimates)
        {
            total += count;
            if (e == kTrueDelay) atTrue += count;
            if (std::abs (e - kTrueDelay) > 2) far += count;
        }
        REQUIRE (total > 100);
        CHECK (far == 0);                    // was two clusters, ~114..119 and ~180..210
        CHECK (atTrue >= total * 9 / 10);
        CHECK (run.held == kTrueDelay);
        CHECK (run.heldChanges <= 1);        // was 7 to 11 restarts of the null a minute
    }
}

TEST_CASE ("Analysis: a high-pass leaves the held delay on the true delay, at 48 and 96 kHz")
{
    for (double sr : { kSR, 2.0 * kSR })
    {
        CAPTURE (sr);
        const auto x   = pnst::programme ((int) (60.0 * sr), 89, sr);
        const int  d   = (int) std::lround (kTrueDelay * sr / kSR);
        const auto run = estimateOverTime (x, delayed (pnst::eq (x, sr, true), d), sr);
        CHECK (std::abs (run.held - d) <= 2);   // was ~8 samples early at 48 kHz
        CHECK (run.heldChanges <= 1);
    }
}

TEST_CASE ("Analysis: a sustained note through an EQ doesn't slip the delay by whole periods")
{
    // A decaying note (six harmonics, or a pure tone) every other second over the mix: within
    // the fine pass's search an E6 repeats twice, a decaying note's earlier,
    // louder periods outweigh the true lag unless every frequency gets the
    // same vote, and in a window of the note alone its periods tie. On a
    // pure tone half a period ties too, inverted: at 1 kHz (48 samples) it
    // ties exactly, and must not win. (Where a pure tone's inverted peak is
    // the higher one, as at 1318 Hz, nothing in the tone alone says which
    // way round the plugin is; the hold rides through.)
    struct Note { double f0; int harmonics; };
    for (auto [f0, harmonics] : { Note { 880.0, 6 }, Note { 1318.5, 6 }, Note { 1000.0, 1 } })
    {
        CAPTURE (f0);
        CAPTURE (harmonics);
        auto x = pnst::programme ((int) (60.0 * kSR), 91, kSR);
        double ph = 0.0;
        for (size_t i = 0; i < x.size(); ++i)
        {
            const double t = std::fmod ((double) i / kSR, 2.0);
            if (t < 1.0) continue;
            ph += 2.0 * kPi * f0 / kSR;
            double s = 0.0;
            for (int h = 1; h <= harmonics; ++h) s += std::sin (h * ph) / h;
            x[i] = (float) (0.25 * std::exp (-(t - 1.0) / 1.5) * s);
        }
        // A pure tone through an EQ moves by the EQ's phase at its pitch, which
        // nothing in a single tone tells apart from delay: that one goes
        // through a plain delay.
        const auto post = harmonics > 1 ? pnst::eq (x, kSR, true) : x;
        const auto run  = estimateOverTime (x, delayed (post, kTrueDelay), kSR);
        int total = 0, near = 0;
        for (auto [e, count] : run.estimates)
        {
            total += count;
            if (std::abs (e - kTrueDelay) <= 2) near += count;
        }
        CHECK (near >= total * 95 / 100);   // a quarter of them whole periods off without the near-tie rule
        CHECK (std::abs (run.held - kTrueDelay) <= 2);
        CHECK (run.heldChanges <= 1);       // 9 a minute with a plain in-band correlation
    }
}

namespace
{
// 4 s notes (six harmonics, decaying) alternating with 1 s of the mix, for a
// minute; optionally with a tremolo of `tremHz`.
std::vector<float> heldNotes (double f0, double tremHz = 0.0)
{
    auto x = pnst::programme ((int) (60.0 * kSR), 116, kSR);
    double ph = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double t = std::fmod ((double) i / kSR, 5.0);
        if (t < 1.0) continue;   // the mix
        ph += 2.0 * kPi * f0 / kSR;
        double s = 0.0;
        for (int h = 1; h <= 6; ++h) s += std::sin (h * ph) / h;
        const double trem = tremHz > 0.0 ? 0.75 + 0.25 * std::sin (2.0 * kPi * tremHz * (double) i / kSR) : 1.0;
        x[i] = (float) (0.25 * trem * std::exp (-(t - 1.0) / 1.5) * s);
    }
    return x;
}

// A feed-forward compressor: peak follower with the given attack and
// release, gain above `threshold` at `ratio`.
std::vector<float> compress (const std::vector<float>& x, double attackMs, double releaseMs, double threshold, double ratio)
{
    std::vector<float> y (x.size());
    const double a = std::exp (-1.0 / (attackMs * 1.0e-3 * kSR)), r = std::exp (-1.0 / (releaseMs * 1.0e-3 * kSR));
    double env = 0.0;
    for (size_t i = 0; i < x.size(); ++i)
    {
        const double v = std::abs (x[i]);
        env = v > env ? a * env + (1.0 - a) * v : r * env + (1.0 - r) * v;
        const double g = env > threshold ? std::pow (env / threshold, 1.0 / ratio - 1.0) : 1.0;
        y[i] = (float) (x[i] * g);
    }
    return y;
}

// The run's estimates more than 2 samples off `truth`.
int wrongEstimates (const LagRun& run, int truth)
{
    int wrong = 0;
    for (auto [e, count] : run.estimates)
        if (std::abs (e - truth) > 2) wrong += count;
    return wrong;
}
}

TEST_CASE ("Analysis: notes held for seconds between bursts of the mix don't move the held delay (#116)")
{
    // A held note fills the coarse pass's 1.5 s window. Its peaks, read in
    // 1 ms bins, beat against the bins into a ripple that matched at many
    // lags: estimates hundreds of milliseconds off, and the held delay moving
    // (restarting the null) up to 23 times a minute, at most pitches.
    for (double f0 : { 261.63, 440.0, 523.25, 587.33, 880.0, 1318.5 })
        for (bool throughEq : { false, true })
        {
            CAPTURE (f0);
            CAPTURE (throughEq);
            const auto x    = heldNotes (f0);
            const auto post = throughEq ? pnst::eq (x, kSR) : x;
            const auto run  = estimateOverTime (x, delayed (post, kTrueDelay), kSR);
            CAPTURE (run.heldChanges);
            CHECK (std::abs (run.held - kTrueDelay) <= 2);
            CHECK (run.heldChanges <= 1);
            CHECK (wrongEstimates (run, kTrueDelay) <= 5);   // dozens a minute with peak envelopes
        }
}

TEST_CASE ("Analysis: a held note's tremolo and a mix's sub don't make the delay estimates ripple (#116)")
{
    // A 6.7 Hz tremolo is a real envelope that repeats; a 49 Hz sub's
    // half-cycles repeat every 10 ms. Both locked whole periods off. (From
    // about 10 Hz a tremolo's repeats match as well as the true lag, and one
    // can still win, as with peak envelopes.)
    {
        INFO ("tremolo");
        const auto x   = heldNotes (440.0, 6.7);
        const auto run = estimateOverTime (x, delayed (x, kTrueDelay), kSR);
        CHECK (std::abs (run.held - kTrueDelay) <= 2);
        CHECK (run.heldChanges <= 1);
        CHECK (wrongEstimates (run, kTrueDelay) <= 5);
    }
    {
        INFO ("sub");
        auto x = pnst::programme ((int) (60.0 * kSR), 9, kSR);
        for (size_t i = 0; i < x.size(); ++i)
            x[i] = (float) (0.5 * std::sin (2.0 * kPi * 49.0 * (double) i / kSR)) + 0.3f * x[i];
        const auto run = estimateOverTime (x, delayed (x, kTrueDelay), kSR);
        CHECK (std::abs (run.held - kTrueDelay) <= 2);
        CHECK (run.heldChanges <= 1);
        CHECK (wrongEstimates (run, kTrueDelay) <= 5);
    }
}

TEST_CASE ("Analysis: one element repeating every 16th still gives the delay (#116)")
{
    // A soloed gated pad, arpeggio or click track repeats exactly within the
    // coarse search: each repeat matches nearly as well as the true lag,
    // which still matches best and must be taken.
    const int n = (int) (60.0 * kSR);
    const double step = 0.125;   // 16ths at 120 bpm
    std::vector<float> pad ((size_t) n), arp ((size_t) n), click ((size_t) n, 0.0f);
    const double notes[] = { 220.0, 277.18, 329.63, 440.0 };
    for (int i = 0; i < n; ++i)
    {
        const double t  = std::fmod ((double) i / kSR, step);
        const double on = t < step / 2.0 ? std::min (1.0, std::min (t, step / 2.0 - t) / 0.005) : 0.0;
        double chord = 0.0;
        for (int k = 0; k < 3; ++k) chord += std::sin (2.0 * kPi * notes[k] * i / kSR);
        pad[(size_t) i] = (float) (0.15 * on * chord);
        arp[(size_t) i] = (float) (0.3 * std::exp (-t * 20.0) * std::sin (2.0 * kPi * notes[(i / (int) (step * kSR)) % 4] * i / kSR));
        if (t < 0.01) click[(size_t) i] = (float) (0.5 * std::sin (2.0 * kPi * 1000.0 * i / kSR));
    }
    for (const auto* x : { &pad, &arp, &click })
    {
        const auto run = estimateOverTime (*x, delayed (*x, kTrueDelay), kSR);
        CHECK (std::abs (run.held - kTrueDelay) <= 2);
        CHECK (run.heldChanges == 0);
    }
}

TEST_CASE ("Analysis: drums through saturation, a doubler or a chorus still give the delay (#116)")
{
    // Each moves the centre of a hit's energy later, which a smoothed
    // envelope follows past the fine pass's reach; the hit's onset doesn't move.
    const int n = (int) (40.0 * kSR);
    const auto x = hits (n);
    std::vector<float> sat ((size_t) n), dbl ((size_t) n), chorus ((size_t) n);
    const int d12 = (int) (0.012 * kSR);
    for (int i = 0; i < n; ++i)
    {
        sat[(size_t) i] = (float) (std::tanh (10.0 * x[(size_t) i]) / 10.0);
        dbl[(size_t) i] = x[(size_t) i] + (i >= d12 ? 0.8f * x[(size_t) (i - d12)] : 0.0f);
        const double d = (15.0 + 5.0 * std::sin (2.0 * kPi * 0.8 * i / kSR)) * 1.0e-3 * kSR;
        const double p = i - d;
        const int    k = (int) std::floor (p);
        const double f = p - k;
        const double wet = k >= 0 ? x[(size_t) k] * (1.0 - f) + x[(size_t) k + 1] * f : 0.0;
        chorus[(size_t) i] = (float) (0.7 * x[(size_t) i] + 0.7 * wet);
    }
    for (const auto* post : { &sat, &dbl, &chorus })
    {
        const auto run = estimateOverTime (x, delayed (*post, kTrueDelay), kSR);
        CHECK (std::abs (run.held - kTrueDelay) <= 2);
        CHECK (run.heldChanges == 0);
        CHECK (wrongEstimates (run, kTrueDelay) <= 2);
    }
}

TEST_CASE ("Analysis: a fast limiter and a quiet mix still give the delay (#116)")
{
    // Smoothed energy can't see through a limiter that releases in tens of
    // milliseconds, and its spread is smaller than the peaks' at any level:
    // the peaks still find these.
    const auto x = pnst::programme ((int) (60.0 * kSR), 116, kSR);
    SUBCASE ("limiter, 0.2 ms attack, 50 ms release, 30:1")
    {
        const auto run = estimateOverTime (x, delayed (compress (x, 0.2, 50.0, 0.03, 30.0), kTrueDelay), kSR);
        CHECK (std::abs (run.held - kTrueDelay) <= 2);
        CHECK (run.heldChanges == 0);
    }
    SUBCASE ("the mix 56 dB down")
    {
        auto quiet = x;
        for (auto& v : quiet) v *= (float) std::pow (10.0, -56.0 / 20.0);
        const auto run = estimateOverTime (quiet, delayed (quiet, kTrueDelay), kSR);
        CHECK (std::abs (run.held - kTrueDelay) <= 2);
        CHECK (run.heldChanges == 0);
    }
}

TEST_CASE ("Analysis: Post's own noise on a low cut doesn't split the delay estimates")
{
    // A plugin that adds hiss and cuts the lows: the noise fills the band an
    // EQ leaves alone, and the low cut shifts the band the mix fills.
    const auto x = pnst::programme ((int) (60.0 * kSR), 89, kSR);
    auto y = x;
    std::mt19937 rng (4);
    std::normal_distribution<float> noise (0.0f, 2.5e-2f);
    auto hp1 = pnst::Biquad::highPass (kSR, 80.0, 0.7071), hp2 = hp1;
    for (auto& v : y) v = hp2.process (hp1.process (v + noise (rng)));
    const auto run = estimateOverTime (x, delayed (y, kTrueDelay), kSR);
    CHECK (run.held == kTrueDelay);   // ~1 ms late before the fine pass's weighting
    CHECK (run.heldChanges <= 1);
}

TEST_CASE ("Analysis: a bass-only mix under Post's own noise still finds its delay")
{
    // Low-passed audio (24 dB/oct at 300 Hz); Post adds faint noise, which is
    // all there is over most of the spectrum, so the equal vote can't find it
    // and the plain correlation does.
    SUBCASE ("one estimate")
    {
        const int n = an::requiredLagSamples (kSR) + 4800;
        auto lp1 = pnst::Biquad::lowPass (kSR, 300.0, 0.7071), lp2 = lp1;
        auto pre = hits (n, 5);
        for (auto& v : pre) v = lp2.process (lp1.process (v));
        for (int d : { 64, 2048 })
        {
            CAPTURE (d);
            auto post = delayed (pre, d);
            std::mt19937 rng (3);
            std::normal_distribution<float> noise (0.0f, 1.0e-3f);
            for (auto& v : post) v += noise (rng);
            CHECK (an::estimateLag (pre.data(), post.data(), n, kSR) == d);
        }
    }
    SUBCASE ("a minute of a mix: the equal vote's peaks on the search edges are not answers")
    {
        auto x = pnst::programme ((int) (60.0 * kSR), 89, kSR);
        auto lp1 = pnst::Biquad::lowPass (kSR, 300.0, 0.7071), lp2 = lp1;
        for (auto& v : x) v = lp2.process (lp1.process (v));
        auto y = delayed (x, kTrueDelay);
        std::mt19937 rng (3);
        std::normal_distribution<float> noise (0.0f, 1.0e-3f);
        for (auto& v : y) v += noise (rng);
        const auto run = estimateOverTime (x, y, kSR);
        CHECK (run.held == kTrueDelay);
        CHECK (run.heldChanges <= 1);
    }
}

TEST_CASE ("Analysis: the fine pass gives no answer when the delay lies outside its search")
{
    // A coarse answer three bins off: the correlation rises towards the edge
    // of the search range, and that edge is not the delay.
    const int n = an::requiredLagSamples (kSR) + 4800;
    const auto pre  = hits (n);
    const auto post = delayed (pre, 2048);
    const int  B    = (int) (kSR / 1000.0);
    CHECK (an::lag::fineLag (pre.data(), post.data(), n, kSR, 2048 + 3 * B, B) == -1);
    CHECK (an::lag::fineLag (pre.data(), post.data(), n, kSR, 2048 - 3 * B, B) == -1);
    CHECK (an::lag::fineLag (pre.data(), post.data(), n, kSR, 2048 + B, B) == 2048);
}

TEST_CASE ("Analysis: no delay estimate once the newest half second is silent")
{
    // The transport stopped: the coarse pass still sees music, the fine pass
    // only silence, so there's nothing to place the lag within a bin.
    const int n = an::requiredLagSamples (kSR);
    auto pre = pnst::programme (n, 11, kSR);
    std::fill (pre.end() - (int) (0.7 * kSR), pre.end(), 0.0f);
    const auto post = delayed (pre, kTrueDelay);
    CHECK (an::estimateLag (pre.data(), post.data(), n, kSR) == -1);
}

TEST_CASE ("Analysis: gain reduction of aligned audio")
{
    const int n = 4800;
    const auto pre = hits (n);

    SUBCASE ("identical signals read 0")
    {
        const auto gr = an::gainReduction (pre.data(), pre.data(), n, 1440);
        CHECK (gr.audible);
        CHECK (gr.meanDb == 0.0f);
        CHECK (gr.minDb  == 0.0f);
    }
    SUBCASE ("half the level reads about -6 dB everywhere")
    {
        const auto post = delayed (pre, 0, 0.5f);
        const auto gr   = an::gainReduction (pre.data(), post.data(), n, 1440);
        CHECK (gr.meanDb == doctest::Approx (-6.02).epsilon (0.01));
        CHECK (gr.minDb  == doctest::Approx (-6.02).epsilon (0.01));
    }
    SUBCASE ("a brief cut anywhere in the stretch shows as the deepest window")
    {
        auto post = pre;
        for (int i = 0; i < 1440; ++i) post[(size_t) i] *= 0.25f;   // oldest window only, -12 dB
        const auto gr = an::gainReduction (pre.data(), post.data(), n, 1440);
        CHECK (gr.minDb == doctest::Approx (-12.04).epsilon (0.01));
        CHECK (gr.meanDb > gr.minDb);
    }
    SUBCASE ("silence is not audible")
    {
        std::vector<float> quiet ((size_t) n, 1.0e-5f);
        CHECK_FALSE (an::gainReduction (quiet.data(), quiet.data(), n, 1440).audible);
    }
}

TEST_CASE ("Analysis: waveform shape changes are named correctly")
{
    const int n = 2400;   // 50 ms
    const auto x = sine (n, 220.0, 0.7f);
    auto through = [&] (auto f)
    {
        std::vector<float> y ((size_t) n);
        for (int i = 0; i < n; ++i) y[(size_t) i] = f (x[(size_t) i]);
        return an::classifyShape (an::measureShape (x.data(), n), an::measureShape (y.data(), n));
    };

    CHECK (through ([] (float v) { return v; })        == an::ShapeChange::Unchanged);
    CHECK (through ([] (float v) { return 0.5f * v; }) == an::ShapeChange::Unchanged);   // quieter, same shape
    for (float drive : { 1.5f, 2.5f })
        CHECK (through ([drive] (float v) { return std::tanh (drive * v); }) == an::ShapeChange::Rounded);
    for (float ceiling : { 0.6f, 0.5f, 0.35f })
        CHECK (through ([ceiling] (float v) { return std::clamp (v, -ceiling, ceiling); }) == an::ShapeChange::HardClip);
    CHECK (through ([] (float v) { return v * v * v; }) == an::ShapeChange::Sharper);   // expander-like
}

// kevin-jenkins/biltroy-bench-backlog#169: the Attack/Release step (a 1 kHz
// tone stepping between -10 and -40 dBFS every half second) through a
// compressor. The tone alone is the same half a period off, inverted: the
// delay must still read the plugin's, not half a period.
using pnst::levelStep;
using pnst::levelSteps;
using pnst::compressAt;
using pnst::dynamicsAt;

// The step's delay estimates over time, as the tracker takes them, through a LagHold.
LagRun stepLagOverTime (const std::vector<float>& pre, const std::vector<float>& post, double sr, double toneHz = 1000.0)
{
    LagRun run;
    an::LagHold hold (sr);
    const int need = an::requiredLagSamples (sr);
    const int step = (int) std::lround (an::kLagEstimateIntervalMs * 1.0e-3 * sr);
    for (int end = need; end <= (int) pre.size(); end += step)
    {
        const int e = an::stepLag (pre.data() + end - need, post.data() + end - need, need, sr, toneHz);
        if (e < 0) continue;
        ++run.estimates[e];
        const int h = hold.offer (e);
        if (run.held >= 0 && h != run.held) ++run.heldChanges;
        run.held = h;
    }
    return run;
}

TEST_CASE ("Analysis: the Attack/Release step through a compressor reads the compressor's delay, not half a period (#169)")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (int latency : { 0, 1, 64, 1000 })
        {
            CAPTURE (sr); CAPTURE (latency);
            const auto pre  = levelStep ((int) (30.0 * sr), sr);
            const auto post = delayed (compressAt (pre, sr), latency);
            const auto run  = stepLagOverTime (pre, post, sr);
            REQUIRE_FALSE (run.estimates.empty());
            for (auto [e, count] : run.estimates) { CAPTURE (e); CAPTURE (count); CHECK (e == latency); }
            CHECK (run.held == latency);
        }
}

TEST_CASE ("Analysis: the step's delay through a plugin that flips the tone, or only changes its level (#169)")
{
    const double sr = 48000.0;
    const auto pre = levelStep ((int) (10.0 * sr), sr);
    const int need = an::requiredLagSamples (sr);
    auto flipped = delayed (compressAt (pre, sr), 64);
    for (auto& v : flipped) v = -v;
    CHECK (an::stepLag (pre.data(), flipped.data(), need, sr, 1000.0) == 64);
    const auto quieter = delayed (pre, 64, 0.1f);
    CHECK (an::stepLag (pre.data(), quieter.data(), need, sr, 1000.0) == 64);
}

TEST_CASE ("Analysis: no step delay from a steady tone, silence, or a step too small (#169)")
{
    const double sr = 48000.0;
    const int need = an::requiredLagSamples (sr);
    const auto tone = sine (need, 1000.0, 0.3f);
    CHECK (an::stepLag (tone.data(), tone.data(), need, sr, 1000.0) == -1);
    const std::vector<float> silent ((size_t) need, 0.0f);
    CHECK (an::stepLag (silent.data(), silent.data(), need, sr, 1000.0) == -1);
    const auto small = levelStep (need, sr, -10.0, -16.0);   // a 6 dB step
    CHECK (an::stepLag (small.data(), small.data(), need, sr, 1000.0) == -1);
}

// What the step's delay must survive (#169): every estimate the plugin's
// delay or none, never a steady stretch of tone or the step's next cycle.
// mustAnswer: and at least one.
void checkStepRun (const std::vector<float>& pre, const std::vector<float>& post, double sr, int latency,
                   double toneHz = 1000.0, bool mustAnswer = true)
{
    const auto run = stepLagOverTime (pre, post, sr, toneHz);
    if (mustAnswer) CHECK_FALSE (run.estimates.empty());
    for (auto [e, count] : run.estimates) { CAPTURE (e); CAPTURE (count); CHECK (e == latency); }
    if (mustAnswer) CHECK (run.held == latency);
}

TEST_CASE ("Analysis: the step's delay at other tones, through compressors fast and slow (#169)")
{
    // Under 500 Hz a compressor's gain moves too much within a period to
    // time the edge, and no delay is read (once it locked about 250 ms out).
    // Above, it is through a compressor slow enough to pass the edge's first
    // period (10 ms attack); a faster one gives none. Never a wrong one.
    for (double sr : { 44100.0, 48000.0 })
        for (double hz : { 100.0, 200.0, 500.0, 1000.0, 2000.0, 8000.0 })
            for (double attackMs : { 0.1, 3.0, 10.0, 30.0 })
                for (int latency : { 0, 64 })
                {
                    CAPTURE (sr); CAPTURE (hz); CAPTURE (attackMs); CAPTURE (latency);
                    const auto pre = levelSteps ((int) (12.0 * sr), sr, { -10.0, -40.0 }, 0.5, hz);
                    checkStepRun (pre, delayed (compressAt (pre, sr, attackMs), latency), sr, latency, hz,
                                  hz >= 1000.0 && attackMs >= 10.0);
                }
}

TEST_CASE ("Analysis: a short step cycle doesn't read as a cycle of delay, either way (#169)")
{
    // A cycle within the search: no answer, since a delay a cycle out
    // matches as well as the truth (once, a plugin delay of 6000 read 1200).
    // Past it, the delay is read.
    const double sr = 48000.0;
    for (double seconds : { 0.05, 0.1, 0.2 })
        for (int latency : { 0, 30, 4800, 6000, 9000 })
        {
            CAPTURE (seconds); CAPTURE (latency);
            const bool readable = 2.0 * seconds > an::kMaxLagMs * 1.0e-3 + 0.001;
            const auto pre = levelSteps ((int) (8.0 * sr), sr, { -10.0, -40.0 }, seconds);
            checkStepRun (pre, delayed (pre, latency), sr, latency, 1000.0, readable);
            checkStepRun (pre, delayed (compressAt (pre, sr), latency), sr, latency, 1000.0, readable);
        }
}

// A gate's or an expander's gain swings as the step's edge passes: the delay
// can't be told from the opening, and none is given (once it read up to 3 ms).
TEST_CASE ("Analysis: no wrong step delay through a gate or an expander opening after the edge (#169)")
{
    for (double sr : { 44100.0, 48000.0 })
        for (int latency : { 0, 64 })
        {
            CAPTURE (sr); CAPTURE (latency);
            const auto pre = levelStep ((int) (12.0 * sr), sr);
            for (double attackMs : { 1.0, 5.0, 10.0 })
            {
                CAPTURE (attackMs);
                checkStepRun (pre, delayed (dynamicsAt (pre, sr, -30.0, 100.0, attackMs, 50.0, true), latency), sr, latency,
                              1000.0, false);
            }
            checkStepRun (pre, delayed (dynamicsAt (pre, sr, -30.0, 2.0, 20.0, 100.0, true), latency), sr, latency, 1000.0, false);
        }
}

TEST_CASE ("Analysis: a step of three levels reads the delay at both rises, and none inside the middle level (#169)")
{
    for (double sr : { 44100.0, 48000.0 })
        for (int latency : { 0, 64 })
        {
            CAPTURE (sr); CAPTURE (latency);
            const auto pre = levelSteps ((int) (12.0 * sr), sr, { -40.0, -25.0, -10.0 });
            checkStepRun (pre, delayed (pre, latency), sr, latency);
            checkStepRun (pre, delayed (compressAt (pre, sr), latency), sr, latency);
        }
}

TEST_CASE ("Analysis: a gap in Pre's capture during the step is no edge (#169)")
{
    for (double sr : { 44100.0, 48000.0 })
    {
        CAPTURE (sr);
        const int latency = 64;
        const auto pre = levelStep ((int) (12.0 * sr), sr);
        const auto post = delayed (compressAt (pre, sr), latency);
        auto gappy = pre;   // a block of Pre missing every second, in the loud part
        for (int s = 0; s + 1 < 12; ++s)
        {
            const size_t at = (size_t) ((s + 0.2) * sr);
            std::fill (gappy.begin() + (long) at, gappy.begin() + (long) at + 512, 0.0f);
        }
        checkStepRun (gappy, post, sr, latency);
    }
}
