// The tabs' own controls: how buttons, segments and pills draw and take focus.

#include "doctest.h"
#include "ScopeProcessor.h"
#include "ScopeEditor.h"
#include "Frame/ScopeFrame.h"
#include "Frame/ScopeAbout.h"
#include "Frame/ScopeBrand.h"
#include "Frame/ScopeControls.h"
#include "Views/Plot.h"
#include "Views/ViewOptions.h"
#include "Theme/ScopeTheme.h"
#include "test_window.h"
#include "PnsNames.h"   // Post's names, Scope's build
#include "BiltroyThemeTokens.h"
#include "view_rig.h"

#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "waits.h"

using scope::Role;
using Setting = BiltroyScopeProcessor::RoleSetting;
using pnst::ScopeRig;
using pnst::rendersSomething;
using pnst::textWidth;
using pnst::countShownButtons;

//==============================================================================
// The tabs' own controls (#125)

namespace
{
struct LafButtons
{
    scope::ControlsLookAndFeel laf;
    juce::Component row;   // a radio group needs its buttons in one parent
    juce::TextButton left { "Left" }, mid { "Mid" }, right { "Right" }, plain { "Plain" }, dashed { "Dashed" };
    LafButtons()
    {
        for (auto* b : { &left, &mid, &right }) row.addAndMakeVisible (b);
        for (auto* b : { &left, &mid, &right })
        {
            b->setClickingTogglesState (true);
            b->setRadioGroupId (7);
            b->setSize (80, biltroy::theme::size::segmentHeight);
        }
        left.setConnectedEdges  (juce::Button::ConnectedOnRight);
        mid.setConnectedEdges   (juce::Button::ConnectedOnLeft | juce::Button::ConnectedOnRight);
        right.setConnectedEdges (juce::Button::ConnectedOnLeft);
        plain.setSize  (80, biltroy::theme::size::controlHeight);
        dashed.setSize (80, biltroy::theme::size::controlHeight);
        dashed.getProperties().set (scope::ControlsLookAndFeel::kDashed, true);
        for (auto* b : { &left, &mid, &right, &plain, &dashed }) b->setLookAndFeel (&laf);
    }
    ~LafButtons()
    {
        for (auto* b : { &left, &mid, &right, &plain, &dashed }) b->setLookAndFeel (nullptr);
        row.removeAllChildren();
    }
};

juce::Image snap (juce::Component& c) { return c.createComponentSnapshot (c.getLocalBounds()); }
juce::uint32 centreOf (juce::Component& c) { return snap (c).getPixelAt (c.getWidth() / 2, 3).getARGB(); }
} // namespace

TEST_CASE ("Scope controls: a view's buttons say what they are with JUCE flags (#125)")
{
    using L = scope::ControlsLookAndFeel;
    LafButtons k;
    CHECK (L::kindOf (k.left)   == L::Kind::Segment);
    CHECK (L::kindOf (k.plain)  == L::Kind::Plain);
    CHECK (L::kindOf (k.dashed) == L::Kind::Dashed);
}

