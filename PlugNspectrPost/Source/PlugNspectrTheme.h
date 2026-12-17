/*
  ==============================================================================
    PlugNspectrTheme.h  —  "Ice" design tokens + custom LookAndFeel
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>

namespace PnsTheme
{
    //──────────────────────────────────────────────────────────────────────────
    // Backgrounds
    // Near-black with a cool cast; the graph is the surface, so it is darkest.
    static const juce::Colour kBgDark   {  8,   9,  11  };   // #08090B
    static const juce::Colour kBgPanel  { 14,  16,  20  };   // #0E1014  dock, cards
    static const juce::Colour kBgWidget { 26,  30,  37  };   // #1A1E25  buttons, chips

    //──────────────────────────────────────────────────────────────────────────
    // Borders
    static const juce::Colour kBorderSubtle { 32, 36, 44 };  // #20242C
    static const juce::Colour kBorderActive { 58, 64, 76 };  // #3A404C

    //──────────────────────────────────────────────────────────────────────────
    // Text
    static const juce::Colour kTextPrimary   { 236, 239, 243 };  // cool off-white
    static const juce::Colour kTextSecondary { 138, 145, 156 };  // cool grey, readable
    static const juce::Colour kTextAccent    {  76, 201, 240 };  // ice cyan

    //──────────────────────────────────────────────────────────────────────────
    // Signal colours
    // Pre is the reference, so it recedes (grey); Post is what you are judging,
    // so it is the one saturated colour on screen and doubles as the accent.
    static const juce::Colour kColorPre      { 125, 134, 150 };  // slate grey
    static const juce::Colour kColorPost     {  76, 201, 240 };  // ice cyan
    static const juce::Colour kColorPreAvg   { 170, 178, 192 };  // light slate
    static const juce::Colour kColorPostAvg  { 168, 228, 248 };  // pale ice — Post long-term average
    static const juce::Colour kColorGainRed  { 140, 214, 240 };  // light ice — gain reduction

    // The one warm colour, and only for things you must act on: a test signal
    // replacing your audio, an armed stimulus button, or a result worth fixing
    // (clipping, mono cancellation). Nothing decorative uses it.
    static const juce::Colour kWarn          { 245, 176,  65 };  // amber

    // Per-signal opacity constants
    static constexpr float kColorPreAlpha  = 0.60f;
    static constexpr float kColorPostAlpha = 0.95f;

    //──────────────────────────────────────────────────────────────────────────
    // Harmonics gradient (H2=cyan → H8=pink)
    static const juce::Colour kColorHarmLow  {   0, 255, 255 };  // electric cyan
    static const juce::Colour kColorHarmHigh { 255,   0, 255 };  // electric pink

    //──────────────────────────────────────────────────────────────────────────
    // Accents (derived from post teal for LookAndFeel)
    static const juce::Colour kAccentPrimary   {  76, 201, 240 };  // ice cyan
    static const juce::Colour kAccentSecondary {  52, 150, 184 };  // mid cyan
    static const juce::Colour kAccentDim       {  20,  62,  80 };  // dark cyan
    static const juce::Colour kBtnActiveBg     {  14,  40,  54 };  // very dark cyan

    //──────────────────────────────────────────────────────────────────────────
    // Grid & reference lines
    static const juce::Colour kGridLine  {  24,  28,  34 };   // #181C22 subtle
    static const juce::Colour kGridLabel {  92, 100, 112 };   // #5C6470 readable
    static const juce::Colour kZeroLine  {  44,  50,  60 };   // #2C323C
    static const juce::Colour kClipLine  { 196, 140,  52 };   // dim amber — 0 dBFS, a warning line

    //──────────────────────────────────────────────────────────────────────────
    // Spacing  (px)
    static constexpr int kHeroHeight      = 112;  // question + headline + big number
    static constexpr int kDockHeight      = 74;   // tab dock + tone controls along the bottom
    static constexpr int kPaddingSmall    = 6;
    static constexpr int kPaddingMid      = 12;
    static constexpr int kPaddingLarge    = 20;
    static constexpr int kCornerRadius    = 6;
    static constexpr int kButtonHeight    = 24;

    //──────────────────────────────────────────────────────────────────────────
    // Fonts
    static inline juce::Font fontPrimary()
    {
        return juce::Font (juce::FontOptions().withName (juce::Font::getDefaultSansSerifFontName()).withHeight (13.0f));
    }
    static inline juce::Font fontLabel()
    {
        return juce::Font (juce::FontOptions().withName (juce::Font::getDefaultSansSerifFontName()).withHeight (11.0f));
    }
    static inline juce::Font fontTitle()
    {
        return juce::Font (juce::FontOptions().withName (juce::Font::getDefaultSansSerifFontName()).withHeight (12.0f).withStyle ("Bold"));
    }
    static inline juce::Font fontReadout()
    {
        return juce::Font (juce::FontOptions().withName (juce::Font::getDefaultSansSerifFontName()).withHeight (14.0f));
    }
    static inline juce::Font fontSized (float h, bool bold = false)
    {
        auto o = juce::FontOptions().withName (juce::Font::getDefaultSansSerifFontName()).withHeight (h);
        return juce::Font (bold ? o.withStyle ("Bold") : o);
    }

    //──────────────────────────────────────────────────────────────────────────
    // Frosted panel
    static inline void drawFrostedPanel (juce::Graphics& g, juce::Rectangle<float> bounds)
    {
        g.setColour (kBgPanel.withAlpha (0.86f));
        g.fillRoundedRectangle (bounds, (float) kCornerRadius);
        g.setColour (kBorderSubtle.withAlpha (0.9f));
        g.drawRoundedRectangle (bounds, (float) kCornerRadius, 1.0f);
    }

    //──────────────────────────────────────────────────────────────────────────
    // Plot card — every graph sits on one: a slightly lifted, rounded surface
    // with a hairline edge, so plots read as objects rather than holes.
    static inline void drawPlotCard (juce::Graphics& g, juce::Rectangle<float> r)
    {
        g.setColour (kBgPanel);
        g.fillRoundedRectangle (r, 8.0f);
        g.setColour (kBorderSubtle);
        g.drawRoundedRectangle (r.reduced (0.5f), 8.0f, 1.0f);
    }

    //──────────────────────────────────────────────────────────────────────────
    // Dotted grid lines
    static inline void drawDottedHLine (juce::Graphics& g, float y, float x1, float x2)
    {
        const float dashes[] = { 3.0f, 6.0f };
        juce::Path src;
        src.startNewSubPath (x1, y);
        src.lineTo (x2, y);
        juce::Path dashed;
        juce::PathStrokeType (1.0f).createDashedStroke (dashed, src, dashes, 2);
        g.fillPath (dashed);
    }

    static inline void drawDottedVLine (juce::Graphics& g, float x, float y1, float y2)
    {
        const float dashes[] = { 3.0f, 6.0f };
        juce::Path src;
        src.startNewSubPath (x, y1);
        src.lineTo (x, y2);
        juce::Path dashed;
        juce::PathStrokeType (1.0f).createDashedStroke (dashed, src, dashes, 2);
        g.fillPath (dashed);
    }

    //──────────────────────────────────────────────────────────────────────────
    // Glow fill — draws a filled area under a spectrum curve at given opacity.
    // curvePath: open path from left to right; rightX/bottomY close the shape.
    static inline void drawGlowFill (juce::Graphics& g, const juce::Path& curvePath,
                                     juce::Colour colour, float rightX, float bottomY,
                                     float alpha = 0.15f)
    {
        const float leftX = curvePath.getBounds().getX();
        juce::Path fillPath = curvePath;
        fillPath.lineTo (rightX, bottomY);
        fillPath.lineTo (leftX,  bottomY);
        fillPath.closeSubPath();
        g.setColour (colour.withAlpha (alpha));
        g.fillPath (fillPath);
    }

    //──────────────────────────────────────────────────────────────────────────
    // Glow line — three-pass stroke (wide dim outer → narrow bright core).
    static inline void drawGlowLine (juce::Graphics& g, const juce::Path& path,
                                     juce::Colour colour, float lineThickness = 1.5f)
    {
        // Soft halo only — a crisp line reads as more precise than a neon one.
        g.setColour (colour.withAlpha (0.10f));
        g.strokePath (path, juce::PathStrokeType (lineThickness + 4.0f));
        g.setColour (colour.withAlpha (0.95f));
        g.strokePath (path, juce::PathStrokeType (lineThickness));
    }

    //──────────────────────────────────────────────────────────────────────────
    // Plain-language layer. Every tab answers one question in the banner under
    // the tab bar ("How hard it compresses") and states what it found in a
    // sentence; warn turns the sentence amber for things worth acting on.
    // heroValue is the one number that answers the question ("4.2" dB of cut),
    // drawn large at the top right; empty means nothing to show yet.
    struct Summary
    {
        juce::String text;
        bool         warn = false;
        juce::String heroLabel, heroValue, heroUnit;

        bool operator!= (const Summary& o) const
        {
            return text != o.text || warn != o.warn || heroValue != o.heroValue
                || heroLabel != o.heroLabel || heroUnit != o.heroUnit;
        }
    };

    // Panel title: the plain name first, small caps and bright, the engineering
    // term after it, dimmer — "OUTPUT vs INPUT LEVEL  transfer curve, dB".
    // Left-aligned in r, like a label on the card it sits above.
    static inline void drawPanelTitle (juce::Graphics& g, juce::Rectangle<float> r,
                                       const juce::String& plain, const juce::String& tech)
    {
        const auto fPlain = juce::Font (juce::FontOptions().withName (juce::Font::getDefaultSansSerifFontName())
                                                           .withHeight (10.5f).withStyle ("Bold"));
        const auto fTech  = fontLabel();
        juce::GlyphArrangement ga;
        ga.addLineOfText (fPlain, plain.toUpperCase(), 0.0f, 0.0f);
        const float wPlain = ga.getBoundingBox (0, -1, true).getWidth();
        const float x = r.getX() + 2.0f;
        g.setFont (fPlain);
        g.setColour (kTextSecondary.brighter (0.25f));
        g.drawText (plain.toUpperCase(), juce::Rectangle<float> (x, r.getY(), wPlain + 2.0f, r.getHeight()),
                    juce::Justification::centredLeft, false);
        if (tech.isNotEmpty())
        {
            g.setFont (fTech);
            g.setColour (kGridLabel);
            g.drawText (tech, juce::Rectangle<float> (x + wPlain + 8.0f, r.getY(),
                                                      r.getRight() - (x + wPlain + 8.0f), r.getHeight()),
                        juce::Justification::centredLeft, true);
        }
    }

    static inline juce::String fmtHz (double f)
    {
        // (String (x, 0) means "full precision" in JUCE, so round explicitly.)
        if (f >= 10000.0) return juce::String (juce::roundToInt (f / 1000.0)) + " kHz";
        return f >= 1000.0 ? juce::String (f / 1000.0, 1) + " kHz"
                           : juce::String (juce::roundToInt (f)) + " Hz";
    }
    static inline juce::String fmtDb (float v, int dec = 1)    // signed: "+2.3 dB" / "-1.0 dB"
    {
        return (v >= 0.0f ? "+" : "") + juce::String (v, dec) + " dB";
    }
    static inline juce::String fmtPct (float v)
    {
        return juce::String (v, v < 0.1f ? 3 : (v < 1.0f ? 2 : 1)) + "%";
    }

}  // namespace PnsTheme

