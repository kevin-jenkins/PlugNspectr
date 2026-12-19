#pragma once

#include <JuceHeader.h>
#include "ViewTheme.h"

#include <cmath>

//==============================================================================
// One drain of the processor's capture ring, taken by the editor once per UI
// tick and handed to every reader of raw audio (LagTracker, Dynamics,
// Waveform, Stereo) instead of each draining the ring itself.
struct CaptureChunk
{
    juce::AudioBuffer<float> pre, post;   // kCaptureChannels x n
    int      n       = 0;                 // samples in pre / post
    uint64_t elapsed = 0;                 // audio since the last drain: n plus any lost to a stall
    uint64_t endPos  = 0;                 // the ring position just past the last sample
};

//==============================================================================
// A label written "first|second": a title's plain name and its technical
// term, or a readout row's name and value. Without a bar, all of it is first.
struct BarSplit { juce::String first, second; };
inline BarSplit splitAtBar (const juce::String& s)
{
    return { s.upToFirstOccurrenceOf ("|", false, false), s.fromFirstOccurrenceOf ("|", false, false) };
}

//==============================================================================
// A view whose Measure plays its own test signal (EQ curve, Compression,
// Attack/Rel, Distortion): Scope's dock starts and stops it through this.
struct MeasureControl
{
    virtual ~MeasureControl() = default;
    virtual bool isMeasureActive() const = 0;
    virtual void setMeasure (bool on) = 0;
};

//==============================================================================
// The control row across a view's top (its title, buttons and legend) and
// the sizes of the controls in it: one geometry for every view. Tests hold
// the control sizes to the theme's.
struct TitleRow
{
    static constexpr float kTop = 4.0f, kGap = 8.0f, kInset = 8.0f;   // kGap: below it, to what follows
    static constexpr int   kHeight = 32, kSegmentH = 28;
    static constexpr float kContentTop = kTop + (float) kHeight + kGap;   // where what's below it starts

    static juce::Rectangle<float> in (juce::Rectangle<int> bounds)
    {
        return bounds.toFloat().reduced (kInset, 0.0f).withTrimmedTop (kTop).withHeight ((float) kHeight);
    }
    // The view's area under the row, inset as the row is.
    static juce::Rectangle<float> below (juce::Rectangle<int> bounds)
    {
        auto area = bounds.toFloat().reduced (kInset, 0.0f);
        area.removeFromTop (kContentTop);
        return area;
    }
};

//==============================================================================
// The hover cursor of the measurement views: it follows the mouse over the
// view's plot, a click there locks or unlocks it, and leaving the view hides
// it unless locked. Each call returns true if the view should repaint.
struct HoverCursor
{
    float x      = -1.0f;   // hairline x in view coords (-1 = hidden)
    bool  locked = false;

    bool move (juce::Point<float> p, bool inPlot)
    {
        if (locked) return false;
        x = inPlot ? p.x : -1.0f;
        return true;
    }
    bool exit()
    {
        if (locked) return false;
        x = -1.0f;
        return true;
    }
    bool down (juce::Point<float> p, bool inPlot)
    {
        m_pending = inPlot;
        if (! inPlot) return false;
        m_before = { x, locked };
        x = p.x;
        locked = ! locked;
        return true;
    }
    // The press turned into a zoom drag, or was the first of a double-click:
    // it wasn't a click, so the lock goes back to what it was. Only
    // the last press, and only if it took.
    void cancelDown()
    {
        if (! std::exchange (m_pending, false)) return;
        x = m_before.first; locked = m_before.second;
    }
    void lockAt (int px) { x = (float) px; locked = true; }

    std::pair<float, bool> m_before { -1.0f, false };   // x and locked before the last down()
    bool m_pending = false;                              // that down() took, and isn't undone
};

//==============================================================================
// The banner's figure for a THD (Distortion, Harmonics): in % while that
// reads, in dB below the tone once it would round to 0.000 %, and no deeper
// than -180 dB (a bit-exact path reads 0).
struct HeroThd { juce::String value, unit; };
inline HeroThd heroThd (float pct)
{
    if (pct >= 0.0005f) return { ViewTheme::fmtPct (pct).dropLastCharacters (1), "%" };
    const int db = juce::roundToInt (20.0f * std::log10 (juce::jmax (pct, 1.0e-13f) / 100.0f));
    return { db < -180 ? juce::String ("<-180") : juce::String (db), "dB" };
}
