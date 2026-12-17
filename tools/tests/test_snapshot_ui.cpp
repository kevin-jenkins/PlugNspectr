// The snapshot menu (kevin-jenkins/biltroy-bench-backlog#58): Save PNG, Copy
// image and Export CSV, built once in Scope's frame for every tab. Each tab
// gives only its view and its table (pns::exporting::Source).

#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "post_ui.h"
#include "Views/ExportTable.h"
#include "Frame/ScopeSnapshot.h"
#include "Frame/ScopeAbout.h"

#include <clocale>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>

namespace
{
using P  = PlugNspectrPostProcessor;
using T  = pns::exporting::Table;
namespace ex = pns::exporting;

// Within the seven significant digits the CSV keeps.
bool close (double a, double b)
{
    if (std::isnan (a) || std::isnan (b)) return std::isnan (a) && std::isnan (b);
    return std::abs (a - b) <= 1.0e-6 * juce::jmax (1.0, std::abs (a), std::abs (b));
}

// `t` written and read back is `t`, cell for cell.
void roundTrips (const T& t)
{
    const auto back = ex::fromCsv (ex::toCsv (t));
    REQUIRE (back.has_value());
    CHECK (back->tab == t.tab);
    CHECK (back->xName == t.xName);
    REQUIRE (back->settings.size() == t.settings.size());
    for (size_t i = 0; i < t.settings.size(); ++i)
    {
        CHECK (back->settings[i].first  == t.settings[i].first);
        CHECK (back->settings[i].second == t.settings[i].second);
    }
    REQUIRE (back->x.size() == t.x.size());
    REQUIRE (back->columns.size() == t.columns.size());
    int bad = 0;
    for (size_t i = 0; i < t.x.size(); ++i)
    {
        bad += close (back->x[i], t.x[i]) ? 0 : 1;
        for (size_t c = 0; c < t.columns.size(); ++c)
            bad += close (back->columns[c].values[i], t.columns[c].values[i]) ? 0 : 1;
    }
    for (size_t c = 0; c < t.columns.size(); ++c) CHECK (back->columns[c].name == t.columns[c].name);
    CHECK (bad == 0);
}

struct Rig
{
    P p;
    std::unique_ptr<PostUi> ui;
    Rig()
    {
        p.setRateAndBufferSizeDetails (pnst::kSR, pnst::kBlk);   // as a host does: the views read it
        p.prepareToPlay (pnst::kSR, pnst::kBlk);
        ui = openPostUi (p);
    }
};
} // namespace

TEST_CASE ("Snapshot (#58): a table written as CSV reads back cell for cell, names and settings quoted")
{
    T t;
    t.tab = "Compression";
    t.settings = { { "Ramp (dBFS peak)", "-60.0 to 0.0" }, { "Note", "a, \"quoted\" one" } };
    t.xName = "Input (dBFS)";
    t.x = { -60.0, -59.5, 0.000123456789, 12345678.9 };
    t.add ("Your plugin out (dBFS)").values = { -60.0, std::numeric_limits<double>::quiet_NaN(), -1.0 / 3.0, 1.0e-9 };
    t.add ("Slot \"A\", 2").values = { 1.0, 2.0, 3.0, 4.0 };
    roundTrips (t);

    const auto csv = ex::toCsv (t);
    CHECK (csv.startsWith ("# Biltroy Scope: Compression\r\n"));
    CHECK (csv.contains ("\"Slot \"\"A\"\", 2\""));
    CHECK (csv.contains ("\r\n-59.5,,2\r\n"));   // a curve with no value: an empty cell

    T none;
    none.x = { 1.0, 2.0 };
    none.add ("c");
    CHECK (none.empty());
    CHECK (! t.empty());
    CHECK (! ex::fromCsv ("# only a comment\r\n").has_value());
}

