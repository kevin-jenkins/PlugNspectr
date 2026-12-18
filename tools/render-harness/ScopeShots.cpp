// ───────────────────────────────────────────────────────────────────────────
// Biltroy Scope screenshots for the README and the manual.
//
// Runs Scope as a host does: one Scope before a small built-in "plugin" and
// one after it, each through its real processBlock, with a play head that
// says the transport is running. The two take their roles by themselves
// (Auto), Pre plays the test signals the Post window asks for, and Post
// measures them. The windows are Scope's own editors, at their default size,
// driven by clicking their buttons. Nothing is set from outside: every plot
// is what the real engines measured.
//
// Usage:  ScopeShots <program.flac|wav> <guitar.wav> <out folder> [shot ...]
// With no shot names it renders them all. Each shot is one PNG named after it.
// ───────────────────────────────────────────────────────────────────────────
#include <JuceHeader.h>
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "ScopeUserSettings.h"
#include "helpers.h"   // tools/tests: pnst::Biquad

#include <cmath>
#include <functional>
#include <iostream>
#include <map>

namespace
{
using pnst::Biquad;
constexpr int kBlk = 512;

//==============================================================================
// The "plugins" under test. Stereo, stateful, one block at a time.
struct Plugin
{
    virtual ~Plugin() = default;
    virtual void process (juce::AudioBuffer<float>&) = 0;
};

// Pre-emphasis EQ for the mix: +4 dB air shelf at 6 kHz, -3 dB bell at 350 Hz.
struct MixEq final : Plugin
{
    Biquad shelf[2], bell[2];
    MixEq (double sr, double shelfDb = 4.0, double bellDb = -3.0, double bellHz = 350.0)
    {
        for (int c = 0; c < 2; ++c) { shelf[c] = Biquad::highShelf (sr, 6000.0, shelfDb); bell[c] = Biquad::peak (sr, bellHz, 1.0, bellDb); }
    }
    void process (juce::AudioBuffer<float>& b) override
    {
        for (int c = 0; c < 2; ++c)
            for (auto* x = b.getWritePointer (c), *e = x + b.getNumSamples(); x != e; ++x)
                *x = bell[c].process (shelf[c].process (*x));
    }
};

// A feed-forward compressor: an RMS detector (5 ms), then attack and
// release on the gain reduction, linked stereo.
struct Compressor final : Plugin
{
    double thr, ratio, atk, rel, env = 0.0, makeup, ms = 0.0, rmsA;
    Compressor (double sr, double thresholdDb, double r, double attackMs, double releaseMs, double makeupDb = 0.0)
        : thr (thresholdDb), ratio (r), rmsA (1.0 - std::exp (-1.0 / (0.005 * sr))),
          atk (1.0 - std::exp (-1.0 / (attackMs * 0.001 * sr))),
          rel (1.0 - std::exp (-1.0 / (releaseMs * 0.001 * sr))),
          makeup (std::pow (10.0, makeupDb / 20.0)) {}
    void process (juce::AudioBuffer<float>& b) override
    {
        auto* l = b.getWritePointer (0); auto* r = b.getWritePointer (1);
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            ms += (0.5 * ((double) l[i] * l[i] + (double) r[i] * r[i]) - ms) * rmsA;
            const double lvl = 10.0 * std::log10 (ms + 1.0e-12) + 3.0103;   // a sine's peak level
            const double cut = juce::jmax (0.0, lvl - thr) * (1.0 - 1.0 / ratio);
            env += (cut - env) * (cut > env ? atk : rel);
            const float g = (float) (makeup * std::pow (10.0, -env / 20.0));
            l[i] *= g; r[i] *= g;
        }
    }
};

