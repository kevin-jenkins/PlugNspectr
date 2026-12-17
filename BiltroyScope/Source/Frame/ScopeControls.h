/*
  ==============================================================================
    Biltroy Scope  -  ScopeControls.h

    The look of the tabs' own controls (kevin-jenkins/biltroy-bench-backlog#125).
    The frame sets it on the tab content, so a view draws none of its own:
    it builds plain JUCE controls and says what they are with JUCE's flags.

      Segmented control  TextButtons with setClickingTogglesState (true) and
                         one radio group id, side by side; join them with
                         setConnectedEdges (ConnectedOnLeft / ConnectedOnRight
                         on the inner edges). The chosen one fills with
                         selection.segment; outer corners round at
                         radiusSegment. Give them size.segmentHeight.
      Plain button       a TextButton, nothing set. size.controlHeight.
      Dashed button      a TextButton with the property kDashed set:
                           b.getProperties().set (scope::ControlsLookAndFeel::kDashed, true);
                         no fill, a dashed outline: an offer, not a setting.
      ComboBox / menu    as they are; drawn in the same tokens.

    A Plain button that is on (a toggle, a chosen option) fills like a
    chosen segment and takes a bright outline. 1.x's "armed" property is not
    drawn amber here: in Scope amber means only that Scope is changing what
    you hear, and the frame says that (#95).

    Hover and keyboard focus brighten the outline (text.secondary, then
    text.cursor). The focus outline shows only while the keyboard is in use
    (FocusVisibility below): a click doesn't leave a ring behind. A disabled
    control is drawn at kDisabledAlpha.

    The look draws from tokens only: a view's own setColour() on a control
    inside the frame is ignored.
  ==============================================================================
*/
#pragma once

#include <JuceHeader.h>
#include "../Theme/ScopeTheme.h"

namespace scope
{
class ControlsLookAndFeel : public juce::LookAndFeel_V4
{
public:
    static constexpr const char* kDashed = "scope.dashed";
    static constexpr float kDisabledAlpha = 0.4f;

    // Whether keyboard focus is drawn: on after a key, off after a click.
    void setFocusVisible (bool v) { m_focusVisible = v; }
    bool focusVisible() const     { return m_focusVisible; }

    enum class Kind { Plain, Segment, Dashed };

    static Kind kindOf (const juce::Button& b)
    {
        if ((bool) b.getProperties().getWithDefault (kDashed, false)) return Kind::Dashed;
        if (b.getRadioGroupId() != 0)                                return Kind::Segment;
        return Kind::Plain;
    }

    // What a button is drawn in, by state. Tokens only.
    struct Colours { juce::Colour fill, edge, text; bool hasFill = true; };
    static Colours coloursFor (Kind kind, bool on, bool over, bool down, bool focused, bool enabled)
    {
        namespace tk = ::biltroy::theme;
        using theme::colour;
        Colours c;
        const bool lit = over || down || focused;
        c.edge = colour (focused ? tk::colour::text::cursor
                       : lit     ? tk::colour::text::secondary
                                 : tk::colour::surface::hairline);
        switch (kind)
        {
            case Kind::Segment:
                c.fill = colour (on ? tk::colour::selection::segment : tk::colour::surface::control);
                c.text = colour (on ? tk::colour::text::primary : tk::colour::text::secondary);
                break;
            case Kind::Dashed:
                c.hasFill = false;
                c.fill = colour (tk::colour::surface::window);
                c.text = colour (lit ? tk::colour::text::primary : tk::colour::text::secondary);
                if (! focused && ! lit) c.edge = colour (tk::colour::text::axis);
                break;
            case Kind::Plain:
                c.fill = colour (on ? tk::colour::selection::segment : tk::colour::surface::control);
                c.text = colour (tk::colour::text::primary);
                if (on && ! focused) c.edge = colour (tk::colour::text::primary);   // on reads as on, not as hover
                break;
        }
        if (! enabled)
        {
            c.fill = c.fill.withMultipliedAlpha (kDisabledAlpha);
            c.edge = c.edge.withMultipliedAlpha (kDisabledAlpha);
            c.text = c.text.withMultipliedAlpha (kDisabledAlpha);
        }
        return c;
    }

