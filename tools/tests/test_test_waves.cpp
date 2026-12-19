// Pre's square, saw and triangle test waves: band-limited, at the
// level asked for, and read by the Waveform tab's shape verdict as a sine is.
#include "doctest.h"
#include "helpers.h"
#include "Pre/PreProcessor.h"
#include "Pre/TestWave.h"
#include "Engines/Analysis.h"
#include "Dsp/Fft.h"

#include <cmath>
#include <functional>
#include <atomic>
#include <thread>
#include <utility>
#include <vector>
#include "waits.h"

namespace
{
using Wave = scope::TestWaveGenerator;
constexpr uint32_t kWaves[] = { scope::ToneSquare, scope::ToneSaw, scope::ToneTriangle };
const char* waveName (uint32_t s) { return s == scope::ToneSquare ? "square" : s == scope::ToneSaw ? "saw" : "triangle"; }

constexpr int kN = 1 << 17;   // the analysis frame

// A tone on an odd bin of the frame: it, and each harmonic, repeats exactly
// once in it, and nothing folded from past Nyquist lands on a harmonic.
double onBin (double hz, double sr)
{
    int b = (int) std::lround (hz * kN / sr);
    if (b % 2 == 0) ++b;
    return b * sr / kN;
}

// The worst part of the spectrum that isn't one of the wave's harmonics
// below Nyquist, in dB re the wave's peak (an amplitude spectrum of the
// frame: a full-scale sine on a bin reads 0 dB).
double worstStrayDb (const std::vector<float>& x, double hz, double sr, double peak)
{
    std::vector<double> re (x.begin(), x.end()), im (x.size(), 0.0);
    scope::analysis::fftInPlace (re, im);
    const int bin = (int) std::lround (hz * kN / sr);
    double worst = 0.0;
    for (int k = 1; k < kN / 2; ++k)
    {
        if (k % bin == 0) continue;   // a harmonic, below Nyquist by the frame's own range
        worst = std::max (worst, std::hypot (re[(size_t) k], im[(size_t) k]) * 2.0 / kN);
    }
    return 20.0 * std::log10 (std::max (worst, 1.0e-20) / peak);
}

// The wave as played once its table is made: asked for, made (as Pre's
// worker would), then played.
std::vector<float> render (uint32_t shape, double hz, double sr, double amp, int n, int warm = 0)
{
    Wave w;
    float none = 0.0f;
    w.render (&none, 0, shape, hz, sr, amp);
    w.build();
    std::vector<float> x ((size_t) (n + warm));
    // In uneven blocks, as a host plays it: the phase carries across.
    for (int at = 0, blk = 97; at < n + warm; at += blk, blk = blk == 97 ? 512 : 97)
        w.render (x.data() + at, std::min (blk, n + warm - at), shape, hz, sr, amp);
    return { x.begin() + warm, x.end() };
}

float peakOf (const std::vector<float>& x)
{
    float p = 0.0f;
    for (float v : x) p = std::max (p, std::abs (v));
    return p;
}
} // namespace

TEST_CASE ("Test waves: nothing past Nyquist folds back, to -100 dB, at 44.1, 48 and 96 kHz")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (uint32_t shape : kWaves)
            for (double want : { 20.0, 110.0, 1000.0, 5000.0, 15000.0 })
            {
                const double hz = onBin (want, sr);
                CAPTURE (sr); CAPTURE (waveName (shape)); CAPTURE (hz);
                const auto x = render (shape, hz, sr, 0.5, kN);
                const double db = worstStrayDb (x, hz, sr, 0.5);
                CHECK (db < -100.0);
            }
}

