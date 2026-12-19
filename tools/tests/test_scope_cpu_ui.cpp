// The plugin's processing cost in the toolbar, through the real editor.

#include "doctest.h"
#include "Plugin/ScopeProcessor.h"
#include "Plugin/ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Frame/ScopeControls.h"
#include "Theme/ScopeTheme.h"
#include "BiltroyThemeTokens.h"
#include "view_rig.h"

#include <cmath>
#include <limits>
#include <optional>
#include <utility>

using Setting = BiltroyScopeProcessor::RoleSetting;
using scopetest::ScopeRig;
using scopetest::rendersSomething;
using scopetest::textWidth;

// The plugin's processing cost in the toolbar, through the real
// editor: the meter is fed as Post's audio thread would feed it.
namespace
{
const scope::cpu::ThreadKey kHostThread { 3, 30 }, kOtherThread { 3, 31 };

// n Post blocks after one Pre block each, in one host cycle each, the
// plugin taking `share` of the buffer (512 at 48 kHz on a microsecond
// clock); Pre on preThread.
void feedMeter (scope::cpu::Meter& m, uint32_t& count, int n, double share,
                scope::cpu::ThreadKey preThread = kHostThread)
{
    const double budget = 1.0e6 * 512.0 / scopetest::kSR;
    for (int k = 0; k < n; ++k)
    {
        ++count;
        const int64_t end = 1000000 + (int64_t) count * 20000;
        const scope::cpu::Cycle cycle { (uint64_t) count * 1000, 0 };
        m.onPostBlock ({ count, { end, preThread }, cycle },
                       { { end + (int64_t) (share * budget), kHostThread }, cycle, 512, scopetest::kSR, 1.0e6 });
    }
}

// One readout update (the frame updates it every sixth tick).
void tickTimes (scope::ScopeFrame& f, int n) { for (int i = 0; i < n; ++i) f.tickForTest(); }
void nextUpdate (scope::ScopeFrame& f) { tickTimes (f, 6); }

struct CpuRig
{
    ScopeRig r;
    scope::ScopeFrame* f = nullptr;
    uint32_t count = 0;
    explicit CpuRig (bool preThere = true)
    {
        r.p.setRoleSetting (Setting::Post);
        if (preThere) r.p.postProcessor().setTestPreActive (true);
        else          r.p.postProcessor().setTestPreAbsent (true);
        r.open();
        f = r.e->frameForTest();
        REQUIRE (f != nullptr);
    }
    scope::cpu::Meter& meter() { return r.p.postProcessor().cpuMeter(); }
    scope::CpuReadout& cpu() { return f->cpuReadoutForTest(); }
    void feed (int n, double share, scope::cpu::ThreadKey pre = kHostThread) { feedMeter (meter(), count, n, share, pre); }
};
} // namespace

TEST_CASE ("Scope UI: the toolbar shows the plugin's typical, worst and peak share of the buffer, and Reset starts again")
{
    CpuRig c;
    auto& f = *c.f;
    auto& cpu = c.cpu();
    CHECK (cpu.isVisible());
    CHECK (f.layoutForTest().toolbar.contains (cpu.getBounds()));

    c.feed (1, 0.10);   // the first block only starts the count
    nextUpdate (f);
    CHECK (cpu.text().value == scope::cpuText::kWaiting);
    CHECK_FALSE (cpu.resetButton().isVisible());

    c.feed (99, 0.10);
    c.feed (1, 0.75);   // one spike: the peak, not typical or worst
    nextUpdate (f);
    CHECK (cpu.text().title == scope::cpuText::kTitle);
    CHECK (cpu.text().lead == "10.0%");
    CHECK (cpu.text().value.startsWith ("99% under 10.0%"));
    CHECK (cpu.text().value.endsWith ("highest 75.0%"));
    CHECK (cpu.resetButton().isVisible());

    // On every tab: it is the frame's, not a tab's.
    for (int tab = 0; tab < PostTabIds::TabCount; ++tab)
    {
        CAPTURE (tab);
        f.contentForTest().switchTab (tab);
        c.feed (1, 0.10);
        nextUpdate (f);
        CHECK ((cpu.isVisible() && cpu.getParentComponent() == &f));
        CHECK (cpu.text().value.endsWith ("highest 75.0%"));
    }

    cpu.resetButton().onClick();
    CHECK (cpu.text().value == scope::cpuText::kWaiting);   // nothing until the audio thread starts again
    CHECK_FALSE (cpu.resetButton().isVisible());
    c.feed (scope::cpu::Meter::kMinBlocks, 0.20);
    nextUpdate (f);
    CHECK (cpu.text().lead == "20.0%");
    CHECK (cpu.text().value.endsWith ("highest 20.0%"));   // the old peak is gone
    CHECK (rendersSomething (*c.r.e));
}

