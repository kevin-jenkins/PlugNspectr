// The brand: the theme's fonts, the monogram and its small cut, the title bar,
// and About.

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

TEST_CASE ("Scope UI: the theme draws with the embedded Inter and Bebas Neue (#93)")
{
    namespace tk = biltroy::theme;
    for (const auto* s : { &tk::font::body, &tk::font::headline, &tk::font::tab })
    {
        const auto f = scope::theme::font (*s);
        REQUIRE (f.getTypefacePtr() != nullptr);
        CHECK (f.getTypefacePtr()->getName() == "Inter");
    }
    for (const auto* s : { &tk::font::productName, &tk::font::hero })
    {
        const auto f = scope::theme::font (*s);
        REQUIRE (f.getTypefacePtr() != nullptr);
        CHECK (f.getTypefacePtr()->getName() == "Bebas Neue");
    }
}

namespace
{
namespace brand = scope::brand;

// How far a pixel on the title bar's colour has moved toward `ink`, 0 to 1, by its red channel
// (cream and orange are both far redder than the bar).
float coverage (juce::Colour c, juce::uint32 ink)
{
    const float bar = juce::Colour (biltroy::theme::colour::surface::bar).getFloatRed();
    return juce::jlimit (0.0f, 1.0f, (c.getFloatRed() - bar) / (juce::Colour (ink).getFloatRed() - bar));
}

// Mark geometry, in the small cut's 20-unit frame (theme/brand/README.md).
constexpr float barPitch       = 2.8f;    // bar centre to bar centre
constexpr float upperCounterY  = 5.2f;    // rows through the B's two counters
constexpr float lowerCounterY  = 12.7f;
constexpr float smallFrameW    = 26.67f;  // the frame: 26.67 x 20, 4:3

// `m` drawn `height` px tall at 1x on the title bar's colour.
juce::Image drawnOnBar (const brand::Mark& m, int height)
{
    juce::Image img (juce::Image::ARGB, juce::roundToInt (std::ceil (m.widthFor ((float) height))), height, true);
    juce::Graphics g (img);
    g.fillAll (juce::Colour (biltroy::theme::colour::surface::bar));
    brand::drawMark (g, m, img.getBounds().toFloat(), juce::RectanglePlacement::xLeft);
    return img;
}

// The cleanest pixel of each gap between bars, along the waveform's middle row: the
// worst of those, as orange coverage. 0 is a gap of pure bar colour.
float worstGap (const brand::Mark& m, int height)
{
    const auto img = drawnOnBar (m, height);
    const float s = (float) height / m.viewBox.getHeight();
    const auto wave = m.wave.getBounds();
    const int y = juce::roundToInt ((wave.getCentreY() - m.viewBox.getY()) * s);
    float worst = 0.0f;
    for (int gap = 0; gap < 4; ++gap)
    {
        const float cx = (wave.getCentreX() + ((float) gap - 1.5f) * barPitch * m.viewBox.getHeight() / brand::smallMark().viewBox.getHeight() - m.viewBox.getX()) * s;
        float cleanest = 1.0f;
        for (int x = juce::roundToInt (cx) - 1; x <= juce::roundToInt (cx); ++x)
            cleanest = juce::jmin (cleanest, coverage (img.getPixelAt (x, y), biltroy::theme::colour::accent::brand));
        worst = juce::jmax (worst, cleanest);
    }
    return worst;
}

// How open a counter is along one row: the bar colour, in pixels, between the B's strokes on
// either side. Fractional, so an edge pixel counts for what it shows, not for a side of a cutoff.
float counterOpenness (const brand::Mark& m, int height, float rowInFrame)
{
    const auto img = drawnOnBar (m, height);
    const float s = (float) height / m.viewBox.getHeight();
    const int y = juce::roundToInt (rowInFrame * (float) height / brand::smallMark().viewBox.getHeight());
    const int right = juce::roundToInt ((m.letter.getBounds().getRight() - m.viewBox.getX()) * s);
    const auto cream = [&] (int x) { return coverage (img.getPixelAt (x, y), biltroy::theme::colour::text::primary); };
    int first = -1, last = -1;
    for (int x = 0; x <= right; ++x)
        if (cream (x) >= 0.5f) { first = first < 0 ? x : first; last = x; }
    float open = 0.0f;
    for (int x = first + 1; x < last; ++x)
        open += 1.0f - cream (x);
    return open;
}
} // namespace

