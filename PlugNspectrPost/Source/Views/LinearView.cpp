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
LinearView::LinearView (PlugNspectrPostProcessor& p) : m_proc (p)
{
    m_measureBtn.setClickingTogglesState (true);
    m_measureBtn.getProperties().set ("armed", true);
    m_measureBtn.onClick = [this]
    {
        m_measureActive = m_measureBtn.getToggleState();
        if (m_measureActive) { m_proc.resetMeasurement(); m_proc.resetStereoMeasurement(); }   // start fresh; pausing keeps the curve
        if (onMeasureChanged) onMeasureChanged();
        repaint();
    };
    addAndMakeVisible (m_measureBtn);

    // Store: keep the current curves as a dashed reference to compare against
    // (two settings, two plugins); with one stored, the button clears it.
    m_freezeBtn.onClick = [this]
    {
        if (m_hasFrozen) { m_hasFrozen = false; ++m_frozenRev; }
        else             doFreeze();
        syncStoreButton();
        repaint();
    };
    addAndMakeVisible (m_freezeBtn);
    syncStoreButton();

    // Curves: one (the header's analysis channel), L / R, or M / S. The two-
    // curve modes send independent noise to L and R and measure both at once.
    const char* tips[3] = { "One curve, on the analysis channel chosen at the top right",
                            "Left and right as two curves, plus the crosstalk between them",
                            "Mid and side as two curves, plus the crosstalk between them" };
    for (int i = 0; i < 3; ++i)
    {
        auto& b = m_curveBtn[i];
        b.setClickingTogglesState (true);
        b.setRadioGroupId (7101);
        b.setConnectedEdges ((i > 0 ? juce::Button::ConnectedOnLeft : 0) | (i < 2 ? juce::Button::ConnectedOnRight : 0));
        b.setTooltip (tips[i]);
        b.onClick = [this, i] { if (m_curveBtn[i].getToggleState()) selectCurves (i); };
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
    syncFromProcessor();
}

// Nothing stored: an offer, "+ Store curve", dashed. One stored: a plain
// button, on, that clears it.
void LinearView::syncStoreButton()
{
    syncStoreEnabled();   // first: JUCE leaves a disabled button's toggle alone
    m_freezeBtn.setToggleState (m_hasFrozen, juce::dontSendNotification);
    m_freezeBtn.setButtonText (m_hasFrozen ? kStoredText : kStoreText);
    m_freezeBtn.getProperties().set (kDashedProperty, ! m_hasFrozen);
    m_freezeBtn.setTooltip (m_hasFrozen ? "Clear the stored curve"
                                        : "Keep these curves, dashed, to compare a change against");
    m_freezeBtn.repaint();
}

// Store has nothing to keep until the curves are trusted; clearing always works.
void LinearView::syncStoreEnabled()
{
    m_freezeBtn.setEnabled (m_hasFrozen || storable());
}

// Worth keeping when the headline would judge every curve the mode shows,
// by the same test (judged): the button and the verdict never disagree. A
// stereo measurement that solved nothing has no curve to keep.
bool LinearView::storable() const
{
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
}

void LinearView::selectFftSize (int n)
{
    if (n != m_proc.getEqFftSize())
    {
        // A new size restarts the average (the processor clears it). The
        // frozen reference keeps its own size, so A/B across sizes still works.
        m_proc.setEqFftSize (n);
        update();
        repaint();
    }
    syncFromProcessor();
}

void LinearView::selectCurves (int c)
{
    c = juce::jlimit (0, 2, c);
    m_curveBtn[c].setToggleState (true, juce::dontSendNotification);
    if (c == m_curves) return;
    m_curves = c;
    // A different measurement: start it fresh, and drop a reference taken from
    // the other kind.
    m_proc.resetMeasurement();
    m_proc.resetStereoMeasurement();
    m_frames = 0;   // nothing of the new kind yet: no curve, legend or readout from the old one
    m_hasFrozen = false;
    ++m_frozenRev;
    syncStoreButton();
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

void LinearView::doFreeze()
{
    for (auto& c : m_curve)
    {
        c.frozenMag   = c.magDb;
        c.frozenPhase = c.phaseDeg;
        c.frozenGroup = c.groupMs;
        c.frozenCoh   = c.coh;   // so the stored curve's untrusted part breaks as the live one's does
    }
    m_frozenN   = m_n;
    m_frozenSr  = m_sampleRate;
    // Every curve the mode shows must be complete (one curve can still be
    // empty right after a switch to L/R or M/S), or the saved freeze would be
    // refused on load.
    const auto bins = (size_t) (m_n / 2 + 1);
    const int  n    = (m_curves == CurvesOne) ? 1 : 2;
    m_hasFrozen = m_frames > 0 && m_n > 0;
    for (int i = 0; i < n; ++i)
        m_hasFrozen = m_hasFrozen && m_curve[i].frozenMag.size() == bins
                   && m_curve[i].frozenPhase.size() == bins && m_curve[i].frozenGroup.size() == bins;
    ++m_frozenRev;
}

void LinearView::freezeForTest() { doFreeze(); syncStoreButton(); repaint(); }

void LinearView::saveState (juce::ValueTree& v) const
{
    v.setProperty ("curves", m_curves == CurvesLR ? "LR" : m_curves == CurvesMS ? "MS" : "One", nullptr);
    if (m_savedRev != m_frozenRev)
    {
        m_savedFrozen = juce::ValueTree ("Frozen");
        if (m_hasFrozen)
        {
            m_savedFrozen.setProperty ("fftSize",    m_frozenN,  nullptr);
            m_savedFrozen.setProperty ("sampleRate", m_frozenSr, nullptr);
            const int n = (m_curves == CurvesOne) ? 1 : 2;
            for (int i = 0; i < n; ++i)
            {
                juce::ValueTree c ("Curve");
                c.setProperty ("mag",   pns::state::encodeFloats (m_curve[i].frozenMag),   nullptr);
                c.setProperty ("phase", pns::state::encodeFloats (m_curve[i].frozenPhase), nullptr);
                c.setProperty ("group", pns::state::encodeFloats (m_curve[i].frozenGroup), nullptr);
                if (! m_curve[i].frozenCoh.empty())   // optional: a project from before it draws its stored curve whole
                    c.setProperty ("coh", pns::state::encodeFloats (m_curve[i].frozenCoh), nullptr);
                m_savedFrozen.appendChild (c, nullptr);
            }
        }
        m_savedRev = m_frozenRev;
    }
    v.removeChild (v.getChildWithName ("Frozen"), nullptr);
    if (m_hasFrozen) v.appendChild (m_savedFrozen.createCopy(), nullptr);
}

void LinearView::loadState (const juce::ValueTree& v)
{
    const auto c = v["curves"].toString();
    selectCurves (c == "LR" ? CurvesLR : c == "MS" ? CurvesMS : CurvesOne);
    if (m_hasFrozen) { m_hasFrozen = false; ++m_frozenRev; }

    const auto fz = v.getChildWithName ("Frozen");
    const int  n  = (m_curves == CurvesOne) ? 1 : 2;
    const int  N  = (int) fz.getProperty ("fftSize", 0);
    const double sr = (double) fz.getProperty ("sampleRate", 0.0);
    bool ok = fz.isValid() && fz.getNumChildren() >= n && sr > 0.0
           && N >= PlugNspectrPostProcessor::kEqFftMin && N <= PlugNspectrPostProcessor::kEqFftMax;
    const auto bins = (size_t) (N / 2 + 1);
    Curve tmp[2];
    for (int i = 0; ok && i < n; ++i)
    {
        const auto cv = fz.getChild (i);
        ok = pns::state::decodeFloats (cv["mag"].toString(),   tmp[i].frozenMag,   bins)
          && pns::state::decodeFloats (cv["phase"].toString(), tmp[i].frozenPhase, bins)
          && pns::state::decodeFloats (cv["group"].toString(), tmp[i].frozenGroup, bins);
        if (ok && ! pns::state::decodeFloats (cv["coh"].toString(), tmp[i].frozenCoh, bins))
            tmp[i].frozenCoh.clear();
    }
    if (ok)
    {
        for (int i = 0; i < n; ++i)
        {
            m_curve[i].frozenMag   = std::move (tmp[i].frozenMag);
            m_curve[i].frozenPhase = std::move (tmp[i].frozenPhase);
            m_curve[i].frozenGroup = std::move (tmp[i].frozenGroup);
            m_curve[i].frozenCoh   = std::move (tmp[i].frozenCoh);
        }
        m_frozenN = N; m_frozenSr = sr; m_hasFrozen = true; ++m_frozenRev;
    }
    syncStoreButton();
    syncFromProcessor();
    repaint();
}

// The row above the panels: the delay note at left; at right the FFT size,
// the curves, the stored curve and (when the window has none) Measure.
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
    m_freezeBtn.setBounds (row.removeFromRight (kStoreW));
    row.removeFromRight (kGroupGap);
    for (int i = 2; i >= 0; --i)
        m_curveBtn[i].setBounds (row.removeFromRight (kCurveW[i]).withSizeKeepingCentre (kCurveW[i], kSegmentH));
    row.removeFromRight (kGroupGap);
    for (int i = 2; i >= 0; --i)
        m_sizeBtn[i].setBounds (row.removeFromRight (kSizeW).withSizeKeepingCentre (kSizeW, kSegmentH));
}

// The two panels under the row: level change two thirds, phase a third.
LinearView::Panels LinearView::panels() const
{
    auto area = getLocalBounds().toFloat().reduced (8.0f, 0.0f);
    area.removeFromTop (kRowTop + (float) kRowH + kRowGap);
    area.removeFromBottom (4.0f);
    Panels p;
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
pns::plot::Plot LinearView::panelPlot (juce::Rectangle<float> r, float vMin, float vMax) const
{
    pns::plot::PlotGeometry geo;
    geo.marginL = 46.0f; geo.marginR = 12.0f; geo.marginT = kPanelTitleH; geo.marginB = 14.0f;
    geo.dottedGrid = false;
    geo.xLabelGap = 1.0f; geo.xLabelH = 11.0f;
    geo.yLabelInset = 0.0f; geo.yLabelPad = 4.0f; geo.yLabelH = 12.0f;
    geo.truncateLabelY = true; geo.zeroLabelBright = false; geo.outline = true;
    return { m_style, geo, r, pns::plot::Axis::frequency(), pns::plot::Axis::linear (vMin, vMax) };
}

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
    if (m_cursor.down (e.position, cursorInPlot (e.position))) repaint();
}

void LinearView::drawPanel (juce::Graphics& g, juce::Rectangle<float> r, const char* title,
                            Quantity q, float vMin, float vMax) const
{
    const auto p = panelPlot (r, vMin, vMax);
    if (! p.isValid()) return;
    p.drawWell (g);

    {   // "PLAIN|technical" — plain name first, engineering term after it
        const juce::String t (title);
        p.drawTitle (g, t.upToFirstOccurrenceOf ("|", false, false), t.fromFirstOccurrenceOf ("|", false, false));
    }

    // Level lines on the panel's own round step; the octave-ish frequency set.
    std::vector<pns::plot::Tick> yTicks = levelTicks (q, vMin, vMax, p.rect().getHeight()), xTicks;
    for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
        xTicks.push_back ({ f, (f >= 1000.0) ? juce::String (f / 1000.0, 0) + "k" : juce::String ((int) f) });
    p.drawYGrid (g, yTicks);
    p.drawXGrid (g, xTicks);

    // Up to 32k bins onto a few hundred pixels: one point per pixel column.
    // Level and group delay average the bins in the column (a light smoothing
    // where bins crowd, at the top); phase takes the column's first bin, since
    // an average across the ±180° wrap would draw a false midpoint. With `coh`,
    // columns whose mean coherence is under 0.5 (noise, not the plugin) break
    // the path, so only the trustworthy part is drawn bright.
    const double top = topHz();
    auto buildPath = [&] (const std::vector<float>& v, int N, const std::vector<float>* coh,
                          double rate) -> juce::Path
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
            coh != nullptr ? 0.5 : -1.0);
    };
    auto pick = [q] (const Curve& c, bool frozen) -> const std::vector<float>&
    {
        if (q == QMag)   return frozen ? c.frozenMag   : c.magDb;
        if (q == QPhase) return frozen ? c.frozenPhase : c.phaseDeg;
        return                  frozen ? c.frozenGroup : c.groupMs;
    };
    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;

    // The stored curves first, dashed, then the live curves over them.
    if (m_hasFrozen)
        for (int i = 0; i < nCurves; ++i)
            {
                const auto& fc = m_curve[i].frozenCoh;
                p.strokeReference (g, buildPath (pick (m_curve[i], true), m_frozenN, fc.empty() ? nullptr : &fc, m_frozenSr),
                                   storedColour (i));
            }

    // Live curves: all of it faint, then the coherent part (coherence >= 0.5)
    // bright over it, so a stretch the noise drowns is visibly untrustworthy.
    if (m_frames > 0)
        for (int i = nCurves - 1; i >= 0; --i)
        {
            const auto& v = pick (m_curve[i], false);
            p.strokeLine (g, buildPath (v, m_n, nullptr, m_sampleRate), curveColour (i).withAlpha (0.3f), 1.0f, false);
            p.strokeLine (g, buildPath (v, m_n, &m_curve[i].coh, m_sampleRate), curveColour (i), 1.5f, m_style.glow);
        }

    if (q == QMag) p.drawLegend (g, legend());
    p.drawOutline (g);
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
    std::vector<pns::plot::LegendItem> items;
    if (m_frames > 0)
    {
        if (m_curves == CurvesOne) items.push_back ({ kPostName, curveColour (0) });
        else for (int i = 0; i < 2; ++i) items.push_back ({ curveName (i), curveColour (i) });
    }
    if (m_hasFrozen)
    {
        if (m_curves == CurvesOne) items.push_back ({ kStoredName, storedColour (0), true });
        else for (int i = 0; i < 2; ++i) items.push_back ({ "Stored " + curveName (i), storedColour (i), true });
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
    if (m_frames == 0 || m_latSamples == 0) return {};
    return "Plugin delay " + juce::String (m_latSamples) + " samples (" + juce::String (m_latMs, 2) + " ms), lined up";
}

