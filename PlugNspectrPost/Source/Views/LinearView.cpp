#include "../PnsNames.h"
#include "LinearView.h"
#include "ViewCommon.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <set>

// Coherence a bin needs before the verdict or the group-delay scale may use it.
// Stricter than the 0.5 that draws a stretch bright: a single noisy bin at 0.6
// can still read 10 dB off, and one is enough to hijack a "biggest boost".
static constexpr float kJudgeCoh = 0.9f;

//==============================================================================
// LinearView — magnitude / phase / group-delay of the measured transfer function,
// as one curve (the analysis channel) or two (L and R, or Mid and Side).
//==============================================================================
LinearView::LinearView (PlugNspectrPostProcessor& p)
    : m_proc (p), m_slots (p.references(), pns::refs::Tab::Eq)
{
    m_measureBtn.setClickingTogglesState (true);
    m_measureBtn.getProperties().set ("armed", true);
    m_measureBtn.onClick = [this]
    {
        m_measureActive = m_measureBtn.getToggleState();
        if (m_byLevel) runLevels (m_measureActive);   // by level, the sweep: each Measure starts the curves over
        else if (m_measureActive) { m_proc.resetMeasurement(); m_proc.resetStereoMeasurement(); }   // start fresh; pausing keeps the curve
        if (onMeasureChanged) onMeasureChanged();
        repaint();
    };
    addAndMakeVisible (m_measureBtn);

    // The stored curves (#55): Store keeps the curves in the next slot.
    m_slots.capture   = [this] { return captureCurve(); };
    m_slots.onChanged = [this] { repaint(); };
    addAndMakeVisible (m_slots);

    // Curves: one (the header's analysis channel), L / R, or M / S. The two-
    // curve modes send independent noise to L and R and measure both at once.
    // By level (#62), a sweep at each drive level in turn, a curve for each.
    const char* tips[4] = { "One curve, on the analysis channel chosen at the top right",
                            "Left and right as two curves, plus the crosstalk between them",
                            "Mid and side as two curves, plus the crosstalk between them",
                            "A curve at each drive level: Pre plays a sweep at each level in turn, so a tone that changes with level shows" };
    for (int i = 0; i < 4; ++i)
    {
        auto& b = m_curveBtn[i];
        b.setClickingTogglesState (true);
        b.setRadioGroupId (7101);
        b.setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < 3 ? juce::Button::ConnectedOnRight : 0));
        b.setTooltip (tips[i]);
        b.onClick = [this, i]
        {
            if (! m_curveBtn[i].getToggleState() || i == curvesMode()) return;
            selectCurves (i);
            if (onCurvesChanged) onCurvesChanged();
        };
        addAndMakeVisible (b);
    }
    m_curveBtn[CurvesOne].setToggleState (true, juce::dontSendNotification);

    // Resolution: the measurement FFT size. Bigger resolves narrow low bells
    // but settles more slowly (each frame is longer).
    const char* sizeTips[3] = { "16k-point FFT: 2.9 Hz steps at 48 kHz, settles fastest",
                                "32k-point FFT: 1.5 Hz steps at 48 kHz",
                                "64k-point FFT: 0.7 Hz steps at 48 kHz, for narrow low bells; slowest to settle" };
    for (int i = 0; i < 3; ++i)
    {
        auto& b = m_sizeBtn[i];
        b.setClickingTogglesState (true);
        b.setRadioGroupId (7102);
        b.setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < 2 ? juce::Button::ConnectedOnRight : 0));
        b.setTooltip (sizeTips[i]);
        b.onClick = [this, i] { if (m_sizeBtn[i].getToggleState())
                                    selectFftSize (PlugNspectrPostProcessor::kEqFftSizes[i]); };
        addAndMakeVisible (b);
    }

    // By level: how many levels (the dock's knobs set the loudest and the step).
    for (int i = 0; i < 3; ++i)
    {
        auto& b = m_countBtn[i];
        b.setClickingTogglesState (true);
        b.setRadioGroupId (7103);
        b.setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < 2 ? juce::Button::ConnectedOnRight : 0));
        b.setTooltip (juce::String (i + 3) + " drive levels");
        b.onClick = [this, i] { if (m_countBtn[i].getToggleState() && levelCount() != i + 3)
                                    setLevels (i + 3, loudestDb(), wantedStepDb()); };
        addChildComponent (b);
    }
    syncFromProcessor();
}

// Store has nothing to keep until the curves are trusted; clearing always works.
void LinearView::syncStoreEnabled()
{
    m_slots.refresh (storable());
}

// Worth keeping when the headline would judge every curve the mode shows,
// by the same test (judged): the button and the verdict never disagree. A
// stereo measurement that solved nothing has no curve to keep.
bool LinearView::storable() const
{
    if (m_byLevel) return false;   // a slot keeps one or two curves, not a family
    if (m_frames < kMinTrustFrames || m_sampleRate <= 0.0 || m_n <= 0) return false;
    for (int c = 0; c < (m_curves == CurvesOne ? 1 : 2); ++c)
        if (! judged (m_curve[c])) return false;
    return true;
}

// A curve the headline can judge: a bin from 30 Hz to the top it is judged
// to with coherence of kJudgeCoh or more.
bool LinearView::judged (const Curve& c) const
{
    if (m_sampleRate <= 0.0 || m_n <= 0) return false;
    const double top = topHz();
    for (size_t k = 1; k < c.magDb.size() && k < c.coh.size(); ++k)
    {
        const double f = (double) k * m_sampleRate / m_n;
        if (f >= 30.0 && f <= top && c.coh[k] >= kJudgeCoh) return true;
    }
    return false;
}

// Trusted as the bright line is: the mean coherence over the bins the
// cursor's pixel column covers (with the bin either side of k, which the
// delay's slope reads), at least kTrustCoh.
bool LinearView::trusted (int c, size_t k, size_t kLo, size_t kHi) const
{
    const auto& coh = m_curve[c].coh;
    if (m_frames < kMinTrustFrames || k >= coh.size()) return false;
    kLo = std::min ({ kLo, k, k > 0 ? k - 1 : k });
    kHi = std::min (coh.size() - 1, std::max ({ kHi, k, k + 1 }));
    double sum = 0.0;
    for (size_t b = kLo; b <= kHi; ++b) sum += coh[b];
    return sum / (double) (kHi - kLo + 1) >= kTrustCoh;
}

void LinearView::syncFromProcessor()
{
    const int n = m_proc.getEqFftSize();
    for (int i = 0; i < 3; ++i)
        m_sizeBtn[i].setToggleState (PlugNspectrPostProcessor::kEqFftSizes[i] == n,
                                     juce::dontSendNotification);
    syncLevelControls();
}

// By level the number of levels takes the FFT size's place, and the stored
// curves go (a slot keeps one or two curves, not a family).
void LinearView::syncLevelControls()
{
    for (int i = 0; i < 3; ++i)
    {
        m_sizeBtn[i].setVisible (! m_byLevel);
        m_countBtn[i].setVisible (m_byLevel);
        m_countBtn[i].setToggleState (levelCount() == i + 3, juce::dontSendNotification);
    }
    m_slots.setVisible (! m_byLevel);
}

void LinearView::selectFftSize (int n)
{
    if (n != m_proc.getEqFftSize())
    {
        // A new size restarts the average (the processor clears it). A
        // stored curve keeps its own size, so A/B across sizes still works.
        m_proc.setEqFftSize (n);
        update();
        repaint();
    }
    syncFromProcessor();
}

