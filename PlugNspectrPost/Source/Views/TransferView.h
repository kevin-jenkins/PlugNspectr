#pragma once

#include <JuceHeader.h>
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "../PnsTransferFit.h"
#include "ViewOptions.h"
#include "ViewCommon.h"
#include "../PnsState.h"
#include "Plot.h"

//==============================================================================
// Transfer view — measured dynamics transfer curve (output level vs input level)
//
// Two layouts over the same curves. 1.x's: one square plot, -60..0 dB, the
// curve over every window. Scope's (kevin-jenkins/biltroy-bench-backlog#108):
// level in vs out beside the gain change, over the range the ramp plays, with
// the way up and the way down in two colours and the threshold marked.
//==============================================================================
class TransferView : public juce::Component
{
public:
    explicit TransferView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    void resized ()                   override;
    void update  ();
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner

    bool isMeasureActive() const { return m_measureActive; }
    std::function<void()> onMeasureChanged;
    void freezeForTest();
    // Saved state: the ramp settings and the frozen reference, if any.
    bool hasFrozen() const { return m_hasFrozen; }
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);
    void setCursorForTest (int x) { m_cursor.lockAt (x); }
    void setMeasureForTest (bool on) { if (on == m_measureActive) return;
                                       m_measureBtn.setToggleState (on, juce::dontSendNotification);
                                       m_measureBtn.onClick(); }
    bool disarm() { if (! m_measureActive) return false;
                    m_measureActive = false;
                    m_measureBtn.setToggleState (false, juce::dontSendNotification);
                    repaint(); return true; }

    // The plot's look (1.x's by default; Scope passes the Biltroy theme's).
    void setPlotStyle (const pns::plot::PlotStyle& s) { m_style = s; repaint(); }
    // Scope's layout: two plots side by side over the ramp's range.
    void setScopeLayout (bool on) { m_scope = on; repaint(); }
    bool isScopeLayout() const noexcept { return m_scope; }

    // The ramp Pre plays (#69): a tone from startDb up to endDb (peak dBFS)
    // over `seconds`, then back to the start, at once or ramping down as long
    // when `back`. Kept to what Pre plays: -100..0 dBFS at least 1 dB apart,
    // 100 Hz..10 kHz, 1..60 s. New settings go to Pre through onRampChanged.
    struct Ramp
    {
        double startDb = -60.0, endDb = 0.0, toneHz = 1000.0, seconds = 6.0;
        bool   back = false;
        bool operator== (const Ramp& o) const
        { return startDb == o.startDb && endDb == o.endDb && toneHz == o.toneHz && seconds == o.seconds && back == o.back; }
        bool operator!= (const Ramp& o) const { return ! (*this == o); }
    };
    static constexpr double kRampMinDb = -100.0, kRampMaxDb = 0.0, kRampMinSpanDb = 1.0;
    static constexpr double kRampMinHz = 100.0, kRampMaxHz = 10000.0;
    static constexpr double kRampMinSeconds = 1.0, kRampMaxSeconds = 60.0;
    static Ramp sanitize (Ramp r);
    const Ramp& ramp() const noexcept { return m_ramp; }
    void setRamp (const Ramp& r);
    std::function<void()> onRampChanged;

    // Test seams: the curves as if measured, and where the plots are.
    void setTransferForTest (const PlugNspectrPostProcessor::TransferResult& t) { m_tr = t; repaint(); }
    pns::TransferFit fitForTest() const { return fit(); }
    juce::Rectangle<float> levelPlotRectForTest() const;
    juce::Rectangle<float> gainPlotRectForTest() const;
    juce::Range<float> inputRangeForTest() const { const auto r = inRange(); return { r.lo, r.hi }; }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    using Engine = pns::TransferEngine;
    static constexpr int   kBins = Engine::kBins;
    static constexpr float kLoDb = -60.0f, kHiDb = 0.0f;   // 1.x's plot
    void doFreeze();
    pns::TransferFit fit() const { return pns::fitTransfer (m_tr, m_ramp.startDb, m_ramp.endDb); }
    bool cursorInPlot (juce::Point<float>) const;

    pns::plot::Plot classicPlot() const;
    void paintClassic (juce::Graphics&);

    // Scope's two plots and what they show.
    struct Range { float lo, hi; };
    Range inRange() const;                  // the ramp's range, out to whole grid steps
    Range gainRange() const;                // the gain change's, from what is measured
    pns::plot::Plot levelPlot() const;
    pns::plot::Plot gainPlot() const;
    void paintScope (juce::Graphics&);

    pns::plot::PlotStyle m_style = pns::plot::PlotStyle::classic();
    bool                 m_scope = false;
    HoverCursor m_cursor;

    PlugNspectrPostProcessor& m_proc;
    PlugNspectrPostProcessor::TransferResult m_tr;
    Ramp m_ramp;

    bool m_hasFrozen = false;
    std::array<float, kBins> m_frozenOut {};   // every window's curve, -100..0 dB
    std::array<bool,  kBins> m_frozenValid {};

    juce::TextButton m_measureBtn { "Measure" };
    juce::TextButton m_freezeBtn  { "Freeze"  };
    bool m_measureActive = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransferView)
};
