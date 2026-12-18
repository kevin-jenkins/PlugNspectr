// The Biltroy theme tokens: direction A on charcoal, generated
// from theme/biltroy-theme.json. Checks the decided values, the contrast of
// every text and line pair the theme lists, and that Scope's source takes its
// colours from the tokens only.

#include "doctest.h"
#include "theme_lint.h"
#include "BiltroyThemeTokens.h"
#include "Theme/ThemeContrast.h"
#include "colour_vision.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace tk = biltroy::theme;
using scope::theme::contrastRatio;

TEST_CASE ("Theme: contrast ratio matches the WCAG reference values")
{
    CHECK (contrastRatio (0xFF000000u, 0xFFFFFFFFu) == doctest::Approx (21.0));
    CHECK (contrastRatio (0xFFFFFFFFu, 0xFF000000u) == doctest::Approx (21.0));   // either order
    CHECK (contrastRatio (0xFF20272Du, 0xFF20272Du) == doctest::Approx (1.0));
    CHECK (contrastRatio (0xFF777777u, 0xFFFFFFFFu) == doctest::Approx (4.48).epsilon (0.005));   // the classic near miss
    CHECK (contrastRatio (0xFF767676u, 0xFFFFFFFFu) == doctest::Approx (4.54).epsilon (0.005));
}

TEST_CASE ("Theme: every listed text and line pair meets its minimum contrast")
{
    CHECK (std::size (tk::contrastPairs) >= 15);
    for (const auto& p : tk::contrastPairs)
    {
        CAPTURE (std::string (p.text) + " on " + std::string (p.on));
        CHECK ((p.textArgb >> 24) == 0xFFu);   // contrast is defined for opaque colours
        CHECK ((p.onArgb   >> 24) == 0xFFu);
        CHECK (contrastRatio (p.textArgb, p.onArgb) >= p.min);
    }
}

TEST_CASE ("Theme: direction A's decided colours")
{
    CHECK (tk::colour::surface::window   == 0xFF20272Du);
    CHECK (tk::colour::surface::plotWell == 0xFF171C21u);
    CHECK (tk::colour::surface::bar      == 0xFF1A2025u);
    CHECK (tk::colour::accent::warning   == 0xFFFFB347u);
    CHECK (tk::colour::accent::brand     == 0xFFFF713Cu);
    CHECK (tk::colour::selection::tab     == 0xFF2C353Du);
    CHECK (tk::colour::selection::segment == 0xFF3B4650u);
    // Knobs keep cream arcs: cyan means only "out of your plugin".
    CHECK (tk::colour::control::knobArc == tk::colour::text::primary);
    CHECK (tk::colour::control::knobArc != tk::palette::standard.post);
}

TEST_CASE ("Theme: selection is a grey lift, and no data colour is the warning amber or brand orange")
{
    // Selection is a grey lift; the brand orange is chrome only, never a fill.
    for (auto c : { tk::colour::selection::tab, tk::colour::selection::segment })
    {
        CHECK (c != tk::colour::accent::brand);
        const int r = (int) ((c >> 16) & 0xff), g = (int) ((c >> 8) & 0xff), b = (int) (c & 0xff);
        CHECK (r <= g);   // not warm
        CHECK (r <= b);
    }
    // No data colour, in any palette, is the warning amber or the brand orange.
    for (const auto& p : tk::palette::all)
    {
        CAPTURE (p.name);
        const auto& d = *p.colours;
        for (auto c : { d.pre, d.post, d.reference, d.preAverage, d.postAverage, d.second })
        {
            CHECK (c != tk::colour::accent::warning);
            CHECK (c != tk::colour::accent::brand);
        }
    }
}

//==============================================================================
// The colour-blind-safe palette

