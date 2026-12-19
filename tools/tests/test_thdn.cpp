// THD+N with a floor readout.
//
// THD+N is everything in the band except the fundamental, over the
// fundamental, read from one frame (the coherent average cancels noise).
// References come from closed forms: a sine of amplitude A plus white noise
// of deviation s reads s * sqrt(band / Nyquist) / (A / sqrt 2).
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "Engines/Thdn.h"

#include <functional>
#include <memory>
#include <random>
#include <vector>

using P = PostProcessor;
namespace an = scope::analysis;

namespace
{
// A THD+N reading against the noise put in, dB.
constexpr double kThdnTolDb = 0.5;

const double kPi = 3.14159265358979323846;
double db (double a) { return 20.0 * std::log10 (std::max (a, 1.0e-15)); }

// Runs a snapped tone through `plugin` (plus `noise`) into the processor.
P::HarmResult runThdn (double sr, double amp, int frames, double noiseSd, double h2 = 0.0, int band = 0,
                       double preNoise = 0.0)   // Pre's noise, as a fraction of Post's
{
    P proc;
    proc.prepareToPlay (sr, 4800);
    proc.setThdnBand (band);
    const double hz = proc.setHarmonicsTone (1000.0, 20.0 * std::log10 (amp), true);
    const int N = an::harmonicsFftSize (sr, 1000.0);
    std::mt19937 rng (77);
    std::normal_distribution<double> g (0.0, 1.0);
    double phase = 0.0;
    const double inc = 2.0 * kPi * hz / sr;
    std::vector<float> pre (4800), post (4800);
    const long total = (long) N * (frames + P::kHarmWarmup);
    for (long done = 0; done < total; )
    {
        const int n = (int) std::min<long> (4800, total - done);
        for (int i = 0; i < n; ++i)
        {
            phase += inc;
            if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
            const double x = amp * std::sin (phase);
            const double nz = noiseSd * g (rng);
            pre [(size_t) i] = (float) (x + preNoise * nz);
            post[(size_t) i] = (float) (x + h2 * amp * std::sin (2.0 * phase) + nz);
        }
        proc.injectHarmonicsBlock (pre.data(), post.data(), n);
        done += n;
    }
    P::HarmResult r;
    proc.getHarmonics (r);
    return r;
}

std::vector<double> spectrumOf (const std::vector<double>& x)
{
    std::vector<double> amp;
    an::amplitudeSpectrum (x.data(), (int) x.size(), amp);
    return amp;
}
} // namespace

TEST_CASE ("THD+N: a sine plus known noise reads within 0.5 dB")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (double target : { -40.0, -60.0, -90.0 })
        {
            CAPTURE (sr); CAPTURE (target);
            const double amp  = 0.5;
            const auto&  band = an::kThdnBands[0];
            const double frac = (std::min (band.hiHz, sr / 2) - band.loHz) / (sr / 2);
            const double sd   = std::pow (10.0, target / 20.0) * (amp / std::sqrt (2.0)) / std::sqrt (frac);
            // Many frames: the coherent average would have cancelled the noise
            // by now; THD+N must still see all of it.
            const auto r = runThdn (sr, amp, 12, sd);
            REQUIRE (r.thdnPost().valid);
            CHECK (std::abs (r.thdnPost().db - target) < kThdnTolDb);
            CHECK (r.thdnPost().hiHz == doctest::Approx (std::min (band.hiHz, sr / 2)));
            CHECK_FALSE (an::thdnAtFloor (r.thdnPre(), r.thdnPost(), false));
            CHECK (r.thdnPre().db < target - 40.0);   // Pre: the clean tone, the floor
        }
}

TEST_CASE ("THD+N: with no noise it is the THD")
{
    const auto r = runThdn (scopetest::kSR, 0.5, 3, 0.0, 0.001);   // H2 at -60 dB
    REQUIRE (r.thdnPost().valid);
    CHECK (r.thdnPost().db == doctest::Approx (-60.0).epsilon (0.005));
    CHECK (db (r.post.thdPct / 100.0) == doctest::Approx (r.thdnPost().db).epsilon (0.005));
}

