/*
  ==============================================================================
    PlugNspectrPost  -  PostTabs.cpp
  ==============================================================================
*/

#include "PostTabs.h"

#include <iterator>

//==============================================================================
PostTabs::PostTabs (PlugNspectrPostProcessor& p)
    : m_proc (p),
      m_lagTracker (p.lagTracker()),
      m_specView (p),
      m_dynView  (p),
      m_oscView  (p),
      m_stereoView (p),
      m_harmView (p),
      m_imdView (p),
      m_linearView (p),
      m_transferView (p),
      m_envelopeView (p),
      m_thdView (p),
      m_nullView (p)
{
    // The chain may have changed while no window was open.
    m_lagTracker.reconfirm();
    for (auto* v : std::initializer_list<juce::Component*> { &m_specView, &m_dynView, &m_oscView, &m_stereoView,
                                                             &m_harmView, &m_imdView, &m_linearView, &m_transferView,
                                                             &m_envelopeView, &m_thdView, &m_nullView })
        addAndMakeVisible (v);
    auto pickShape = [this] (uint32_t s) { const auto was = m_harmShape; setHarmonicsShape (s); if (m_harmShape != was) edited(); };
    m_harmView.shapeSegments().onChange = pickShape;
    m_imdView .shapeSegments().onChange = pickShape;
    m_specView.onEdited = [this] { edited(); };
    m_dynView .onEdited = [this] { edited(); };
    m_oscView .onEdited = [this] { edited(); };
    m_nullView.onListenChanged = [this] { syncNullListen(); };

    // Measure toggles re-publish the cmd block (stimulus on/off).
    m_linearView.onMeasureChanged   = [this] { writeCmdBlock(); stimulusChanged(); };
    m_transferView.onMeasureChanged = [this] { writeCmdBlock(); stimulusChanged(); };
    m_transferView.onRampChanged    = [this] { writeCmdBlock(); edited(); };
    m_linearView.onCurvesChanged    = [this] { edited(); if (onTestPanelChanged) onTestPanelChanged(); };
    // By level (#62): a new set starts the curves over at the quietest, which
    // Pre plays next; the dock's knobs show the set.
    m_linearView.onLevelsChanged    = [this] { writeCmdBlock(); edited(); if (onTestPanelChanged) onTestPanelChanged(); };
    m_envelopeView.onMeasureChanged = [this] { writeCmdBlock(); stimulusChanged(); };
    m_thdView.onMeasureChanged      = [this] { writeCmdBlock(); stimulusChanged(); };
    // Where aliasing starts (#63): Scan changes what Measure plays, so a tone
    // already playing stops; each step read plays the next, the last stops it.
    m_harmView.onScanModeChanged = [this] { if (m_toneActive) setToneActive (false); edited(); };
    m_harmView.onScanStep = [this]
    {
        if (m_harmView.scanRunning()) { writeCmdBlock(); return; }
        setToneActive (false);
        edited();
    };

    m_toneFreq = pns::analysis::kDefaultToneHz;
    m_familyChannel = m_proc.getChannelMode();   // the family's curves are on it (#62)
    // The signal the processor's averages hold: a window reopened on a twin
    // tone's reading keeps it rather than restarting it as a new signal.
    m_harmShape = m_proc.harmonicsShape();
    m_harmView.shapeSegments().setShape (m_harmShape);
    m_imdView .shapeSegments().setShape (m_harmShape);
    m_imdView.setShape (m_harmShape);
}

PostTabs::~PostTabs()
{
    // Stop any stimulus so Pre goes quiet immediately on editor close.
    m_proc.setSweepMeasuring (false);
    m_proc.setDriveFamilyOn (false);   // the EQ curve's by-level sweep with it (#62)
    m_proc.postCommand (pns::PNS_CmdBlock{});
    // And the Harmonics averager, which would otherwise keep averaging the
    // silence (or programme) into the held result. Same shape, so a twin
    // tone's result is held too, not restarted as a new signal.
    m_proc.setHarmonicsTone (m_toneFreq, m_toneLevel, false, m_harmShape);
    // Drop the stereo gate too: otherwise closing the window while the Stereo
    // tab is showing leaves four FFTs per frame running with nothing reading them.
    m_proc.setStereoActive (false);
    // And the EQ-curve accumulation gate, or with Measure on it keeps
    // averaging programme material into the held curve after the window closes.
    m_proc.setLinearMeasuring (false);
    m_proc.setStereoMeasuring (false);
    // And the null: Post must never keep playing the difference with no
    // window open to turn it off.
    m_proc.setNullListen (false);
    m_proc.setNullActive (false);
}

juce::Component& PostTabs::activeView()
{
    juce::Component* views[TabCount] = { &m_specView, &m_dynView, &m_oscView, &m_stereoView, &m_nullView,
                                         &m_harmView, &m_linearView, &m_transferView, &m_envelopeView, &m_thdView };
    views[TabHarmonics] = m_harmShape == pns::ToneSine ? (juce::Component*) &m_harmView : &m_imdView;   // as switchTab shows it
    return *views[juce::jlimit (0, TabCount - 1, m_activeTab)];
}

