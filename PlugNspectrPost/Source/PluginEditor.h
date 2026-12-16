/*
  ==============================================================================
    PlugNspectrPost  –  PluginEditor.h

    Two-tab editor:
      Tab 0 "Spectrum"  — dual FFT spectrum analyzer (PRE blue, POST orange,
                          Avg cyan) with EMA smoothing + peak hold
      Tab 1 "Dynamics"  — waveform comparison (top) + GR scrolling meter (bottom)
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PlugNspectrTheme.h"
#include "PnsNames.h"
#include "PluginProcessor.h"
#include "PostTabs.h"

// (logo is embedded in PnsLogoData.h — no Projucer BinaryData dependency)

//==============================================================================
// InfoButton — a small circled "i" that opens the About modal.
//==============================================================================
class InfoButton : public juce::Button
{
public:
    InfoButton() : juce::Button ("About") { setTooltip (juce::String ("About ") + PnsNames::kProduct); }
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto b = getLocalBounds().toFloat();
        const float d = juce::jmin (b.getWidth(), b.getHeight()) - 2.0f;
        const auto circ = juce::Rectangle<float> (d, d).withCentre (b.getCentre());
        const float cx = circ.getCentreX(), cy = circ.getCentreY();

        g.setColour ((over || down) ? PnsTheme::kAccentPrimary : PnsTheme::kTextPrimary);
        g.drawEllipse (circ, 1.5f);

        // Lowercase "i" as a dot + stem (filled shapes) so it stays crisp + bold here.
        const float dotD  = juce::jmax (2.2f, d * 0.20f);
        const float stemW = juce::jmax (2.0f, d * 0.18f);
        g.fillEllipse (cx - dotD * 0.5f, cy - d * 0.29f, dotD, dotD);                  // dot
        g.fillRoundedRectangle (cx - stemW * 0.5f, cy - d * 0.07f, stemW, d * 0.34f,   // stem
                                stemW * 0.5f);
    }
};

//==============================================================================
// AboutOverlay — dark scrim + centred card (Softube-style). Content is iterated
// on later; for now it shows the logo, name, version/format/OS, placeholder
// action buttons, and a copyright line. Click the scrim or the X to dismiss.
//==============================================================================
class AboutOverlay : public juce::Component
{
public:
    AboutOverlay()
    {
        addAndMakeVisible (m_close);
        m_close.setButtonText ("X");
        m_close.onClick = [this] { setVisible (false); };

        m_manual.setButtonText ("Open Manual");
        m_manual.onClick = []
        {
            juce::URL ("https://github.com/kevin-jenkins/PlugNspectr/blob/main/README.md")
                .launchInDefaultBrowser();
        };
        addAndMakeVisible (m_manual);
    }

    void setLogo (const juce::Image& img) { m_logo = img; }
    void setSystemInfo (juce::String version, juce::String format, juce::String os)
    { m_version = std::move (version); m_format = std::move (format); m_os = std::move (os); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colours::black.withAlpha (0.72f));   // scrim

        const auto card = cardBounds();
        g.setColour (PnsTheme::kBgPanel);
        g.fillRoundedRectangle (card.toFloat(), 10.0f);
        g.setColour (PnsTheme::kBorderSubtle);
        g.drawRoundedRectangle (card.toFloat().reduced (0.5f), 10.0f, 1.0f);

        const auto c = card.reduced (28, 22);

        if (m_logo.isValid())
        {
            const float lw = 150.0f, lh = lw * (float) m_logo.getHeight() / (float) m_logo.getWidth();
            g.drawImage (m_logo, { (float) c.getCentreX() - lw * 0.5f, (float) c.getY(), lw, lh });
        }

        g.setColour (PnsTheme::kTextPrimary);
        g.setFont (juce::Font (juce::FontOptions().withHeight (26.0f)).boldened());
        g.drawText (PnsNames::kProduct, c.getX(), c.getY() + 66, c.getWidth(), 32, juce::Justification::centred);

        struct Row { const char* k; const juce::String& v; };
        const Row rows[] = { { "Version", m_version }, { "Format", m_format }, { "OS", m_os } };
        int y = c.getY() + 118;
        g.setFont (PnsTheme::fontPrimary());
        for (const auto& r : rows)
        {
            g.setColour (PnsTheme::kTextSecondary);
            g.drawText (r.k, c.getX(), y, c.getWidth() / 2 - 8, 20, juce::Justification::centredRight);
            g.setColour (PnsTheme::kTextPrimary);
            g.drawText (r.v, c.getX() + c.getWidth() / 2 + 8, y, c.getWidth() / 2, 20, juce::Justification::centredLeft);
            y += 26;
        }

        g.setColour (PnsTheme::kTextSecondary);
        g.setFont (PnsTheme::fontLabel());
        g.drawText (juce::CharPointer_UTF8 ("\xc2\xa9 2026 Biltroy Audio. All rights reserved."),
                    c.getX(), card.getBottom() - 34, c.getWidth(), 16, juce::Justification::centred);
    }

    void resized() override
    {
        const auto card = cardBounds();
        m_close.setBounds (card.getRight() - 30, card.getY() + 8, 22, 22);

        constexpr int bw = 132, bh = 30;
        m_manual.setBounds (card.getCentreX() - bw / 2, card.getBottom() - 70, bw, bh);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! cardBounds().contains (e.getPosition())) setVisible (false);   // click outside → close
    }

private:
    juce::Rectangle<int> cardBounds() const
    { return juce::Rectangle<int> (380, 430).withCentre (getLocalBounds().getCentre()); }

    juce::Image      m_logo;
    juce::String     m_version { "1.0.0" }, m_format { "VST3" }, m_os { "Windows" };
    juce::TextButton m_close, m_manual;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AboutOverlay)
};

//==============================================================================
// DockTab — one tab in the bottom dock: a line icon over a short label, on a
// rounded highlight when selected. Icons are drawn on a 24-unit grid so they
// scale with the button.
//==============================================================================
class DockTab : public juce::Button
{
public:
    enum Icon { Tone, Dynamics, Waveform, Stereo, Null, Harmonics, EqCurve, Compression, AttackRelease, Distortion };

    DockTab (const juce::String& label, Icon icon) : juce::Button (label), m_icon (icon) {}

    void setActive (bool a) { if (m_active != a) { m_active = a; repaint(); } }
    static constexpr float kLabelMinScale = 0.7f;   // how far a label may squeeze to fit

    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto b = getLocalBounds().toFloat().reduced (2.0f, 4.0f);
        if (m_active || over || down)
        {
            g.setColour (m_active ? PnsTheme::kBgWidget : PnsTheme::kBgWidget.withAlpha (0.5f));
            g.fillRoundedRectangle (b, 10.0f);
        }
        const auto col = m_active ? PnsTheme::kTextPrimary
                       : over     ? PnsTheme::kTextPrimary.withAlpha (0.85f)
                                  : PnsTheme::kTextSecondary;

        constexpr float iconSz = 22.0f;
        const auto ib = juce::Rectangle<float> (iconSz, iconSz)
                            .withCentre ({ b.getCentreX(), b.getY() + 8.0f + iconSz * 0.5f });
        g.setColour (m_active ? PnsTheme::kAccentPrimary : col);
        g.strokePath (iconPath().createPathWithRoundedCorners (1.0f),
                      juce::PathStrokeType (1.7f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                      juce::AffineTransform::scale (iconSz / 24.0f).translated (ib.getX(), ib.getY()));

        g.setColour (col);
        g.setFont (PnsTheme::fontLabel());
        // Fitted: at the minimum window width the longest labels squeeze a
        // little rather than clip.
        g.drawFittedText (getButtonText(), b.withTrimmedTop (iconSz + 12.0f).withHeight (16.0f).toNearestInt(),
                          juce::Justification::centred, 1, kLabelMinScale);
    }

private:
    juce::Path iconPath() const
    {
        juce::Path p;
        auto poly = [&p] (std::initializer_list<float> xy)
        {
            auto it = xy.begin();
            p.startNewSubPath (it[0], it[1]);
            for (size_t i = 2; i + 1 < xy.size(); i += 2) p.lineTo (it[i], it[i + 1]);
        };
        switch (m_icon)
        {
            case Tone:          poly ({ 3,17, 7,11, 11,14, 15,6, 19,11, 21,9 }); break;
            case Dynamics:      poly ({ 3,12, 6,12, 8,6, 11,18, 14,9, 16,12, 21,12 }); break;
            case Waveform:      p.startNewSubPath (3, 12);
                                p.cubicTo (5, 4, 8, 4, 10, 12);
                                p.cubicTo (12, 20, 15, 20, 17, 12);
                                p.cubicTo (18, 8, 20, 8, 21, 10); break;
            case Stereo:        p.addEllipse (4, 7, 10, 10); p.addEllipse (10, 7, 10, 10); break;
            case Null:          p.addEllipse (5, 5, 14, 14); poly ({ 4,20, 20,4 }); break;
            case Harmonics:     poly ({ 5,20, 5,6 }); poly ({ 10,20, 10,12 }); poly ({ 15,20, 15,9 }); poly ({ 20,20, 20,15 }); break;
            case EqCurve:       p.startNewSubPath (3, 15);
                                p.cubicTo (8, 15, 8, 8, 12, 8);
                                p.cubicTo (16, 8, 16, 15, 21, 15); break;
            case Compression:   poly ({ 4,20, 12,12, 20,9 }); poly ({ 4,20, 20,4 }); break;
            case AttackRelease: poly ({ 3,18, 7,18, 9,6, 15,6, 19,18, 21,18 }); break;
            case Distortion:    poly ({ 3,17, 21,17 }); p.startNewSubPath (3, 17); p.quadraticTo (15, 16, 21, 5); break;
        }
        return p;
    }

    Icon m_icon;
    bool m_active = false;
};

//==============================================================================
// Main editor: the headline block on top, the active tab's view (PostTabs) in
// the middle, and the tab dock (LISTEN / TEST) with the tone controls along the
// bottom. It draws and forwards input; PostTabs holds what the tabs do.
//==============================================================================
class PlugNspectrPostEditor : public juce::AudioProcessorEditor,
                              public PostTabIds,
                              private juce::Timer
{
public:
    explicit PlugNspectrPostEditor (PlugNspectrPostProcessor& p);
    ~PlugNspectrPostEditor() override;

    void paint   (juce::Graphics& g) override;
    void resized ()                   override;

    // Test seams for the offline render harness.
    void selectTabForTest     (int index) { m_content.switchTab (index); }
    void tickForTest()                    { timerCallback(); }   // one 60 Hz tick, no message loop
    void freezeLinearForTest()            { m_content.linearView().freezeForTest(); }
    void armMeasureForTest()              { m_content.linearView().setMeasureForTest (true); m_content.writeCmdBlock(); repaint(); }
    void setLinearCurvesForTest (int c)   { m_content.linearView().setCurvesForTest (c); }
    void setLinearFftSizeForTest (int n)  { m_content.linearView().setFftSizeForTest (n); }
    bool isStimulusActiveForTest() const  { return m_content.isStimulusActive(); }
    void setLinearCursorForTest (int x)   { auto& v = m_content.linearView();   v.setCursorForTest (x); v.repaint(); }
    void setTransferCursorForTest (int x) { auto& v = m_content.transferView(); v.setCursorForTest (x); v.repaint(); }
    void setEnvelopeCursorForTest (int x) { auto& v = m_content.envelopeView(); v.setCursorForTest (x); v.repaint(); }
    void setThdCursorForTest (int x)      { auto& v = m_content.thdView();      v.setCursorForTest (x); v.repaint(); }
    void setNullListenForTest (bool on)   { m_content.nullView().setListenForTest (on); }
    void setNullLagLockedForTest (bool l) { m_content.setNullLagLockedForTest (l); }
    void setNullResultForTest (const pns::NullEngine::Result& r) { m_content.nullView().setResultForTest (r); }
    PnsTheme::Summary summaryForTest() const { return m_content.currentSummary(); }
    juce::String delayNoteForTest() const { return m_content.delayNote(); }   // the note over the alignment tabs
    juce::Rectangle<int> dockTabBoundsForTest (int i) const { return m_tabs[i]->getBounds(); }
    int  toneControlsLeftForTest() const  { return m_toneFreqSlider.getX(); }
    void freezeTransferForTest()          { m_content.transferView().freezeForTest(); }
    void freezeThdForTest()               { m_content.thdView().freezeForTest(); }
    void showAboutForTest()               { m_about.setVisible (true); m_about.toFront (true); }
    int  activeTabForTest() const         { return m_content.activeTab(); }
    void updateLinearForTest()            { m_content.linearView().update(); }
    int  linearCurvesForTest() const      { return m_content.linearView().curvesMode(); }
    bool linearFrozenForTest() const      { return m_content.linearView().hasFrozen(); }
    bool transferFrozenForTest()          { return m_content.transferView().hasFrozen(); }
    bool thdFrozenForTest()               { return m_content.thdView().hasFrozen(); }
    void setToneFreqForTest (double hz)   { m_toneFreqSlider.setValue (hz, juce::sendNotificationSync); }
    void setToneLevelForTest (double db)  { m_toneLevelSlider.setValue (db, juce::sendNotificationSync); }
    ThdSweepView& thdViewForTest()        { return m_content.thdView(); }
    void pushStateForTest()               { m_content.pushState (getWidth(), getHeight()); }
    double toneFreqForTest() const        { return m_content.toneFreq(); }
    void openDynamicsOptionsForTest()     { m_content.dynamicsView().openOptionsForTest(); }
    // The views that react to the test tone (Harmonics draws only while it's on),
    // without sending a command to a Pre that isn't there.
    void setToneActiveForTest (bool on)   { m_content.setToneActive (on); }

private:
    void timerCallback      () override;
    void paintOverChildren  (juce::Graphics& g) override;
    void applyHostState();
    void applyWindowSize (const juce::ValueTree& ui);
    bool m_sizeApplied = false;   // saved window size is applied once, on open

    void onTabChanged();
    void onStimulusChanged();
    void updateSetupWarning();
    void stepOverlay();
    void paintHeadline (juce::Graphics& g);
    void paintDock (juce::Graphics& g);
    void layoutHeader();
    void layoutDock();

    PlugNspectrPostProcessor& audioProcessor;

    // Dock tabs, indexed by Tab. LISTEN tabs first, then TEST (kFirstMeasTab..).
    juce::OwnedArray<DockTab> m_tabs;
    int              m_dockDividerX = 0;        // between the LISTEN and TEST groups
    int              m_logoX        = 0;        // header logo, left of the L+R / Side selector
    juce::Rectangle<int> m_freqText, m_levelText;   // tone readouts beside their knobs
    int              m_tickCounter = 0;

    // "No Pre" overlay animation state
    float m_overlayAlpha  = 0.0f;   // current rendered alpha (0=hidden, 1=fully visible)
    float m_overlayTarget = 0.0f;   // desired alpha (animated toward each tick)
    juce::String m_setupWarning;    // a setup problem to fix (amber strip), or empty
    float m_pulsePhase    = 0.0f;   // 0-2pi, for the pulsing search dot

    // ── Dock: test tone controls
    juce::Slider     m_toneFreqSlider;
    juce::Slider     m_toneLevelSlider;
    juce::TextButton m_toneBtn { "Test Tone" };

    // Header channel selector: L+R (combined) / L / R / Side (L-R)/2, all
    // analysis. The test signals follow it (Side sends them anti-phase, L or R
    // to that channel only) so every test tab measures what you are looking at.
    juce::TextButton m_chLR { "L+R" }, m_chL { "L" }, m_chR { "R" }, m_chSide { "Side" };
    void updateChannelSelector();   // greyed where it doesn't apply
    void syncChannelSelector();     // shows the processor's channel

    PnsLookAndFeel    m_laf;
    juce::Image       m_pnsLogo;
    PostTabs          m_content;

    InfoButton        m_infoBtn;     // top-right "i": opens the About modal
    AboutOverlay      m_about;       // dark scrim + card

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PlugNspectrPostEditor)
};