void LinearView::selectCurves (int c)
{
    c = juce::jlimit (0, 3, c);
    m_curveBtn[c].setToggleState (true, juce::dontSendNotification);
    if (c == curvesMode()) return;
    const bool levels = c == CurvesLevels;
    if (levels != m_byLevel)
    {
        // Noise and the sweep are two measurements: Measure, if on, moves
        // from the one to the other.
        if (m_measureActive && m_byLevel) runLevels (false);
        m_byLevel = levels;
        if (m_measureActive && m_byLevel) runLevels (true);
        m_cursor.exit();
        syncLevelControls();
        resized();
    }
    if (! levels)
    {
        m_curves = c;
        // A different measurement: start it fresh.
        m_proc.resetMeasurement();
        m_proc.resetStereoMeasurement();
        m_frames = 0;   // nothing of the new kind yet: no curve, legend or readout from the old one
    }
    syncStoreEnabled();   // stored curves stay: each shows in the mode it was taken in
    if (onMeasureChanged) onMeasureChanged();   // editor re-routes the stimulus
    repaint();
}

juce::String LinearView::curveName (int i) const
{
    if (m_curves == CurvesLR) return i == 0 ? "L"   : "R";
    if (m_curves == CurvesMS) return i == 0 ? "Mid" : "Side";
    return {};
}

juce::Colour LinearView::curveColour (int i) const
{
    // Curve 0 keeps the Post colour; curve 1 the style's second series.
    return i == 0 ? m_style.post : m_style.second;
}

// The curves this mode shows, as a reference curve: each curve's level,
// phase, delay and coherence (so its untrusted part breaks), with the FFT
// size, rate and mode they were taken at. None until storable.
std::optional<pns::refs::Curve> LinearView::captureCurve() const
{
    if (! storable()) return std::nullopt;
    pns::refs::Curve c;
    c.settings.set ("fftSize", m_n);
    c.settings.set ("sampleRate", m_sampleRate);
    c.settings.set ("curves", m_curves);
    const auto bins = (size_t) (m_n / 2 + 1);
    for (int i = 0; i < (m_curves == CurvesOne ? 1 : 2); ++i)
    {
        const auto& cv = m_curve[i];
        if (cv.magDb.size() != bins || cv.phaseDeg.size() != bins || cv.groupMs.size() != bins || cv.coh.size() != bins)
            return std::nullopt;
        const juce::String n (i);
        c.series["mag" + n] = cv.magDb;  c.series["phase" + n] = cv.phaseDeg;
        c.series["group" + n] = cv.groupMs; c.series["coh" + n] = cv.coh;
    }
    return c;
}

// A slot draws in the mode it was taken in: one curve, or its own two.
bool LinearView::shown (const pns::refs::Curve& c) const
{
    return (int) c.settings.getWithDefault ("curves", (int) CurvesOne) == m_curves;
}

void LinearView::freezeForTest() { m_slots.storeForTest(); repaint(); }

void LinearView::saveState (juce::ValueTree& v) const
{
    v.setProperty ("curves", m_byLevel ? "Levels" : m_curves == CurvesLR ? "LR" : m_curves == CurvesMS ? "MS" : "One", nullptr);
    v.removeChild (v.getChildWithName ("Frozen"), nullptr);   // the store keeps them now
}

void LinearView::loadState (const juce::ValueTree& v)
{
    const auto c = v["curves"].toString();
    m_stepWant = 0.0f;   // the project's levels are its own: no step asked for before it
    selectCurves (c == "LR" ? CurvesLR : c == "MS" ? CurvesMS : c == "Levels" ? CurvesLevels : CurvesOne);

    // A project from before the store kept one frozen curve here: it becomes
    // the first slot, once (pns::refs::Store::allowLegacy).
    const auto fz = v.getChildWithName ("Frozen");
    if (fz.isValid() && m_proc.references().takeLegacy (pns::refs::Tab::Eq))
    {
        const int  n  = (m_curves == CurvesOne) ? 1 : 2;
        const int  N  = (int) fz.getProperty ("fftSize", 0);
        const double sr = (double) fz.getProperty ("sampleRate", 0.0);
        bool ok = fz.getNumChildren() >= n && sr > 0.0
               && N >= PlugNspectrPostProcessor::kEqFftMin && N <= PlugNspectrPostProcessor::kEqFftMax;
        const auto bins = (size_t) (N / 2 + 1);
        pns::refs::Curve ref;
        ref.name = "Frozen";
        ref.settings.set ("fftSize", N);
        ref.settings.set ("sampleRate", sr);
        ref.settings.set ("curves", m_curves);
        for (int i = 0; ok && i < n; ++i)
        {
            const auto cv = fz.getChild (i);
            const juce::String k (i);
            std::vector<float> mag, phase, group, coh;
            ok = pns::state::decodeFloats (cv["mag"].toString(),   mag,   bins)
              && pns::state::decodeFloats (cv["phase"].toString(), phase, bins)
              && pns::state::decodeFloats (cv["group"].toString(), group, bins);
            ref.series["mag" + k] = std::move (mag); ref.series["phase" + k] = std::move (phase);
            ref.series["group" + k] = std::move (group);
            if (pns::state::decodeFloats (cv["coh"].toString(), coh, bins)) ref.series["coh" + k] = std::move (coh);
        }
        if (ok) m_proc.references().add (pns::refs::Tab::Eq, std::move (ref));
    }
    syncStoreEnabled();
    syncFromProcessor();
    repaint();
}

juce::Rectangle<float> LinearView::titleRow() const
{
    return getLocalBounds().toFloat().reduced (8.0f, 0.0f).withTrimmedTop (kRowTop).withHeight ((float) kRowH);
}

void LinearView::resized()
{
    auto row = titleRow().toNearestInt();
    if (m_measureBtn.isVisible())
    {
        m_measureBtn.setBounds (row.removeFromRight (kButtonW));
        row.removeFromRight (kGroupGap);
    }
    if (! m_byLevel)
    {
        m_slots.setBounds (row.removeFromRight (m_slots.preferredWidth()));
        row.removeFromRight (kGroupGap);
    }
    for (int i = 3; i >= 0; --i)
        m_curveBtn[i].setBounds (row.removeFromRight (kCurveW[i]).withSizeKeepingCentre (kCurveW[i], kSegmentH));
    row.removeFromRight (kGroupGap);
    auto counts = row;
    for (int i = 2; i >= 0; --i)
        m_sizeBtn[i].setBounds (row.removeFromRight (kSizeW).withSizeKeepingCentre (kSizeW, kSegmentH));
    for (int i = 2; i >= 0; --i)
        m_countBtn[i].setBounds (counts.removeFromRight (kCountW).withSizeKeepingCentre (kCountW, kSegmentH));
}

// The two panels under the row: level change two thirds, phase a third.
LinearView::Panels LinearView::panels() const
{
    auto area = getLocalBounds().toFloat().reduced (8.0f, 0.0f);
    area.removeFromTop (kRowTop + (float) kRowH + kRowGap);
    area.removeFromBottom (4.0f);
    Panels p;
    if (m_byLevel) { p.mag = area; return p; }   // the level change alone: the sweep's family has no phase
    p.mag = area.removeFromTop (std::round (area.getHeight() * 2.0f / 3.0f));
    area.removeFromTop (6.0f);
    p.phase = area;
    return p;
}

double LinearView::topHz() const
{
    // 20 kHz, or just under Nyquist at 44.1 kHz and below.
    return m_sampleRate > 0.0 ? juce::jmin (20000.0, 0.45 * m_sampleRate) : 20000.0;
}