TEST_CASE ("THD+N: readings within 6 dB of the floor are marked")
{
    // Post no worse than Pre (the same noise on both): at the floor.
    const double sd = 1.0e-4;
    const auto same = runThdn (scopetest::kSR, 0.5, 3, sd, 0.0, 0, 1.0);
    REQUIRE (same.thdnPre().valid);
    REQUIRE (same.thdnPost().valid);
    CHECK (std::abs (same.thdnPost().db - same.thdnPre().db) < 1.0);
    CHECK (an::thdnAtFloor (same.thdnPre(), same.thdnPost(), false));
    // 4 dB over the floor: still marked. 8 dB: not.
    const auto four  = runThdn (scopetest::kSR, 0.5, 3, sd, 0.0, 0, std::pow (10.0, -4.0 / 20.0));
    CHECK (four.thdnPost().db - four.thdnPre().db == doctest::Approx (4.0).epsilon (0.05));
    CHECK (an::thdnAtFloor (four.thdnPre(), four.thdnPost(), false));
    const auto eight = runThdn (scopetest::kSR, 0.5, 3, sd, 0.0, 0, std::pow (10.0, -8.0 / 20.0));
    CHECK (eight.thdnPost().db - eight.thdnPre().db == doctest::Approx (8.0).epsilon (0.05));
    CHECK_FALSE (an::thdnAtFloor (eight.thdnPre(), eight.thdnPost(), false));
    // Post far over a clean Pre: not.
    const auto clear = runThdn (scopetest::kSR, 0.5, 3, sd);
    CHECK_FALSE (an::thdnAtFloor (clear.thdnPre(), clear.thdnPost(), false));
}

TEST_CASE ("THD+N: the band is selectable")
{
    // A tone at 1 kHz with a spur at 21 kHz (48 kHz): outside 20 Hz-20 kHz,
    // inside 22 kHz and Nyquist.
    const double sr = scopetest::kSR;
    const int n = an::harmonicsFftSize (sr, 1000.0);
    const double f0 = an::coherentToneHz (1000.0, sr, n);
    const double fs = 21000.0;
    std::vector<double> x ((size_t) n);
    for (int i = 0; i < n; ++i)
        x[(size_t) i] = 0.5 * std::sin (2.0 * kPi * f0 * i / sr) + 0.0005 * std::sin (2.0 * kPi * fs * i / sr);
    const auto amp = spectrumOf (x);
    const auto in20  = an::measureThdn (amp, n, sr, f0, an::kThdnBands[0].loHz, an::kThdnBands[0].hiHz);
    const auto in22  = an::measureThdn (amp, n, sr, f0, an::kThdnBands[1].loHz, an::kThdnBands[1].hiHz);
    const auto inNyq = an::measureThdn (amp, n, sr, f0, an::kThdnBands[2].loHz, an::kThdnBands[2].hiHz);
    REQUIRE (in20.valid); REQUIRE (in22.valid); REQUIRE (inNyq.valid);
    CHECK (in20.db < -120.0);
    CHECK (in22.db  == doctest::Approx (-60.0).epsilon (0.005));
    CHECK (inNyq.db == doctest::Approx (-60.0).epsilon (0.005));
    CHECK (inNyq.hiHz == sr / 2);

    // And through the processor: the band set is the band read.
    for (int b = 0; b < an::kNumThdnBands; ++b)
    {
        const auto r = runThdn (sr, 0.5, 2, 1.0e-4, 0.0, b);
        CHECK (r.thdnPost().loHz == an::kThdnBands[b].loHz);
        CHECK (r.thdnPost().hiHz == std::min (an::kThdnBands[b].hiHz, sr / 2));
    }
}