// Two curves: how much of each leaks into the other, both ways.
juce::String LinearView::crosstalkNote() const
{
    if (m_frames == 0 || m_curves == CurvesOne) return {};
    const juce::String a = curveName (0), b = curveName (1);
    auto xt = [] (float db) { return db <= -119.0f ? juce::String ("---") : juce::String (juce::roundToInt (db)) + " dB"; };
    return "Crosstalk  " + a + " > " + b + " " + xt (m_xtalkDb[0]) + "   " + b + " > " + a + " " + xt (m_xtalkDb[1]);
}

juce::String LinearView::wellMessage() const
{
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
    return panelPlot (panels().mag, kMagLo, kMagHi).rect();
}

juce::Rectangle<float> LinearView::phasePlotRectForTest() const
{
    return panelPlot (panels().phase, kPhaseLo, kPhaseHi).rect();
}

void LinearView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);
    const auto pn = panels();
    drawPanel (g, pn.mag,   "Level change|magnitude, dB", QMag,   kMagLo,   kMagHi);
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
        const auto magP = panelPlot (pn.mag, kMagLo, kMagHi);
        g.setFont (m_style.legendFont);
        g.setColour (m_style.legendText);
        g.drawText (xt, juce::Rectangle<float> (magP.rect().getX(), pn.mag.getY(), magP.rect().getWidth(), kPanelTitleH - 2.0f),
                    juce::Justification::centredRight, true);
    }

    // Cursor: a hairline down both panels, a dot on each curve, the readout box.
    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;
    const auto magP = panelPlot (pn.mag, kMagLo, kMagHi);
    if (m_cursor.x >= 0.0f && wellMessage().isEmpty())   // a message has the well to itself
    {
        const float cx = juce::jlimit (magP.rect().getX(), magP.rect().getRight(), m_cursor.x);
        const double f = magP.xValueAt (cx), fLo = magP.xValueAt (cx - 0.5f), fHi = magP.xValueAt (cx + 0.5f);
        if (const auto rows = readoutRows (f, fLo, fHi); rows.size() > 0)
        {
            const auto cb = cursorBins (f, fLo, fHi);
            const auto k  = cb.k;
            struct P { juce::Rectangle<float> r; float lo, hi; Quantity q; };
            for (const auto& pp : { P { pn.mag, kMagLo, kMagHi, QMag }, P { pn.phase, kPhaseLo, kPhaseHi, QPhase } })
            {
                const auto plot = panelPlot (pp.r, pp.lo, pp.hi);
                std::vector<pns::plot::Plot::CursorDot> dots;
                for (int c = 0; c < nCurves; ++c)
                {
                    const auto& v = pp.q == QMag ? m_curve[c].magDb : m_curve[c].phaseDeg;
                    if (trusted (c, k, cb.lo, cb.hi) && k < v.size())   // on the line drawn: clamped to the panel as the curve is
                        dots.push_back ({ plot.y (juce::jlimit (pp.lo, pp.hi, v[k])), curveColour (c) });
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
        g.setColour (m_proc.isStereoMeasureBlocked() && nCurves == 2 ? m_style.warn : m_style.legendText);
        g.drawFittedText (msg, magP.rect().reduced (20.0f).toNearestInt(), juce::Justification::centred, 3);
    }
}

PnsTheme::Summary LinearView::summary() const
{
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
