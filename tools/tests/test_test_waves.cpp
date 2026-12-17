// Pre's square, saw and triangle test waves (#67): band-limited, at the
// level asked for, and read by the Waveform tab's shape verdict as a sine is.
#include "doctest.h"
#include "helpers.h"
#include "../../PlugNspectrPre/Source/PluginProcessor.h"
#include "../../PlugNspectrPre/Source/PnsTestWave.h"
#include "PnsAnalysis.h"
#include "PnsFft.h"

#include <cmath>
#include <functional>
#include <vector>

namespace
{
using Wave = pns::TestWaveGenerator;
constexpr uint32_t kWaves[] = { pns::ToneSquare, pns::ToneSaw, pns::ToneTriangle };
const char* waveName (uint32_t s) { return s == pns::ToneSquare ? "square" : s == pns::ToneSaw ? "saw" : "triangle"; }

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
    pns::analysis::fftInPlace (re, im);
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

TEST_CASE ("Test waves (#67): nothing past Nyquist folds back, to -100 dB, at 44.1, 48 and 96 kHz")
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

TEST_CASE ("Test waves (#67): the series has every harmonic it should, and none past Nyquist")
{
    // The table's own spectrum: harmonic k as the series has it, scaled.
    for (uint32_t shape : kWaves)
    {
        CAPTURE (waveName (shape));
        const double sr = 48000.0, hz = 1000.0;
        CHECK (Wave::harmonicsBelowNyquist (hz, sr) == 23);   // 23 kHz is the last under 24
        CHECK (Wave::harmonicsBelowNyquist (12000.0, sr) == 1);
        CHECK (Wave::harmonicsBelowNyquist (24000.0, sr) == 0);
        const auto x = render (shape, onBin (hz, sr), sr, 1.0, kN);
        std::vector<double> re (x.begin(), x.end()), im (x.size(), 0.0);
        pns::analysis::fftInPlace (re, im);
        const int bin = (int) std::lround (onBin (hz, sr) * kN / sr);
        const double h1 = std::hypot (re[(size_t) bin], im[(size_t) bin]);
        for (int k = 2; k * bin < kN / 2; ++k)
        {
            CAPTURE (k);
            const double want = std::abs (Wave::seriesAmp (shape, k) / Wave::seriesAmp (shape, 1));
            const double got  = std::hypot (re[(size_t) (k * bin)], im[(size_t) (k * bin)]) / h1;
            if (want > 0.0) CHECK (got == doctest::Approx (want).epsilon (1.0e-3));
            else            CHECK (got < 1.0e-5);
        }
    }
}

TEST_CASE ("Test waves (#67): each peaks at LEVEL, and never over it")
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

TEST_CASE ("Test waves (#67): Pre plays the wave the command asks for, at its tone and level, at any rate")
{
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (uint32_t shape : kWaves)
        {
            CAPTURE (sr); CAPTURE (waveName (shape));
            PlugNspectrPreProcessor pre;
            pre.setRateAndBufferSizeDetails (sr, 512);
            pre.prepareToPlay (sr, 512);
            pns::PNS_CmdBlock cmd {};
            cmd.testToneActive = 1; cmd.toneShape = shape;
            cmd.testToneFrequency = onBin (440.0, sr); cmd.testToneLevelDb = -6.0;
            pre.setTestCommand (cmd);
            std::vector<float> x;
            juce::AudioBuffer<float> buf (2, 512);
            juce::MidiBuffer midi;
            // Its worker makes the table off the audio thread: the fundamental
            // plays until it's in, then the whole wave from the next block.
            for (int i = 0; i < 400 && pre.testWaveHarmonicsForTest() == 0; ++i)
            {
                pre.processBlock (buf, midi);
                juce::Thread::sleep (2);
            }
            REQUIRE (pre.testWaveHarmonicsForTest() == pns::TestWaveGenerator::harmonicsBelowNyquist (cmd.testToneFrequency, sr));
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

TEST_CASE ("Test waves (#67): a shape Pre doesn't know plays the sine, and a stop starts the next wave at phase 0")
{
    PlugNspectrPreProcessor pre;
    pre.setRateAndBufferSizeDetails (48000.0, 512);
    pre.prepareToPlay (48000.0, 512);
    pns::PNS_CmdBlock cmd {};
    cmd.testToneActive = 1; cmd.toneShape = 99; cmd.testToneFrequency = 1000.0; cmd.testToneLevelDb = -6.0;
    pre.setTestCommand (cmd);
    juce::AudioBuffer<float> buf (1, 512);
    juce::MidiBuffer midi;
    pre.processBlock (buf, midi);
    CHECK (buf.getSample (0, 11) == doctest::Approx (0.501187 * std::sin (2.0 * 3.14159265358979 * 1000.0 * 12 / 48000.0)).epsilon (1.0e-4));
    cmd.toneShape = pns::ToneSquare;
    pre.setTestCommand (cmd);
    for (int i = 0; i < 400 && pre.testWaveHarmonicsForTest() == 0; ++i) { pre.processBlock (buf, midi); juce::Thread::sleep (2); }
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

TEST_CASE ("Test waves (#67): while a new table is made, what plays is still band-limited")
{
    const double sr = 48000.0;
    Wave w;
    std::vector<float> x (512);
    // Nothing made yet: the fundamental alone, at the level.
    w.render (x.data(), 512, pns::ToneSaw, 1000.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 0);
    CHECK (peakOf (x) == doctest::Approx (0.5).epsilon (1.0e-3));
    REQUIRE (w.build());
    w.render (x.data(), 512, pns::ToneSaw, 1000.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 23);
    // Down a little: 24 fit now, and the 23 playing still fit. Played on.
    w.render (x.data(), 512, pns::ToneSaw, 990.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 23);
    REQUIRE (w.build());
    w.render (x.data(), 512, pns::ToneSaw, 990.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 24);
    // Up: the 24th would pass Nyquist. The fundamental until the new one is in.
    w.render (x.data(), 512, pns::ToneSaw, 1100.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 0);
    // Another wave: never the last one's table.
    REQUIRE (w.build());
    w.render (x.data(), 512, pns::ToneSquare, 1100.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 0);
    // A table made for a tone that has moved on again isn't played if it no longer fits.
    REQUIRE (w.build());                                         // the square at 1100 Hz: 21
    w.render (x.data(), 512, pns::ToneSquare, 1200.0, sr, 0.5);  // 19 fit now
    CHECK (w.playingHarmonics() == 0);
    // And the same table never made twice.
    REQUIRE (w.build());
    w.render (x.data(), 512, pns::ToneSquare, 1200.0, sr, 0.5);
    CHECK (w.playingHarmonics() == 19);
    CHECK_FALSE (w.build());
}

// The Waveform tab's verdict reads Pre's shape against Post's. On a wave it
// must say what it says on a sine: unchanged for a clean plugin, flat tops
// for a hard clipper, rounder peaks for a soft one.
TEST_CASE ("Test waves (#67): the Waveform tab's shape verdict reads each wave as it reads a sine")
{
    using pns::analysis::ShapeChange;
    const double sr = 48000.0;
    const int n = (int) (0.05 * sr);   // the tab's 50 ms
    const std::function<double (double)> clean = [] (double x) { return 0.7 * x; };
    const std::function<double (double)> hard  = [] (double x) { return std::max (-0.3, std::min (0.3, x)); };
    const std::function<double (double)> soft  = [] (double x) { return std::tanh (2.0 * x) / 2.0; };
    for (uint32_t shape : { (uint32_t) pns::ToneSine, (uint32_t) pns::ToneSquare, (uint32_t) pns::ToneSaw, (uint32_t) pns::ToneTriangle })
        for (double hz : { 100.0, 1000.0 })
        {
            CAPTURE (shape); CAPTURE (hz);
            std::vector<float> pre;
            if (shape == pns::ToneSine)
                for (int i = 0; i < n; ++i) pre.push_back ((float) (0.5 * std::sin (2.0 * 3.14159265358979 * hz * i / sr)));
            else
                pre = render (shape, hz, sr, 0.5, n, 4096);
            const auto through = [&pre] (const std::function<double (double)>& f)
            {
                std::vector<float> y (pre.size());
                for (size_t i = 0; i < pre.size(); ++i) y[i] = (float) f (pre[i]);
                return y;
            };
            const auto sPre = pns::analysis::measureShape (pre.data(), n);
            const auto verdict = [&] (const std::function<double (double)>& f)
            {
                const auto y = through (f);
                return pns::analysis::classifyShape (sPre, pns::analysis::measureShape (y.data(), n));
            };
            CHECK (verdict (clean) == ShapeChange::Unchanged);
            CHECK (verdict (hard)  == ShapeChange::HardClip);
            CHECK (verdict (soft)  == ShapeChange::Rounded);
        }
}