TEST_CASE ("Scope UI: the monogram is drawn from its SVGs, in the theme's colours (#98, #100)")
{
    namespace tk = biltroy::theme;
    const auto& small = brand::smallMark();
    const auto& master = brand::masterMark();
    REQUIRE (small.isValid());
    REQUIRE (master.isValid());

    // Both cuts share one 4:3 frame with no margin: the small one 20 units tall.
    CHECK (small.viewBox == juce::Rectangle<float> (0.0f, 0.0f, smallFrameW, 20.0f));
    CHECK (master.viewBox == juce::Rectangle<float> (1.5f, 1.0f, 200.0f, 150.0f));
    CHECK (small.widthFor (20.0f) == doctest::Approx (master.widthFor (20.0f)).epsilon (0.001));
    for (const auto* m : { &small, &master })
    {
        CHECK (m->viewBox.contains (m->letter.getBounds()));
        CHECK (m->viewBox.contains (m->wave.getBounds()));
        CHECK (m->letter.getBounds().getRight() < m->wave.getBounds().getX());   // the B, then the waveform
    }

    // At any size it's paths, not a picture: twice as tall, twice as wide.
    CHECK (brand::mark().widthFor (40.0f) == doctest::Approx (2.0f * brand::mark().widthFor (20.0f)));

    // Large, the fills are exactly the theme's: letter cream, waveform orange.
    constexpr float scale = 8.0f;
    juce::Image img (juce::Image::ARGB, juce::roundToInt (smallFrameW * scale), juce::roundToInt (20.0f * scale), true);
    {
        juce::Graphics g (img);
        brand::drawMark (g, small, img.getBounds().toFloat(), juce::RectanglePlacement::stretchToFit);
    }
    const auto at = [&] (float x, float y) { return img.getPixelAt (juce::roundToInt (x * scale), juce::roundToInt (y * scale)); };
    const float tallestX = small.wave.getBounds().getCentreX();
    CHECK (at (3.8f, 9.9f).getARGB()      == tk::colour::text::primary);   // the B's stem
    CHECK (at (tallestX, 9.3f).getARGB()  == tk::colour::accent::brand);   // the tallest bar
    CHECK (at (tallestX, small.wave.getBounds().getY() - 0.8f).getAlpha() == 0);   // nothing above it
}

TEST_CASE ("Scope UI: the small cut is the master, scaled, but for its counters and bar width (#100)")
{
    const auto& small = brand::smallMark();
    const auto& master = brand::masterMark();
    REQUIRE (small.isValid());
    REQUIRE (master.isValid());
    const auto toSmall = juce::AffineTransform::translation (-master.viewBox.getX(), -master.viewBox.getY())
                            .scaled (small.viewBox.getHeight() / master.viewBox.getHeight());
    const auto approxEq = [] (juce::Rectangle<float> a, juce::Rectangle<float> b, float tol)
    {
        return std::abs (a.getX() - b.getX()) < tol && std::abs (a.getY() - b.getY()) < tol
            && std::abs (a.getRight() - b.getRight()) < tol && std::abs (a.getBottom() - b.getBottom()) < tol;
    };
    // The B's outline is the master's; the waveform spans the same heights, centred the same.
    CHECK (approxEq (small.letter.getBounds(), master.letter.getBounds().transformedBy (toSmall), 0.02f));
    const auto sw = small.wave.getBounds(), mw = master.wave.getBounds().transformedBy (toSmall);
    CHECK (sw.getY()       == doctest::Approx (mw.getY()).epsilon (0.002));
    CHECK (sw.getBottom()  == doctest::Approx (mw.getBottom()).epsilon (0.002));
    CHECK (sw.getCentreX() == doctest::Approx (mw.getCentreX()).epsilon (0.002));
    CHECK (sw.getWidth() < mw.getWidth());   // the bars are slimmer
}

