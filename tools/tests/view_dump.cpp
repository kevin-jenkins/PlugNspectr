// ScopeViewDump: deterministic pictures of Scope's views, for proving a view
// refactor moved no pixel. Each view is fed fixed data on one thread through its
// test seams and snapshotted at two sizes; the window-level cases (the alias scan,
// SMPTE, the CPU readout) go through the real editor. The PNGs go to the folder
// named in PIXDUMP. Two builds' dumps differ only where their drawing does.
//
// Not a suite: its own target, run by hand through tools/tests/view_dump.py (see
// tools/tests/README.md). A case names the picture, it checks nothing.
#include "doctest.h"
#include "helpers.h"
#include "view_rig.h"
#include "post_ui.h"
#include "Post/PostProcessor.h"
#include "Views/SpectrumView.h"
#include "Views/DynamicsView.h"
#include "Views/StereoView.h"
#include "Views/NullView.h"
#include "Views/LinearView.h"
#include "Views/TransferView.h"
#include "Views/HarmonicsView.h"
#include "Views/ImdView.h"
#include "Pre/TwinTone.h"
#include "Plugin/ScopeProcessor.h"
#include "Plugin/ScopeEditor.h"
#include "Frame/ScopeFrame.h"

#include <cmath>
#include <functional>
#include <memory>

namespace
{
using P = PostProcessor;

// The folder named in PIXDUMP; a run without one fails rather than dump nowhere.
juce::File dumpDir()
{
    const auto d = juce::SystemStats::getEnvironmentVariable ("PIXDUMP", {});
    REQUIRE_MESSAGE (d.isNotEmpty(), "set PIXDUMP to the folder the pictures go to");
    return juce::File (d);
}

void writePng (const juce::Image& img, const juce::String& name)
{
    const auto dir = dumpDir();
    REQUIRE (dir.createDirectory());
    auto f = dir.getChildFile (name + ".png");
    f.deleteFile();
    juce::FileOutputStream out (f);
    REQUIRE (out.openedOk());
    REQUIRE (juce::PNGImageFormat().writeImageToStream (img, out));
}

void save (juce::Component& c, const juce::String& name)
{
    writePng (c.createComponentSnapshot (c.getLocalBounds(), true, 1.0f), name);
}

std::unique_ptr<P> prepared()
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (scopetest::kSR, 512);
    p->prepareToPlay (scopetest::kSR, 512);
    return p;
}

void push (juce::Button& b) { b.setToggleState (! b.getToggleState(), juce::dontSendNotification); if (b.onClick) b.onClick(); }

const juce::Point<int> kSizes[] { { 1000, 600 }, { 1361, 777 } };
juce::String sz (juce::Point<int> s) { return "_" + juce::String (s.x); }
} // namespace

TEST_CASE ("dump: Tone")
{
    for (auto s : kSizes)
    {
        auto p = prepared();
        auto v = std::make_unique<SpectrumView> (*p);
        v->setSize (s.x, s.y);
        v->fillForTest();
        v->addPeakMarkersForTest();
        save (*v, "tone" + sz (s));
        for (float fx : { 0.4f, 0.83f, 0.95f })
        {
            v->setCursorForTest ((float) s.x * fx);
            save (*v, "tone_hover" + juce::String (fx, 2) + sz (s));
        }
        v->zoomForTest().setX (std::make_pair (100.0, 3000.0));
        v->zoomForTest().setY (std::make_pair (-60.0, -10.0));
        save (*v, "tone_zoom" + sz (s));
    }
}

TEST_CASE ("dump: Dynamics")
{
    for (auto s : kSizes)
    {
        auto p = prepared();
        auto v = std::make_unique<DynamicsView> (*p, [] { return 1.0e6; });
        v->setSize (s.x, s.y);
        v->fillForTest();
        save (*v, "dyn" + sz (s));
        v->setPreConnectedForTest (false);
        save (*v, "dyn_nopre" + sz (s));
    }
}

TEST_CASE ("dump: Stereo")
{
    for (auto s : kSizes)
    {
        auto p = prepared();
        auto v = std::make_unique<StereoView> (*p);
        v->setSize (s.x, s.y);
        v->fillForTest();
        save (*v, "stereo" + sz (s));
        v->setCursorForTest (s.x / 3);
        save (*v, "stereo_cursor" + sz (s));
        v->zoomForTest().setX (std::make_pair (200.0, 4000.0));
        save (*v, "stereo_zoom" + sz (s));
    }
}

