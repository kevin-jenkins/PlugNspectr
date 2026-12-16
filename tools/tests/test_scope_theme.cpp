// The Biltroy theme tokens (backlog #92): direction A on charcoal, generated
// from theme/biltroy-theme.json. Checks the decided values, the contrast of
// every text and line pair the theme lists, and that Scope's source takes its
// colours from the tokens only.

#include "doctest.h"
#include "theme_lint.h"
#include "BiltroyThemeTokens.h"
#include "Theme/ThemeContrast.h"

#include <cstring>
#include <string>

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
    // No data colour is the warning amber or the brand orange.
    const auto& d = tk::palette::standard;
    for (auto c : { d.pre, d.post, d.reference })
    {
        CHECK (c != tk::colour::accent::warning);
        CHECK (c != tk::colour::accent::brand);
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

TEST_CASE ("Theme lint: finds each kind of colour literal")
{
    using themelint::colourLiterals;
    CHECK (colourLiterals ("g.setColour (juce::Colour (0xff20272d));").size() == 1);
    CHECK (colourLiterals ("juce::Colour c { 32, 39, 45 };").size() == 1);
    CHECK (colourLiterals ("auto c = juce::Colour::fromRGB (1, 2, 3);").size() == 1);
    CHECK (colourLiterals ("g.setColour (juce::Colours::white);").size() == 1);
    CHECK (colourLiterals ("// background #20272D").size() == 1);
    CHECK (colourLiterals ("\"#4CC9F01A\"").size() == 1);
    CHECK (colourLiterals ("g.setColour (colour (0xFF20272Du));").size() == 1);
    CHECK (colourLiterals ("constexpr std::uint32_t kBg = 0xff20272d;").size() == 1);
    CHECK (colourLiterals ("juce::Colour c = { 0xff20272d };").size() == 1);
    CHECK (colourLiterals ("juce::Colour c ((juce::uint8) 32, 39, 45);").size() == 1);
    CHECK (colourLiterals ("auto c = juce::Colour::greyLevel (0.2f);").size() == 1);
    CHECK (colourLiterals ("juce::PixelARGB p (255, 32, 39, 45);").size() == 1);
    CHECK (colourLiterals ("colour (tk::colour::text::primary).brighter (0.4f)").size() == 1);
    CHECK (colourLiterals ("g.setColour (PnsTheme::kBgDark);").size() == 1);
    // Taken from the tokens, or not a colour at all: fine.
    CHECK (colourLiterals ("g.setColour (colour (tk::colour::surface::window));").empty());
    CHECK (colourLiterals ("juce::Colour (argb)").empty());
    CHECK (colourLiterals ("constexpr uint32_t kRoleMagic = 0x42535233u;   // not a colour").empty());
    CHECK (colourLiterals ("g.setColour (colour (tk::colour::surface::window).withAlpha (0.5f));").empty());
    CHECK (colourLiterals ("#include \"ScopeEditor.h\"").empty());
}

TEST_CASE ("Theme lint: Scope's source takes every colour from the theme tokens")
{
    const auto found = themelint::colourLiteralsUnder (std::filesystem::path (PNS_REPO_ROOT) / "BiltroyScope" / "Source");
    std::string all;
    for (const auto& f : found) all += f + "\n";
    CAPTURE (all);
    CHECK (found.empty());
}