// A tape-style saturator: the lows are pushed harder into a biased tanh and
// brought back down after, so it makes more distortion in the bass, and
// more even harmonics than odd.
struct Tape final : Plugin
{
    Biquad pushLow[2], pullLow[2];
    float drive, bias;
    juce::Random hiss { 7 };
    Tape (double sr, float d = 0.6f, float b = 0.2f) : drive (d), bias (b)
    {
        for (int c = 0; c < 2; ++c) { pushLow[c] = Biquad::peak (sr, 90.0, 0.7, 6.0); pullLow[c] = Biquad::peak (sr, 90.0, 0.7, -6.0); }
    }
    void process (juce::AudioBuffer<float>& b) override
    {
        const float off = std::tanh (bias);
        for (int c = 0; c < 2; ++c)
            for (auto* x = b.getWritePointer (c), *e = x + b.getNumSamples(); x != e; ++x)
                *x = pullLow[c].process ((std::tanh (drive * pushLow[c].process (*x) + bias) - off) / drive)
                     + 3.0e-6f * (hiss.nextFloat() * 2.0f - 1.0f);   // a noise floor near -110 dBFS
    }
};

// Plain soft clipping for the guitar: rounded peaks.
struct SoftClip final : Plugin
{
    float drive;
    explicit SoftClip (float d) : drive (d) {}
    void process (juce::AudioBuffer<float>& b) override
    {
        for (int c = 0; c < b.getNumChannels(); ++c)
            for (auto* x = b.getWritePointer (c), *e = x + b.getNumSamples(); x != e; ++x)
                *x = std::tanh (drive * *x) / drive * 1.4f;
    }
};

// A mid/side widener with its side boosted above about 2 kHz.
struct Widener final : Plugin
{
    Biquad sideAir;
    explicit Widener (double sr) : sideAir (Biquad::highShelf (sr, 2000.0, 6.0)) {}
    void process (juce::AudioBuffer<float>& b) override
    {
        auto* l = b.getWritePointer (0); auto* r = b.getWritePointer (1);
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const float m = 0.5f * (l[i] + r[i]);
            const float s = sideAir.process (0.5f * (l[i] - r[i])) * 1.2f;
            l[i] = m + s; r[i] = m - s;
        }
    }
};

// A dynamic EQ: a 5 kHz shelf that cuts harder the louder the input, as a
// de-esser does, so its tone changes with how hard it is driven.
struct DynamicEq final : Plugin
{
    double sr, env = 0.0, a;
    Biquad shelf[2];
    explicit DynamicEq (double rate) : sr (rate), a (1.0 - std::exp (-1.0 / (0.03 * rate))) {}
    void process (juce::AudioBuffer<float>& b) override
    {
        auto* l = b.getWritePointer (0); auto* r = b.getWritePointer (1);
        double sq = 0.0;
        for (int i = 0; i < b.getNumSamples(); ++i) sq += 0.5 * ((double) l[i] * l[i] + (double) r[i] * r[i]);
        const double rmsDb = juce::Decibels::gainToDecibels (std::sqrt (sq / b.getNumSamples()), -120.0);
        for (int i = 0; i < b.getNumSamples(); ++i) env += (rmsDb - env) * a;
        const double cut = -juce::jlimit (0.0, 12.0, 0.4 * (env + 40.0));
        for (int c = 0; c < 2; ++c)
        {
            auto next = Biquad::highShelf (sr, 5000.0, cut);
            next.z1 = shelf[c].z1; next.z2 = shelf[c].z2;
            shelf[c] = next;
            for (auto* x = b.getWritePointer (c), *e = x + b.getNumSamples(); x != e; ++x)
                *x = shelf[c].process (*x);
        }
    }
};

// What a real plugin adds: a little latency.
struct Latency final : Plugin
{
    std::vector<float> line[2];
    int pos = 0;
    explicit Latency (int samples) { for (auto& l : line) l.assign ((size_t) samples, 0.0f); }
    void process (juce::AudioBuffer<float>& b) override
    {
        const int n = (int) line[0].size();
        for (int i = 0; i < b.getNumSamples(); ++i, pos = (pos + 1) % n)
            for (int c = 0; c < 2; ++c)
                std::swap (line[c][(size_t) pos], b.getWritePointer (c)[i]);
    }
};

//==============================================================================
// A host's play head: playing, with a timeline position and a host time.
struct PlayHead final : juce::AudioPlayHead
{
    int64_t samples = 0;
    double  sr = 48000.0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p;
        p.setIsPlaying (true);
        p.setTimeInSamples (samples);
        p.setTimeInSeconds ((double) samples / sr);
        p.setHostTimeNs ((uint64_t) (1.0e9 * (double) samples / sr) + 1000000000ull);
        return p;
    }
};

