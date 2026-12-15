#include "LinearView.h"
#include "ViewCommon.h"

#include <algorithm>
#include <cmath>
#include <set>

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
        if (m_hasFrozen) m_hasFrozen = false;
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
    m_hasFrozen = (m_frames > 0);
}

void LinearView::freezeForTest() { doFreeze(); repaint(); }

void LinearView::resized()
{
    m_measureBtn.setBounds (getWidth() - 90, PnsTheme::kPaddingSmall,
                            78, PnsTheme::kButtonHeight);
    m_freezeBtn .setBounds (getWidth() - 90 - 84, PnsTheme::kPaddingSmall,
                            78, PnsTheme::kButtonHeight);
    constexpr int segW = 52;
    for (int i = 0; i < 3; ++i)
        m_curveBtn[i].setBounds (getWidth() - 90 - 84 - 16 - segW * (3 - i), PnsTheme::kPaddingSmall,
                                 segW, PnsTheme::kButtonHeight);
}

float LinearView::freqToX (double f, juce::Rectangle<float> r) const
{
    constexpr double lo = 20.0, hi = 20000.0;
    const double t = std::log10 (juce::jlimit (lo, hi, f) / lo) / std::log10 (hi / lo);
    return r.getX() + (float) t * r.getWidth();
}

void LinearView::derivePhase (Curve& c, const std::array<float, kBins>& phaseRad, int L,
                              float& gdLo, float& gdHi) const
{
    const int    N  = PlugNspectrPostProcessor::kMeasFftSize;
    const double pi = juce::MathConstants<double>::pi;
    auto wrap = [&] (double a) { while (a >  pi) a -= 2.0 * pi;
                                 while (a < -pi) a += 2.0 * pi; return a; };

    // Latency compensation: a pure Pre→Post delay of L samples is a linear phase
    // ramp (−2π·k·L/N). De-rotate it so the graphs show the plugin's *intrinsic*
    // phase / group delay, with the bulk delay reported separately.
    std::array<double, kBins> cph {};   // intrinsic phase, wrapped
    for (int k = 0; k < kBins; ++k)
        cph[k] = wrap (phaseRad[k] + 2.0 * pi * (double) k * L / N);

    for (int k = 0; k < kBins; ++k)
        c.phaseDeg[k] = (float) (cph[k] * 180.0 / pi);

    // Unwrap the compensated phase, then central-difference → group delay (ms).
    std::array<double, kBins> uw {};
    double off = 0.0, prev = cph[0];
    uw[0] = cph[0];
    for (int k = 1; k < kBins; ++k)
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
        const double slope = (uw[k1] - uw[k0]) / (2.0 * pi * df * (k1 - k0));
        c.groupMs[k] = (float) (-slope * 1000.0);

        const double f = (double) k * df;
        if (f >= 40.0 && f <= 16000.0 && c.coh[k] > 0.5f)
        { gdLo = juce::jmin (gdLo, c.groupMs[k]); gdHi = juce::jmax (gdHi, c.groupMs[k]); }
    }
}