TEST_CASE ("Snapshot (#58): a curve on its own x joins the table's rows, the others empty there")
{
    T t;
    t.x = { 1.0, 2.0, 3.0 };
    t.add ("a").values = { 10.0, 20.0, 30.0 };
    t.addOn ("b", { 0.5, 2.0, 4.0 }, { -1.0, -2.0, -4.0 });
    CHECK (t.x == std::vector<double> { 0.5, 1.0, 2.0, 3.0, 4.0 });
    CHECK (std::isnan (t.columns[0].values[0]));
    CHECK (t.columns[0].values[2] == 20.0);
    CHECK (t.columns[1].values[2] == -2.0);   // the shared x: one row
    CHECK (std::isnan (t.columns[1].values[1]));
    CHECK (t.columns[1].values[4] == -4.0);
    roundTrips (t);

    // A stored grid is floats: the same frequency to a float's precision is one row.
    T u;
    u.x = { 20.0 * std::pow (1000.0, 1.0 / 39.0), 1234.56789 };
    u.add ("live").values = { 1.0, 2.0 };
    u.addOn ("stored", { (double) (float) u.x[0], (double) (float) u.x[1] }, { 3.0, 4.0 });
    CHECK (u.x.size() == 2);
    CHECK (u.columns[1].values[1] == 4.0);
}

TEST_CASE ("Snapshot (#58): numbers keep a decimal point whatever locale the host set")
{
    const std::string was = std::setlocale (LC_NUMERIC, nullptr);
    const bool set = std::setlocale (LC_NUMERIC, "de-DE") != nullptr || std::setlocale (LC_NUMERIC, "de_DE.UTF-8") != nullptr;
    char probe[16];
    std::snprintf (probe, sizeof (probe), "%.1f", 1.5);
    const bool comma = juce::String (probe).contains (",");
    CHECK (ex::number (-59.5) == "-59.5");
    CHECK (ex::number (1.0e-9) == "1e-09");
    std::setlocale (LC_NUMERIC, was.c_str());
    if (! set || ! comma) MESSAGE ("no decimal-comma locale here: the check ran in the C locale");
}

TEST_CASE ("Snapshot (#58): the button sits in the title bar beside About, its menu names the three actions")
{
    Rig r;
    auto& f = *r.ui;
    const auto snap = f.snapshotButtonForTest().getBounds(), about = f.aboutButtonForTest().getBounds();
    CHECK (f.snapshotButtonForTest().isVisible());
    CHECK (snap.getRight() < about.getX());
    CHECK (snap.getCentreY() == about.getCentreY());
    CHECK (snap.getBottom() <= f.layoutForTest().titleBar.getBottom());
    CHECK (! snap.intersects (f.layoutForTest().roleBox));
    CHECK (! snap.intersects (f.layoutForTest().channels));

    const auto m = scope::SnapshotButton::buildMenu();
    juce::StringArray names;
    for (juce::PopupMenu::MenuItemIterator it (m); it.next();)
        names.add (it.getItem().text);
    CHECK (names == juce::StringArray { "Save PNG...", "Copy image", "Export CSV..." });

    // Its files are named for the tab, legal on every OS.
    const auto name = scope::snapshot::fileName ("Attack/Rel", ".csv", juce::Time (2026, 11, 17, 9, 5, 7));
    CHECK (name == "Biltroy Scope Attack-Rel 2026-12-17 090507.csv");
    CHECK (juce::File::createLegalFileName (name) == name);
}

