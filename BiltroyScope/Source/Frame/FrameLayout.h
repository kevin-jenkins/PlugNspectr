/*
  ==============================================================================
    Biltroy Scope  -  Frame/FrameLayout.h

    Where everything in Scope's window goes, from the window size alone
    (kevin-jenkins/biltroy-bench-backlog#93). Top to bottom:

      title bar   logo at left; before/after, channel choice, role switch and
                  About at right
      headline    the tab's question, its finding, a supporting line, and the
                  one big number at right
      toolbar     a short status note at left; at right the tab's controls,
                  then the plugin's processing cost
      plot area   the tab's own plots
      dock        the tabs; on a TEST tab, its knobs and Measure at bottom right

    Only the plot area grows with the window: every band above it and the
    dock keep their design heights, so text never scales past its design size.
    Pure arithmetic on the theme's sizes, so tests can check every window size.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include <array>
#include "BiltroyThemeTokens.h"

namespace scope::frame
{
namespace tk = biltroy::theme;

using Rect = juce::Rectangle<int>;

// Fixed widths this layout adds to the theme's sizes.
inline constexpr int kChannelChipW = 168;  // the channel chip: icon, "Both channels", chevron
inline constexpr int kRoleW       = 200;   // the role switch
inline constexpr int kAboutW      = 32;
// Before | After, Match and the match's dB (#54): each label plus 16 px, the
// readout "measuring..." wide. 264 px in all, so they fit beside the logo at
// the smallest window.
inline constexpr int kBeforeW = 58, kAfterW = 50, kMatchW = 58, kMatchDbW = 72;
inline constexpr int kSideGap = 8, kMatchDbGap = 6;
inline constexpr int kLogoW       = 160;   // monogram and "Scope"
inline constexpr int kHeroW       = 280;   // the big number's column
inline constexpr int kToolbarControlsW = 480;
// The plugin's processing cost (#72), at the toolbar's right: its two lines
// and Reset.
inline constexpr int kCpuW = 300;
inline constexpr int kKnobColumnW = 96;    // knob plus its readout
inline constexpr int kTabCount    = 10;
inline constexpr int kListenTabs  = 5;     // the tabs left of the LISTEN | TEST divider
// A tab's pad, both sides together, in a dock tightened for labels that don't
// fit (1 px a side; the frame's tabs use 2 px a side otherwise).
inline constexpr int kTightTabPad = 2;

struct Layout
{
    Rect titleBar, logo, channels, roleBox, snapshot, about;
    Rect before, after, match, matchDb;   // before/after (#54), left of the channel chip
    Rect headline, question, finding, subline, hero, heroLabel, heroValue;
    Rect toolbar, status, cpu, toolbarControls;
    Rect plot;
    Rect dock, tabs, measure;
    std::array<Rect, 3> knob {};   // the test signal's knob columns; [2] is beside Measure
    std::array<Rect, kTabCount> tab {};
    int  dockDividerX = 0;   // between the LISTEN and TEST groups
    bool dockTight = false;  // the dock tightened its spacing for labels that don't fit
};

// What each dock tab's label asks for: the label's width at its design size,
// plus `pad` that never shrinks and `air` the label would like either side.
struct TabNeeds
{
    std::array<int, kTabCount> text {};
    int pad = 0, air = 0;
    int need (int i) const { return juce::jmax (1, text[(size_t) i]) + pad + air; }
};

// Tab widths for a row `avail` px wide. With no label widths, ten equal tabs
// of at most the design width. With them a tab is never narrower than its
// label while the labels fit: a short label ("Null") leaves room for a long
// one ("Compression"). Only when even the bare labels don't fit does the air
// go, and the rest is shared out in proportion to the labels, so that one
// scale shrinks every label alike, and as little as it can.
inline std::array<int, kTabCount> tabWidths (int avail, const TabNeeds* n)
{
    std::array<int, kTabCount> out {};
    const int designW = (int) tk::size::tabW;
    if (n == nullptr)
    {
        out.fill (juce::jmin (designW, avail / kTabCount));
        return out;
    }
    int sumWant = 0, sumNeed = 0, sumText = 0;
    for (int i = 0; i < kTabCount; ++i)
    {
        sumWant += juce::jmax (designW, n->need (i));
        sumNeed += n->need (i);
        sumText += juce::jmax (1, n->text[(size_t) i]);
    }
    if (sumWant <= avail)
    {
        for (int i = 0; i < kTabCount; ++i) out[(size_t) i] = juce::jmax (designW, n->need (i));
        return out;
    }
    int used = 0;
    if (sumNeed <= avail)
    {
        // Every label fits with its air: share the spare room out evenly.
        const int spare = avail - sumNeed;
        for (int i = 0; i < kTabCount; ++i)
            used += (out[(size_t) i] = n->need (i) + spare / kTabCount);
    }
    else
    {
        // Each tab keeps its pad; the rest goes in proportion to the labels,
        // so every label has the same room for its width.
        const juce::int64 room = juce::jmax (0, avail - kTabCount * n->pad);
        for (int i = 0; i < kTabCount; ++i)
            used += (out[(size_t) i] = n->pad + (int) (juce::jmax (1, n->text[(size_t) i]) * room / sumText));
    }
    // The odd pixels, left to right, so the row fills.
    for (int i = 0; used < avail && i < kTabCount; ++i, ++used)
        ++out[(size_t) i];
    return out;
}

// Title bar: the logo at left; the controls from the right edge in.
inline void layoutTitleBar (Layout& L, int w)
{
    namespace sz = tk::size;
    const int m = sz::margin;
    L.titleBar = { 0, 0, w, sz::titleBar };
    L.logo     = { m, 0, kLogoW, sz::titleBar };
    {
        int x = w - m;
        x -= kAboutW;
        L.about    = { x, (sz::titleBar - kAboutW) / 2, kAboutW, kAboutW };
        x -= sz::gap + kAboutW;
        L.snapshot = { x, (sz::titleBar - kAboutW) / 2, kAboutW, kAboutW };   // #58
        x -= sz::gap + kRoleW;
        L.roleBox  = { x, (sz::titleBar - sz::controlHeight) / 2, kRoleW, sz::controlHeight };
        x -= sz::gap + kChannelChipW;
        L.channels = { x, (sz::titleBar - sz::controlHeight) / 2, kChannelChipW, sz::controlHeight };
        const int y = (sz::titleBar - sz::controlHeight) / 2;
        x -= sz::gap + kMatchDbW;
        L.matchDb  = { x, y, kMatchDbW, sz::controlHeight };
        x -= kMatchDbGap + kMatchW;
        L.match    = { x, y, kMatchW, sz::controlHeight };
        x -= kSideGap + kAfterW;
        L.after    = { x, y, kAfterW, sz::controlHeight };
        x -= kBeforeW;
        L.before   = { x, y, kBeforeW, sz::controlHeight };
    }
}

// Headline: question, finding, supporting line; the number at right.
inline void layoutHeadline (Layout& L, int w)
{
    namespace sz = tk::size;
    const int m = sz::margin;
    L.headline = { m, sz::titleBar, w - 2 * m, sz::toolbarTop - sz::titleBar };
    {
        auto text  = L.headline;
        L.hero     = text.removeFromRight (kHeroW);
        text.removeFromRight (sz::gap * 2);
        const int top = sz::headlineTop;
        L.question = { text.getX(), top,      text.getWidth(), 18 };
        L.finding  = { text.getX(), top + 22, text.getWidth(), 40 };
        L.subline  = { text.getX(), top + 66, text.getWidth(), 22 };
        L.heroLabel = { L.hero.getX(), top,      L.hero.getWidth(), 16 };
        L.heroValue = { L.hero.getX(), top + 18, L.hero.getWidth(), 70 };
    }
}

// Toolbar: the status note, then the controls and the processing cost at right.
inline void layoutToolbar (Layout& L, int w)
{
    namespace sz = tk::size;
    const int m = sz::margin;
    L.toolbar = { m, sz::toolbarTop, w - 2 * m, sz::toolbarHeight };
    {
        auto bar = L.toolbar;
        L.toolbarControls = bar.removeFromRight (juce::jmin (kToolbarControlsW, bar.getWidth() / 2));
        // The plugin's processing cost at the far right, so the status note
        // keeps its width.
        L.cpu = L.toolbarControls.removeFromRight (juce::jmin (kCpuW, L.toolbarControls.getWidth() - sz::gap - 1));
        L.toolbarControls.removeFromRight (sz::gap);
        bar.removeFromRight (sz::gap);
        L.status = bar;
    }
}

// Dock: the tabs, the TEST knobs and Measure at the bottom.
inline void layoutDock (Layout& L, int w, int h, const TabNeeds* tabNeeds)
{
    namespace sz = tk::size;
    const int m = sz::margin;
    L.dock = { 0, h - sz::dock, w, sz::dock };
    {
        // The dock's spacing. Where the labels don't fit at their design size
        // (a narrow window, or a platform whose fonts run wide, as macOS's
        // do at 960 px), the dock tightens its own spacing before any label
        // shrinks: the left margin, the gaps either side of the knobs and the
        // divider's. Where the labels fit, nothing moves.
        struct Spacing { int left, afterMeasure, beforeKnobs, divider; };
        const Spacing normal { m, sz::gap, sz::gap * 2, sz::gap };
        const Spacing tight  { sz::gapSmall, sz::gapSmall, sz::gap, sz::gapSmall };
        const int fixedRight = sz::measureW + 3 * kKnobColumnW;
        auto tabRoom = [&] (const Spacing& sp)
        {
            return w - sp.left - m - fixedRight - sp.afterMeasure - sp.beforeKnobs - sp.divider;
        };
        bool squeezed = false;
        if (tabNeeds != nullptr)
        {
            int sumNeed = 0;
            for (int i = 0; i < kTabCount; ++i) sumNeed += tabNeeds->need (i);
            squeezed = sumNeed > tabRoom (normal);
        }
        const Spacing& sp = squeezed ? tight : normal;
        L.dockTight = squeezed;
        // ...and each tab's pad goes to a pixel a side.
        TabNeeds tightNeeds;
        if (squeezed)
        {
            tightNeeds = *tabNeeds;
            tightNeeds.pad = juce::jmin (tightNeeds.pad, kTightTabPad);
        }
        const TabNeeds* needs = squeezed ? &tightNeeds : tabNeeds;

        auto row = L.dock.withTrimmedLeft (sp.left).withTrimmedRight (m);
        const int y = L.dock.getY() + (sz::dock - sz::tabH) / 2;
        L.measure   = row.removeFromRight (sz::measureW).withY (L.dock.getY() + (sz::dock - sz::measureH) / 2)
                                                        .withHeight (sz::measureH);
        row.removeFromRight (sp.afterMeasure);
        L.knob[2] = row.removeFromRight (kKnobColumnW).withY (y).withHeight (sz::tabH);
        L.knob[1] = row.removeFromRight (kKnobColumnW).withY (y).withHeight (sz::tabH);
        L.knob[0] = row.removeFromRight (kKnobColumnW).withY (y).withHeight (sz::tabH);
        row.removeFromRight (sp.beforeKnobs);
        L.tabs = row.withY (y).withHeight (sz::tabH);

        // Tabs share what's left (see tabWidths); the divider takes its gap
        // between the groups.
        const auto widths = tabWidths (L.tabs.getWidth() - sp.divider, needs);
        int x = L.tabs.getX();
        for (int i = 0; i < kTabCount; ++i)
        {
            if (i == kListenTabs)
            {
                L.dockDividerX = x + sp.divider / 2;
                x += sp.divider;
            }
            L.tab[(size_t) i] = { x, y, widths[(size_t) i], sz::tabH };
            x += widths[(size_t) i];
        }
    }
}

// Plot area: everything between the toolbar and the dock.
inline void layoutPlot (Layout& L, int w)
{
    namespace sz = tk::size;
    const int m = sz::margin;
    const int plotBottom = L.dock.getY() - sz::plotGap;
    L.plot = { m, sz::plotTop, w - 2 * m, juce::jmax (0, plotBottom - sz::plotTop) };
}

inline Layout layoutFor (int w, int h, const TabNeeds* tabNeeds = nullptr)
{
    Layout L;
    layoutTitleBar (L, w);
    layoutHeadline (L, w);
    layoutToolbar (L, w);
    layoutDock (L, w, h, tabNeeds);
    layoutPlot (L, w);   // after the dock: it ends where the dock starts
    return L;
}
} // namespace scope::frame
