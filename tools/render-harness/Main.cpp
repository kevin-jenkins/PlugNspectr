// ───────────────────────────────────────────────────────────────────────────
// PlugNspectrPost headless render harness
//
// Instantiates the real plugin editor, feeds it synthetic audio through the
// processor's test seam, ticks the editor's 60fps timer, and writes a sequence
// of PNG frames — all without a DAW or a live PlugNspectrPre.
//
// Usage:  PnsRenderHarness [scenario] [numFrames] [grDb]
//   scenario: "dynamics" (default) — quiet mix-bus-level signal with swelling
//             dynamics and a fixed gain reduction, to exercise the waveform + GR.
//   grDb:     simulated gain reduction in dB (default 1.4). e.g. 0.5 to check the
//             detector resolves small GR; 0 for a transparent (no-GR) pass.
// Output:  ./frames/frame_000.png …  (in the current working directory)
// ───────────────────────────────────────────────────────────────────────────
#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <cmath>
#include <iostream>

namespace
{
constexpr double kSampleRate = 48000.0;
constexpr int    kBlock      = 4800;   // 0.1s per injected frame

// Synthetic "mix bus" block: a ~-42 dBFS tone whose level swells over time, with
// the post signal attenuated by postGain to stand in for a fixed gain reduction.
void makeFrame (juce::AudioBuffer<float>& pre, juce::AudioBuffer<float>& post,
                double& phase, int frameIdx, float postGain, float& preDb, float& postDb)
{
    pre .setSize (1, kBlock, false, false, true);
    post.setSize (1, kBlock, false, false, true);

    const float env  = 0.30f * (1.0f + 0.5f * std::sin (frameIdx * 0.12f));   // ≈ -12 dBFS RMS, swelling
    const float freq = 220.0f;

    double preSq = 0.0, postSq = 0.0;
    for (int i = 0; i < kBlock; ++i)
    {
        const float s  = env * std::sin ((float) phase);
        phase += juce::MathConstants<double>::twoPi * freq / kSampleRate;
        const float ps = s;
        const float qs = s * postGain;   // post attenuated → simulated GR

        pre .setSample (0, i, ps);
        post.setSample (0, i, qs);
        preSq  += (double) ps * ps;
        postSq += (double) qs * qs;
    }

    preDb  = 20.0f * std::log10 (juce::jmax ((float) std::sqrt (preSq  / kBlock), 1.0e-6f));
    postDb = 20.0f * std::log10 (juce::jmax ((float) std::sqrt (postSq / kBlock), 1.0e-6f));
}

// ── Linear-measurement DSP verification ─────────────────────────────────────
// Feed the processor known Pre/Post pairs through injectMeasurementBlock and
// compare the measured transfer function against closed-form expectations.
void runLinearTest (PlugNspectrPostProcessor& proc)
{
    constexpr double sr  = kSampleRate;
    const     int    N   = proc.getEqFftSize();                       // 16384 by default
    constexpr int    blk = kBlock;                                   // 4800
    const double pi = juce::MathConstants<double>::pi;
    auto bin = [&] (double f) { return (int) std::lround (f * N / sr); };
    auto deg = [&] (float rad) { return rad * 180.0f / (float) pi; };

    juce::Random rng;
    std::vector<float> pre ((size_t) blk), post ((size_t) blk);
    PlugNspectrPostProcessor::MeasResult r;

    // 1) Flat gain ×0.5 (−6.02 dB), zero phase.
    proc.resetMeasurement();
    for (int b = 0; b < 400; ++b)
    {
        for (int i = 0; i < blk; ++i) { pre[(size_t) i] = rng.nextFloat() * 2.0f - 1.0f;
                                        post[(size_t) i] = pre[(size_t) i] * 0.5f; }
        proc.injectMeasurementBlock (pre.data(), post.data(), blk);
    }
    proc.getMeasurement (r);
    std::cout << "[gain x0.5]  frames=" << r.frames
              << "  mag@1k="   << r.magDb[bin (1000)] << " dB (exp -6.02)"
              << "  phase@1k="  << deg (r.phase[bin (1000)]) << " deg (exp 0)"
              << "  coh@1k="    << r.coh[bin (1000)] << "\n";

    // 2) Pure delay of 10 samples: flat magnitude, linear phase, constant
    //    group delay = 10/sr = 0.2083 ms.
    proc.resetMeasurement();
    {
        constexpr int D = 10;
        std::array<float, D> hist {}; int hp = 0;
        for (int b = 0; b < 400; ++b)
        {
            for (int i = 0; i < blk; ++i)
            {
                const float x = rng.nextFloat() * 2.0f - 1.0f;
                post[(size_t) i] = hist[(size_t) hp];   // x delayed by D
                hist[(size_t) hp] = x;
                hp = (hp + 1) % D;
                pre[(size_t) i] = x;
            }
            proc.injectMeasurementBlock (pre.data(), post.data(), blk);
        }
    }
    proc.getMeasurement (r);
    {
        const int k1 = bin (500), k2 = bin (1500);
        const double f1 = (double) k1 * sr / N, f2 = (double) k2 * sr / N;
        const double gdMs = -(r.phase[k2] - r.phase[k1]) / (2.0 * pi * (f2 - f1)) * 1000.0;
        std::cout << "[delay 10smp] mag@1k=" << r.magDb[bin (1000)] << " dB (exp ~0)"
                  << "  groupDelay=" << gdMs << " ms (exp 0.2083)"
                  << "  latency=" << r.latencySamples << " smp (exp 10)\n";
    }

    // 3) One-pole low-pass at fc=1000 Hz: −3 dB and −45° at fc.
    proc.resetMeasurement();
    {
        const double fc = 1000.0;
        const float  a  = (float) (1.0 - std::exp (-2.0 * pi * fc / sr));
        float y = 0.0f;
        for (int b = 0; b < 400; ++b)
        {
            for (int i = 0; i < blk; ++i)
            {
                const float x = rng.nextFloat() * 2.0f - 1.0f;
                y += a * (x - y);
                pre[(size_t) i] = x; post[(size_t) i] = y;
            }
            proc.injectMeasurementBlock (pre.data(), post.data(), blk);
        }
    }
    proc.getMeasurement (r);
    std::cout << "[1-pole LP fc=1k] mag@1k=" << r.magDb[bin (1000)] << " dB (exp ~-3)"
              << "  phase@1k=" << deg (r.phase[bin (1000)]) << " deg (exp ~-45)"
              << "  mag@4k=" << r.magDb[bin (4000)] << " dB (exp ~-12)\n";
}

// ── Dynamics transfer-curve verification ────────────────────────────────────
// Feed a static compressor (threshold -20 dB, 2:1) at swept input levels and
// check the measured output level per input bin.
void runDynamicsTest (PlugNspectrPostProcessor& proc)
{
    constexpr double sr  = kSampleRate;
    constexpr int    blk = kBlock;
    const double pi = juce::MathConstants<double>::pi;
    auto compOut = [] (double L) { return L <= -20.0 ? L : -20.0 + (L + 20.0) / 2.0; };

    proc.resetDynamics();
    std::vector<float> pre ((size_t) blk), post ((size_t) blk);
    double phase = 0.0;
    const double pinc = 2.0 * pi * 1000.0 / sr;

    for (int step = 0; step < 2400; ++step)
    {
        const double L = -55.0 + (step % 520) * 0.1;        // sweep -55..-3 dB, repeating
        if (L > -2.0) continue;
        const double amp  = std::pow (10.0, L / 20.0) * std::sqrt (2.0);   // sine peak for RMS=L
        const double gain = std::pow (10.0, (compOut (L) - L) / 20.0);
        for (int i = 0; i < blk; ++i)
        {
            phase += pinc; if (phase > 2.0 * pi) phase -= 2.0 * pi;
            const float s = (float) (amp * std::sin (phase));
            pre[(size_t) i]  = s;
            post[(size_t) i] = (float) (s * gain);
        }
        proc.injectDynamicsBlock (pre.data(), post.data(), blk);
    }

    PlugNspectrPostProcessor::DynResult d;
    proc.getDynamics (d);
    auto at = [&] (double L)
    {
        const int b = (int) std::lround ((L - PlugNspectrPostProcessor::kDynMinDb)
                                         / PlugNspectrPostProcessor::kDynBinW);
        return d.valid[(size_t) b] ? d.outDb[(size_t) b] : -999.0f;
    };
    std::cout << "[comp -20dB 2:1]  out@-40=" << at (-40) << " (exp -40)"
              << "  out@-20=" << at (-20) << " (exp -20)"
              << "  out@-10=" << at (-10) << " (exp -15)"
              << "  out@-4="  << at (-4)  << " (exp -12)\n";
}

// ── Attack/release envelope verification ────────────────────────────────────
// Drive a compressor (T=-20, 2:1, attack 10 ms, release 100 ms) with the level
// step and check the measured GR-vs-time against the expected one-pole curves.
void runEnvelopeTest (PlugNspectrPostProcessor& proc)
{
    constexpr double sr  = kSampleRate;
    constexpr int    blk = kBlock;
    const double pi = juce::MathConstants<double>::pi;
    const double T = -20.0, R = 2.0;
    const double atkCoef = 1.0 - std::exp (-1.0 / (0.010 * sr));
    const double relCoef = 1.0 - std::exp (-1.0 / (0.100 * sr));
    const uint32_t period = (uint32_t) sr, half = period / 2;

    proc.resetEnvelope();
    std::vector<float> pre ((size_t) blk), post ((size_t) blk);
    double phase = 0.0, gr = 0.0;
    const double pinc = 2.0 * pi * 1000.0 / sr;
    uint32_t pos = 0;

    for (int b = 0; b < 240; ++b)                       // ~20 cycles
    {
        const uint32_t blockStart = pos;
        for (int i = 0; i < blk; ++i)
        {
            const double levelDb = (pos < half) ? -10.0 : -40.0;
            const double amp     = std::pow (10.0, levelDb / 20.0) * std::sqrt (2.0);
            const double target  = (levelDb > T) ? (levelDb - T) * (1.0 - 1.0 / R) : 0.0;
            gr += (target - gr) * (target > gr ? atkCoef : relCoef);
            phase += pinc; if (phase > 2.0 * pi) phase -= 2.0 * pi;
            const float s = (float) (amp * std::sin (phase));
            pre[(size_t) i]  = s;
            post[(size_t) i] = (float) (s * std::pow (10.0, -gr / 20.0));
            if (++pos >= period) pos = 0;
        }
        proc.injectEnvelopeBlock (pre.data(), post.data(), blk, blockStart);
    }

    PlugNspectrPostProcessor::EnvResult e;
    proc.getEnvelope (e);
    auto at = [&] (double ms)
    {
        const int b = juce::jlimit (0, PlugNspectrPostProcessor::kEnvBins - 1,
                                    (int) (ms / 1000.0 * PlugNspectrPostProcessor::kEnvBins));
        return e.valid[(size_t) b] ? e.grDb[(size_t) b] : -999.0f;
    };
    std::cout << "[comp atk10 rel100]  GR@400ms=" << at (400) << " (exp ~5, steady)"
              << "  GR@10ms=" << at (10) << " (exp ~3.2, 1 atk TC)"
              << "  GR@900ms=" << at (900) << " (exp ~0)"
              << "  GR@600ms=" << at (600) << " (exp ~1.8, 1 rel TC)\n";
}

// ── THD-vs-frequency verification ───────────────────────────────────────────
// Sweep a tone with a fixed 5% 2nd harmonic and check the measured THD per freq.
void runThdTest (PlugNspectrPostProcessor& proc)
{
    constexpr double sr  = kSampleRate;
    constexpr int    blk = kBlock;
    const double pi = juce::MathConstants<double>::pi;
    const double a  = 0.05;                          // 2nd-harmonic amplitude → 5% THD

    proc.startThdSweepCycle();
    std::vector<float> post ((size_t) blk);
    double ph = 0.0;

    for (int pass = 0; pass < 3; ++pass)
        for (int s = 0; s < 100; ++s)
        {
            const double f   = 50.0 * std::pow (100.0, (double) s / 99.0);   // 50..5000 Hz log
            const double inc = 2.0 * pi * f / sr;
            for (int blkN = 0; blkN < 4; ++blkN)        // hold each frequency for 4 blocks
            {
                for (int i = 0; i < blk; ++i)
                {
                    ph += inc; if (ph > 2.0 * pi) ph -= 2.0 * pi;
                    post[(size_t) i] = (float) (std::sin (ph) + a * std::sin (2.0 * ph));
                }
                proc.injectThdSweepBlock (post.data(), blk, f);
            }
        }

    PlugNspectrPostProcessor::ThdResult r;
    proc.getThdSweep (r);
    auto at = [&] (double f)
    {
        const double t = std::log (f / (double) PlugNspectrPostProcessor::kThdLoHz)
                       / std::log ((double) PlugNspectrPostProcessor::kThdHiHz
                                   / PlugNspectrPostProcessor::kThdLoHz);
        const int b = juce::jlimit (0, PlugNspectrPostProcessor::kThdBins - 1,
                                    (int) std::lround (t * (PlugNspectrPostProcessor::kThdBins - 1)));
        return r.valid[(size_t) b] ? r.thdPct[(size_t) b] : -999.0f;
    };
    std::cout << "[THD 5% 2nd harm]  @100=" << at (100) << "  @500=" << at (500)
              << "  @1k=" << at (1000) << "  @3k=" << at (3000) << "  (exp ~5.0%)\n";
}
}