TEST_CASE ("Test waves: the series has every harmonic its table holds, and none past them")
{
    // The table's own spectrum: harmonic k as the series has it, scaled.
    for (uint32_t shape : kWaves)
    {
        CAPTURE (waveName (shape));
        const double sr = scopetest::kSR, hz = 1000.0;
        CHECK (Wave::harmonicsBelowNyquist (hz, sr) == 23);   // 23 kHz is the last under 24
        CHECK (Wave::harmonicsBelowNyquist (12000.0, sr) == 1);
        CHECK (Wave::harmonicsBelowNyquist (24000.0, sr) == 0);
        const auto x = render (shape, onBin (hz, sr), sr, 1.0, kN);
        std::vector<double> re (x.begin(), x.end()), im (x.size(), 0.0);
        scope::analysis::fftInPlace (re, im);
        const int bin = (int) std::lround (onBin (hz, sr) * kN / sr);
        const double h1 = std::hypot (re[(size_t) bin], im[(size_t) bin]);
        const int held = Wave::tableHarmonics (23);   // 20: the ladder step under 23
        REQUIRE (held == 20);
        for (int k = 2; k * bin < kN / 2; ++k)
        {
            CAPTURE (k);
            const double want = k > held ? 0.0 : std::abs (Wave::seriesAmp (shape, k) / Wave::seriesAmp (shape, 1));
            const double got  = std::hypot (re[(size_t) (k * bin)], im[(size_t) (k * bin)]) / h1;
            if (want > 0.0) CHECK (got == doctest::Approx (want).epsilon (1.0e-3));
            else            CHECK (got < 1.0e-5);
        }
    }
}

TEST_CASE ("Test waves: each peaks at LEVEL, and never over it")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (uint32_t shape : kWaves)
            for (double levelDb : { -6.0, 0.0, -20.0 })
                for (double hz : { 997.0, 110.3, 6007.0 })
                {
                    CAPTURE (sr); CAPTURE (waveName (shape)); CAPTURE (levelDb); CAPTURE (hz);
                    const double amp = std::pow (10.0, levelDb / 20.0);
                    // A second of it: the samples fall at every part of the cycle.
                    const auto x = render (shape, hz, sr, amp, (int) sr);
                    const double peakDb = 20.0 * std::log10 (peakOf (x));
                    CHECK (peakDb <= levelDb + 0.001);
                    // The sample peak finds the wave's peak; few samples a cycle can miss it a little.
                    CHECK (peakDb >= levelDb - (hz > 5000.0 ? 0.5 : 0.05));
                }
}

TEST_CASE ("Test waves: Pre plays the wave the command asks for, at its tone and level, at any rate")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (uint32_t shape : kWaves)
        {
            CAPTURE (sr); CAPTURE (waveName (shape));
            std::atomic<int> passes { 0 };   // the worker's, each begun before it builds; outlives it
            PreProcessor pre;
            pre.setWaveBuilderHookForTest ([&passes] { ++passes; });
            pre.setRateAndBufferSizeDetails (sr, 512);
            pre.prepareToPlay (sr, 512);
            scope::CmdBlock cmd {};
            cmd.testToneActive = 1; cmd.toneShape = shape;
            cmd.testToneFrequency = onBin (440.0, sr); cmd.testToneLevelDb = -6.0;
            pre.setTestCommand (cmd);
            std::vector<float> x;
            juce::AudioBuffer<float> buf (2, 512);
            juce::MidiBuffer midi;
            // Its worker makes the table off the audio thread: silence until
            // it's in, then the whole wave from the next block. After each
            // block, a worker pass begun after it has built what it asked for.
            scopetest::waitUntil ([&] { return pre.testWaveHarmonicsForTest() > 0; }, [&]
            {
                pre.processBlock (buf, midi);
                const int seen = passes.load();
                scopetest::waitUntil ([&] { return passes.load() >= seen + 2; });
            });
            using G = scope::TestWaveGenerator;
            REQUIRE (pre.testWaveHarmonicsForTest() == G::tableHarmonics (G::harmonicsBelowNyquist (cmd.testToneFrequency, sr)));
            while ((int) x.size() < kN)
            {
                buf.clear();
                pre.processBlock (buf, midi);
                for (int i = 0; i < 512; ++i) x.push_back (buf.getSample (0, i));
                CHECK (buf.getSample (1, 100) == buf.getSample (0, 100));   // both channels, in phase
            }
            x.resize ((size_t) kN);
            CHECK (20.0 * std::log10 (peakOf (x)) == doctest::Approx (-6.0).epsilon (0.01));
            CHECK (worstStrayDb (x, cmd.testToneFrequency, sr, 0.501187) < -100.0);
            pre.releaseResources();
        }
}

