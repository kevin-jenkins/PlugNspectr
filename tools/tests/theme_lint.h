// Finds colours written into Scope's source instead of taken from the Biltroy
// theme tokens (theme/biltroy-theme.json): hex colours and hex integers,
// juce::Colour built from numbers, colours derived from a token, JUCE's named
// colours, and the 1.x PlugNspectr theme. A line marked "not a colour" (a
// magic number, say) is skipped.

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
        R"(#[0-9A-Fa-f]{6}(?:[0-9A-Fa-f]{2})?\b)"                          // "#20272D"
        R"(|\b0[xX][0-9A-Fa-f]{6,8}[uU]?\b)"                               // 0xff20272d, whatever takes it
        R"(|\bcolour(?:\s+\w+)?\s*=?\s*[({]\s*(?:\([\w:]+\)\s*)?(?:[1-9]|0(?!x)))"   // Colour (32, ...), Colour c = { 32, ...
        R"(|\bColour::(?:from\w+|greyLevel)\b)"                            // Colour::fromRGB, Colour::greyLevel
        R"(|\bPixelARGB\b)"
        R"(|\.(?:brighter|darker|withMultipliedBrightness|withBrightness|contrasting)\s*\()"   // derived from a token
        R"(|\bColours::\w+)"                                                // juce::Colours::white
        R"(|\bPnsTheme::\w+)",                                              // PlugNspectr 1.x's theme
        std::regex::icase);
    std::vector<std::string> found;
    std::istringstream lines (text);
    for (std::string line; std::getline (lines, line);)
    {
        if (line.find ("not a colour") != std::string::npos)
            continue;
        for (std::sregex_iterator it (line.begin(), line.end(), pattern), end; it != end; ++it)
            found.push_back (it->str());
    }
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