// One of the two stacked panels: its title over the well, a row of its own.
pns::plot::Plot LinearView::panelPlot (juce::Rectangle<float> r, float vMin, float vMax, int panel) const
{
    pns::plot::PlotGeometry geo;
    geo.marginL = 46.0f; geo.marginR = 12.0f; geo.marginT = kPanelTitleH; geo.marginB = 14.0f;
    geo.dottedGrid = false;
    geo.xLabelGap = 1.0f; geo.xLabelH = 11.0f;
    geo.yLabelInset = 0.0f; geo.yLabelPad = 4.0f; geo.yLabelH = 12.0f;
    geo.truncateLabelY = true; geo.zeroLabelBright = false;
    const auto& z = m_zoom[(size_t) panel];
    return { m_style, geo, r, z.x (pns::plot::Axis::frequency()), z.y (pns::plot::Axis::linear (vMin, vMax)) };
}

pns::plot::Plot LinearView::panelPlotOf (int panel) const
{
    const auto pn = panels();
    return panel == 0 ? panelPlot (pn.mag, kMagLo, kMagHi, 0) : panelPlot (pn.phase, kPhaseLo, kPhaseHi, 1);
}

pns::plot::Axis LinearView::freqAxisForTest() const { return panelPlotOf (0).xAxis(); }
pns::plot::Axis LinearView::magAxisForTest() const  { return panelPlotOf (0).yAxis(); }

void LinearView::derivePhase (Curve& c, const std::vector<float>& phaseRad, int L) const
{
    const int    N  = m_n;
    const int    kBins = (int) phaseRad.size();
    if (kBins < 3) return;
    const double pi = juce::MathConstants<double>::pi;
    auto wrap = [&] (double a) { while (a >  pi) a -= 2.0 * pi;
                                 while (a < -pi) a += 2.0 * pi; return a; };

    // Latency compensation: a pure Pre→Post delay of L samples is a linear phase
    // ramp (−2π·k·L/N). De-rotate it so the graphs show the plugin's *intrinsic*
    // phase / group delay, with the bulk delay reported separately.
    std::vector<double> cph ((size_t) kBins);   // intrinsic phase, wrapped
    for (size_t k = 0; k < (size_t) kBins; ++k)
        cph[k] = wrap (phaseRad[k] + 2.0 * pi * (double) k * L / N);

    c.phaseDeg.resize ((size_t) kBins);
    c.groupMs .resize ((size_t) kBins);
    for (size_t k = 0; k < (size_t) kBins; ++k)
        c.phaseDeg[k] = (float) (cph[k] * 180.0 / pi);

    // Unwrap the compensated phase, then central-difference → group delay (ms).
    std::vector<double> uw ((size_t) kBins);
    double off = 0.0, prev = cph[0];
    uw[0] = cph[0];
    for (size_t k = 1; k < (size_t) kBins; ++k)
    {
        const double d = cph[k] - prev;
        if      (d >  pi) off -= 2.0 * pi;
        else if (d < -pi) off += 2.0 * pi;
        prev  = cph[k];
        uw[k] = cph[k] + off;
    }

    const double df = m_sampleRate / N;
    for (int k = 0; k < kBins; ++k)
    {
        const int k0 = juce::jmax (k - 1, 0), k1 = juce::jmin (k + 1, kBins - 1);
        const double slope = (uw[(size_t) k1] - uw[(size_t) k0]) / (2.0 * pi * df * (k1 - k0));
        const auto K = (size_t) k;
        c.groupMs[K] = (float) (-slope * 1000.0);
    }
}

void LinearView::update()
{
    if (m_byLevel)
    {
        if (m_proc.driveFamilyGeneration() != m_familyGen)
        {
            m_familyGen = m_proc.driveFamilyGeneration();
            m_proc.getDriveFamily (m_family);
        }
        m_progress = m_proc.getSweepProgress();
        // The sweep stopped, or the family went off, elsewhere (the
        // Distortion tab's Measure takes the sweep back): Measure follows.
        if (m_measureActive && ! (m_proc.isSweepMeasuring() && m_proc.isDriveFamilyOn()))
        {
            if (! m_proc.isSweepMeasuring()) m_proc.setDriveFamilyOn (false);   // nor kept on, to be saved so
            m_measureActive = false;
            m_measureBtn.setToggleState (false, juce::dontSendNotification);
            if (onMeasureChanged) onMeasureChanged();
        }
        return;
    }
    int latency = 0;
    std::vector<float> phase[2];
    if (m_curves == CurvesOne)
    {
        m_proc.getMeasurement (m_meas);
        m_frames     = m_meas.frames;
        m_sampleRate = m_meas.sampleRate;
        m_n          = m_meas.fftSize;
        latency      = m_meas.latencySamples;
        m_latSamples = m_meas.latencySamples + m_meas.alignSamples;
        m_curve[0].magDb = m_meas.magDb;
        m_curve[0].coh   = m_meas.coh;
        phase[0]         = m_meas.phase;
    }
    else
    {
        m_proc.getStereoMeasurement (m_stMeas, m_curves == CurvesMS);
        m_frames     = m_stMeas.frames;
        m_sampleRate = m_stMeas.sampleRate;
        m_n          = m_stMeas.fftSize;
        latency      = m_stMeas.latencySamples;
        m_latSamples = m_stMeas.latencySamples + m_stMeas.alignSamples;
        for (int i = 0; i < 2; ++i)
        {
            m_curve[i].magDb = m_stMeas.magDb[i];
            m_curve[i].coh   = m_stMeas.coh[i];
            phase[i]         = m_stMeas.phase[i];
            m_xtalkDb[i]     = pns::analysis::medianCrosstalkDb (m_stMeas.xtalkDb[i].data(),
                                                                 m_n, m_sampleRate);
        }
    }
    if (m_sampleRate <= 0.0 || m_n <= 0) return;

    // Coherence from fewer than a few frames means nothing (one frame reads
    // exactly 1 in every bin): trust no bin until there are enough.
    if (m_frames < kMinTrustFrames)
        for (auto& c : m_curve) std::fill (c.coh.begin(), c.coh.end(), 0.0f);

    // The processor already removed alignSamples by delaying Pre, so `latency`
    // is only what is left; the plugin's delay is the sum.
    m_latMs = (float) (1000.0 * m_latSamples / m_sampleRate);

    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;
    for (int i = 0; i < nCurves; ++i)
        derivePhase (m_curve[i], phase[i], latency);
    syncStoreEnabled();
}

// Hairline cursor: hover to read values; click to lock/unlock. Live across
// both panels' width, from the level panel's top down.
bool LinearView::cursorInPlot (juce::Point<float> p) const
{
    const auto well = magPlotRectForTest();
    return p.x >= well.getX() && p.x <= well.getRight() && p.y >= panels().mag.getY();
}

void LinearView::mouseMove (const juce::MouseEvent& e)
{
    if (m_cursor.move (e.position, cursorInPlot (e.position))) repaint();
}

void LinearView::mouseExit (const juce::MouseEvent&)
{
    if (m_cursor.exit()) repaint();
}

void LinearView::mouseDown (const juce::MouseEvent& e)
{
    m_zoom.down (e.position, [this] (int i) { return panelPlotOf (i); });
    // The second press of a double-click is mouseDoubleClick's.
    if (e.getNumberOfClicks() < 2 && m_cursor.down (e.position, cursorInPlot (e.position))) repaint();
}

void LinearView::mouseDrag (const juce::MouseEvent& e)
{
    if (! m_zoom.drag (e.position)) return;
    if (m_zoom.started()) m_cursor.cancelDown();   // a drag, not a click
    repaint();
}

void LinearView::mouseUp (const juce::MouseEvent& e)
{
    const auto before = panelPlotOf (0);   // the cursor's x is the panels' shared frequency
    if (! m_zoom.up (e.position, [this] (int i) { return panelPlotOf (i); })) return;
    m_lockedX.keep (m_cursor.x, m_cursor.locked, before, panelPlotOf (0));
    repaint();
}

void LinearView::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    const auto before = panelPlotOf (0);
    if (! m_zoom.wheel (e.position, w, [this] (int i) { return panelPlotOf (i); })) return;
    m_lockedX.keep (m_cursor.x, m_cursor.locked, before, panelPlotOf (0));
    repaint();
}