TEST_CASE ("Test waves: a shape Pre doesn't know plays the sine, and a stop starts the next wave at phase 0")
{
    PreProcessor pre;
    pre.setRateAndBufferSizeDetails (scopetest::kSR, 512);
    pre.prepareToPlay (scopetest::kSR, 512);
    scope::CmdBlock cmd {};
    cmd.testToneActive = 1; cmd.toneShape = 99; cmd.testToneFrequency = 1000.0; cmd.testToneLevelDb = -6.0;
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> buf (1, 512);
    juce::MidiBuffer midi;
    pre.processBlock (buf, midi);
    CHECK (buf.getSample (0, 11) == doctest::Approx (0.501187 * std::sin (2.0 * 3.14159265358979 * 1000.0 * 12 / scopetest::kSR)).epsilon (1.0e-4));
    cmd.toneShape = scope::ToneSquare;
    pre.setTestCommand (cmd);
    scopetest::waitUntil ([&] { return pre.testWaveHarmonicsForTest() > 0; }, [&] { pre.processBlock (buf, midi); juce::Thread::sleep (2); });
    REQUIRE (pre.testWaveHarmonicsForTest() > 0);
    cmd.testToneActive = 0;
    pre.setTestCommand (cmd);
    pre.processBlock (buf, midi);
    cmd.testToneActive = 1;
    pre.setTestCommand (cmd);
    pre.processBlock (buf, midi);
    // From phase 0 again, the whole square: its first sample is its value at 0.
    CHECK (std::abs (buf.getSample (0, 0)) < 1.0e-6f);
    CHECK (buf.getSample (0, 5) > 0.3f);
    pre.releaseResources();
}

TEST_CASE ("Test waves: the tables' harmonics: a ladder one step under what fits")
{
    using G = scope::TestWaveGenerator;
    CHECK (G::tableHarmonics (0) == 0);
    CHECK (G::tableHarmonics (1) == 1);
    for (int top = 1; top <= G::kMaxSize / 2; ++top)
    {
        CAPTURE (top);
        const int t = G::tableHarmonics (top);
        REQUIRE (t >= 1);
        REQUIRE (t <= top);                                  // band-limited wherever asked
        if (top >= 16) REQUIRE (t >= 0.84 * top - 1);         // at most two eighth-octaves short
        REQUIRE (G::tableHarmonics (top + 1) >= t);           // a lower tone never gets fewer
    }
    CHECK (G::tableHarmonics (23) == 20);
}

TEST_CASE ("Test waves: while a new table is made, what plays is still band-limited")
{
    const double sr = scopetest::kSR;
    Wave w;
    std::vector<float> x (512);
    // Nothing made yet: silent, so the wave starts at phase 0 when it is.
    w.render (x.data(), 512, scope::ToneSaw, 1000.0, sr, 0.5);
    CHECK (w.playingHarmonics() == -1);
    CHECK (peakOf (x) == 0.0f);
    REQUIRE (w.build());
    w.render (x.data(), 512, scope::ToneSaw, 1000.0, sr, 0.5);   // 23 fit: the table has 20
    CHECK (w.playingHarmonics() == 20);
    CHECK (std::abs (x[0]) < 1.0e-6f);                           // from phase 0
    // Down a little: the same step. Played on, nothing to make.
    w.render (x.data(), 512, scope::ToneSaw, 990.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 20);
    CHECK_FALSE (w.build());
    // Up a step: 21 fit, the 20 playing still do. Played on while the next is made.
    w.render (x.data(), 512, scope::ToneSaw, 1100.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 20);
    REQUIRE (w.build());
    w.render (x.data(), 512, scope::ToneSaw, 1100.0, sr, 0.5);
    CHECK (w.playingHarmonics() >= 1);    // rising: perhaps fewer, as the tone may go on up
    CHECK (w.playingHarmonics() <= 21);
    // Held still, it settles on the ladder's table for the tone.
    auto settle = [&] (uint32_t shape, double hz)
    {
        for (int i = 0; i < 12; ++i) { w.render (x.data(), 512, shape, hz, sr, 0.5); w.build(); }
        w.render (x.data(), 512, shape, hz, sr, 0.5);
    };
    settle (scope::ToneSaw, 1100.0);
    CHECK (w.playingHarmonics() == 19);
    // A leap up: 11 fit. The fundamental until the new one is in, at the level.
    w.render (x.data(), 512, scope::ToneSaw, 2000.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 0);
    CHECK (peakOf (x) <= 0.5f);
    CHECK (peakOf (x) > 0.49f);   // 24 samples a cycle: the nearest lands just under the peak
    settle (scope::ToneSaw, 2000.0);
    CHECK (w.playingHarmonics() == scope::TestWaveGenerator::tableHarmonics (11));
    // Another wave while playing: never the last one's table; its
    // fundamental bridges, never a gap.
    w.render (x.data(), 512, scope::ToneSquare, 2000.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 0);
    CHECK (peakOf (x) > 0.49f);
    REQUIRE (w.build());
    w.render (x.data(), 512, scope::ToneSquare, 2000.0, sr, 0.5);
    CHECK (w.playingHarmonics() == scope::TestWaveGenerator::tableHarmonics (11));
    // And the same table never made twice.
    CHECK_FALSE (w.build());
    // Back to the saw: its table is the other one, handed over as it is.
    const int made = w.tablesMade();
    w.render (x.data(), 512, scope::ToneSaw, 2000.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 0);
    REQUIRE (w.build());
    CHECK (w.tablesMade() == made);
    w.render (x.data(), 512, scope::ToneSaw, 2000.0, sr, 0.5);
    CHECK (w.playingHarmonics() == scope::TestWaveGenerator::tableHarmonics (11));
    // A stop, then a start: silent until a table of the wave is in, then from phase 0.
    w.reset();
    w.render (x.data(), 512, scope::ToneTriangle, 2000.0, sr, 0.5);
    CHECK (w.playingHarmonics() == -1);
    CHECK (peakOf (x) == 0.0f);
    // A tone over Nyquist (a low rate): silent, nothing asked for.
    w.render (x.data(), 512, scope::ToneSquare, 20000.0, 32000.0, 0.5);
    CHECK (peakOf (x) == 0.0f);
    CHECK_FALSE (w.build());
}

