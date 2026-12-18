// Scope's window frame (kevin-jenkins/biltroy-bench-backlog#93): where the
// title bar, headline, toolbar, plot area and dock go, at every window size.

#include "doctest.h"
#include "Frame/FrameLayout.h"

#include <vector>

namespace
{
namespace tk = biltroy::theme;
using scope::frame::Layout;
using scope::frame::Rect;
using scope::frame::layoutFor;

const std::vector<std::pair<int, int>> kSizes = {
    { tk::size::windowMinW, tk::size::windowMinH },
    { tk::size::windowW,    tk::size::windowH },
    { tk::size::windowMaxW, tk::size::windowMaxH },
    { tk::size::windowMinW, tk::size::windowMaxH },   // tall and narrow
    { tk::size::windowMaxW, tk::size::windowMinH },   // wide and short
    { 1111, 707 } };

struct Named { const char* name; Rect r; };

// Every rectangle that holds something, grouped by what may not overlap.
std::vector<std::vector<Named>> siblingGroups (const Layout& L)
{
    std::vector<Named> tabs;
    for (const auto& t : L.tab) tabs.push_back ({ "tab", t });
    tabs.push_back ({ "knob0", L.knob[0] });
    tabs.push_back ({ "knob1", L.knob[1] });
    tabs.push_back ({ "knob2", L.knob[2] });
    tabs.push_back ({ "measure", L.measure });
    return {
        { { "titleBar", L.titleBar }, { "headline", L.headline }, { "toolbar", L.toolbar },
          { "plot", L.plot }, { "dock", L.dock } },
        { { "logo", L.logo }, { "before", L.before }, { "after", L.after }, { "match", L.match },
          { "matchDb", L.matchDb }, { "channels", L.channels }, { "roleBox", L.roleBox }, { "about", L.about } },
        { { "question", L.question }, { "finding", L.finding }, { "subline", L.subline }, { "hero", L.hero } },
        { { "heroLabel", L.heroLabel }, { "heroValue", L.heroValue } },
        { { "status", L.status }, { "cpu", L.cpu }, { "toolbarControls", L.toolbarControls } },
        tabs };
}

// The band each group must sit inside.
std::vector<Rect> groupParents (const Layout& L, Rect window)
{
    return { window, L.titleBar, L.headline, L.hero, L.toolbar, L.dock };
}
} // namespace

TEST_CASE ("Scope frame: nothing overlaps, nothing leaves its band, at every window size (#93)")
{
    for (const auto& [w, h] : kSizes)
    {
        CAPTURE (w); CAPTURE (h);
        const auto L = layoutFor (w, h);
        const Rect window (0, 0, w, h);
        const auto groups  = siblingGroups (L);
        const auto parents = groupParents (L, window);
        REQUIRE (groups.size() == parents.size());
        for (size_t g = 0; g < groups.size(); ++g)
        {
            for (size_t i = 0; i < groups[g].size(); ++i)
            {
                const auto& a = groups[g][i];
                CAPTURE (a.name);
                CHECK (! a.r.isEmpty());
                CHECK (parents[g].contains (a.r));
                for (size_t j = i + 1; j < groups[g].size(); ++j)
                {
                    CAPTURE (groups[g][j].name);
                    CHECK_FALSE (a.r.intersects (groups[g][j].r));
                }
            }
        }
    }
}

TEST_CASE ("Scope frame: at the design size every band sits where the mockup puts it (#93)")
{
    const auto L = layoutFor (tk::size::windowW, tk::size::windowH);
    CHECK (L.titleBar == Rect (0, 0, 1280, tk::size::titleBar));
    CHECK (L.question.getY() == tk::size::headlineTop);
    CHECK (L.toolbar.getY() == tk::size::toolbarTop);
    CHECK (L.toolbar.getHeight() == tk::size::toolbarHeight);
    CHECK (L.plot.getY() == tk::size::plotTop);
    CHECK (L.dock == Rect (0, 800 - tk::size::dock, 1280, tk::size::dock));
    CHECK (L.plot.getBottom() == L.dock.getY() - tk::size::plotGap);
    CHECK (L.plot.getX() == tk::size::margin);
    CHECK (L.plot.getRight() == 1280 - tk::size::margin);
    for (const auto& t : L.tab)
        CHECK (t.getWidth() == tk::size::tabW);
    CHECK (L.measure.getRight() == 1280 - tk::size::margin);
    CHECK (L.measure.getWidth() == tk::size::measureW);
    CHECK (L.about.getRight() == 1280 - tk::size::margin);
}