TEST_CASE ("dump: Null")
{
    for (auto s : kSizes)
    {
        auto p = prepared();
        auto v = std::make_unique<NullView> (*p);
        v->setSize (s.x, s.y);
        save (*v, "null_empty" + sz (s));
        scope::NullEngine::Result r;
        r.frames = 40; r.signalPresent = true; r.sampleRate = scopetest::kSR;
        r.nullDepthDb = -32.0;
        r.relativeDb.resize ((size_t) scope::NullEngine::kNumBins);
        for (size_t k = 0; k < r.relativeDb.size(); ++k)
        {
            const double f = (double) k * scopetest::kSR / scope::NullEngine::kFftSize;
            r.relativeDb[k] = (float) (f < 1000.0 ? -70.0 + 8.0 * std::sin (f * 0.01) : -70.0 + 50.0 * std::log10 (f / 1000.0) / 1.3);
        }
        v->setResultForTest (r);
        save (*v, "null" + sz (s));
        v->setCursorForTest (s.x / 2);
        save (*v, "null_cursor" + sz (s));
        v->zoomForTest().setX (std::make_pair (200.0, 5000.0));
        v->zoomForTest().setY (std::make_pair (-80.0, -20.0));
        save (*v, "null_zoom" + sz (s));
    }
}

TEST_CASE ("dump: Linear")
{
    for (auto s : kSizes)
        for (int curves : { (int) LinearView::CurvesOne, (int) LinearView::CurvesLR })
        {
            auto p = prepared();
            auto v = std::make_unique<LinearView> (*p);
            v->setSize (s.x, s.y);
            const auto tag = "_c" + juce::String (curves) + sz (s);
            save (*v, "lin_empty" + tag);
            v->fillForTest (scopetest::kSR, 4096, curves, 1.5f);
            save (*v, "lin" + tag);
            v->setCursorForTest (s.x / 2);
            save (*v, "lin_cursor" + tag);
        }
}

TEST_CASE ("dump: Compression")
{
    using E = scope::TransferEngine;
    auto fill = [] (P::TransferResult& t, E::Curve c, const std::function<double (double)>& f)
    {
        for (int b = 0; b < E::kBins; ++b)
        {
            const double in = E::kMinDb + b * E::kBinW;
            if (in < -60.0 || in > 0.0) continue;
            t.outDb[c][(size_t) b] = (float) f (in);
            t.valid[c][(size_t) b] = true;
        }
    };
    auto comp = [] (double th, double r) { return [=] (double x) { return x <= th ? x : th + (x - th) / r; }; };
    for (auto s : kSizes)
    {
        auto p = prepared();
        auto v = std::make_unique<TransferView> (*p);
        v->setSize (s.x, s.y);
        save (*v, "comp_empty" + sz (s));
        P::TransferResult t {};
        fill (t, E::AllWindows, comp (-20.0, 4.0));
        fill (t, E::Rising,     comp (-18.0, 4.0));
        fill (t, E::Falling,    comp (-22.0, 4.0));
        v->setTransferForTest (t);
        save (*v, "comp" + sz (s));
        v->setCursorForTest (s.x / 4);
        save (*v, "comp_cursor_level" + sz (s));
        v->setCursorForTest (s.x * 3 / 4);
        save (*v, "comp_cursor_gain" + sz (s));
    }
}

TEST_CASE ("dump: Harmonics alias scan and SMPTE, in the window")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    e->selectTabForTest (PostTabs::TabHarmonics);
    auto& hv = e->content().harmonicsView();
    push (hv.scanButtonForTest());
    save (*e, "scan_empty");
    e->setToneActiveForTest (true);
    auto clip = [] (double x) { return std::max (-0.45, std::min (0.45, x)); };
    auto frame = [&]
    {
        const auto& c = p->lastCommandForTest();
        if (c.testToneActive == 0) return false;
        const double hz = c.testToneFrequency, amp = std::pow (10.0, c.testToneLevelDb / 20.0);
        const int n = scope::analysis::harmonicsFftSize (scopetest::kSR, hv.scanRunning() ? hv.scanHz() : hz);
        std::vector<float> pre ((size_t) n), post ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            pre[(size_t) i] = (float) (amp * std::sin (2.0 * juce::MathConstants<double>::pi * hz * i / scopetest::kSR));
            post[(size_t) i] = (float) clip (pre[(size_t) i]);
        }
        for (int at = 0; at < n; at += 4096)
            p->injectHarmonicsBlock (pre.data() + at, post.data() + at, std::min (4096, n - at));
        e->tickForTest(); e->tickForTest();
        return true;
    };
    for (int i = 0; i < 12 && frame(); ++i) {}
    save (*e, "scan_mid");
    for (int i = 0; i < 400 && frame(); ++i) {}
    save (*e, "scan_done");
}

