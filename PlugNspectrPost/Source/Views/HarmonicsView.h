#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include <array>
#include "../PlugNspectrTheme.h"
#include "../PluginProcessor.h"
#include "../PnsAnalysis.h"
#include "../PnsAliasScan.h"
#include "ViewOptions.h"
#include "Plot.h"
#include "PlotZoom.h"
#include "ReferenceSlots.h"
#include "../../../BiltroyScope/Source/Theme/ScopePlotStyle.h"
#include "ToneShapeSegments.h"

//==============================================================================
// Harmonics view: what a pure test tone comes out with, on the processor's
// measurement-grade Harmonics FFT (coherent averaging, 7-term Blackman-
// Harris). One bar per harmonic in dB below the tone, the tone alone beside
// what came through the plugin, on the shared plot component in the style it
// is given (backlog #106); the readouts at its right; the THD+N band as a
// segmented control above it. The view draws and forwards input only.
//==============================================================================
class HarmonicsView : public juce::Component,
                      public pns::exporting::Source
{
public:
    explicit HarmonicsView (PlugNspectrPostProcessor& p);

    void paint   (juce::Graphics& g) override;
    // #58: Harmonic number, its frequency, then each curve's level below the tone.
    pns::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    PnsTheme::Summary summary() const;   // one-line plain-language verdict for the banner
    void setPlotStyle (const pns::plot::PlotStyle& s);

    // Called by the editor when the user changes the dock's tone controls
    void setToneFreq   (double freq);
    void setToneActive (bool active);
    // The tab's test signal (pure tone or an IMD twin tone, #65), left of the title.
    ToneShapeSegments& shapeSegments() noexcept { return m_shapeSeg; }

    // Where aliasing starts (#63). With Scan on, Measure plays the tone in
    // 1/3-octave steps, each read as the Alias column reads it, and the plot
    // shows the aliasing at each; the panel says where it starts.
    bool   scanMode() const noexcept { return m_scanMode; }
    void   setScanMode (bool on);
    bool   scanRunning() const { return m_scan.running(); }
    double scanHz() const      { return m_scan.wantHz(); }   // the step's tone, while running
    const std::vector<pns::aliasscan::Step>& scanSteps() const { return m_scan.steps(); }
    juce::String scanVerdict() const;   // the panel's verdict: where it starts, or none found
    juce::String scanStatus() const;    // and under it: the step being read, or how far it got
    std::function<void()> onScanModeChanged;   // the user turned Scan on or off
    std::function<void()> onScanStep;          // a step was read: play the next, or stop
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);
    // The dock's LEVEL: the scan's steps are all played at one, so a new one
    // starts a running scan over.
    void setToneLevel (double db);
    void setClockForTest (std::function<double()> c) { m_clock = std::move (c); }
    int scanStepIndexForTest() const { return m_scan.stepIndex(); }
    bool storableForTest() const { return storable(); }
    juce::Button& scanButtonForTest() { return m_scanBtn; }
    juce::Rectangle<float> scanPlotRectForTest() const { return scanPlot().rect(); }
    static constexpr const char* kScanTitle = "Where aliasing starts";
    static constexpr const char* kScanTech  = "aliasing, dB below the tone, by tone frequency";
    static constexpr int   kScanBtnW = 38, kScanBtnH = 18, kScanPanelH = 112;
    static constexpr double kScanFloorDb = -140.0;   // the scan plot's floor: none found sits here

    // Test seams.
    juce::TextButton& bandButtonForTest (int band) { return m_bandBtn[(size_t) band]; }
    int  shownBandForTest() const { return shownBand(); }
    void selectBandForTest (int band);
    struct ThdnLabel { juce::String pre, post, mark; };   // what the THD+N rows draw
    ThdnLabel       thdnLabel() const;
    void            setResultForTest (const PlugNspectrPostProcessor::HarmResult& r) { m_res = r; repaint(); }
    juce::Rectangle<float> plotRectForTest() const { return plot().rect(); }
    juce::Rectangle<float> titleAreaForTest() const { return titleArea(); }
    juce::Rectangle<int>   panelForTest() const { return panelBounds(); }
    pns::plot::Axis levelAxisForTest() const { return plot().yAxis(); }
    std::vector<pns::plot::LegendItem> legendForTest() const { return legend(); }
    juce::String barLabelForTest (int h) const { return barLabel (h); }
    juce::String floorLabelForTest() const { return floorLabel(); }
    // Where each label over a bar goes (h, text, box): over its bar, or under
    // the legend where the bar reaches the legend's row; on a panel where it
    // would sit on its own bar.
    struct BarLabel { int h; juce::String text; juce::Rectangle<float> box; bool onPanel; };
    std::vector<BarLabel>  barLabelsForTest() const     { return barLabels (plot()); }
    juce::Rectangle<float> floorLabelBoxForTest() const { return floorLabelBox (plot()); }
    juce::Rectangle<float> legendBoxForTest() const     { return plot().legendBounds (legend()); }
    juce::String wellMessageForTest() const { return wellMessage(); }
    juce::String thdPostTextForTest() const;   // the panel's THD Post row
    static juce::String bandLabel (int band);   // a segment's text (the saved key stays the engine's)
    juce::StringArray readoutForTest (int h) const { return readoutRows (h); }
    void hoverForTest (int h) { m_hovered = h; repaint(); }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp   (const juce::MouseEvent&) override;
    void mouseWheelMove   (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    pns::plot::Zoom& zoomForTest() noexcept { return m_zoom; }
    // While the level is zoomed (#57), the well says so and how to go back:
    // a zoom the wheel made by chance otherwise reads as every bar at the top.
    juce::String zoomNoteForTest() const { return plot().zoomed() ? juce::String (kZoomNote) : juce::String(); }
    juce::Rectangle<float> zoomNoteBoxForTest() const { const auto p = plot(); return p.zoomNoteBox (zoomNoteKeepClear (p)); }
    static constexpr const char* kZoomNote = pns::plot::Plot::kZoomNote;
    static constexpr double kMinZoomDb = 10.0;   // the narrowest level zoom: ten 1 dB steps
    ReferenceSlots& slotsForTest() { return m_slots; }
    void storeForTest() { m_slots.storeForTest(); repaint(); }
    bool hasStored() const { return m_slots.any(); }
    juce::Path storedPathForTest (int slot) const { return storedPath (plot(), m_slots.slots()[(size_t) slot]); }

    static constexpr int kNumH = pns::analysis::Harmonics::kNum;   // H1 .. H8
    // A last column after H8 (#66): the aliasing, every peak folded back from
    // over Nyquist, summed, in its own colour; hovered, the loudest of them.
    static constexpr int kAliasCol = kNumH, kCols = kNumH + 1;
    static constexpr int kAliasRows = 4;   // peaks the hover lists
    static constexpr int kReadoutW = 176;   // the readout column, right of the plot
    static constexpr int kPanelH   = 252;   // its panel: THD, THD+N, harmonics, floor
    // A readout row: its label, then (THD+N's Post row) the "at floor" mark,
    // then the value, right-aligned from where the mark ends.
    static constexpr int kLabelW = 30, kValueX = 28, kMarkX = 30, kMarkW = 50;
    static constexpr int kMarkedValueX = kMarkX + kMarkW;
    static constexpr int kPanelPad = 8;   // the panel's gap to the view's edge, and its rows' inset
    static constexpr int kMarkedValueW = kReadoutW - 3 * kPanelPad - kMarkedValueX;   // what is left for that value
    static juce::Font readoutValueFont (const pns::plot::PlotStyle& s) { return s.legendFont.boldened(); }
    static constexpr const char* kPlotTitle = "Harmonics";
    static constexpr const char* kPlotTech  = "dB below the tone";

private:

    // ── Test-tone state (set by the editor's dock) ─────────────────────────────
    bool   m_toneActive     = false;
    bool   m_harmonicsPaused = false;   // true after tone deactivated — freezes last frame
    double m_toneFreq       = 1000.0;

    PlugNspectrPostProcessor::HarmResult m_res;   // latest averaged measurement
    uint32_t m_lastGen = 0xffffffffu;             // processor generation it came from
    uint32_t m_lastThdnGen = 0xffffffffu;         // ...and THD+N's

    float thdPre()  const { return (float) m_res.pre.thdPct;  }
    float thdPost() const { return (float) m_res.post.thdPct; }
    bool  hasResult() const { return m_toneActive || m_harmonicsPaused; }

    pns::plot::Zoom m_zoom;   // #57: the level only
    int m_hovered = -1;   // the harmonic under the mouse (0: the tone), -1 none

    // ── Layout: the title row (title, THD+N band), the plot, the readouts.
    static constexpr float kRowTop = 4.0f, kRowGap = 8.0f;
    // The title row is the controls' height on every tab, so the title and
    // the plot stay put from tab to tab; the segments sit centred in it.
    static constexpr int   kRowH = 32, kSegmentH = 28, kBandW = 64;
    static constexpr const char* kBandCaption = "THD+N band";
    float bandCaptionWidth() const;
    juce::Rectangle<float> titleRow() const;
    juce::Rectangle<float> titleArea() const;   // the title's room: the signal segments to the badge
    juce::Rectangle<int>   panelBounds() const;
    // The bars: one column per harmonic, the tone first; the level in dB below
    // the tone, down past the lower of the two floors.
    pns::plot::Plot plot() const;
    int shownBand() const;
    std::vector<juce::Rectangle<float>> zoomNoteKeepClear (const pns::plot::Plot&) const;
    void drawZoomNote (juce::Graphics&, const pns::plot::Plot&) const;

    // ── Levels, as drawn: dB below each side's own tone.
    static float relDb (const pns::analysis::Harmonics& h, int k);
    float floorRelDb (const pns::analysis::Harmonics& h) const;
    // A side is drawn against its tone only where the tone stands clear of its
    // floor (kToneClearDb): a plugin that mutes or buries it has nothing to
    // measure the harmonics against, and the view says so.
    static bool toneClear (const pns::analysis::Harmonics& h);
    bool  preRead()  const { return m_res.preFrames > 0 && toneClear (m_res.pre); }
    bool  postRead() const { return m_res.frames > 0 && toneClear (m_res.post); }
    juce::String wellMessage() const;   // over the well: what to do, or why there are no bars

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    // ── Drawing helpers ───────────────────────────────────────────────────
    std::vector<pns::plot::LegendItem> legend() const;
    // The stored curves (#55): series "db", each harmonic's level below the
    // tone, and "valid", 1 where it was read; drawn as a dashed line over
    // the plugin's bars, H2 to H8.
    std::optional<pns::refs::Curve> captureCurve() const;
    bool storable() const;
    juce::Path storedPath (const pns::plot::Plot&, const pns::refs::Curve&) const;
    static bool drawable (const pns::refs::Curve& c)   // this tab's shape: a level and a flag per harmonic
    {
        const auto* db = c.get ("db");
        const auto* valid = c.get ("valid");
        return db != nullptr && valid != nullptr && db->size() == (size_t) kNumH && valid->size() == (size_t) kNumH;
    }
    void drawStored    (juce::Graphics&, const pns::plot::Plot&) const;
    void drawBars      (juce::Graphics&, const pns::plot::Plot&) const;
    void drawBarLabels (juce::Graphics&, const pns::plot::Plot&) const;
    std::vector<BarLabel>  barLabels (const pns::plot::Plot&) const;
    // The floor's label, under its line; empty when the line sits too near
    // the well's bottom for it (the panel's Floor row reads it then).
    juce::Rectangle<float> floorLabelBox (const pns::plot::Plot&) const;
    void drawFloor     (juce::Graphics&, const pns::plot::Plot&) const;
    void drawBadge     (juce::Graphics&, const pns::plot::Plot&) const;
    void drawHover     (juce::Graphics&, const pns::plot::Plot&) const;
    void drawBandCaption (juce::Graphics&) const;
    void drawTitle       (juce::Graphics&, const pns::plot::Plot&) const;   // right of the signal segments
    float badgeLeft() const;
    float badgeWidth() const;
    static constexpr float kCaptionGap = 6.0f, kBadgeGap = 8.0f;   // caption to band, badge to caption
    juce::String      barLabel (int h) const;      // over Post's bar: "-38", "<fl", "n/a"
    juce::String      aliasLabel() const;          // over the aliasing column: "-62", "none", "n/a"
    static juce::String aliasText (const pns::analysis::Harmonics& s, bool read);   // "-62 dB", "none", "<fl", "n/a", "---"
    bool              aliases() const;
    juce::String      blindAdvice() const;
    // A floor over this (dB re tone) can hide folds too faint to count one
    // by one: no fold then reads "<fl", not "none". Under kBlindBassHz a
    // blind tone stays blind for tens of Hz either way.
    static constexpr float  kAliasFloorRelDb = -130.0f;
    static constexpr double kBlindBassHz = 300.0;             // the plugin's folds are read, 3 dB over the tone's own
    juce::String      floorLabel() const;          // the dashed floor's: "floor -124 dB (-130 dBFS)"
    juce::StringArray readoutRows (int h) const;   // the hover readout
    juce::Rectangle<float> barRect (const pns::plot::Plot&, int h, bool post, float db) const;
    void drawReadouts     (juce::Graphics&, const pns::plot::Plot&) const;
    // The readout sections, top to bottom; each takes the row it starts on
    // and returns the next.
    struct Column { int lx, rx; };
    int  drawThdRows      (juce::Graphics&, Column, int y) const;
    int  drawThdnRows     (juce::Graphics&, Column, int y) const;
    int  drawHarmonicRows (juce::Graphics&, Column, int y) const;
    void drawFloorRow     (juce::Graphics&, Column, int y) const;
    int  drawDivider      (juce::Graphics&, Column, int y) const;
    int  drawPairRow      (juce::Graphics&, Column, int y, const juce::String& label,
                           const juce::String& pre, const juce::String& post) const;
    void drawSectionTitle (juce::Graphics&, Column, int y, const juce::String&) const;
    void drawReadoutRow   (juce::Graphics&, Column, int y, const juce::String& label,
                           const juce::String& value, juce::Colour, int valueX = kValueX) const;

    // ── The aliasing scan (#63).
    bool m_scanMode = false;
    pns::aliasscan::Scan m_scan;
    double m_toneLevelDb = -6.0;
    std::function<double()> m_clock = [] { return juce::Time::getMillisecondCounterHiRes() * 0.001; };   // seconds
    pns::exporting::Table scanTable() const;
    // A small toggle in the readout panel's own look: its font, its border,
    // lit in Post's colour when on.
    struct ScanToggle : juce::Button
    {
        explicit ScanToggle (const pns::plot::PlotStyle& s) : juce::Button ("Scan"), style (s) {}
        void paintButton (juce::Graphics&, bool over, bool down) override;
        const pns::plot::PlotStyle& style;
    };
    bool showsScan() const { return m_scanMode && ! m_scan.steps().empty(); }
    pns::plot::Plot scanPlot() const;
    void paintScan (juce::Graphics&, const pns::plot::Plot&) const;
    void drawScanPanel (juce::Graphics&, const pns::plot::Plot&) const;
    void layoutScanButton();
    PnsTheme::Summary scanSummary() const;

    PlugNspectrPostProcessor& m_proc;
    pns::plot::PlotStyle   m_style = scope::theme::plotStyle();
    // THD+N band (backlog #64): the noise and distortion counted are those inside it.
    std::array<juce::TextButton, pns::analysis::kNumThdnBands> m_bandBtn;
    ScanToggle m_scanBtn { m_style };   // after m_style: it draws in it
    ReferenceSlots m_slots;   // the stored curves (#55)
    ToneShapeSegments m_shapeSeg;   // the tab's signal; PostTabs acts on a click

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HarmonicsView)
};