TEST_CASE ("Snapshot (#58): Save PNG writes the graph at twice its size, as drawn")
{
    Rig r;
    auto& f = *r.ui;
    f.selectTabForTest (PostTabs::TabTransfer);
    auto& view = f.content().activeView();
    const auto file = juce::File::createTempFile (".png");
    REQUIRE (f.savePng (file));
    const auto img = juce::ImageFileFormat::loadFrom (file);
    file.deleteFile();
    REQUIRE (img.isValid());
    CHECK (img.getWidth()  == 2 * view.getWidth());
    CHECK (img.getHeight() == 2 * view.getHeight());

    // Each 2 x 2 block, averaged, is the pixel drawn at 1x, counted where
    // something is drawn (text and curves render a little differently at
    // 2x: most of those pixels, not all).
    const auto one = scope::snapshot::capture (view, img.getPixelAt (0, 0), 1.0f);
    const auto bg = one.getPixelAt (0, 0);
    int same = 0, total = 0;
    for (int y = 0; y < one.getHeight(); ++y)
        for (int x = 0; x < one.getWidth(); ++x)
        {
            if (one.getPixelAt (x, y) == bg) continue;
            int d = 0;
            const auto a = one.getPixelAt (x, y);
            for (int c = 0; c < 3; ++c)
            {
                auto ch = [c] (juce::Colour k) { return c == 0 ? k.getRed() : c == 1 ? k.getGreen() : k.getBlue(); };
                const int avg = (ch (img.getPixelAt (2 * x, 2 * y)) + ch (img.getPixelAt (2 * x + 1, 2 * y))
                               + ch (img.getPixelAt (2 * x, 2 * y + 1)) + ch (img.getPixelAt (2 * x + 1, 2 * y + 1))) / 4;
                d = juce::jmax (d, std::abs (avg - ch (a)));
            }
            same += d <= 48 ? 1 : 0;
            ++total;
        }
    CHECK (total > 20000);   // the well, grid, curves and labels
    CHECK (same > total * 85 / 100);

    // A view that leaves its background to the window is opaque too (Stereo).
    f.selectTabForTest (PostTabs::TabStereo);
    f.content().stereoView().fillForTest();
    const auto st = f.snapshotImage();
    REQUIRE (st.isValid());
    int clear = 0;
    for (int y = 0; y < st.getHeight(); y += 7)
        for (int x = 0; x < st.getWidth(); x += 7)
            clear += st.getPixelAt (x, y).getAlpha() < 255 ? 1 : 0;
    CHECK (clear == 0);
}

TEST_CASE ("Snapshot (#58): Copy image puts the graph on the clipboard, Windows' bitmap bottom-up and opaque")
{
    Rig r;
    auto& f = *r.ui;
    juce::Image got;
    f.imageToClipboard = [&] (const juce::Image& img) { got = img; return true; };
    CHECK (f.copyImage());
    REQUIRE (got.isValid());
    CHECK (got.getWidth() == 2 * f.content().activeView().getWidth());

    juce::Image img (juce::Image::ARGB, 3, 2, true);
    img.setPixelAt (0, 0, juce::Colour (0xff102030));   // top left
    img.setPixelAt (2, 1, juce::Colour (0xffa0b0c0));   // bottom right
    const auto m = scope::snapshot::dib (img);
    REQUIRE (m.getSize() == 40 + 3 * 2 * 4);
    const auto* b = static_cast<const juce::uint8*> (m.getData());
    auto u32 = [b] (int at) { return (juce::uint32) b[at] | (juce::uint32) b[at + 1] << 8 | (juce::uint32) b[at + 2] << 16 | (juce::uint32) b[at + 3] << 24; };
    CHECK (u32 (0) == 40);
    CHECK (u32 (4) == 3);
    CHECK (u32 (8) == 2);                 // positive: bottom-up
    CHECK ((b[14] | b[15] << 8) == 32);
    CHECK (u32 (16) == 0);                // BI_RGB
    const auto* bottom = b + 40, *top = b + 40 + 12;
    CHECK (bottom[8] == 0xc0); CHECK (bottom[9] == 0xb0); CHECK (bottom[10] == 0xa0); CHECK (bottom[11] == 0xff);   // BGRA
    CHECK (top[0] == 0x30);    CHECK (top[1] == 0x20);    CHECK (top[2] == 0x10);
    CHECK (top[4 + 3] == 0xff);           // transparent reads as opaque black
    CHECK (top[4] == 0);
    CHECK (scope::snapshot::dib (juce::Image()).getSize() == 0);
}