TEST_CASE ("THD+N: nothing measured, nothing read")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, 512);
    P::HarmResult r;
    proc.getHarmonics (r);
    CHECK_FALSE (r.thdnPre().valid);
    CHECK_FALSE (r.thdnPost().valid);
    CHECK_FALSE (an::thdnAtFloor (r.thdnPre(), r.thdnPost(), false));
    // An empty band, or a tone past Nyquist.
    std::vector<double> amp (4097, 1.0e-3);
    CHECK_FALSE (an::measureThdn (amp, 8192, scopetest::kSR, 1000.0, 5000.0, 4000.0).valid);
    CHECK_FALSE (an::measureThdn (amp, 8192, scopetest::kSR, 30000.0, 20.0, 20000.0).valid);
}

TEST_CASE ("THD+N: the noise under the fundamental's notch is counted")
{
    // In a narrow band the notch (15 bins) is a large part of it: leaving
    // its noise out would read low.
    const double sr = scopetest::kSR;
    const int n = an::harmonicsFftSize (sr, 1000.0);
    const double f0 = an::coherentToneHz (1000.0, sr, n);
    std::mt19937 rng (5);
    std::normal_distribution<double> g (0.0, 1.0);
    const double sd = 1.0e-3;
    std::vector<double> x ((size_t) n);
    for (int i = 0; i < n; ++i) x[(size_t) i] = 0.5 * std::sin (2.0 * kPi * f0 * i / sr) + sd * g (rng);
    const auto amp = spectrumOf (x);
    const double lo = 950.0, hi = 1050.0;
    const auto t = an::measureThdn (amp, n, sr, f0, lo, hi);
    REQUIRE (t.valid);
    const double expect = db (sd * std::sqrt ((hi - lo) / (sr / 2)) / (0.5 / std::sqrt (2.0)));
    CHECK (std::abs (t.db - expect) < kThdnTolDb);
}

namespace
{
// Feeds whole frames one at a time (after the warm-up), the noise's
// deviation per frame from `sdOf`, and returns THD+N after each frame.
std::vector<double> perFrame (double sr, int frames, const std::function<double (int)>& sdOf)
{
    auto procPtr = std::make_unique<P>();
    auto& proc = *procPtr;
    proc.prepareToPlay (sr, 4800);
    const double hz = proc.setHarmonicsTone (1000.0, -6.0, true);
    const int N = an::harmonicsFftSize (sr, 1000.0);
    std::mt19937 rng (91);
    std::normal_distribution<double> g (0.0, 1.0);
    double phase = 0.0;
    const double inc = 2.0 * kPi * hz / sr;
    std::vector<float> pre ((size_t) N), post ((size_t) N);
    std::vector<double> out;
    for (int f = -P::kHarmWarmup; f < frames; ++f)
    {
        const double sd = sdOf (std::max (f, 0));
        for (int i = 0; i < N; ++i)
        {
            phase += inc;
            if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
            const double x = 0.5 * std::sin (phase);
            pre [(size_t) i] = (float) x;
            post[(size_t) i] = (float) (x + sd * g (rng));
        }
        proc.injectHarmonicsBlock (pre.data(), post.data(), N);
        if (f < 0) continue;
        P::HarmResult r;
        proc.getHarmonics (r);
        REQUIRE (r.thdnPost().valid);
        out.push_back (r.thdnPost().db);
    }
    return out;
}
} // namespace

TEST_CASE ("THD+N: a steady sine plus noise holds within 0.2 dB from frame to frame")
{
    const auto r = perFrame (scopetest::kSR, 12, [] (int) { return 3.9e-4; });   // about -60 dB
    for (size_t i = (size_t) an::kThdnFrames; i < r.size(); ++i)
    {
        CAPTURE (i);
        CHECK (std::abs (r[i] - r[i - 1]) <= 0.2);
        CHECK (std::abs (r[i] - -60.0) < kThdnTolDb);
    }
}