const pns::exporting::Source* PostTabs::activeExport()
{
    return dynamic_cast<const pns::exporting::Source*> (&activeView());
}

void PostTabs::resized()
{
    for (auto* v : std::initializer_list<juce::Component*> { &m_specView, &m_dynView, &m_oscView, &m_stereoView,
                                                             &m_harmView, &m_imdView, &m_linearView, &m_transferView,
                                                             &m_envelopeView, &m_thdView, &m_nullView })
        v->setBounds (getLocalBounds());
}

void PostTabs::stimulusChanged()
{
    if (onStimulusChanged) onStimulusChanged();
}

//==============================================================================
// Saved state (kevin-jenkins/biltroy-bench-backlog#13). Tabs are saved by name,
// not index, so a later release can add or reorder tabs.
static const char* const kTabKeys[PostTabIds::TabCount] = {
    "spectrum", "dynamics", "waveform", "stereo", "null", "harmonics",
    "eqCurve", "compression", "attackRelease", "distortion" };

// The Harmonics tab's signal, saved by name, as the tabs are.
static const char* const kShapeKeys[] = { "sine", "smpte", "ccif" };
// The Waveform tab's wave, by name: index i is PostTabs::kWaves[i].
static const char* const kWaveKeys[] = { "sine", "square", "saw", "triangle" };
static_assert (std::size (kWaveKeys) == (size_t) PostTabs::kNumWaves, "a key per wave");
static_assert (std::size (kShapeKeys) == (size_t) ToneShapeSegments::kNumShapes, "a key per shape");

// The window's size, kept with the tabs' state.
static const juce::Identifier kWidthKey ("width"), kHeightKey ("height");

bool PostTabs::pushState (int windowW, int windowH)
{
    juce::ValueTree ui ("UI");
    ui.setProperty ("tab",    kTabKeys[juce::jlimit (0, TabCount - 1, m_activeTab)], nullptr);
    ui.setProperty ("toneHz", m_toneFreq,  nullptr);
    ui.setProperty ("toneDb", m_toneLevel, nullptr);
    ui.setProperty ("waveHz", m_waveHz,    nullptr);
    ui.setProperty ("waveDb", m_waveDb,    nullptr);
    ui.setProperty ("harmShape", kShapeKeys[m_harmShape], nullptr);
    for (int i = 0; i < kNumWaves; ++i)
        if (kWaves[i] == m_wave) ui.setProperty ("wave", kWaveKeys[i], nullptr);
    ui.setProperty (kWidthKey,  windowW, nullptr);
    ui.setProperty (kHeightKey, windowH, nullptr);
    auto child = [&ui] (const char* name) { juce::ValueTree t (name); ui.appendChild (t, nullptr); return t; };
    { auto t = child ("Spectrum");    m_specView    .saveState (t); }
    { auto t = child ("Dynamics");    m_dynView     .saveState (t); }
    { auto t = child ("Waveform");    m_oscView     .saveState (t); }
    { auto t = child ("EqCurve");     m_linearView  .saveState (t); }
    { auto t = child ("Compression"); m_transferView.saveState (t); }
    { auto t = child ("Distortion");  m_thdView     .saveState (t); }
    { auto t = child ("Harmonics");   m_harmView    .saveState (t); }
    // Refused if a host load arrived since we last applied one (this editor's
    // tree is then stale); the timer applies the load first.
    return m_proc.setUiStateFromEditor (ui, m_stateGen);
}

bool PostTabs::hostStateChanged() const
{
    return m_proc.stateGeneration() != m_stateGen;
}

std::optional<PostTabs::WindowSize> PostTabs::applyHostState()
{
    const juce::ScopedValueSetter<bool> applying (m_applying, true);
    // A load must never start a test signal: whatever was armed stops first
    // (a view's Measure stays armed while another tab is showing).
    disarmAllStimuli();
    m_nullView.stopListening();

    m_stateGen = m_proc.stateGeneration();
    const auto ui = m_proc.getUiState();
    m_proc.references().beginApply (m_stateGen);   // the load whose old frozen curves the views may take

    if (ui.hasProperty ("toneHz"))
        setToneFreq ((double) ui["toneHz"]);
    if (ui.hasProperty ("toneDb"))
        setToneLevel ((double) ui["toneDb"]);
    if (ui.hasProperty ("waveHz"))
        setWaveFreq ((double) ui["waveHz"]);
    if (ui.hasProperty ("waveDb"))
        setWaveLevel ((double) ui["waveDb"]);
    uint32_t shape = pns::ToneSine;   // a project from before IMD: the pure tone
    for (uint32_t i = 0; i < (uint32_t) std::size (kShapeKeys); ++i)
        if (ui["harmShape"].toString() == kShapeKeys[i]) shape = i;
    setHarmonicsShape (shape);
    uint32_t wave = pns::ToneSine;   // a project from before the waves: the sine
    for (int i = 0; i < kNumWaves; ++i)
        if (ui["wave"].toString() == kWaveKeys[i]) wave = kWaves[i];
    setWave (wave);

    m_specView    .loadState (ui.getChildWithName ("Spectrum"));
    m_dynView     .loadState (ui.getChildWithName ("Dynamics"));
    m_oscView     .loadState (ui.getChildWithName ("Waveform"));
    m_linearView  .loadState (ui.getChildWithName ("EqCurve"));
    m_transferView.loadState (ui.getChildWithName ("Compression"));
    m_thdView     .loadState (ui.getChildWithName ("Distortion"));
    m_harmView    .loadState (ui.getChildWithName ("Harmonics"));
    // Every tab that had an old frozen curve has brought it in (#55): the
    // rest had none, so this load's permission goes. A load that came in
    // since has its own, which this doesn't touch.
    m_proc.references().closeLegacy (m_stateGen);

    int tab = m_activeTab;
    for (int i = 0; i < TabCount; ++i)
        if (ui["tab"].toString() == kTabKeys[i]) tab = i;
    switchTab (tab);
    if (! ui.hasProperty (kWidthKey) || ! ui.hasProperty (kHeightKey)) return std::nullopt;
    return WindowSize { (int) ui[kWidthKey], (int) ui[kHeightKey] };
}