TEST_CASE ("Scope UI: a host that runs the chain in parallel hides the readout and Reset, and it comes back with numbers when it can measure")
{
    CpuRig c;
    auto& f = *c.f;
    c.feed (40, 0.10, kOtherThread);
    nextUpdate (f);
    CHECK_FALSE (c.cpu().text().shown);
    CHECK_FALSE (c.cpu().isVisible());
    CHECK_FALSE (c.cpu().resetButton().isVisible());
    // Nothing in its place takes a click: the spot is the frame's own.
    CHECK (f.getComponentAt (c.cpu().getBounds().getCentre()) == &f);
    CHECK (f.getComponentAt (c.cpu().resetButton().getBounds().getCentre() + c.cpu().getPosition()) == &f);

    // Back to back again: once the recent blocks say so, the numbers show.
    c.feed (scope::cpu::Meter::kHistory, 0.20);
    nextUpdate (f);
    CHECK (c.cpu().text().shown);
    CHECK (c.cpu().isVisible());
    CHECK (c.cpu().text().lead == "20.0%");
    CHECK (c.cpu().resetButton().isVisible());
}

TEST_CASE ("Scope UI: each state the host can't be measured in shows nothing, and 100 % and over lose the decimal")
{
    using State = scope::cpu::Meter::State;
    scope::cpu::Meter::Reading r;
    for (auto state : { State::Parallel, State::Separate, State::OtherTracks, State::Unconfirmed })
    {
        CAPTURE ((int) state);
        r.state = state;
        r.typical = r.worst = r.peak = 0.5f;   // never shown
        const auto t = scope::CpuReadout::textFor (r, true, true);
        CHECK_FALSE (t.shown);
        CHECK_FALSE (t.resettable);
        CHECK (t.title.isEmpty());
        CHECK (t.value.isEmpty());
    }
    // Waiting, stopped audio and no Scope before still say so.
    r.state = State::Waiting;
    CHECK (scope::CpuReadout::textFor (r, true, true).shown);
    CHECK (scope::CpuReadout::textFor (r, true, true).value == scope::cpuText::kWaiting);
    r.state = State::Measuring;
    CHECK (scope::CpuReadout::textFor (r, true, true).shown);
    CHECK (scope::CpuReadout::textFor (r, true, false).shown);
    CHECK (scope::CpuReadout::textFor (r, false, true).shown);
    CHECK (scope::CpuReadout::textFor (r, true, false).value == scope::cpuText::kNoAudio);   // stopped
    CHECK (scope::CpuReadout::textFor (r, false, true).value == scope::cpuText::kNoPre);
    CHECK (scope::CpuReadout::percent (0.999f) == "99.9");
    CHECK (scope::CpuReadout::percent (1.0f) == "100");
    CHECK (scope::CpuReadout::percent ((float) scope::cpu::kMaxShare) == "400");
}

TEST_CASE ("Scope UI: when blocks stop arriving, the readout stops showing the last reading")
{
    CpuRig c;
    c.feed (40, 0.10);
    nextUpdate (*c.f);
    REQUIRE (c.cpu().text().lead == "10.0%");
    for (int i = 0; i < scope::CpuReadout::kStaleUpdates; ++i) nextUpdate (*c.f);
    CHECK (c.cpu().text().value == scope::cpuText::kNoAudio);
    CHECK_FALSE (c.cpu().resetButton().isVisible());
    c.feed (1, 0.10);   // and back as soon as one arrives
    nextUpdate (*c.f);
    CHECK (c.cpu().text().lead == "10.0%");
}