TEST_CASE ("THD+N: a level change shows within about a second, fully after the average")
{
    // Noise 10 dB up from frame 6. A frame is 0.68 s at 48 kHz: the first
    // frame after the change is a power average of old and new (+7.4 dB),
    // the next is all new. Averaging dB instead would read +5.
    const auto r = perFrame (scopetest::kSR, 9, [] (int f) { return f < 6 ? 3.9e-4 : 3.9e-4 * std::sqrt (10.0); });
    const double before = r[5];
    CHECK (r[6] - before == doctest::Approx (10.0 * std::log10 (5.5)).epsilon (0.04));
    CHECK (r[7] - before == doctest::Approx (10.0).epsilon (0.03));
    CHECK (r[8] - before == doctest::Approx (10.0).epsilon (0.03));
}

TEST_CASE ("THD+N: frames combine by power")
{
    an::ThdnPower p[2];
    p[0].valid = p[1].valid = true;
    p[0].fund = p[1].fund = 1.0;
    p[0].rest = 1.0e-6; p[1].rest = 1.0e-5;
    const auto t = an::thdnFrom (p, 2);
    REQUIRE (t.valid);
    CHECK (t.db == doctest::Approx (10.0 * std::log10 (5.5e-6)));
    p[1].valid = false;                       // an invalid frame is left out
    CHECK (an::thdnFrom (p, 2).db == doctest::Approx (-60.0));
}

TEST_CASE ("THD+N: the band is saved with the project")
{
    juce::MemoryBlock state;
    {
        auto p = std::make_unique<P>();
        p->prepareToPlay (scopetest::kSR, 512);
        p->setThdnBand (2);
        p->getStateInformation (state);
    }
    auto q = std::make_unique<P>();
    q->prepareToPlay (scopetest::kSR, 512);
    CHECK (q->thdnBand() == 0);
    q->setStateInformation (state.getData(), (int) state.getSize());
    CHECK (q->thdnBand() == 2);

    // A project from before the THD+N band (no band), or with a band this build
    // doesn't know, gets the default: not the band the instance had (a
    // preset recall into a live instance must not carry it over).
    auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    REQUIRE (xml != nullptr);
    xml->removeAttribute ("thdnBand");
    juce::MemoryBlock old;
    juce::AudioProcessor::copyXmlToBinary (*xml, old);
    auto r = std::make_unique<P>();
    r->setThdnBand (1);
    r->setStateInformation (old.getData(), (int) old.getSize());
    CHECK (r->thdnBand() == 0);
    r->setThdnBand (1);
    xml->setAttribute ("thdnBand", "40-15k");
    juce::MemoryBlock unknown;
    juce::AudioProcessor::copyXmlToBinary (*xml, unknown);
    r->setStateInformation (unknown.getData(), (int) unknown.getSize());
    CHECK (r->thdnBand() == 0);
}

TEST_CASE ("THD+N: after a restart, only the new run's frames count")
{
    // A new tone level restarts the measurement: the first reading after
    // it must not average in a frame from before.
    auto procPtr = std::make_unique<P>();
    auto& proc = *procPtr;
    const double sr = scopetest::kSR;
    proc.prepareToPlay (sr, 4800);
    const int N = an::harmonicsFftSize (sr, 1000.0);
    std::mt19937 rng (3);
    std::normal_distribution<double> g (0.0, 1.0);
    double phase = 0.0;
    std::vector<float> pre ((size_t) N), post ((size_t) N);
    auto feed = [&] (double hz, double amp, double sd, int frames)
    {
        const double inc = 2.0 * kPi * hz / sr;
        for (int f = 0; f < frames; ++f)
        {
            for (int i = 0; i < N; ++i)
            {
                phase += inc;
                if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
                const double x = amp * std::sin (phase);
                pre [(size_t) i] = (float) x;
                post[(size_t) i] = (float) (x + sd * g (rng));
            }
            proc.injectHarmonicsBlock (pre.data(), post.data(), N);
        }
    };
    const double hz = proc.setHarmonicsTone (1000.0, -6.0, true);
    feed (hz, 0.5, 1.0e-2, P::kHarmWarmup + 3);          // noisy: about -32 dB
    proc.setHarmonicsTone (1000.0, -12.0, true);          // restart
    feed (hz, 0.25, 1.0e-4, P::kHarmWarmup + 1);          // clean: about -64 dB
    P::HarmResult r;
    proc.getHarmonics (r);
    REQUIRE (r.frames == 1);
    REQUIRE (r.thdnPost().valid);
    CHECK (r.thdnPost().db < -60.0);
}