//──────────────────────────────────────────────────────────────────────────────
void PostTabs::setToneFreq (double hz)
{
    m_toneFreq = toneHzRange().snapToLegalValue (hz);
    writeCmdBlock();   // also hands Harmonics the snapped tone
}

void PostTabs::setToneLevel (double db)
{
    m_toneLevel = toneDbRange().snapToLegalValue (db);
    writeCmdBlock();
}

void PostTabs::setWaveFreq (double hz)
{
    if (! std::isfinite (hz)) return;
    m_waveHz = toneHzRange().snapToLegalValue (hz);
    m_waveLag.retune();   // a new tone: new windows, the delay found kept
    writeCmdBlock();
}

void PostTabs::setWaveLevel (double db)
{
    if (! std::isfinite (db)) return;
    m_waveDb = waveDbRange().snapToLegalValue (db);
    writeCmdBlock();
}

void PostTabs::setToneActive (bool on)
{
    // Started on the Waveform tab, it is that tab's wave (#67); the Harmonics
    // views are told of their own tone only.
    // Every start says whose it is: a tone carried onto another tab and
    // started there again becomes that tab's.
    if (on)
    {
        const bool wave = m_activeTab == TabOscilloscope;
        if (m_toneActive && wave != m_toneIsWave) setToneViewActive (false);   // the old owner's views let go
        m_toneIsWave = wave;
    }
    m_toneActive = on;
    m_harmView.setToneLevel (m_toneLevel);
    setToneViewActive (m_toneActive);   // first: a scan starting picks the tone Pre plays
    writeCmdBlock();
    stimulusChanged();
}

void PostTabs::setToneViewActive (bool on)
{
    if (m_toneIsWave) return;   // the Waveform tab's wave: the Waveform view reads it (updateViews)
    if (m_harmShape == pns::ToneSine) m_harmView.setToneActive (on);
    else                              m_imdView .setToneActive (on);
}

juce::String PostTabs::waveName (uint32_t shape)
{
    switch (shape)
    {
        case pns::ToneSquare:   return "Square";
        case pns::ToneSaw:      return "Saw";
        case pns::ToneTriangle: return "Triangle";
        default:                return "Sine";
    }
}

// A new wave for the Waveform tab: a wave playing goes on as the new one.
void PostTabs::setWave (uint32_t shape)
{
    bool known = false;
    for (int i = 0; i < kNumWaves; ++i) known |= kWaves[i] == shape;
    if (! known) shape = pns::ToneSine;
    if (shape == m_wave) return;
    m_wave = shape;
    m_waveLag.retune();   // a new wave: new windows, the delay found kept
    writeCmdBlock();
    if (onTestPanelChanged) onTestPanelChanged();   // Measure names the wave
}

// A new signal on the Harmonics tab. A tone playing goes on as the new one:
// the old view holds its last reading, the new one starts measuring.
void PostTabs::setHarmonicsShape (uint32_t shape)
{
    shape = (uint32_t) juce::jlimit (0, ToneShapeSegments::kNumShapes - 1, (int) shape);
    m_harmView.shapeSegments().setShape (shape);
    m_imdView .shapeSegments().setShape (shape);
    if (shape == m_harmShape) return;
    if (m_toneActive) setToneViewActive (false);
    m_harmShape = shape;
    m_imdView.setShape (shape);
    if (m_toneActive) setToneViewActive (true);
    writeCmdBlock();
    setViewVisibility (m_activeTab);
    m_summary = currentSummary();
    if (onTabChanged) onTabChanged();   // the dock's test panel follows the signal
    if (onHeadlineChanged) onHeadlineChanged();
}

