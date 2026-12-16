#include "TransferView.h"
#include "ViewCommon.h"

#include <algorithm>
#include <cmath>
#include <set>

// 1.x's square plot, centred under the button row: its margins and label
// places are 1.x's, so it draws the same pixels through the shared plot.
pns::plot::Plot TransferView::classicPlot() const
{
    auto a = getLocalBounds().toFloat().reduced (8.0f);
    a.removeFromTop ((float) PnsTheme::kButtonHeight + 4.0f);
    const float side = juce::jmin (a.getWidth(), a.getHeight());
    const juce::Rectangle<float> r (a.getX() + (a.getWidth() - side) * 0.5f, a.getY(), side, side);

    pns::plot::PlotGeometry geo;
    geo.marginL = 40.0f; geo.marginR = 12.0f; geo.marginT = 16.0f; geo.marginB = 20.0f;
    geo.dottedGrid = false;
    geo.xLabelGap = 2.0f; geo.xLabelH = 12.0f; geo.xLabelW = 28.0f;
    geo.yLabelInset = 0.0f; geo.yLabelPad = 4.0f; geo.yLabelH = 12.0f;
    geo.zeroLabelBright = false; geo.outline = true;
    geo.zeroLine = false;   // 0 dB is the plot's edge, drawn as grid
    return { m_style, geo, r, pns::plot::Axis::linear (kLoDb, kHiDb), pns::plot::Axis::linear (kLoDb, kHiDb) };
}

//==============================================================================
// TransferView — measured dynamics transfer curve (output vs input level)
//==============================================================================
TransferView::TransferView (PlugNspectrPostProcessor& p) : m_proc (p)
{
    m_measureBtn.setClickingTogglesState (true);
    m_measureBtn.getProperties().set ("armed", true);
    m_measureBtn.onClick = [this]
    {
        m_measureActive = m_measureBtn.getToggleState();
        if (m_measureActive) m_proc.resetDynamics();   // start fresh; pausing keeps the curve
        if (onMeasureChanged) onMeasureChanged();
        repaint();
    };
    addAndMakeVisible (m_measureBtn);

    m_freezeBtn.onClick = [this]
    {
        if (m_hasFrozen) m_hasFrozen = false; else doFreeze();
        m_freezeBtn.setToggleState (m_hasFrozen, juce::dontSendNotification);
        m_freezeBtn.setButtonText (m_hasFrozen ? "Frozen" : "Freeze");
        repaint();
    };
    addAndMakeVisible (m_freezeBtn);
}

void TransferView::doFreeze()
{
    m_frozenOut   = m_dyn.outDb;
    m_frozenValid = m_dyn.valid;
    m_hasFrozen   = true;
}

void TransferView::freezeForTest() { doFreeze(); repaint(); }

void TransferView::mouseMove (const juce::MouseEvent& e)
{
    if (m_cursor.move (e.position, classicPlot().contains (e.position))) repaint();
}

void TransferView::mouseExit (const juce::MouseEvent&)
{
    if (m_cursor.exit()) repaint();
}

void TransferView::mouseDown (const juce::MouseEvent& e)
{
    if (m_cursor.down (e.position, classicPlot().contains (e.position))) repaint();
}

void TransferView::resized()
{
    m_measureBtn.setBounds (getWidth() - 90, PnsTheme::kPaddingSmall,
                            78, PnsTheme::kButtonHeight);
    m_freezeBtn .setBounds (getWidth() - 90 - 84, PnsTheme::kPaddingSmall,
                            78, PnsTheme::kButtonHeight);
}

void TransferView::update()
{
    m_proc.getDynamics (m_dyn);
}