TEST_CASE ("Snapshot (#58): Export CSV is the tab's own table, named for the tab, and nothing on an empty tab")
{
    Rig r;
    auto& f = *r.ui;
    f.selectTabForTest (PostTabs::TabTransfer);
    auto& v = f.content().transferView();
    P::TransferResult tr {};
    tr.sampleRate = pnst::kSR;
    for (int b = 0; b < pns::TransferEngine::kBins; ++b)
    {
        const double in = pns::TransferEngine::kMinDb + b * pns::TransferEngine::kBinW;
        if (in < -60.0 || in > 0.0) continue;
        const float out = (float) (in <= -20.0 ? in : -20.0 + (in + 20.0) / 4.0);
        for (int c : { (int) pns::TransferEngine::AllWindows, (int) pns::TransferEngine::Rising })
        {
            tr.outDb[c][(size_t) b] = out;
            tr.valid[c][(size_t) b] = true;
        }
    }
    v.setTransferForTest (tr);

    const auto file = juce::File::createTempFile (".csv");
    REQUIRE (f.exportCsv (file));
    const auto t = ex::fromCsv (file.loadFileAsString());
    file.deleteFile();
    REQUIRE (t.has_value());
    CHECK (t->tab == "Compression");
    CHECK (t->xName == "Input (dBFS)");
    REQUIRE (t->columns.size() >= 2);
    CHECK (t->columns[0].name.endsWith ("out (dBFS)"));
    CHECK (t->columns[1].name.endsWith ("gain (dB)"));
    int checked = 0;
    for (size_t i = 0; i < t->x.size(); ++i)
    {
        const int b = (int) std::lround ((t->x[i] - pns::TransferEngine::kMinDb) / pns::TransferEngine::kBinW);
        if (! tr.valid[pns::TransferEngine::Rising][(size_t) b]) { CHECK (std::isnan (t->columns[0].values[i])); continue; }
        CHECK (close (t->columns[0].values[i], tr.outDb[pns::TransferEngine::Rising][(size_t) b]));
        CHECK (close (t->columns[1].values[i], tr.outDb[pns::TransferEngine::Rising][(size_t) b] - t->x[i]));
        ++checked;
    }
    CHECK (checked > 50);

    v.setTransferForTest ({});
    CHECK (f.exportTable().empty());
    CHECK (! f.exportCsv (juce::File::createTempFile (".csv")));
}