TEST_CASE ("Scope UI: the small cut is drawn up to 32 physical px, the master above (#100)")
{
    CHECK (&brand::markFor (16.0f) == &brand::smallMark());
    CHECK (&brand::markFor (20.0f) == &brand::smallMark());   // the title bar at 1x
    CHECK (&brand::markFor (brand::smallMarkMaxPx) == &brand::smallMark());
    CHECK (&brand::markFor (40.0f) == &brand::masterMark());  // the title bar at 2x
    CHECK (&brand::markFor ((float) biltroy::theme::size::aboutMark) == &brand::masterMark());

    // drawMark asks the context for its scale: 20 px at 2x is the master's bar width.
    const auto drawnAt = [] (float scaleFactor)
    {
        juce::Image img (juce::Image::ARGB, 120, 60, true);
        juce::Graphics g (img);
        g.addTransform (juce::AffineTransform::scale (scaleFactor));
        brand::drawMark (g, { 0.0f, 0.0f, brand::mark().widthFor (20.0f), 20.0f }, juce::RectanglePlacement::xLeft);
        return img;
    };
    const auto img = drawnAt (2.0f);
    const auto& master = brand::masterMark();
    const float s = 40.0f / master.viewBox.getHeight();
    const auto wave = master.wave.getBounds();
    // The master's first bar is 11 units wide: 2.93 px here, the small cut's would be 2.6.
    const int y = juce::roundToInt ((wave.getCentreY() - master.viewBox.getY()) * s);
    const int x0 = juce::roundToInt ((wave.getX() - master.viewBox.getX()) * s) - 1;
    float ink = 0.0f;
    for (int x = x0; x < x0 + 5; ++x)
        ink += img.getPixelAt (x, y).getFloatAlpha();
    CHECK (ink == doctest::Approx (11.0f * s).epsilon (0.03));
}

TEST_CASE ("Scope UI: from 16 to 24 px the small cut keeps the bars apart and the counters open, more than the master (#100)")
{
    const auto& small = brand::smallMark();
    const auto& master = brand::masterMark();
    REQUIRE (small.isValid());
    REQUIRE (master.isValid());
    float smallGaps = 0.0f, masterGaps = 0.0f;
    float smallCounters = 0.0f, masterCounters = 0.0f;
    for (int h : { 16, 20, 24 })
    {
        CAPTURE (h);
        const float sg = worstGap (small, h), mg = worstGap (master, h);
        CAPTURE (sg);
        CAPTURE (mg);
        CHECK (sg <= mg);
        smallGaps += sg;
        masterGaps += mg;
        for (float row : { upperCounterY, lowerCounterY })
        {
            CAPTURE (row);
            const float sc = counterOpenness (small, h, row), mc = counterOpenness (master, h, row);
            CAPTURE (sc);
            CAPTURE (mc);
            CHECK (sc >= 1.5f);         // open: at least a pixel and a half of bar colour inside the bowl
            CHECK (sc >= mc - 0.01f);   // the counters are the master's, grown about their centres
            smallCounters += sc;
            masterCounters += mc;
        }
    }
    CHECK (smallGaps < masterGaps);
    CHECK (smallCounters > masterCounters);
    MESSAGE ("gaps small " << smallGaps << " master " << masterGaps << "; counters small " << smallCounters << " master " << masterCounters);
}