void PostTabs::writeCmdBlock()
{
    // The Harmonics engine snaps the tone to an odd bin of its FFT (a shift of
    // under 1 Hz) so the tone repeats exactly once per frame; Pre plays that.
    // While the host has released Post nothing starts, here as well as in
    // what goes to Pre: a tone turned on would restart the Harmonics average
    // for nothing (#127). The next tick disarms what is armed.
    const bool live = ! m_proc.isReleased();
    const bool toneOn = m_toneActive && live;
    m_harmView.setToneLevel (m_toneLevel);   // a scan's steps are all at one level (#63)
    const uint32_t shape = m_harmShape;
    // A scan plays its step's tone (#63), not the TONE knob's.
    const double wantHz = shape == pns::ToneSine && m_harmView.scanRunning() ? m_harmView.scanHz() : m_toneFreq;
    // The Waveform tab's wave is no Harmonics reading: the engine is told its
    // own tone with nothing to measure, and the wave plays at Waveform's own
    // TONE and LEVEL.
    const bool wave = m_toneActive && m_toneIsWave;
    const double toneHz = m_proc.setHarmonicsTone (wantHz, m_toneLevel, toneOn && ! wave, shape);
    if (shape == pns::ToneSine) m_harmView.setToneFreq (toneHz);

    pns::PNS_CmdBlock c;
    c.toneShape         = wave ? m_wave : shape;
    c.testToneFrequency = wave ? m_waveHz : toneHz;
    c.testToneLevelDb   = wave ? m_waveDb : m_toneLevel;
    c.testToneActive    = toneOn ? 1u : 0u;
    // Noise stimulus only while the Linear tab is showing AND Measure is on,
    // and not by level, which plays the sweep (#62).
    const bool byLevel  = m_activeTab == TabLinear && m_linearView.byLevel();
    c.measureActive     = (live && m_activeTab == TabLinear && ! byLevel && m_linearView.isMeasureActive()) ? 1u : 0u;
    // Dynamics stimulus: level ramp on the Transfer tab, level step on the
    // Envelope tab, only while showing + Measure on. The Distortion tab's
    // sweep is added below, on the same terms, at the header's tone level.
    // Routing: the two-curve EQ needs independent noise on L and R; everything
    // else follows the analysis channel, so Side measures with an anti-phase
    // signal and L / R with that channel alone.
    using P = PlugNspectrPostProcessor;
    const bool twoCurve = (m_activeTab == TabLinear && (m_linearView.curvesMode() == LinearView::CurvesLR
                                                         || m_linearView.curvesMode() == LinearView::CurvesMS));
    const int  chMode   = m_proc.getChannelMode();
    c.stimRouting       = twoCurve              ? pns::StimStereo
                        : chMode == P::ChanSide ? pns::StimSide
                        : chMode == P::ChanL    ? pns::StimLeft
                        : chMode == P::ChanR    ? pns::StimRight
                                                : pns::StimInPhase;
    c.dynMeasureMode    = ! live ? 0u
                        : (m_activeTab == TabTransfer && m_transferView.isMeasureActive()) ? 1u
                        : (m_activeTab == TabEnvelope && m_envelopeView.isMeasureActive()) ? 2u
                                                                                          : 0u;
    const auto& ramp    = m_transferView.ramp();   // the Compression tab's ramp (#69)
    c.rampStartDb       = ramp.startDb;
    c.rampEndDb         = ramp.endDb;
    c.rampToneHz        = ramp.toneHz;
    c.rampSeconds       = ramp.seconds;
    c.rampBack          = ramp.back ? 1u : 0u;
    m_proc.setSweepLevelDb ((float) m_toneLevel);
    // The sweep, at the header's level or, by level, at the next level the
    // family wants (withSweepCommand picks): the tick sends it again when
    // that moves on.
    m_sentDriveDb = m_proc.getDriveNextLevelDb();
    m_proc.postCommand (live && (m_activeTab == TabThd || byLevel) ? m_proc.withSweepCommand (c) : c);

    // Keep the Linear accumulation gate in lock-step with its noise stimulus so
    // pausing/leaving the tab/stopping transport all hold the curve.
    m_proc.setLinearMeasuring (c.measureActive != 0 && ! twoCurve);
    m_proc.setStereoMeasuring (c.measureActive != 0 &&   twoCurve);
}

bool PostTabs::channelChoiceApplies() const
{
    // Meaningless on Stereo (it uses both channels inherently) and on a two-
    // curve EQ measurement (which shows both).
    return m_activeTab != TabStereo
        && ! (m_activeTab == TabLinear && (m_linearView.curvesMode() == LinearView::CurvesLR
                                           || m_linearView.curvesMode() == LinearView::CurvesMS));
}

bool PostTabs::isStimulusActive() const
{
    if (m_toneActive) return true;   // the Harmonics tab's, or the Waveform tab's wave
    if (m_activeTab == TabLinear   && m_linearView  .isMeasureActive()) return true;
    if (m_activeTab == TabTransfer && m_transferView.isMeasureActive()) return true;
    if (m_activeTab == TabEnvelope && m_envelopeView.isMeasureActive()) return true;
    if (m_activeTab == TabThd      && m_thdView     .isMeasureActive()) return true;
    return false;
}

