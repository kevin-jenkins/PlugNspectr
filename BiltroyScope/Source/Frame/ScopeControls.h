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
      Knob               a rotary Slider with setRotaryParameters (kKnobStart,
                         kKnobEnd, true): a knobBody disc, a knobTrack ring,
                         a knobArc arc to the value and a knobArc pointer.

    A Plain button that is on (a toggle, a chosen option) fills like a
    chosen segment and takes a bright outline. 1.x's "armed" property is not
    drawn amber here: in Scope amber means only that Scope is changing what
    you hear, and the frame says that (#95).

    Hover and keyboard focus brighten the outline (text.secondary, then
    text.cursor). Joined segments share one hairline at each seam, which
    takes the brighter of its two segments' edges. The focus outline shows only while the keyboard is in use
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

    // A knob's sweep: 270 degrees, the gap at the bottom (angles clockwise
    // from twelve o'clock, as JUCE's rotary sliders take them).
    static constexpr float kKnobStart = juce::MathConstants<float>::pi * 1.25f;
    static constexpr float kKnobEnd   = juce::MathConstants<float>::pi * 2.75f;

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
        const bool joinL = b.isConnectedOnLeft(), joinR = b.isConnectedOnRight();
        // A joined side has square corners. A side with its own hairline sits
        // half a pixel in, so the line is one whole pixel; a side that touches
        // its neighbour runs to the edge, so the fill meets the shared seam.
        auto r = b.getLocalBounds().toFloat().reduced (0.0f, 0.5f);
        if (joinedLeft (b)  == nullptr) r.removeFromLeft (0.5f);
        if (joinedRight (b) == nullptr) r.removeFromRight (0.5f);
        const float rad = (float) (kind == Kind::Segment ? tk::size::radiusSegment : tk::size::radiusControl);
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
        const juce::PathStrokeType stroke ((float) tk::size::hairline);
        if (kind == Kind::Dashed)
        {
            g.setColour (c.edge);
            const float dash[] = { 4.0f, 3.0f };
            juce::Path dashed;
            stroke.createDashedStroke (dashed, shape, dash, 2);
            g.fillPath (dashed);
            return;
        }
        // Joined buttons share one hairline at the seam, drawn by the button
        // on the right as its left side: the one on the left leaves out its
        // right side. Only where they touch: a button flagged as joined but
        // laid out apart keeps all four sides. The seam takes the brighter of the two buttons' edges,
        // so hover or focus on either lights the whole of its outline.
        const float hl = (float) tk::size::hairline;
        {
            juce::Graphics::ScopedSaveState keep (g);
            if (joinedRight (b) != nullptr)   // its top and bottom edges still run to the end
                g.excludeClipRegion ({ b.getWidth() - (int) hl, (int) hl, (int) hl, b.getHeight() - 2 * (int) hl });
            g.setColour (c.edge);
            g.strokePath (shape, stroke);
        }
        if (auto* n = joinedLeft (b))
        {
            auto seam = c.edge;
            if (edgeRank (*n) > edgeRank (b))
                seam = coloursFor (kindOf (*n), n->getToggleState(), n->isOver(), n->isDown(),
                                   showsFocus (*n, false), n->isEnabled()).edge;
            g.setColour (seam);
            g.fillRect (0.0f, 0.0f, hl, (float) b.getHeight());
        }
    }

    // The button joined to b's left (its right edge on b's left edge, the two
    // overlapping vertically), or null.
    static juce::Button* joinedLeft (const juce::Button& b)
    {
        auto* parent = b.getParentComponent();
        if (parent == nullptr || ! b.isConnectedOnLeft()) return nullptr;
        for (auto* c : parent->getChildren())
            if (auto* n = dynamic_cast<juce::Button*> (c))
                if (n != &b && n->isVisible() && n->isConnectedOnRight()
                    && std::abs (n->getRight() - b.getX()) <= 1
                    && n->getY() < b.getBottom() && b.getY() < n->getBottom())
                    return n;
        return nullptr;
    }
    static juce::Button* joinedRight (const juce::Button& b)
    {
        auto* parent = b.getParentComponent();
        if (parent == nullptr || ! b.isConnectedOnRight()) return nullptr;
        for (auto* c : parent->getChildren())
            if (auto* n = dynamic_cast<juce::Button*> (c))
                if (n != &b && joinedLeft (*n) == &b)
                    return n;
        return nullptr;
    }
    // A button whose state changed repaints its joined neighbours too: they
    // draw the seams it shares.
    static void repaintJoined (juce::Component& c)
    {
        if (auto* b = dynamic_cast<juce::Button*> (&c))
        {
            if (auto* n = joinedLeft (*b))  n->repaint();
            if (auto* n = joinedRight (*b)) n->repaint();
        }
    }

    // The dock's knobs: a flat knobBody disc inside a knobTrack ring that
    // runs from kKnobStart to kKnobEnd, a knobArc arc over the ring up to the
    // value, and a short knobArc pointer from near the centre to the ring.
    // No thumb: the pointer and the arc's end say where the value is.
    static juce::Rectangle<float> knobSquare (int x, int y, int w, int h)
    {
        return juce::Rectangle<int> (x, y, w, h).toFloat()
                   .withSizeKeepingCentre ((float) juce::jmin (w, h), (float) juce::jmin (w, h));
    }
    // Half a pixel in from the edge: at a fractional display scale the ring's
    // antialiased rim would otherwise fall outside the knob and be cut square.
    static float knobRingRadius (juce::Rectangle<float> sq) { return sq.getWidth() * 0.5f - ::biltroy::theme::stroke::knob * 0.5f - 0.5f; }
    static float knobDiscRadius (juce::Rectangle<float> sq) { return knobRingRadius (sq) - ::biltroy::theme::stroke::knob - 1.0f; }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float startAngle, float endAngle, juce::Slider& s) override
    {
        namespace tk = ::biltroy::theme;
        using theme::colour;
        const float stroke = tk::stroke::knob;
        const auto  sq     = knobSquare (x, y, w, h);
        const auto  c      = sq.getCentre();
        const float ringR  = knobRingRadius (sq);
        const float discR  = knobDiscRadius (sq);
        const float angle  = startAngle + juce::jlimit (0.0f, 1.0f, pos) * (endAngle - startAngle);
        const juce::PathStrokeType ringStroke (stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

        // Disabled, the knob dims as one: each layer at kDisabledAlpha would
        // let the track show through the arc.
        const bool dim = ! s.isEnabled();
        if (dim) g.beginTransparencyLayer (kDisabledAlpha);

        g.setColour (colour (tk::colour::control::knobBody));
        g.fillEllipse (juce::Rectangle<float> (discR * 2.0f, discR * 2.0f).withCentre (c));

        juce::Path track;
        track.addCentredArc (c.x, c.y, ringR, ringR, 0.0f, startAngle, endAngle, true);
        g.setColour (colour (tk::colour::control::knobTrack));
        g.strokePath (track, ringStroke);

        g.setColour (colour (tk::colour::control::knobArc));
        if (angle > startAngle)
        {
            juce::Path arc;
            arc.addCentredArc (c.x, c.y, ringR, ringR, 0.0f, startAngle, angle, true);
            g.strokePath (arc, ringStroke);
        }
        // The pointer's round end stops at the ring's inner edge.
        const auto from = c.getPointOnCircumference (discR * 0.25f, angle);
        const auto to   = c.getPointOnCircumference (ringR - stroke, angle);
        g.drawLine ({ from, to }, stroke);
        g.fillEllipse (juce::Rectangle<float> (stroke, stroke).withCentre (from));
        g.fillEllipse (juce::Rectangle<float> (stroke, stroke).withCentre (to));
        if (dim) g.endTransparencyLayer();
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
    // How bright a button's edge is: focus, then hover or press, then an on
    // Plain button, then the plain hairline.
    int edgeRank (const juce::Button& b) const
    {
        if (showsFocus (b, false))      return 3;
        if (b.isOver() || b.isDown())   return 2;
        if (kindOf (b) == Kind::Plain && b.getToggleState()) return 1;
        return 0;
    }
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
                        private juce::KeyListener,
                        private juce::FocusChangeListener
{
public:
    FocusVisibility (juce::Component& root, ControlsLookAndFeel& laf) : m_root (root), m_laf (laf)
    {
        m_root.addMouseListener (this, true);
        m_root.addKeyListener (this);
        juce::Desktop::getInstance().addFocusChangeListener (this);
    }
    ~FocusVisibility() override
    {
        juce::Desktop::getInstance().removeFocusChangeListener (this);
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
    void mouseDown (const juce::MouseEvent& e) override { set (false); joined (e); }
    bool keyPressed (const juce::KeyPress&, juce::Component*) override { set (true); return false; }

    // A joined button's hover, press or focus also changes the seam its
    // neighbour draws (ControlsLookAndFeel::drawButtonBackground).
    void mouseEnter (const juce::MouseEvent& e) override { joined (e); }
    void mouseExit  (const juce::MouseEvent& e) override { joined (e); }
    void mouseUp    (const juce::MouseEvent& e) override { joined (e); }
    static void joined (const juce::MouseEvent& e)
    {
        if (e.eventComponent != nullptr) ControlsLookAndFeel::repaintJoined (*e.eventComponent);
    }
    void globalFocusChanged (juce::Component* now) override
    {
        if (m_lastFocus != nullptr) ControlsLookAndFeel::repaintJoined (*m_lastFocus);
        if (now != nullptr && m_root.isParentOf (now)) ControlsLookAndFeel::repaintJoined (*now);
        m_lastFocus = (now != nullptr && m_root.isParentOf (now)) ? now : nullptr;
    }

    juce::Component& m_root;
    ControlsLookAndFeel& m_laf;
    juce::Component::SafePointer<juce::Component> m_lastFocus;
};
} // namespace scope