TEST_CASE ("Colour vision: CIEDE2000 matches Sharma's reference pairs, and the simulation folds red onto green")
{
    namespace cv = colour_vision;
    // Sharma, Wu and Dalal (2005), table 1, pairs 1, 2 and 7.
    CHECK (cv::deltaE2000 ({ 50.0, 2.6772, -79.7751 }, { 50.0, 0.0, -82.7485 }) == doctest::Approx (2.0425).epsilon (0.0005));
    CHECK (cv::deltaE2000 ({ 50.0, 3.1571, -77.2803 }, { 50.0, 0.0, -82.7485 }) == doctest::Approx (2.8615).epsilon (0.0005));
    CHECK (cv::deltaE2000 ({ 50.0, 0.0, 0.0 }, { 50.0, -1.0, 2.0 }) == doctest::Approx (2.3669).epsilon (0.0005));
    // A grey looks the same to everyone; red and green fold together without
    // L or M cones, and blue and yellow stay apart.
    for (auto v : { cv::Vision::protan, cv::Vision::deutan })
    {
        CHECK (cv::apart (0xFF808080u, 0xFF808080u, v) == doctest::Approx (0.0).epsilon (0.01));
        CHECK (cv::apart (0xFFFF0000u, 0xFF00FF00u, v) < 0.5 * cv::apart (0xFFFF0000u, 0xFF00FF00u, cv::Vision::normal));
        CHECK (cv::apart (0xFF3060F0u, 0xFFF0E060u, v) > 40.0);
    }
}

namespace
{
// The palette's solid curves, drawn together on some tab. The reference is
// dashed (and a stored curve has a pattern of its own), so it is told apart
// by its line, not its colour.
struct Named { const char* name; std::uint32_t argb; };
std::vector<Named> solidCurves (const tk::DataPalette& d)
{
    return { { "pre", d.pre }, { "post", d.post }, { "second", d.second },
             { "preAverage", d.preAverage }, { "postAverage", d.postAverage } };
}
constexpr double kApart = 15.0;   // CIEDE2000: told apart at a glance

// WCAG contrast of two colours as the given vision sees them.
double seenContrast (std::uint32_t a, std::uint32_t b, colour_vision::Vision v)
{
    auto lum = [v] (std::uint32_t c) { const auto l = colour_vision::seen (c, v); return 0.2126 * l[0] + 0.7152 * l[1] + 0.0722 * l[2]; };
    const double x = lum (a), y = lum (b);
    return (std::max (x, y) + 0.05) / (std::min (x, y) + 0.05);
}
}

TEST_CASE ("Palette: colour-blind safe: every pair of curves stays apart with protanopia and deuteranopia")
{
    namespace cv = colour_vision;
    const auto curves = solidCurves (tk::palette::colourBlindSafe);
    for (auto v : { cv::Vision::normal, cv::Vision::protan, cv::Vision::deutan })
        for (size_t i = 0; i < curves.size(); ++i)
        {
            for (size_t j = i + 1; j < curves.size(); ++j)
            {
                CAPTURE ((int) v); CAPTURE (curves[i].name); CAPTURE (curves[j].name);
                CHECK (cv::apart (curves[i].argb, curves[j].argb, v) >= kApart);
            }
            // Nor does a curve read as the amber that means the audio is replaced.
            CAPTURE ((int) v); CAPTURE (curves[i].name);
            CHECK (cv::apart (curves[i].argb, tk::colour::accent::warning, v) >= kApart);
            CHECK (cv::apart (curves[i].argb, tk::colour::accent::brand, v) >= kApart);
        }
    // Post's fill is Post's colour at the standard palette's opacity.
    const auto& d = tk::palette::colourBlindSafe;
    CHECK ((d.postFill & 0xFFFFFFu) == (d.post & 0xFFFFFFu));
    CHECK ((d.postFill >> 24) == (tk::palette::standard.postFill >> 24));
}