TEST_CASE ("Scope UI: the title bar shows the mark, 20 px tall, then Scope (#98)")
{
    namespace tk = biltroy::theme;
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    const auto logo = f.layoutForTest().logo;
    const auto img = f.createComponentSnapshot (f.getLocalBounds(), true, 1.0f);

    // Where the mark's waveform is brand orange and its letter cream, and
    // the mark's height is the token's.
    int top = img.getHeight(), bottom = -1, brandPx = 0, letterPx = 0;
    const int markW = juce::roundToInt (scope::brand::mark().widthFor ((float) tk::size::logoMark));
    for (int y = logo.getY(); y < logo.getBottom() - tk::size::hairline; ++y)
        for (int x = logo.getX(); x < logo.getX() + markW; ++x)
        {
            const auto px = img.getPixelAt (x, y).getARGB();
            const auto c = img.getPixelAt (x, y);
            // At 20 px the edges are blended with the bar, so count by hue.
            if (c.getRed() > c.getGreen() + 60 && c.getRed() > c.getBlue() + 60)              ++brandPx;
            if (c.getBrightness() > 0.7f && std::abs (c.getRed() - c.getBlue()) < 40)         ++letterPx;
            if (px != tk::colour::surface::bar) { top = juce::jmin (top, y); bottom = juce::jmax (bottom, y); }
        }
    CHECK (brandPx > 20);
    CHECK (letterPx > 20);
    CHECK (bottom - top + 1 >= tk::size::logoMark - 1);
    CHECK (bottom - top + 1 <= tk::size::logoMark + 1);

    // "Scope" starts after the mark and its gap: nothing but bar in the gap.
    for (int y = logo.getY() + 2; y < logo.getBottom() - 2; ++y)
        for (int x = logo.getX() + markW + 1; x < logo.getX() + markW + tk::size::logoGap - 1; ++x)
            CHECK (img.getPixelAt (x, y).getARGB() == tk::colour::surface::bar);
}

TEST_CASE ("Scope UI: About shows the build's version, format and OS, and its links (#98)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& about = f.aboutForTest();
    CHECK_FALSE (about.isVisible());

    f.aboutButtonForTest().onClick();
    CHECK (about.isVisible());
#ifdef JucePlugin_VersionString
    CHECK (about.info().version == JucePlugin_VersionString);
#else
    CHECK (about.info().version == "dev");
#endif
    CHECK (about.info().format.isNotEmpty());
    CHECK (about.info().os.isNotEmpty());

    REQUIRE (about.linkCountForTest() == 3);
    CHECK (about.linkButtonForTest (0).getName() == "Manual");
    CHECK (about.linkButtonForTest (1).getName() == "biltroyaudio.com");
    CHECK (about.linkButtonForTest (2).getName() == "Support");
    // All three fit the card, side by side, each label inside its button.
    {
        const auto card = about.cardBounds();
        for (int i = 0; i < about.linkCountForTest(); ++i)
        {
            CAPTURE (i);
            const auto& b = about.linkButtonForTest (i);
            CHECK (card.reduced (scope::ScopeAbout::kLinkMargin, 0).contains (b.getBounds()));
            if (i > 0) CHECK (b.getX() >= about.linkButtonForTest (i - 1).getRight());
            CHECK (textWidth (scope::theme::font (biltroy::theme::font::control), b.getName())
                   <= b.getWidth() - 2 * scope::ScopeAbout::kLinkPad);
        }
    }
    for (int i = 0; i < 2; ++i)
        CHECK (scope::ScopeAbout::links()[(size_t) i].url.toString (false).startsWith ("https://"));
    CHECK (scope::ScopeAbout::links()[2].url.toString (false) == "mailto:support@biltroyaudio.com");
    CHECK (scope::ScopeAbout::links()[0].url.toString (false) == "https://www.biltroyaudio.com/scope/manual");
    CHECK (scope::ScopeAbout::links()[1].url.toString (false) == "https://www.biltroyaudio.com");

    // The copyright year is the build's, not a year typed into the source.
    const auto year = juce::String (__DATE__).getLastCharacters (4);
    CHECK (year.getIntValue() >= 2026);
    CHECK (scope::ScopeAbout::buildYear() == year);
    CHECK (scope::ScopeAbout::copyrightLine() == juce::String::fromUTF8 ("\xc2\xa9 ") + year + " Biltroy Audio");

    // The close button, Escape and a click outside the card each close it.
    about.closeButtonForTest().onClick();
    CHECK_FALSE (about.isVisible());

    f.aboutButtonForTest().onClick();
    CHECK (about.keyPressed (juce::KeyPress (juce::KeyPress::escapeKey)));
    CHECK_FALSE (about.isVisible());

    f.aboutButtonForTest().onClick();
    const auto outside = about.cardBounds().getTopLeft() - juce::Point<int> (10, 10);
    about.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), outside.toFloat(),
                                       {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &about, &about, juce::Time::getCurrentTime(),
                                       outside.toFloat(), juce::Time::getCurrentTime(), 1, false));
    CHECK_FALSE (about.isVisible());

    // A click on the card leaves it open.
    f.aboutButtonForTest().onClick();
    const auto inside = about.cardBounds().getCentre();
    about.mouseDown (juce::MouseEvent (juce::Desktop::getInstance().getMainMouseSource(), inside.toFloat(),
                                       {}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &about, &about, juce::Time::getCurrentTime(),
                                       inside.toFloat(), juce::Time::getCurrentTime(), 1, false));
    CHECK (about.isVisible());
}

