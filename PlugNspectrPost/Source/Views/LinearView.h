#pragma once

#include <JuceHeader.h>
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "ViewOptions.h"
#include "ViewCommon.h"

//==============================================================================
// Linear view — transfer-function magnitude / phase / group-delay measurement
//==============================================================================
class LinearView : public juce::Component
{
public:
    explicit LinearView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    void resized ()                   override;
    void update  ();
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner

    bool isMeasureActive() const { return m_measureActive; }
    std::function<void()> onMeasureChanged;   // editor wires this to writeCmdBlock()

    // One curve (the header's analysis channel), or two from one stereo
    // measurement: L and R, or Mid and Side (see StereoMeasResult).
    enum Curves { CurvesOne = 0, CurvesLR = 1, CurvesMS = 2 };
    int  curvesMode() const { return m_curves; }
    void setCurvesForTest (int c) { selectCurves (c); }

    // Snapshot the current curves as a dimmed reference overlay (A/B compare).
    void freezeForTest();
    void setMeasureForTest (bool on) { m_measureActive = on;
                                       m_measureBtn.setToggleState (on, juce::dontSendNotification); }
    bool disarm() { if (! m_measureActive) return false;
                    m_measureActive = false;
                    m_measureBtn.setToggleState (false, juce::dontSendNotification);
                    repaint(); return true; }
    void setCursorForTest (int x) { m_cursor.lockAt (x); }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    static constexpr int kBins = PlugNspectrPostProcessor::kMeasBins;
    // Frames before a curve with no trusted bins is reported as unmeasurable.
    static constexpr int kSettleFrames = 16;
    static constexpr const char* kMonoBusText =
        "Two curves need stereo: Pre or Post is on a mono track, so there is no L/R pair to measure. Use stereo tracks, or the One curve mode.";
    HoverCursor m_cursor;

    // One measured curve with what the panels draw from it.
    struct Curve
    {
        std::array<float, kBins> magDb {}, phaseDeg {}, groupMs {}, coh {};
        std::array<float, kBins> frozenMag {}, frozenPhase {}, frozenGroup {};
    };
    enum Quantity { QMag, QPhase, QGroup };

    void drawPanel (juce::Graphics& g, juce::Rectangle<float> r, const char* title,
                    Quantity q, float vMin, float vMax) const;
    float freqToX (double f, juce::Rectangle<float> r) const;
    void doFreeze();
    void selectCurves (int c);
    // Phase de-rotated by the bulk delay, and group delay from it.
    void derivePhase (Curve& c, const std::array<float, kBins>& phaseRad, int latency,
                      float& gdLo, float& gdHi) const;
    juce::String curveName (int i) const;   // "L" / "R" / "Mid" / "Side" ("" for one curve)
    static juce::Colour curveColour (int i);

    PlugNspectrPostProcessor& m_proc;

    PlugNspectrPostProcessor::MeasResult       m_meas;     // one-curve mode
    PlugNspectrPostProcessor::StereoMeasResult m_stMeas;   // two-curve mode
    int    m_frames = 0;                       // frames behind what is shown
    double m_sampleRate = 0.0;
    Curve  m_curve[2];                         // [1] used in two-curve mode only
    int    m_curves = CurvesOne;
    float  m_xtalkDb[2] { -120.0f, -120.0f };  // median crosstalk, input 0→1 and 1→0
    float m_gdLo = -2.0f, m_gdHi = 10.0f;     // auto-scaled group-delay range
    int   m_latSamples = 0;                    // measured bulk latency (samples)
    float m_latMs      = 0.0f;                  // …in ms (compensated out of phase)

    // Frozen reference (A/B compare), per curve (in Curve)
    bool m_hasFrozen = false;

    juce::TextButton m_measureBtn { "Measure" };
    juce::TextButton m_freezeBtn  { "Freeze"  };
    juce::TextButton m_curveBtn[3] { juce::TextButton { "One" }, juce::TextButton { "L / R" },
                                     juce::TextButton { "M / S" } };
    bool m_measureActive = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LinearView)
};