PostTabs::TestPanel PostTabs::testPanel (int tab)
{
    // The shared tone's knobs, as each tab that uses them shows them.
    auto hzRange = []
    {
        auto r = toneHzRange();
        r.setSkewForCentre (1000.0);
        return r;
    };
    auto hzText = [] (double f) { return f >= 10000.0 ? juce::String (juce::roundToInt (f / 1000.0)) + " kHz"
                                       : f >= 1000.0  ? juce::String (f / 1000.0, 1) + " kHz"
                                                      : juce::String (juce::roundToInt (f)) + " Hz"; };
    auto dbText = [] (double db) { return juce::String (db, 1) + " dB"; };
    auto toneKnob = [this, hzRange, hzText]
    {
        return TestKnob { "TONE", hzRange(), [this] { return m_toneFreq; }, [this] (double v) { setToneFreq (v); edited(); }, hzText };
    };
    auto levelKnob = [this, dbText]
    {
        return TestKnob { "LEVEL", toneDbRange(), [this] { return m_toneLevel; }, [this] (double v) { setToneLevel (v); edited(); }, dbText };
    };
    switch (tab)
    {
        case TabOscilloscope:
        {
            // The test wave (#67): which, then its tone and level.
            juce::NormalisableRange<double> which (0.0, kNumWaves - 1, 1.0);
            auto index = [] (uint32_t w) { for (int i = 0; i < kNumWaves; ++i) if (kWaves[i] == w) return i; return 0; };
            // Its own tone and level, not the Harmonics tab's: a turn here
            // leaves a Harmonics reading as it was. WAVE's setWave renews
            // this panel and so this function: after it, only the stack.
            return { waveName (m_wave),
                     { TestKnob { "WAVE", which, [this, index] { return (double) index (m_wave); },
                                  [this] (double v)
                                  {
                                      auto* const self = this;
                                      self->setWave (kWaves[juce::jlimit (0, kNumWaves - 1, juce::roundToInt (v))]);
                                      self->edited();   // saved with the new wave
                                  },
                                  [] (double v) { return waveName (kWaves[juce::jlimit (0, kNumWaves - 1, juce::roundToInt (v))]); } },
                       TestKnob { "TONE", hzRange(), [this] { return m_waveHz; }, [this] (double v) { setWaveFreq (v); edited(); }, hzText },
                       TestKnob { "LEVEL", waveDbRange(), [this] { return m_waveDb; }, [this] (double v) { setWaveLevel (v); edited(); }, dbText } } };
        }
        case TabHarmonics:
            // A twin tone has its standard's frequencies: LEVEL alone.
            if (const auto* imdStandard = pns::imd::standardFor (m_harmShape))
                return { imdStandard->signal, { levelKnob() } };
            return { "Sine", { toneKnob(), levelKnob() } };
        case TabLinear:
        {
            if (! m_linearView.byLevel()) return { "Pink noise", {} };
            // By level (#62): the loudest level and the step down to the next.
            auto& lv = m_linearView;
            juce::NormalisableRange<double> top (LinearView::kTopMinDb, LinearView::kTopMaxDb, 1.0);
            juce::NormalisableRange<double> step (LinearView::kStepMinDb, LinearView::kStepMaxDb, LinearView::kStepGridDb);
            return { "Sine sweeps",
                     { TestKnob { "TOP", top, [&lv] { return (double) lv.loudestDb(); },
                                  [&lv] (double v) { lv.setLevels (lv.levelCount(), (float) v, lv.wantedStepDb()); },
                                  [] (double db) { return juce::String (juce::roundToInt (db)) + " dBFS"; } },
                       TestKnob { "STEP", step, [&lv] { return (double) lv.levelStepDb(); },
                                  [&lv] (double v) { lv.setLevels (lv.levelCount(), lv.loudestDb(), (float) v); },
                                  [] (double db) { return juce::String (db, std::abs (db - std::round (db)) < 0.05 ? 0 : 1) + " dB"; } } } };
        }
        case TabTransfer:
        {
            // The ramp's start level and tone (#69); the way back and speed are in the tab's toolbar.
            auto& tv = m_transferView;
            auto withRamp = [&tv] (auto change) { auto r = tv.ramp(); change (r); tv.setRamp (r); };
            // FROM stops 1 dB under the ramp's end: past it, sanitize would reset the range.
            juce::NormalisableRange<double> from (TransferView::kRampMinDb, TransferView::kRampMaxDb - TransferView::kRampMinSpanDb, 1.0);
            juce::NormalisableRange<double> tone (TransferView::kRampMinHz, TransferView::kRampMaxHz, 1.0);
            tone.setSkewForCentre (1000.0);
            return { "Level ramp",
                     { TestKnob { "FROM", from, [&tv] { return tv.ramp().startDb; },
                                  [withRamp] (double v) { withRamp ([v] (TransferView::Ramp& r)
                                      { r.startDb = juce::jmin (v, r.endDb - TransferView::kRampMinSpanDb); }); },
                                  [] (double db) { return juce::String (juce::roundToInt (db)) + " dB"; } },
                       TestKnob { "TONE", tone, [&tv] { return tv.ramp().toneHz; },
                                  [withRamp] (double v) { withRamp ([v] (TransferView::Ramp& r) { r.toneHz = v; }); },
                                  toneKnob().text } } };
        }
        case TabEnvelope:  return { "Tone bursts", {} };
        case TabThd:       return { "Sine sweep",  { levelKnob() } };
        default:           return {};
    }
}