TEST_CASE ("THD+N: every band is in each result, so a band change needs no re-read")
{
    const auto r = runThdn (scopetest::kSR, 0.5, 3, 3.9e-4);
    for (int b = 0; b < an::kNumThdnBands; ++b)
    {
        CAPTURE (b);
        CHECK (r.thdnPostBand[(size_t) b].valid);
        CHECK (r.thdnPostBand[(size_t) b].loHz == an::kThdnBands[b].loHz);
    }
    // White noise: the wider band reads more of it.
    CHECK (r.thdnPostBand[2].db > r.thdnPostBand[0].db + 0.3);
}

TEST_CASE ("THD+N: each frame is analysed once, at its own run's tone")
{
    auto procPtr = std::make_unique<P>();
    auto& proc = *procPtr;
    const double sr = scopetest::kSR;
    proc.prepareToPlay (sr, 4800);
    const double hz = proc.setHarmonicsTone (1000.0, -6.0, true);
    const int N = an::harmonicsFftSize (sr, 1000.0);
    std::mt19937 rng (8);
    std::normal_distribution<double> g (0.0, 1.0);
    double phase = 0.0;
    std::vector<float> pre ((size_t) N), post ((size_t) N);
    auto feed = [&] (int frames)
    {
        for (int f = 0; f < frames; ++f)
        {
            for (int i = 0; i < N; ++i)
            {
                phase += 2.0 * kPi * hz / sr;
                if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
                const double x = 0.5 * std::sin (phase);
                pre [(size_t) i] = (float) x;
                post[(size_t) i] = (float) (x + 3.9e-4 * g (rng));
            }
            proc.injectHarmonicsBlock (pre.data(), post.data(), N);
        }
    };
    feed (P::kHarmWarmup + 2);
    P::HarmResult r;
    proc.getHarmonics (r);
    const auto first = proc.thdnAnalysedForTest();
    CHECK (first == 4u);                       // 2 frames x Pre and Post
    CHECK (proc.thdnInlineForTest() == 1u);    // no worker: analysed in line
    proc.getHarmonics (r);                     // nothing new: nothing FFT'd
    CHECK (proc.thdnAnalysedForTest() == first);
    feed (1);
    proc.getHarmonics (r);                     // one new frame each
    CHECK (proc.thdnAnalysedForTest() == first + 2u);
    const double before = r.thdnPost().db;
    CHECK (std::abs (before - -60.0) < kThdnTolDb);

    // The tone knob moved with the tone off: the frames held are still the
    // 1 kHz run's, and read as such (not at the new frequency, which once
    // gave +180 dB).
    proc.setHarmonicsTone (2000.0, -6.0, false);
    P::HarmResult r2;
    proc.getHarmonics (r2);
    REQUIRE (r2.thdnPost().valid);
    CHECK (r2.thdnPost().db == doctest::Approx (before));

    // Frames not read before the knob moved (the editor closed meanwhile):
    // analysed now, still at their own tone.
    feed (2);
    proc.setHarmonicsTone (500.0, -6.0, false);
    P::HarmResult r3;
    proc.getHarmonics (r3);
    REQUIRE (r3.thdnPost().valid);
    CHECK (std::abs (r3.thdnPost().db - -60.0) < kThdnTolDb);
}