TEST_CASE ("Scope frame: only the plot area takes the extra space (#93)")
{
    const auto base = layoutFor (tk::size::windowW, tk::size::windowH);
    for (const auto& [w, h] : kSizes)
    {
        CAPTURE (w); CAPTURE (h);
        const auto L = layoutFor (w, h);
        CHECK (L.titleBar.getHeight() == base.titleBar.getHeight());
        CHECK (L.headline.getHeight() == base.headline.getHeight());
        CHECK (L.finding.getHeight()  == base.finding.getHeight());
        CHECK (L.toolbar.getHeight()  == base.toolbar.getHeight());
        CHECK (L.dock.getHeight()     == base.dock.getHeight());
        CHECK (L.hero.getWidth()      == base.hero.getWidth());
        CHECK (L.plot.getHeight() == h - tk::size::plotTop - tk::size::plotGap - tk::size::dock);
        CHECK (L.plot.getWidth()  == w - 2 * tk::size::margin);
        // Tabs never grow past their design width.
        for (const auto& t : L.tab)
            CHECK (t.getWidth() <= tk::size::tabW);
    }
}

TEST_CASE ("Scope frame: at the smallest window, text still has room (#93)")
{
    const auto L = layoutFor (tk::size::windowMinW, tk::size::windowMinH);
    CHECK (L.finding.getWidth() >= 560);          // a one-line finding at 30 px
    CHECK (L.plot.getHeight()   >= 280);          // a plot you can still read
    // Three knob columns (Waveform's test wave, #67) leave the tabs 46 px
    // each, split evenly. The real frame splits by each label's width, so
    // "Compression" gets more and every label fits at 75 % or more: the UI
    // test with real fonts checks that.
    for (const auto& t : L.tab)
        CHECK (t.getWidth() >= 46);
    CHECK (L.logo.getRight() < L.channels.getX());
    CHECK (L.logo.getRight() + 12 <= L.before.getX());   // before/after clear of the logo (#54)
}

TEST_CASE ("Scope frame: the LISTEN tabs sit left of the divider, the TEST tabs right of it (#93)")
{
    for (const auto& [w, h] : kSizes)
    {
        const auto L = layoutFor (w, h);
        for (int i = 0; i < scope::frame::kTabCount; ++i)
        {
            CAPTURE (i);
            if (i < scope::frame::kListenTabs) CHECK (L.tab[(size_t) i].getRight() <= L.dockDividerX);
            else                                CHECK (L.tab[(size_t) i].getX()     >  L.dockDividerX);
        }
    }
}

