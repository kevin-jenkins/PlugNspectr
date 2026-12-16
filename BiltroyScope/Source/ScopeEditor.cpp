/*
  ==============================================================================
    Biltroy Scope  -  ScopeEditor.cpp
  ==============================================================================
*/

#include "ScopeEditor.h"
#include "../../PlugNspectrPost/Source/PluginEditor.h"
#include "Theme/ScopeTheme.h"

using scope::Role;
namespace tk = biltroy::theme;
using scope::theme::colour;
using scope::theme::font;

namespace
{
constexpr int kPostMinW = tk::size::windowMinW, kPostMinH = tk::size::windowMinH;
constexpr int kPostMaxW = tk::size::windowMaxW, kPostMaxH = tk::size::windowMaxH;
constexpr juce::uint32 kNoVotesMs = 2000;   // a partner, but no evidence of the order for this long
}

BiltroyScopeEditor::BiltroyScopeEditor (BiltroyScopeProcessor& p)
    : AudioProcessorEditor (&p), m_proc (p)
{
    m_roleBox.addItem ("Role: Auto", 1);
    m_roleBox.addItem ("Role: Pre (before the plugin)", 2);
    m_roleBox.addItem ("Role: Post (after the plugin)", 3);
    m_roleBox.setSelectedId ((int) m_proc.roleSetting() + 1, juce::dontSendNotification);
    m_roleBox.onChange = [this]
    {
        m_proc.setRoleSetting ((BiltroyScopeProcessor::RoleSetting) (m_roleBox.getSelectedId() - 1));
        timerCallback();
    };
    m_roleBox.setColour (juce::ComboBox::backgroundColourId, colour (tk::colour::surface::control));
    m_roleBox.setColour (juce::ComboBox::outlineColourId,    colour (tk::colour::surface::hairline));
    m_roleBox.setColour (juce::ComboBox::textColourId,       colour (tk::colour::text::primary));
    m_roleBox.setColour (juce::ComboBox::arrowColourId,      colour (tk::colour::text::secondary));
    addAndMakeVisible (m_roleBox);

    show (m_proc.activeRole());
    startTimerHz (5);
}

BiltroyScopeEditor::~BiltroyScopeEditor()
{
    stopTimer();
    m_postEd.reset();
}

void BiltroyScopeEditor::timerCallback()
{
    const Role r = m_proc.activeRole();
    if (r != m_shown || ! m_shownOnce)
        show (r);

    const int sel = (int) m_proc.roleSetting() + 1;
    if (m_roleBox.getSelectedId() != sel)
        m_roleBox.setSelectedId (sel, juce::dontSendNotification);
    repaint();
}

void BiltroyScopeEditor::show (Role role)
{
    m_shown = role;
    m_shownOnce = true;
    if (role == Role::Post)
    {
        if (m_postEd == nullptr)
        {
            m_postEd = std::make_unique<PlugNspectrPostEditor> (m_proc.postProcessor());
            m_postEd->setResizable (false, false);   // the Scope window resizes it
            addAndMakeVisible (*m_postEd);
        }
        const int w = juce::jlimit (kPostMinW, kPostMaxW, m_postEd->getWidth());
        const int h = juce::jlimit (kPostMinH, kPostMaxH, m_postEd->getHeight());
        setResizable (true, true);
        setResizeLimits (kPostMinW, kPostMinH + kStripHeight, kPostMaxW, kPostMaxH + kStripHeight);
        setSize (w, h + kStripHeight);
    }
    else
    {
        m_postEd.reset();   // its destructor stops listening and the null
        setResizable (false, false);
        setResizeLimits (kPanelW, kPanelH, kPanelW, kPanelH);
        setSize (kPanelW, kPanelH);
    }
    resized();
    repaint();
}

void BiltroyScopeEditor::resized()
{
    if (m_postEd != nullptr)
    {
        m_postEd->setBounds (0, 0, getWidth(), getHeight() - kStripHeight);
        m_roleBox.setBounds (getWidth() - 250 - tk::size::gapSmall,
                             getHeight() - kStripHeight + 4, 250, kStripHeight - 8);
    }
    else
    {
        constexpr int pad = tk::size::panelPadding;
        m_roleBox.setBounds (pad, getHeight() - 24 - pad + 4, getWidth() - 2 * pad, 24);
    }
}

