#pragma once

#include <JuceHeader.h>
#include <optional>
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "ViewOptions.h"

//==============================================================================
// Harmonics view — THD analysis using an internal test tone, on the processor's
// measurement-grade Harmonics FFT (coherent averaging, 7-term Blackman-Harris).
//==============================================================================
class HarmonicsView : public juce::Component
{
public:
    explicit HarmonicsView (PlugNspectrPostProcessor& p);

    void paint   (juce::Graphics& g) override;
    void resized ()                   override;
    void update  ();
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner

    // Called by the editor when the user changes the dock's tone controls
    void setToneFreq   (double freq);
    void setToneActive (bool active);

    // Test seams.
    juce::ComboBox& thdnBandBoxForTest()  { return m_bandBox; }
    struct ThdnLabel { juce::String pre, post, mark; };   // what the THD+N rows draw
    ThdnLabel       thdnLabel() const;
    void            setResultForTest (const PlugNspectrPostProcessor::HarmResult& r) { m_res = r; }

    static constexpr int kReadoutW = 176;   // the readout column, right of the spectrum
    static constexpr int kPanelH   = 278;   // its panel: THD, THD+N, harmonics, floor
    static constexpr int kBandBoxGap = 6, kBandBoxH = 20;   // the band box, under the panel
    // A readout row: its label, then (THD+N's Post row) the "at floor" mark,
    // then the value, right-aligned from where the mark ends.
    static constexpr int kLabelW = 30, kValueX = 28, kMarkX = 30, kMarkW = 50;
    static constexpr int kMarkedValueX = kMarkX + kMarkW;

private:
    // ── Test-tone state (set by the editor's dock) ─────────────────────────────
    bool   m_toneActive     = false;
    bool   m_harmonicsPaused = false;   // true after tone deactivated — freezes last frame
    double m_toneFreq       = 1000.0;

    // ── Harmonic analysis ─────────────────────────────────────────────────
    static constexpr int kNumH = pns::analysis::Harmonics::kNum;   // H1 .. H8
    static constexpr float kMinDb = -200.0f, kMaxDb = 0.0f;       // graph range, dBFS

    PlugNspectrPostProcessor::HarmResult m_res;   // latest averaged measurement
    uint32_t m_lastGen = 0xffffffffu;             // processor generation it came from
    uint32_t m_lastThdnGen = 0xffffffffu;         // ...and THD+N's

    float thdPre()  const { return (float) m_res.pre.thdPct;  }
    float thdPost() const { return (float) m_res.post.thdPct; }

    // Hover state for harmonic dot tooltips
    int m_hoveredHarmonic = -1;   // 0-based index into H2-H8 (stored as H index 1-7)

    // THD+N band (backlog #64), under the readouts.
    juce::ComboBox m_bandBox;
    int  shownBand() const { return juce::jmax (0, m_bandBox.getSelectedId() - 1); }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    // ── Drawing helpers ───────────────────────────────────────────────────
    void drawSpectrumArea (juce::Graphics&, juce::Rectangle<float> area);
    // The spectrum plot: margins round it, and its frame and axes.
    static constexpr float kSpecML = 52.0f, kSpecMR = 8.0f, kSpecMT = 28.0f, kSpecMB = 22.0f;
    struct SpecPlot
    {
        double sr = 0.0;
        float  px = 0, py = 0, pw = 0, ph = 0;
        float  fund = 0, xMin = 0, xMax = 0, logMin = 0, logMax = 0;
        float  x (float hz) const;   // log frequency
        float  y (float db) const;   // dBFS, kMinDb..kMaxDb
    };
    std::optional<SpecPlot> specPlot (juce::Rectangle<float> area) const;
    void       drawSpectrumGrid (juce::Graphics&, const SpecPlot&, float areaX) const;
    juce::Path spectrumPath     (const SpecPlot&, const std::vector<float>& spec) const;
    void       drawSpectra      (juce::Graphics&, const SpecPlot&) const;
    void       drawHarmonicDots (juce::Graphics&, const SpecPlot&);
    void       drawHarmonicTip  (juce::Graphics&, const SpecPlot&) const;
    void drawReadouts     (juce::Graphics&, juce::Rectangle<float> area);
    // The readout sections, top to bottom; each takes the row it starts on
    // and returns the next.
    struct Column { int lx, rx; };
    int  drawThdRows      (juce::Graphics&, Column, int y) const;
    int  drawThdnRows     (juce::Graphics&, Column, int y) const;
    int  drawHarmonicRows (juce::Graphics&, Column, int y) const;
    void drawFloorRow     (juce::Graphics&, Column, int y) const;
    static int  drawDivider    (juce::Graphics&, Column, int y);
    static int  drawPairRow    (juce::Graphics&, Column, int y, const juce::String& label,
                                const juce::String& pre, const juce::String& post);

    PlugNspectrPostProcessor& m_proc;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HarmonicsView)
};
