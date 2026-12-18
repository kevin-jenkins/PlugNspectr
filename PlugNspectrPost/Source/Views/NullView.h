#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsNull.h"
#include "ViewCommon.h"
#include "Plot.h"
#include "../../../BiltroyScope/Source/Theme/ScopePlotStyle.h"
#include "PlotZoom.h"
#include "../../../BiltroyScope/Source/Frame/SoloButton.h"

//==============================================================================
// Null view (kevin-jenkins/biltroy-bench-backlog#53): what the plugin changed,
// as Post minus delay- and gain-matched Pre. The difference against frequency
// (|H - g|, relative to Pre), the "Nulls to -X dB" headline, and a switch to
// listen to the difference. Drawn from the #51 engine; kept thin until the S2
// screens are designed.
//
// The null is only shown, and only played, once the editor's LagTracker has
// locked on the plugin's delay: an unlocked tracker and a zero-latency chain
// both read lag 0, and a wrong lag reads as a shallow null.
//==============================================================================
class NullView : public juce::Component,
                 public pns::exporting::Source
{
public:
    explicit NullView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // #58: Frequency, then what the plugin changed (|H - g|, dB re Pre).
    pns::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    PnsTheme::Summary summary() const;
    // Under the headline: why the difference holds most of the song, when it
    // does (#165). Empty for a deep null or while nothing is shown.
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
    // From the frame, every tick: the difference is heard (amber), #166.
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
    pns::plot::Zoom& zoomForTest() noexcept { return m_zoom; }
    pns::plot::Axis freqAxisForTest() const { return nullPlot().xAxis(); }
    juce::Rectangle<float> plotRectForTest() const { return plotArea(); }

    void setListenForTest (bool on) { m_listenBtn.setToggleState (on, juce::sendNotificationSync); }
    void setResultForTest (const pns::NullEngine::Result& r) { m_res = r; m_lagLocked = true; settleDepth(); }
    void setCursorForTest (int x) { m_cursor.lockAt (x); repaint(); }
    void setPlotStyle (const pns::plot::PlotStyle& s) { m_style = s; repaint(); }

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
        m_shownDepth = m_depthShown ? pns::NullEngine::settle (m_shownDepth, m_res.nullDepthDb, m_res.movingLevelDb, m_res.rideFrames)
                                    : pns::NullEngine::depthOf (m_res.nullDepthDb, m_res.movingLevelDb, m_res.rideFrames);
        m_depthShown = true;
    }

    PlugNspectrPostProcessor& m_proc;
    pns::NullEngine::Result   m_res;
    pns::NullEngine::Depth    m_shownDepth = pns::NullEngine::Depth::Deep;   // the note's case, settled (#165)
    bool                      m_depthShown = false;                         // m_shownDepth is from a reading shown
    bool                      m_lagLocked = false;
    HoverCursor               m_cursor;
    pns::plot::Zoom           m_zoom;   // #57
    pns::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes
    pns::plot::Plot nullPlot() const;   // the well on plotArea(), at the zoom's axes
    pns::plot::PlotStyle      m_style = scope::theme::plotStyle();

    scope::SoloButton m_listenBtn;   // "Solo difference" (#166)
    juce::TextButton m_resetBtn  { "Start over" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NullView)
};