// A drag of TONE as a host's UI sends it: a step every 16 ms, whatever the
// buffer, with Pre's worker looking every 5 ms. What plays, against what
// would fit: the share of harmonics, and any block of the fundamental alone.
struct DragResult { int bridged = 0, over = 0; double meanShare = 0.0, minShare = 1.0; };

DragResult drag (double sr, int n, double step, double from, double to, bool zeroBlocks, double step2 = 0.0)
{
    using G = scope::TestWaveGenerator;
    Wave w;
    std::vector<float> x ((size_t) n);
    w.render (x.data(), n, scope::ToneSaw, from, sr, 0.5);
    w.build();
    const long stepEvery = (long) (0.016 * sr), lookEvery = (long) (0.005 * sr);
    DragResult r;
    int counted = 0, steps = 0;
    double hz = from;
    long nextStep = stepEvery, nextLook = lookEvery;
    for (long t = 0; hz < to; t += n)
    {
        if (t >= nextStep)
        {
            hz *= (step2 > 0.0 && steps % 2 == 1) ? step2 : step; ++steps; nextStep += stepEvery;
            if (zeroBlocks) w.render (x.data(), 0, scope::ToneSaw, hz, sr, 0.5);   // a host's empty block brings it
        }
        w.render (x.data(), n, scope::ToneSaw, hz, sr, 0.5);
        if (t >= nextLook) { w.build(); nextLook += lookEvery; }
        r.over += peakOf (x) > 0.5f * 1.0001f;
        if (steps < (step2 > 0.0 ? 3 : 2)) continue;   // the first step of each size can't be foreseen
        r.bridged += w.playingHarmonics() <= 0;
        const double share = (double) std::max (0, w.playingHarmonics()) / G::harmonicsBelowNyquist (hz, sr);
        r.meanShare += share; r.minShare = std::min (r.minShare, share); ++counted;
    }
    r.meanShare /= std::max (1, counted);
    return r;
}