    // The outline of a button: a segment rounds only its free corners.
    static juce::Path shapeOf (const juce::Button& b, Kind kind)
    {
        namespace tk = ::biltroy::theme;
        const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        const float rad = (float) (kind == Kind::Segment ? tk::size::radiusSegment : tk::size::radiusControl);
        const bool joinL = b.isConnectedOnLeft(), joinR = b.isConnectedOnRight();
        juce::Path p;
        p.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), r.getHeight(), rad, rad,
                               ! joinL, ! joinR, ! joinL, ! joinR);
        return p;
    }

    ControlsLookAndFeel()
    {
        namespace tk = ::biltroy::theme;
        using theme::colour;
        // What JUCE's own drawing reads (labels, combo boxes, menus, scrollbars).
        setColour (juce::ResizableWindow::backgroundColourId,   colour (tk::colour::surface::window));
        setColour (juce::TextButton::buttonColourId,            colour (tk::colour::surface::control));
        setColour (juce::TextButton::buttonOnColourId,          colour (tk::colour::selection::segment));
        setColour (juce::TextButton::textColourOffId,           colour (tk::colour::text::primary));
        setColour (juce::TextButton::textColourOnId,            colour (tk::colour::text::primary));
        setColour (juce::ComboBox::backgroundColourId,          colour (tk::colour::surface::control));
        setColour (juce::ComboBox::outlineColourId,             colour (tk::colour::surface::hairline));
        setColour (juce::ComboBox::textColourId,                colour (tk::colour::text::primary));
        setColour (juce::ComboBox::arrowColourId,               colour (tk::colour::text::secondary));
        setColour (juce::ComboBox::focusedOutlineColourId,      colour (tk::colour::text::cursor));
        setColour (juce::PopupMenu::backgroundColourId,         colour (tk::colour::surface::tooltip));
        setColour (juce::PopupMenu::textColourId,               colour (tk::colour::text::primary));
        setColour (juce::PopupMenu::headerTextColourId,         colour (tk::colour::text::secondary));
        setColour (juce::PopupMenu::highlightedBackgroundColourId, colour (tk::colour::selection::segment));
        setColour (juce::PopupMenu::highlightedTextColourId,    colour (tk::colour::text::primary));
        setColour (juce::Label::textColourId,                   colour (tk::colour::text::primary));
        setColour (juce::ToggleButton::textColourId,            colour (tk::colour::text::primary));
        setColour (juce::ToggleButton::tickColourId,            colour (tk::colour::text::primary));
        setColour (juce::ToggleButton::tickDisabledColourId,    colour (tk::colour::text::axis));
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&,
                               bool over, bool down) override
    {
        namespace tk = ::biltroy::theme;
        const auto kind = kindOf (b);
        const auto c = coloursFor (kind, b.getToggleState(), over, down,
                                   showsFocus (b, false), b.isEnabled());
        const auto shape = shapeOf (b, kind);
        if (c.hasFill)
        {
            g.setColour (c.fill);
            g.fillPath (shape);
        }
        g.setColour (c.edge);
        const juce::PathStrokeType stroke ((float) tk::size::hairline);
        if (kind == Kind::Dashed)
        {
            const float dash[] = { 4.0f, 3.0f };
            juce::Path dashed;
            stroke.createDashedStroke (dashed, shape, dash, 2);
            g.fillPath (dashed);
        }
        else
            g.strokePath (shape, stroke);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int) override
    {
        return theme::font (::biltroy::theme::font::control);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool over, bool down) override
    {
        const auto c = coloursFor (kindOf (b), b.getToggleState(), over, down,
                                   showsFocus (b, false), b.isEnabled());
        g.setColour (c.text);
        g.setFont (getTextButtonFont (b, b.getHeight()));
        g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (8, 0),
                          juce::Justification::centred, 1, 0.9f);
    }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) override
    {
        namespace tk = ::biltroy::theme;
        const auto c = coloursFor (Kind::Plain, false, box.isMouseOver (true), false,
                                   showsFocus (box, true), box.isEnabled());
        const auto r = juce::Rectangle<float> (0.0f, 0.0f, (float) w, (float) h).reduced (0.5f);
        g.setColour (c.fill);
        g.fillRoundedRectangle (r, (float) tk::size::radiusControl);
        g.setColour (c.edge);
        g.drawRoundedRectangle (r, (float) tk::size::radiusControl, (float) tk::size::hairline);

        // A chevron at the right.
        const float cx = (float) w - 14.0f, cy = (float) h * 0.5f;
        juce::Path v;
        v.startNewSubPath (cx - 4.0f, cy - 2.0f);
        v.lineTo (cx, cy + 2.0f);
        v.lineTo (cx + 4.0f, cy - 2.0f);
        g.setColour (theme::colour (tk::colour::text::secondary).withMultipliedAlpha (box.isEnabled() ? 1.0f : kDisabledAlpha));
        g.strokePath (v, juce::PathStrokeType ((float) tk::stroke::icon, juce::PathStrokeType::curved,
                                               juce::PathStrokeType::rounded));
    }

    juce::Font getComboBoxFont (juce::ComboBox&) override
    {
        return theme::font (::biltroy::theme::font::control);
    }

    void positionComboBoxText (juce::ComboBox& box, juce::Label& label) override
    {
        label.setBounds (10, 1, box.getWidth() - 30, box.getHeight() - 2);
        label.setFont (getComboBoxFont (box));
    }

    juce::Font getPopupMenuFont() override
    {
        return theme::font (::biltroy::theme::font::body);
    }

    void drawPopupMenuBackground (juce::Graphics& g, int w, int h) override
    {
        namespace tk = ::biltroy::theme;
        g.fillAll (theme::colour (tk::colour::surface::tooltip));
        g.setColour (theme::colour (tk::colour::surface::hairline));
        g.drawRect (0, 0, w, h, tk::size::hairline);
    }

private:
    bool m_focusVisible = true;
    bool showsFocus (const juce::Component& c, bool trueIfChildIsFocused) const
    {
        return m_focusVisible && c.hasKeyboardFocus (trueIfChildIsFocused);
    }
};

//==============================================================================
// Turns the look's focus outline on with a key and off with a click, for
// everything under `root` (the frame). Keys reach it on their way up from
// whatever has focus; clicks from any child.
class FocusVisibility : private juce::MouseListener,
                        private juce::KeyListener
{
public:
    FocusVisibility (juce::Component& root, ControlsLookAndFeel& laf) : m_root (root), m_laf (laf)
    {
        m_root.addMouseListener (this, true);
        m_root.addKeyListener (this);
    }
    ~FocusVisibility() override
    {
        m_root.removeMouseListener (this);
        m_root.removeKeyListener (this);
    }

private:
    void set (bool v)
    {
        if (m_laf.focusVisible() == v) return;
        m_laf.setFocusVisible (v);
        if (auto* f = juce::Component::getCurrentlyFocusedComponent())
            f->repaint();
    }
    void mouseDown (const juce::MouseEvent&) override { set (false); }
    bool keyPressed (const juce::KeyPress&, juce::Component*) override { set (true); return false; }

    juce::Component& m_root;
    ControlsLookAndFeel& m_laf;
};
} // namespace scope