TEST_CASE ("Palette: colour-blind safe: every curve keeps its contrast on the well, and stays off the chrome, with protanopia and deuteranopia")
{
    namespace cv = colour_vision;
    const auto& d = tk::palette::colourBlindSafe;
    for (auto v : { cv::Vision::normal, cv::Vision::protan, cv::Vision::deutan })
    {
        CAPTURE ((int) v);
        // The reference is dashed, so it is held to contrast only.
        for (auto c : { d.pre, d.post, d.reference, d.preAverage, d.postAverage, d.second })
        {
            CAPTURE (c);
            CHECK (seenContrast (c, tk::colour::surface::plotWell, v) >= 4.5);   // the theme's line minimum is 3
        }
        for (const auto& c : solidCurves (d))
        {
            CAPTURE (c.name);
            // A curve never reads as the zero line or the cursor's hairline.
            CHECK (cv::apart (c.argb, tk::colour::surface::zeroLine, v) >= 12.0);
            CHECK (cv::apart (c.argb, tk::colour::text::cursor, v) >= 12.0);
        }
    }
}

TEST_CASE ("Palette: why the option exists: with deuteranopia the standard palette's Pre and second curve look alike")
{
    namespace cv = colour_vision;
    const auto& d = tk::palette::standard;
    CHECK (cv::apart (d.pre, d.second, cv::Vision::deutan) < 5.0);
    CHECK (cv::apart (d.pre, d.second, cv::Vision::normal) > kApart);
}

TEST_CASE ("Palette: every palette's curves meet their contrast on the well and in the tooltip")
{
    // The contrast list names each palette's colours (biltroy-theme.json).
    for (const auto& p : tk::palette::all)
    {
        CAPTURE (p.name);
        const auto& d = *p.colours;
        for (auto c : { d.pre, d.post, d.reference, d.preAverage, d.postAverage, d.second })
        {
            int listed = 0;
            for (const auto& pair : tk::contrastPairs)
                listed += pair.textArgb == c && pair.onArgb == tk::colour::surface::plotWell ? 1 : 0;
            CHECK (listed >= 1);
            CHECK (contrastRatio (c, tk::colour::surface::plotWell) >= 3.0);
        }
        CHECK (contrastRatio (d.post, tk::colour::surface::tooltip) >= 4.5);
        CHECK (contrastRatio (d.postAverage, tk::colour::surface::tooltip) >= 4.5);
    }
}

TEST_CASE ("Palette: the drive levels' curves are told apart in every palette, the colour-blind-safe ones with protanopia and deuteranopia too")
{
    // EQ curve by level draws up to five of them together: the quietest, the
    // loudest and the steps between.
    namespace cv = colour_vision;
    for (const auto& p : tk::palette::all)
    {
        CAPTURE (p.name);
        const auto& d = *p.colours;
        const std::uint32_t lv[] { d.level1, d.level2, d.level3, d.level4, d.level5 };
        std::vector<cv::Vision> visions { cv::Vision::normal };
        if (p.colours == &tk::palette::colourBlindSafe)
            visions.insert (visions.end(), { cv::Vision::protan, cv::Vision::deutan });
        for (auto v : visions)
            for (size_t i = 0; i < std::size (lv); ++i)
            {
                CAPTURE ((int) v); CAPTURE (i);
                for (size_t j = i + 1; j < std::size (lv); ++j)
                    CHECK (cv::apart (lv[i], lv[j], v) >= kApart);
                CHECK (cv::apart (lv[i], tk::colour::accent::warning, v) >= kApart);
                CHECK (cv::apart (lv[i], tk::colour::accent::brand, v) >= kApart);
                CHECK (cv::apart (lv[i], tk::colour::surface::zeroLine, v) >= 12.0);
                CHECK (cv::apart (lv[i], tk::colour::text::cursor, v) >= 12.0);
                CHECK (seenContrast (lv[i], tk::colour::surface::plotWell, v) >= 4.5);
            }
        // Quietest to loudest, darkest to brightest: the order reads whatever the hue.
        for (size_t i = 1; i < std::size (lv); ++i)
        {
            CAPTURE (i);
            CHECK (cv::lab (cv::seen (lv[i], cv::Vision::normal))[0] > cv::lab (cv::seen (lv[i - 1], cv::Vision::normal))[0]);
        }
        // Listed in the contrast list, as every data colour.
        for (auto c : lv)
        {
            int listed = 0;
            for (const auto& pair : tk::contrastPairs)
                listed += pair.textArgb == c && pair.onArgb == tk::colour::surface::plotWell ? 1 : 0;
            CHECK (listed >= 1);
        }
    }
}

