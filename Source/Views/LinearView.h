#pragma once

#include <JuceHeader.h>
#include "ExportTable.h"
#include "ViewTheme.h"
#include "Post/PostProcessor.h"
#include "Engines/Analysis.h"
#include "Engines/CoherenceTrust.h"
#include "ViewOptions.h"
#include "Plot.h"
#include "Theme/ScopePlotStyle.h"
#include "PlotZoom.h"
#include <array>
#include "ViewCommon.h"
#include "ReferenceSlots.h"
#include "Post/State.h"

//==============================================================================
// EQ curve: the plugin's transfer function from Pre's noise, as level change
// and phase shift by frequency (group delay in the cursor's readout), one
// curve or two (L and R, or Mid and Side), on the shared plot component in
// the style it is given. By level,
// the level change alone, a curve per drive level from Pre's sweep
// played at each level in turn (DriveFamily.h). Its own controls (FFT
// size or the number of levels, curves, the stored curve) are plain JUCE
// controls in the window's look. The view draws and forwards input only.
//==============================================================================
class LinearView : public juce::Component,
                   public scope::exporting::Source,
                   public MeasureControl
{
public:
    explicit LinearView (PostProcessor& p);
    void paint   (juce::Graphics& g) override;
    // Frequency, then each curve's level change, phase and coherence (and stored ones).
    scope::exporting::Table exportTable() const override;
    void resized ()                   override;
    void update  ();
    ViewTheme::Summary summary() const;   // one-line plain-language verdict for the banner

    bool isMeasureActive() const override { return m_measureActive; }
    std::function<void()> onMeasureChanged;   // editor wires this to writeCmdBlock()
    std::function<void()> onCurvesChanged;    // you picked other curves (not a load)
    // Scope's dock Measure drives this in place of the view's own button:
    // the same path as a click on it, and the view's button hidden.
    void setMeasure (bool on) override { if (on == isMeasureActive()) return;
                                         m_measureBtn.setToggleState (on, juce::dontSendNotification);
                                         if (m_measureBtn.onClick) m_measureBtn.onClick(); }
    void setOwnMeasureShown (bool on) { m_measureBtn.setVisible (on); resized(); }

    // One curve (the header's analysis channel), or two from one stereo
    // measurement: L and R, or Mid and Side (see StereoMeasResult). Or by
    // level: the sweep, on the analysis channel, at each drive level.
    enum Curves { CurvesOne = 0, CurvesLR = 1, CurvesMS = 2, CurvesLevels = 3 };
    int  curvesMode() const { return m_byLevel ? (int) CurvesLevels : m_curves; }
    bool byLevel() const    { return m_byLevel; }

    // The drive levels, as the dock's knobs and the view's count set
    // them: `count` levels, the loudest at `topDb`, `stepDb` apart (closed
    // up to fit above the engine's lowest). The engine keeps the levels and
    // saves them with the project; a new set starts the curves over.
    int   levelCount() const;
    float loudestDb() const;
    float levelStepDb() const;
    void  setLevels (int count, float topDb, float stepDb);
    float wantedStepDb() const { return m_stepWant > 0.0f ? m_stepWant : levelStepDb(); }   // the step asked for, before closing up
    static std::vector<float> spreadLevels (int count, float topDb, float stepDb);
    static constexpr float kTopMinDb = -40.0f, kTopMaxDb = 0.0f, kStepMinDb = 2.0f, kStepMaxDb = 20.0f, kStepGridDb = 0.5f;
    std::function<void()> onLevelsChanged;   // the levels changed (Pre's next level with them)
    void setCurvesForTest (int c) { selectCurves (c); }

    // Measurement FFT size (resolution): 16k, 32k or 64k points.
    void setFftSizeForTest (int n) { selectFftSize (n); }
    void syncFromProcessor();   // reflect the processor's FFT size in the buttons

    // Saved state: the curves mode. The FFT size is the processor's to save,
    // and the stored curves the processor's reference store.
    bool hasFrozen() const { return m_slots.any(); }
    void saveState (juce::ValueTree& v) const;
    void loadState (const juce::ValueTree& v);

    // Snapshot the current curves as a dimmed reference overlay (A/B compare).
    void freezeForTest();
    void setMeasureForTest (bool on) { m_measureActive = on;
                                       m_measureBtn.setToggleState (on, juce::dontSendNotification); }
    bool disarm() { if (! m_measureActive) return false;
                    m_measureActive = false;
                    m_measureBtn.setToggleState (false, juce::dontSendNotification);
                    if (m_byLevel) runLevels (false);
                    repaint(); return true; }
    void setCursorForTest (int x) { m_cursor.lockAt (x); }
    const HoverCursor& cursorForTest() const noexcept { return m_cursor; }
    juce::Rectangle<float> magPlotRectForTest() const;   // the level panel's well
    juce::Rectangle<float> phasePlotRectForTest() const;
    juce::TextButton& sizeButtonForTest (int i)  { return m_sizeBtn[i]; }
    juce::TextButton& curveButtonForTest (int i) { return m_curveBtn[i]; }
    juce::TextButton& countButtonForTest (int i) { return m_countBtn[i]; }
    juce::Colour levelColourForTest (int i) const { return levelColour (i); }
    juce::String statusForTest() const           { return levelStatus(); }
    juce::Rectangle<float> statusBoxForTest() const;
    juce::TextButton& storeButtonForTest()       { return m_slots.storeButtonForTest(); }
    void clickStoreForTest()                     { m_slots.storeForTest(); }
    ReferenceSlots& slotsForTest()               { return m_slots; }
    void selectCurvesForTest (int c)             { selectCurves (c); }
    std::vector<scope::plot::LegendItem> legendForTest() const { return legend(); }
    juce::StringArray readoutForTest (double hz) const { return readoutRows (hz, hz, hz); }
    // Over a pixel column from fLo to fHi: trusted as the line drawn there is.
    juce::StringArray readoutForTest (double hz, double fLo, double fHi) const { return readoutRows (hz, fLo, fHi); }
    bool storeEnabledForTest() { return m_slots.storeButtonForTest().isEnabled(); }
    void setCoherenceForTest (int curve, size_t from, size_t to, float coh)
    {
        auto& c = m_curve[curve].coh;
        for (size_t k = from; k < to && k < c.size(); ++k) c[k] = coh;
        syncStoreEnabled();
    }
    juce::String delayNoteForTest() const     { return delayNote(); }
    juce::String crosstalkNoteForTest() const { return crosstalkNote(); }
    juce::String messageForTest() const       { return wellMessage(); }
    std::vector<scope::plot::Tick> magTicksForTest() const   { return levelTicks (QMag, kMagLo, kMagHi, magPlotRectForTest().getHeight()); }
    std::vector<scope::plot::Tick> phaseTicksForTest() const { return levelTicks (QPhase, kPhaseLo, kPhaseHi, phasePlotRectForTest().getHeight()); }
    void setCrosstalkForTest (float aToB, float bToA) { m_xtalkDb[0] = aToB; m_xtalkDb[1] = bToA; }
    void setLatencyForTest (int samples) { m_latSamples = samples; m_latMs = (float) (1000.0 * samples / m_sampleRate); }

    static constexpr const char* kPostName    = "Your plugin";
    // The row's controls: Scope's size.controlHeight and size.segmentHeight.
    static constexpr int kControlH = TitleRow::kHeight, kSegmentH = TitleRow::kSegmentH;

    // The plots' look (the Biltroy theme's).
    void setPlotStyle (const scope::plot::PlotStyle& s) { m_style = s; repaint(); }

    // Test seam: a known one-curve result at the given rate and FFT size, as if
    // measured (a gentle shelf, a phase ramp, a group-delay bump, coherence
    // dropping out at the top), so a render is the same every time.
    // With two curves (L / R or M / S), the second is the first 12 dB down;
    // shiftDb moves both (a change to compare with a stored curve).
    void fillForTest (double sampleRate, int n, int curves = CurvesOne, float shiftDb = 0.0f)
    {
        m_sampleRate = sampleRate; m_n = n; m_frames = 20; m_curves = curves;
        for (int i = 0; i < (curves == CurvesOne ? 1 : 2); ++i)
        {
            auto& c = m_curve[i];
            const size_t bins = (size_t) (n / 2 + 1);
            c.magDb.resize (bins); c.phaseDeg.resize (bins); c.groupMs.resize (bins); c.coh.resize (bins);
            for (size_t k = 0; k < bins; ++k)
            {
                const double f = (double) k * sampleRate / n;
                const double s = f / (f + 1000.0);
                c.magDb[k]    = (float) (6.0 * s - 3.0 + std::sin ((double) k * 0.37)) - 12.0f * (float) i + shiftDb;
                c.phaseDeg[k] = (float) std::fmod (f * 0.05, 360.0) - 180.0f;
                c.groupMs[k]  = (float) (2.0 * std::exp (-std::pow (std::log10 (f + 1.0) - 3.0, 2.0) * 4.0));
                c.coh[k]      = f > 15000.0 ? 0.2f : 0.95f;
            }
        }
        for (int i = 0; i < 4; ++i) m_curveBtn[i].setToggleState (i == curves, juce::dontSendNotification);
        syncStoreEnabled();
        repaint();
    }

    // Test seam: after fillForTest, curve 0 flat at a level and a phase (one
    // past an axis's end clamps to it, as a polarity-inverted plugin's ±180°).
    void setFlatForTest (float magDb, float phaseDeg)
    {
        auto& c = m_curve[0];
        std::fill (c.magDb.begin(), c.magDb.end(), magDb);
        std::fill (c.phaseDeg.begin(), c.phaseDeg.end(), phaseDeg);
        std::fill (c.coh.begin(), c.coh.end(), 0.95f);
        repaint();
    }

    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp   (const juce::MouseEvent&) override;
    void mouseWheelMove   (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    scope::plot::Zoom& zoomForTest (int panel) noexcept { return m_zoom[(size_t) panel]; }   // 0 level, 1 phase
    scope::plot::Axis freqAxisForTest() const;
    scope::plot::Axis magAxisForTest() const;

private:
    // Frames before a curve with no trusted bins is reported as unmeasurable.
    static constexpr int kSettleFrames = 16;
    static constexpr const char* kMonoBusText =
        "Two curves need stereo: Pre or Post is on a mono track, so there is no L/R pair to measure. Use stereo tracks, or the One curve mode.";
    HoverCursor m_cursor;
    // a zoom per panel, the frequency range shared.
    scope::plot::ZoomGroup<2> m_zoom;
    scope::plot::LockedX m_lockedX;   // a locked cursor's value across zoom changes
    scope::plot::Plot panelPlotOf (int panel) const;   // 0 level, 1 phase

    // One measured curve with what the panels draw from it. Bins are those of
    // an m_n-point FFT.
    struct Curve
    {
        std::vector<float> magDb, phaseDeg, groupMs, coh;
    };
    enum Quantity { QMag, QPhase, QGroup };

    // The row over the panels, and the panels: level two thirds, phase a third.
    static constexpr float kPanelTitleH = 22.0f;
    // Each segment its label and 8 px a side at least (a pixel or two more):
    // the delay note keeps its room at the smallest window.
    static constexpr int   kButtonW = 78, kSizeW = 42, kGroupGap = 10;
    static constexpr int   kCurveW[4] { 82, 46, 50, 66 };
    static constexpr int   kCountW = 34;
    static constexpr float kMagLo = -48.0f, kMagHi = 12.0f, kMagStep = 12.0f;
    static constexpr float kPhaseLo = -180.0f, kPhaseHi = 180.0f, kPhaseStep = 90.0f;
    struct Panels { juce::Rectangle<float> mag, phase; };
    juce::Rectangle<float> titleRow() const;
    Panels panels() const;
    std::vector<scope::plot::LegendItem> legend() const;
    static constexpr float kMinTickGap = 18.0f;   // px between level labels, at least
    static std::vector<scope::plot::Tick> levelTicks (Quantity q, float vMin, float vMax, float wellH);
    bool trusted (int curve, size_t bin, size_t lo, size_t hi) const;   // scope::coherence::trusted on its bins
    void syncStoreEnabled();
    juce::String delayNote() const;
    juce::String crosstalkNote() const;
    juce::String wellMessage() const;
    struct CursorBins { size_t k, lo, hi; };
    CursorBins cursorBins (double f, double fLo, double fHi) const;
    juce::StringArray readoutRows (double hz, double fLo, double fHi) const;
    bool storable() const;
    bool judged (const Curve& c) const;   // the verdict can read it: scope::coherence::judged
    scope::coherence::JudgeBand judgeBand() const;
    juce::Colour storedColour (int curve) const;   // a stored curve's colour
    std::optional<scope::refs::Curve> captureCurve() const;   // what Store keeps
    bool shown (const scope::refs::Curve& c) const;            // a slot taken in this curves mode

    void drawPanel (juce::Graphics& g, juce::Rectangle<float> r, const char* title,
                    Quantity q, float vMin, float vMax) const;
    // drawPanel's stages.
    static void drawPanelGrid (juce::Graphics&, const scope::plot::Plot&, Quantity, float vMin, float vMax);
    static juce::Path panelPath (const scope::plot::Plot&, Quantity, double top, const std::vector<float>& v,
                                 int N, const std::vector<float>* coh, double rate, float width);
    static const std::vector<float>& valuesOf (const Curve&, Quantity);
    struct RefPaths;
    const RefPaths& storedPaths (const scope::plot::Plot&, Quantity, double top) const;
    void drawPanelCurves (juce::Graphics&, const scope::plot::Plot&, Quantity) const;
    // paint's stages after the panels.
    void drawTitleNotes (juce::Graphics&, const Panels&) const;
    void drawLevelOverlay (juce::Graphics&, const scope::plot::Plot& magP) const;
    void drawCurveCursor (juce::Graphics&, const Panels&, const scope::plot::Plot& magP) const;
    std::vector<scope::plot::Plot::CursorDot> cursorDots (const scope::plot::Plot&, Quantity, const CursorBins&) const;
    void drawWellMessage (juce::Graphics&, const scope::plot::Plot& magP) const;
    scope::plot::Plot panelPlot (juce::Rectangle<float> r, float vMin, float vMax, int panel) const;
    bool cursorInPlot (juce::Point<float> p) const;
    double topHz() const;   // highest frequency the curve is drawn and judged to
    void selectCurves (int c);
    void selectFftSize (int n);
    // Phase de-rotated by the bulk delay, and group delay from it, into
    // c.phaseDeg / c.groupMs (scope::phase::phaseAndGroupDelay).
    void derivePhase (Curve& c, const std::vector<float>& phaseRad, int latency) const;
    juce::String curveName (int i) const;   // "L" / "R" / "Mid" / "Side" ("" for one curve)
    juce::Colour curveColour (int i) const;

    // By level.
    void runLevels (bool on);                 // the engine's family and the sweep, on or off together
    void syncLevelControls();                 // which row of controls shows, the count's buttons
    juce::Colour levelColour (int i) const;   // curve i of the family's count, quietest first
    static juce::String levelName (float db); // "-18 dBFS"
    juce::String levelStatus() const;         // the line at the level well's bottom left
    static juce::Rectangle<int> levelStatusArea (const scope::plot::Plot& magP);   // the area it's fitted into
    juce::Rectangle<float> levelStatusBox (const scope::plot::Plot& magP) const;   // where it's drawn
    std::vector<scope::plot::LegendItem> levelLegend() const;
    juce::StringArray levelReadout (double hz) const;
    size_t levelPoint (double hz) const;      // the family's grid point nearest hz
    bool   levelRead (int curve, size_t k) const;   // curve's point k is drawn
    double levelTopHz() const;                // as topHz, at the family's rate
    void drawFamily (juce::Graphics& g, const scope::plot::Plot& p) const;
    void drawLevelCursor (juce::Graphics& g, const scope::plot::Plot& p) const;
    ViewTheme::Summary levelSummary() const;
    scope::exporting::Table levelTable() const;

    PostProcessor& m_proc;

    PostProcessor::MeasResult       m_meas;     // one-curve mode
    PostProcessor::StereoMeasResult m_stMeas;   // two-curve mode
    int    m_frames = 0;                       // frames behind what is shown
    double m_sampleRate = 0.0;
    int    m_n = PostProcessor::kEqFftDefault;   // FFT size of what is shown
    Curve  m_curve[2];                         // [1] used in two-curve mode only
    int    m_curves = CurvesOne;               // the noise measurement's curves (kept while by level)
    bool   m_byLevel = false;
    scope::DriveFamilyResult m_family;           // by level: the last read
    uint32_t m_familyGen = 0xffffffffu;
    float  m_progress = 0.0f;                  // the sweep's, while by level
    float  m_stepWant = 0.0f;                  // STEP as last turned (0: none yet); TOP and the count keep it
    float  m_xtalkDb[2] { -120.0f, -120.0f };  // median crosstalk, input 0→1 and 1→0
    int   m_latSamples = 0;                    // measured bulk latency (samples)
    float m_latMs      = 0.0f;                  // …in ms (compensated out of phase)

    scope::plot::PlotStyle m_style = scope::theme::plotStyle();

    juce::TextButton m_measureBtn { "Measure" };
    ReferenceSlots   m_slots;   // the stored curves
    // The stored curves' paths per panel, built when the slots, the panel,
    // the mode or the top frequency change: up to 4 slots of 32k bins each
    // would otherwise be walked on every frame. Each path with its curve and
    // its slot's pattern.
    struct RefPaths
    {
        uint32_t rev = 0xffffffffu;
        juce::Rectangle<float> rect;
        int curves = -1;
        double top = -1.0;
        scope::plot::Axis x, y;   // the panel's axes, zoomed or not
        struct Entry { juce::Path path; int curve, dash; };
        std::vector<Entry> paths;
    };
    mutable std::array<RefPaths, 3> m_refPaths;   // by Quantity
    juce::TextButton m_curveBtn[4] { juce::TextButton { "One curve" }, juce::TextButton { "L / R" },
                                     juce::TextButton { "M / S" }, juce::TextButton { "By level" } };
    juce::TextButton m_countBtn[3] { juce::TextButton { "3" }, juce::TextButton { "4" }, juce::TextButton { "5" } };
    juce::TextButton m_sizeBtn[3]  { juce::TextButton { "16k" }, juce::TextButton { "32k" },
                                     juce::TextButton { "64k" } };
    bool m_measureActive = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LinearView)
};
