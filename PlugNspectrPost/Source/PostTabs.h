/*
  ==============================================================================
    PlugNspectrPost  -  PostTabs.h

    The ten tabs' content and what drives it, apart from any window chrome: the
    views, the 60 Hz feed from the processor (capture, lag, null), the test
    signals each tab starts (tone, noise, ramp, step, sweep), and the saved
    state. PlugNspectr 1.x's editor and Biltroy Scope's frame each put their
    own header and dock around one of these.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include <array>
#include <functional>
#include <optional>
#include "PlugNspectrTheme.h"
#include "PluginProcessor.h"
#include "PnsAnalysis.h"
#include "PnsLagTracker.h"
#include "PnsWaveLag.h"
#include "Views/ViewOptions.h"
#include "Views/SpectrumView.h"
#include "Views/DynamicsView.h"
#include "Views/OscilloscopeView.h"
#include "Views/StereoView.h"
#include "Views/HarmonicsView.h"
#include "Views/ImdView.h"
#include "Views/LinearView.h"
#include "Views/TransferView.h"
#include "Views/EnvelopeView.h"
#include "Views/ThdSweepView.h"
#include "Views/NullView.h"
#include "Views/ExportTable.h"

// Tab order, as laid out left to right in the dock: the LISTEN tabs first, then
// the test-signal tabs from kFirstMeasTab. Named so no code hardcodes an index.
struct PostTabIds
{
    enum Tab
    {
        TabSpectrum = 0, TabDynamics, TabOscilloscope, TabStereo, TabNull,
        TabHarmonics, TabLinear, TabTransfer, TabEnvelope, TabThd,
        TabCount
    };
    static constexpr int kFirstMeasTab = TabHarmonics;   // first tab in the dock's TEST group
    // A tab whose dock plays a test signal with Measure: every TEST tab, and
    // the Waveform tab, a LISTEN tab that can also play a test wave (#67).
    static constexpr bool hasTestSignal (int tab) { return tab >= kFirstMeasTab || tab == TabOscilloscope; }
};

class PostTabs : public juce::Component,
                 public PostTabIds
{
public:
    explicit PostTabs (PlugNspectrPostProcessor& p);
    ~PostTabs() override;   // stops every test signal, the null and the gates

    void resized() override;   // the active view fills the component

    // ── One 60 Hz tick: the processor's audio into the views.
    void tick();

    // ── Tabs
    void switchTab (int index);
    int  activeTab() const noexcept { return m_activeTab; }
    // The active tab's view, and its numbers if it exports any (#58).
    juce::Component& activeView();
    const pns::exporting::Source* activeExport();
    static const char* tabQuestion (int tab);
    static bool toneFreqOn  (int tab);   // TONE and Test Tone belong to this tab
    static bool toneLevelOn (int tab);   // LEVEL does

    // ── What the active tab found, and how Pre and Post are lined up
    const PnsTheme::Summary& summary() const noexcept { return m_summary; }
    PnsTheme::Summary currentSummary() const;
    const juce::String& delayNote() const noexcept { return m_delayNote; }

    // ── Test signals. The tone's ranges and steps; a value is snapped to them.
    static juce::NormalisableRange<double> toneHzRange() { return { 20.0, 20000.0, 1.0 }; }
    static juce::NormalisableRange<double> toneDbRange() { return { -48.0, 0.0, 0.5 }; }
    void   setToneFreq  (double hz);
    void   setToneLevel (double db);
    void   setToneActive (bool on);
    double toneFreq()  const noexcept { return m_toneFreq; }
    double toneLevel() const noexcept { return m_toneLevel; }
    bool   toneActive() const noexcept { return m_toneActive; }
    bool   isStimulusActive() const;
    // The Harmonics tab's test signal (pns::ToneShape): the pure tone, or a
    // twin tone for intermodulation (backlog #65), which the IMD view shows.
    // Saved with the project. The twin tone plays on the Harmonics tab only.
    void     setHarmonicsShape (uint32_t shape);
    uint32_t harmonicsShape() const noexcept { return m_harmShape; }
    // The Waveform tab's test wave (#67): the sine, or a band-limited square,
    // saw or triangle (pns::ToneShape), at TONE and LEVEL. Saved with the
    // project; it plays on the Waveform tab only, while its Measure is on.
    static constexpr uint32_t kWaves[] = { pns::ToneSine, pns::ToneSquare, pns::ToneSaw, pns::ToneTriangle };
    static constexpr int kNumWaves = 4;
    void     setWave (uint32_t shape);
    uint32_t wave() const noexcept { return m_wave; }
    void     setWaveFreq  (double hz);   // its own TONE and LEVEL, saved with it
    // Its LEVEL stops short of 0 dBFS: a clean plugin's output at the top
    // would read as clipping, the tops cut off at full scale.
    static juce::NormalisableRange<double> waveDbRange() { return { -48.0, -1.0, 0.5 }; }
    void     setWaveLevel (double db);
    double   waveFreq()  const noexcept { return m_waveHz; }
    double   waveLevel() const noexcept { return m_waveDb; }
    int      waveLagForTest() const noexcept { return m_waveLag.lag(); }   // -1: none found
    // The Waveform view is lined up by the wave's own delay: it plays, has
    // one, and music has confirmed none.
    bool     waveLagShown() const noexcept
    { return m_toneActive && m_toneIsWave && ! m_lagTracker.locked() && m_waveLag.lag() >= 0; }
    const pns::LagTracker& lagTrackerForTest() const noexcept { return m_lagTracker; }
    pns::LagTracker&       lagTrackerForTest() noexcept       { return m_lagTracker; }
    static juce::String waveName (uint32_t shape);
    // ── A TEST tab's test-signal panel, as Scope's dock shows it: the signal
    // its Measure plays, and up to kMaxTestKnobs knobs, laid out right to left
    // from Measure (the last knob sits beside it). The dock draws whatever a
    // tab describes here; a tab adds a knob by adding it to testPanel().
    struct TestKnob
    {
        juce::String label;                               // "TONE": short, upper case
        juce::NormalisableRange<double> range;            // its span, step and skew
        std::function<double()>               get;        // the value now
        std::function<void (double)>          set;        // a turn of the knob
        std::function<juce::String (double)>  text;       // the readout: "1.0 kHz"
    };
    struct TestPanel
    {
        juce::String          signal;   // under Measure: "White noise"; empty on a tab with no test signal
        std::vector<TestKnob> knobs;
    };
    static constexpr int kMaxTestKnobs = 3;
    TestPanel testPanel (int tab);
    // Measure: the active tab's own signal, started or stopped. A tab with a
    // signal of its own adds its case to all three.
    bool   measureActive() const;
    void   setMeasureActive (bool on);
    void   stopMeasure (int tab);                  // that tab's own signal, shown or not
    void   setViewMeasureButtonsShown (bool on);   // false: the dock's Measure stands in for them
    bool   disarmAllStimuli();   // true if anything was playing
    void   writeCmdBlock();      // tell Pre what to play now
    bool   channelChoiceApplies() const;   // the analysis channel means something here
    void   stopNullListening() { m_nullView.stopListening(); }

    // ── Saved state (the processor keeps it with the project)
    // False if refused: the host loaded a state this window hasn't taken yet.
    bool pushState (int windowW, int windowH);
    bool hostStateChanged() const;
    // The window size a project keeps, beside the tabs' state.
    struct WindowSize { int width = 0, height = 0; };
    // Applies the project's tabs and settings; returns its window size, if it kept one.
    std::optional<WindowSize> applyHostState();

    // ── Callbacks for the chrome around it
    std::function<void()> onTabChanged;        // after switchTab
    std::function<void()> onStimulusChanged;   // a test signal started or stopped
    std::function<void()> onHeadlineChanged;   // summary or delay note changed
    std::function<void()> onTestPanelChanged;  // the active tab's testPanel() changed (EQ curve by level)
    // You changed a setting saved with the project that no host parameter
    // carries (the tone, its level, the ramp, Linear's curves, #137): the
    // host should mark the project changed. Not for a load or a tab switch.
    std::function<void()> onEdited;

    // ── The views, for the chrome's test seams
    SpectrumView&     spectrumView()     noexcept { return m_specView; }
    DynamicsView&     dynamicsView()     noexcept { return m_dynView; }
    OscilloscopeView& oscilloscopeView() noexcept { return m_oscView; }
    StereoView&       stereoView()       noexcept { return m_stereoView; }
    HarmonicsView&    harmonicsView()    noexcept { return m_harmView; }
    ImdView&          imdView()          noexcept { return m_imdView; }
    // The plots' look, for the views drawn with the shared plot component
    // (every tab).
    void setPlotStyle (const pns::plot::PlotStyle& s)
    {
        m_specView.setPlotStyle (s);
        m_dynView.setPlotStyle (s);
        m_oscView.setPlotStyle (s);
        m_stereoView.setPlotStyle (s);
        m_nullView.setPlotStyle (s);
        m_linearView.setPlotStyle (s);
        m_transferView.setPlotStyle (s);
        m_thdView.setPlotStyle (s);
        m_harmView.setPlotStyle (s);
        m_imdView.setPlotStyle (s);
        m_envelopeView.setPlotStyle (s);
    }

    LinearView&       linearView()       noexcept { return m_linearView; }
    TransferView&     transferView()     noexcept { return m_transferView; }
    EnvelopeView&     envelopeView()     noexcept { return m_envelopeView; }
    ThdSweepView&     thdView()          noexcept { return m_thdView; }
    NullView&         nullView()         noexcept { return m_nullView; }
    const LinearView& linearView() const noexcept { return m_linearView; }

    void setNullLagLockedForTest (bool l) { m_nullLockedForTest = l ? 1 : 0; syncNullListen(); }

private:
    void drainCapture();
    void followTransport();
    void updateViews();
    void updateHeadline();
    juce::String computeDelayNote() const;
    void setViewVisibility (int index);
    // Which view shows a tab (Harmonics: its shape's), every view in the
    // order they were added, and a tab's own Measure: its view's, or the
    // shared tone on Harmonics and Waveform.
    juce::Component* tabView (int tab);
    std::array<juce::Component*, 11> allViews();
    MeasureControl*       measureControl (int tab);
    const MeasureControl* measureControl (int tab) const;
    bool toneIsTabs (int tab) const;   // the tone plays as that tab's own signal
    void syncNullListen();   // Post plays the difference only while Null shows, Listen is on and the delay is known (#53)
    void stimulusChanged();
    void setToneViewActive (bool on);      // the shape's own view (Harmonics or IMD) starts or holds

    PlugNspectrPostProcessor& m_proc;

    int  m_activeTab = 0;
    bool m_applying = false;   // applyHostState is setting things: no onEdited
    void edited() { if (! m_applying && onEdited) onEdited(); }
    int  m_tickCounter = 0;
    int  m_stateGen = -1;           // processor stateGeneration() last applied
    int  m_nullLockedForTest = -1;  // -1: follow the LagTracker

    bool     m_toneActive = false;
    uint32_t m_harmToneRev = 0;     // processor harmonicsToneRevision() last sent
    float    m_sentDriveDb = 0.0f;  // the drive level last sent with the sweep (EQ curve by level, #62)
    int      m_familyChannel = 0;   // the analysis channel the family's curves are on
    double   m_toneFreq  = 1000.0;
    double   m_toneLevel = -6.0;    // test-tone level, dBFS
    uint32_t m_harmShape = pns::ToneSine;   // the Harmonics tab's test signal (pns::ToneShape)
    uint32_t m_wave      = pns::ToneSine;   // the Waveform tab's test wave (pns::ToneShape, #67)
    double   m_waveHz    = 100.0;           // its TONE: a few cycles in the default 20 ms window
    double   m_waveDb    = -6.0;            // its LEVEL, the wave's peak in dBFS
    // The plugin's delay found from the wave itself, for the Waveform view
    // while the delay tracker has none (a steady tone gives it none).
    pns::analysis::WaveLag m_waveLag;
    // The tone playing is the Waveform tab's wave, not the Harmonics tab's
    // signal: it plays m_wave, and no Harmonics reading or scan takes it.
    bool     m_toneIsWave = false;
    bool     m_wasTransportPlaying = true;   // edge-detect playing -> stopped

    PnsTheme::Summary m_summary;
    juce::String      m_delayNote;

    CaptureChunk      m_cap;          // this tick's capture, shared by every raw-audio reader
    uint64_t          m_capReadPos = 0;
    pns::LagTracker&  m_lagTracker;   // owned by the processor (outlives the window); Post-vs-Pre latency, shared by Dynamics + Waveform
    SpectrumView      m_specView;
    DynamicsView      m_dynView;
    OscilloscopeView  m_oscView;
    StereoView        m_stereoView;
    HarmonicsView     m_harmView;
    ImdView           m_imdView;
    LinearView        m_linearView;
    TransferView      m_transferView;
    EnvelopeView      m_envelopeView;
    ThdSweepView      m_thdView;
    NullView          m_nullView;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PostTabs)
};