TEST_CASE ("Test waves: a drag of TONE upward plays the wave with most of its harmonics, at any buffer")
{
    for (double sr : { 48000.0, 96000.0 })
        for (int n : { 32, 64, 512 })
            for (double step : { 1.03, 1.1, 1.3 })
                for (bool zero : { false, true })
                {
                    CAPTURE (sr); CAPTURE (n); CAPTURE (step); CAPTURE (zero);
                    const auto r = drag (sr, n, step, 100.0, 5000.0, zero);
                    CAPTURE (r.meanShare); CAPTURE (r.minShare);
                    CHECK (r.bridged == 0);
                    CHECK (r.over == 0);
                    CHECK (r.meanShare >= 0.6);
                    CHECK (r.minShare >= 0.4);   // near 5 kHz a few harmonics: 3 of 7 at worst
                }
    // Steps not alike: a creep then a flick, as uneven mouse events give.
    for (double sr : { 48000.0, 96000.0 })
        for (int n : { 64, 512 })
            for (auto [a, b] : { std::pair { 1.02, 1.25 }, std::pair { 1.01, 1.3 } })
            {
                CAPTURE (sr); CAPTURE (n); CAPTURE (a); CAPTURE (b);
                const auto r = drag (sr, n, a, 100.0, 5000.0, false, b);
                CAPTURE (r.meanShare); CAPTURE (r.minShare);
                CHECK (r.bridged == 0);
                CHECK (r.over == 0);
                CHECK (r.meanShare >= 0.6);
                CHECK (r.minShare >= 0.25);   // near 5 kHz: 1 of 4 at worst
            }
}

TEST_CASE ("Test waves: one leap of TONE keeps at least half what fits, never a sine for long")
{
    // 100 to 200 Hz at once: the leap itself bridges until its table is in,
    // then the wave, holding at least half the harmonics while the hold lasts.
    using G = scope::TestWaveGenerator;
    for (int n : { 32, 512 })
    {
        CAPTURE (n);
        Wave w;
        std::vector<float> x ((size_t) n);
        w.render (x.data(), n, scope::ToneSquare, 100.0, scopetest::kSR, 0.5);
        w.build();
        w.render (x.data(), n, scope::ToneSquare, 100.0, scopetest::kSR, 0.5);
        w.render (x.data(), n, scope::ToneSquare, 200.0, scopetest::kSR, 0.5);
        w.build();
        const int fit = G::harmonicsBelowNyquist (200.0, scopetest::kSR);
        for (int i = 0; i < (int) (0.08 * scopetest::kSR) / n; ++i)
        {
            w.render (x.data(), n, scope::ToneSquare, 200.0, scopetest::kSR, 0.5);
            w.build();
            CHECK (w.playingHarmonics() >= 0.4 * fit);
        }
        CHECK (w.playingHarmonics() == G::tableHarmonics (fit));   // the hold over: the full table
    }
}

TEST_CASE ("Test waves: a turn of TONE plays the wave all the way, never a sine")
{
    // 1 Hz a block, 100 to 600 Hz and back, with a table made after each
    // block (Pre's worker looks every 5 ms; a block at 48 kHz is 10.7 ms).
    for (uint32_t shape : kWaves)
    {
        CAPTURE (waveName (shape));
        Wave w;
        std::vector<float> x (512);
        w.render (x.data(), 512, shape, 100.0, scopetest::kSR, 0.5);
        w.build();
        int sine = 0, over = 0;
        auto step = [&] (double hz)
        {
            w.render (x.data(), 512, shape, hz, scopetest::kSR, 0.5);
            sine += w.playingHarmonics() <= 0;
            over += peakOf (x) > 0.5f * 1.0001f;
            w.build();
        };
        for (double hz = 100.0; hz <= 600.0; hz += 1.0) step (hz);
        for (double hz = 600.0; hz >= 100.0; hz -= 1.0) step (hz);
        CHECK (sine == 0);
        CHECK (over == 0);
    }
}

TEST_CASE ("Test waves: the worker never writes the table playing, and the peak never passes LEVEL")
{
    // The worker making tables flat out while the audio thread changes the
    // wave and its tone every block: a table written as it plays would be
    // heard unscaled, well over the level.
    Wave w;
    std::atomic<bool> stop { false };
    std::thread worker ([&] { while (! stop.load()) w.build(); });
    std::vector<float> x (64);
    const uint32_t shapes[] = { scope::ToneSaw, scope::ToneSquare, scope::ToneTriangle };
    float worst = 0.0f;
    long blocks = 0;
    const auto until = juce::Time::getMillisecondCounterHiRes() + 1500.0;
    while (juce::Time::getMillisecondCounterHiRes() < until)
        for (int i = 0; i < 4000; ++i, ++blocks)
        {
            w.render (x.data(), 64, shapes[(blocks / 7) % 3], 50.0 + (double) ((blocks * 37) % 3000), scopetest::kSR, 0.5);
            worst = std::max (worst, peakOf (x));
        }
    stop = true;
    worker.join();
    CAPTURE (blocks);
    CHECK (worst <= 0.5f * 1.0001f);
}