bool PostTabs::measureActive() const
{
    switch (m_activeTab)
    {
        case TabHarmonics:    return m_toneActive && ! m_toneIsWave;
        case TabOscilloscope: return m_toneActive && m_toneIsWave;
        case TabLinear:    return m_linearView  .isMeasureActive();
        case TabTransfer:  return m_transferView.isMeasureActive();
        case TabEnvelope:  return m_envelopeView.isMeasureActive();
        case TabThd:       return m_thdView     .isMeasureActive();
        default:           return false;
    }
}

void PostTabs::setMeasureActive (bool on)
{
    switch (m_activeTab)
    {
        case TabHarmonics:    setToneActive (on);           break;
        case TabOscilloscope: setToneActive (on);           break;   // the test wave (#67)
        case TabLinear:    m_linearView  .setMeasure (on);  break;
        case TabTransfer:  m_transferView.setMeasure (on);  break;
        case TabEnvelope:  m_envelopeView.setMeasure (on);  break;
        case TabThd:       m_thdView     .setMeasure (on);  break;
        default:                                            break;
    }
}

void PostTabs::stopMeasure (int tab)
{
    switch (tab)
    {
        case TabHarmonics:    if (m_toneActive && ! m_toneIsWave) setToneActive (false); break;
        case TabOscilloscope: if (m_toneActive && m_toneIsWave)   setToneActive (false); break;
        case TabLinear:    m_linearView  .setMeasure (false);       break;
        case TabTransfer:  m_transferView.setMeasure (false);       break;
        case TabEnvelope:  m_envelopeView.setMeasure (false);       break;
        case TabThd:       m_thdView     .setMeasure (false);       break;
        default:                                                    break;
    }
}

void PostTabs::setViewMeasureButtonsShown (bool on)
{
    m_linearView  .setOwnMeasureShown (on);
    m_transferView.setOwnMeasureShown (on);
    m_envelopeView.setOwnMeasureShown (on);
    m_thdView     .setOwnMeasureShown (on);
}

bool PostTabs::disarmAllStimuli()
{
    bool changed = false;
    if (m_toneActive)
    {
        m_toneActive = false;
        setToneViewActive (false);
        changed = true;
    }
    changed |= m_linearView  .disarm();
    changed |= m_transferView.disarm();
    changed |= m_envelopeView.disarm();
    changed |= m_thdView     .disarm();
    // A sweep, or the EQ curve's family by level (#62), that no view owns:
    // a project saved while measuring by level brings the family back on.
    // It stops here with the rest, or Pre would sweep with no Measure on.
    if (m_proc.isSweepMeasuring() || m_proc.isDriveFamilyOn())
    {
        m_proc.setSweepMeasuring (false);
        m_proc.setDriveFamilyOn (false);
        changed = true;
    }
    if (changed) { writeCmdBlock(); stimulusChanged(); }
    return changed;
}

//==============================================================================
void PostTabs::tick()
{
    // The processor re-snapped the test tone (sample-rate change): send Pre
    // the new frequency, or it keeps playing one off the frame grid.
    if (m_proc.harmonicsToneRevision() != m_harmToneRev)
    {
        m_harmToneRev = m_proc.harmonicsToneRevision();
        writeCmdBlock();
    }
    // By level (#62): another analysis channel starts the curves over, as it
    // restarts every average: one family never mixes two channels' readings.
    if (const int ch = m_proc.getChannelMode(); ch != m_familyChannel)
    {
        m_familyChannel = ch;
        m_proc.clearDriveFamily();
    }
    // A capture filed moves the family on to its next level, which Pre must
    // be told to play.
    if (m_activeTab == TabLinear && m_linearView.byLevel() && m_linearView.isMeasureActive()
        && m_proc.getDriveNextLevelDb() != m_sentDriveDb)
        writeCmdBlock();
    followTransport();
    drainCapture();

    const bool heard = m_cap.n > 0;   // the capture has no channels until audio arrives
    // The Waveform tab's wave (#67) is no music to find the delay from: a
    // steady wave can lock the tracker on a delay a cycle or so out. While it
    // plays the tracker hears nothing and keeps what music gave it; the wave
    // finds its own (m_waveLag, below).
    const bool waveOn = m_toneActive && m_toneIsWave;
    const bool feed   = heard && ! waveOn;
    // The Attack/Release step is a tone too, and the tracker would land half
    // a cycle out on it (#169): while it plays, the tracker finds the delay
    // from its edges.
    const bool stepOn = ! m_proc.isReleased() && m_activeTab == TabEnvelope && m_envelopeView.isMeasureActive();
    m_lagTracker.setStepTone (stepOn ? m_proc.stepToneHz() : 0.0);
    m_lagTracker.update (feed ? m_cap.pre.getReadPointer (0)  : nullptr,
                         feed ? m_cap.post.getReadPointer (0) : nullptr, feed ? m_cap.n : 0,
                         m_proc.getSampleRate(), m_capReadPos);
    m_dynView.setLagSamples (m_lagTracker.lagSamples(), m_lagTracker.settled());
    // The Waveform tab's wave (#67): its delay from the wave itself, while it plays.
    if (waveOn)
        m_waveLag.update (heard ? m_cap.pre.getReadPointer (0)  : nullptr,
                          heard ? m_cap.post.getReadPointer (0) : nullptr, m_cap.n, m_cap.elapsed,
                          m_proc.getSampleRate(), m_waveHz);
    else
        m_waveLag.reset();
    m_proc.setAlignLag (m_lagTracker.aligning() ? m_lagTracker.lagSamples() : 0);
    syncNullListen();
    if (const auto note = computeDelayNote(); note != m_delayNote)
    {
        m_delayNote = note;
        if (onHeadlineChanged) onHeadlineChanged();
    }
    m_dynView.update (m_cap);
    if (m_activeTab == TabDynamics) m_dynView.repaint();

    if (++m_tickCounter % 2 == 0)
    {
        updateViews();
        updateHeadline();
    }
}

