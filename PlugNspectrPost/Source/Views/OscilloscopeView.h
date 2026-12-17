#pragma once

#include <JuceHeader.h>
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "ViewCommon.h"
#include "Plot.h"

#include <vector>

//==============================================================================
// Waveform view (kevin-jenkins/biltroy-bench-backlog#103): the loudest moment
// of the last 2 seconds, going in and coming out, with the output's peak
// marked. The toolbar sets the window's length and whether Post is drawn
// level-matched to Pre, and Freeze holds the picture.
//==============================================================================
class OscilloscopeView : public juce::Component
{
public:
    explicit OscilloscopeView (PlugNspectrPostProcessor& p);
    void paint   (juce::Graphics& g) override;
    void resized ()                   override;
    void update  ();
    void setPlotStyle (const pns::plot::PlotStyle& s) { m_style = s; repaint(); }

    // Saved: the window's length and the level matching. Freeze is not: a
    // reopened project has nothing held to show.
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);

    // Post-vs-Pre latency (measured by the LagTracker): Pre is read this many
    // samples earlier so both traces show the same moment of audio.
    void setLagSamples (int lag) { m_lag = juce::jlimit (0, kMaxLag, lag); }
    void consumeCapture (const CaptureChunk& cap);   // every tick; update() may run less often
    void setToneActive (bool on) { m_toneOn = on; }   // steers the headline's advice
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner

    // The window's lengths, shortest first, and the one a new window opens on.
    static constexpr int    kNumWindows = 3;
    static constexpr int    kWindowsMs[kNumWindows] { 5, 20, 100 };
    static constexpr int    kDefaultWindow = 1;
    static constexpr double kLookBackSeconds = 2.0;   // the loudest moment is looked for this far back
    static constexpr double kRefreshMs = 250.0;       // how often a new snapshot may replace the picture

    // The toolbar, as the TEST tabs' row (TransferView's sizes).
    static constexpr int   kControlH = 32, kSegmentH = 28;
    static constexpr float kRowTop = 4.0f, kRowGap = 8.0f;
    static constexpr int   kRowH = kControlH, kButtonW = 78, kGroupGap = 10;

    int  windowMs() const noexcept      { return kWindowsMs[m_window]; }
    bool matchesLevels() const noexcept { return m_matchLevels; }
    bool isFrozen() const noexcept      { return m_frozen; }
    bool hasSnapshot() const noexcept   { return m_hasDisplay; }

    // Test seams
    juce::TextButton& windowButtonForTest (int i) { return m_windowBtn[(size_t) i]; }
    juce::TextButton& levelButtonForTest (int i)  { return m_levelBtn[(size_t) i]; }
    juce::TextButton& freezeButtonForTest()       { return m_freezeBtn; }
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    // A snapshot without audio: the window's length of samples, Pre then Post.
    void setSnapshotForTest (const std::vector<float>& pre, const std::vector<float>& post);
    // The y of an amplitude in the plot as drawn now (its range and Post's gain).
    float yForTest (float amplitude) const { return plot().y (amplitude); }
    float postGainForTest() const { return postGain(); }
    // The snapshot on show: Pre's or Post's samples, the window's length.
    std::vector<float> shownForTest (bool post) const
    {
        const auto& b = post ? m_displayPost : m_displayPre;
        return { b.begin(), b.begin() + (m_hasDisplay ? m_displayCount : 0) };
    }
    juce::Rectangle<float> plotAreaForTest() const { return plot().area(); }

private:
    // Room for the look-back plus the longest window plus the LagTracker's
    // 250 ms of latency, at up to 192 kHz.
    static constexpr int kMaxCapture = 20000;                  // 100 ms at 192 kHz
    static constexpr int kMaxLag     = 48000;                  // 250 ms at 192 kHz
    static constexpr int kRingLen    = 384000 + kMaxCapture + kMaxLag + 1024;

    std::vector<float> m_ringPre, m_ringPost;
    int      m_ringWrite  = 0;
    int      m_ringAvail  = 0;
    uint64_t m_totalWritten = 0;

    // Display buffer: written by update(), read by paint().
    std::vector<float> m_displayPre, m_displayPost;
    int  m_displayCount = 0;
    bool m_hasDisplay   = false;

    int    m_window = kDefaultWindow;
    bool   m_frozen = false;
    double m_lastCaptureMs = 0.0;
    int    m_lag = 0;
    bool   m_toneOn = false;

    // Level matching: Post is drawn scaled to Pre's loudness so only the shape
    // difference is left to see. Off shows the real levels.
    bool m_matchLevels = true;

    // Shape of the current snapshot, behind the headline's verdict (PnsAnalysis.h).
    pns::analysis::Shape m_shapePre, m_shapePost;

    std::array<juce::TextButton, kNumWindows> m_windowBtn;
    std::array<juce::TextButton, 2>           m_levelBtn;   // Level-matched, As played
    juce::TextButton                          m_freezeBtn { "Freeze" };

    void selectWindow (int i);
    void setMatchLevels (bool on);
    void setFrozen (bool on);
    void syncButtons();
    void takeSnapshot (uint64_t peakAt, int count);

    float ringGet (const std::vector<float>& buf, uint64_t idx) const;
    float postGain() const;      // Post's display gain: matched to Pre's RMS, or 1
    float shownRange() const;    // the vertical range: 1, 0.5, 0.25 or 0.125
    juce::Rectangle<float> titleRow() const;
    pns::plot::Plot plot() const;

    PlugNspectrPostProcessor& m_proc;
    pns::plot::PlotStyle      m_style = pns::plot::PlotStyle::classic();
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (OscilloscopeView)
};
