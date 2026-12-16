#include "NullView.h"

#include <climits>
#include <cmath>

namespace
{
constexpr double kLoHz = 20.0, kHiHz = 20000.0;

float freqToX (double f, juce::Rectangle<float> r)
{
    const double t = std::log10 (juce::jlimit (kLoHz, kHiHz, f) / kLoHz) / std::log10 (kHiHz / kLoHz);
    return r.getX() + (float) t * r.getWidth();
}
double xToFreq (float x, juce::Rectangle<float> r)
{
    const double t = juce::jlimit (0.0, 1.0, (double) ((x - r.getX()) / r.getWidth()));
    return kLoHz * std::pow (kHiHz / kLoHz, t);
}
} // namespace

NullView::NullView (PlugNspectrPostProcessor& p) : m_proc (p)
{
    // Same safety styling as the stimulus buttons: it changes what the
    // track plays.
    m_listenBtn.setClickingTogglesState (true);
    m_listenBtn.getProperties().set ("armed", true);
    m_listenBtn.setTooltip ("Post's output becomes the difference: what the plugin changed, matched in delay and level");
    m_listenBtn.onClick = [this] { if (onListenChanged) onListenChanged(); repaint(); };
    addAndMakeVisible (m_listenBtn);

    m_resetBtn.setTooltip ("Restart the average, for example after changing the plugin's settings");
    m_resetBtn.onClick = [this] { m_proc.resetNull(); };
    addAndMakeVisible (m_resetBtn);
}

void NullView::resized()
{
    m_listenBtn.setBounds (getWidth() - 166, PnsTheme::kPaddingSmall, 154, PnsTheme::kButtonHeight);
    m_resetBtn .setBounds (getWidth() - 166 - 90, PnsTheme::kPaddingSmall, 84, PnsTheme::kButtonHeight);
}

void NullView::update()
{
    m_proc.getNull (m_res);
}

juce::Rectangle<float> NullView::plotArea() const
{
    auto a = getLocalBounds().toFloat().reduced (8.0f);
    a.removeFromTop ((float) PnsTheme::kButtonHeight + 4.0f + 16.0f);
    constexpr float kML = 44.0f, kMR = 12.0f, kMB = 20.0f;
    return { a.getX() + kML, a.getY(), a.getWidth() - kML - kMR, a.getHeight() - kMB };
}

void NullView::mouseMove (const juce::MouseEvent& e) { if (m_cursor.move (e.position, plotArea().contains (e.position))) repaint(); }
void NullView::mouseExit (const juce::MouseEvent&)   { if (m_cursor.exit()) repaint(); }
void NullView::mouseDown (const juce::MouseEvent& e) { if (m_cursor.down (e.position, plotArea().contains (e.position))) repaint(); }

void NullView::paint (juce::Graphics& g)
{
    g.fillAll (PnsTheme::kBgDark);
    const auto plot = plotArea();
    if (plot.getWidth() <= 0.0f || plot.getHeight() <= 0.0f) return;
    const float px = plot.getX(), py = plot.getY(), pw = plot.getWidth(), ph = plot.getHeight();
    auto Y = [&] (float db) { return py + ph * (kTopDb - juce::jlimit (kBottomDb, kTopDb, db)) / (kTopDb - kBottomDb); };

    // The curve is the difference left after matching delay AND gain: say so,
    // since the fitted gain comes from the music (#53).
    PnsTheme::drawPanelTitle (g, { px - 40.0f, py - 16.0f, pw + 40.0f, 13.0f },
                              "What the plugin changed",
                              "Post minus Pre after matching delay and level (|H - g|), dB relative to Pre");
    PnsTheme::drawPlotCard (g, plot);

    for (float v = 0.0f; v >= kBottomDb; v -= 30.0f)
    {
        const float gy = Y (v);
        g.setColour (v == 0.0f ? PnsTheme::kZeroLine : PnsTheme::kGridLine);
        g.drawHorizontalLine (juce::roundToInt (gy), px, px + pw);
        g.setColour (PnsTheme::kGridLabel);
        g.drawText (juce::String (juce::roundToInt (v)), (int) px - 44, juce::roundToInt (gy) - 6, 40, 12,
                    juce::Justification::centredRight);
    }
    for (double f : { 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0 })
    {
        const float gx = freqToX (f, plot);
        g.setColour (PnsTheme::kGridLine);
        g.drawVerticalLine (juce::roundToInt (gx), py, py + ph);
        g.setColour (PnsTheme::kGridLabel);
        g.drawText (f >= 1000.0 ? juce::String (juce::roundToInt (f / 1000.0)) + "k" : juce::String ((int) f),
                    juce::roundToInt (gx) - 14, juce::roundToInt (py + ph) + 1, 28, 11, juce::Justification::centred);
    }

    if (! showing())
    {
        g.setFont (PnsTheme::fontPrimary());
        g.setColour (PnsTheme::kTextSecondary);
        g.drawText (summary().text, plot.reduced (20.0f).toNearestInt(), juce::Justification::centred);
        return;
    }

    // Thousands of bins onto a few hundred pixels: average the power of the
    // bins in each pixel column.
    const auto& v = m_res.relativeDb;
    const double binHz = m_res.sampleRate / pns::NullEngine::kFftSize;
    juce::Path path;
    bool started = false;
    int col = INT_MIN, cnt = 0;
    double sp = 0.0;
    auto emit = [&]
    {
        if (cnt == 0) return;
        const float db = (float) (10.0 * std::log10 (juce::jmax (sp / cnt, 1.0e-30)));
        const float x = px + (float) col + 0.5f, y = Y (db);
        if (! started) { path.startNewSubPath (x, y); started = true; } else path.lineTo (x, y);
    };
    for (size_t k = 1; k < v.size(); ++k)
    {
        const double f = (double) k * binHz;
        if (f < kLoHz) continue;
        if (f > juce::jmin (kHiHz, 0.5 * m_res.sampleRate)) break;
        const int c = (int) (freqToX (f, plot) - px);
        if (c != col) { emit(); col = c; cnt = 0; sp = 0.0; }
        sp += std::pow (10.0, v[k] / 10.0);
        ++cnt;
    }
    emit();
    PnsTheme::drawGlowLine (g, path, PnsTheme::kColorPost, 1.5f);

    if (m_cursor.x >= 0.0f)
    {
        const double f = xToFreq (m_cursor.x, plot);
        const size_t k = (size_t) juce::jlimit (1, (int) v.size() - 1, (int) std::lround (f / binHz));
        juce::StringArray rows;
        rows.add (PnsTheme::fmtHz (f));
        rows.add (juce::String (v[k], 1) + " dB");
        drawCursorChip (g, plot, m_cursor.x, Y (v[k]), PnsTheme::kColorPost, rows, m_cursor.locked);
    }
}

PnsTheme::Summary NullView::summary() const
{
    if (! m_lagLocked)
        return { "Finding the plugin's delay  -  play music with some movement; the null needs Pre and Post lined up" };
    const auto h = pns::nullHeadline (m_res);
    if (! h.hasDepth) return { h.text };
    return { h.text, false, "Null depth", juce::String (juce::roundToInt (h.depthDb)), "dB" };
}