// A measurement stimulus replaces your audio; when the host transport goes
// from playing to stopped, auto-disarm it so a tone can't keep running. The
// same while the host has released Post: nothing measures it (#127).
void PostTabs::followTransport()
{
    const bool playing = m_proc.isTransportPlaying();
    if ((m_wasTransportPlaying && ! playing) || m_proc.isReleased())
        disarmAllStimuli();
    m_wasTransportPlaying = playing;
}

// One drain of the capture ring per tick, handed to every reader of it.
void PostTabs::drainCapture()
{
    const uint64_t before = m_capReadPos;
    m_cap.n       = m_proc.readCaptureSince (m_capReadPos, m_cap.pre, m_cap.post);
    m_cap.elapsed = m_capReadPos - before;
    m_cap.endPos  = m_capReadPos;
    m_oscView.consumeCapture (m_cap);
    m_stereoView.consumeCapture (m_cap);
}

void PostTabs::updateViews()
{
    m_specView.update();
    if (m_activeTab == TabSpectrum) m_specView.repaint();

    // The tracker's delay, found from music; while it has none confirmed
    // (a kept one waits for music to confirm it) and the tab's own wave
    // plays, the wave's (PnsWaveLag.h), so the wave shows.
    if (waveLagShown())
        m_oscView.setLagSamples (m_waveLag.lag(), true, true);
    else
        m_oscView.setLagSamples (m_lagTracker.lagSamples(), m_lagTracker.aligning(), m_lagTracker.locked());
    m_oscView.setToneActive (m_toneActive);
    m_oscView.update();
    if (m_activeTab == TabOscilloscope) m_oscView.repaint();

    m_stereoView.update();
    if (m_activeTab == TabStereo) m_stereoView.repaint();

    m_harmView.update();
    m_imdView.update();
    if (m_activeTab == TabHarmonics) (m_harmShape == pns::ToneSine ? (juce::Component&) m_harmView : m_imdView).repaint();

    m_linearView.update();
    if (m_activeTab == TabLinear) m_linearView.repaint();

    m_transferView.update();
    if (m_activeTab == TabTransfer) m_transferView.repaint();

    m_envelopeView.update();
    if (m_activeTab == TabEnvelope) m_envelopeView.repaint();

    m_thdView.update();
    if (m_activeTab == TabThd) m_thdView.repaint();

    m_nullView.update();
    if (m_activeTab == TabNull) m_nullView.repaint();
}

void PostTabs::updateHeadline()
{
    const auto sm = currentSummary();
    if (sm != m_summary)
    {
        m_summary = sm;
        if (onHeadlineChanged) onHeadlineChanged();
    }
}

//==============================================================================
// Each tab answers one question: shown above the headline and as its tooltip.
const char* PostTabs::tabQuestion (int tab)
{
    switch (tab)
    {
        case TabSpectrum:     return "What does it do to the tone?";
        case TabDynamics:     return "How much does it turn the level down?";
        case TabOscilloscope: return "Does it change the shape of the wave?";
        case TabStereo:       return "Does it make the sound wider or narrower?";
        case TabNull:         return "What exactly does it change?";
        case TabHarmonics:    return "What harmonics does it add?";
        case TabLinear:       return "How does it shape the frequencies?";
        case TabTransfer:     return "How hard does it squash loud sounds?";
        case TabEnvelope:     return "How fast does it react?";
        case TabThd:          return "Where does it distort?";
        default:              return "";
    }
}

