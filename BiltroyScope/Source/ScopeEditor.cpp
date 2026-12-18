/*
  ==============================================================================
    Biltroy Scope  -  ScopeEditor.cpp
  ==============================================================================
*/

#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Theme/ScopeTheme.h"
#include "Frame/ScopeBrand.h"

using scope::Role;
namespace tk = biltroy::theme;
using scope::theme::colour;
using scope::theme::font;

namespace
{
constexpr int kPostMinW = tk::size::windowMinW, kPostMinH = tk::size::windowMinH;
constexpr int kPostMaxW = tk::size::windowMaxW, kPostMaxH = tk::size::windowMaxH;
constexpr int kScreenMarginW = 40, kScreenMarginH = 80;   // room for the host's own window chrome
constexpr float kPanelMarkH = 22.0f;        // the small panel's mark, a little larger than the main window's
}

BiltroyScopeEditor::BiltroyScopeEditor (BiltroyScopeProcessor& p)
    : AudioProcessorEditor (&p), m_proc (p)
{
    m_roleBox.addItem ("Role: Auto", 1);
    m_roleBox.addItem ("Role: Pre (before the plugin)", 2);
    m_roleBox.addItem ("Role: Post (after the plugin)", 3);
    m_roleBoxSynced = (int) m_proc.roleSetting() + 1;
    m_roleBox.setSelectedId (m_roleBoxSynced, juce::dontSendNotification);
    m_roleBox.onChange = [this]
    {
        const int id = m_roleBox.getSelectedId();
        if (id == (int) m_proc.roleSetting() + 1) return;   // nothing changed: no edit
        m_proc.setRoleSetting ((BiltroyScopeProcessor::RoleSetting) (id - 1));
        m_roleBoxSynced = id;
        // Saved with the project: a role chosen here is an edit (#141).
        m_proc.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
        timerCallback();
    };
    m_roleBox.setColour (juce::ComboBox::backgroundColourId, colour (tk::colour::surface::control));
    m_roleBox.setColour (juce::ComboBox::outlineColourId,    colour (tk::colour::surface::hairline));
    m_roleBox.setColour (juce::ComboBox::textColourId,       colour (tk::colour::text::primary));
    m_roleBox.setColour (juce::ComboBox::arrowColourId,      colour (tk::colour::text::secondary));
    addAndMakeVisible (m_roleBox);

    m_showMain.setColour (juce::TextButton::buttonColourId,  colour (tk::colour::surface::control));
    m_showMain.setColour (juce::TextButton::textColourOffId, colour (tk::colour::text::primary));
    m_showMain.setColour (juce::ComboBox::outlineColourId,   colour (tk::colour::surface::hairline));
    m_showMain.setTooltip ("Bring the Scope after your plugin to the front");
    m_showMain.onClick = [this] { showMainView(); };
    addChildComponent (m_showMain);

    // A level Pre kept while no window read it is old news.
    m_proc.preProcessor().takeInputLevel();
    show (m_proc.activeRole());
    m_panel = computePanelText();
    startTimerHz (15);   // the amber frame within a frame or two of a test signal starting
}

BiltroyScopeEditor::~BiltroyScopeEditor()
{
    stopTimer();
    m_frame.reset();   // saves the window size with the tabs' state
}

void BiltroyScopeEditor::timerCallback()
{
    const Role r = m_proc.activeRole();
    if (r != m_shown || ! m_shownOnce)
        show (r);

    // Follow a setting changed elsewhere (a project load). Only then: a pick
    // from the menu reaches onChange asynchronously, and resyncing on a mere
    // mismatch would put the old role back before it lands (#141).
    const int sel = (int) m_proc.roleSetting() + 1;
    if (sel != m_roleBoxSynced)
    {
        m_roleBoxSynced = sel;
        m_roleBox.setSelectedId (sel, juce::dontSendNotification);
    }

    if (m_frame == nullptr)
    {
        // The input level: up at once, down slowly, so a reading can be read.
        const float lin = m_testStatus ? m_testLevel : m_proc.preProcessor().takeInputLevel();
        float db = juce::Decibels::gainToDecibels (lin, -100.0f);
        if (! std::isfinite (db)) db = juce::Decibels::gainToDecibels (PlugNspectrPreProcessor::kMaxInputLevel);
        m_levelDb = db >= m_levelDb ? db : juce::jmax (db, m_levelDb - 1.5f);
        // The hint stays long enough to read, linked or not.
        if (m_hintTicks > 0 && --m_hintTicks == 0) m_showMainHint = {};
        // The IPC header is read here, once a tick, not on every paint.
        m_panel = computePanelText();
        repaint();
    }
}