void TransferView::paint (juce::Graphics& g)
{
    g.fillAll (m_style.background);

    const auto p = classicPlot();
    if (! p.isValid()) return;
    const auto pr = p.rect();

    p.drawTitle (g, "Output level vs input level", "transfer curve, dB");
    p.drawWell (g);

    std::vector<pns::plot::Tick> ticks;
    for (int v = (int) kLoDb; v <= (int) kHiDb; v += 10)
        ticks.push_back ({ (double) v, juce::String (v) });
    p.drawYGrid (g, ticks);
    p.drawXGrid (g, ticks);

    // Unity (no-change) reference diagonal.
    g.setColour (m_style.zeroLine);
    g.drawLine (p.x (kLoDb), p.y (kLoDb), p.x (kHiDb), p.y (kHiDb), 1.0f);

    auto buildPath = [&] (const std::array<float, kBins>& out,
                          const std::array<bool, kBins>& valid, int& count) -> juce::Path
    {
        juce::Path path;
        bool started = false;
        count = 0;
        for (int b = 0; b < kBins; ++b)
        {
            if (! valid[(size_t) b]) continue;
            const float inDb  = PlugNspectrPostProcessor::kDynMinDb
                              + (float) b * PlugNspectrPostProcessor::kDynBinW;
            const float x = p.x (inDb), y = p.y (juce::jlimit (kLoDb, kHiDb, out[(size_t) b]));
            if (! started) { path.startNewSubPath (x, y); started = true; }
            else             path.lineTo (x, y);
            ++count;
        }
        return path;
    };

    // Frozen reference (dimmed) under the live curve.
    if (m_hasFrozen)
    {
        int fc = 0;
        const juce::Path fp = buildPath (m_frozenOut, m_frozenValid, fc);
        if (fc > 1) p.strokeLine (g, fp, m_style.reference.withAlpha (0.5f), 1.0f, false);
    }

    int nValid = 0;
    const juce::Path path = buildPath (m_dyn.outDb, m_dyn.valid, nValid);
    if (nValid > 1)
        p.strokeLine (g, path, m_style.post, 1.5f, m_style.glow);

    // Cursor readout — input level → output level / gain reduction.
    if (nValid > 1 && m_cursor.x >= 0.0f)
    {
        const float cx = juce::jlimit (pr.getX(), pr.getRight(), m_cursor.x);
        const float inDb = (float) p.xValueAt (cx);
        const int b = juce::jlimit (0, kBins - 1,
                                    (int) std::lround ((inDb - PlugNspectrPostProcessor::kDynMinDb)
                                                       / PlugNspectrPostProcessor::kDynBinW));
        if (m_dyn.valid[(size_t) b])
        {
            const float outDb = juce::jlimit (kLoDb, kHiDb, m_dyn.outDb[(size_t) b]);
            juce::StringArray rows;
            rows.add (juce::String (inDb, 1) + " dB in");
            rows.add (juce::String (outDb, 1) + " dB out");
            rows.add ("GR " + juce::String (inDb - outDb, 1) + " dB");
            p.drawCursorLine (g, cx, { { p.y (outDb), m_style.post } });
            p.drawCursorBox (g, cx, pr.getY() + 6.0f, 104.0f, rows, m_cursor.locked, pr.getRight());
        }
    }

    p.drawOutline (g);

    if (nValid < 2)
    {
        g.setFont (PnsTheme::fontPrimary());
        g.setColour (m_style.legendText);
        g.drawText ("Press Measure (top right) - Pre ramps a tone up in level to map how hard your plugin compresses",
                    getLocalBounds().reduced (20), juce::Justification::centred);
    }
}

PnsTheme::Summary TransferView::summary() const
{
    using P = PlugNspectrPostProcessor;
    int first = -1, last = -1;
    for (int b = 0; b < kBins; ++b)
        if (m_dyn.valid[(size_t) b]) { if (first < 0) first = b; last = b; }
    if (first < 0 || last - first < 2)
        return { "Press Measure  -  Pre ramps a tone up in level to map how hard your plugin compresses." };

    auto inDb = [] (int b) { return P::kDynMinDb + (float) b * P::kDynBinW; };
    // Gain reduction relative to the quietest point, so make-up gain doesn't read as compression.
    const float offset = inDb (first) - m_dyn.outDb[(size_t) first];
    auto grAt = [&] (int b) { return (inDb (b) - m_dyn.outDb[(size_t) b]) - offset; };

    int knee = -1;
    for (int b = first; b <= last; ++b)
        if (m_dyn.valid[(size_t) b] && grAt (b) > 1.0f) { knee = juce::jmax (first, b - 1); break; }
    if (knee < 0)
        return { "No compression across the measured range  -  " + juce::String (juce::roundToInt (inDb (first)))
                 + " to " + juce::String (juce::roundToInt (inDb (last))) + " dB", false, "Ratio", "1.0", ":1" };

    const float dIn  = inDb (last) - inDb (knee);
    const float dOut = m_dyn.outDb[(size_t) last] - m_dyn.outDb[(size_t) knee];
    const juce::String ratio = dOut <= 0.1f ? juce::String ("limiting (output stops rising)")
                                            : "ratio about " + juce::String (dIn / dOut, 1) + ":1";
    return { "Starts compressing near " + juce::String (juce::roundToInt (inDb (knee))) + " dB  -  " + ratio,
             false, "Ratio", dOut <= 0.1f ? juce::String ("Limit") : juce::String (dIn / dOut, 1),
             dOut <= 0.1f ? "" : ":1" };
}

//==============================================================================
void TransferView::saveState (juce::ValueTree& v) const
{
    v.setProperty ("frozen", m_hasFrozen, nullptr);
    if (! m_hasFrozen) { v.removeProperty ("frozenCurve", nullptr); v.removeProperty ("frozenValid", nullptr); return; }
    v.setProperty ("frozenCurve", pns::state::encodeFloats (m_frozenOut.data(), m_frozenOut.size()), nullptr);
    v.setProperty ("frozenValid", pns::state::encodeBools (m_frozenValid), nullptr);
}

void TransferView::loadState (const juce::ValueTree& v)
{
    std::vector<float> curve;
    auto valid = m_frozenValid;
    m_hasFrozen = (bool) v.getProperty ("frozen", false)
               && pns::state::decodeFloats (v["frozenCurve"].toString(), curve, (size_t) kBins)
               && pns::state::decodeBools (v["frozenValid"].toString(), valid);
    if (m_hasFrozen)
    {
        std::copy (curve.begin(), curve.end(), m_frozenOut.begin());
        m_frozenValid = valid;
    }
    m_freezeBtn.setToggleState (m_hasFrozen, juce::dontSendNotification);
    m_freezeBtn.setButtonText (m_hasFrozen ? "Frozen" : "Freeze");
    repaint();
}