TEST_CASE ("Scope frame: dock tabs are sized from their labels: never narrower than a label while the labels fit")
{
    using scope::frame::tabWidths;
    using scope::frame::TabNeeds;
    const int designW = (int) tk::size::tabW;
    auto sum = [] (const std::array<int, scope::frame::kTabCount>& a) { int s = 0; for (int v : a) s += v; return s; };

    // Labels 18..72 px wide, with 4 px of pad and 8 px of air each.
    TabNeeds need;
    need.text = { 18, 48, 50, 30, 15, 54, 45, 72, 58, 53 };
    need.pad = 4;
    need.air = 8;

    // Room to spare: design width each, wider where a label needs it.
    auto w = tabWidths (900, &need);
    for (int i = 0; i < scope::frame::kTabCount; ++i) CHECK (w[(size_t) i] == juce::jmax (designW, need.need (i)));

    // Tight: short labels give room to long ones; every label keeps its air; the row fills.
    w = tabWidths (600, &need);
    CHECK (sum (w) == 600);
    for (int i = 0; i < scope::frame::kTabCount; ++i) CHECK (w[(size_t) i] >= need.need (i));
    CHECK (w[7] > w[4]);   // "Compression" wider than "Null"

    // Too tight even for labels and air: the air goes, each tab keeps its pad, and
    // every label gets the same room for its width, so one scale fits them all.
    w = tabWidths (400, &need);
    CHECK (sum (w) == 400);
    const double r = (400.0 - 10 * need.pad) / 443.0;   // 443: the labels' total width
    for (int i = 0; i < scope::frame::kTabCount; ++i)
    {
        CAPTURE (i);
        const double room = w[(size_t) i] - need.pad;
        CHECK (room >  need.text[(size_t) i] * r - 1.0);        // the shared scale, less rounding
        CHECK (room <  need.text[(size_t) i] * r + 2.0);        // and no more than rounding
    }

    // No label widths: ten equal tabs, never wider than the design.
    w = tabWidths (560, nullptr);
    for (int v : w) CHECK (v == 56);
    w = tabWidths (2000, nullptr);
    for (int v : w) CHECK (v == designW);
}

TEST_CASE ("Scope frame: at 960 px a dock whose labels run wide tightens its spacing, and nothing moves where they fit")
{
    using scope::frame::layoutFor;
    using scope::frame::TabNeeds;
    namespace sz = tk::size;
    auto labelRoom = [] (const scope::frame::Layout& L, const TabNeeds& n)
    {
        int room = 0;
        const int pad = L.dockTight ? juce::jmin (n.pad, scope::frame::kTightTabPad) : n.pad;
        for (const auto& t : L.tab) room += t.getWidth() - pad;
        return room;
    };

    // macOS's bold tab labels at design size: 568 px in all (from the hosted
    // runner, where the labels shrank to 0.746 of design in 424 px of room).
    TabNeeds mac;
    mac.text = { 34, 66, 66, 50, 30, 70, 62, 84, 64, 42 };
    mac.pad = 4;
    mac.air = 8;
    int sumText = 0;
    for (int v : mac.text) sumText += v;
    REQUIRE (sumText == 568);

    const auto L = layoutFor (sz::windowMinW, sz::windowMinH, &mac);
    CHECK (L.dockTight);
    // Every label keeps 0.8 of its design width or more, the floor the frame's
    // tests hold every label's height to, with room to spare for rounding.
    CHECK ((double) labelRoom (L, mac) / sumText >= 0.85);
    // Still inside the window, clear of the knobs, with the divider between the groups.
    CHECK (L.tabs.getX() >= sz::gapSmall);
    CHECK (L.tab[9].getRight() + sz::gap <= L.knob[0].getX());
    CHECK (L.tab[4].getRight() < L.dockDividerX);
    CHECK (L.dockDividerX < L.tab[5].getX());
    CHECK (L.knob[2].getRight() < L.measure.getX());
    CHECK (L.measure.getRight() == sz::windowMinW - sz::margin);

    // Where the labels fit, the dock keeps its spacing: Windows-sized labels
    // at the design window, and Mac's at 1280.
    TabNeeds win = mac;
    win.text = { 28, 56, 58, 44, 25, 60, 52, 72, 56, 36 };
    for (auto [n, width] : { std::pair { &win, (int) sz::windowW }, std::pair { &mac, 1280 } })
    {
        CAPTURE (width);
        const auto F = layoutFor (width, 800, n);
        CHECK_FALSE (F.dockTight);
        CHECK (F.tabs.getX() == sz::margin);
        CHECK (F.tabs.getRight() + 2 * sz::gap == F.knob[0].getX());
        CHECK (F.tab[5].getX() - F.tab[4].getRight() == sz::gap);   // the divider's full gap
    }
}