TEST_CASE ("Scope UI: while About shows, Tab moves only between its own controls (#98)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& about = f.aboutForTest();
    f.aboutButtonForTest().onClick();
    REQUIRE (about.isVisible());

    CHECK (about.isKeyboardFocusContainer());
    auto traverser = about.closeButtonForTest().createKeyboardFocusTraverser();
    REQUIRE (traverser != nullptr);
    const auto all = traverser->getAllComponents (&about);
    CHECK (all.size() == 1 + (size_t) about.linkCountForTest() + 6);   // close, the links, the palette's two segments (#73), the defaults' two buttons (#59), the update check's two segments (#172)
    for (auto* c : all)
        CHECK (about.isParentOf (c));
    // Tab and Shift-Tab from inside About stay inside it: the walk from its
    // first control meets only its own, and stops at its last.
    auto* first = traverser->getDefaultComponent (&about);
    REQUIRE (first != nullptr);
    CHECK (traverser->getPreviousComponent (first) == nullptr);
    int seen = 1;
    for (auto* at = traverser->getNextComponent (first); at != nullptr; at = traverser->getNextComponent (at))
    {
        CHECK (about.isParentOf (at));
        REQUIRE (++seen <= 12);
    }
    CHECK (seen == 1 + about.linkCountForTest() + 6);
    CHECK (seen == 10);   // close, the two palette segments, Save as default, Reset to factory, Check for updates, Don't check, Manual, biltroyaudio.com, Support
}