//==============================================================================
// program-render — README screenshots from real recordings.
//
//   RenderHarness program-render <tab> <audio file> <effect> <seconds> <start s> <out.png>
//
// Reads a WAV / FLAC as Pre, runs it through a small built-in "plugin" to make
// Post (with 128 samples of latency, as real plugins add), and drives the real
// analysis path (injectProgramBlock) and editor for <seconds> of audio before
// writing one PNG of the final state.
//
//   tab:    tone | dynamics | waveform | stereo | harmonics
//   effect: comp  4:1 compressor, -16 dBFS threshold, 5 / 150 ms
//           sat   tanh saturation (rounded peaks)
//           eq    +5 dB high shelf at 6 kHz, -4 dB bell at 350 Hz
//           wide  mid/side widener, side x1.4
//           tone  ignores the file: 1 kHz test tone through asymmetric saturation
//==============================================================================
namespace
{
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float process (float x)
    {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return (float) y;
    }
    // RBJ cookbook.
    static Biquad peak (double sr, double f, double q, double db)
    {
        const double A = std::pow (10.0, db / 40.0), w = juce::MathConstants<double>::twoPi * f / sr;
        const double al = std::sin (w) / (2.0 * q), c = std::cos (w), a0 = 1.0 + al / A;
        return { (1.0 + al * A) / a0, -2.0 * c / a0, (1.0 - al * A) / a0, -2.0 * c / a0, (1.0 - al / A) / a0 };
    }
    static Biquad highShelf (double sr, double f, double db)
    {
        const double A = std::pow (10.0, db / 40.0), w = juce::MathConstants<double>::twoPi * f / sr;
        const double c = std::cos (w), al = std::sin (w) / 2.0 * std::sqrt (2.0), sA = 2.0 * std::sqrt (A) * al;
        const double a0 = (A + 1) - (A - 1) * c + sA;
        return { A * ((A + 1) + (A - 1) * c + sA) / a0, -2 * A * ((A - 1) + (A + 1) * c) / a0,
                 A * ((A + 1) + (A - 1) * c - sA) / a0, 2 * ((A - 1) - (A + 1) * c) / a0,
                 ((A + 1) - (A - 1) * c - sA) / a0 };
    }
    static Biquad lowPass (double sr, double f, double q = 0.7071)
    {
        const double w = juce::MathConstants<double>::twoPi * f / sr;
        const double c = std::cos (w), al = std::sin (w) / (2.0 * q), a0 = 1.0 + al;
        return { (1.0 - c) / 2.0 / a0, (1.0 - c) / a0, (1.0 - c) / 2.0 / a0, -2.0 * c / a0, (1.0 - al) / a0 };
    }
};