// Shown on the tabs that compare Pre and Post sample by sample, so you can
// see the plugin chain's delay and trust (or doubt) the alignment. The EQ
// curve reports its own measured delay in its readout instead.
juce::String PostTabs::computeDelayNote() const
{
    const bool usesAlignment = m_activeTab == TabDynamics || m_activeTab == TabOscilloscope
                            || m_activeTab == TabTransfer || m_activeTab == TabEnvelope;
    const double sr = m_proc.getSampleRate();
    if (! usesAlignment || ! m_proc.isPreActive() || sr <= 0.0) return {};

    if (waveLagShown())
    {
        const int lag = m_waveLag.lag();
        return "lined up for " + juce::String (lag) + " samples (" + juce::String (1000.0 * lag / sr, 1)
             + " ms) of plugin delay, found from the test wave";
    }
    if (m_lagTracker.aligning())
    {
        const int lag = m_lagTracker.lagSamples();
        if (lag == 0) return {};
        const juce::String lined = "lined up for " + juce::String (lag) + " samples ("
                                 + juce::String (1000.0 * lag / sr, 1) + " ms) of plugin delay";
        // A lag kept from before the window opened, not yet measured again.
        return m_lagTracker.locked() ? lined : lined + ", as last measured";
    }
    return m_lagTracker.settled() ? "plugin delay not measurable on this sound, assuming none"
                                  : "measuring plugin delay...";
}

//==============================================================================
// Plain-language summaries: what each tab found, in one sentence, for the
// headline above the view. Thresholds are "would a listener notice": ~1 dB for
// level, 0.5 dB of gain reduction, 0.01% THD. Below them the plugin is reported
// as leaving that property alone rather than quoting noise.
//==============================================================================
PnsTheme::Summary PostTabs::currentSummary() const
{
    switch (m_activeTab)
    {
        case TabSpectrum:     return m_specView    .summary();
        case TabDynamics:     return m_dynView     .summary();
        case TabOscilloscope: return m_oscView     .summary();
        case TabStereo:       return m_stereoView  .summary();
        case TabNull:         return m_nullView    .summary();
        case TabHarmonics:    return m_harmShape == pns::ToneSine ? m_harmView.summary() : m_imdView.summary();
        case TabLinear:       return m_linearView  .summary();
        case TabTransfer:     return m_transferView.summary();
        case TabEnvelope:     return m_envelopeView.summary();
        case TabThd:          return m_thdView     .summary();
        default:              return {};
    }
}

// Tone-control relevance. FREQ + Test Tone belong to the single-tone tabs (live tabs
// + Harmonics); LEVEL also drives the Distortion sweep. Stereo is excluded even
// though it's live: every Pre generator is mono, so a tone reads as zero side.
bool PostTabs::toneFreqOn (int tab)
{
    return (tab <= TabOscilloscope || tab == TabHarmonics);
}
bool PostTabs::toneLevelOn (int tab)
{
    return toneFreqOn (tab) || tab == TabThd;
}

//==============================================================================
void PostTabs::syncNullListen()
{
    const bool locked = m_nullLockedForTest >= 0 ? m_nullLockedForTest == 1 : m_lagTracker.locked();
    m_nullView.setLagState (locked);
    m_proc.setNullListen (m_activeTab == TabNull && m_nullView.listenRequested() && locked);
}

//==============================================================================
void PostTabs::setViewVisibility (int index)
{
    m_specView    .setVisible (index == TabSpectrum);
    m_dynView     .setVisible (index == TabDynamics);
    m_oscView     .setVisible (index == TabOscilloscope);
    m_stereoView  .setVisible (index == TabStereo);
    m_harmView    .setVisible (index == TabHarmonics && m_harmShape == pns::ToneSine);
    m_imdView     .setVisible (index == TabHarmonics && m_harmShape != pns::ToneSine);
    m_linearView  .setVisible (index == TabLinear);
    m_transferView.setVisible (index == TabTransfer);
    m_envelopeView.setVisible (index == TabEnvelope);
    m_thdView     .setVisible (index == TabThd);
    m_nullView    .setVisible (index == TabNull);
}

void PostTabs::switchTab (int index)
{
    m_activeTab = index;
    setViewVisibility (index);

    // Four extra FFTs: only run them while the Stereo tab is actually showing.
    m_proc.setStereoActive (index == TabStereo);
    // The null averages only while its tab shows; each visit starts a fresh
    // session (the processor resets it on activation). Leaving stops listening.
    m_proc.setNullActive (index == TabNull);
    if (index != TabNull) m_nullView.stopListening();
    syncNullListen();

    // Entering a tab that doesn't own the tone kills a stray tone so it can't
    // override the measurement stimulus (Pre prioritises the tone otherwise).
    // A twin tone (IMD) is the Harmonics tab's alone: it stops here, before
    // the command goes out, so its reading is held, not restarted as a sine.
    // The Waveform tab's wave (#67) plays on that tab alone, and no other
    // tab's tone plays on as Waveform's: its Measure would read off.
    const bool tonePlaysThere = m_toneIsWave
        ? index == TabOscilloscope
        : index != TabOscilloscope && toneFreqOn (index) && (m_harmShape == pns::ToneSine || index == TabHarmonics);
    if (! tonePlaysThere && m_toneActive)
    {
        m_toneActive = false;
        setToneViewActive (false);
    }
    m_summary = currentSummary();

    writeCmdBlock();   // start/stop the measurement noise with the tab
    if (onTabChanged) onTabChanged();
}
