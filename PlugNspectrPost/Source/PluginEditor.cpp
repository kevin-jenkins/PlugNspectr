/*
  ==============================================================================
    PlugNspectrPost  –  PluginEditor.cpp
  ==============================================================================
*/

#include "PluginEditor.h"
#include "PnsLogoData.h"
#include <cmath>
#include <algorithm>
#include <set>

//==============================================================================
PlugNspectrPostEditor::PlugNspectrPostEditor (PlugNspectrPostProcessor& p)
    : AudioProcessorEditor (&p),
      audioProcessor (p),
      m_content (p)
{
    setLookAndFeel (&m_laf);

    m_pnsLogo = juce::ImageCache::getFromMemory (kPnsLogoPng, kPnsLogoPngSize);

    {
        struct Def { const char* label; DockTab::Icon icon; };
        const Def defs[TabCount] = {
            { "Tone",       DockTab::Tone        }, { "Dynamics",   DockTab::Dynamics      },
            { "Waveform",   DockTab::Waveform    }, { "Stereo",     DockTab::Stereo        },
            { "Null",       DockTab::Null        },
            { "Harmonics",  DockTab::Harmonics   }, { "EQ curve",   DockTab::EqCurve       },
            { "Compression",DockTab::Compression }, { "Attack/Rel", DockTab::AttackRelease },
            { "Distortion", DockTab::Distortion  } };
        for (int i = 0; i < TabCount; ++i)
        {
            auto* t = m_tabs.add (new DockTab (defs[i].label, defs[i].icon));
            t->setTooltip (PostTabs::tabQuestion (i));
            t->onClick = [this, i] { m_content.switchTab (i); };
            addAndMakeVisible (t);
        }
    }

    addAndMakeVisible (m_content);
    m_content.onTabChanged      = [this] { onTabChanged(); };
    m_content.onStimulusChanged = [this] { onStimulusChanged(); };
    m_content.onHeadlineChanged = [this] { repaint (0, 0, getWidth(), PnsTheme::kHeroHeight); };

    // ── Dock — test-tone frequency knob ────────────────────────────────────
    m_toneFreqSlider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    m_toneFreqSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    {
        const auto r = PostTabs::toneHzRange();   // full audio band
        m_toneFreqSlider.setRange (r.start, r.end, r.interval);
    }
    m_toneFreqSlider.setSkewFactorFromMidPoint (1000.0);
    m_toneFreqSlider.setValue (m_content.toneFreq(), juce::dontSendNotification);
    m_toneFreqSlider.onValueChange = [this]
    {
        m_content.setToneFreq (m_toneFreqSlider.getValue());
        repaint();   // update the tone readout
    };
    addAndMakeVisible (m_toneFreqSlider);

    // ── Dock — test-tone level ───────────────────────────────────
    m_toneLevelSlider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    m_toneLevelSlider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    {
        const auto r = PostTabs::toneDbRange();
        m_toneLevelSlider.setRange (r.start, r.end, r.interval);
    }
    m_toneLevelSlider.setValue (m_content.toneLevel(), juce::dontSendNotification);
    m_toneLevelSlider.onValueChange = [this]
    {
        m_content.setToneLevel (m_toneLevelSlider.getValue());
        repaint();
    };
    addAndMakeVisible (m_toneLevelSlider);

    // ── Dock — test-tone button ──────────────────────────────────
    m_toneBtn.setToggleable (true);
    m_toneBtn.getProperties().set ("armed", true);
    m_toneBtn.setToggleState (false, juce::dontSendNotification);
    m_toneBtn.onClick = [this] { m_content.setToneActive (! m_content.toneActive()); };
    addAndMakeVisible (m_toneBtn);

    // ── Header — L+R / L / R / Side segmented channel selector (all analysis) ─
    {
        using P = PlugNspectrPostProcessor;
        juce::TextButton* segs[4] = { &m_chLR, &m_chL, &m_chR, &m_chSide };
        const int modes[4] = { P::ChanLR, P::ChanL, P::ChanR, P::ChanSide };
        const char* tip[4] = { "L+R \xe2\x80\x94 both channels combined, (L+R)/2; test signals play on both",
                               "L \xe2\x80\x94 left only; test signals play on the left only",
                               "R \xe2\x80\x94 right only; test signals play on the right only",
                               "Side \xe2\x80\x94 stereo difference, (L-R)/2; test signals play anti-phase" };
        for (int i = 0; i < 4; ++i)
        {
            segs[i]->setClickingTogglesState (true);
            segs[i]->setRadioGroupId (7001);
            segs[i]->setTooltip (tip[i]);
            segs[i]->setColour (juce::TextButton::buttonOnColourId,  PnsTheme::kAccentPrimary.withAlpha (0.22f));
            segs[i]->setColour (juce::TextButton::textColourOnId,    PnsTheme::kAccentPrimary);
            segs[i]->setColour (juce::TextButton::textColourOffId,   PnsTheme::kTextSecondary);
            const int mode = modes[i];
            segs[i]->onClick = [this, mode] { audioProcessor.setChannelMode (mode); m_content.writeCmdBlock(); };
            addAndMakeVisible (segs[i]);
            if (mode == audioProcessor.getChannelMode())
                segs[i]->setToggleState (true, juce::dontSendNotification);
        }
    }

    // ── About modal + the info icon that opens it ──────────────────────────
    m_infoBtn.onClick = [this] { m_about.setVisible (true); m_about.toFront (true); };
    addAndMakeVisible (m_infoBtn);

    m_about.setLogo (m_pnsLogo);
#ifdef JucePlugin_VersionString
    m_about.setSystemInfo (JucePlugin_VersionString,   // from the .jucer / CMake project version
#else
    m_about.setSystemInfo ("dev",                       // tools builds (render harness) carry no version
#endif
                           juce::AudioProcessor::getWrapperTypeDescription (audioProcessor.wrapperType),
                           juce::SystemStats::getOperatingSystemName());
    addChildComponent (m_about);   // hidden until the info icon is clicked

    m_content.switchTab (0);

    setSize (1280, 800);
    setResizable (true, true);
    setResizeLimits (960, 600, 2560, 1600);   // 960 still fits the ten dock tabs + tone controls
    applyHostState();   // the project's saved tab, tone, view options and frozen curves
    startTimerHz (60);
}

PlugNspectrPostEditor::~PlugNspectrPostEditor()
{
    m_content.pushState (getWidth(), getHeight());   // the processor keeps it for the project and the next editor
    // m_content stops every test signal, the null and the gates as it goes.
    setLookAndFeel (nullptr);
    stopTimer();
}

//──────────────────────────────────────────────────────────────────────────────
// Saved state (kevin-jenkins/biltroy-bench-backlog#13): PostTabs keeps the tab,
// tone and view settings; the window adds its size and its channel buttons.
void PlugNspectrPostEditor::applyHostState()
{
    const auto ui = m_content.applyHostState();
    syncChannelSelector();
    m_toneFreqSlider .setValue (m_content.toneFreq(),  juce::dontSendNotification);
    m_toneLevelSlider.setValue (m_content.toneLevel(), juce::dontSendNotification);
    applyWindowSize (ui);
    updateChannelSelector();
    m_content.writeCmdBlock();
    repaint();
}

// Window size: only when the editor opens (a preset load must not resize
// an open window), and never larger than the screen it will open on.
void PlugNspectrPostEditor::applyWindowSize (const juce::ValueTree& ui)
{
    if (! m_sizeApplied && ui.hasProperty ("width") && ui.hasProperty ("height"))
    {
        int maxW = 2560, maxH = 1600;
        if (auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        {
            maxW = juce::jmax (960, d->userArea.getWidth()  - 40);
            maxH = juce::jmax (600, d->userArea.getHeight() - 80);
        }
        setSize (juce::jlimit (960, juce::jmin (2560, maxW), (int) ui["width"]),
                 juce::jlimit (600, juce::jmin (1600, maxH), (int) ui["height"]));
    }
    m_sizeApplied = true;
}

void PlugNspectrPostEditor::syncChannelSelector()
{
    using P = PlugNspectrPostProcessor;
    const int mode = audioProcessor.getChannelMode();
    m_chLR  .setToggleState (mode == P::ChanLR,   juce::dontSendNotification);
    m_chL   .setToggleState (mode == P::ChanL,    juce::dontSendNotification);
    m_chR   .setToggleState (mode == P::ChanR,    juce::dontSendNotification);
    m_chSide.setToggleState (mode == P::ChanSide, juce::dontSendNotification);
}

void PlugNspectrPostEditor::updateChannelSelector()
{
    const bool on = m_content.channelChoiceApplies();
    for (auto* b : { &m_chLR, &m_chL, &m_chR, &m_chSide })
    {
        b->setEnabled (on);
        b->setAlpha (on ? 1.0f : 0.4f);
    }
}

void PlugNspectrPostEditor::onTabChanged()
{
    const int index = m_content.activeTab();
    for (int i = 0; i < TabCount; ++i)
        m_tabs[i]->setActive (i == index);

    // Hide rather than grey out: a dimmed control still asks "should I touch this?"
    m_toneFreqSlider .setVisible (PostTabs::toneFreqOn (index));
    m_toneLevelSlider.setVisible (PostTabs::toneLevelOn (index));
    m_toneBtn        .setVisible (PostTabs::toneFreqOn (index));
    onStimulusChanged();
}

void PlugNspectrPostEditor::onStimulusChanged()
{
    m_toneBtn.setToggleState (m_content.toneActive(), juce::dontSendNotification);
    updateChannelSelector();
    repaint();   // the amber border and question line
}

//==============================================================================
void PlugNspectrPostEditor::timerCallback()
{
    // ── Saved state: re-read after a host load, hand ours over ten times a second
    if (m_content.hostStateChanged()) applyHostState();
    if (m_tickCounter % 6 == 0) m_content.pushState (getWidth(), getHeight());   // 10 Hz: a host save is at most 0.1 s behind

    // Check Pre active every 200ms (every 12 ticks at 60fps)
    if (m_tickCounter % 12 == 0) updateSetupWarning();
    stepOverlay();

    m_content.tick();   // the views, the lag, the test signals
    ++m_tickCounter;
}

void PlugNspectrPostEditor::updateSetupWarning()
{
    m_overlayTarget = audioProcessor.isPreActive() ? 0.0f : 1.0f;

    // Setup problems that make every reading unreliable.
    const juce::String warning =
        (audioProcessor.getSampleRate() > 0.0 && audioProcessor.isVersionClash())
            ? juce::String (PnsNames::kVersionClash)
      : audioProcessor.isSecondPreActive()
            ? juce::String (PnsNames::kTwoPres)
      : audioProcessor.isHostBlockTooLarge()
            ? "The host buffer is over " + juce::String (pns::kMaxSamples)
              + " samples, so part of each block isn't analysed. Use a smaller buffer."
            : juce::String();
    if (warning != m_setupWarning)
    {
        m_setupWarning = warning;
        repaint (0, 0, getWidth(), PnsTheme::kHeroHeight);
    }
}

// The "No Pre" overlay fades in and out, and its search dot pulses.
void PlugNspectrPostEditor::stepOverlay()
{
    // Smooth fade: slower fade-out (300ms) when Pre connects, faster fade-in
    const float diff      = m_overlayTarget - m_overlayAlpha;
    const float fadeStep  = (diff > 0.0f) ? 0.08f : 0.055f;
    if (std::abs (diff) > 0.004f)
    {
        m_overlayAlpha = juce::jlimit (0.0f, 1.0f, m_overlayAlpha + fadeStep * (diff > 0 ? 1.0f : -1.0f));
        repaint();
    }

    // Pulse phase for the searching dot (~1 cycle per second at 60fps)
    m_pulsePhase += juce::MathConstants<float>::twoPi / 60.0f;
    if (m_pulsePhase > juce::MathConstants<float>::twoPi)
        m_pulsePhase -= juce::MathConstants<float>::twoPi;
}

//==============================================================================
void PlugNspectrPostEditor::paintOverChildren (juce::Graphics& g)
{
    // The About modal sits above everything — don't draw the measuring border or
    // the no-Pre overlay over it.
    if (m_about.isVisible()) return;

    // Amber "measuring" border around the whole window whenever a test signal
    // is being emitted — an unmissable cue that the audio is being replaced.
    if (m_content.isStimulusActive())
    {
        g.setColour (PnsTheme::kWarn);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.5f), 6.0f, 3.0f);
    }

    if (m_overlayAlpha < 0.005f) return;

    const float alpha = m_overlayAlpha;
    const int W = getWidth(), H = getHeight();
    const int cY = PnsTheme::kHeroHeight;
    const int cH = H - cY - PnsTheme::kDockHeight;

    // ── Dim overlay over content area ──────────────────────────────────────
    g.setColour (PnsTheme::kBgDark.withAlpha (0.92f * alpha));
    g.fillRect (0, cY, W, cH);

    // ── Content box ────────────────────────────────────────────────────────
    constexpr float boxW = 430.0f;
    constexpr float boxH = 270.0f;
    const float boxX = (float) (W - (int) boxW) * 0.5f;
    const float boxY = (float) cY + ((float) cH - boxH) * 0.5f;

    PnsTheme::drawFrostedPanel (g, { boxX, boxY, boxW, boxH });

    float cy = boxY + 16.0f;

    // ── "No connection" icon (circle with diagonal slash) ──────────────────
    constexpr float iconDia = 44.0f, iconPad = 9.0f;
    const float icX = boxX + (boxW - iconDia) * 0.5f;
    g.setColour (PnsTheme::kColorGainRed.withAlpha (alpha));
    g.drawEllipse (icX, cy, iconDia, iconDia, 2.5f);
    g.drawLine (icX + iconPad,          cy + iconDia - iconPad,
                icX + iconDia - iconPad, cy + iconPad, 2.5f);
    cy += iconDia + 10.0f;

    // ── Title ──────────────────────────────────────────────────────────────
    g.setFont (PnsTheme::fontTitle());
    g.setColour (PnsTheme::kTextPrimary.withAlpha (alpha));
    g.drawText ("No Pre Plugin Detected",
                (int) boxX, (int) cy, (int) boxW, 14, juce::Justification::centred);
    cy += 18.0f;

    // ── Subtitle ───────────────────────────────────────────────────────────
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary.withAlpha (alpha));
    g.drawText (PnsNames::kNeedsBoth,
                (int) boxX, (int) cy, (int) boxW, 11, juce::Justification::centred);
    cy += 15.0f;

    // ── Divider ────────────────────────────────────────────────────────────
    g.setColour (PnsTheme::kBorderSubtle.withAlpha (alpha));
    {
        const float divX = boxX + (boxW - 200.0f) * 0.5f;
        g.drawHorizontalLine (juce::roundToInt (cy), divX, divX + 200.0f);
    }
    cy += 9.0f;

    // ── Setup instructions ─────────────────────────────────────────────────
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary.withAlpha (alpha));
    g.drawText ("To begin analysis, set up your signal chain:",
                (int) boxX, (int) cy, (int) boxW, 11, juce::Justification::centred);
    cy += 16.0f;

    // ── Signal chain diagram ───────────────────────────────────────────────
    constexpr float bH    = 22.0f;
    constexpr float bW1   = 96.0f;     // "PlugNspectr Pre"
    constexpr float bW2   = 108.0f;    // "Plugin to Analyze"
    constexpr float bW3   = 100.0f;    // "PlugNspectr Post"
    constexpr float arrW  = 20.0f;
    const float chainW    = bW1 + arrW + bW2 + arrW + bW3;
    const float chainX    = boxX + (boxW - chainW) * 0.5f;

    auto drawBlock = [&] (float bx, float bw, juce::Colour border, const char* lbl)
    {
        g.setColour (PnsTheme::kBgWidget.withAlpha (alpha));
        g.fillRoundedRectangle (bx, cy, bw, bH, 3.0f);
        g.setColour (border.withAlpha (alpha));
        g.drawRoundedRectangle (bx + 0.5f, cy + 0.5f, bw - 1.0f, bH - 1.0f, 3.0f, 1.0f);
        g.setFont (PnsTheme::fontLabel());
        g.setColour (PnsTheme::kTextPrimary.withAlpha (alpha * 0.85f));
        g.drawText (lbl, (int) bx, (int) cy, (int) bw, (int) bH, juce::Justification::centred);
    };

    auto drawArrow = [&] (float ax)
    {
        const float ay = cy + bH * 0.5f;
        g.setColour (PnsTheme::kTextSecondary.withAlpha (alpha));
        g.drawLine (ax + 1.0f, ay, ax + arrW - 6.0f, ay, 1.0f);
        juce::Path head;
        const float hx = ax + arrW - 6.0f;
        head.addTriangle (hx, ay - 3.5f, hx + 6.0f, ay, hx, ay + 3.5f);
        g.fillPath (head);
    };

    drawBlock (chainX,                              bW1, PnsTheme::kColorPre,     PnsNames::kPreBlock);
    drawArrow (chainX + bW1);
    drawBlock (chainX + bW1 + arrW,                 bW2, PnsTheme::kBorderActive, "Plugin to Analyze");
    drawArrow (chainX + bW1 + arrW + bW2);
    drawBlock (chainX + bW1 + arrW + bW2 + arrW,    bW3, PnsTheme::kColorPost,    PnsNames::kPostBlock);
    cy += bH + 10.0f;

    // ── Note ───────────────────────────────────────────────────────────────
    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kGridLabel.withAlpha (alpha));
    g.drawText ("Both plugins must be on the same audio track and",
                (int) boxX + 10, (int) cy, (int) boxW - 20, 11, juce::Justification::centred);
    cy += 12.0f;
    g.drawText (PnsNames::kPreFirst,
                (int) boxX + 10, (int) cy, (int) boxW - 20, 11, juce::Justification::centred);
    cy += 16.0f;

    // ── Pulsing search dot + status text ───────────────────────────────────
    const float pulse  = 0.65f + 0.35f * std::sin (m_pulsePhase);
    const float dotR   = 4.0f * pulse;
    constexpr float statusContentW = 172.0f;
    const float dotX   = boxX + (boxW - statusContentW) * 0.5f;
    const float dotCY  = cy + 5.5f;

    g.setColour (PnsTheme::kColorGainRed.withAlpha (alpha * pulse));
    g.fillEllipse (dotX, dotCY - dotR, dotR * 2.0f, dotR * 2.0f);

    g.setFont (PnsTheme::fontLabel());
    g.setColour (PnsTheme::kTextSecondary.withAlpha (alpha));
    g.drawText (PnsNames::kSearching,
                (int) (dotX + 11.0f), (int) (dotCY - 5.5f),
                (int) (statusContentW - 11.0f), 11,
                juce::Justification::centredLeft);
}