TEST_CASE ("Scope controls: joined segments share one hairline, lit from either side")
{
    namespace tk = biltroy::theme;
    LafButtons k;
    const int w = 80, h = tk::size::segmentHeight, y = h / 2;
    k.left .setBounds (0,     0, w, h);
    k.mid  .setBounds (w,     0, w, h);
    k.right.setBounds (2 * w, 0, w, h);
    k.row.setSize (3 * w, h);
    auto at = [&] (int x) { return k.row.createComponentSnapshot (k.row.getLocalBounds()).getPixelAt (x, y).getARGB(); };

    // One line per seam: the left segment leaves its right side to its neighbour.
    CHECK (at (w - 1)     == tk::colour::surface::control);
    CHECK (at (w)         == tk::colour::surface::hairline);
    CHECK (at (2 * w - 1) == tk::colour::surface::control);
    CHECK (at (2 * w)     == tk::colour::surface::hairline);
    // The outer sides keep theirs.
    CHECK (at (0)         == tk::colour::surface::hairline);
    CHECK (at (3 * w - 1) == tk::colour::surface::hairline);
    // The top and bottom edges run unbroken across the seams (to within the
    // antialiasing's rounding, 2 per channel).
    auto row = [&] (int yy) { const auto img = k.row.createComponentSnapshot (k.row.getLocalBounds());
                              const juce::Colour line (tk::colour::surface::hairline);
                              for (int x = 8; x < 3 * w - 8; ++x)
                              {
                                  const auto c = img.getPixelAt (x, yy);
                                  if (c.getAlpha() != 255 || std::abs (c.getRed() - line.getRed()) > 2
                                      || std::abs (c.getGreen() - line.getGreen()) > 2
                                      || std::abs (c.getBlue() - line.getBlue()) > 2) return x;
                              }
                              return -1; };
    CHECK (row (0)     == -1);
    CHECK (row (h - 1) == -1);

    // Hover on the middle segment lights both of its seams, the one it draws
    // and the one its right neighbour draws.
    k.mid.setState (juce::Button::buttonOver);
    CHECK (at (w)     == tk::colour::text::secondary);
    CHECK (at (2 * w) == tk::colour::text::secondary);
    CHECK (at (0)     == tk::colour::surface::hairline);   // the others stay quiet
    // Hover on the left one lights the seam it shares with the middle one.
    k.mid.setState (juce::Button::buttonNormal);
    k.left.setState (juce::Button::buttonOver);
    CHECK (at (w)     == tk::colour::text::secondary);
    CHECK (at (0)     == tk::colour::text::secondary);
    CHECK (at (2 * w) == tk::colour::surface::hairline);

    // Flagged as joined but laid out apart: each keeps its own side.
    k.left.setState (juce::Button::buttonNormal);
    k.mid.setBounds (w + 6, 0, w, h);
    CHECK (at (w - 1) == tk::colour::surface::hairline);
    CHECK (at (w + 6) == tk::colour::surface::hairline);
}

TEST_CASE ("Scope controls: the chosen segment fills with selection.segment, the others with the control colour (#125)")
{
    namespace tk = biltroy::theme;
    LafButtons k;
    k.mid.setToggleState (true, juce::dontSendNotification);
    CHECK (centreOf (k.mid)   == tk::colour::selection::segment);
    CHECK (centreOf (k.left)  == tk::colour::surface::control);
    CHECK (centreOf (k.right) == tk::colour::surface::control);
    // Radio: choosing another moves the fill.
    k.right.setToggleState (true, juce::sendNotificationSync);
    CHECK_FALSE (k.mid.getToggleState());
    CHECK (centreOf (k.right) == tk::colour::selection::segment);
    CHECK (centreOf (k.mid)   == tk::colour::surface::control);

    // Text: primary on the chosen one, secondary on the rest; both pass contrast.
    using L = scope::ControlsLookAndFeel;
    const auto on  = L::coloursFor (L::Kind::Segment, true,  false, false, false, true);
    const auto off = L::coloursFor (L::Kind::Segment, false, false, false, false, true);
    CHECK (on.text.getARGB()  == tk::colour::text::primary);
    CHECK (off.text.getARGB() == tk::colour::text::secondary);
}

TEST_CASE ("Scope controls: joined segments round only their outer corners (#125)")
{
    LafButtons k;
    auto alphaAt = [] (juce::Component& c, int x, int y) { return snap (c).getPixelAt (x, y).getAlpha(); };
    const int w = k.left.getWidth() - 1, h = k.left.getHeight() - 1;
    // The left segment: round on the left, square where it joins the middle.
    CHECK (alphaAt (k.left, 0, 0) < 128);
    CHECK (alphaAt (k.left, 0, h) < 128);
    CHECK (alphaAt (k.left, w, 0) > 200);
    CHECK (alphaAt (k.left, w, h) > 200);
    // The middle one: square on both sides.
    CHECK (alphaAt (k.mid, 0, 0) > 200);
    CHECK (alphaAt (k.mid, w, 0) > 200);
    // The right one: the mirror of the left.
    CHECK (alphaAt (k.right, 0, 0) > 200);
    CHECK (alphaAt (k.right, w, 0) < 128);
    // A plain button rounds all four.
    CHECK (alphaAt (k.plain, 0, 0) < 128);
    CHECK (alphaAt (k.plain, k.plain.getWidth() - 1, k.plain.getHeight() - 1) < 128);
}