// Back to the full range: the frequency on both panels, the level on this one.
void LinearView::mouseDoubleClick (const juce::MouseEvent& e)
{
    m_cursor.cancelDown();   // its first press was no click: the lock stays as it was
    const auto before = panelPlotOf (0);
    if (m_zoom.doubleClick (e.position, [this] (int i) { return panelPlotOf (i); }))
        m_lockedX.keep (m_cursor.x, m_cursor.locked, before, panelPlotOf (0));
    repaint();
}

void LinearView::drawPanel (juce::Graphics& g, juce::Rectangle<float> r, const char* title,
                            Quantity q, float vMin, float vMax) const
{
    const int panel = q == QMag ? 0 : 1;
    const auto p = panelPlot (r, vMin, vMax, panel);
    if (! p.isValid()) return;
    p.drawWell (g);

    {   // "PLAIN|technical" — plain name first, engineering term after it
        const juce::String t (title);
        p.drawTitle (g, t.upToFirstOccurrenceOf ("|", false, false), t.fromFirstOccurrenceOf ("|", false, false));
    }

    // Level lines on the panel's own round step; the octave-ish frequency set.
    // Zoomed (#57), the plot's own ticks for the range shown.
    std::vector<pns::plot::Tick> yTicks = p.yAxis().clamp ? levelTicks (q, vMin, vMax, p.rect().getHeight())
                                                           : pns::plot::linearTicks (p.yAxis(), 6), xTicks;
    if (p.xAxis().clamp)
        for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
            xTicks.push_back ({ f, (f >= 1000.0) ? juce::String (f / 1000.0, 0) + "k" : juce::String ((int) f) });
    else
        xTicks = pns::plot::frequencyTicks (p.xAxis(), p.rect().getWidth(), 36.0f);
    p.drawYGrid (g, yTicks);
    p.drawXGrid (g, xTicks);
    if (m_byLevel)
    {
        drawFamily (g, p);
        m_zoom.drawBand (g, (size_t) panel, p);
        p.drawLegend (g, levelLegend());
        return;
    }

    // Up to 32k bins onto a few hundred pixels: one point per pixel column.
    // Level and group delay average the bins in the column (a light smoothing
    // where bins crowd, at the top); phase takes the column's first bin, since
    // an average across the ±180° wrap would draw a false midpoint. With `coh`,
    // columns whose mean coherence is under 0.5 (noise, not the plugin) break
    // the path, so only the trustworthy part is drawn bright.
    const double top = topHz();
    auto buildPath = [&] (const std::vector<float>& v, int N, const std::vector<float>* coh,
                          double rate, float width) -> juce::Path
    {
        if (rate <= 0.0 || N <= 0 || v.size() < 2) return {};
        // Bins 1.. up to the top frequency; the plot skips those under 20 Hz.
        int count = 1;
        while (count < (int) v.size() && (double) count * rate / N <= top) ++count;
        return pns::plot::curvePath (p, count,
            [&] (int k) { return k == 0 ? 0.0 : (double) k * rate / N; },
            [&] (int k) { return (double) v[(size_t) k]; },
            [&] (int k) { return (coh != nullptr && (size_t) k < coh->size()) ? (double) (*coh)[(size_t) k] : 1.0; },
            q == QPhase ? pns::plot::Reduce::First : pns::plot::Reduce::Mean,
            coh != nullptr ? 0.5 : -1.0, width);
    };
    auto pick = [q] (const Curve& c) -> const std::vector<float>&
    {
        if (q == QMag)   return c.magDb;
        if (q == QPhase) return c.phaseDeg;
        return                  c.groupMs;
    };
    const char* qKey = q == QMag ? "mag" : q == QPhase ? "phase" : "group";
    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;

    // The stored curves first, dashed, each slot in its own pattern; then the
    // live curves over them.
    auto& cache = m_refPaths[(size_t) q];
    auto same = [] (const pns::plot::Axis& a, const pns::plot::Axis& b)
    { return a.lo == b.lo && a.hi == b.hi && a.clamp == b.clamp && a.scale == b.scale; };
    if (cache.rev != m_slots.revision() || cache.rect != p.rect() || cache.curves != m_curves
        || ! same (cache.x, p.xAxis()) || ! same (cache.y, p.yAxis()) || cache.top != top)
    {
        cache = {};
        cache.rev = m_slots.revision(); cache.rect = p.rect(); cache.curves = m_curves;
        cache.top = top; cache.x = p.xAxis(); cache.y = p.yAxis();
        int slot = 0;
        for (const auto& ref : m_slots.slots())
        {
            const int dash = slot++;
            if (! shown (ref)) continue;
            const int    N  = (int) ref.settings.getWithDefault ("fftSize", 0);
            const double sr = (double) ref.settings.getWithDefault ("sampleRate", 0.0);
            for (int i = 0; i < nCurves; ++i)
            {
                const juce::String k (i);
                const auto* v   = ref.get (qKey + k);
                const auto* coh = ref.get ("coh" + k);
                if (v == nullptr || (coh != nullptr && coh->size() != v->size())) continue;
                cache.paths.push_back ({ buildPath (*v, N, coh, sr, m_style.referenceStroke), i, dash });
            }
        }
    }
    {
        // Stored and live curves inside the rounded well, corners too (#153).
        juce::Graphics::ScopedSaveState inWell (g);
        p.clipToWell (g);
        for (const auto& e : cache.paths)
            p.strokeReference (g, e.path, storedColour (e.curve), m_slots.dashOf (e.dash));

        // Live curves: all of it faint, then the coherent part (coherence >= 0.5)
        // bright over it, so a stretch the noise drowns is visibly untrustworthy.
        if (m_frames > 0)
            for (int i = nCurves - 1; i >= 0; --i)
            {
                const auto& v = pick (m_curve[i]);
                p.strokeLine (g, buildPath (v, m_n, nullptr, m_sampleRate, 1.0f), curveColour (i).withAlpha (0.3f), 1.0f, false);
                p.strokeLine (g, buildPath (v, m_n, &m_curve[i].coh, m_sampleRate, 1.5f), curveColour (i), 1.5f, m_style.glow);
            }
    }

    m_zoom.drawBand (g, (size_t) panel, p);
    if (q == QMag) p.drawLegend (g, legend());
}

// The panel's round step, doubled until the labels have room (the phase
// panel is short at the smallest window).
std::vector<pns::plot::Tick> LinearView::levelTicks (Quantity q, float vMin, float vMax, float wellH)
{
    // Only steps that divide the range, so both ends keep their labels.
    const float base = q == QMag ? kMagStep : kPhaseStep, range = vMax - vMin;
    float step = base;
    for (int m = 1; step < range && wellH * step / range < kMinTickGap; ++m)
    {
        step = base * (float) (m + 1);
        while (step < range && std::fmod (range, step) > 0.01f) step += base;
    }
    std::vector<pns::plot::Tick> ticks;
    for (float v = vMax; v >= vMin - 0.01f; v -= step)
        ticks.push_back ({ v, juce::String (juce::roundToInt (v)) });
    return ticks;
}

std::vector<pns::plot::LegendItem> LinearView::legend() const
{
    if (m_byLevel) return levelLegend();
    std::vector<pns::plot::LegendItem> items;
    if (m_frames > 0)
    {
        if (m_curves == CurvesOne) items.push_back ({ kPostName, curveColour (0) });
        else for (int i = 0; i < 2; ++i) items.push_back ({ curveName (i), curveColour (i) });
    }
    // Each stored curve this mode shows, in its slot's pattern: in the
    // reference colour, or with two curves in the legend's own (the live
    // entries say which colour is which curve).
    int slot = 0;
    for (const auto& ref : m_slots.slots())
    {
        const int dash = slot++;
        if (shown (ref) && ref.get ("mag0") != nullptr)   // a curve this tab can draw
            items.push_back ({ ref.name, m_curves == CurvesOne ? m_style.reference : m_style.legendText, true, dash });
    }
    return items;
}