//==============================================================================
void PlugNspectrPostEditor::paint (juce::Graphics& g)
{
    g.fillAll (PnsTheme::kBgDark);
    paintHeadline (g);
    paintDock (g);
}

void PlugNspectrPostEditor::paintHeadline (juce::Graphics& g)
{
    const int W = getWidth();
    constexpr int kPadX = 28;
    const auto& summary = m_content.summary();

    auto textW = [] (const juce::Font& f, const juce::String& t)
    {
        juce::GlyphArrangement ga;
        ga.addLineOfText (f, t, 0.0f, 0.0f);
        return (int) std::ceil (ga.getBoundingBox (0, -1, true).getWidth());
    };

    // ── Headline block ─────────────────────────────────────────────────────
    //    Question (small, accent) → what it found (large) → the detail; the one
    //    number that answers it sits large at the right. While a test signal is
    //    playing the question line turns amber and says so: it's the one thing
    //    you must not miss. A setup problem (two Pre plugins, an oversized host
    //    buffer) takes the same line, after the test signal.
    {
        // The big number, right-aligned under the header controls.
        int heroLeft = W - kPadX;
        if (summary.heroValue.isNotEmpty())
        {
            const auto fv = PnsTheme::fontSized (44.0f, true);
            const auto fu = PnsTheme::fontSized (18.0f);
            const int wu = summary.heroUnit.isEmpty() ? 0 : textW (fu, summary.heroUnit) + 6;
            const int wv = textW (fv, summary.heroValue);
            const int right = W - kPadX;
            heroLeft = right - wu - wv;

            g.setFont (fu);
            g.setColour (PnsTheme::kTextSecondary);
            g.drawText (summary.heroUnit, right - wu + 6, 64, wu, 30, juce::Justification::bottomLeft);
            g.setFont (fv);
            g.setColour (PnsTheme::kTextPrimary);
            g.drawText (summary.heroValue, heroLeft, 50, wv + 2, 46, juce::Justification::bottomLeft);

            g.setFont (PnsTheme::fontSized (11.0f, true));
            g.setColour (PnsTheme::kTextSecondary);
            g.drawText (summary.heroLabel.toUpperCase(), right - 220, 42, 220, 14,
                        juce::Justification::centredRight);
            heroLeft = juce::jmin (heroLeft, right - textW (PnsTheme::fontSized (11.0f, true),
                                                            summary.heroLabel.toUpperCase()));
        }
        const int textRight = juce::jmin (heroLeft, m_logoX) - 32;

        // Question line
        const bool measuring = m_content.isStimulusActive();
        const bool isTest    = m_content.activeTab() >= kFirstMeasTab;
        g.setFont (PnsTheme::fontSized (12.0f, true));
        if (measuring)
        {
            g.setColour (PnsTheme::kWarn);
            g.drawText (juce::CharPointer_UTF8 ("\xe2\x97\x8f  TEST SIGNAL PLAYING  \xc2\xb7  your audio is replaced until you stop playback or leave this tab"),
                        kPadX, 18, textRight - kPadX, 16, juce::Justification::centredLeft, true);
        }
        else if (m_setupWarning.isNotEmpty())
        {
            g.setColour (PnsTheme::kWarn);
            g.drawText (juce::String::fromUTF8 ("\xe2\x97\x8f  CHECK YOUR SETUP  \xc2\xb7  ") + m_setupWarning,
                        kPadX, 18, textRight - kPadX, 16, juce::Justification::centredLeft, true);
        }
        else
        {
            g.setColour (PnsTheme::kAccentPrimary);
            const juce::String q = juce::String (isTest ? "TEST" : "LISTEN")
                                 + juce::String::fromUTF8 ("  \xc2\xb7  ") + PostTabs::tabQuestion (m_content.activeTab());
            g.drawText (q, kPadX, 18, textRight - kPadX, 16, juce::Justification::centredLeft, true);
        }

        // Headline + detail: the verdict's first clause is the headline, the
        // rest ("  -  output is 4 dB quieter") is the supporting line.
        const juce::String sep ("  -  ");
        const juce::String head   = summary.text.upToFirstOccurrenceOf (sep, false, false);
        juce::String detail = summary.text.fromFirstOccurrenceOf (sep, false, false)
                                            .replace (sep, juce::String::fromUTF8 ("  \xc2\xb7  "));
        const auto& delayNote = m_content.delayNote();
        if (delayNote.isNotEmpty())
            detail = detail.isEmpty() ? delayNote
                                      : detail + juce::String::fromUTF8 ("  \xc2\xb7  ") + delayNote;
        g.setFont (PnsTheme::fontSized (26.0f, true));
        g.setColour (summary.warn ? PnsTheme::kWarn : PnsTheme::kTextPrimary);
        g.drawFittedText (head, kPadX, 40, textRight - kPadX, 34, juce::Justification::centredLeft, 1, 0.8f);
        g.setFont (PnsTheme::fontSized (14.0f));
        g.setColour (PnsTheme::kTextSecondary);
        g.drawText (detail, kPadX, 76, textRight - kPadX, 20, juce::Justification::centredLeft, true);
    }

    // Header controls' caption, and the logo at the far left of them.
    if (m_pnsLogo.isValid())
    {
        const float logoH = 20.0f;
        const float logoW = logoH * ((float) m_pnsLogo.getWidth() / (float) m_pnsLogo.getHeight());
        g.setOpacity (0.85f);
        g.drawImage (m_pnsLogo, { (float) m_logoX, 12.0f, logoW, logoH });
        g.setOpacity (1.0f);
    }
}