// One Scope, the plugin, one Scope, on one track.
struct Chain
{
    double sr;
    scope::RoleShared shared;
    PlayHead head;
    std::unique_ptr<BiltroyScopeProcessor> pre, post;
    std::unique_ptr<BiltroyScopeEditor> postEd, preEd;
    std::vector<std::unique_ptr<Plugin>> plugin;
    const juce::AudioBuffer<float>* source = nullptr;
    int64_t sourcePos = 0;

    explicit Chain (double rate) : sr (rate)
    {
        pns::SharedRegion::testCase().fetch_add (1);   // each shot opens segments of its own
        std::memset ((void*) &shared, 0, sizeof (shared));
        head.sr = rate;
        for (auto* p : { &pre, &post })
        {
            *p = std::make_unique<BiltroyScopeProcessor>();
            (*p)->attachRoleForTest (&shared);
            (*p)->setPlayHead (&head);
            (*p)->setRateAndBufferSizeDetails (sr, kBlk);
            (*p)->prepareToPlay (sr, kBlk);
        }
    }
    ~Chain()
    {
        for (auto* e : { &preEd, &postEd })
            if (*e != nullptr) { ((*e)->getAudioProcessor())->editorBeingDeleted (e->get()); e->reset(); }
    }

    void setPlugin (std::initializer_list<Plugin*> ps)
    {
        plugin.clear();
        for (auto* p : ps) plugin.emplace_back (p);
    }

    // One host cycle: the next block of the source (looped) into the first
    // Scope, the plugin, the second Scope.
    void cycle()
    {
        juce::AudioBuffer<float> b (2, kBlk);
        b.clear();
        if (source != nullptr && source->getNumSamples() > 0)
            for (int i = 0; i < kBlk; ++i, ++sourcePos)
            {
                const int at = (int) (sourcePos % source->getNumSamples());
                for (int c = 0; c < 2; ++c)
                    b.setSample (c, i, source->getSample (juce::jmin (c, source->getNumChannels() - 1), at));
            }
        juce::MidiBuffer midi;
        pre->processBlock (b, midi);
        for (auto& p : plugin) p->process (b);
        post->processBlock (b, midi);
        head.samples += kBlk;
    }

    // Plays `seconds` of audio at about real time, letting the windows'
    // timers run between blocks as a host's message thread does.
    void play (double seconds)
    {
        const int n = (int) std::ceil (seconds * sr / kBlk);
        const double blockMs = 1000.0 * kBlk / sr;
        double owed = 0.0;
        for (int k = 0; k < n; ++k)
        {
            cycle();
            owed += blockMs;
            if (owed >= 15.0)
            {
                juce::MessageManager::getInstance()->runDispatchLoopUntil ((int) owed);
                owed = 0.0;
            }
        }
        juce::MessageManager::getInstance()->runDispatchLoopUntil (50);
    }

    // The window of the Scope after the plugin, once the two have their roles.
    scope::ScopeFrame& openPost()
    {
        for (int k = 0; k < 400 && post->activeRole() != scope::Role::Post; ++k) play (0.02);
        if (post->activeRole() != scope::Role::Post || pre->activeRole() != scope::Role::Pre)
            throw std::runtime_error ("the Scopes didn't take their roles");
        postEd.reset (dynamic_cast<BiltroyScopeEditor*> (post->createEditorIfNeeded()));
        play (0.2);
        auto* f = postEd->frameForTest();
        if (f == nullptr) throw std::runtime_error ("no Post window");
        return *f;
    }
    BiltroyScopeEditor& openPre()
    {
        preEd.reset (dynamic_cast<BiltroyScopeEditor*> (pre->createEditorIfNeeded()));
        play (0.3);
        return *preEd;
    }
};

//==============================================================================
juce::Button* findButton (juce::Component& root, const juce::String& text)
{
    if (auto* b = dynamic_cast<juce::Button*> (&root))
        if (b->getButtonText() == text)
            return b;
    for (auto* c : root.getChildren())
        if (auto* b = findButton (*c, text))
            return b;
    return nullptr;
}

void click (juce::Component& root, const juce::String& text)
{
    auto* b = findButton (root, text);
    if (b == nullptr) throw std::runtime_error (("no button \"" + text + "\"").toStdString());
    b->triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
}