TEST_CASE ("Scope UI: every readout line fits beside Reset at 960 x 600, and the status note keeps its width")
{
    namespace tk = biltroy::theme;
    CpuRig c;
    c.r.e->setSize (tk::size::windowMinW, tk::size::windowMinH);
    auto& f = *c.f;
    const auto& L = f.layoutForTest();
    CHECK (L.toolbar.contains (c.cpu().getBounds()));
    CHECK_FALSE (c.cpu().getBounds().intersects (L.status));
    // As wide as before the readout came: half the toolbar, less a gap.
    CHECK (L.status.getWidth() == L.toolbar.getWidth() - L.toolbar.getWidth() / 2 - tk::size::gap);

    const int room = c.cpu().getWidth() - scope::CpuReadout::kResetW - tk::size::gapSmall;
    const auto legend = scope::theme::font (tk::font::legend);
    scope::cpu::Meter::Reading worst;
    worst.state = scope::cpu::Meter::State::Measuring;
    worst.typical = worst.worst = worst.peak = 0.999f;   // "99.9": the widest numbers
    juce::StringArray lines;
    for (auto state : { scope::cpu::Meter::State::Waiting, scope::cpu::Meter::State::Measuring })
    {
        auto r = worst;
        r.state = state;
        for (auto [pre, flowing] : { std::pair { true, true }, std::pair { true, false }, std::pair { false, true } })
        {
            const auto t = scope::CpuReadout::textFor (r, pre, flowing);
            lines.add (t.title);
            lines.add (t.value);
        }
    }
    for (const auto& s : lines)
    {
        CAPTURE (s);
        CHECK (textWidth (legend, s) <= room);
    }

    // The widest number still leaves the bar its room.
    c.feed (100, 0.999);
    nextUpdate (f);
    REQUIRE (c.cpu().text().lead == "99.9%");
    CHECK (c.cpu().barArea().getWidth() >= scope::CpuReadout::kMinBarW);
}

TEST_CASE ("Scope UI: with no Scope before the plugin, the readout waits for one")
{
    CpuRig c (false);
    c.feed (40, 0.10);   // an old reading
    nextUpdate (*c.f);
    CHECK (c.cpu().text().value == scope::cpuText::kNoPre);
    CHECK_FALSE (c.cpu().resetButton().isVisible());
}

// The bar's pixels, through the real readout.
namespace
{
juce::Image readoutImage (CpuRig& c)
{
    return c.cpu().createComponentSnapshot (c.cpu().getLocalBounds(), true, 1.0f);
}

int countInRow (const juce::Image& img, int y, int x0, int x1, juce::Colour colour)
{
    int n = 0;
    for (int x = x0; x < x1; ++x) n += img.getPixelAt (x, y) == colour ? 1 : 0;
    return n;
}

// The rightmost column of the bar's middle row in `colour`, or x0 - 1 if none.
int lastInRow (const juce::Image& img, int y, int x0, int x1, juce::Colour colour)
{
    int last = x0 - 1;
    for (int x = x0; x < x1; ++x) if (img.getPixelAt (x, y) == colour) last = x;
    return last;
}
} // namespace

