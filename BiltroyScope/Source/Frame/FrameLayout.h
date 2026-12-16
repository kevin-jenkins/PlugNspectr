/*
  ==============================================================================
    Biltroy Scope  -  Frame/FrameLayout.h

    Where everything in Scope's window goes, from the window size alone
    (kevin-jenkins/biltroy-bench-backlog#93). Top to bottom:

      title bar   logo at left; channel choice, role switch and About at right
      headline    the tab's question, its finding, a supporting line, and the
                  one big number at right
      toolbar     a short status note at left, the tab's controls at right
      plot area   the tab's own plots
      dock        the tabs, and the tone knobs with Test Tone at bottom right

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
inline constexpr int kChannelSegW = 48;    // one of L+R / L / R / Side
inline constexpr int kChannelCount = 4;
inline constexpr int kRoleW       = 200;   // the role switch
inline constexpr int kAboutW      = 32;
inline constexpr int kLogoW       = 160;   // monogram and "Scope"
inline constexpr int kHeroW       = 280;   // the big number's column
inline constexpr int kToolbarControlsW = 480;
inline constexpr int kKnobColumnW = 96;    // knob plus its readout
inline constexpr int kTabCount    = 10;
inline constexpr int kListenTabs  = 5;     // the tabs left of the LISTEN | TEST divider

struct Layout
{
    Rect titleBar, logo, channels, roleBox, about;
    Rect headline, question, finding, subline, hero, heroLabel, heroValue;
    Rect toolbar, status, toolbarControls;
    Rect plot;
    Rect dock, tabs, toneFreq, toneLevel, measure;
    std::array<Rect, kTabCount> tab {};
    int  dockDividerX = 0;   // between the LISTEN and TEST groups
};

// Tab widths for a row `avail` px wide. With no label widths, ten equal tabs
// of at most the design width. With them (each label's width at its design
// size, padding included) a tab is never narrower than its label while the
// labels fit: a short label ("Null") leaves room for a long one
// ("Compression"). Only when even the bare labels don't fit do all tabs
// shrink by one ratio, so every label shrinks alike, and as little as it can.
using TabNeeds = std::array<int, kTabCount>;
inline std::array<int, kTabCount> tabWidths (int avail, const TabNeeds* need)
{
    std::array<int, kTabCount> out {};
    const int designW = (int) tk::size::tabW;
    if (need == nullptr)
    {
        out.fill (juce::jmin (designW, avail / kTabCount));
        return out;
    }
    int sumWant = 0, sumNeed = 0;
    for (int i = 0; i < kTabCount; ++i)
    {
        sumWant += juce::jmax (designW, (*need)[(size_t) i]);
        sumNeed += juce::jmax (1, (*need)[(size_t) i]);
    }
    if (sumWant <= avail)
    {
        for (int i = 0; i < kTabCount; ++i) out[(size_t) i] = juce::jmax (designW, (*need)[(size_t) i]);
    }
    else if (sumNeed <= avail)
    {
        // Every label fits: share the spare room out evenly, the odd pixels left to right.
        const int spare = avail - sumNeed;
        for (int i = 0; i < kTabCount; ++i)
            out[(size_t) i] = juce::jmax (1, (*need)[(size_t) i]) + spare / kTabCount + (i < spare % kTabCount ? 1 : 0);
    }
    else
    {
        for (int i = 0; i < kTabCount; ++i)
            out[(size_t) i] = (int) ((juce::int64) juce::jmax (1, (*need)[(size_t) i]) * avail / sumNeed);
    }
    return out;
}

inline Layout layoutFor (int w, int h, const TabNeeds* tabNeeds = nullptr)
{
    namespace sz = tk::size;
    Layout L;
    const int m = sz::margin;

    // ── Title bar ────────────────────────────────────────────────────────────
    L.titleBar = { 0, 0, w, sz::titleBar };
    L.logo     = { m, 0, kLogoW, sz::titleBar };
    {
        int x = w - m;
        x -= kAboutW;
        L.about    = { x, (sz::titleBar - kAboutW) / 2, kAboutW, kAboutW };
        x -= sz::gap + kRoleW;
        L.roleBox  = { x, (sz::titleBar - sz::controlHeight) / 2, kRoleW, sz::controlHeight };
        x -= sz::gap + kChannelSegW * kChannelCount;
        L.channels = { x, (sz::titleBar - sz::segmentHeight) / 2, kChannelSegW * kChannelCount, sz::segmentHeight };
    }

    // ── Headline: question, finding, supporting line; the number at right ────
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

    // ── Toolbar ──────────────────────────────────────────────────────────────
    L.toolbar = { m, sz::toolbarTop, w - 2 * m, sz::toolbarHeight };
    {
        auto bar = L.toolbar;
        L.toolbarControls = bar.removeFromRight (juce::jmin (kToolbarControlsW, bar.getWidth() / 2));
        bar.removeFromRight (sz::gap);
        L.status = bar;
    }

    // ── Dock ─────────────────────────────────────────────────────────────────
    L.dock = { 0, h - sz::dock, w, sz::dock };
    {
        auto row = L.dock.reduced (m, 0);
        const int y = L.dock.getY() + (sz::dock - sz::tabH) / 2;
        L.measure   = row.removeFromRight (sz::measureW).withY (L.dock.getY() + (sz::dock - sz::measureH) / 2)
                                                        .withHeight (sz::measureH);
        row.removeFromRight (sz::gap);
        L.toneLevel = row.removeFromRight (kKnobColumnW).withY (y).withHeight (sz::tabH);
        L.toneFreq  = row.removeFromRight (kKnobColumnW).withY (y).withHeight (sz::tabH);
        row.removeFromRight (sz::gap * 2);
        L.tabs = row.withY (y).withHeight (sz::tabH);

        // Tabs share what's left (see tabWidths); the divider takes one gap
        // between the groups.
        const auto widths = tabWidths (L.tabs.getWidth() - sz::gap, tabNeeds);
        int x = L.tabs.getX();
        for (int i = 0; i < kTabCount; ++i)
        {
            if (i == kListenTabs)
            {
                L.dockDividerX = x + sz::gap / 2;
                x += sz::gap;
            }
            L.tab[(size_t) i] = { x, y, widths[(size_t) i], sz::tabH };
            x += widths[(size_t) i];
        }
    }

    // ── Plot area: everything between the toolbar and the dock ───────────────
    const int plotBottom = L.dock.getY() - sz::plotGap;
    L.plot = { m, sz::plotTop, w - 2 * m, juce::jmax (0, plotBottom - sz::plotTop) };
    return L;
}
} // namespace scope::frame