void selectTab (scope::ScopeFrame& f, int tab)
{
    f.contentForTest().switchTab (tab);
    f.tickForTest();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
}

void measure (scope::ScopeFrame& f)
{
    f.measureButtonForTest().triggerClick();
    juce::MessageManager::getInstance()->runDispatchLoopUntil (60);
}

void save (juce::Component& c, const juce::File& out, float scale = 1.0f)
{
    const auto img = c.createComponentSnapshot (c.getLocalBounds(), true, scale);
    out.deleteFile();
    juce::FileOutputStream os (out);
    juce::PNGImageFormat().writeImageToStream (img, os);
    std::cout << "wrote " << out.getFullPathName() << "  (" << img.getWidth() << " x " << img.getHeight() << ")\n";
}

juce::AudioBuffer<float> readAudio (const juce::File& f, double startS, double seconds, double& sr)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr) throw std::runtime_error (("cannot read " + f.getFullPathName()).toStdString());
    sr = rd->sampleRate;
    const int n = (int) (seconds * sr);
    juce::AudioBuffer<float> b (2, n);
    b.clear();
    rd->read (&b, 0, n, (juce::int64) (startS * sr), true, true);
    return b;
}

using T = PostTabs;
float g_scale = 1.0f;   // the hero candidates render at 2x
} // namespace