TEST_CASE ("Scope UI: the CPU bar fills to the typical share, in the load's color, held to the whole buffer")
{
    namespace tk = biltroy::theme;
    const auto track = scope::theme::colour (tk::colour::surface::control);
    const auto mark  = scope::theme::colour (tk::colour::text::primary);
    struct Case { double share; scope::CpuLoad load; };
    std::optional<juce::Rectangle<int>> firstBar;
    for (auto [share, load] : { Case { 0.0, scope::CpuLoad::normal }, Case { 0.25, scope::CpuLoad::normal },
                                Case { 0.5, scope::CpuLoad::high },   Case { 0.8, scope::CpuLoad::over },
                                Case { 1.0, scope::CpuLoad::over },   Case { 1.6, scope::CpuLoad::over } })
    {
        CAPTURE (share);
        CpuRig c;
        // A hair over: the feed's whole microseconds round a share down.
        c.feed (100, share > 0.0 ? share + 0.001 : 0.0);
        nextUpdate (*c.f);
        REQUIRE (c.cpu().text().bar.has_value());
        CHECK (c.cpu().text().bar->load == load);
        const auto img = readoutImage (c);
        const auto bar = c.cpu().barArea();
        if (! firstBar) firstBar = bar;
        CHECK (bar == *firstBar);   // the bar holds still whatever the number reads
        const int y = bar.getCentreY(), w = bar.getWidth();
        const int fill = scope::CpuReadout::fillWidth (c.cpu().text().bar->typical, w);
        CHECK (std::abs (fill - juce::roundToInt (juce::jmin (1.0, share) * w)) <= 1);
        const auto colour = scope::CpuReadout::barColour (load);
        // Filled up to the share (the worst's mark, with its edges, sits on
        // the fill's end, steady blocks making worst and typical one), the
        // track after it.
        const int markW = scope::CpuReadout::kMarkW + 2 * scope::CpuReadout::kMarkEdge;
        CHECK (countInRow (img, y, bar.getX(), bar.getRight(), colour) >= fill - markW);
        CHECK (countInRow (img, y, bar.getX(), bar.getRight(), colour) <= fill);
        CHECK (countInRow (img, y, bar.getX(), bar.getRight(), track) >= w - fill - markW);
        CHECK (countInRow (img, y, bar.getX(), bar.getRight(), track) <= w - fill);
        if (fill > markW) CHECK (lastInRow (img, y, bar.getX(), bar.getRight(), colour) >= bar.getX() + fill - 1 - markW);
        // The mark: on the bar and standing proud of it.
        CHECK (countInRow (img, y, bar.getX(), bar.getRight(), mark) == scope::CpuReadout::kMarkW);
        CHECK (countInRow (img, bar.getY() - 1, bar.getX(), bar.getRight(), mark) == scope::CpuReadout::kMarkW);
    }
}

TEST_CASE ("Scope UI: the CPU bar's mark sits at the worst share, apart from the typical fill")
{
    namespace tk = biltroy::theme;
    CpuRig c;
    c.feed (90, 0.20);
    c.feed (10, 0.60);   // a tenth of the blocks slow: the worst, not the typical
    nextUpdate (*c.f);
    REQUIRE (c.cpu().text().bar.has_value());
    const auto& b = *c.cpu().text().bar;
    CHECK (b.typical == doctest::Approx (0.20f).epsilon (0.01));
    CHECK (b.worst == doctest::Approx (0.60f).epsilon (0.01));
    const auto img = readoutImage (c);
    const auto bar = c.cpu().barArea();
    const auto mark = scope::theme::colour (tk::colour::text::primary);
    const int markX = lastInRow (img, bar.getCentreY(), bar.getX(), bar.getRight(), mark);
    CHECK (std::abs (markX - (bar.getX() + scope::CpuReadout::fillWidth (b.worst, bar.getWidth()))) <= scope::CpuReadout::kMarkW);
    // Edged in the dark either side, so it shows on a fill as light as it.
    const auto edge = scope::theme::colour (tk::colour::surface::bar);
    CHECK (img.getPixelAt (markX + 1, bar.getCentreY()) == edge);
    CHECK (img.getPixelAt (markX - scope::CpuReadout::kMarkW, bar.getCentreY()) == edge);
}