void PlugNspectrPostEditor::paintDock (juce::Graphics& g)
{
    const int W = getWidth(), H = getHeight();

    // ── Dock ───────────────────────────────────────────────────────────────
    const int dockY = H - PnsTheme::kDockHeight;
    g.setColour (PnsTheme::kBgPanel);
    g.fillRect (0, dockY, W, PnsTheme::kDockHeight);
    g.setColour (PnsTheme::kBorderSubtle);
    g.drawHorizontalLine (dockY, 0.0f, (float) W);

    // Group captions, set vertically just left of each group.
    auto caption = [&] (const char* text, int rightX)
    {
        g.saveState();
        const float cx = (float) rightX - 9.0f, cy = (float) dockY + PnsTheme::kDockHeight * 0.5f;
        g.addTransform (juce::AffineTransform::rotation (-juce::MathConstants<float>::halfPi, cx, cy));
        g.setFont (PnsTheme::fontSized (9.5f, true));
        g.setColour (PnsTheme::kGridLabel);
        g.drawText (text, juce::Rectangle<float> (60.0f, 12.0f).withCentre ({ cx, cy }),
                    juce::Justification::centred);
        g.restoreState();
    };
    caption ("LISTEN", m_tabs[0]->getX());
    caption ("TEST",   m_tabs[kFirstMeasTab]->getX());
    g.setColour (PnsTheme::kBorderSubtle);
    g.fillRect (m_dockDividerX, dockY + 16, 1, PnsTheme::kDockHeight - 32);

    // Tone readouts beside their knobs (hidden with the knobs on tabs that
    // don't use them — see toneFreqOn / toneLevelOn).
    auto readout = [&] (juce::Rectangle<int> r, const char* label, const juce::String& value)
    {
        g.setFont (PnsTheme::fontSized (10.0f, true));
        g.setColour (PnsTheme::kTextSecondary);
        g.drawText (label, r.removeFromTop (r.getHeight() / 2), juce::Justification::bottomLeft);
        g.setFont (PnsTheme::fontPrimary());
        g.setColour (m_content.toneActive() ? PnsTheme::kTextAccent : PnsTheme::kTextPrimary);
        g.drawText (value, r, juce::Justification::topLeft);
    };
    if (PostTabs::toneFreqOn (m_content.activeTab()))
        readout (m_freqText, "TONE", PnsTheme::fmtHz (m_content.toneFreq()));
    if (PostTabs::toneLevelOn (m_content.activeTab()))
        readout (m_levelText, "LEVEL", juce::String (m_content.toneLevel(), 1) + " dB");
}