void applyEffect (const juce::String& fx, juce::AudioBuffer<float>& b, double sr)
{
    const int n = b.getNumSamples();
    float* l = b.getWritePointer (0);
    float* r = b.getWritePointer (1);
    if (fx == "comp")
    {
        const double atk = 1.0 - std::exp (-1.0 / (0.005 * sr)), rel = 1.0 - std::exp (-1.0 / (0.150 * sr));
        double env = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double lvl = juce::Decibels::gainToDecibels ((double) juce::jmax (std::abs (l[i]), std::abs (r[i])), -120.0);
            const double over = juce::jmax (0.0, lvl + 16.0);
            const double target = over * (1.0 - 1.0 / 4.0);          // dB of cut
            env += (target - env) * (target > env ? atk : rel);
            const float g = (float) std::pow (10.0, -env / 20.0);
            l[i] *= g; r[i] *= g;
        }
    }
    else if (fx == "sat" || fx == "tone")
    {
        // Asymmetric bias adds even harmonics, as tape / tube emulations do.
        // The tone gets gentle, biased drive (a few % THD, mostly 2nd, like a
        // warm tape emulation); programme material gets enough to round peaks.
        const float bias  = fx == "tone" ? 0.35f : 0.0f;
        const float drive = fx == "tone" ? 0.7f  : 3.0f;
        for (float* ch : { l, r })
            for (int i = 0; i < n; ++i)
                ch[i] = (std::tanh (drive * ch[i] + bias) - std::tanh (bias)) / drive;
    }
    else if (fx == "eq")
    {
        for (float* ch : { l, r })
        {
            auto shelf = Biquad::highShelf (sr, 6000.0, 5.0);
            auto bell  = Biquad::peak (sr, 350.0, 1.0, -4.0);
            for (int i = 0; i < n; ++i) ch[i] = bell.process (shelf.process (ch[i]));
        }
    }
    else if (fx == "wide")
    {
        for (int i = 0; i < n; ++i)
        {
            const float m = 0.5f * (l[i] + r[i]), s = 0.7f * (l[i] - r[i]);
            l[i] = m + s; r[i] = m - s;
        }
    }
}