TEST_CASE ("THD+N: the floor mark has hysteresis")
{
    an::Thdn pre, post;
    pre.valid = post.valid = true;
    pre.db = -100.0;
    post.db = -94.5;                                  // 5.5 dB over
    CHECK (an::thdnAtFloor (pre, post, false));
    post.db = -93.0;                                  // 7 dB: held, once marked
    CHECK (an::thdnAtFloor (pre, post, true));
    CHECK_FALSE (an::thdnAtFloor (pre, post, false));
    post.db = -92.0;                                  // 8 dB: released
    CHECK_FALSE (an::thdnAtFloor (pre, post, true));
    post.db = -108.0;                                 // 8 dB under: a cleaner Post isn't the floor
    CHECK_FALSE (an::thdnAtFloor (pre, post, false));
    post.db = -104.0;                                 // 4 dB under: can't be told apart
    CHECK (an::thdnAtFloor (pre, post, false));
    post.valid = false;
    CHECK_FALSE (an::thdnAtFloor (pre, post, true));
}

TEST_CASE ("THD+N: DC is not counted at 768 kHz")
{
    const double sr = 768000.0;
    const int n = an::harmonicsFftSize (sr, 1000.0);
    const double f0 = an::coherentToneHz (1000.0, sr, n);
    std::vector<double> x ((size_t) n);
    for (int i = 0; i < n; ++i) x[(size_t) i] = 0.5 * std::sin (2.0 * kPi * f0 * i / sr) + 0.01;
    const auto t = an::measureThdn (spectrumOf (x), n, sr, f0, 20.0, 20000.0);
    REQUIRE (t.valid);
    CHECK (t.db < -150.0);
}

TEST_CASE ("THD+N: with the worker on, a read does no FFT for it")
{
    // The editor turns the worker on, so the host's message thread pays only
    // for the two averages; THD+N's per-frame FFTs run on the worker, and its
    // generation tells the view to copy the new result.
    auto procPtr = std::make_unique<P>();
    auto& proc = *procPtr;
    const double sr = scopetest::kSR;
    proc.prepareToPlay (sr, 4800);
    const double hz = proc.setHarmonicsTone (1000.0, -6.0, true);
    const int N = an::harmonicsFftSize (sr, 1000.0);
    std::mt19937 rng (12);
    std::normal_distribution<double> g (0.0, 1.0);
    double phase = 0.0;
    std::vector<float> pre ((size_t) N), post ((size_t) N);
    auto feedFrame = [&]
    {
        for (int i = 0; i < N; ++i)
        {
            phase += 2.0 * kPi * hz / sr;
            if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
            const double x = 0.5 * std::sin (phase);
            pre [(size_t) i] = (float) x;
            post[(size_t) i] = (float) (x + 3.9e-4 * g (rng));
        }
        proc.injectHarmonicsBlock (pre.data(), post.data(), N);
    };
    // Polls until `done` or the shared worker budget runs out.
    auto waitFor = [] (auto done)
    {
        const auto end = juce::Time::getMillisecondCounterHiRes() + scopetest::kWorkerWaitMs;
        bool ok = done();
        while (! ok && juce::Time::getMillisecondCounterHiRes() < end)
        {
            juce::Thread::sleep (10);
            ok = done();
        }
        return ok;
    };
    const uint32_t gen0 = proc.harmonicsThdnGeneration();
    for (int f = 0; f < P::kHarmWarmup + 2; ++f)
        feedFrame();
    // The worker starts once the frames are in. A frame that arrives while
    // the worker holds the frames' lock is lost (the audio thread never
    // waits), so starting it first would make the count depend on the
    // scheduler. Started now, its first pass analyses all four.
    proc.startHarmonicsBackground();
    // Wait (a low-priority thread on a busy machine can be slow) for the
    // worker to publish both frames of each channel.
    P::HarmResult r;
    waitFor ([&] { proc.getHarmonicsThdn (r); return proc.thdnAnalysedForTest() >= 4u && r.thdnPost().valid; });
    CHECK (proc.harmonicsThdnGeneration() != gen0);
    const auto analysed = proc.thdnAnalysedForTest();
    REQUIRE (analysed >= 4u);
    proc.getHarmonics (r);                         // the view's full read
    CHECK (proc.thdnAnalysedForTest() == analysed); // no FFT for THD+N on this thread
    CHECK (proc.thdnInlineForTest() == 0u);
    REQUIRE (r.thdnPost().valid);
    CHECK (std::abs (r.thdnPost().db - -60.0) < kThdnTolDb);

    // As in the plugin, frames keep coming while the worker runs: it sees
    // each new one and publishes again. One at a time, so a frame lost to
    // the worker's lock is simply followed by the next.
    const uint32_t gen1 = proc.harmonicsThdnGeneration();
    REQUIRE (waitFor ([&]
    {
        feedFrame();
        const auto until = juce::Time::getMillisecondCounterHiRes() + 500.0;
        while (juce::Time::getMillisecondCounterHiRes() < until)
        {
            if (proc.thdnAnalysedForTest() > analysed && proc.harmonicsThdnGeneration() != gen1) return true;
            juce::Thread::sleep (10);
        }
        return false;
    }));
    proc.getHarmonicsThdn (r);
    CHECK (proc.thdnInlineForTest() == 0u);
    REQUIRE (r.thdnPost().valid);
    CHECK (std::abs (r.thdnPost().db - -60.0) < kThdnTolDb);
}