//==============================================================================
void PlugNspectrPostEditor::resized()
{
    layoutHeader();
    m_about.setBounds (getLocalBounds());

    // ── View area between the headline block and the dock ──────────────────
    // Same side margins as the headline, so graphs line up under the text.
    constexpr int kPadX = 28;
    m_content.setBounds (getLocalBounds().withTrimmedTop (PnsTheme::kHeroHeight)
                                         .withTrimmedBottom (PnsTheme::kDockHeight + 14)
                                         .withTrimmedLeft (kPadX - 10).withTrimmedRight (kPadX - 16));
    layoutDock();
}

void PlugNspectrPostEditor::layoutHeader()
{
    const int W = getWidth();
    constexpr int kPadX = 28;

    // ── Header controls, top right: logo · L+R/Side · info ─────────────────
    constexpr int infoSz = 18, segW = 46, segNarrow = 30, segH = 24, rowY = 10;
    m_infoBtn.setBounds (W - kPadX + 4 - infoSz, rowY + (segH - infoSz) / 2, infoSz, infoSz);
    const int segRight = m_infoBtn.getX() - 12;
    m_chSide.setBounds (segRight - segW,                         rowY, segW,      segH);
    m_chR   .setBounds (m_chSide.getX() - segNarrow,             rowY, segNarrow, segH);
    m_chL   .setBounds (m_chR.getX()    - segNarrow,             rowY, segNarrow, segH);
    m_chLR  .setBounds (m_chL.getX()    - segW,                  rowY, segW,      segH);
    m_logoX = m_pnsLogo.isValid()
                ? m_chLR.getX() - 16 - juce::roundToInt (20.0f * (float) m_pnsLogo.getWidth()
                                                               / (float) m_pnsLogo.getHeight())
                : m_chLR.getX();
}

