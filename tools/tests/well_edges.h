#pragma once
// Lines on the edges of a rounded plot well (kevin-jenkins/biltroy-bench-
// backlog#133): in Scope's style the well's right and bottom edges are
// exclusive, so a gridline or cursor on them belongs on the last column or
// row inside, and nothing of them belongs outside the well or in its corners.

#include <JuceHeader.h>
#include <functional>

namespace welledge
{
// A well's pixels, inclusive: the bounding box of its fill colour in `area`.
struct Box
{
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    bool valid() const { return x1 - x0 > 100 && y1 - y0 > 100; }
};

inline Box find (const juce::Image& img, juce::Colour fill, juce::Rectangle<int> area)
{
    Box b;
    area = area.getIntersection (img.getBounds());
    for (int y = area.getY(); y < area.getBottom(); ++y)
        for (int x = area.getX(); x < area.getRight(); ++x)
            if (img.getPixelAt (x, y) == fill)
            {
                b.x0 = juce::jmin (b.x0, x); b.y0 = juce::jmin (b.y0, y);
                b.x1 = juce::jmax (b.x1, x); b.y1 = juce::jmax (b.y1, y);
            }
    return b;
}

// The same from a plot's rectangle (its right and bottom edges exclusive,
// its last column and row where Plot::lineCol and lineRow put them).
inline Box fromRect (juce::Rectangle<float> r)
{
    Box b;
    b.x0 = juce::roundToInt (r.getX()); b.y0 = juce::roundToInt (r.getY());
    b.x1 = (int) r.getRight() - 1; b.y1 = (int) r.getBottom() - 1;   // as Plot::lineCol / lineRow
    return b;
}

using Is = std::function<bool (juce::Colour)>;

// A pure-primary sentinel, also blended over the well or antialiased.
inline Is hue (juce::Colour want)
{
    return [want] (juce::Colour c)
    {
        auto on = [] (juce::uint8 v) { return v > 0x80; };
        const int hi = juce::jmax (c.getRed(), c.getGreen(), c.getBlue());
        if (hi < 0x60) return false;
        auto lit = [hi] (int v) { return v > hi / 2 + 20; };
        return lit (c.getRed()) == on (want.getRed()) && lit (c.getGreen()) == on (want.getGreen())
            && lit (c.getBlue()) == on (want.getBlue());
    };
}

// Rows of column x, clear of the corners (radius r), where `is` holds.
inline int rowsIn (const juce::Image& img, int x, const Box& b, int r, const Is& is)
{
    int n = 0;
    for (int y = b.y0 + r; y <= b.y1 - r; ++y) n += is (img.getPixelAt (x, y)) ? 1 : 0;
    return n;
}

// Pixels where `is` holds just outside the well (the column right of it, the
// row under it) or in its corners outside the rounded edge.
inline int outside (const juce::Image& img, const Box& b, float r, const Is& is)
{
    int n = 0;
    for (int y = b.y0; y <= b.y1; ++y) n += is (img.getPixelAt (b.x1 + 1, y)) ? 1 : 0;
    for (int x = b.x0; x <= b.x1; ++x) n += is (img.getPixelAt (x, b.y1 + 1)) ? 1 : 0;
    // Corner pixels whose centre lies more than a pixel outside the arc.
    const float cx[2] = { (float) b.x0 + r, (float) b.x1 + 1.0f - r };
    const float cy[2] = { (float) b.y0 + r, (float) b.y1 + 1.0f - r };
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j)
        {
            const int xa = i == 0 ? b.x0 : (int) cx[1], xb = i == 0 ? (int) cx[0] : b.x1;
            const int ya = j == 0 ? b.y0 : (int) cy[1], yb = j == 0 ? (int) cy[0] : b.y1;
            for (int y = ya; y <= yb; ++y)
                for (int x = xa; x <= xb; ++x)
                {
                    const float dx = (float) x + 0.5f - cx[i], dy = (float) y + 0.5f - cy[j];
                    if (std::sqrt (dx * dx + dy * dy) > r + 1.0f && is (img.getPixelAt (x, y))) ++n;
                }
        }
    return n;
}
} // namespace welledge
