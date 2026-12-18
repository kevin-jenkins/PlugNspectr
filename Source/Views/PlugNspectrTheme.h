/*
  ==============================================================================
    PlugNspectrTheme.h  —  "Ice" design tokens + custom LookAndFeel
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <cmath>

namespace PnsTheme
{
    //──────────────────────────────────────────────────────────────────────────
    // Backgrounds
    // Near-black with a cool cast; the graph is the surface, so it is darkest.
    static const juce::Colour kBgDark   {  8,   9,  11  };   // #08090B
    static const juce::Colour kBgPanel  { 14,  16,  20  };   // #0E1014  dock, cards

    //──────────────────────────────────────────────────────────────────────────
    // Borders
    static const juce::Colour kBorderSubtle { 32, 36, 44 };  // #20242C
    static const juce::Colour kBorderActive { 58, 64, 76 };  // #3A404C

    //──────────────────────────────────────────────────────────────────────────
    // Text
    static const juce::Colour kTextPrimary   { 236, 239, 243 };  // cool off-white
    static const juce::Colour kTextSecondary { 138, 145, 156 };  // cool grey, readable

    //──────────────────────────────────────────────────────────────────────────
    // Signal colours
    // Pre is the reference, so it recedes (grey); Post is what you are judging,
    // so it is the one saturated colour on screen and doubles as the accent.
    static const juce::Colour kColorPre      { 125, 134, 150 };  // slate grey
    static const juce::Colour kColorPost     {  76, 201, 240 };  // ice cyan
    static const juce::Colour kColorPreAvg   { 170, 178, 192 };  // light slate
    static const juce::Colour kColorGainRed  { 140, 214, 240 };  // light ice — gain reduction

    // The one warm colour, and only for things you must act on: a test signal
    // replacing your audio, an armed stimulus button, or a result worth fixing
    // (clipping, mono cancellation). Nothing decorative uses it.
    static const juce::Colour kWarn          { 245, 176,  65 };  // amber

    //──────────────────────────────────────────────────────────────────────────
    // Harmonics gradient (H2=cyan → H8=pink)
    static const juce::Colour kColorHarmLow  {   0, 255, 255 };  // electric cyan
    static const juce::Colour kColorHarmHigh { 255,   0, 255 };  // electric pink

    //──────────────────────────────────────────────────────────────────────────
    // Accents (derived from post teal for LookAndFeel)
    static const juce::Colour kAccentPrimary   {  76, 201, 240 };  // ice cyan

    //──────────────────────────────────────────────────────────────────────────
    // Grid & reference lines
    static const juce::Colour kGridLine  {  24,  28,  34 };   // #181C22 subtle
    static const juce::Colour kGridLabel {  92, 100, 112 };   // #5C6470 readable
    static const juce::Colour kZeroLine  {  44,  50,  60 };   // #2C323C
    static const juce::Colour kClipLine  { 196, 140,  52 };   // dim amber — 0 dBFS, a warning line

    //──────────────────────────────────────────────────────────────────────────
    // Spacing  (px)
    static constexpr int kPaddingSmall    = 6;
    static constexpr int kPaddingMid      = 12;
    static constexpr int kCornerRadius    = 6;
    static constexpr int kButtonHeight    = 24;

    //──────────────────────────────────────────────────────────────────────────
    // Fonts
    static inline juce::Font fontLabel()
    {
        return juce::Font (juce::FontOptions().withName (juce::Font::getDefaultSansSerifFontName()).withHeight (11.0f));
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

    static inline juce::String fmtHz (double f)
    {
        // (String (x, 0) means "full precision" in JUCE, so round explicitly.)
        if (f >= 10000.0) return juce::String (juce::roundToInt (f / 1000.0)) + " kHz";
        return f >= 1000.0 ? juce::String (f / 1000.0, 1) + " kHz"
                           : juce::String (juce::roundToInt (f)) + " Hz";
    }
    // A cursor's frequency: kHz to two places; below 1 kHz, whole Hz cut down.
    static inline juce::String fmtHzCursor (double f)
    {
        return f >= 1000.0 ? juce::String (f / 1000.0, 2) + " kHz" : juce::String ((int) f) + " Hz";
    }
    static inline juce::String fmtSigned (float v, int dec = 1)   // "+2.3" / "-1.0"; zero reads "+0.0"
    {
        return (v >= 0.0f ? "+" : "") + juce::String (v, dec);
    }
    static inline juce::String fmtDb (float v, int dec = 1)    // signed: "+2.3 dB" / "-1.0 dB"
    {
        return fmtSigned (v, dec) + " dB";
    }
    static inline juce::String fmtPct (float v)
    {
        return juce::String (v, v < 0.1f ? 3 : (v < 1.0f ? 2 : 1)) + "%";
    }

    //──────────────────────────────────────────────────────────────────────────
    // A line of text's width in f, as drawn: exact, and rounded up to whole
    // pixels for laying out boxes around it.
    static inline float textWidthExact (const juce::Font& f, const juce::String& t)
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (f, t, 0.0f, 0.0f);
        return ga.getBoundingBox (0, -1, true).getWidth();
    }
    static inline float textWidth (const juce::Font& f, const juce::String& t)
    {
        return std::ceil (textWidthExact (f, t));
    }

}  // namespace PnsTheme