TEST_CASE ("THD+N: the engine marks Post at the floor, with hysteresis across reads")
{
    // Pre carries noise sd, Post sd * g. Each read sees the last two frames.
    auto procPtr = std::make_unique<P>();
    auto& proc = *procPtr;
    const double sr = scopetest::kSR, sd = 1.0e-4;
    proc.prepareToPlay (sr, 4800);
    double hz = proc.setHarmonicsTone (1000.0, -6.0, true);
    const int N = an::harmonicsFftSize (sr, 1000.0);
    std::mt19937 rng (5);
    std::normal_distribution<double> g (0.0, 1.0);
    double phase = 0.0;
    std::vector<float> pre ((size_t) N), post ((size_t) N);
    auto feed = [&] (int frames, double overDb)
    {
        const double k = std::pow (10.0, overDb / 20.0);
        for (int f = 0; f < frames; ++f)
        {
            for (int i = 0; i < N; ++i)
            {
                phase += 2.0 * kPi * hz / sr;
                if (phase > 2.0 * kPi) phase -= 2.0 * kPi;
                const double x = 0.5 * std::sin (phase);
                pre [(size_t) i] = (float) (x + sd * g (rng));
                post[(size_t) i] = (float) (x + k * sd * g (rng));
            }
            proc.injectHarmonicsBlock (pre.data(), post.data(), N);
        }
    };
    auto read = [&]
    {
        P::HarmResult r;
        proc.getHarmonics (r);
        REQUIRE (r.thdnPost().valid);
        return r;
    };
    feed (P::kHarmWarmup + 2, 4.0);
    CHECK (read().thdnAtFloor());                    // 4 dB over: marked
    feed (2, 7.0);
    const auto held = read();
    CHECK (held.thdnPost().db - held.thdnPre().db == doctest::Approx (7.0).epsilon (0.05));
    CHECK (held.thdnAtFloor());                      // 7 dB: held, once marked
    CHECK (read().thdnAtFloor());                    // a read with no new frame keeps it
    feed (2, 9.0);
    CHECK_FALSE (read().thdnAtFloor());              // 9 dB: released
    feed (2, 7.0);
    CHECK_FALSE (read().thdnAtFloor());              // 7 dB, not marked before: not marked
    // A new run starts unmarked, whatever the last one ended on.
    feed (2, 4.0);
    REQUIRE (read().thdnAtFloor());
    hz = proc.setHarmonicsTone (1000.0, -7.0, true);   // a level change restarts the run
    feed (P::kHarmWarmup + 2, 7.0);
    CHECK_FALSE (read().thdnAtFloor());
}