TEST_CASE ("Test waves: a sine between two waves leaves nothing behind for the next")
{
    // A saw at 100 Hz, the sine at 1 kHz, then a square at 1 kHz: the square
    // is the square at 1 kHz, not a step down from the saw's 100 Hz, and it
    // goes on from the sine without a gap.
    using G = scope::TestWaveGenerator;
    PreProcessor pre;
    pre.setRateAndBufferSizeDetails (scopetest::kSR, 512);
    pre.prepareToPlay (scopetest::kSR, 512);
    scope::CmdBlock cmd {};
    cmd.testToneActive = 1; cmd.toneShape = scope::ToneSaw; cmd.testToneFrequency = 100.0; cmd.testToneLevelDb = -6.0;
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> buf (1, 512);
    juce::MidiBuffer midi;
    scopetest::waitUntil ([&] { return pre.testWaveHarmonicsForTest() > 0; }, [&] { pre.processBlock (buf, midi); juce::Thread::sleep (2); });
    REQUIRE (pre.testWaveHarmonicsForTest() > 0);
    cmd.toneShape = scope::ToneSine; cmd.testToneFrequency = 1000.0;
    pre.setTestCommand (cmd);
    for (int i = 0; i < 5; ++i) pre.processBlock (buf, midi);
    cmd.toneShape = scope::ToneSquare;
    pre.setTestCommand (cmd);
    pre.processBlock (buf, midi);
    CHECK (pre.testWaveHarmonicsForTest() == 0);    // from the sine: its fundamental bridges, no gap
    CHECK (std::abs (buf.getSample (0, 300)) > 0.0f);
    scopetest::waitUntil ([&] { return pre.testWaveHarmonicsForTest() > 0; }, [&] { pre.processBlock (buf, midi); juce::Thread::sleep (2); });
    CHECK (pre.testWaveHarmonicsForTest() == G::tableHarmonics (G::harmonicsBelowNyquist (1000.0, scopetest::kSR)));
    pre.releaseResources();
}

// The Waveform tab's verdict reads Pre's shape against Post's. On a wave it
// must say what it says on a sine: unchanged for a clean plugin, flat tops
// for a hard clipper, rounder peaks for a soft one.
TEST_CASE ("Test waves: the Waveform tab's shape verdict reads each wave as it reads a sine")
{
    using scope::analysis::ShapeChange;
    const double sr = scopetest::kSR;
    const int n = (int) (0.05 * sr);   // the tab's 50 ms
    const std::function<double (double)> clean = [] (double x) { return 0.7 * x; };
    const std::function<double (double)> hard  = [] (double x) { return std::max (-0.3, std::min (0.3, x)); };
    const std::function<double (double)> soft  = [] (double x) { return std::tanh (2.0 * x) / 2.0; };
    for (uint32_t shape : { (uint32_t) scope::ToneSine, (uint32_t) scope::ToneSquare, (uint32_t) scope::ToneSaw, (uint32_t) scope::ToneTriangle })
        for (double hz : { 100.0, 1000.0 })
        {
            CAPTURE (shape); CAPTURE (hz);
            std::vector<float> pre;
            if (shape == scope::ToneSine)
                for (int i = 0; i < n; ++i) pre.push_back ((float) (0.5 * std::sin (2.0 * 3.14159265358979 * hz * i / sr)));
            else
                pre = render (shape, hz, sr, 0.5, n, 4096);
            const auto through = [&pre] (const std::function<double (double)>& f)
            {
                std::vector<float> y (pre.size());
                for (size_t i = 0; i < pre.size(); ++i) y[i] = (float) f (pre[i]);
                return y;
            };
            const auto sPre = scope::analysis::measureShape (pre.data(), n);
            const auto verdict = [&] (const std::function<double (double)>& f)
            {
                const auto y = through (f);
                return scope::analysis::classifyShape (sPre, scope::analysis::measureShape (y.data(), n));
            };
            CHECK (verdict (clean) == ShapeChange::Unchanged);
            CHECK (verdict (hard)  == ShapeChange::HardClip);
            CHECK (verdict (soft)  == ShapeChange::Rounded);
        }
}