void BiltroyScopeEditor::show (Role role)
{
    m_shown = role;
    m_shownOnce = true;
    if (role == Role::Post)
    {
        const bool fresh = m_frame == nullptr;
        if (fresh)
        {
            m_frame = std::make_unique<scope::ScopeFrame> (m_proc.postProcessor());
            m_frame->onSavedSize  = [this] (int w, int h) { applySavedSize (w, h); };
            m_frame->onAboutShown = [this] (bool shown) { m_roleBox.setVisible (! shown); };
            m_frame->hostBypassed = [this] { return m_proc.isHostBypassing(); };
            m_frame->onProjectChanged = [this]
            {
                m_proc.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));
            };
            addAndMakeVisible (*m_frame);
        }
        setResizable (true, true);
        setResizeLimits (kPostMinW, kPostMinH, kPostMaxW, kPostMaxH);
        setSize (tk::size::windowW, tk::size::windowH);
        if (fresh)
            m_frame->applyHostState();   // the project's tab and settings, and its window size
        m_roleBox.toFront (false);
        m_showMain.setVisible (false);
    }
    else
    {
        m_frame.reset();   // its destructor stops listening and the null
        m_roleBox.setVisible (true);   // in case About was open
        m_showMain.setVisible (role == Role::Pre);
        setResizable (false, false);
        setResizeLimits (kPanelW, kPanelH, kPanelW, kPanelH);
        setSize (kPanelW, kPanelH);
    }
    resized();
    repaint();
}

void BiltroyScopeEditor::resized()
{
    if (m_frame != nullptr)
    {
        m_frame->setBounds (getLocalBounds());
        m_roleBox.setBounds (m_frame->roleSlot());
    }
    else
    {
        const auto L = panelLayout();
        m_roleBox.setBounds (L.role);
        m_showMain.setBounds (L.button);
    }
}