juce::String BiltroyScopeEditor::roleStripText() const
{
    return m_proc.roleSetting() == BiltroyScopeProcessor::RoleSetting::Auto
         ? "Biltroy Scope  -  Post, found from its place after the plugin"
         : "Biltroy Scope  -  Post, set by hand";
}

BiltroyScopeEditor::PanelText BiltroyScopeEditor::panelText() const
{
    PanelText t;
    auto& pre = m_proc.preProcessor();
    switch (m_shown)
    {
        case Role::Pre:
            t.title  = juce::String::fromUTF8 ("Sending to Scope \xe2\x86\x93");
            t.detail = "This Scope is before the plugin you're testing. The Scope after it shows the measurements.";
            if (pre.isIdle())
                t.status = "Another Biltroy Scope pair is already running: only one pair per project. Passing audio through.";
            else
                t.status = pre.isPostConnected() ? "Connected to the Scope after the plugin."
                                                 : "Waiting for a Scope after the plugin...";
            break;
        case Role::Idle:
            t.title  = "Not in use";
            t.detail = "Another Biltroy Scope pair is already running: only one pair per project. This one passes audio through.";
            t.status = "Remove it. Its role switch has no effect while the pair runs.";
            break;
        case Role::Post:
        case Role::Unknown:
            t.title = "Finding its place in the chain...";
            if (! m_proc.partnerAlive())
            {
                t.detail = "Put one Biltroy Scope before the plugin you're testing and one after it, and play.";
                t.status = "Only this Scope is running.";
            }
            else if (m_proc.rolesConflict())
            {
                t.detail = "Both Scopes look first in the chain: they seem to run side by side (different tracks?), not one after the other.";
                t.status = "Put both on the same track around the plugin, or set the roles by hand below.";
            }
            else if (m_proc.lastVoteMs() == 0 || juce::Time::getMillisecondCounter() - m_proc.lastVoteMs() > kNoVotesMs)
            {
                t.detail = "Found the other Scope. Press play: the order the host runs them in decides which is which.";
                t.status = "If this stays while playing, this host doesn't show the order: set the roles by hand below.";
            }
            else
            {
                t.detail = "Found the other Scope, and the host is playing.";
                t.status = "Listening for the order...";
            }
            break;
    }
    return t;
}

void BiltroyScopeEditor::paint (juce::Graphics& g)
{
    if (m_postEd != nullptr)
    {
        const auto strip = getLocalBounds().removeFromBottom (kStripHeight);
        g.setColour (colour (tk::colour::surface::bar));
        g.fillRect (strip);
        g.setColour (colour (tk::colour::surface::hairline));
        g.drawHorizontalLine (strip.getY(), 0.0f, (float) getWidth());
        g.setColour (colour (tk::colour::text::secondary));
        g.setFont (font (tk::font::legend));
        g.drawText (roleStripText(), strip.reduced (tk::size::gap, 0).withTrimmedRight (260),
                    juce::Justification::centredLeft, true);
        return;
    }

    g.fillAll (colour (tk::colour::surface::window));
    const auto t = panelText();
    auto r = getLocalBounds().reduced (tk::size::panelPadding);
    r.removeFromBottom (24 + tk::size::gap);   // the role switch

    g.setColour (colour (tk::colour::text::primary));
    g.setFont (font (tk::font::panelTitle));
    g.drawText (t.title, r.removeFromTop (34), juce::Justification::centredLeft, true);
    r.removeFromTop (tk::size::gapSmall);

    g.setColour (colour (tk::colour::text::primary));
    g.setFont (font (tk::font::body));
    g.drawFittedText (t.detail, r.removeFromTop (48), juce::Justification::topLeft, 3);

    g.setColour (colour (tk::colour::text::secondary));
    g.setFont (font (tk::font::legend));
    g.drawFittedText (t.status, r.removeFromTop (40), juce::Justification::topLeft, 2);
}