// One stored curve in the reference colour; two each in their live curve's
// colour (dashed, so never mistaken for it), so L stays told from R.
juce::Colour LinearView::storedColour (int i) const
{
    return m_curves == CurvesOne ? m_style.reference : curveColour (i);
}

// The note left of the controls: the plugin's delay, which the phase has
// lined up; nothing before a measurement, or with no delay to line up.
juce::String LinearView::delayNote() const
{
    if (m_byLevel || m_frames == 0 || m_latSamples == 0) return {};
    return "Plugin delay " + juce::String (m_latSamples) + " samples (" + juce::String (m_latMs, 2) + " ms), lined up";
}

// Two curves: how much of each leaks into the other, both ways.
juce::String LinearView::crosstalkNote() const
{
    if (m_byLevel || m_frames == 0 || m_curves == CurvesOne) return {};
    const juce::String a = curveName (0), b = curveName (1);
    auto xt = [] (float db) { return db <= -119.0f ? juce::String ("---") : juce::String (juce::roundToInt (db)) + " dB"; };
    return "Crosstalk  " + a + " > " + b + " " + xt (m_xtalkDb[0]) + "   " + b + " > " + a + " " + xt (m_xtalkDb[1]);
}

juce::String LinearView::wellMessage() const
{
    if (m_byLevel)
        return m_measureActive || m_family.validCount() > 0
             ? juce::String()
             : juce::String (PnsNames::kPressMeasure) + " - Pre plays a sweep at each drive level in turn, and each level's curve is drawn";
    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;
    if (nCurves == 2 && m_proc.isStereoMeasureBlocked()) return kMonoBusText;
    if (m_frames > 0) return {};
    return nCurves == 2 ? juce::String (PnsNames::kPressMeasure) + " - Pre plays separate noise on L and R to map both curves"
                        : juce::String (PnsNames::kPressMeasure) + " - Pre plays noise through your plugin to map its EQ curve";
}

// The readout at the cursor's frequency: level, phase and delay, per curve.
// The bin nearest f, and the bins between fLo and fHi (the cursor's pixel
// column, as the line drawn there averages them).
LinearView::CursorBins LinearView::cursorBins (double f, double fLo, double fHi) const
{
    const int last = (int) m_curve[0].magDb.size() - 1;
    auto bin = [&] (double hz) { return (size_t) juce::jlimit (1, last, (int) std::lround (hz * m_n / m_sampleRate)); };
    return { bin (f), bin (juce::jmin (fLo, f)), bin (juce::jmax (fHi, f)) };
}

juce::StringArray LinearView::readoutRows (double f, double fLo, double fHi) const
{
    if (m_byLevel) return levelReadout (f);
    if (m_frames == 0 || m_sampleRate <= 0.0 || m_curve[0].magDb.size() < 2) return {};
    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;
    const auto cb = cursorBins (f, fLo, fHi);
    const auto k  = cb.k;
    auto both = [&] (Quantity q, int dec, const juce::String& unit)
    {
        juce::String s;
        for (int c = 0; c < nCurves; ++c)
        {
            const auto& v = q == QMag ? m_curve[c].magDb : q == QPhase ? m_curve[c].phaseDeg : m_curve[c].groupMs;
            s << (c > 0 ? " / " : "");
            // Only what the curve draws bright: a bin under the coherence
            // floor (noise, or no reading yet) has no value to give.
            if (! trusted (c, k, cb.lo, cb.hi)) { s << "---"; continue; }
            const float x = v[k];
            s << (dec < 0 ? juce::String (juce::roundToInt (x)) : juce::String (x, dec));
        }
        return s + unit;
    };
    const juce::String fStr = (f >= 1000.0) ? juce::String (f / 1000.0, 2) + " kHz" : juce::String ((int) f) + " Hz";
    juce::StringArray rows;
    rows.add (fStr + (nCurves == 2 ? "  (" + curveName (0) + " / " + curveName (1) + ")" : juce::String()));
    rows.add ("level " + both (QMag,    1, " dB"));
    rows.add ("phase " + both (QPhase, -1, juce::String::fromUTF8 ("\xc2\xb0")));
    rows.add ("delay " + both (QGroup,  2, " ms"));
    return rows;
}

juce::Rectangle<float> LinearView::magPlotRectForTest() const
{
    return panelPlot (panels().mag, kMagLo, kMagHi, 0).rect();
}

juce::Rectangle<float> LinearView::phasePlotRectForTest() const
{
    return panelPlot (panels().phase, kPhaseLo, kPhaseHi, 1).rect();
}

void LinearView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    const auto pn = panels();
    drawPanel (g, pn.mag,   m_byLevel ? "Level change at each drive level|magnitude, dB" : "Level change|magnitude, dB",
               QMag, kMagLo, kMagHi);
    drawPanel (g, pn.phase, "Phase shift|degrees",        QPhase, kPhaseLo, kPhaseHi);

    // The delay note, left of the controls.
    if (const auto note = delayNote(); note.isNotEmpty())
    {
        auto row = titleRow();
        const float right = (float) m_sizeBtn[0].getX() - (float) kGroupGap;
        g.setFont (m_style.legendFont);
        g.setColour (m_style.legendText);
        g.drawFittedText (note, row.withRight (juce::jmax (row.getX(), right)).toNearestInt(),
                          juce::Justification::centredLeft, 1, 0.9f);
    }
    // Two curves: the crosstalk at the right of the level panel's title row.
    if (const auto xt = crosstalkNote(); xt.isNotEmpty())
    {
        const auto magP = panelPlot (pn.mag, kMagLo, kMagHi, 0);
        g.setFont (m_style.legendFont);
        g.setColour (m_style.legendText);
        g.drawText (xt, juce::Rectangle<float> (magP.rect().getX(), pn.mag.getY(), magP.rect().getWidth(), kPanelTitleH - 2.0f),
                    juce::Justification::centredRight, true);
    }

    // Cursor: a hairline down both panels, a dot on each curve, the readout box.
    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;
    const auto magP = panelPlot (pn.mag, kMagLo, kMagHi, 0);
    if (m_byLevel)
    {
        // How many levels, named left of their buttons; the sweep's status
        // at the well's bottom left, its progress along the bottom.
        g.setFont (m_style.legendFont);
        g.setColour (m_style.legendText);
        const auto row = titleRow();
        g.drawText ("Levels", juce::Rectangle<float> (row.getX(), row.getY(), (float) m_countBtn[0].getX() - 6.0f - row.getX(), row.getHeight()),
                    juce::Justification::centredRight, true);
        if (const auto st = levelStatus(); st.isNotEmpty() && magP.isValid())
            g.drawFittedText (st, magP.rect().reduced (10.0f, 8.0f).toNearestInt(), juce::Justification::bottomLeft, 2);
        if (m_measureActive && m_proc.isSweepRunning() && magP.isValid())
        {
            juce::Graphics::ScopedSaveState clip (g);
            magP.clipToWell (g);
            int playing = 0;   // the bar in the colour of the level being played
            for (int i = 0; i < (int) m_family.curves.size(); ++i)
                if (std::abs (m_family.curves[(size_t) i].levelDb - m_proc.getDriveNextLevelDb()) < 0.01f) playing = i;
            g.setColour (levelColour (playing));
            g.fillRect (magP.rect().getX(), magP.rect().getBottom() - 2.0f, magP.rect().getWidth() * m_progress, 2.0f);
        }
        if (m_cursor.x >= 0.0f && wellMessage().isEmpty()) drawLevelCursor (g, magP);
    }
    else if (m_cursor.x >= 0.0f && wellMessage().isEmpty())   // a message has the well to itself
    {
        const float cx = juce::jlimit (magP.rect().getX(), magP.rect().getRight(), m_cursor.x);
        const double f = magP.xValueAt (cx), fLo = magP.xValueAt (cx - 0.5f), fHi = magP.xValueAt (cx + 0.5f);
        if (const auto rows = readoutRows (f, fLo, fHi); rows.size() > 0)
        {
            const auto cb = cursorBins (f, fLo, fHi);
            const auto k  = cb.k;
            struct P { juce::Rectangle<float> r; float lo, hi; Quantity q; int panel; };
            for (const auto& pp : { P { pn.mag, kMagLo, kMagHi, QMag, 0 }, P { pn.phase, kPhaseLo, kPhaseHi, QPhase, 1 } })
            {
                const auto plot = panelPlot (pp.r, pp.lo, pp.hi, pp.panel);
                const auto& ya = plot.yAxis();   // zoomed, the range shown
                std::vector<pns::plot::Plot::CursorDot> dots;
                for (int c = 0; c < nCurves; ++c)
                {
                    const auto& v = pp.q == QMag ? m_curve[c].magDb : m_curve[c].phaseDeg;
                    if (trusted (c, k, cb.lo, cb.hi) && k < v.size())   // on the line drawn: clamped to the panel as the curve is
                    {
                        const float y = plot.y (juce::jlimit (juce::jmin (ya.lo, ya.hi), juce::jmax (ya.lo, ya.hi), (double) v[k]));
                        dots.push_back ({ plot.yInWell (y, pns::plot::Plot::kCursorDot), curveColour (c) });   // whole, inside (#153)
                    }
                }
                plot.drawCursorLine (g, cx, dots);
            }
            float w = 0.0f;
            for (const auto& row : rows)
            {
                juce::GlyphArrangement ga;
                ga.addLineOfText (m_style.cursorFont, row, 0.0f, 0.0f);
                w = juce::jmax (w, ga.getBoundingBox (0, -1, true).getWidth());
            }
            magP.drawCursorBox (g, cx, magP.rect().getY() + 28.0f, std::ceil (w) + 18.0f, rows, m_cursor.locked, magP.rect().getRight());
        }
    }

    if (const auto msg = wellMessage(); msg.isNotEmpty())
    {
        g.setFont (m_style.messageFont);
        g.setColour (! m_byLevel && m_proc.isStereoMeasureBlocked() && nCurves == 2 ? m_style.warn : m_style.legendText);
        g.drawFittedText (msg, magP.rect().reduced (20.0f).toNearestInt(), juce::Justification::centred, 3);
    }
}