TEST_CASE ("Snapshot (#58): every tab exports the numbers it draws, and they read back from the CSV")
{
    Rig r;
    auto& f = *r.ui;
    auto& c = f.content();
    const double sr = pnst::kSR;
    c.spectrumView().fillForTest();
    c.dynamicsView().fillForTest();
    c.stereoView().fillForTest();
    c.linearView().fillForTest (sr, 4096);

    std::vector<float> pre (480), post (480);
    for (size_t i = 0; i < pre.size(); ++i)
    {
        pre[i]  = 0.5f * (float) std::sin (0.05 * (double) i);
        post[i] = 0.25f * (float) std::sin (0.05 * (double) i);
    }
    c.oscilloscopeView().setSnapshotForTest (pre, post);

    pns::NullEngine::Result nul;
    nul.frames = 10; nul.signalPresent = true; nul.sampleRate = sr;
    nul.relativeDb.assign (pns::NullEngine::kFftSize / 2 + 1, -60.0f);
    nul.relativeDb[100] = -42.5f;

    P::HarmResult harm;
    harm.toneHz = 1000.0; harm.sampleRate = sr; harm.frames = 10; harm.preFrames = 10;
    for (int h = 0; h < 8; ++h) { harm.pre.amp[h] = h == 0 ? 1.0 : 1.0e-5; harm.post.amp[h] = h == 0 ? 1.0 : 1.0e-3 / (h + 1); }
    c.harmonicsView().setToneActive (true);
    c.harmonicsView().setResultForTest (harm);

    P::EnvResult env;
    env.sampleRate = sr;
    for (int b = 0; b < P::kEnvBins; ++b) { env.grDb[(size_t) b] = b < P::kEnvBins / 2 ? 6.0f : 0.0f; env.valid[(size_t) b] = true; }
    c.envelopeView().setResultForTest (env);

    pns::SweepDistortion d;
    d.valid = true; d.sampleRate = sr;
    for (int i = 0; i < 40; ++i)
    {
        d.freqHz.push_back (20.0 * std::pow (1000.0, i / 39.0));
        d.thdPct.push_back (0.01f * (float) (i + 1));
        d.thdOk.push_back (1); d.thdFl.push_back (0); d.thdTop.push_back (5);
        d.thdFloorPct.push_back (0.001f);
    }
    for (auto& v : d.harmonicPct) v.assign (40, 0.0f);
    for (auto& v : d.harmonicOk)  v.assign (40, 0);
    for (auto& v : d.harmonicFl)  v.assign (40, 0);
    c.thdView().setResultForTest (d);

    P::TransferResult tr {};
    tr.sampleRate = sr;
    for (int b = 0; b < pns::TransferEngine::kBins; ++b)
        if (pns::TransferEngine::kMinDb + b * pns::TransferEngine::kBinW >= -60.0f)
        {
            tr.outDb[pns::TransferEngine::Rising][(size_t) b] = pns::TransferEngine::kMinDb + b * pns::TransferEngine::kBinW;
            tr.valid[pns::TransferEngine::Rising][(size_t) b] = true;
        }
    c.transferView().setTransferForTest (tr);

    for (int tab = 0; tab < PostTabs::TabCount; ++tab)
    {
        CAPTURE (tab);
        f.selectTabForTest (tab);
        if (tab == PostTabs::TabNull) c.nullView().setResultForTest (nul);   // a new Null tab starts over
        REQUIRE (c.activeExport() != nullptr);
        const auto t = f.exportTable();
        CHECK (! t.empty());
        CHECK (t.tab == f.tabForTest (tab).getName());
        CHECK (! t.xName.isEmpty());
        CHECK (std::is_sorted (t.x.begin(), t.x.end()));
        for (const auto& col : t.columns) CHECK (col.values.size() == t.x.size());
        roundTrips (t);

        auto at = [&] (const juce::String& colEnd, double x) -> double
        {
            for (const auto& col : t.columns)
                if (col.name.endsWith (colEnd))
                    for (size_t i = 0; i < t.x.size(); ++i)
                        if (close (t.x[i], x)) return col.values[i];
            return std::numeric_limits<double>::quiet_NaN();
        };
        if (tab == PostTabs::TabNull)
            CHECK (close (at ("(dB re Pre)", 100.0 * sr / pns::NullEngine::kFftSize), -42.5));
        if (tab == PostTabs::TabHarmonics)
        {
            CHECK (close (at ("Through your plugin (dB re tone)", 2.0), 20.0 * std::log10 (1.0e-3 / 2.0)));
            CHECK (close (at ("Frequency (Hz)", 3.0), 3000.0));
        }
        if (tab == PostTabs::TabEnvelope)
            CHECK (close (at ("gain change (dB)", 0.0), -6.0));
        if (tab == PostTabs::TabThd)
            CHECK (close (at ("Through your plugin THD (%)", d.freqHz[9]), (double) d.thdPct[9]));
        if (tab == PostTabs::TabOscilloscope)
        {
            const auto shown = c.oscilloscopeView().shownForTest (false);
            REQUIRE (! shown.empty());
            CHECK (close (t.columns[0].values[0], shown[0]));
        }
        if (tab == PostTabs::TabLinear)
            CHECK (t.columns.size() == 3);   // one curve: level, phase, coherence
    }

    // A stored sweep shares the live one's rows.
    f.selectTabForTest (PostTabs::TabThd);
    f.freezeThdForTest();
    REQUIRE (f.thdFrozenForTest());
    const auto t = f.exportTable();
    CHECK (t.x.size() == d.freqHz.size());
    CHECK (t.columns.size() == 3);
    CHECK (close (t.columns[2].values[9], (double) (float) d.thdPct[9]));

    // An IMD twin tone on the Harmonics tab: the IMD view's spectra, not the harmonics.
    f.selectTabForTest (PostTabs::TabHarmonics);
    c.setHarmonicsShape (pns::ToneSmpte);
    REQUIRE (&c.activeView() == &c.imdView());
    P::ImdResult im;
    im.sampleRate = sr; im.fftSize = 32768; im.frames = 8; im.preFrames = 8;
    im.specPreDb.assign ((size_t) im.fftSize / 2 + 1, -120.0f);
    im.specPostDb.assign ((size_t) im.fftSize / 2 + 1, -100.0f);
    c.imdView().setToneActive (true);
    c.imdView().setResultForTest (im);
    const auto it = f.exportTable();
    CHECK (it.tab == f.tabForTest (PostTabs::TabHarmonics).getName());
    REQUIRE (it.columns.size() == 2);
    CHECK (it.columns[1].name == "Post (dBFS)");
    CHECK (! it.empty());
    roundTrips (it);
    c.setHarmonicsShape (pns::ToneSine);

    // A mono track's Stereo tab draws a note, not curves: nothing to export.
    f.selectTabForTest (PostTabs::TabStereo);
    c.stereoView().setStereoSourceForTest (false);
    CHECK (f.exportTable().empty());
}
