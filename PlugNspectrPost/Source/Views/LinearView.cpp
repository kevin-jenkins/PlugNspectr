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

    // Freeze: snapshot the current curves as a dimmed A/B reference (click again
    // to clear). Lets you compare two plugin settings / two plugins.
    m_freezeBtn.onClick = [this]
    {
        if (m_hasFrozen) { m_hasFrozen = false; ++m_frozenRev; }
        else             doFreeze();
        m_freezeBtn.setToggleState (m_hasFrozen, juce::dontSendNotification);
        m_freezeBtn.setButtonText (m_hasFrozen ? "Frozen" : "Freeze");
        repaint();
    };
    addAndMakeVisible (m_freezeBtn);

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
        b.setTooltip (tips[i]);
        b.setColour (juce::TextButton::buttonOnColourId, PnsTheme::kAccentPrimary.withAlpha (0.22f));
        b.setColour (juce::TextButton::textColourOnId,   PnsTheme::kAccentPrimary);
        b.setColour (juce::TextButton::textColourOffId,  PnsTheme::kTextSecondary);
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
        b.setTooltip (sizeTips[i]);
        b.setColour (juce::TextButton::buttonOnColourId, PnsTheme::kAccentPrimary.withAlpha (0.22f));
        b.setColour (juce::TextButton::textColourOnId,   PnsTheme::kAccentPrimary);
        b.setColour (juce::TextButton::textColourOffId,  PnsTheme::kTextSecondary);
        b.onClick = [this, i] { if (m_sizeBtn[i].getToggleState())
                                    selectFftSize (PlugNspectrPostProcessor::kEqFftSizes[i]); };
        addAndMakeVisible (b);
    }
    syncFromProcessor();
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
    m_hasFrozen = false;
    ++m_frozenRev;
    m_freezeBtn.setToggleState (false, juce::dontSendNotification);
    m_freezeBtn.setButtonText ("Freeze");
    if (onMeasureChanged) onMeasureChanged();   // editor re-routes the stimulus
    repaint();
}

juce::String LinearView::curveName (int i) const
{
    if (m_curves == CurvesLR) return i == 0 ? "L"   : "R";
    if (m_curves == CurvesMS) return i == 0 ? "Mid" : "Side";
    return {};
}

juce::Colour LinearView::curveColour (int i)
{
    // Curve 0 keeps the Post colour; curve 1 a soft magenta (amber is reserved
    // for the test-signal warning).
    return i == 0 ? PnsTheme::kColorPost : juce::Colour (232, 121, 249);
}

void LinearView::doFreeze()
{
    for (auto& c : m_curve)
    {
        c.frozenMag   = c.magDb;
        c.frozenPhase = c.phaseDeg;
        c.frozenGroup = c.groupMs;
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

void LinearView::freezeForTest() { doFreeze(); repaint(); }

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
    }
    if (ok)
    {
        for (int i = 0; i < n; ++i)
        {
            m_curve[i].frozenMag   = std::move (tmp[i].frozenMag);
            m_curve[i].frozenPhase = std::move (tmp[i].frozenPhase);
            m_curve[i].frozenGroup = std::move (tmp[i].frozenGroup);
        }
        m_frozenN = N; m_frozenSr = sr; m_hasFrozen = true; ++m_frozenRev;
    }
    m_freezeBtn.setToggleState (m_hasFrozen, juce::dontSendNotification);
    m_freezeBtn.setButtonText (m_hasFrozen ? "Frozen" : "Freeze");
    syncFromProcessor();
    repaint();
}

void LinearView::resized()
{
    m_measureBtn.setBounds (getWidth() - 90, PnsTheme::kPaddingSmall,
                            78, PnsTheme::kButtonHeight);
    m_freezeBtn .setBounds (getWidth() - 90 - 84, PnsTheme::kPaddingSmall,
                            78, PnsTheme::kButtonHeight);
    constexpr int segW = 52, sizeW = 40;
    for (int i = 0; i < 3; ++i)
        m_curveBtn[i].setBounds (getWidth() - 90 - 84 - 16 - segW * (3 - i), PnsTheme::kPaddingSmall,
                                 segW, PnsTheme::kButtonHeight);
    const int sizeRight = m_curveBtn[0].getX() - 12;
    for (int i = 0; i < 3; ++i)
        m_sizeBtn[i].setBounds (sizeRight - sizeW * (3 - i), PnsTheme::kPaddingSmall,
                                sizeW, PnsTheme::kButtonHeight);
}