PnsTheme::Summary LinearView::summary() const
{
    if (m_byLevel) return levelSummary();
    if (m_curves != CurvesOne && m_proc.isStereoMeasureBlocked())
    {
        PnsTheme::Summary s { kMonoBusText };
        s.warn = true;
        return s;
    }
    if (m_frames == 0)
        return { "Press Measure  -  Pre plays noise through your plugin to map its EQ curve." };

    const double sr = m_sampleRate, top = topHz();
    const int    N  = m_n;

    // Biggest boost and cut of one curve over the band it can be trusted in.
    struct Ext { float hiV = -1.0e9f, loV = 1.0e9f; double hiF = 0.0, loF = 0.0; };
    auto extremes = [&] (const Curve& c)
    {
        Ext e;
        for (size_t k = 1; k < c.magDb.size() && k < c.coh.size(); ++k)
        {
            const double f = (double) k * sr / N;
            if (f < 30.0 || f > top || c.coh[k] < kJudgeCoh) continue;
            const float v = c.magDb[(size_t) k];
            if (v > e.hiV) { e.hiV = v; e.hiF = f; }
            if (v < e.loV) { e.loV = v; e.loF = f; }
        }
        return e;
    };
    auto describe = [] (const Ext& e)
    {
        juce::StringArray parts;
        if (e.hiV >=  0.5f) parts.add ("boosts up to " + juce::String (e.hiV, 1) + " dB near " + PnsTheme::fmtHz (e.hiF));
        if (e.loV <= -0.5f) parts.add ("cuts up to "   + juce::String (-e.loV, 1) + " dB near " + PnsTheme::fmtHz (e.loF));
        return parts.isEmpty() ? juce::String ("flat  -  within 0.5 dB everywhere") : parts.joinIntoString (",  ");
    };

    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;
    Ext ext[2];
    juce::String s;
    float best = 0.0f;
    int nTrusted = 0;
    for (int i = 0; i < nCurves; ++i)
    {
        ext[i] = extremes (m_curve[i]);
        if (judged (m_curve[i])) ++nTrusted;   // as Store's gate: extremes found a bin
    }
    // Nothing trusted yet: still settling. One curve trusted and the other
    // not after a while: that one has no signal of its own to measure.
    if (nTrusted == 0 && nCurves == 2 && m_frames >= kSettleFrames)
        return { "Neither curve can be measured yet: L and R must carry separate signals. Keep Measure on and playback running." };
    if (nTrusted == 0 || (nTrusted < nCurves && m_frames < kSettleFrames))
        return { "Measuring... keep playback running." };
    for (int i = 0; i < nCurves; ++i)
    {
        if (ext[i].hiV < ext[i].loV)
        {
            s << (i > 0 ? "  -  " : "") << curveName (i)
              << " can't be measured: no signal of its own reaches it, or its output is silent";
            continue;
        }
        if (nCurves == 2) s << (i > 0 ? "  -  " : "") << curveName (i) << " " << describe (ext[i]);
        else              s = describe (ext[i]);
        for (float v : { ext[i].hiV, ext[i].loV })
            if (std::abs (v) > std::abs (best)) best = v;
    }
    s = s.substring (0, 1).toUpperCase() + s.substring (1);
    if (m_latSamples != 0)
        s << "  -  delays audio by " << m_latSamples << " samples";
    const bool boost = best >= 0.0f;
    return { s, false, boost ? "Biggest boost" : "Biggest cut",
             (best >= 0.0f ? "+" : "") + juce::String (best, 1), "dB" };
}

//==============================================================================
pns::exporting::Table LinearView::exportTable() const
{
    if (m_byLevel) return levelTable();
    pns::exporting::Table t;
    const int nCurves = m_curves == CurvesOne ? 1 : 2;
    t.settings = { { "FFT size", juce::String (m_n) },
                   { "Sample rate (Hz)", juce::String (m_sampleRate, 0) },
                   { "Frames", juce::String (m_frames) },
                   { "Curves", m_curves == CurvesOne ? "One" : m_curves == CurvesLR ? "L / R" : "Mid / Side" },
                   { "Coherence trusted from", juce::String (kTrustCoh, 2) } };
    t.xName = "Frequency (Hz)";
    auto add = [&] (const juce::String& name, double sr, int n,
                    const std::vector<float>* mag, const std::vector<float>* ph, const std::vector<float>* coh)
    {
        if (sr <= 0.0 || n <= 0 || mag == nullptr) return;
        const double top = juce::jmin (20000.0, 0.45 * sr, m_sampleRate > 0.0 ? topHz() : 20000.0);   // drawn to the live curve's top
        std::vector<double> xs, m, p, c;
        for (size_t k = 1; k < mag->size(); ++k)
        {
            const double f = (double) k * sr / n;
            if (f < 20.0) continue;
            if (f > top) break;
            xs.push_back (f);
            m.push_back ((*mag)[k]);
            p.push_back (ph  != nullptr && k < ph->size()  ? (double) (*ph)[k]  : std::numeric_limits<double>::quiet_NaN());
            c.push_back (coh != nullptr && k < coh->size() ? (double) (*coh)[k] : std::numeric_limits<double>::quiet_NaN());
        }
        const juce::String tag = name.isEmpty() ? juce::String() : name + " ";
        t.addOn (tag + "level (dB)", xs, m);
        t.addOn (tag + "phase (deg)", xs, p);
        t.addOn (tag + "coherence", xs, c);
    };
    if (m_frames > 0)
        for (int i = 0; i < nCurves; ++i)
        {
            const auto& c = m_curve[i];
            add (nCurves == 1 ? juce::String (kPostName) : juce::String (kPostName) + " " + curveName (i),
                 m_sampleRate, m_n, &c.magDb, &c.phaseDeg, &c.coh);
        }
    for (const auto& ref : m_slots.slots())
    {
        if (! shown (ref)) continue;
        const double sr = ref.settings.getWithDefault ("sampleRate", 0.0);
        const int n = ref.settings.getWithDefault ("fftSize", 0);
        for (int i = 0; i < nCurves; ++i)
            add (nCurves == 1 ? ref.name : ref.name + " " + curveName (i), sr, n,
                 ref.get ("mag" + juce::String (i)), ref.get ("phase" + juce::String (i)), ref.get ("coh" + juce::String (i)));
    }
    return t;
}

