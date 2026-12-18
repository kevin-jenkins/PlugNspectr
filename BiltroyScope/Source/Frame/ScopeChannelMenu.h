/*
  ==============================================================================
    Biltroy Scope  -  Frame/ScopeChannelMenu.h

    The title bar's channel chip: it shows the channel Post analyses and opens
    a menu of the four, each with a line on what it means and a check on the
    current one. The choice is Post's channel mode (saved with the project,
    as 1.x saves it), global across tabs; the test signals follow it.

    On a tab where one channel makes no sense (Stereo, and EQ curve in a
    two-curve mode) the chip reads "Both channels" and takes no input.

    For keyboard and screen reader the chip is a button that expands a menu,
    and the menu's items are checkable: the current one is checked.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "../Theme/ScopeTheme.h"
#include "../../../PlugNspectrPost/Source/PluginProcessor.h"

namespace scope
{
struct ChannelChoice
{
    int mode;                  // PlugNspectrPostProcessor::ChannelMode
    const char* label;
    const char* description;
    const char* icon;          // a 20 x 14 SVG path, drawn as a stroke
};

// The menu's choices, in order.
inline const std::array<ChannelChoice, 4>& channelChoices()
{
    using P = PlugNspectrPostProcessor;
    static const std::array<ChannelChoice, 4> c { {
        { P::ChanLR,   "Stereo", "Both channels summed (L+R). The default.",
          "M7 1.5a5.5 5.5 0 1 0 0 11a5.5 5.5 0 1 0 0-11M13 1.5a5.5 5.5 0 1 0 0 11a5.5 5.5 0 1 0 0-11" },
        { P::ChanL,    "Left",   "Left channel only",
          "M7 1.5a5.5 5.5 0 1 0 0 11a5.5 5.5 0 1 0 0-11" },
        { P::ChanR,    "Right",  "Right channel only",
          "M13 1.5a5.5 5.5 0 1 0 0 11a5.5 5.5 0 1 0 0-11" },
        { P::ChanSide, "Side",   "What differs between L and R (L-R)",
          "M7 1.5a5.5 5.5 0 1 0 0 11a5.5 5.5 0 1 0 0-11M13 1.5a5.5 5.5 0 1 0 0 11a5.5 5.5 0 1 0 0-11M10 3v8" } } };
    return c;
}

inline const ChannelChoice& channelChoiceFor (int mode)
{
    for (const auto& c : channelChoices())
        if (c.mode == mode) return c;
    return channelChoices()[0];
}

class ChannelChip : public juce::Button
{
public:
    static constexpr const char* kBothChannels = "Both channels";
    static constexpr int kMenuW = 320;

    ChannelChip() : juce::Button ("Channel")
    {
        setMouseClickGrabsKeyboardFocus (false);   // the host keeps its keys
        setWantsKeyboardFocus (true);
        m_menuLook.setColour (juce::PopupMenu::backgroundColourId, theme::colour (::biltroy::theme::colour::surface::control));
        updateText();
    }

    // An open menu is a desktop window of its own that would outlive the
    // chip, still drawing with the chip's look: close it first (this also
    // takes the look off it).
    ~ChannelChip() override
    {
        if (m_open) juce::PopupMenu::dismissAllActiveMenus();
    }

    // The channel shown and checked. Doesn't notify.
    void setMode (int mode) { if (mode != m_mode) { m_mode = mode; updateText(); } }
    int  mode() const       { return m_mode; }

    // False where one channel makes no sense: "Both channels", no input.
    void setApplies (bool on)
    {
        if (on == m_applies) return;
        m_applies = on;
        setEnabled (on);
        updateText();
    }
    bool applies() const { return m_applies; }

    // What the chip reads.
    juce::String text() const { return m_applies ? juce::String (channelChoiceFor (m_mode).label) : juce::String (kBothChannels); }

    bool isMenuOpen() const { return m_open; }

    // A choice from the menu, as a ChannelMode.
    std::function<void (int mode)> onChoose;

    // The menu the chip opens (also a test seam): item id = index + 1.
    juce::PopupMenu buildMenu()
    {
        juce::PopupMenu m;
        m.setLookAndFeel (&m_menuLook);
        const auto& cs = channelChoices();
        for (size_t i = 0; i < cs.size(); ++i)
        {
            // The text is what a screen reader reads (the row draws itself).
            juce::PopupMenu::Item item (juce::String (cs[i].label) + ": " + cs[i].description);
            item.itemID = (int) i + 1;
            item.isTicked = (cs[i].mode == m_mode);
            item.customComponent = new ChoiceItem (cs[i], item.isTicked);
            m.addItem (std::move (item));
        }
        return m;
    }

    // The menu's answer: an item id, or 0 if dismissed.
    void choose (int itemId)
    {
        m_open = false;
        repaint();
        notify (juce::AccessibilityEvent::valueChanged);
        const auto& cs = channelChoices();
        // A menu left open while the tab changed to one that uses both
        // channels chooses nothing.
        if (! m_applies || itemId < 1 || itemId > (int) cs.size()) return;
        const int mode = cs[(size_t) itemId - 1].mode;
        setMode (mode);
        notify (juce::AccessibilityEvent::titleChanged);
        if (onChoose) onChoose (mode);
    }

    void clicked() override
    {
        if (! m_applies || m_open) return;   // one menu at a time
        m_open = true;
        repaint();
        notify (juce::AccessibilityEvent::valueChanged);
        juce::Component::SafePointer<ChannelChip> safe (this);
        const int current = currentItemId();
        buildMenu().showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this)
                                                             .withInitiallySelectedItem (current)
                                                             .withMinimumWidth (kMenuW)
                                                             .withPreferredPopupDirection (juce::PopupMenu::Options::PopupDirection::downwards),
                                   [safe] (int r) { if (safe != nullptr) safe->choose (r); });
    }

    bool keyPressed (const juce::KeyPress& k) override
    {
        if (k == juce::KeyPress::returnKey || k == juce::KeyPress::spaceKey || k == juce::KeyPress::downKey)
        {
            clicked();
            return true;
        }
        return juce::Button::keyPressed (k);
    }

    void paintButton (juce::Graphics& g, bool over, bool) override
    {
        namespace tk = ::biltroy::theme;
        using theme::colour;
        const auto b = getLocalBounds().toFloat().reduced (0.5f);
        const float r = (float) tk::size::radiusControl;

        if (! m_applies)
        {
            juce::Path outline;
            outline.addRoundedRectangle (b, r);
            juce::Path dashed;
            const float dash[] = { 4.0f, 3.0f };
            juce::PathStrokeType ((float) tk::size::hairline).createDashedStroke (dashed, outline, dash, 2);
            g.setColour (colour (tk::colour::surface::hairline));
            g.fillPath (dashed);
            g.setColour (colour (tk::colour::text::secondary));
            g.setFont (theme::font (tk::font::body));
            g.drawText (kBothChannels, getLocalBounds().reduced (12, 0), juce::Justification::centredLeft, false);
            return;
        }

        g.setColour (colour (tk::colour::surface::control));
        g.fillRoundedRectangle (b, r);
        const bool lit = m_open || over || hasKeyboardFocus (false);
        g.setColour (colour (m_open ? tk::colour::accent::brand
                                    : lit ? tk::colour::text::cursor : tk::colour::surface::hairline));
        g.drawRoundedRectangle (b, r, (float) tk::size::hairline);

        auto area = getLocalBounds().reduced (12, 0);
        const auto& c = channelChoiceFor (m_mode);
        auto iconArea = area.removeFromLeft (20).toFloat().withSizeKeepingCentre (20.0f, 14.0f);
        strokeIcon (g, c.icon, iconArea, colour (tk::colour::text::cursor));
        area.removeFromLeft (8);

        auto chevron = area.removeFromRight (10).toFloat().withSizeKeepingCentre (10.0f, 6.0f);
        juce::Path v;
        v.startNewSubPath (chevron.getX() + 1.0f, chevron.getY() + 1.0f);
        v.lineTo (chevron.getCentreX(), chevron.getBottom() - 1.0f);
        v.lineTo (chevron.getRight() - 1.0f, chevron.getY() + 1.0f);
        g.setColour (colour (tk::colour::text::secondary));
        g.strokePath (v, juce::PathStrokeType (tk::stroke::icon, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        g.setColour (colour (tk::colour::text::primary));
        g.setFont (theme::font (tk::font::control));
        g.drawText (c.label, area.withTrimmedRight (8), juce::Justification::centredLeft, false);
    }

    static void strokeIcon (juce::Graphics& g, const char* svg, juce::Rectangle<float> area, juce::Colour ink)
    {
        auto p = juce::Drawable::parseSVGPath (svg);
        p.applyTransform (juce::AffineTransform::translation (area.getX(), area.getY()));
        g.setColour (ink);
        g.strokePath (p, juce::PathStrokeType (::biltroy::theme::stroke::icon));
    }

    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override
    {
        // A button that expands a menu; the title names the current channel.
        struct Handler : juce::AccessibilityHandler
        {
            explicit Handler (ChannelChip& c)
                : juce::AccessibilityHandler (c, juce::AccessibilityRole::button,
                                              juce::AccessibilityActions()
                                                  .addAction (juce::AccessibilityActionType::press,    [&c] { c.clicked(); })
                                                  .addAction (juce::AccessibilityActionType::showMenu, [&c] { c.clicked(); })),
                  chip (c) {}
            juce::String getTitle() const override { return "Channel: " + chip.text(); }
            juce::String getHelp() const override
            {
                return chip.applies() ? "Opens the channel menu" : "This tab uses both channels";
            }
            juce::AccessibleState getCurrentState() const override
            {
                auto s = juce::AccessibilityHandler::getCurrentState().withExpandable();
                return chip.isMenuOpen() ? s.withExpanded() : s.withCollapsed();
            }
            ChannelChip& chip;
        };
        return std::make_unique<Handler> (*this);
    }

private:
    // One row of the menu: icon, label over its description, a check.
    class ChoiceItem : public juce::PopupMenu::CustomComponent
    {
    public:
        ChoiceItem (const ChannelChoice& c, bool ticked) : choice (c), on (ticked) {}
        void getIdealSize (int& w, int& h) override { w = kMenuW; h = 52; }
        void paint (juce::Graphics& g) override
        {
            namespace tk = ::biltroy::theme;
            using theme::colour;
            const auto b = getLocalBounds().toFloat().reduced (4.0f, 1.0f);
            if (on || isItemHighlighted())
            {
                g.setColour (colour (on ? tk::colour::selection::segment : tk::colour::selection::tab));
                g.fillRoundedRectangle (b, (float) tk::size::radiusSegment);
            }
            auto area = getLocalBounds().reduced (14, 8);
            auto icon = area.removeFromLeft (20).removeFromTop (18).toFloat().withSizeKeepingCentre (20.0f, 14.0f);
            strokeIcon (g, choice.icon, icon, colour (on ? tk::colour::accent::brand : tk::colour::text::secondary));
            area.removeFromLeft (10);
            auto tick = area.removeFromRight (16);
            if (on)
            {
                // A drawn check: no font has to carry the glyph.
                const auto t = tick.toFloat().removeFromTop (16.0f).reduced (2.0f, 3.0f);
                juce::Path check;
                check.startNewSubPath (t.getX(), t.getCentreY());
                check.lineTo (t.getX() + t.getWidth() * 0.38f, t.getBottom());
                check.lineTo (t.getRight(), t.getY());
                g.setColour (colour (tk::colour::accent::brand));
                g.strokePath (check, juce::PathStrokeType (tk::stroke::icon, juce::PathStrokeType::curved,
                                                           juce::PathStrokeType::rounded));
            }
            g.setColour (colour (tk::colour::text::primary));
            g.setFont (theme::font (tk::font::control));
            g.drawText (choice.label, area.removeFromTop (18), juce::Justification::centredLeft, false);
            g.setColour (colour (tk::colour::text::secondary));
            g.setFont (theme::font (tk::font::legend));
            g.drawText (choice.description, area.removeFromTop (16), juce::Justification::centredLeft, false);
        }
        const ChannelChoice& choice;
        const bool on;
    };

    void updateText()
    {
        setTooltip (m_applies ? juce::String ("Which channel to analyze: ") + channelChoiceFor (m_mode).description
                              : juce::String ("This tab uses both channels"));
        repaint();
    }

    // The current channel's item id.
    int currentItemId() const
    {
        const auto& cs = channelChoices();
        for (size_t i = 0; i < cs.size(); ++i)
            if (cs[i].mode == m_mode) return (int) i + 1;
        return 1;
    }
    void notify (juce::AccessibilityEvent ev)
    {
        if (auto* h = getAccessibilityHandler()) h->notifyAccessibilityEvent (ev);
    }

    int  m_mode = PlugNspectrPostProcessor::ChanLR;
    bool m_applies = true;
    bool m_open = false;
    juce::LookAndFeel_V4 m_menuLook;
};
} // namespace scope