int runProgramRender (PlugNspectrPostProcessor& proc, const juce::StringArray& a)
{
    if (a.size() < 8) { std::cerr << "usage: program-render <tab> <file> <effect> <seconds> <start> <out.png>\n"; return 1; }
    const juce::String tab = a[2], fx = a[4];
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (juce::File (a[3])));
    if (rd == nullptr) { std::cerr << "cannot read " << a[3] << "\n"; return 1; }

    const double sr    = rd->sampleRate;
    const int    total = (int) (a[5].getDoubleValue() * sr);
    juce::AudioBuffer<float> pre (2, total);
    pre.clear();
    rd->read (&pre, 0, total, (juce::int64) (a[6].getDoubleValue() * sr), true, true);
    if (fx == "tone")
    {
        // As PlugNspectrPre plays it: snapped to the Harmonics FFT's bin grid,
        // double phase accumulator, float samples.
        PlugNspectrPostProcessor snap;
        snap.prepareToPlay (sr, 1024);
        const double inc = juce::MathConstants<double>::twoPi * snap.harmonicsToneHz (1000.0) / sr;
        double ph = 0.0;
        for (int i = 0; i < total; ++i)
        {
            ph += inc;
            if (ph > juce::MathConstants<double>::twoPi) ph -= juce::MathConstants<double>::twoPi;
            for (int c = 0; c < 2; ++c) pre.setSample (c, i, 0.5f * (float) std::sin (ph));
        }
    }

    juce::AudioBuffer<float> post (pre);
    applyEffect (fx, post, sr);
    constexpr int kLatency = 128;
    for (int c = 0; c < 2; ++c)
    {
        float* p = post.getWritePointer (c);
        std::memmove (p + kLatency, p, sizeof (float) * (size_t) (total - kLatency));
        std::fill (p, p + kLatency, 0.0f);
    }

    proc.setRateAndBufferSizeDetails (sr, 1024);
    proc.prepareToPlay (sr, 1024);
    proc.setTestPreActive (true);
    std::unique_ptr<juce::AudioProcessorEditor> base (proc.createEditor());
    auto* editor = dynamic_cast<PlugNspectrPostEditor*> (base.get());
    using T = PlugNspectrPostEditor;
    editor->setSize (1280, 800);
    editor->selectTabForTest (tab == "dynamics"  ? T::TabDynamics
                            : tab == "waveform"  ? T::TabOscilloscope
                            : tab == "stereo"    ? T::TabStereo
                            : tab == "harmonics" ? T::TabHarmonics
                                                 : T::TabSpectrum);
    if (fx == "tone") editor->setToneActiveForTest (true);

    // ~50 ms of audio per step, then let the editor's 60 Hz timer run for as
    // long — roughly real time, so every view's smoothing behaves as in a DAW.
    const int step = (int) (sr * 0.05);
    for (int pos = 0; pos + step <= total; pos += step)
    {
        juce::AudioBuffer<float> preChunk  (pre.getArrayOfWritePointers(),  2, pos, step);
        juce::AudioBuffer<float> postChunk (post.getArrayOfWritePointers(), 2, pos, step);
        proc.injectProgramBlock (preChunk, postChunk);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    }

    const auto img = editor->createComponentSnapshot (editor->getLocalBounds());
    juce::File out (a[7]);
    out.deleteFile();
    juce::FileOutputStream os (out);
    juce::PNGImageFormat().writeImageToStream (img, os);
    std::cout << "wrote " << out.getFullPathName() << "\n";
    return 0;
}
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    const int numFrames = (argc > 2) ? juce::String (argv[2]).getIntValue() : 90;
    // Optional 3rd arg: simulated gain reduction in dB (post attenuation).
    const float grDb     = (argc > 3) ? juce::String (argv[3]).getFloatValue() : 1.4f;
    const float postGain = std::pow (10.0f, -grDb / 20.0f);

    if (argc > 1 && juce::String (argv[1]) == "program-render")
    {
        auto procPtr = std::make_unique<PlugNspectrPostProcessor>();   // large: keep it off the stack
        auto& proc = *procPtr;
        juce::StringArray a;
        for (int i = 0; i < argc; ++i) a.add (argv[i]);
        return runProgramRender (proc, a);
    }

    juce::File outDir = juce::File::getCurrentWorkingDirectory().getChildFile ("frames");
    outDir.createDirectory();

    auto procPtr = std::make_unique<PlugNspectrPostProcessor>();   // large: keep it off the stack
    auto& proc = *procPtr;
    proc.setRateAndBufferSizeDetails (kSampleRate, kBlock);   // as a host would, so getSampleRate() is real
    proc.prepareToPlay (kSampleRate, kBlock);
    proc.setTestPreActive (true);

    // Numeric DSP verification for the Linear module (no rendering).
    if (argc > 1 && juce::String (argv[1]) == "linear")
    {
        runLinearTest (proc);
        return 0;
    }
    if (argc > 1 && juce::String (argv[1]) == "dyntest")
    {
        runDynamicsTest (proc);
        return 0;
    }
    if (argc > 1 && juce::String (argv[1]) == "envtest")
    {
        runEnvelopeTest (proc);
        return 0;
    }
    if (argc > 1 && juce::String (argv[1]) == "thdtest")
    {
        runThdTest (proc);
        return 0;
    }

    std::unique_ptr<juce::AudioProcessorEditor> editorBase (proc.createEditor());
    auto* editor = dynamic_cast<PlugNspectrPostEditor*> (editorBase.get());
    if (editor == nullptr) { std::cerr << "Failed to create editor\n"; return 1; }

    // Transport-stop auto-defeat check (no rendering): arm a measure while the
    // transport is "playing", then stop it and confirm the stimulus auto-disarms.
    if (argc > 1 && juce::String (argv[1]) == "transport-test")
    {
        editor->setSize (1280, 800);
        editor->selectTabForTest (PlugNspectrPostEditor::TabLinear);   // by name: tab indices move
        editor->armMeasureForTest();                                      // transport defaults to playing
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);   // settle (no edge yet)
        const bool armed = editor->isStimulusActiveForTest();

        proc.setTestTransportPlaying (false);                             // host stops the transport
        juce::MessageManager::getInstance()->runDispatchLoopUntil (60);   // timer sees play->stop edge
        const bool afterStop = editor->isStimulusActiveForTest();

        std::cout << "transport-test: armed=" << (armed ? "yes" : "no")
                  << "  after stop=" << (afterStop ? "STILL ON (FAIL)" : "off (PASS)") << "\n";
        return (armed && ! afterStop) ? 0 : 2;
    }

    // Render modes feed a known plugin into the matching measurement tab.
    const bool spectrumRender = (argc > 1 && juce::String (argv[1]) == "spectrum-render");
    const bool stereoRender   = (argc > 1 && juce::String (argv[1]) == "stereo-render");
    // linear-ms-render: the EQ curve in M/S, an M/S EQ (Side +6 dB at 2 kHz,
    // Mid -3 dB shelf at 8 kHz) measured with independent stereo noise.
    const bool linearMsRender = (argc > 1 && juce::String (argv[1]) == "linear-ms-render");
    // linear-eq-render: a narrow 40 Hz bell (Q 4, +6 dB) and a 16 kHz air
    // shelf (+6 dB) at the 64k FFT, with a stimulus rolled off above 14 kHz
    // left to noise so the low-coherence fade shows at the top.
    const bool linearEqRender = (argc > 1 && juce::String (argv[1]) == "linear-eq-render");
    const bool linearRender   = (argc > 1 && (juce::String (argv[1]) == "linear-render" || linearMsRender
                                              || linearEqRender));
    const bool transferRender = (argc > 1 && juce::String (argv[1]) == "transfer-render");
    const bool envelopeRender = (argc > 1 && juce::String (argv[1]) == "envelope-render");
    const bool thdRender      = (argc > 1 && juce::String (argv[1]) == "thd-render");
    // Transparent chain with latency: Post is Pre delayed 2048 samples, unity
    // gain, on drum-like hits. Dynamics must read 0 dB of cut.
    const bool bypassRender   = (argc > 1 && juce::String (argv[1]) == "dynamics-bypass");
    // 220 Hz sine through a soft clipper, 6 dB down: the Waveform tab should
    // call it rounded peaks, with the traces level-matched.
    // Post 6 dB down for the first half, then unity (a plugin switched off):
    // Dynamics should restart its readings and settle at 0 dB of cut.
    const bool switchRender   = (argc > 1 && juce::String (argv[1]) == "dynamics-switch");
    const bool oscRender      = (argc > 1 && juce::String (argv[1]) == "osc-render");

    using Tabs = PlugNspectrPostEditor;
    editor->setSize (1280, 800);
    editor->selectTabForTest (stereoRender   ? Tabs::TabStereo
                            : spectrumRender ? Tabs::TabSpectrum
                            : linearRender   ? Tabs::TabLinear
                            : transferRender ? Tabs::TabTransfer
                            : envelopeRender ? Tabs::TabEnvelope
                            : thdRender      ? Tabs::TabThd
                            : oscRender      ? Tabs::TabOscilloscope
                                             : Tabs::TabDynamics);
    if (linearMsRender) editor->setLinearCurvesForTest (2);
    if (linearEqRender) editor->setLinearFftSizeForTest (65536);
    if (linearRender) editor->armMeasureForTest();   // show the measuring border/banner
    if (linearRender)   editor->setLinearCursorForTest (700);    // hairline ~3 kHz
    if (transferRender) editor->setTransferCursorForTest (520);  // ~-15 dB input
    if (envelopeRender) editor->setEnvelopeCursorForTest (560);  // ~mid attack
    if (thdRender)      editor->setThdCursorForTest (560);       // ~1 kHz
    if (argc > 1 && juce::String (argv[1]) == "about-render") editor->showAboutForTest();
    if (argc > 1 && juce::String (argv[1]) == "options-render") editor->openDynamicsOptionsForTest();

    juce::PNGImageFormat png;
    double phase = 0.0;
    int written = 0;
    juce::Random rng;
    float lpY = 0.0f;
    constexpr int kDelay = 64;                 // bulk latency to exercise compensation
    std::array<float, kDelay> dl {}; int dp = 0;
    double trPhase = 0.0; int trStep = 0;      // transfer-curve level sweep state
    double enPhase = 0.0, enGr = 0.0; uint32_t enPos = 0;   // envelope step + compressor state
    double thdPh = 0.0; int thdStep = 0;       // THD sweep state (5% 2nd-harmonic plugin)
    double stLpS = 0.0, stLpM = 0.0;           // stereo widener crossover / mono-bed state
    constexpr int kBypassLag = 2048;
    std::vector<float> byLine ((size_t) kBypassLag, 0.0f); int byPos = 0; uint32_t byClock = 0;

    for (int f = 0; f < numFrames; ++f)
    {
        if (stereoRender)
        {
            // Synthetic HF widener over broadband noise — representative of real
            // program material, so the curves and the goniometer cloud look like
            // they would in a DAW. Pre is fully mono; Post gains decorrelated
            // side energy above the ~1 kHz crossover, so width should sit at the
            // floor in the lows and rise in the highs, with correlation falling
            // to match.
            std::vector<float> preL ((size_t) kBlock),  preR ((size_t) kBlock);
            std::vector<float> postL ((size_t) kBlock), postR ((size_t) kBlock);
            const double a1k = 1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi
                                               * 1000.0 / kSampleRate);
            const double a800 = 1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi
                                                * 800.0 / kSampleRate);
            // The mono bed is low-passed, not raw white noise. Real programme
            // material is bandlimited, so adjacent samples are correlated and the
            // goniometer traces a smooth curve; full-band white noise jumps
            // randomly sample to sample and turns any line trace into a solid
            // block, which tells you nothing about the display.
            for (int i = 0; i < kBlock; ++i)
            {
                const float nm = 0.5f * (rng.nextFloat() * 2.0f - 1.0f);
                stLpM += a800 * (nm - stLpM);
                const float m = 1.8f * (float) stLpM;                      // mono bed
                const float s = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);   // independent noise

                // One-pole split of the independent noise; keep only its highs so
                // the widening is band-limited.
                stLpS += a1k * (s - stLpS);
                const float sideHi = (float) (s - stLpS);

                preL [(size_t) i] = m;                 // Pre: perfectly mono
                preR [(size_t) i] = m;
                postL[(size_t) i] = m + sideHi;        // Post: HF side added
                postR[(size_t) i] = m - sideHi;
            }
            proc.injectStereoBlock (preL.data(), preR.data(), postL.data(), postR.data(), kBlock);
            // Also feed the capture so the goniometer has raw L/R to draw.
            juce::AudioBuffer<float> capPre (3, kBlock), capPost (3, kBlock);
            capPre.clear(); capPost.clear();
            std::memcpy (capPre .getWritePointer (1), preL .data(), sizeof (float) * (size_t) kBlock);
            std::memcpy (capPre .getWritePointer (2), preR .data(), sizeof (float) * (size_t) kBlock);
            std::memcpy (capPost.getWritePointer (1), postL.data(), sizeof (float) * (size_t) kBlock);
            std::memcpy (capPost.getWritePointer (2), postR.data(), sizeof (float) * (size_t) kBlock);
            proc.injectTestCapture (capPre, capPost, -12.0f, -12.0f);
        }
        else if (thdRender)
        {
            // Halfway through, FREEZE and drop the distortion (5% → 2%) to A/B.
            // The old curve stays as a dim ghost while the new sweep restarts from
            // 50 Hz and overwrites it low→high (thdStep reset mirrors Pre's restart).
            if (f == numFrames / 2) { editor->freezeThdForTest(); proc.startThdSweepCycle(); thdStep = 0; }
            const double a2 = (f < numFrames / 2) ? 0.05 : 0.02;
            std::vector<float> pre ((size_t) kBlock), post ((size_t) kBlock);
            const double fHz = 50.0 * std::pow (100.0, (double) ((thdStep / 3) % 100) / 99.0);
            const double inc = 2.0 * juce::MathConstants<double>::pi * fHz / kSampleRate;
            for (int i = 0; i < kBlock; ++i)
            {
                thdPh += inc; if (thdPh > 2.0 * juce::MathConstants<double>::pi) thdPh -= 2.0 * juce::MathConstants<double>::pi;
                const float s = (float) (0.25 * (std::sin (thdPh) + a2 * std::sin (2.0 * thdPh)));
                pre[(size_t) i] = s; post[(size_t) i] = s;
            }
            proc.injectThdSweepBlock (post.data(), kBlock, fHz);
            ++thdStep;
        }
        else if (envelopeRender)
        {
            // Level-step sine → compressor (T=-20, 2:1, attack 10ms, release 100ms).
            std::vector<float> pre ((size_t) kBlock), post ((size_t) kBlock);
            const uint32_t period = (uint32_t) kSampleRate, half = period / 2;
            const double pinc = 2.0 * juce::MathConstants<double>::pi * 1000.0 / kSampleRate;
            const double atkCoef = 1.0 - std::exp (-1.0 / (0.010 * kSampleRate));
            const double relCoef = 1.0 - std::exp (-1.0 / (0.100 * kSampleRate));
            const uint32_t blockStart = enPos;
            for (int i = 0; i < kBlock; ++i)
            {
                const double levelDb = (enPos < half) ? -10.0 : -40.0;
                const double amp     = std::pow (10.0, levelDb / 20.0) * std::sqrt (2.0);
                const double target  = (levelDb > -20.0) ? (levelDb + 20.0) * 0.5 : 0.0;
                enGr += (target - enGr) * (target > enGr ? atkCoef : relCoef);
                enPhase += pinc; if (enPhase > 2.0 * juce::MathConstants<double>::pi) enPhase -= 2.0 * juce::MathConstants<double>::pi;
                const float s = (float) (amp * std::sin (enPhase));
                pre[(size_t) i] = s; post[(size_t) i] = (float) (s * std::pow (10.0, -enGr / 20.0));
                if (++enPos >= period) enPos = 0;
            }
            proc.injectEnvelopeBlock (pre.data(), post.data(), kBlock, blockStart);
        }
        else if (transferRender)
        {
            // Static compressor at -20 dB; halfway through, FREEZE and change
            // the ratio (2:1 → 4:1) to demonstrate A/B compare.
            if (f == numFrames / 2) { editor->freezeTransferForTest(); proc.resetDynamics(); }
            const double ratio = (f < numFrames / 2) ? 2.0 : 4.0;
            auto compOut = [ratio] (double Ld) { return Ld <= -20.0 ? Ld : -20.0 + (Ld + 20.0) / ratio; };
            std::vector<float> pre ((size_t) kBlock), post ((size_t) kBlock);
            const double pinc = 2.0 * juce::MathConstants<double>::pi * 1000.0 / kSampleRate;
            const double Ld   = -58.0 + (trStep % 113) * 0.5;     // step the level each block
            const double amp  = std::pow (10.0, Ld / 20.0) * std::sqrt (2.0);
            const double gain = std::pow (10.0, (compOut (Ld) - Ld) / 20.0);
            ++trStep;
            for (int i = 0; i < kBlock; ++i)
            {
                trPhase += pinc; if (trPhase > 2.0 * juce::MathConstants<double>::pi) trPhase -= 2.0 * juce::MathConstants<double>::pi;
                const float s = (float) (amp * std::sin (trPhase));
                pre[(size_t) i] = s; post[(size_t) i] = (float) (s * gain);
            }
            proc.injectDynamicsBlock (pre.data(), post.data(), kBlock);
        }
        else if (linearEqRender)
        {
            static auto bell  = Biquad::peak (kSampleRate, 40.0, 4.0, 6.0);
            static auto shelf = Biquad::highShelf (kSampleRate, 16000.0, 6.0);
            static auto lp1   = Biquad::lowPass (kSampleRate, 14000.0), lp2 = Biquad::lowPass (kSampleRate, 14000.0),
                        lp3   = Biquad::lowPass (kSampleRate, 14000.0), lp4 = Biquad::lowPass (kSampleRate, 14000.0);
            static juce::Random hiss (11);
            std::vector<float> pre ((size_t) kBlock), post ((size_t) kBlock);
            for (int i = 0; i < kBlock; ++i)
            {
                // Stimulus with little energy above 14 kHz; a little hiss in
                // Post (a noisy plugin) then swamps the top octave there.
                const float x = lp4.process (lp3.process (lp2.process (lp1.process (
                                    0.25f * (rng.nextFloat() * 2.0f - 1.0f)))));
                pre[(size_t) i]  = x;
                post[(size_t) i] = shelf.process (bell.process (x)) + 2.0e-3f * (hiss.nextFloat() * 2.0f - 1.0f);
            }
            proc.injectMeasurementBlock (pre.data(), post.data(), kBlock);
        }
        else if (linearMsRender)
        {
            static auto side = Biquad::peak (kSampleRate, 2000.0, 1.0, 6.0);
            static auto mid  = Biquad::highShelf (kSampleRate, 8000.0, -3.0);
            static juce::Random rngR (7);
            std::vector<float> pl ((size_t) kBlock), pr ((size_t) kBlock), ql ((size_t) kBlock), qr ((size_t) kBlock);
            for (int i = 0; i < kBlock; ++i)
            {
                pl[(size_t) i] = 0.25f * (rng.nextFloat() * 2.0f - 1.0f);
                pr[(size_t) i] = 0.25f * (rngR.nextFloat() * 2.0f - 1.0f);
                const float m = mid.process (0.5f * (pl[(size_t) i] + pr[(size_t) i]));
                const float s = side.process (0.5f * (pl[(size_t) i] - pr[(size_t) i]));
                ql[(size_t) i] = m + s; qr[(size_t) i] = m - s;
            }
            proc.injectStereoMeasurementBlock (pl.data(), pr.data(), ql.data(), qr.data(), kBlock);
        }
        else if (linearRender)
        {
            // One-pole LP + 64-sample delay. Halfway through, FREEZE the curve
            // and move the cutoff (1 kHz → 3 kHz) to demonstrate A/B compare.
            if (f == numFrames / 2) { editor->freezeLinearForTest(); proc.resetMeasurement(); }
            const double fc  = (f < numFrames / 2) ? 1000.0 : 3000.0;
            const float  lpA2 = (float) (1.0 - std::exp (-2.0 * juce::MathConstants<double>::pi * fc / kSampleRate));
            std::vector<float> pre ((size_t) kBlock), post ((size_t) kBlock);
            for (int i = 0; i < kBlock; ++i)
            {
                const float x = rng.nextFloat() * 2.0f - 1.0f;
                lpY += lpA2 * (x - lpY);
                post[(size_t) i] = dl[(size_t) dp];   // lpY delayed by kDelay
                dl[(size_t) dp] = lpY;
                dp = (dp + 1) % kDelay;
                pre[(size_t) i] = x;
            }
            proc.injectMeasurementBlock (pre.data(), post.data(), kBlock);
        }
        else if (oscRender)
        {
            juce::AudioBuffer<float> pre (1, kBlock), post (1, kBlock);
            for (int i = 0; i < kBlock; ++i)
            {
                const float x = 0.7f * (float) std::sin (phase);
                phase += juce::MathConstants<double>::twoPi * 220.0 / kSampleRate;
                pre.setSample (0, i, x);
                post.setSample (0, i, 0.5f * std::tanh (2.5f * x));
            }
            proc.injectTestCapture (pre, post, -6.0f, -9.0f);
        }
        else if (bypassRender)
        {
            juce::AudioBuffer<float> pre (1, kBlock), post (1, kBlock);
            double preSq = 0.0, postSq = 0.0;
            for (int i = 0; i < kBlock; ++i, ++byClock)
            {
                // A decaying noise hit every 250 ms over a quiet bed.
                const float t   = (float) (byClock % 12000) / (float) kSampleRate;
                const float hit = 0.6f * std::exp (-t * 30.0f) * (rng.nextFloat() * 2.0f - 1.0f);
                const float x   = hit + 0.02f * (rng.nextFloat() * 2.0f - 1.0f);
                const float y   = byLine[(size_t) byPos];
                byLine[(size_t) byPos] = x;
                byPos = (byPos + 1) % kBypassLag;
                pre.setSample (0, i, x); post.setSample (0, i, y);
                preSq += (double) x * x; postSq += (double) y * y;
            }
            proc.injectTestCapture (pre, post,
                                    20.0f * std::log10 (juce::jmax ((float) std::sqrt (preSq / kBlock), 1.0e-6f)),
                                    20.0f * std::log10 (juce::jmax ((float) std::sqrt (postSq / kBlock), 1.0e-6f)));
        }
        else
        {
            juce::AudioBuffer<float> pre, post;
            float preDb = -90.0f, postDb = -90.0f;
            makeFrame (pre, post, phase, f,
                       switchRender ? (f < numFrames / 2 ? 0.5f : 1.0f) : postGain, preDb, postDb);
            proc.injectTestCapture (pre, post, preDb, postDb);
        }

        // Let the editor's 60fps timer fire a few times so update() consumes the
        // injected capture and repaints.
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);

        const auto img = editor->createComponentSnapshot (editor->getLocalBounds());

        juce::File outFile = outDir.getChildFile ("frame_" + juce::String (f).paddedLeft ('0', 3) + ".png");
        outFile.deleteFile();
        if (juce::FileOutputStream fos (outFile); fos.openedOk())
        {
            png.writeImageToStream (img, fos);
            ++written;
        }
    }

    editorBase = nullptr;
    std::cout << "Wrote " << written << " frames to " << outDir.getFullPathName() << "\n";
    return 0;
}