//==============================================================================
// By level (kevin-jenkins/biltroy-bench-backlog#62): the response at several
// drive levels, from the engine's family (PnsDriveFamily.h).
//==============================================================================
void LinearView::runLevels (bool on)
{
    // Each Measure starts the curves over; off keeps them to read.
    if (on)
    {
        m_proc.setDriveFamilyOn (true);
        m_proc.clearDriveFamily();
        m_proc.setSweepMeasuring (true);
    }
    else
    {
        m_proc.setSweepMeasuring (false);
        m_proc.setDriveFamilyOn (false);
    }
}

int LinearView::levelCount() const { return (int) m_proc.getDriveLevels().size(); }

float LinearView::loudestDb() const
{
    const auto l = m_proc.getDriveLevels();
    return l.empty() ? pns::drive::defaultLevels().back() : l.back();
}

// The mean step: the knob's value for a set it didn't make.
float LinearView::levelStepDb() const
{
    const auto l = m_proc.getDriveLevels();
    return l.size() < 2 ? kStepMinDb : (l.back() - l.front()) / (float) (l.size() - 1);
}

std::vector<float> LinearView::spreadLevels (int count, float topDb, float stepDb)
{
    count  = juce::jlimit (pns::drive::kMinLevels, pns::drive::kMaxLevels, count);
    topDb  = juce::jlimit (kTopMinDb, kTopMaxDb, topDb);
    // Closed up to fit above the lowest, onto the knob's half-dB grid (so the
    // knob shows what is used); never under kStepMinDb, since the loudest is
    // kTopMinDb at least.
    stepDb = juce::jmin (juce::jlimit (kStepMinDb, kStepMaxDb, stepDb),
                         std::floor ((topDb - pns::drive::kLowestDb) / (float) (count - 1) / kStepGridDb) * kStepGridDb);
    std::vector<float> v;
    for (int i = count - 1; i >= 0; --i)
        v.push_back (juce::jmax (pns::drive::kLowestDb, topDb - (float) i * stepDb));
    return v;
}

void LinearView::setLevels (int count, float topDb, float stepDb)
{
    m_stepWant = juce::jlimit (kStepMinDb, kStepMaxDb, stepDb);
    const auto v = spreadLevels (count, topDb, stepDb);
    if (v == m_proc.getDriveLevels() || ! m_proc.setDriveLevels (v)) { syncLevelControls(); return; }
    syncLevelControls();
    if (onLevelsChanged) onLevelsChanged();
    repaint();
}

// The palette's level ramp, quietest first: the ends always (the quietest
// and the loudest), the steps between them spread over the rest.
juce::Colour LinearView::levelColour (int i) const
{
    const int n = m_family.curves.empty() ? levelCount() : (int) m_family.curves.size();
    const int last = (int) m_style.levels.size() - 1;
    const int k = n <= 1 ? last : juce::roundToInt ((double) i * last / (n - 1));
    return m_style.levels[(size_t) juce::jlimit (0, last, k)];
}

juce::String LinearView::levelName (float db)
{
    const bool whole = std::abs (db - std::round (db)) < 0.05f;
    return (whole ? juce::String (juce::roundToInt (db)) : juce::String (db, 1)) + " dBFS";
}

bool LinearView::levelRead (int curve, size_t k) const
{
    if (curve < 0 || curve >= (int) m_family.curves.size()) return false;
    const auto& c = m_family.curves[(size_t) curve];
    return c.valid && c.heard && k < c.ok.size() && k < c.gainDb.size() && c.ok[k] != 0;
}

double LinearView::levelTopHz() const
{
    return m_family.sampleRate > 0.0 ? juce::jmin (20000.0, 0.45 * m_family.sampleRate) : 20000.0;
}

juce::String LinearView::levelStatus() const
{
    juce::String s;
    const int n = (int) m_family.curves.size(), got = m_family.validCount();
    if (m_measureActive)
        s = m_proc.isSweepRunning()
          ? "Playing " + levelName (m_proc.getDriveNextLevelDb()) + "  " + juce::String (juce::roundToInt (m_progress * 100.0f)) + "%"
          : juce::String ("Waiting for Pre to play the sweep");
    if (m_measureActive || (got > 0 && got < n))
        s << (s.isEmpty() ? "" : "  -  ") << got << " of " << n << " levels read";
    juce::StringArray quiet;
    for (const auto& c : m_family.curves)
        if (c.valid && ! c.heard) quiet.add (levelName (c.levelDb));
    if (! quiet.isEmpty())
        s << (s.isEmpty() ? "" : "\n") << "Nothing heard at " << quiet.joinIntoString (", ")
          << ": a gate shut, or Post isn't after your plugin";
    return s;
}

std::vector<pns::plot::LegendItem> LinearView::levelLegend() const
{
    std::vector<pns::plot::LegendItem> items;
    if (m_family.curves.empty())
    {
        const auto l = m_proc.getDriveLevels();
        for (int i = 0; i < (int) l.size(); ++i) items.push_back ({ levelName (l[(size_t) i]), levelColour (i) });
        return items;
    }
    for (int i = 0; i < (int) m_family.curves.size(); ++i)
        items.push_back ({ levelName (m_family.curves[(size_t) i].levelDb), levelColour (i) });
    return items;
}

size_t LinearView::levelPoint (double hz) const
{
    const auto& f = m_family.freqHz;
    if (f.empty()) return 0;
    const auto it = std::lower_bound (f.begin(), f.end(), hz);
    if (it == f.begin()) return 0;
    if (it == f.end()) return f.size() - 1;
    const auto k = (size_t) (it - f.begin());
    return std::log (*it / hz) < std::log (hz / f[k - 1]) ? k : k - 1;   // nearest on the log axis
}

juce::StringArray LinearView::levelReadout (double hz) const
{
    if (m_family.validCount() == 0 || m_family.freqHz.empty()) return {};
    const auto k = levelPoint (hz);
    const double f = m_family.freqHz[k];
    juce::StringArray rows;
    rows.add (f >= 1000.0 ? juce::String (f / 1000.0, 2) + " kHz" : juce::String ((int) f) + " Hz");
    for (int i = (int) m_family.curves.size() - 1; i >= 0; --i)   // loudest first, as it lies on top
        rows.add (levelName (m_family.curves[(size_t) i].levelDb) + "  "
                  + (levelRead (i, k) ? juce::String (m_family.curves[(size_t) i].gainDb[k], 1) + " dB" : juce::String ("---")));
    return rows;
}