double LinearView::topHz() const
{
    // 20 kHz, or just under Nyquist at 44.1 kHz and below.
    return m_sampleRate > 0.0 ? juce::jmin (20000.0, 0.45 * m_sampleRate) : 20000.0;
}

float LinearView::freqToX (double f, juce::Rectangle<float> r) const
{
    constexpr double lo = 20.0, hi = 20000.0;
    const double t = std::log10 (juce::jlimit (lo, hi, f) / lo) / std::log10 (hi / lo);
    return r.getX() + (float) t * r.getWidth();
}

void LinearView::derivePhase (Curve& c, const std::vector<float>& phaseRad, int L,
                              std::vector<float>& gdTrusted) const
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

    const double df = m_sampleRate / N, top = topHz();
    for (int k = 0; k < kBins; ++k)
    {
        const int k0 = juce::jmax (k - 1, 0), k1 = juce::jmin (k + 1, kBins - 1);
        const double slope = (uw[(size_t) k1] - uw[(size_t) k0]) / (2.0 * pi * df * (k1 - k0));
        const auto K = (size_t) k;
        c.groupMs[K] = (float) (-slope * 1000.0);
    }

    // For the scale: each trusted bin's group delay averaged over the trusted
    // bins within about 1/30 octave, as the drawn curve averages a pixel
    // column on its log axis. Single bins at 32k-64k are too noisy to scale
    // by, but a narrow real feature (a low Q-4 bell) still spans the window.
    std::vector<double> sum ((size_t) kBins + 1, 0.0);
    std::vector<int>    cnt ((size_t) kBins + 1, 0);
    auto trusted = [&] (int k) { const double f = (double) k * df;
                                 return f >= 40.0 && f <= top && (size_t) k < c.coh.size()
                                        && c.coh[(size_t) k] > kJudgeCoh; };
    for (int k = 0; k < kBins; ++k)
    {
        const bool t = trusted (k);
        sum[(size_t) k + 1] = sum[(size_t) k] + (t ? c.groupMs[(size_t) k] : 0.0);
        cnt[(size_t) k + 1] = cnt[(size_t) k] + (t ? 1 : 0);
    }
    for (int k = 0; k < kBins; ++k)
    {
        if (! trusted (k)) continue;
        const int w  = juce::jmax (1, (int) ((double) k * 0.0116));   // ±1/60 octave
        const int a  = juce::jmax (0, k - w), b = juce::jmin (kBins - 1, k + w);
        const int n  = cnt[(size_t) b + 1] - cnt[(size_t) a];
        if (n > 0) gdTrusted.push_back ((float) ((sum[(size_t) b + 1] - sum[(size_t) a]) / n));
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

    // Group-delay scale from the smoothed trusted values (see derivePhase).
    std::vector<float> gd;
    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;
    for (int i = 0; i < nCurves; ++i)
        derivePhase (m_curve[i], phase[i], latency, gd);
    float gdLo = -2.0f, gdHi = 10.0f;
    if (! gd.empty())
    {
        const auto mm = std::minmax_element (gd.begin(), gd.end());
        gdLo = *mm.first; gdHi = *mm.second;
    }
    const float pad = juce::jmax (1.0f, (gdHi - gdLo) * 0.15f);
    m_gdLo = gdLo - pad; m_gdHi = gdHi + pad;
}

// Hairline cursor: hover to read values; click to lock/unlock.
static bool linearCursorInPlot (juce::Component& c, juce::Point<float> p)
{
    auto a = c.getLocalBounds().toFloat().reduced (8.0f);
    a.removeFromTop ((float) PnsTheme::kButtonHeight + 4.0f);
    const float px = a.getX() + 46.0f, pw = a.getWidth() - 46.0f - 12.0f;
    return (p.x >= px && p.x <= px + pw && p.y >= a.getY());
}

void LinearView::mouseMove (const juce::MouseEvent& e)
{
    if (m_cursor.move (e.position, linearCursorInPlot (*this, e.position))) repaint();
}

void LinearView::mouseExit (const juce::MouseEvent&)
{
    if (m_cursor.exit()) repaint();
}

void LinearView::mouseDown (const juce::MouseEvent& e)
{
    if (m_cursor.down (e.position, linearCursorInPlot (*this, e.position))) repaint();
}

