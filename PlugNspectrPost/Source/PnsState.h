#pragma once

#include <JuceHeader.h>

#include <vector>

//==============================================================================
// Saved-state helpers (kevin-jenkins/biltroy-bench-backlog#13).
//
// State is an XML tree, so it stays readable by eye and by later releases.
// The root carries `version`: a reader takes the properties it knows and
// ignores the rest, and a missing property keeps its default, so a newer
// release can add fields without breaking older projects (and an older
// release can open a newer project, losing only what it does not know).
//
// Curves (frozen A/B references) are float arrays stored as base64 text.
//==============================================================================
namespace pns::state
{
    inline juce::String encodeFloats (const float* v, size_t n)
    {
        return juce::Base64::toBase64 (v, n * sizeof (float));
    }
    inline juce::String encodeFloats (const std::vector<float>& v) { return encodeFloats (v.data(), v.size()); }

    // Decodes into `out`; false (and `out` untouched) if the text is not a
    // whole number of floats, or not exactly `expect` of them when expect > 0.
    inline bool decodeFloats (const juce::String& text, std::vector<float>& out, size_t expect = 0)
    {
        juce::MemoryOutputStream mo;
        if (! juce::Base64::convertFromBase64 (mo, text)) return false;
        const size_t bytes = mo.getDataSize();
        if (bytes % sizeof (float) != 0) return false;
        const size_t n = bytes / sizeof (float);
        if (expect > 0 && n != expect) return false;
        out.resize (n);
        if (n > 0) std::memcpy (out.data(), mo.getData(), bytes);
        return true;
    }

    // Booleans as a string of '0'/'1'.
    template <typename Bools>
    juce::String encodeBools (const Bools& b)
    {
        juce::String s;
        s.preallocateBytes (b.size());
        for (const auto v : b) s << (v ? '1' : '0');
        return s;
    }
    template <typename Bools>
    bool decodeBools (const juce::String& text, Bools& out)
    {
        if ((size_t) text.length() != out.size()) return false;
        for (size_t i = 0; i < out.size(); ++i) out[i] = (text[(int) i] == '1');
        return true;
    }
} // namespace pns::state