// The project's window size, once, when the Post view opens: never smaller
// than the design minimum, nor larger than the screen it opens on.
void BiltroyScopeEditor::applySavedSize (int w, int h)
{
    int maxW = kPostMaxW, maxH = kPostMaxH;
    if (auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
    {
        maxW = juce::jlimit (kPostMinW, kPostMaxW, d->userArea.getWidth()  - kScreenMarginW);
        maxH = juce::jlimit (kPostMinH, kPostMaxH, d->userArea.getHeight() - kScreenMarginH);
    }
    setSize (juce::jlimit (kPostMinW, maxW, w), juce::jlimit (kPostMinH, maxH, h));
}

bool BiltroyScopeEditor::preLinked() const
{
    return m_testStatus ? m_testLinked : m_proc.preProcessor().isPostConnected();
}

bool BiltroyScopeEditor::preSending() const
{
    // Bypassed by the host, Pre plays nothing: your audio passes through.
    if (m_testStatus) return m_testSending;
    return m_proc.preProcessor().isSendingTestSignal() && ! m_proc.isHostBypassing();
}

void BiltroyScopeEditor::showMainView()
{
    // Said either way: a host may keep its plugin window hidden even when
    // asked to bring it forward, and nothing here can see that.
    m_showMainHint = m_proc.showPostWindow()
        ? juce::String ("Brought the Scope after your plugin to the front. If it isn't showing, open it from your host.")
        : juce::String ("Open the Scope after your plugin from your host: its window shows the results.");
    m_hintTicks = kHintTicks;
    m_panel = computePanelText();
    repaint();
}

BiltroyScopeEditor::PanelLayout BiltroyScopeEditor::panelLayout() const
{
    PanelLayout L;
    auto r = getLocalBounds();
    L.titleBar = r.removeFromTop (tk::size::titleBar);
    L.logo     = L.titleBar.withTrimmedLeft (16);
    r.reduce (tk::size::panelPadding, tk::size::panelPadding);
    L.role   = r.removeFromBottom (24);
    r.removeFromBottom (tk::size::gap);
    L.body   = r;
    L.status = r.removeFromTop (24);
    r.removeFromTop (8);
    auto detail = r.removeFromTop (60);
    juce::ignoreUnused (detail);
    r.removeFromTop (6);
    L.tiles  = r.removeFromTop (64);
    auto t = L.tiles;
    L.level       = t.removeFromLeft ((t.getWidth() - 10) / 2);
    t.removeFromLeft (10);
    L.sendingTile = t;
    r.removeFromTop (14);
    L.button = r.removeFromTop (40);
    L.hint   = r.removeFromTop (r.getHeight());
    return L;
}

BiltroyScopeEditor::PanelText BiltroyScopeEditor::computePanelText() const
{
    return scope::panelText (panelFacts());
}

scope::PanelFacts BiltroyScopeEditor::panelFacts() const
{
    scope::PanelFacts f;
    f.shown   = m_shown;
    f.preIdle = m_proc.preProcessor().isIdle();
    f.linked  = preLinked();
    f.sending = preSending();
    f.levelDb = m_levelDb;
    f.hint    = m_showMainHint;
    f.partnerAlive = m_proc.partnerAlive();
    f.conflict     = m_proc.rolesConflict();
    f.votedLately  = scope::panel::votedLately (juce::Time::getMillisecondCounter(), m_proc.lastVoteMs());
    return f;
}

void BiltroyScopeEditor::paint (juce::Graphics& g)
{
    if (m_frame != nullptr)
        return;   // the frame paints the whole window

    g.fillAll (colour (tk::colour::surface::window));
    const auto t = panelText();
    paintTitleBar (g, t);

    if (m_shown == Role::Pre)
    {
        paintPrePanel (g, t);
        return;
    }

    auto r = panelLayout().body;
    g.setColour (colour (tk::colour::text::primary));
    g.setFont (font (tk::font::panelTitle));
    g.drawText (t.title, r.removeFromTop (34), juce::Justification::centredLeft, true);
    r.removeFromTop (tk::size::gapSmall);

    g.setColour (colour (tk::colour::text::primary));
    g.setFont (font (tk::font::body));
    g.drawFittedText (t.detail, r.removeFromTop (60), juce::Justification::topLeft, 3);

    g.setColour (colour (tk::colour::text::secondary));
    g.setFont (font (tk::font::legend));
    g.drawFittedText (t.status, r.removeFromTop (40), juce::Justification::topLeft, 2);
}

void BiltroyScopeEditor::paintTitleBar (juce::Graphics& g, const PanelText& t) const
{
    const auto L = panelLayout();
    scope::brand::drawTitleBar (g, L.titleBar, L.logo, kPanelMarkH);

    g.setColour (colour (tk::colour::text::secondary));
    g.setFont (font (tk::font::question));
    g.drawText (t.bar, L.titleBar.withTrimmedRight (16), juce::Justification::centredRight, false);
}

void BiltroyScopeEditor::paintPrePanel (juce::Graphics& g, const PanelText& t) const
{
    const auto L = panelLayout();

    // Link status: a dot, then the line.
    auto st = L.status;
    const auto dot = st.removeFromLeft (10).toFloat().withSizeKeepingCentre (10.0f, 10.0f);
    g.setColour (colour (t.linked ? tk::colour::status::linked : tk::colour::text::secondary));
    g.fillEllipse (dot);
    st.removeFromLeft (10);
    g.setColour (colour (tk::colour::text::primary));
    g.setFont (font (tk::font::panelStatus));
    g.drawText (t.title, st, juce::Justification::centredLeft, true);

    g.setColour (colour (tk::colour::text::cursor));
    g.setFont (font (tk::font::body));
    g.drawFittedText (t.detail, L.body.withTop (L.status.getBottom() + 8).withHeight (60),
                      juce::Justification::topLeft, 3, 1.0f);

    auto tile = [&] (juce::Rectangle<int> b, const char* label)
    {
        g.setColour (colour (tk::colour::surface::plotWell));
        g.fillRoundedRectangle (b.toFloat(), (float) tk::size::radiusControl);
        auto in = b.reduced (12, 8);
        g.setColour (colour (tk::colour::text::axis));
        g.setFont (font (tk::font::axis));
        g.drawText (label, in.removeFromTop (14), juce::Justification::centredLeft, false);
        return in;
    };

    auto lv = tile (L.level, "Input level");
    g.setColour (colour (tk::colour::text::primary));
    g.setFont (font (tk::font::panelValue));
    const auto valueFont = font (tk::font::panelValue);
    const int vw = juce::roundToInt (juce::GlyphArrangement::getStringWidth (valueFont, t.levelValue)) + 2;
    g.drawText (t.levelValue, lv.removeFromLeft (vw), juce::Justification::centredLeft, false);
    lv.removeFromLeft (6);
    g.setColour (colour (tk::colour::text::secondary));
    g.setFont (font (tk::font::legend));
    g.drawText ("dBFS", lv, juce::Justification::centredLeft, false);

    auto sd = tile (L.sendingTile, "Sending");
    g.setColour (colour (tk::colour::text::primary));
    g.setFont (font (tk::font::panelStatus));
    g.drawText (t.sendingText, sd, juce::Justification::centredLeft, false);

    if (t.status.isNotEmpty())
    {
        g.setColour (colour (tk::colour::text::secondary));
        g.setFont (font (tk::font::legend));
        g.drawFittedText (t.status, L.hint, juce::Justification::centredLeft, 2);
    }
}

void BiltroyScopeEditor::paintOverChildren (juce::Graphics& g)
{
    // The amber frame, as in the main view: a test signal replaces the audio.
    if (m_frame == nullptr && m_shown == Role::Pre && panelText().sending)
    {
        g.setColour (colour (tk::colour::accent::warning));
        g.drawRect (getLocalBounds(), tk::size::warningFrame);
    }
}