//==============================================================================
int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    // About names the format, as in a VST3 host, whose wrapper sets it while
    // it creates the plugin (and the Pre and Post processors inside it).
    juce::AudioProcessor::setTypeOfNextNewPlugin (juce::AudioProcessor::wrapperType_VST3);
    if (argc < 4) { std::cerr << "usage: ScopeShots <program> <guitar> <out folder> [shot ...]\n"; return 1; }
    // The standard palette and the factory defaults, whatever this machine's user chose.
    const juce::TemporaryFile settings ("settings");
    scope::UserSettings::setFileForTest (settings.getFile());

    const juce::File programFile { juce::String (argv[1]) }, guitarFile { juce::String (argv[2]) };
    const juce::File outDir { juce::String (argv[3]) };
    outDir.createDirectory();
    juce::StringArray wanted;
    for (int i = 4; i < argc; ++i) wanted.add (argv[i]);

    double sr = 48000.0, gsr = 48000.0;
    const auto mix    = readAudio (programFile, 95.0, 40.0, sr);
    const auto guitar = readAudio (guitarFile, 20.0, 20.0, gsr);

    std::map<std::string, std::function<void (const juce::File&)>> shots;

    // ── LISTEN ──────────────────────────────────────────────────────────
    auto toneShot = [&] (int w, int h, bool about)
    {
        return [&, w, h, about] (const juce::File& out)
        {
            Chain c (sr);
            c.source = &mix;
            c.setPlugin ({ new MixEq (sr), new Latency (64) });
            auto& f = c.openPost();
            c.postEd->setSize (w, h);
            selectTab (f, T::TabSpectrum);
            c.play (14.0);
            if (about) { f.showAboutForTest (true); c.play (0.3); }
            save (*c.postEd, out, g_scale);
        };
    };
    shots["tone"]   = toneShot (1280, 800, false);
    shots["about"]  = toneShot (1280, 800, true);
    shots["social"] = toneShot (1200, 630, false);

    shots["dynamics"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;
        c.setPlugin ({ new Compressor (sr, -18.0, 4.0, 5.0, 150.0), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabDynamics);
        c.play (16.0);
        save (*c.postEd, out, g_scale);
    };
    shots["waveform"] = [&] (const juce::File& out)
    {
        Chain c (gsr);
        c.source = &guitar;
        c.setPlugin ({ new SoftClip (3.0f), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabOscilloscope);
        c.play (6.0);
        save (*c.postEd, out, g_scale);
    };
    shots["out-vs-in"] = [&] (const juce::File& out)
    {
        Chain c (gsr);
        c.source = &guitar;
        c.setPlugin ({ new SoftClip (3.0f), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabOscilloscope);
        click (f, "Out vs in");
        c.play (6.0);
        save (*c.postEd, out, g_scale);
    };
    shots["stereo"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;
        c.setPlugin ({ new Widener (sr), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabStereo);
        c.play (12.0);
        save (*c.postEd, out, g_scale);
    };
    shots["null"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;
        c.setPlugin ({ new MixEq (sr), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabNull);
        c.play (12.0);
        save (*c.postEd, out, g_scale);
    };

    // ── TEST ────────────────────────────────────────────────────────────
    shots["harmonics"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;   // replaced by Pre's tone while it plays
        c.setPlugin ({ new Tape (sr), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabHarmonics);
        measure (f);
        c.play (12.0);
        save (*c.postEd, out, g_scale);
    };
    shots["smpte"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;
        c.setPlugin ({ new Tape (sr), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabHarmonics);
        click (f, "SMPTE");
        measure (f);
        c.play (12.0);
        save (*c.postEd, out, g_scale);
    };
    auto eqShot = [&] (bool stopAfter, bool stored)
    {
        return [&, stopAfter, stored] (const juce::File& out)
        {
            Chain c (sr);
            c.source = &mix;
            c.setPlugin ({ new MixEq (sr, 6.0, -5.0), new Latency (64) });
            auto& f = c.openPost();
            selectTab (f, T::TabLinear);
            measure (f);
            c.play (14.0);
            if (stored)
            {
                f.contentForTest().linearView().clickStoreForTest();
                c.setPlugin ({ new MixEq (sr, 2.0, -6.0, 600.0), new Latency (64) });
                c.post->postProcessor().resetMeasurement();
                c.play (14.0);
            }
            if (stopAfter) { measure (f); c.play (0.5); }
            save (*c.postEd, out, g_scale);
        };
    };
    shots["eq-curve"]        = eqShot (true,  false);
    shots["stored-curves"]   = eqShot (true,  true);
    shots["measuring-amber"] = eqShot (false, false);

    shots["by-level"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;
        c.setPlugin ({ new DynamicEq (sr), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabLinear);
        click (f, "By level");
        measure (f);
        c.play (16.0);
        measure (f);
        c.play (0.5);
        save (*c.postEd, out, g_scale);
    };
    shots["compression"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;
        c.setPlugin ({ new Compressor (sr, -20.0, 4.0, 10.0, 80.0), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabTransfer);
        click (f, "Slow ramp");
        click (f, "Up and down");
        measure (f);
        c.play (30.0);
        measure (f);
        c.play (0.5);
        save (*c.postEd, out, g_scale);
    };
    shots["attack-release"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;
        c.setPlugin ({ new Compressor (sr, -24.0, 4.0, 10.0, 120.0) });
        auto& f = c.openPost();
        selectTab (f, T::TabEnvelope);
        measure (f);
        c.play (10.0);
        measure (f);
        c.play (0.5);
        save (*c.postEd, out, g_scale);
    };
    shots["distortion"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;
        c.setPlugin ({ new Tape (sr), new Latency (64) });
        auto& f = c.openPost();
        selectTab (f, T::TabThd);
        measure (f);
        c.play (8.0);
        measure (f);
        c.play (0.5);
        save (*c.postEd, out, g_scale);
    };

    // ── The Pre panel ───────────────────────────────────────────────────
    shots["pre-panel"] = [&] (const juce::File& out)
    {
        Chain c (sr);
        c.source = &mix;
        c.setPlugin ({ new MixEq (sr), new Latency (64) });
        c.openPost();
        auto& e = c.openPre();
        c.play (2.0);
        save (e, out);
    };

    // Hero candidates: the same shots at 2x, for a retina screen.
    for (const char* name : { "tone", "dynamics", "null", "stereo" })
    {
        auto base = shots[name];
        shots[std::string ("hero-") + name] = [&, base] (const juce::File& out) { g_scale = 2.0f; base (out); g_scale = 1.0f; };
    }

    int failed = 0;
    for (auto& [name, run] : shots)
    {
        if (! wanted.isEmpty() && ! wanted.contains (name)) continue;
        try { run (outDir.getChildFile (juce::String (name) + ".png")); }
        catch (const std::exception& ex) { std::cerr << name << ": " << ex.what() << "\n"; ++failed; }
    }
    return failed == 0 ? 0 : 1;
}