TEST_CASE ("Theme: the data palette is Pre grey, Post cyan with a 10 % fill, reference light grey")
{
    const auto& d = tk::palette::standard;
    CHECK (d.pre       == 0xFF8A919Cu);
    CHECK (d.post      == 0xFF4CC9F0u);
    CHECK (d.reference == 0xFFB7BEC6u);
    CHECK ((d.postFill & 0x00FFFFFFu) == (d.post & 0x00FFFFFFu));
    CHECK ((d.postFill >> 24) == 0x1Au);   // 10 % of 255
    // Tone's long-term averages: paler than the live curves, so they never read as them.
    CHECK (d.preAverage  == 0xFFC9CED6u);
    CHECK (d.postAverage == 0xFFA8E4F8u);
    for (auto avg : { d.preAverage, d.postAverage })
        for (auto live : { d.pre, d.post, d.reference })
            CHECK (avg != live);
    // A second live curve beside Post's (EQ curve's R or Side): the
    // colour-blind-safe reddish purple that pairs with sky blue, none of the
    // others.
    CHECK (d.second == 0xFFCC79A7u);
    for (auto other : { d.pre, d.post, d.reference, d.preAverage, d.postAverage })
        CHECK (d.second != other);
}

TEST_CASE ("Theme: the window sizes and frame heights the frame is built on")
{
    CHECK (tk::size::windowW == 1280);
    CHECK (tk::size::windowH == 800);
    CHECK (tk::size::windowMinW == 960);
    CHECK (tk::size::windowMinH == 600);
    CHECK (tk::size::windowMaxW == 2560);
    CHECK (tk::size::windowMaxH == 1600);
    CHECK (tk::size::titleBar == 44);
    CHECK (tk::size::dock == 76);
    CHECK (tk::size::tabBar == 2);
    CHECK (tk::size::warningFrame == 3);
    CHECK (tk::size::logoGap == 6);
}

TEST_CASE ("Theme: Bebas Neue for the product name and big numbers, Inter for the rest")
{
    CHECK (std::strcmp (tk::familyName (tk::font::productName.family), "Bebas Neue") == 0);
    CHECK (std::strcmp (tk::familyName (tk::font::hero.family), "Bebas Neue") == 0);
    CHECK (tk::font::productName.size == 24.0f);
    CHECK (tk::font::hero.size == 64.0f);
    for (const auto& s : { tk::font::headline, tk::font::question, tk::font::body, tk::font::axis, tk::font::tab })
        CHECK (std::strcmp (tk::familyName (s.family), "Inter") == 0);
}