TEST_CASE ("Scope controls: a dashed button has no fill and a broken outline (#125)")
{
    LafButtons k;
    const auto d = snap (k.dashed), p = snap (k.plain);
    CHECK (d.getPixelAt (d.getWidth() / 2, d.getHeight() / 2).getAlpha() == 0);   // no fill
    CHECK (p.getPixelAt (p.getWidth() / 2, p.getHeight() / 2).getAlpha() == 255);
    // Along the top edge, away from the corners: gaps in the dashed one, none in the plain one.
    auto gaps = [] (const juce::Image& img)
    {
        int n = 0;
        for (int x = 12; x < img.getWidth() - 12; ++x)
            if (img.getPixelAt (x, 0).getAlpha() < 40) ++n;
        return n;
    };
    CHECK (gaps (d) >= 6);
    CHECK (gaps (p) == 0);
}

TEST_CASE ("Scope controls: hover and focus brighten the outline; disabled fades (#125)")
{
    namespace tk = biltroy::theme;
    using L = scope::ControlsLookAndFeel;
    for (auto kind : { L::Kind::Plain, L::Kind::Segment, L::Kind::Dashed })
    {
        CAPTURE ((int) kind);
        const auto rest  = L::coloursFor (kind, false, false, false, false, true);
        const auto over  = L::coloursFor (kind, false, true,  false, false, true);
        const auto focus = L::coloursFor (kind, false, false, false, true,  true);
        const auto off   = L::coloursFor (kind, false, false, false, false, false);
        CHECK (over.edge.getARGB()  == tk::colour::text::secondary);
        CHECK (focus.edge.getARGB() == tk::colour::text::cursor);
        CHECK (rest.edge != over.edge);
        CHECK (off.text.getFloatAlpha() == doctest::Approx (L::kDisabledAlpha).epsilon (0.01));
        CHECK (off.edge.getFloatAlpha() == doctest::Approx (L::kDisabledAlpha).epsilon (0.01));
    }
    // A disabled segment draws faded, in pixels too.
    LafButtons k;
    k.left.setEnabled (false);
    CHECK (snap (k.left).getPixelAt (k.left.getWidth() / 2, 3).getAlpha() < 128);
}

TEST_CASE ("Scope controls: Scope's tabs draw with the Scope look, not 1.x's (#125)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& c = e.frameForTest()->contentForTest();
    CHECK (dynamic_cast<scope::ControlsLookAndFeel*> (&c.getLookAndFeel()) != nullptr);
    // Every view inside inherits it.
    for (auto* child : c.getChildren())
        CHECK (dynamic_cast<scope::ControlsLookAndFeel*> (&child->getLookAndFeel()) != nullptr);
}

namespace
{
// WCAG contrast between two opaque colours.
double contrast (juce::Colour a, juce::Colour b)
{
    auto lum = [] (juce::Colour c)
    {
        auto ch = [] (float v) { return v <= 0.03928f ? v / 12.92 : std::pow ((v + 0.055) / 1.055, 2.4); };
        return 0.2126 * ch (c.getFloatRed()) + 0.7152 * ch (c.getFloatGreen()) + 0.0722 * ch (c.getFloatBlue());
    };
    const double x = lum (a), y = lum (b);
    return (juce::jmax (x, y) + 0.05) / (juce::jmin (x, y) + 0.05);
}

juce::TextButton* firstShownTextButton (juce::Component& c)
{
    for (auto* child : c.getChildren())
    {
        if (! child->isShowing()) continue;
        if (auto* b = dynamic_cast<juce::TextButton*> (child))
            if (b->getWidth() > 20 && b->isEnabled()) return b;
        if (auto* b = firstShownTextButton (*child)) return b;
    }
    return nullptr;
}
}