TEST_CASE ("Scope UI: in a real window, About keeps the keyboard and hands it back on close (#98)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    REQUIRE (e.frameForTest() != nullptr);
    auto& f = *e.frameForTest();
    auto& about = f.aboutForTest();
    pnst::TestWindow w (e);

    auto focused = [] { return juce::Component::getCurrentlyFocusedComponent(); };
    auto pressKey = [&e] (juce::KeyPress k) { REQUIRE (e.getPeer() != nullptr); return e.getPeer()->handleKeyPress (k); };

    f.aboutButtonForTest().grabKeyboardFocus();
    REQUIRE (f.aboutButtonForTest().hasKeyboardFocus (false));
    f.aboutButtonForTest().giveAwayKeyboardFocus();

    // Opened by mouse: the close button holds the keyboard, not the card.
    f.aboutButtonForTest().onClick();
    REQUIRE (about.isVisible());
    CHECK (about.closeButtonForTest().hasKeyboardFocus (false));
    CHECK_FALSE (about.getWantsKeyboardFocus());

    // Tab and Shift-Tab, through the window, never leave About.
    for (int i = 0; i < 9; ++i)
    {
        CAPTURE (i);
        pressKey (juce::KeyPress (juce::KeyPress::tabKey, i % 3 == 2 ? juce::ModifierKeys::shiftModifier : juce::ModifierKeys(), 0));
        REQUIRE (focused() != nullptr);
        CHECK (about.isParentOf (focused()));
    }

    // Escape, through the window, from whichever control holds the keyboard.
    CHECK (pressKey (juce::KeyPress (juce::KeyPress::escapeKey)));
    CHECK_FALSE (about.isVisible());
    // Opened by mouse, so nothing in Scope keeps the keyboard afterwards.
    CHECK ((focused() == nullptr || ! (focused() == &f || f.isParentOf (focused()))));

    // Opened from the keyboard: closing hands it back to the About button.
    f.aboutButtonForTest().grabKeyboardFocus();
    REQUIRE (f.aboutButtonForTest().hasKeyboardFocus (false));
    f.aboutButtonForTest().onClick();
    CHECK (about.closeButtonForTest().hasKeyboardFocus (false));
    about.closeButtonForTest().onClick();
    CHECK_FALSE (about.isVisible());
    CHECK (f.aboutButtonForTest().hasKeyboardFocus (false));
}

TEST_CASE ("Scope UI: a screen reader hears About as a dialog, and only About (#98)")
{
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& f = *e.frameForTest();
    auto& about = f.aboutForTest();
    f.aboutButtonForTest().onClick();
    REQUIRE (about.isVisible());

    auto h = about.createAccessibilityHandler();
    REQUIRE (h != nullptr);
    CHECK (h->getRole() == juce::AccessibilityRole::dialogWindow);
    CHECK (h->getTitle() == "About Biltroy Scope");
    const auto d = h->getDescription();
    CHECK (d.contains (about.info().version));
    CHECK (d.contains (about.info().format));
    CHECK (d.contains (scope::ScopeAbout::copyrightLine()));
    CHECK (d.contains ("support@biltroyaudio.com"));

    // Everything under the scrim is out of the screen reader's way, and back after.
    for (auto* c : f.getChildren())
        if (c != &about) { CAPTURE (c->getName()); CHECK_FALSE (c->isAccessible()); }
    about.close();
    for (auto* c : f.getChildren())
        if (c != &about) { CAPTURE (c->getName()); CHECK (c->isAccessible()); }
}

TEST_CASE ("Scope UI: Support with no mail client puts the address on the clipboard and says so (#98)")
{
    CHECK (juce::String (scope::ScopeAbout::kSupportUrl) == juce::String ("mailto:") + scope::ScopeAbout::kSupportAddress);
    ScopeRig r;
    r.p.setRoleSetting (Setting::Post);
    auto& e = r.open();
    auto& about = e.frameForTest()->aboutForTest();
    e.frameForTest()->aboutButtonForTest().onClick();
    juce::URL opened;
    about.launch = [&opened] (const juce::URL& u) { opened = u; return false; };   // no mail client
    juce::String copied;
    about.copyText = [&copied] (const juce::String& t) { copied = t; };   // not the machine's clipboard (#150)
    about.linkButtonForTest (2).onClick();
    CHECK (opened.toString (false) == scope::ScopeAbout::kSupportUrl);
    CHECK (copied == scope::ScopeAbout::kSupportAddress);
    CHECK (about.noteForTest().contains (scope::ScopeAbout::kSupportAddress));

    // A link that opens says nothing.
    about.launch = [] (const juce::URL&) { return true; };
    about.close();
    e.frameForTest()->aboutButtonForTest().onClick();
    about.linkButtonForTest (1).onClick();
    CHECK (about.noteForTest().isEmpty());
}
