/*
  ==============================================================================
    Biltroy Scope  -  Frame/ScopeSnapshot.h

    The title bar's snapshot button (kevin-jenkins/biltroy-bench-backlog#58)
    and what its menu does, the same on every tab: Save PNG (the graph at 2x),
    Copy image (to the system clipboard), Export CSV (the tab's table, from
    pns::exporting). The tab gives only its view and its table.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Theme/ScopeTheme.h"

namespace scope
{
namespace snapshot
{
inline constexpr float kScale = 2.0f;   // a PNG or copied image, at twice the window's size

// The view as drawn, at `scale` times its size, over `background` (the
// window's colour: some views leave their background to the window).
juce::Image capture (juce::Component& view, juce::Colour background, float scale = kScale);

// A file name for a snapshot of `tab`, legal on every OS ("Attack/Rel" too).
juce::String fileName (const juce::String& tab, const juce::String& extension, juce::Time when);

// A packed device-independent bitmap of `img` (BITMAPINFOHEADER, 32 bits,
// bottom-up rows, opaque): Windows' CF_DIB. Portable, so it can be tested.
juce::MemoryBlock dib (const juce::Image& img);

// `img` on the system clipboard (Windows: CF_DIB and PNG; macOS: PNG). False
// where there is no clipboard for images, or it was busy.
bool copyImage (const juce::Image& img);

// Menu item ids.
enum { kSavePng = 1, kCopyImage, kExportCsv };
} // namespace snapshot

// A camera in the title bar: it opens the snapshot menu.
class SnapshotButton : public juce::Button
{
public:
    SnapshotButton() : juce::Button ("Snapshot")
    {
        setTooltip ("Save or copy this graph, or export its numbers");
        setMouseClickGrabsKeyboardFocus (false);
        setWantsKeyboardFocus (true);
    }

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        namespace tk = ::biltroy::theme;
        const auto b = getLocalBounds().toFloat();
        const float d = juce::jmin (b.getWidth(), b.getHeight()) - 8.0f;
        const auto box = juce::Rectangle<float> (d, d * 0.72f).withCentre (b.getCentre().translated (0.0f, d * 0.06f));
        g.setColour (theme::colour ((over || down) ? tk::colour::text::primary : tk::colour::text::secondary));
        g.drawRoundedRectangle (box, d * 0.12f, tk::stroke::icon);
        const float lens = d * 0.36f;
        g.drawEllipse (juce::Rectangle<float> (lens, lens).withCentre (box.getCentre()), tk::stroke::icon);
        g.fillRect (juce::Rectangle<float> (d * 0.30f, d * 0.12f).withCentre ({ box.getCentreX(), box.getY() - d * 0.04f }));
        if (hasKeyboardFocus (false))
        {
            g.setColour (theme::colour (tk::colour::text::cursor));
            g.drawRoundedRectangle (b.reduced (1.5f), 4.0f, 1.0f);
        }
    }

    // The menu. A tab with nothing to export says so when Export CSV is
    // chosen: building its table just to open the menu could take a while.
    static juce::PopupMenu buildMenu()
    {
        juce::PopupMenu m;
        m.addItem (snapshot::kSavePng,   "Save PNG...");
        m.addItem (snapshot::kCopyImage, "Copy image");
        m.addItem (snapshot::kExportCsv, "Export CSV...");
        return m;
    }
};
} // namespace scope