void LinearView::drawPanel (juce::Graphics& g, juce::Rectangle<float> r, const char* title,
                            Quantity q, float vMin, float vMax) const
{
    constexpr float kML = 46.0f, kMR = 12.0f, kMT = 15.0f, kMB = 14.0f;
    const float px = r.getX() + kML, py = r.getY() + kMT;
    const float pw = r.getWidth() - kML - kMR, ph = r.getHeight() - kMT - kMB;
    if (pw <= 0 || ph <= 0) return;

    PnsTheme::drawPlotCard (g, { px, py, pw, ph });

    {   // "PLAIN|technical" — plain name first, engineering term after it
        const juce::String t (title);
        PnsTheme::drawPanelTitle (g, r.withHeight (13.0f), t.upToFirstOccurrenceOf ("|", false, false),
                                  t.fromFirstOccurrenceOf ("|", false, false));
    }

    auto valToY = [&] (float v) { return py + ph * (vMax - v) / (vMax - vMin); };

    const juce::Rectangle<float> plot (px, py, pw, ph);
    const int dec = (std::abs (vMax - vMin) <= 8.0f) ? 1 : 0;
    for (int i = 0; i <= 4; ++i)
    {
        const float v  = vMax - (vMax - vMin) * (float) i / 4.0f;
        const float gy = valToY (v);
        g.setColour (std::abs (v) < 1.0e-3f ? PnsTheme::kZeroLine : PnsTheme::kGridLine);
        g.drawHorizontalLine (juce::roundToInt (gy), px, px + pw);
        g.setColour (PnsTheme::kGridLabel);
        g.drawText (dec > 0 ? juce::String (v, dec) : juce::String (juce::roundToInt (v)), (int) r.getX(), (int) gy - 6,
                    (int) kML - 4, 12, juce::Justification::centredRight);
    }

    const double vfreqs[] = { 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 };
    for (double f : vfreqs)
    {
        const float gx = freqToX (f, plot);
        g.setColour (PnsTheme::kGridLine);
        g.drawVerticalLine (juce::roundToInt (gx), py, py + ph);
        g.setColour (PnsTheme::kGridLabel);
        const juce::String lbl = (f >= 1000.0) ? juce::String (f / 1000.0, 0) + "k"
                                               : juce::String ((int) f);
        g.drawText (lbl, juce::roundToInt (gx) - 14, juce::roundToInt (py + ph) + 1,
                    28, 11, juce::Justification::centred);
    }

    const double sr = m_sampleRate, top = topHz();
    // Up to 32k bins onto a few hundred pixels: one point per pixel column.
    // Level and group delay average the bins in the column (a light smoothing
    // where bins crowd, at the top); phase takes the column's first bin, since
    // an average across the ±180° wrap would draw a false midpoint. With `coh`,
    // columns whose mean coherence is under 0.5 (noise, not the plugin) break
    // the path, so only the trustworthy part is drawn bright.
    auto buildPath = [&] (const std::vector<float>& v, int N, const std::vector<float>* coh,
                          double rate) -> juce::Path
    {
        juce::Path path;
        if (rate <= 0.0 || N <= 0) return path;
        bool started = false;
        int col = INT_MIN, cnt = 0;
        double sx = 0.0, sv = 0.0, sc = 0.0, first = 0.0;
        auto emit = [&]
        {
            if (cnt == 0) return;
            const float x = (float) (sx / cnt);
            const float val = (float) (q == QPhase ? first : sv / cnt);
            const float y = juce::jlimit (py, py + ph, valToY (juce::jlimit (vMin, vMax, val)));
            if (coh != nullptr && sc / cnt < 0.5) started = false;
            else if (! started) { path.startNewSubPath (x, y); started = true; }
            else                  path.lineTo (x, y);
        };
        for (size_t k = 1; k < v.size(); ++k)
        {
            const double f = (double) k * rate / N;
            if (f < 20.0) continue;
            if (f > top) break;
            const float x = freqToX (f, plot);
            const int   c = (int) std::floor (x);
            if (c != col) { emit(); col = c; cnt = 0; sx = sv = sc = 0.0; first = v[k]; }
            sx += x; sv += v[k]; sc += (coh != nullptr && k < coh->size()) ? (*coh)[k] : 1.0; ++cnt;
        }
        emit();
        return path;
    };
    auto pick = [q] (const Curve& c, bool frozen) -> const std::vector<float>&
    {
        if (q == QMag)   return frozen ? c.frozenMag   : c.magDb;
        if (q == QPhase) return frozen ? c.frozenPhase : c.phaseDeg;
        return                  frozen ? c.frozenGroup : c.groupMs;
    };
    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;

    // Frozen reference first (dimmed), then the live curves over it.
    if (m_hasFrozen)
        for (int i = 0; i < nCurves; ++i)
        {
            g.setColour ((nCurves == 1 ? PnsTheme::kTextSecondary : curveColour (i)).withAlpha (0.4f));
            g.strokePath (buildPath (pick (m_curve[i], true), m_frozenN, nullptr, m_frozenSr), juce::PathStrokeType (1.0f));
        }

    // Live curves: all of it faint, then the coherent part (coherence >= 0.5)
    // bright over it, so a stretch the noise drowns is visibly untrustworthy.
    if (m_frames > 0)
        for (int i = nCurves - 1; i >= 0; --i)
        {
            const auto& v = pick (m_curve[i], false);
            g.setColour (curveColour (i).withAlpha (0.3f));
            g.strokePath (buildPath (v, m_n, nullptr, sr), juce::PathStrokeType (1.0f));
            PnsTheme::drawGlowLine (g, buildPath (v, m_n, &m_curve[i].coh, sr), curveColour (i), 1.5f);
        }

    g.setColour (PnsTheme::kBorderSubtle);
    g.drawRect (px, py, pw, ph, 1.0f);
}