TEST_CASE ("dump: IMD (SMPTE), in the window")
{
    auto p = prepared();
    auto e = openPostUi (*p);
    e->selectTabForTest (PostTabs::TabHarmonics);
    auto& harm = e->content().harmonicsView();
    auto& b = harm.shapeSegments().buttonForTest (scope::ToneSmpte);
    b.setToggleState (true, juce::dontSendNotification);
    if (b.onClick) b.onClick();
    auto& tabs = e->content();
    const auto& s = *scope::imd::standardFor (tabs.harmonicsShape());
    const double sr = p->getSampleRate();
    const int N = scope::imd::twinTone (s, sr).fftSize;
    scope::TwinToneGenerator gen;
    std::vector<float> pre (512), post (512);
    const long total = (long) N * (8 + P::kHarmWarmup);
    for (long done = 0; done < total; done += 512)
    {
        const int n = (int) std::min<long> (512, total - done);
        gen.render (pre.data(), n, s, sr, std::pow (10.0, tabs.toneLevel() / 20.0));
        for (int i = 0; i < n; ++i) post[(size_t) i] = (float) std::tanh (2.0 * pre[(size_t) i]);
        p->injectHarmonicsBlock (pre.data(), post.data(), n);
    }
    tabs.imdView().update();
    e->tickForTest();
    save (*e, "smpte");
}

// The toolbar's CPU readout in fixed meter readings, at the two window sizes.
namespace
{
void feedCpu (scope::cpu::Meter& m, uint32_t& count, int n, double share)
{
    const scope::cpu::ThreadKey host { 3, 30 };
    const double budget = 1.0e6 * 512.0 / scopetest::kSR;
    for (int k = 0; k < n; ++k)
    {
        ++count;
        const int64_t end = 1000000 + (int64_t) count * 20000;
        const scope::cpu::Cycle cycle { (uint64_t) count * 1000, 0 };
        m.onPostBlock ({ count, { end, host }, cycle },
                       { { end + (int64_t) (share * budget), host }, cycle, 512, scopetest::kSR, 1.0e6 });
    }
}

void saveCpu (const juce::String& name, juce::Point<int> window, const std::function<void (scope::cpu::Meter&, uint32_t&)>& feed)
{
    scopetest::ScopeRig r;
    r.p.setRoleSetting (BiltroyScopeProcessor::RoleSetting::Post);
    r.p.postProcessor().setTestPreActive (true);
    r.open();
    r.e->setSize (window.x, window.y);
    auto* f = r.e->frameForTest();
    REQUIRE (f != nullptr);
    uint32_t count = 0;
    feed (r.p.postProcessor().cpuMeter(), count);
    for (int i = 0; i < 6; ++i) f->tickForTest();   // one readout update
    const auto area = f->cpuReadoutForTest().getBoundsInParent().expanded (8, 6);
    writePng (f->createComponentSnapshot (area, true, 2.0f), "cpu_" + name + "_" + juce::String (window.x));
}
} // namespace

TEST_CASE ("dump: the CPU readout")
{
    for (auto w : { juce::Point<int> { 1280, 800 }, juce::Point<int> { 960, 600 } })
    {
        saveCpu ("waiting", w, [] (auto& m, auto& n) { feedCpu (m, n, 1, 0.1); });
        saveCpu ("light",   w, [] (auto& m, auto& n) { feedCpu (m, n, 90, 0.08); feedCpu (m, n, 9, 0.12); feedCpu (m, n, 1, 0.35); });
        saveCpu ("high",    w, [] (auto& m, auto& n) { feedCpu (m, n, 90, 0.55); feedCpu (m, n, 10, 0.70); });
        saveCpu ("over",    w, [] (auto& m, auto& n) { feedCpu (m, n, 90, 0.86); feedCpu (m, n, 10, 0.95); });
        saveCpu ("overrun", w, [] (auto& m, auto& n) { feedCpu (m, n, 100, 1.30); });
    }
}
