#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "ViewTheme.h"
#include "Post/PostProcessor.h"
#include "Engines/Null.h"
#include "ViewCommon.h"
#include "Plot.h"
#include "Theme/ScopePlotStyle.h"
#include "PlotZoom.h"
#include "Frame/SoloButton.h"

//==============================================================================
// Null view: what the plugin changed,
// as Post minus delay- and gain-matched Pre. The difference against frequency
// (|H - g|, relative to Pre), the "Nulls to -X dB" headline, and a switch to
// listen to the difference. Drawn from the null engine; kept thin until the S2
// screens are designed.
//
// The null is only shown, and only played, once the editor's LagTracker has
// locked on the plugin's delay: an unlocked tracker and a zero-latency chain
// both read lag 0, and a wrong lag reads as a shallow null.
//==============================================================================
class NullView : public juce::Component,
                 public scope::exporting::Source
{
public:
    explicit NullView (PostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // Frequency, then what the plugin changed (|H - g|, dB re Pre).
    scope::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    ViewTheme::Summary summary() const;
    // Under the headline: why the difference holds most of the song, when it
    // does. Empty for a deep null or while nothing is shown.
    juce::String listenNote() const;

    // From the editor's LagTracker, every tick. Listen can only be pressed
    // once the delay is known, and turns off if it isn't any more, so it
    // never starts playing by itself later.
    void setLagState (bool locked)
    {
        m_lagLocked = locked;
        // Untoggle first: a disabled JUCE button ignores setToggleState.
        if (! locked) m_listenBtn.setToggleState (false, juce::dontSendNotification);
        m_listenBtn.setEnabled (locked);
    }
    // The Solo button's state: the editor gates it on the lag and the tab.
    bool listenRequested() const { return m_listenBtn.getToggleState(); }
    void stopListening()  { m_listenBtn.setToggleState (false, juce::dontSendNotification); }
    std::function<void()> onListenChanged;
    // From the frame, every tick: the difference is heard (amber).
    void setListenHeard (bool heard) { m_listenBtn.setHeard (heard); }
    scope::SoloButton& soloButtonForTest() noexcept { return m_listenBtn; }
    juce::Rectangle<int> noteAreaForTest() const { return noteArea(); }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp   (const juce::MouseEvent&) override;
    void mouseWheelMove   (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    scope::plot::Zoom& zoomForTest() noexcept { return m_zoom; }
    scope::plot::Axis freqAxisForTest() const { return nullPlot().xAxis(); }
    juce::Rectangle<float> plotRectForTest() const { return plotArea(); }

    void setListenForTest (bool on) { m_listenBtn.setToggleState (on, juce::sendNotificationSync); }
    void setResultForTest (const scope::NullEngine::Result& r) { m_res = r; m_lagLocked = true; settleDepth(); }
    void setCursorForTest (int x) { m_cursor.lockAt (x); repaint(); }
    void setPlotStyle (const scope::plot::PlotStyle& s) { m_style = s; repaint(); }

    static constexpr float kTopDb = 10.0f, kBottomDb = -150.0f;

private:
    bool showing() const { return m_lagLocked && m_res.frames > 0 && m_res.signalPresent; }
    juce::Rectangle<float> plotArea() const;
    juce::Rectangle<int>   noteArea() const;   // left of the buttons, on their row
    // The note's case from the reading: the first one shown is read at the
    // edges, later ones held by the hysteresis.
    void settleDepth()
    {
        if (! showing()) { m_depthShown = false; return; }
        m_shownDepth = m_depthShown ? scope::NullEngine::settle (m_shownDepth, m_res.nullDepthDb, m_res.movingLevelDb, m_res.rideFrames)
                                    : scope::NullEngine::depthOf (m_res.nullDepthDb, m_res.movingLevelDb, m_res.rideFrames);
        m_depthShown = true;
    }

    PostProcessor& m_proc;
    scope::NullEngine::Result   m_res;
    scope::NullEngine::Depth    m_shownDepth = scope::NullEngine::Depth::Deep;   // the note's case, settled
    bool                      m_depthShown = false;                         // m_shownDepth is from a reading shown
    bool                      m_lagLocked = false;
    HoverCursor               m_cursor;
    scope::plot::Zoom           m_zoom;
    scope::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes
    scope::plot::Plot nullPlot() const;   // the well on plotArea(), at the zoom's axes
    // paint's stages, and the mapping they share: plotArea(), its well, and
    // whether the zoom's axes map it.
    struct Mapping
    {
        juce::Rectangle<float> plot;
        scope::plot::Plot well;
        bool zoomed;
        float y (float db) const;
        float x (double f) const;
        float inside (float atY, float r) const;
    };
    Mapping mapping() const;
    void drawFrame (juce::Graphics&, const Mapping&) const;
    void drawZoomedGrid (juce::Graphics&, const Mapping&) const;
    void drawFixedGrid (juce::Graphics&, const Mapping&) const;
    void drawEmpty (juce::Graphics&, const Mapping&) const;
    void drawTrace (juce::Graphics&, const Mapping&) const;
    void drawCursor (juce::Graphics&, const Mapping&) const;
    scope::plot::PlotStyle      m_style = scope::theme::plotStyle();

    scope::SoloButton m_listenBtn;   // "Solo difference"
    juce::TextButton m_resetBtn  { "Start over" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NullView)
};