// Each read level's curve, quietest first so the loudest lies on top; a
// point the engine couldn't read (under the floor, nothing heard) breaks it.
void LinearView::drawFamily (juce::Graphics& g, const pns::plot::Plot& p) const
{
    const auto& fr = m_family.freqHz;
    const double top = levelTopHz();
    int count = 0;
    while (count < (int) fr.size() && fr[(size_t) count] <= top) ++count;
    // Inside the rounded well, corners too, a curve on an axis's end whole (#153).
    juce::Graphics::ScopedSaveState inWell (g);
    p.clipToWell (g);
    for (int i = 0; i < (int) m_family.curves.size(); ++i)
    {
        const auto& c = m_family.curves[(size_t) i];
        if (! c.valid || ! c.heard || c.gainDb.size() != fr.size() || c.ok.size() != fr.size()) continue;
        const auto path = pns::plot::curvePath (p, count,
            [&] (int k) { return fr[(size_t) k]; },
            [&] (int k) { return (double) c.gainDb[(size_t) k]; },
            [&] (int k) { return c.ok[(size_t) k] != 0 ? 1.0 : 0.0; },
            pns::plot::Reduce::Mean, 0.5, 1.5f);
        p.strokeLine (g, path, levelColour (i), 1.5f, false);
    }
}

void LinearView::drawLevelCursor (juce::Graphics& g, const pns::plot::Plot& p) const
{
    if (! p.isValid()) return;
    const float cx = juce::jlimit (p.rect().getX(), p.rect().getRight(), m_cursor.x);
    const double f = p.xValueAt (cx);
    const auto rows = levelReadout (f);
    if (rows.isEmpty()) return;
    const auto k = levelPoint (f);
    const auto& ya = p.yAxis();
    std::vector<pns::plot::Plot::CursorDot> dots;
    for (int i = 0; i < (int) m_family.curves.size(); ++i)
        if (levelRead (i, k))
            dots.push_back ({ p.yInWell (p.y (juce::jlimit (juce::jmin (ya.lo, ya.hi), juce::jmax (ya.lo, ya.hi),
                                                            (double) m_family.curves[(size_t) i].gainDb[k])),
                                         pns::plot::Plot::kCursorDot), levelColour (i) });   // whole, inside (#153)
    p.drawCursorLine (g, cx, dots);
    float w = 0.0f;
    for (const auto& row : rows)
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (m_style.cursorFont, row, 0.0f, 0.0f);
        w = juce::jmax (w, ga.getBoundingBox (0, -1, true).getWidth());
    }
    p.drawCursorBox (g, cx, p.rect().getY() + 28.0f, std::ceil (w) + 18.0f, rows, m_cursor.locked, p.rect().getRight());
}

// The headline: how far apart the read curves are, where they are apart
// most. One curve, or the same at every level, is a linear tone.
PnsTheme::Summary LinearView::levelSummary() const
{
    const int n = (int) m_family.curves.size(), got = m_family.validCount();
    if (got == 0)
        return { m_measureActive ? "Measuring: Pre plays a sweep at each drive level in turn, and a curve shows as each is read."
                                 : "Press Measure  -  Pre plays a sweep at each drive level to show whether your plugin's tone changes with level." };
    std::vector<int> heard;
    for (int i = 0; i < n; ++i)
        if (m_family.curves[(size_t) i].valid && m_family.curves[(size_t) i].heard) heard.push_back (i);
    const juce::String left = got < n ? "  -  " + juce::String (got) + " of " + juce::String (n) + " levels read" : juce::String();
    if (heard.empty())
        return { "Nothing heard at any level read: a gate shut, or Post isn't after your plugin" + left, true };
    if (heard.size() == 1)
        return { "Read at " + levelName (m_family.curves[(size_t) heard[0]].levelDb) + left };

    // A level-only change (a compressor's gain) is not a change of tone: each
    // curve is lined up on the quietest read by the median of their
    // difference, 30 Hz to the top. The tone's spread is what is left apart
    // at any point two or more read; the level's, how far the line-ups differ.
    const double top = levelTopHz();
    auto inBand = [&] (size_t k) { const double f = m_family.freqHz[k]; return f >= 30.0 && f <= top; };
    const int ref = heard.front();
    std::vector<float> offset (heard.size(), 0.0f);
    for (size_t h = 1; h < heard.size(); ++h)
    {
        std::vector<float> d;
        for (size_t k = 0; k < m_family.freqHz.size(); ++k)
            if (inBand (k) && levelRead (ref, k) && levelRead (heard[h], k))
                d.push_back (m_family.curves[(size_t) heard[h]].gainDb[k] - m_family.curves[(size_t) ref].gainDb[k]);
        if (d.empty()) continue;   // no point in common: nothing to line up by
        std::nth_element (d.begin(), d.begin() + (std::ptrdiff_t) (d.size() / 2), d.end());
        offset[h] = d[d.size() / 2];
    }
    double tone = 0.0, at = 0.0;
    for (size_t k = 0; k < m_family.freqHz.size(); ++k)
    {
        if (! inBand (k)) continue;
        float lo = 1.0e9f, hi = -1.0e9f;
        int read = 0;
        for (size_t h = 0; h < heard.size(); ++h)
            if (levelRead (heard[h], k))
            {
                const float v = m_family.curves[(size_t) heard[h]].gainDb[k] - offset[h];
                lo = juce::jmin (lo, v); hi = juce::jmax (hi, v); ++read;
            }
        if (read >= 2 && hi - lo > tone) { tone = hi - lo; at = m_family.freqHz[k]; }
    }
    const auto [oLo, oHi] = std::minmax_element (offset.begin(), offset.end());
    const double level = (double) (*oHi - *oLo);
    const auto db = [] (double v) { return juce::String (v, 1) + " dB"; };
    if (tone < 0.5 && level < 0.5)
        return { "The same curve at every level read, within 0.5 dB: the tone doesn't change with level" + left,
                 false, "Tone spread", juce::String (tone, 1), "dB" };
    if (tone < 0.5)
        return { "The same tone at every level read: only the overall level changes, by up to " + db (level)
                 + ", as a compressor's does" + left, false, "Level change", juce::String (level, 1), "dB" };
    return { "The tone changes with level: the curves' shapes differ by up to " + db (tone) + " near " + PnsTheme::fmtHz (at)
             + (level >= 0.5 ? ", and the overall level by " + db (level) : juce::String()) + left,
             false, "Tone spread", juce::String (tone, 1), "dB" };
}

// #58: Frequency, then each read level's level change (blank where unread).
pns::exporting::Table LinearView::levelTable() const
{
    pns::exporting::Table t;
    juce::StringArray levels;
    for (const auto& c : m_family.curves) levels.add (levelName (c.levelDb));
    t.settings = { { "Curves", "By level" },
                   { "Sample rate (Hz)", juce::String (m_family.sampleRate, 0) },
                   { "Levels", levels.joinIntoString (", ") } };
    t.xName = "Frequency (Hz)";
    const double top = levelTopHz();
    for (int i = 0; i < (int) m_family.curves.size(); ++i)
    {
        const auto& c = m_family.curves[(size_t) i];
        if (! c.valid || ! c.heard) continue;
        std::vector<double> xs, vs;
        for (size_t k = 0; k < m_family.freqHz.size(); ++k)
        {
            const double f = m_family.freqHz[k];
            if (f < 20.0 || f > top) continue;
            xs.push_back (f);
            vs.push_back (levelRead (i, k) ? (double) c.gainDb[k] : std::numeric_limits<double>::quiet_NaN());
        }
        t.addOn (levelName (c.levelDb) + " level (dB)", xs, vs);
    }
    return t;
}
