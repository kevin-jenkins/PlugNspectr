// The plugin's processing cost in the toolbar, through the real editor.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Frame/ScopeAbout.h"
#include "Frame/ScopeBrand.h"
#include "Frame/ScopeControls.h"
#include "Views/Plot.h"
#include "Views/ViewOptions.h"
#include "Theme/ScopeTheme.h"
#include "test_window.h"
#include "PnsNames.h"   // Post's names, Scope's build
#include "BiltroyThemeTokens.h"
#include "view_rig.h"

#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "waits.h"

using scope::Role;
using Setting = BiltroyScopeProcessor::RoleSetting;
using pnst::ScopeRig;
using pnst::rendersSomething;
using pnst::textWidth;
using pnst::countShownButtons;

// The plugin's processing cost in the toolbar (#72), through the real
// editor: the meter is fed as Post's audio thread would feed it.
namespace
{
const pns::cpu::ThreadKey kHostThread { 3, 30 }, kOtherThread { 3, 31 };

// n Post blocks after one Pre block each, in one host cycle each, the
// plugin taking `share` of the buffer (512 at 48 kHz on a microsecond
// clock); Pre on preThread.
void feedMeter (pns::cpu::Meter& m, uint32_t& count, int n, double share,
                pns::cpu::ThreadKey preThread = kHostThread)
{
    const double budget = 1.0e6 * 512.0 / 48000.0;
    for (int k = 0; k < n; ++k)
    {
        ++count;
        const int64_t end = 1000000 + (int64_t) count * 20000;
        const pns::cpu::Cycle cycle { (uint64_t) count * 1000, 0 };
        m.onPostBlock ({ count, { end, preThread }, cycle },
                       { { end + (int64_t) (share * budget), kHostThread }, cycle, 512, 48000.0, 1.0e6 });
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
    pns::cpu::Meter& meter() { return r.p.postProcessor().cpuMeter(); }
    scope::CpuReadout& cpu() { return f->cpuReadoutForTest(); }
    void feed (int n, double share, pns::cpu::ThreadKey pre = kHostThread) { feedMeter (meter(), count, n, share, pre); }
};
} // namespace

TEST_CASE ("Scope UI: the toolbar shows the plugin's typical, worst and peak share of the buffer, and Reset starts again (#72)")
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
    CHECK (cpu.text().title.contains (scope::cpuText::kUnit));
    CHECK (cpu.text().value.startsWith ("10.0 typical"));
    CHECK (cpu.text().value.contains ("10.0 worst"));
    CHECK (cpu.text().value.endsWith ("75.0 peak"));
    CHECK (cpu.resetButton().isVisible());

    // On every tab: it is the frame's, not a tab's.
    for (int tab = 0; tab < PostTabIds::TabCount; ++tab)
    {
        CAPTURE (tab);
        f.contentForTest().switchTab (tab);
        c.feed (1, 0.10);
        nextUpdate (f);
        CHECK ((cpu.isVisible() && cpu.getParentComponent() == &f));
        CHECK (cpu.text().value.endsWith ("75.0 peak"));
    }

    cpu.resetButton().onClick();
    CHECK (cpu.text().value == scope::cpuText::kWaiting);   // nothing until the audio thread starts again
    CHECK_FALSE (cpu.resetButton().isVisible());
    c.feed (pns::cpu::Meter::kMinBlocks, 0.20);
    nextUpdate (f);
    CHECK (cpu.text().value.startsWith ("20.0 typical"));
    CHECK (cpu.text().value.endsWith ("20.0 peak"));        // the old peak is gone
    CHECK (rendersSomething (*c.r.e));
}

TEST_CASE ("Scope UI: a host that runs the chain in parallel hides the readout and Reset, and it comes back with numbers when it can measure (#72)")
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
    c.feed (pns::cpu::Meter::kHistory, 0.20);
    nextUpdate (f);
    CHECK (c.cpu().text().shown);
    CHECK (c.cpu().isVisible());
    CHECK (c.cpu().text().value.startsWith ("20.0 typical"));
    CHECK (c.cpu().resetButton().isVisible());
}

TEST_CASE ("Scope UI: each state the host can't be measured in shows nothing, and 100 % and over lose the decimal (#72)")
{
    using State = pns::cpu::Meter::State;
    pns::cpu::Meter::Reading r;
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
    CHECK (scope::CpuReadout::percent ((float) pns::cpu::kMaxShare) == "400");
}

TEST_CASE ("Scope UI: when blocks stop arriving, the readout stops showing the last reading (#72)")
{
    CpuRig c;
    c.feed (40, 0.10);
    nextUpdate (*c.f);
    REQUIRE (c.cpu().text().value.startsWith ("10.0 typical"));
    for (int i = 0; i < scope::CpuReadout::kStaleUpdates; ++i) nextUpdate (*c.f);
    CHECK (c.cpu().text().value == scope::cpuText::kNoAudio);
    CHECK_FALSE (c.cpu().resetButton().isVisible());
    c.feed (1, 0.10);   // and back as soon as one arrives
    nextUpdate (*c.f);
    CHECK (c.cpu().text().value.startsWith ("10.0 typical"));
}

TEST_CASE ("Scope UI: every readout line fits beside Reset at 960 x 600, and the status note keeps its width (#72)")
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
    pns::cpu::Meter::Reading worst;
    worst.state = pns::cpu::Meter::State::Measuring;
    worst.typical = worst.worst = worst.peak = 0.999f;   // "99.9": the widest numbers
    juce::StringArray lines;
    for (auto state : { pns::cpu::Meter::State::Waiting, pns::cpu::Meter::State::Measuring })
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
}

TEST_CASE ("Scope UI: with no Scope before the plugin, the readout waits for one (#72)")
{
    CpuRig c (false);
    c.feed (40, 0.10);   // an old reading
    nextUpdate (*c.f);
    CHECK (c.cpu().text().value == scope::cpuText::kNoPre);
    CHECK_FALSE (c.cpu().resetButton().isVisible());
}