void PlugNspectrPostEditor::layoutDock()
{
    const int W = getWidth(), H = getHeight();

    // ── Dock: tone controls take a fixed block at the right, tabs share the rest
    const int dockY = H - PnsTheme::kDockHeight;
    constexpr int kKnob = 32, kText = 70, kToneBtnW = 104;
    const int toneW = kKnob + 6 + kText + 10 + kKnob + 6 + kText + 14 + kToneBtnW;
    int x = W - 18 - toneW;
    const int knobY = dockY + (PnsTheme::kDockHeight - kKnob) / 2;
    m_toneFreqSlider .setBounds (x, knobY, kKnob, kKnob);            x += kKnob + 6;
    m_freqText = { x, knobY - 2, kText, kKnob + 4 };                    x += kText + 10;
    m_toneLevelSlider.setBounds (x, knobY, kKnob, kKnob);            x += kKnob + 6;
    m_levelText = { x, knobY - 2, kText, kKnob + 4 };                   x += kText + 14;
    m_toneBtn    .setBounds (x, dockY + (PnsTheme::kDockHeight - 32) / 2, kToneBtnW, 32);

    constexpr int kCaptionW = 20, kDividerW = 17;
    const int tabsLeft = 14, tabsRight = W - 18 - toneW - 16;
    const int tabW = juce::jlimit (50, 88, (tabsRight - tabsLeft - 2 * kCaptionW - kDividerW) / TabCount);
    x = tabsLeft + kCaptionW;
    for (int i = 0; i < TabCount; ++i)
    {
        if (i == kFirstMeasTab)
        {
            m_dockDividerX = x + kDividerW / 2 - 1;
            x += kDividerW + kCaptionW;
        }
        m_tabs[i]->setBounds (x, dockY + 2, tabW, PnsTheme::kDockHeight - 4);
        x += tabW;
    }
}
