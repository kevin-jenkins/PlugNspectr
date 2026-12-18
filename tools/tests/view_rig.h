// The rigs and pixel counters the Scope UI and view tests share.
//
//  - ScopeRig: a Scope instance with its own role memory (no named segment),
//    prepared at kSR, whose window opens and closes as a host's does.
//  - rendersSomething, textWidth, countShownButtons: whether a component
//    paints anything, how wide a font sets a text, and how many buttons of a
//    name show under a component.
//  - countExact / countHue / countNear: how many pixels of an image show a
//    colour, exactly, by hue, or within a tolerance.
#pragma once

#include "doctest.h"
#include "helpers.h"
#include "Plugin/ScopeProcessor.h"
#include "Plugin/ScopeEditor.h"
#include "Frame/ScopeFrame.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace scopetest
{
struct ScopeRig
{
    static constexpr int kBlock = 512;   // the host's buffer size

    scope::RoleShared shared;
    BiltroyScopeProcessor p;
    std::unique_ptr<BiltroyScopeEditor> e;

    ScopeRig()
    {
        std::memset ((void*) &shared, 0, sizeof (shared));
        p.attachRoleForTest (&shared);
        p.prepareToPlay (kSR, kBlock);
    }
    ~ScopeRig() { close(); }

    // Opens the window as a host does; an open one closes first.
    BiltroyScopeEditor& open()
    {
        close();
        e.reset (dynamic_cast<BiltroyScopeEditor*> (p.createEditorIfNeeded()));
        REQUIRE (e != nullptr);
        return *e;
    }
    // Closes the window as a host does: the processor hears of it first.
    void close()
    {
        if (e != nullptr) p.editorBeingDeleted (e.get());
        e.reset();
    }
    // Sets the Post role and opens its window: the frame round Post's tabs.
    scope::ScopeFrame& openPost()
    {
        p.setRoleSetting (BiltroyScopeProcessor::RoleSetting::Post);
        open();
        return frame();
    }
    scope::ScopeFrame& frame()
    {
        REQUIRE (e != nullptr);
        REQUIRE (e->frameForTest() != nullptr);
        return *e->frameForTest();
    }
};

// A ScopeRig with the Post role's window already open.
struct PostRig : ScopeRig
{
    PostRig() { openPost(); }
};

// Paints the whole component, as a host would, and checks it isn't blank.
inline bool rendersSomething (juce::Component& c)
{
    const auto img = c.createComponentSnapshot (c.getLocalBounds());
    juce::Colour first = img.getPixelAt (0, 0);
    for (int y = 0; y < img.getHeight(); y += 7)
        for (int x = 0; x < img.getWidth(); x += 7)
            if (img.getPixelAt (x, y) != first) return true;
    return false;
}

// The width `f` sets `t` at, rounded up.
inline int textWidth (const juce::Font& f, const juce::String& t)
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, t, 0.0f, 0.0f);
    return (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
}

// Every visible, showing button anywhere under `root` whose text is `text`.
inline int countShownButtons (juce::Component& root, const juce::String& text)
{
    int n = 0;
    for (auto* c : root.getChildren())
    {
        if (! c->isVisible()) continue;
        if (auto* b = dynamic_cast<juce::Button*> (c))
            if (b->getButtonText() == text) ++n;
        n += countShownButtons (*c, text);
    }
    return n;
}

// Pixels exactly `want`.
inline int countExact (const juce::Image& img, juce::Colour want)
{
    int n = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
            n += img.getPixelAt (x, y) == want ? 1 : 0;
    return n;
}

// Pixels of `want`'s hue: bright enough to read (a channel over 60), with the
// same channels lit (over half the brightest, plus 20) as `want` has over 0x80.
inline int countHue (const juce::Image& img, juce::Colour want)
{
    auto on = [] (juce::uint8 v) { return v > 0x80; };
    int n = 0;
    for (int y = 0; y < img.getHeight(); ++y)
        for (int x = 0; x < img.getWidth(); ++x)
        {
            const auto c = img.getPixelAt (x, y);
            const int r = c.getRed(), g = c.getGreen(), b = c.getBlue();
            const int hi = juce::jmax (r, g, b);
            if (hi < 60) continue;
            auto lit = [&] (int v) { return v > hi / 2 + 20; };
            n += (lit (r) == on (want.getRed()) && lit (g) == on (want.getGreen()) && lit (b) == on (want.getBlue())) ? 1 : 0;
        }
    return n;
}

// Whether every channel of `a` is within `tol` of `b`'s.
inline bool closeTo (juce::Colour a, juce::Colour b, int tol)
{
    return std::abs ((int) a.getRed()   - (int) b.getRed())   <= tol
        && std::abs ((int) a.getGreen() - (int) b.getGreen()) <= tol
        && std::abs ((int) a.getBlue()  - (int) b.getBlue())  <= tol;
}

// Pixels within `tol` of `want` in every channel, in `area`. An empty area
// counts none. The caller names the tolerance: antialiasing needs more room
// than a flat fill.
inline int countNear (const juce::Image& img, juce::Colour want, int tol,
                      juce::Rectangle<int> area)
{
    area = area.getIntersection (img.getBounds());
    int n = 0;
    for (int y = area.getY(); y < area.getBottom(); ++y)
        for (int x = area.getX(); x < area.getRight(); ++x)
            n += closeTo (img.getPixelAt (x, y), want, tol) ? 1 : 0;
    return n;
}

// The same over the whole image.
inline int countNear (const juce::Image& img, juce::Colour want, int tol)
{
    return countNear (img, want, tol, img.getBounds());
}
} // namespace scopetest