void LinearView::update()
{
    int latency = 0;
    std::array<float, kBins> phase[2];
    if (m_curves == CurvesOne)
    {
        m_proc.getMeasurement (m_meas);
        m_frames     = m_meas.frames;
        m_sampleRate = m_meas.sampleRate;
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
        latency      = m_stMeas.latencySamples;
        m_latSamples = m_stMeas.latencySamples + m_stMeas.alignSamples;
        for (int i = 0; i < 2; ++i)
        {
            m_curve[i].magDb = m_stMeas.magDb[i];
            m_curve[i].coh   = m_stMeas.coh[i];
            phase[i]         = m_stMeas.phase[i];
            m_xtalkDb[i]     = pns::analysis::medianCrosstalkDb (m_stMeas.xtalkDb[i].data(),
                                                                 PlugNspectrPostProcessor::kMeasFftSize,
                                                                 m_sampleRate);
        }
    }
    if (m_sampleRate <= 0.0) return;

    // The processor already removed alignSamples by delaying Pre, so `latency`
    // is only what is left; the plugin's delay is the sum.
    m_latMs = (float) (1000.0 * m_latSamples / m_sampleRate);

    float gdLo = 1.0e9f, gdHi = -1.0e9f;
    const int nCurves = (m_curves == CurvesOne) ? 1 : 2;
    for (int i = 0; i < nCurves; ++i)
        derivePhase (m_curve[i], phase[i], latency, gdLo, gdHi);
    if (gdHi < gdLo) { gdLo = -2.0f; gdHi = 10.0f; }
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
        g.drawText (juce::String (v, dec), (int) r.getX(), (int) gy - 6,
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

    const double sr = (m_sampleRate > 0.0) ? m_sampleRate
                                           : (double) PlugNspectrPostProcessor::kMeasFftSize;
    const int    N  = PlugNspectrPostProcessor::kMeasFftSize;
    auto buildPath = [&] (const std::array<float, kBins>& v) -> juce::Path
    {
        juce::Path path;
        bool started = false;
        for (int k = 1; k < kBins; ++k)
        {
            const double f = (double) k * sr / N;
            if (f < 20.0 || f > 20000.0) continue;
            const float x = freqToX (f, plot);
            const float y = juce::jlimit (py, py + ph, valToY (juce::jlimit (vMin, vMax, v[k])));
            if (! started) { path.startNewSubPath (x, y); started = true; }
            else             path.lineTo (x, y);
        }
        return path;
    };
    auto pick = [q] (const Curve& c, bool frozen) -> const std::array<float, kBins>&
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
            g.strokePath (buildPath (pick (m_curve[i], true)), juce::PathStrokeType (1.0f));
        }

    if (m_frames > 0)
        for (int i = nCurves - 1; i >= 0; --i)
            PnsTheme::drawGlowLine (g, buildPath (pick (m_curve[i], false)), curveColour (i), 1.5f);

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
    if (m_frames > 0 && m_cursor.x >= 0.0f)
    {
        constexpr float kML = 46.0f, kMR = 12.0f, kMT = 15.0f, kMB = 14.0f;
        const float px = magR.getX() + kML, pw = magR.getWidth() - kML - kMR;
        const float cx = juce::jlimit (px, px + pw, m_cursor.x);
        const double t  = (double) (cx - px) / pw;
        const double f  = 20.0 * std::pow (1000.0, t);                 // inverse of freqToX
        const double sr = (m_sampleRate > 0.0) ? m_sampleRate
                                               : (double) PlugNspectrPostProcessor::kMeasFftSize;
        const int N = PlugNspectrPostProcessor::kMeasFftSize;
        const int k = juce::jlimit (1, kBins - 1, (int) std::lround (f * N / sr));

        struct P { juce::Rectangle<float> r; float vMin, vMax; Quantity q; };
        const P panels[3] = { { magR, -48.0f, 12.0f, QMag }, { phR, -180.0f, 180.0f, QPhase },
                              { gdR, m_gdLo, m_gdHi, QGroup } };
        auto value = [&] (int c, Quantity q) { return q == QMag   ? m_curve[c].magDb[k]
                                                    : q == QPhase ? m_curve[c].phaseDeg[k]
                                                                  : m_curve[c].groupMs[k]; };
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
        const int barW = m_curveBtn[0].getX() - 16;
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

    const double sr = m_sampleRate;
    const int    N  = PlugNspectrPostProcessor::kMeasFftSize;

    // Biggest boost and cut of one curve over the band it can be trusted in.
    struct Ext { float hiV = -1.0e9f, loV = 1.0e9f; double hiF = 0.0, loF = 0.0; };
    auto extremes = [&] (const Curve& c)
    {
        Ext e;
        for (int k = 1; k < kBins; ++k)
        {
            const double f = (double) k * sr / N;
            if (f < 30.0 || f > 16000.0 || c.coh[(size_t) k] < 0.5f) continue;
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