void LinearView::paint (juce::Graphics& g)
{
    g.fillAll (PnsTheme::kBgDark);

    auto area = getLocalBounds().toFloat().reduced (8.0f);
    area.removeFromTop ((float) PnsTheme::kButtonHeight + 4.0f);   // room for Measure button

    const float h    = area.getHeight() / 3.0f;
    const auto  magR = area.removeFromTop (h);
    const auto  phR  = area.removeFromTop (h);
    const auto  gdR  = area;

    drawPanel (g, magR, "LEVEL CHANGE|magnitude, dB",          QMag,   -48.0f,  12.0f);
    drawPanel (g, phR,  "PHASE SHIFT|phase, deg",              QPhase, -180.0f, 180.0f);
    drawPanel (g, gdR,  "DELAY BY FREQUENCY|group delay, ms",  QGroup, m_gdLo,  m_gdHi);

    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;

    // ── Cursor readout — hairline across all panels + dot + value chip ─────
    if (m_frames > 0 && m_cursor.x >= 0.0f && m_sampleRate > 0.0 && m_curve[0].magDb.size() > 1)
    {
        constexpr float kML = 46.0f, kMR = 12.0f, kMT = 15.0f, kMB = 14.0f;
        const float px = magR.getX() + kML, pw = magR.getWidth() - kML - kMR;
        const float cx = juce::jlimit (px, px + pw, m_cursor.x);
        const double t  = (double) (cx - px) / pw;
        const double f  = 20.0 * std::pow (1000.0, t);                 // inverse of freqToX
        const double sr = m_sampleRate;
        const int    N  = m_n;
        const auto   k  = (size_t) juce::jlimit (1, (int) m_curve[0].magDb.size() - 1,
                                                 (int) std::lround (f * N / sr));

        struct P { juce::Rectangle<float> r; float vMin, vMax; Quantity q; };
        const P panels[3] = { { magR, -48.0f, 12.0f, QMag }, { phR, -180.0f, 180.0f, QPhase },
                              { gdR, m_gdLo, m_gdHi, QGroup } };
        auto value = [&] (int c, Quantity q)
        {
            const auto& v = q == QMag ? m_curve[c].magDb : q == QPhase ? m_curve[c].phaseDeg : m_curve[c].groupMs;
            return k < v.size() ? v[k] : 0.0f;
        };
        for (const auto& p : panels)
        {
            const float pyTop = p.r.getY() + kMT, ph2 = p.r.getHeight() - kMT - kMB;
            g.setColour (PnsTheme::kAccentPrimary.withAlpha (0.45f));
            g.drawVerticalLine (juce::roundToInt (cx), pyTop, pyTop + ph2);
            for (int c = 0; c < nCurves; ++c)
            {
                const float v = value (c, p.q);
                const float y = pyTop + ph2 * (p.vMax - juce::jlimit (p.vMin, p.vMax, v)) / (p.vMax - p.vMin);
                g.setColour (curveColour (c));
                g.fillEllipse (cx - 3.0f, y - 3.0f, 6.0f, 6.0f);
            }
        }

        const juce::String fStr = (f >= 1000.0) ? juce::String (f / 1000.0, 2) + " kHz"
                                                : juce::String ((int) f) + " Hz";
        auto both = [&] (Quantity q, int dec, const char* unit)
        {
            juce::String s;
            for (int c = 0; c < nCurves; ++c)
            {
                const float v = value (c, q);
                s << (c > 0 ? " / " : "") << (dec < 0 ? juce::String (juce::roundToInt (v)) : juce::String (v, dec));
            }
            return s + " " + unit;
        };
        const juce::String rows[4] = {
            fStr + (nCurves == 2 ? "  (" + curveName (0) + " / " + curveName (1) + ")" : juce::String()),
            "mag  "  + both (QMag,    1, "dB"),
            "phase " + both (QPhase, -1, "deg"),
            "gd   "  + both (QGroup,  2, "ms") };
        const float boxW = nCurves == 2 ? 158.0f : 100.0f, boxH = 60.0f;
        float bx = cx + 10.0f;
        if (bx + boxW > magR.getRight()) bx = cx - 10.0f - boxW;
        const float by = magR.getY() + kMT + 4.0f;
        g.setColour (PnsTheme::kBgDark.withAlpha (0.92f));
        g.fillRoundedRectangle (bx, by, boxW, boxH, 6.0f);
        g.setColour (PnsTheme::kAccentPrimary.withAlpha (0.7f));
        g.drawRect (bx, by, boxW, boxH, 1.0f);
        g.setFont (PnsTheme::fontLabel());
        for (int i = 0; i < 4; ++i)
        {
            g.setColour (i == 0 ? PnsTheme::kTextPrimary : PnsTheme::kTextSecondary);
            g.drawText (rows[i], juce::roundToInt (bx) + 6, juce::roundToInt (by) + 4 + i * 13,
                        (int) boxW - 10, 12, juce::Justification::centredLeft);
        }
        if (m_cursor.locked)
        {
            g.setColour (PnsTheme::kAccentPrimary);
            g.fillEllipse (bx + boxW - 12.0f, by + 4.0f, 5.0f, 5.0f);
        }
    }

    // Measured latency readout (de-rotated out of the phase/group-delay above),
    // and in two-curve mode a legend and the crosstalk both ways.
    if (m_frames > 0)
    {
        g.setFont (PnsTheme::fontLabel());
        g.setColour (PnsTheme::kTextSecondary);
        juce::String txt = "Latency: " + juce::String (m_latSamples) + " smp  ("
                         + juce::String (m_latMs, 2) + " ms)";
        const int barW = m_sizeBtn[0].getX() - 16;
        int x = 8;
        g.drawText (txt, x, PnsTheme::kPaddingSmall, barW - x, PnsTheme::kButtonHeight,
                    juce::Justification::centredLeft);
        if (nCurves == 2)
        {
            x += 170;
            const int midY = PnsTheme::kPaddingSmall + PnsTheme::kButtonHeight / 2;
            for (int c = 0; c < 2; ++c)
            {
                g.setColour (curveColour (c));
                g.fillRect (x, midY - 1, 14, 2);
                g.setColour (PnsTheme::kTextSecondary);
                g.drawText (curveName (c), x + 18, PnsTheme::kPaddingSmall, 34, PnsTheme::kButtonHeight,
                            juce::Justification::centredLeft);
                x += 56;
            }
            const juce::String a = curveName (0), b = curveName (1);
            auto xt = [] (float db) { return db <= -119.0f ? juce::String ("---")
                                                           : juce::String (juce::roundToInt (db)) + " dB"; };
            g.drawText ("Crosstalk  " + a + " > " + b + " " + xt (m_xtalkDb[0])
                        + "   " + b + " > " + a + " " + xt (m_xtalkDb[1]),
                        x + 8, PnsTheme::kPaddingSmall, juce::jmax (0, barW - x - 8), PnsTheme::kButtonHeight,
                        juce::Justification::centredLeft);
        }
    }

    if (nCurves == 2 && m_proc.isStereoMeasureBlocked())
    {
        g.setFont (PnsTheme::fontPrimary());
        g.setColour (PnsTheme::kWarn);
        g.drawText (kMonoBusText, getLocalBounds().reduced (20), juce::Justification::centred);
    }
    else if (m_frames == 0)
    {
        g.setFont (PnsTheme::fontPrimary());
        g.setColour (PnsTheme::kTextSecondary);
        g.drawText (nCurves == 2 ? "Press Measure (top right) - Pre plays separate noise on L and R to map both curves"
                                 : "Press Measure (top right) - Pre plays noise through your plugin to map its EQ curve",
                    getLocalBounds().reduced (20), juce::Justification::centred);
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
    int trusted = 0;
    for (int i = 0; i < nCurves; ++i)
        if (ext[i] = extremes (m_curve[i]); ext[i].hiV >= ext[i].loV) ++trusted;
    // Nothing trusted yet: still settling. One curve trusted and the other
    // not after a while: that one has no signal of its own to measure.
    if (trusted == 0 && nCurves == 2 && m_frames >= kSettleFrames)
        return { "Neither curve can be measured yet: L and R must carry separate signals. Keep Measure on and playback running." };
    if (trusted == 0 || (trusted < nCurves && m_frames < kSettleFrames))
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