TEST_CASE ("Scope UI: the CPU bar turns amber and red at its named shares, and a share over the buffer stays red")
{
    using scope::CpuLoad;
    CHECK (scope::cpuLoadFor (0.0f) == CpuLoad::normal);
    CHECK (scope::cpuLoadFor (std::nextafter (scope::kCpuHighShare, 0.0f)) == CpuLoad::normal);
    CHECK (scope::cpuLoadFor (scope::kCpuHighShare) == CpuLoad::high);
    CHECK (scope::cpuLoadFor (std::nextafter (scope::kCpuOverShare, 0.0f)) == CpuLoad::high);
    CHECK (scope::cpuLoadFor (scope::kCpuOverShare) == CpuLoad::over);
    CHECK (scope::cpuLoadFor ((float) scope::cpu::kMaxShare) == CpuLoad::over);
    const auto normal = scope::CpuReadout::barColour (CpuLoad::normal);
    const auto high   = scope::CpuReadout::barColour (CpuLoad::high);
    const auto over   = scope::CpuReadout::barColour (CpuLoad::over);
    CHECK (normal != high);
    CHECK (high != over);
    CHECK (normal != over);
    CHECK (high == scope::theme::colour (biltroy::theme::colour::accent::warning));
}

TEST_CASE ("Scope UI: while the CPU readout waits it shows no bar and no number")
{
    namespace tk = biltroy::theme;
    using State = scope::cpu::Meter::State;
    scope::cpu::Meter::Reading r;
    r.typical = r.worst = r.peak = 0.5f;
    for (auto state : { State::Waiting, State::Measuring })
    {
        r.state = state;
        for (auto [pre, flowing] : { std::pair { true, false }, std::pair { false, true } })
        {
            const auto t = scope::CpuReadout::textFor (r, pre, flowing);
            CHECK_FALSE (t.bar.has_value());
            CHECK (t.lead.isEmpty());
        }
    }
    r.state = State::Waiting;
    CHECK_FALSE (scope::CpuReadout::textFor (r, true, true).bar.has_value());

    // Drawn: measuring...; no track anywhere in it.
    CpuRig c;
    c.feed (1, 0.10);   // the first block only starts the count
    nextUpdate (*c.f);
    REQUIRE (c.cpu().text().value == scope::cpuText::kWaiting);
    const auto img = readoutImage (c);
    const auto track = scope::theme::colour (tk::colour::surface::control);
    int n = 0;
    for (int y = 0; y < img.getHeight(); ++y) n += countInRow (img, y, 0, img.getWidth(), track);
    CHECK (n == 0);
}

TEST_CASE ("Scope UI: the CPU readout's words don't call the worst a ceiling, and a share that isn't a number draws no fill")
{
    scope::cpu::Meter::Reading r;
    r.state = scope::cpu::Meter::State::Measuring;
    r.typical = 0.10f; r.worst = 0.10f; r.peak = 0.75f;   // one spike: highest over the 99th percentile
    const auto t = scope::CpuReadout::textFor (r, true, true);
    CHECK_FALSE (t.value.containsIgnoreCase ("up to"));
    CHECK (t.value.startsWith ("99% under 10.0%"));
    // The words come from the meter's own numbers.
    CHECK (scope::cpuWords::worstPercent() == juce::String (juce::roundToInt (100.0 * scope::cpu::Meter::kWorstQuantile)));
    CHECK (t.value.startsWith (scope::cpuWords::mostUnder()));
    CHECK (scope::cpuWords::tooltip().contains (juce::String (scope::cpu::Meter::kWindow)));
    CHECK (scope::cpuWords::tooltip().contains (scope::cpuWords::worstPercent() + "%"));
    CHECK (scope::cpuWords::tooltip().contains ("over " + juce::String (juce::roundToInt (scope::cpu::kMaxShare)) + " times"));
    r.typical = r.worst = std::numeric_limits<float>::quiet_NaN();
    const auto n = scope::CpuReadout::textFor (r, true, true);
    REQUIRE (n.bar.has_value());
    CHECK (n.lead == juce::String (scope::cpuText::kNoNumber) + scope::cpuText::kPercent);
    CHECK (n.value.startsWith (scope::cpuWords::mostUnder() + scope::cpuText::kNoNumber));
    CHECK (n.bar->typical == 0.0f);
    CHECK (n.bar->worst == 0.0f);
}