TEST_CASE ("Scope controls: a toggled plain button (an option, Listen) reads as on, not as hover (#125)")
{
    namespace tk = biltroy::theme;
    using L = scope::ControlsLookAndFeel;
    const auto off   = L::coloursFor (L::Kind::Plain, false, false, false, false, true);
    const auto on    = L::coloursFor (L::Kind::Plain, true,  false, false, false, true);
    const auto hover = L::coloursFor (L::Kind::Plain, false, true,  false, false, true);
    const auto onFoc = L::coloursFor (L::Kind::Plain, true,  false, false, true,  true);
    CHECK (on.edge.getARGB() == tk::colour::text::primary);
    CHECK (contrast (on.edge, off.edge) >= 3.0);     // the outline tells on from off, not only the fill
    CHECK (on.edge != hover.edge);
    CHECK (onFoc.edge.getARGB() == tk::colour::text::cursor);
    CHECK (contrast (on.text, on.fill) >= 4.5);
    CHECK (contrast (off.text, off.fill) >= 4.5);

    // 1.x's "armed" isn't amber in Scope: the frame says when audio is replaced (#95).
    LafButtons k;
    k.plain.setClickingTogglesState (true);
    k.plain.getProperties().set ("armed", true);
    k.plain.setToggleState (true, juce::dontSendNotification);
    const auto px = snap (k.plain).getPixelAt (4, k.plain.getHeight() / 2);   // inside the outline, clear of the text
    CHECK (px.getARGB() != tk::colour::accent::warning);
    CHECK (px.getARGB() == tk::colour::selection::segment);
}

TEST_CASE ("Scope controls: a view's options pill fits its text in the Scope font (#125)")
{
    scope::ControlsLookAndFeel laf;
    juce::Component parent;
    parent.setSize (900, 400);
    ViewOptions v;
    v.addRow ("Smoothing", "", { "Off", "Light", "Medium", "Heavy" }, 2, [] (int) {});
    v.addRow ("Average", "", { "Off", "On" }, 1, [] (int) {});
    parent.addAndMakeVisible (v);
    v.place (880, 10);
    parent.setLookAndFeel (&laf);   // as the frame sets it, after the view is built
    auto& pill = const_cast<juce::TextButton&> (v.pillForTest());
    juce::GlyphArrangement ga;
    ga.addLineOfText (laf.getTextButtonFont (pill, pill.getHeight()), pill.getButtonText(), 0.0f, 0.0f);
    const float textW = ga.getBoundingBox (0, -1, true).getWidth();
    CAPTURE (pill.getButtonText());
    CHECK (pill.getWidth() - 16 >= (int) std::ceil (textW));   // drawButtonText's 8 px each side
    parent.setLookAndFeel (nullptr);
    parent.removeAllChildren();
}

TEST_CASE ("Scope controls: a click leaves no focus ring; a key brings it back (#125)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    pnst::TestWindow w (e);

    // The Listen tab's view has its options pill: a plain button in the look.
    f.tabForTest (PostTabIds::TabSpectrum).onClick();
    auto* b = firstShownTextButton (f.contentForTest());
    REQUIRE (b != nullptr);
    CAPTURE (b->getButtonText());
    b->grabKeyboardFocus();
    REQUIRE (b->hasKeyboardFocus (false));
    b->giveAwayKeyboardFocus();

    auto* peer = &w.peer();
    const auto at = w.getLocalPoint (b, b->getLocalBounds().getCentre()).toFloat();
    auto mouse = [&] (juce::ModifierKeys m)
    {
        // A pen, a source of its own: the main mouse source follows the real
        // pointer on this desktop, which would take the click elsewhere. Not a
        // touch: JUCE makes touch sources only where the system has touch
        // (never on macOS), and drops a touch event elsewhere.
        peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::pen, at, m,
                                juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation,
                                juce::Time::currentTimeMillis(), {}, 0);
    };
    auto edge = [b] { return snap (*b).getPixelAt (b->getWidth() / 2, 0).getARGB(); };

    mouse (juce::ModifierKeys());   // over it first, as a real pointer arrives
    {
        // Released however this block ends: a pen left down would drag through
        // the rest of the run.
        const auto release = juce::ErasedScopeGuard ([&] { mouse (juce::ModifierKeys()); });
        mouse (juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier));
        REQUIRE (b->hasKeyboardFocus (false));   // the click took focus, as JUCE does
    }
    CHECK_FALSE (b->getToggleState());   // its outline is the focus question alone
    CHECK_FALSE (f.controlsLookForTest().focusVisible());
    CHECK (edge() != tk::colour::text::cursor);

    // A key, as on its way to moving focus: the ring is back.
    b->grabKeyboardFocus();
    peer->handleKeyPress (juce::KeyPress (juce::KeyPress::rightKey));
    CHECK (f.controlsLookForTest().focusVisible());
    REQUIRE (b->hasKeyboardFocus (false));
    CHECK (edge() == tk::colour::text::cursor);
}
