// Finds colours written into Scope's source instead of taken from the Biltroy
// theme tokens (theme/biltroy-theme.json): hex colours, juce::Colour built
// from numbers, JUCE's named colours, and the 1.x PlugNspectr theme.

#pragma once

#include <filesystem>
#include <fstream>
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
        R"(#[0-9A-Fa-f]{6}(?:[0-9A-Fa-f]{2})?\b)"                     // "#20272D"
        R"(|\bColour(?:\s+\w+)?\s*[({]\s*(?:0x|\d))"                   // juce::Colour (0xff...), Colour c { 32, ...
        R"(|\bColour::from(?:RGB|RGBA|FloatRGBA|HSV|HSL|String)\b)"    // Colour::fromRGB (...)
        R"(|\bColours::\w+)"                                           // juce::Colours::white
        R"(|\bPnsTheme::\w+)");                                        // PlugNspectr 1.x's theme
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
} // namespace themelint
