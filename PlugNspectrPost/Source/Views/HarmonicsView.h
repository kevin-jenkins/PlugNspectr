#pragma once

#include <JuceHeader.h>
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
    void            setResultForTest (const PlugNspectrPostProcessor::HarmResult& r) { m_res = r; markFloor(); }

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
    // "At floor" per band, with hysteresis across readings (thdnAtFloor).
    std::array<bool, pns::analysis::kNumThdnBands> m_atFloor {};
    void markFloor();
    static constexpr int kReadoutW = 176;
    static constexpr int kPanelH   = 278;   // the readout panel: THD, THD+N, harmonics, floor

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    // ── Drawing helpers ───────────────────────────────────────────────────
    void drawSpectrumArea (juce::Graphics&, juce::Rectangle<float> area);
    void drawReadouts     (juce::Graphics&, juce::Rectangle<float> area);

    PlugNspectrPostProcessor& m_proc;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HarmonicsView)
};