TEST_CASE ("Theme lint: finds each way of writing a colour")
{
    const char* colours[] = {
        "g.setColour (juce::Colour (0xff20272d));",
        "juce::Colour c { 32, 39, 45 };",
        "juce::Colour c =\n    { 32, 39, 45 };",
        "juce::Colour c = { 0xff20272d };",
        "juce::Colour c ((juce::uint8) 32, 39, 45);",
        "juce::Colour c (juce::uint8 (32), juce::uint8 (39), juce::uint8 (45));",
        "juce::Colour c (static_cast<juce::uint8> (32), 39, 45);",
        "juce::Colour (0xff'20'27'2d)",
        "juce::Colour (0xff20272dUL)",
        "juce::Colour (0x0)",
        "juce::Colour (argb)",
        "g.setColour (colour (0xFF20272Du));",
        "constexpr std::uint32_t kBg = 0xff20272d;",
        "constexpr std::uint32_t kBg = 4280297261u;",
        "auto c = juce::Colour::fromRGB (1, 2, 3);",
        "auto c = juce::Colour::greyLevel (0.2f);",
        "juce::Colour::contrasting (a, b)",
        "colour (tk::colour::text::primary).brighter (0.4f)",
        "c.withRotatedHue (0.1f)",
        "c.withMultipliedSaturation (2.0f)",
        "a.interpolatedWith (b, 0.5f)",
        "juce::PixelARGB p (255, 32, 39, 45);",
        "g.setColour (juce::Colours::white);",
        "g.setColour (ViewTheme::kBgDark);",
        "// background #20272D",
        "\"#4CC9F01A\"",
        "g.setColour (juce::Colour (0xff20272d));   // not a colour",
        "g.setColour (juce::Colour (kR & 0xff, kG & 0xff, kB & 0xff));",
        "g.setColour (juce::Colour (32 * 1, 39, 45));",
        "g.fillAll (juce::Colour());",
        "g.setColour (colour ((0xffu << 24) | (32u << 16) | (39u << 8) | 45u));",
        "g.setColour (colour (tk::colour::surface::window ^ 0x0A0Au));",
        "g.setColour (colour (0b11111111001000000010011100101101u));",
        "using C = juce::Colour;",
        "setColourScheme (juce::LookAndFeel_V4::getMidnightColourScheme());",
    };
    for (const char* c : colours)
    {
        CAPTURE (c);
        CHECK (! themelint::colourLiterals (c).empty());
    }

    const char* fine[] = {
        "g.setColour (colour (tk::colour::surface::window));",
        "g.setColour (colour (tk::colour::surface::window).withAlpha (0.5f));",
        "juce::Colour c = colour (tk::palette::standard.post);",
        "inline juce::Colour colour (std::uint32_t argb) noexcept",
        "juce::Colour seriesColour (Series s) const;",
        "juce::Colour colour() const;",
        "juce::Colour mix (const juce::Colour& a, float t) const;",
        "g.setColour (colour (p->post));",
        "r.withTrimmedRight (260)",
        "juce::FontOptions().withName (n).withPointHeight (s.size)",
        "#include \"ScopeEditor.h\"",
    };
    for (const char* f : fine)
    {
        CAPTURE (f);
        CHECK (themelint::colourLiterals (f).empty());
    }
}

TEST_CASE ("Theme lint: Scope's source takes every colour from the theme tokens")
{
    // The only matches that are allowed, each as many times as listed.
    const std::map<std::string, int> allowed {
        { "ScopeTheme.h: Colour (argb)", 1 },     // scope::theme::colour(), the one place a token becomes a juce::Colour
        { "ScopeRole.h: 0x42535233u", 1 },   // kRoleMagic, 'BSR3'
    };
    // Scope's own window: the wrapper, its frame and its theme.
    std::vector<std::string> literals;
    for (const char* dir : { "Plugin", "Frame", "Theme" })
    {
        const auto inDir = themelint::colourLiteralsUnder (std::filesystem::path (SCOPE_REPO_ROOT) / "Source" / dir);
        literals.insert (literals.end(), inDir.begin(), inDir.end());
    }
    const auto found = themelint::notAllowed (literals, allowed);
    std::string all;
    for (const auto& f : found) all += f + "\n";
    CAPTURE (all);
    CHECK (found.empty());
}

TEST_CASE ("Theme lint: an allowed match is allowed only as often as listed")
{
    const std::map<std::string, int> allowed { { "a.h: 0x42535233u", 1 } };
    CHECK (themelint::notAllowed ({ "a.h: 0x42535233u" }, allowed).empty());
    CHECK (themelint::notAllowed ({ "a.h: 0x42535233u", "a.h: 0x42535233u" }, allowed).size() == 1);
    CHECK (themelint::notAllowed ({ "b.h: 0x42535233u" }, allowed).size() == 1);
}
