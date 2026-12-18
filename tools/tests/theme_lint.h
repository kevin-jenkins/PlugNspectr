// Finds colours written into Scope's source instead of taken from the Biltroy
// theme tokens (theme/biltroy-theme.json). Scope makes every juce::Colour
// through scope::theme::colour() from a token, so this flags any other way to
// make one:
//   - hex colours ("#20272D");
//   - hex integers, and decimal integers of 8 digits or more (an ARGB value);
//   - constructing a juce::Colour (declaring a function that returns one is fine),
//     an alias for the type, or a token bent by arithmetic inside colour();
//   - binary literals, and JUCE's colour schemes;
//   - Colour:: factories, and colours derived from another;
//   - PixelARGB;
//   - JUCE's named colours, and the views' palette (ViewTheme).
// The few that are not colours are listed, with their count, by the test that
// scans the tree; nothing in the source can switch the check off.

#pragma once

#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace themelint
{
// The colour literals in one file's text, as written.
inline std::vector<std::string> colourLiterals (const std::string& text)
{
    static const std::regex pattern (
        R"(#[0-9A-Fa-f]{6}(?:[0-9A-Fa-f]{2})?\b)"
        R"(|\b0[xX][0-9A-Fa-f']{6,}\w*)"
        R"(|\b[0-9][0-9']{7,}\w*)"
        R"(|\b0[bB][01']{8,}\w*)"
        // An unnamed juce::Colour, matched with its arguments so an allowed one can't change them.
        R"(|\bColour\s*[({][^)}]*[)}])"
        // A named one, but not a function declared to return one: "Colour f (Type name, ...)".
        R"(|\bColour\s+\w+\s*=?\s*[({](?!\s*\)|\s*const\b|\s*[\w:<>]+\s*[&*]?\s+[A-Za-z_]\w*\s*[,)=]))"
        // A token bent by arithmetic on its way into colour().
        R"(|\bcolour\s*\((?:[^;()]|\([^;()]*\))*?(?:[|^&~+*/]|<<|>>|-(?!>)))"
        R"(|=\s*juce::Colour\s*;)"
        R"(|ColourScheme\b)"
        R"(|\bColour::\w+)"
        R"(|\.(?:with(?:Rotated)?Hue|with(?:Multiplied)?(?:Saturation|Brightness|Lightness)(?:HSL)?|interpolatedWith|brighter|darker|contrasting)\s*\()"
        R"(|\bPixelARGB\b)"
        R"(|\bColours::\w+)"
        R"(|\bViewTheme::\w+)");
    std::vector<std::string> found;
    for (std::sregex_iterator it (text.begin(), text.end(), pattern), end; it != end; ++it)
        found.push_back (it->str());
    return found;
}

// "file: literal" for every colour literal in the C++ sources under dir.
inline std::vector<std::string> colourLiteralsUnder (const std::filesystem::path& dir)
{
    std::vector<std::string> found;
    for (const auto& entry : std::filesystem::recursive_directory_iterator (dir))
    {
        const auto ext = entry.path().extension().string();
        if (! entry.is_regular_file() || (ext != ".h" && ext != ".cpp"))
            continue;
        std::ifstream in (entry.path(), std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        for (const auto& lit : colourLiterals (ss.str()))
            found.push_back (entry.path().filename().string() + ": " + lit);
    }
    return found;
}

// What is left of found after each allowed "file: literal" is taken out as
// many times as it is allowed.
inline std::vector<std::string> notAllowed (std::vector<std::string> found,
                                            const std::map<std::string, int>& allowed)
{
    std::map<std::string, int> left = allowed;
    std::vector<std::string> rest;
    for (auto& f : found)
    {
        auto it = left.find (f);
        if (it != left.end() && it->second > 0) --it->second;
        else rest.push_back (std::move (f));
    }
    return rest;
}
} // namespace themelint