TEST_CASE ("THD+N: an analysis a restart overtook publishes nothing")
{
    // Frames analysed, then the run restarts before they are published:
    // they are the old run's, and must not become the new run's reading.
    auto procPtr = std::make_unique<P>();
    auto& proc = *procPtr;
    const double sr = scopetest::kSR;
    proc.prepareToPlay (sr, 4800);
    const double hz = proc.setHarmonicsTone (1000.0, -6.0, true);
    bool restarted = false;
    REQUIRE (proc.harmonicsEngineForTest().setAfterAnalyseForTest ([&]
    {
        if (! restarted) { restarted = true; proc.resetHarmonics(); }
    }));
    const int N = an::harmonicsFftSize (sr, 1000.0);
    std::vector<float> x ((size_t) N);
    double phase = 0.0;
    for (int f = 0; f < P::kHarmWarmup + 2; ++f)
    {
        for (auto& s : x) { phase += 2.0 * kPi * hz / sr; s = (float) (0.5 * std::sin (phase)); }
        proc.injectHarmonicsBlock (x.data(), x.data(), N);
    }
    P::HarmResult r;
    proc.getHarmonics (r);
    REQUIRE (restarted);
    CHECK_FALSE (r.thdnPost().valid);
    CHECK (proc.harmonicsEngineForTest().setAfterAnalyseForTest ({}));
}

TEST_CASE ("THD+N: a frame finished before the audio thread takes a reset is not counted")
{
    // The reset lands mid-block (or its try-lock fails): the frame that
    // finishes in that block is the old settings', and must not become the
    // new run's THD+N (or its average).
    auto procPtr = std::make_unique<P>();
    auto& proc = *procPtr;
    auto& eng = proc.harmonicsEngineForTest();
    eng.setManualAnalysisForTest();
    const double sr = scopetest::kSR;
    proc.prepareToPlay (sr, 4800);
    const double hz = proc.setHarmonicsTone (1000.0, -6.0, true);
    const int N = an::harmonicsFftSize (sr, 1000.0);
    std::vector<float> x ((size_t) N);
    double phase = 0.0;
    auto frame = [&] { for (auto& s : x) { phase += 2.0 * kPi * hz / sr; s = (float) (0.5 * std::sin (phase)); } };
    for (int f = 0; f < P::kHarmWarmup + 2; ++f) { frame(); proc.injectHarmonicsBlock (x.data(), x.data(), N); }
    eng.analysePending();
    P::HarmResult r;
    proc.getHarmonics (r);
    REQUIRE (r.thdnPost().valid);
    proc.resetHarmonics();
    frame();
    eng.injectWithoutResetForTest (x.data(), x.data(), N);
    eng.analysePending();
    proc.getHarmonics (r);
    CHECK (r.frames == 0);
    CHECK_FALSE (r.thdnPost().valid);
}

// Not low: removing Scope waits for the THD+N worker to stop, and a busy
// machine can leave a low-priority thread seconds without running.
TEST_CASE ("THD+N: the worker runs at normal priority")
{
    scope::HarmonicsEngine e;
    e.prepare (scopetest::kSR);
    e.startBackground();
    const auto end = juce::Time::getMillisecondCounterHiRes() + 60000.0;
    while (e.workerRanAtForTest() < 0 && juce::Time::getMillisecondCounterHiRes() < end) juce::Thread::sleep (1);
    CHECK (e.workerRanAtForTest() == static_cast<int> (juce::Thread::Priority::normal));
    e.stopBackground();
}
