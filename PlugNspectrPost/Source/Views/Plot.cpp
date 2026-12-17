/*
  ==============================================================================
    Plot.cpp  -  the shared plot component (kevin-jenkins/biltroy-bench-backlog#96)
  ==============================================================================
*/

#include "Plot.h"
#include "../PlugNspectrTheme.h"

namespace pns::plot
{
PlotStyle PlotStyle::classic()
{
    PlotStyle s;
    s.background = PnsTheme::kBgDark;
    s.well       = PnsTheme::kBgPanel;
    s.wellBorder = PnsTheme::kBorderSubtle;
    s.wellRadius = 8.0f;
    s.grid       = PnsTheme::kGridLine;
    s.zeroLine   = PnsTheme::kZeroLine;
    s.tickLabel  = PnsTheme::kGridLabel;
    s.zeroLabel  = PnsTheme::kTextSecondary;
    s.tickFont   = PnsTheme::fontLabel();

    s.pre        = PnsTheme::kColorPre;
    s.post       = PnsTheme::kColorPost;
    s.reference  = PnsTheme::kTextSecondary;
    s.second     = juce::Colour (232, 121, 249);   // 1.x's second EQ curve: a soft magenta
    s.preAlpha   = PnsTheme::kColorPreAlpha;
    s.preStroke = 1.0f; s.postStroke = 2.0f; s.referenceStroke = 1.0f;
    s.postFillAlpha = 0.10f; s.preFillAlpha = 0.05f;
    s.glow = true;

    s.cursorLine      = PnsTheme::kAccentPrimary.withAlpha (0.45f);
    s.cursorBox       = PnsTheme::kBgDark.withAlpha (0.92f);
    s.cursorBoxBorder = PnsTheme::kAccentPrimary.withAlpha (0.7f);
    s.cursorText      = PnsTheme::kTextPrimary;
    s.cursorTextDim   = PnsTheme::kTextSecondary;
    s.lockDot         = PnsTheme::kAccentPrimary;
    s.cursorFont      = PnsTheme::fontLabel();

    s.title      = PnsTheme::kTextSecondary.brighter (0.25f);
    s.titleDim   = PnsTheme::kGridLabel;
    s.legendText = PnsTheme::kTextSecondary;
    s.markLine   = PnsTheme::kTextSecondary;
    s.markText   = PnsTheme::kTextSecondary;
    s.titleFont  = juce::Font (juce::FontOptions().withName (juce::Font::getDefaultSansSerifFontName())
                                                  .withHeight (10.5f).withStyle ("Bold"));
    s.titleTechFont = PnsTheme::fontLabel();
    s.legendFont = PnsTheme::fontLabel();

    s.preAverage  = PnsTheme::kColorPreAvg;
    s.postAverage = PnsTheme::kColorPostAvg;
    s.averageAlpha = 0.75f;
    s.gainChange  = PnsTheme::kColorGainRed;
    s.ceiling     = PnsTheme::kClipLine;
    s.warn        = PnsTheme::kWarn;
    s.panel       = PnsTheme::kBgPanel.withAlpha (0.86f);       // PnsTheme::drawFrostedPanel
    s.panelBorder = PnsTheme::kBorderSubtle.withAlpha (0.9f);
    s.panelRadius = (float) PnsTheme::kCornerRadius;
    s.panelText   = PnsTheme::kTextPrimary;
    s.chip        = PnsTheme::kBgDark.withAlpha (0.78f);        // Dynamics' readout chips
    s.chipBorder  = PnsTheme::kBorderSubtle;
    s.chipRadius  = 8.0f;
    s.highlight   = juce::Colours::white;
    s.scrim       = PnsTheme::kBgDark;
    s.readout       = PnsTheme::kBgWidget.withAlpha (0.85f);   // Stereo's readout table
    s.readoutBorder = PnsTheme::kBorderSubtle;
    s.threshold     = PnsTheme::kBorderActive;
    s.valueFont   = PnsTheme::fontSized (16.0f, true);
    s.messageFont = PnsTheme::fontPrimary();
    return s;
}

//==============================================================================
Plot::Plot (const PlotStyle& s, const PlotGeometry& geo, juce::Rectangle<float> area, Axis xAxis, Axis yAxis)
    : m_style (s), m_geo (geo), m_area (area), m_x (xAxis), m_y (yAxis)
{
    m_rect = { area.getX() + geo.marginL, area.getY() + geo.marginT,
               area.getWidth()  - geo.marginL - geo.marginR,
               area.getHeight() - geo.marginT - geo.marginB };
}

namespace
{
// v kept within [lo, hi], or left as it is when the well is too small to have
// an inside (lo > hi).
float within (float lo, float hi, float v) { return lo <= hi ? juce::jlimit (lo, hi, v) : v; }

void dashedLine (juce::Graphics& g, juce::Line<float> l, const float* dashes, int n, float width = 1.0f)
{
    juce::Path src, dashed;
    src.startNewSubPath (l.getStart());
    src.lineTo (l.getEnd());
    juce::PathStrokeType (width).createDashedStroke (dashed, src, dashes, n);
    g.fillPath (dashed);
}
constexpr float kGridDash[] = { 3.0f, 6.0f };
constexpr float kRefDash[]  = { 6.0f, 4.0f };
// The reference patterns, kRefDash first: dots, long-and-dot, long and
// sparse dots stay apart at a glance and in greyscale.
struct DashPattern { float d[4]; int n; };
constexpr DashPattern kRefDashes[kNumDashes] { { { 6.0f, 4.0f }, 2 }, { { 2.0f, 3.0f }, 2 },
                                               { { 10.0f, 3.0f, 2.0f, 3.0f }, 4 }, { { 14.0f, 6.0f }, 2 },
                                               { { 1.0f, 5.0f }, 2 } };
const DashPattern& refDash (int i) { return kRefDashes[(size_t) juce::jlimit (0, kNumDashes - 1, i)]; }
} // namespace

void Plot::drawWell (juce::Graphics& g) const
{
    g.setColour (m_style.well);
    g.fillRoundedRectangle (m_rect, m_style.wellRadius);
    if (! m_style.wellBorder.isTransparent())
    {
        g.setColour (m_style.wellBorder);
        g.drawRoundedRectangle (m_rect.reduced (0.5f), m_style.wellRadius, 1.0f);
    }
}

void Plot::clipToWell (juce::Graphics& g) const
{
    if (m_style.squareEdge) return;
    juce::Path well;
    well.addRoundedRectangle (m_rect, m_style.wellRadius);
    g.reduceClipRegion (well);
}

int Plot::lineRow (float y) const
{
    const int row = juce::roundToInt (y);
    return m_style.squareEdge ? row : juce::jmin (row, (int) m_rect.getBottom() - 1);
}

float Plot::yInWell (float y, float width) const
{
    const float lo = m_rect.getY() + 0.5f * width, hi = m_rect.getBottom() - 0.5f * width;
    return m_style.squareEdge || lo > hi ? y : juce::jlimit (lo, hi, y);
}

int Plot::lineCol (float x) const
{
    const int col = juce::roundToInt (x);
    return m_style.squareEdge ? col : juce::jmin (col, (int) m_rect.getRight() - 1);
}

void Plot::drawXGrid (juce::Graphics& g, const std::vector<Tick>& ticks) const
{
    const float px = m_rect.getX(), py = m_rect.getY(), right = m_rect.getRight(), bottom = m_rect.getBottom();
    {
        // The lines stay inside a rounded well: clipped to it, and one on its
        // right edge (exclusive) moved onto the last column (#133).
        juce::Graphics::ScopedSaveState inWell (g);
        clipToWell (g);
        g.setColour (m_style.grid);
        for (const auto& t : ticks)
        {
            const float gx = x (t.value);
            if (m_geo.dottedGrid)
            {
                const float dx = m_style.squareEdge ? gx : within (px + 0.5f, right - 0.5f, gx);
                dashedLine (g, { dx, py, dx, bottom }, kGridDash, 2);
            }
            else g.drawVerticalLine (lineCol (gx), py, bottom);
        }
    }
    g.setFont (m_style.tickFont);
    g.setColour (m_style.tickLabel);
    for (const auto& t : ticks)
    {
        const float gx = x (t.value);
        g.drawText (t.label, juce::roundToInt (gx) - (int) (m_geo.xLabelW / 2.0f),
                    juce::roundToInt (bottom) + (int) m_geo.xLabelGap,
                    (int) m_geo.xLabelW, (int) m_geo.xLabelH, juce::Justification::centred);
    }
}

void Plot::drawYGrid (juce::Graphics& g, const std::vector<Tick>& ticks) const
{
    const float px = m_rect.getX(), py = m_rect.getY(), right = m_rect.getRight(), bottom = m_rect.getBottom();
    auto isZero = [&] (const Tick& t) { return m_geo.zeroLine && std::abs (t.value) < 1.0e-3; };
    {
        // As drawXGrid: inside the well, a line on its bottom edge one row up.
        juce::Graphics::ScopedSaveState inWell (g);
        clipToWell (g);
        for (const auto& t : ticks)
        {
            const float gy = y (t.value);
            if (isZero (t))
            {
                g.setColour (m_style.zeroLine);
                g.drawHorizontalLine (lineRow (gy), px, right);
            }
            else
            {
                g.setColour (m_style.grid);
                if (m_geo.dottedGrid)
                {
                    const float dy = m_style.squareEdge ? gy : within (py + 0.5f, bottom - 0.5f, gy);
                    dashedLine (g, { px, dy, right, dy }, kGridDash, 2);
                }
                else g.drawHorizontalLine (lineRow (gy), px, right);
            }
        }
    }
    g.setFont (m_style.tickFont);
    for (const auto& t : ticks)
    {
        const float gy  = y (t.value);
        const bool zero = isZero (t);
        g.setColour (zero && m_geo.zeroLabelBright ? m_style.zeroLabel : m_style.tickLabel);
        const int half = (int) (m_geo.yLabelH / 2.0f);
        const int ly   = (m_geo.truncateLabelY ? (int) gy : juce::roundToInt (gy)) - half;
        const int lx   = (int) m_area.getX() + (int) m_geo.yLabelInset;
        g.drawText (t.label, lx, ly, (int) m_geo.marginL - (int) m_geo.yLabelPad,
                    (int) m_geo.yLabelH, juce::Justification::centredRight);
    }
}

void Plot::drawOutline (juce::Graphics& g) const
{
    if (! m_geo.outline || ! m_style.squareEdge) return;
    g.setColour (m_style.wellBorder);
    g.drawRect (m_rect.getX(), m_rect.getY(), m_rect.getWidth(), m_rect.getHeight(), 1.0f);
}

void Plot::drawTitle (juce::Graphics& g, const juce::String& plain, const juce::String& tech) const
{
    drawTitle (g, m_area.withHeight (13.0f), plain, tech);
}

void Plot::drawTitle (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& plain, const juce::String& tech) const
{
    // The plain name first, small caps and bright; the engineering term after it, dimmer.
    juce::GlyphArrangement ga;
    ga.addLineOfText (m_style.titleFont, plain.toUpperCase(), 0.0f, 0.0f);
    const float w = ga.getBoundingBox (0, -1, true).getWidth();
    const float x = r.getX() + 2.0f;
    g.setFont (m_style.titleFont);
    g.setColour (m_style.title);
    g.drawText (plain.toUpperCase(), juce::Rectangle<float> (x, r.getY(), w + 2.0f, r.getHeight()),
                juce::Justification::centredLeft, false);
    if (tech.isNotEmpty())
    {
        g.setFont (m_style.titleTechFont);
        g.setColour (m_style.titleDim);
        g.drawText (tech, juce::Rectangle<float> (x + w + 8.0f, r.getY(), r.getRight() - (x + w + 8.0f), r.getHeight()),
                    juce::Justification::centredLeft, true);
    }
}

namespace
{
constexpr float kLegSwatch = 14.0f, kLegGap = 6.0f, kLegItemGap = 14.0f, kLegPad = 8.0f, kLegRowH = 14.0f;
float legendTextWidth (const juce::Font& f, const juce::String& t)
{
    juce::GlyphArrangement ga;
    ga.addLineOfText (f, t, 0.0f, 0.0f);
    return std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
}
} // namespace

void Plot::drawLegend (juce::Graphics& g, const std::vector<LegendItem>& items) const
{
    drawLegend (g, items, { m_rect.getX(), m_rect.getY() + kLegPad, m_rect.getWidth() - kLegPad, kLegRowH });
}

float Plot::legendWidth (const std::vector<LegendItem>& items) const
{
    float w = 0.0f;
    for (const auto& it : items)
        w += legendTextWidth (m_style.legendFont, it.name) + kLegGap + kLegSwatch + kLegItemGap;
    return items.empty() ? 0.0f : w - kLegItemGap;
}

void Plot::drawLegend (juce::Graphics& g, const std::vector<LegendItem>& items, juce::Rectangle<float> row) const
{
    if (items.empty()) return;
    g.setFont (m_style.legendFont);
    float xr = row.getRight();
    const float yy = row.getCentreY() - kLegRowH / 2.0f;
    for (auto it = items.rbegin(); it != items.rend(); ++it)
    {
        const float tw = legendTextWidth (m_style.legendFont, it->name);
        const float x0 = xr - tw - kLegGap - kLegSwatch;
        g.setColour (it->colour);
        const float my = yy + kLegRowH / 2.0f;
        if (it->dashed) dashedLine (g, { x0, my, x0 + kLegSwatch, my }, refDash (it->dash).d, refDash (it->dash).n, 2.0f);
        else            g.fillRect (x0, my - 1.0f, kLegSwatch, 2.0f);
        g.setColour (m_style.legendText);
        g.drawText (it->name, juce::Rectangle<float> (x0 + kLegSwatch + kLegGap, yy, tw + 1.0f, kLegRowH),
                    juce::Justification::centredLeft, false);
        xr = x0 - kLegItemGap;
    }
}

void Plot::drawFrostedPanel (juce::Graphics& g, juce::Rectangle<float> r) const
{
    g.setColour (m_style.panel);
    g.fillRoundedRectangle (r, m_style.panelRadius);
    g.setColour (m_style.panelBorder);
    g.drawRoundedRectangle (r, m_style.panelRadius, 1.0f);
}

void Plot::drawMark (juce::Graphics& g, double xValue, const juce::String& label) const
{
    const float gx = x (xValue);
    g.setColour (m_style.markLine);
    dashedLine (g, { gx, m_rect.getY(), gx, m_rect.getBottom() }, kRefDash, 2);
    if (label.isNotEmpty())
    {
        g.setFont (m_style.legendFont);
        g.setColour (m_style.markText);
        const bool left = gx > m_rect.getCentreX();   // labels sit on the roomier side
        const auto r = juce::Rectangle<float> (left ? gx - 104.0f : gx + 4.0f, m_rect.getY() + 4.0f, 100.0f, 14.0f);
        g.drawText (label, r, left ? juce::Justification::centredRight : juce::Justification::centredLeft, true);
    }
}

//==============================================================================
void Plot::strokeLine (juce::Graphics& g, const juce::Path& path, juce::Colour c, float width, bool glow) const
{
    if (glow)
    {
        // Soft halo only: a crisp line reads as more precise than a neon one.
        g.setColour (c.withMultipliedAlpha (0.10f));
        g.strokePath (path, juce::PathStrokeType (width + 4.0f));
        g.setColour (c.withMultipliedAlpha (0.95f));
    }
    else
        g.setColour (c);
    g.strokePath (path, juce::PathStrokeType (width));
}

void Plot::fillUnder (juce::Graphics& g, const juce::Path& path, juce::Colour c, float alpha) const
{
    if (path.isEmpty()) return;
    // Each stretch of a broken curve (a low-coherence gap, say) fills down to
    // the floor on its own; the last runs on to the right edge, as 1.x's did.
    std::vector<juce::Path> pieces;
    std::vector<float> startX, endX;
    for (juce::Path::Iterator it (path); it.next();)
    {
        if (it.elementType == juce::Path::Iterator::startNewSubPath)
        {
            pieces.emplace_back();
            pieces.back().startNewSubPath (it.x1, it.y1);
            startX.push_back (it.x1);
            endX.push_back (it.x1);
        }
        else if (it.elementType == juce::Path::Iterator::lineTo && ! pieces.empty())
        {
            pieces.back().lineTo (it.x1, it.y1);
            endX.back() = it.x1;
        }
    }
    const float floorY = m_rect.getBottom();
    g.setColour (c.withMultipliedAlpha (alpha));
    for (size_t i = 0; i < pieces.size(); ++i)
    {
        auto& fill = pieces[i];
        fill.lineTo (i + 1 == pieces.size() ? m_rect.getRight() : endX[i], floorY);
        fill.lineTo (startX[i], floorY);
        fill.closeSubPath();
        g.fillPath (fill);
    }
}

void Plot::strokePre (juce::Graphics& g, const juce::Path& p) const
{
    strokeLine (g, p, m_style.pre.withMultipliedAlpha (m_style.preAlpha), m_style.preStroke, false);
}

void Plot::strokePost (juce::Graphics& g, const juce::Path& p) const
{
    strokeLine (g, p, m_style.post, m_style.postStroke, m_style.glow);
}

void Plot::strokeReference (juce::Graphics& g, const juce::Path& p) const
{
    strokeReference (g, p, m_style.reference);
}

// Each sub-path dashed on its own: createDashedStroke over the whole path
// can join one sub-path's end to the next's start with a solid line, which
// would bridge a curve's break (a bin not trusted, a harmonic not read).
void Plot::strokeReference (juce::Graphics& g, const juce::Path& p, juce::Colour c, int dash) const
{
    const juce::PathStrokeType stroke (m_style.referenceStroke);
    const auto& pat = refDash (dash);
    juce::Path dashed, part;
    auto flush = [&]
    {
        if (part.isEmpty()) return;
        juce::Path d;
        stroke.createDashedStroke (d, part, pat.d, pat.n);
        dashed.addPath (d);
        part.clear();
    };
    for (juce::Path::Iterator it (p); it.next();)
    {
        switch (it.elementType)
        {
            case juce::Path::Iterator::startNewSubPath: flush(); part.startNewSubPath (it.x1, it.y1); break;
            case juce::Path::Iterator::lineTo:          part.lineTo (it.x1, it.y1); break;
            case juce::Path::Iterator::quadraticTo:     part.quadraticTo (it.x1, it.y1, it.x2, it.y2); break;
            case juce::Path::Iterator::cubicTo:         part.cubicTo (it.x1, it.y1, it.x2, it.y2, it.x3, it.y3); break;
            case juce::Path::Iterator::closePath:       part.closeSubPath(); break;
        }
    }
    flush();
    g.setColour (c);
    g.fillPath (dashed);
}

//==============================================================================
void Plot::drawCursorLine (juce::Graphics& g, float cx, const std::vector<CursorDot>& dots) const
{
    {
        // Inside a rounded well, on its last column at the right edge (#133).
        juce::Graphics::ScopedSaveState inWell (g);
        clipToWell (g);
        g.setColour (m_style.cursorLine);
        g.drawVerticalLine (lineCol (cx), m_rect.getY(), m_rect.getBottom());
    }
    // The dots follow the line only where it was moved in off the edge.
    const int col = lineCol (cx);
    drawCursorDots (g, col < juce::roundToInt (cx) ? (float) col : cx, dots);
}

void Plot::drawCursorDots (juce::Graphics& g, float cx, const std::vector<CursorDot>& dots) const
{
    for (const auto& d : dots)
    {
        g.setColour (d.colour);
        g.fillEllipse (cx - 0.5f * kCursorDot, d.y - 0.5f * kCursorDot, kCursorDot, kCursorDot);
    }
}

juce::Rectangle<float> Plot::cursorBoxBounds (float cx, float top, float boxW, int rows, float flipRight, float left)
{
    const float boxH = 8.0f + (float) rows * 13.0f;
    float bx = cx + 10.0f;
    if (bx + boxW > flipRight) bx = cx - 10.0f - boxW;
    // Flipped near the left edge of a narrow plot, it stays inside: over the
    // cursor line rather than cut off by the axis.
    return { juce::jmax (bx, left), top, boxW, boxH };
}

juce::Rectangle<float> Plot::drawCursorBox (juce::Graphics& g, float cx, float top, float boxW,
                                            const juce::StringArray& rows, bool locked, float flipRight) const
{
    const auto b = cursorBoxBounds (cx, top, boxW, rows.size(), flipRight, m_rect.getX());
    g.setColour (m_style.cursorBox);
    g.fillRoundedRectangle (b, 6.0f);
    g.setColour (m_style.cursorBoxBorder);
    g.drawRect (b.getX(), b.getY(), b.getWidth(), b.getHeight(), 1.0f);
    g.setFont (m_style.cursorFont);
    for (int i = 0; i < rows.size(); ++i)
    {
        g.setColour (i == 0 ? m_style.cursorText : m_style.cursorTextDim);
        g.drawText (rows[i], juce::roundToInt (b.getX()) + 6, juce::roundToInt (b.getY()) + 4 + i * 13,
                    (int) b.getWidth() - 10, 12, juce::Justification::centredLeft);
    }
    if (locked)
    {
        g.setColour (m_style.lockDot);
        g.fillEllipse (b.getRight() - 12.0f, b.getY() + 4.0f, 5.0f, 5.0f);
    }
    return b;
}
} // namespace pns::plot
