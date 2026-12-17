/*
  ==============================================================================
    NullHeadline.h
    The Null view's headline in words, from the engine's reading
    (pns::NullEngine::Result): text belongs to the view side, not the DSP.
  ==============================================================================
*/
#pragma once

#include <JuceHeader.h>
#include "../PnsNull.h"

namespace pns
{

//==============================================================================
// The null view's headline, in words (backlog #53). `depthDb` is what it
// quotes; identical Pre and Post (a null below kNullIdenticalDb) say so.
struct NullHeadline
{
    juce::String text;
    bool   hasDepth = false;
    double depthDb  = 0.0;
};

static constexpr double kNullIdenticalDb = -90.0;
static constexpr double kNullTransparentDb = -60.0;
static constexpr double kNullSubtleDb = -20.0;

inline NullHeadline nullHeadline (const NullEngine::Result& r)
{
    NullHeadline h;
    if (r.frames == 0 || ! r.signalPresent)
    {
        h.text = "Play some audio  -  this shows what the plugin changes: Post minus Pre, matched in delay and level";
        return h;
    }
    h.hasDepth = true;
    h.depthDb  = r.nullDepthDb;
    const juce::String num = juce::String (juce::roundToInt (r.nullDepthDb)) + " dB";

    juce::StringArray matched;
    if (std::abs (r.gainDb) >= 0.05)
        matched.add (juce::String (r.gainDb, 1) + " dB level match");
    if (r.polarityInverted)
        matched.add ("a polarity flip");
    const juce::String after = matched.isEmpty() ? juce::String()
                                                 : ", after a " + matched.joinIntoString (" and ");

    if (r.nullDepthDb <= kNullIdenticalDb)
    {
        h.text = "Nulls to " + num + "  -  Post is identical to Pre" + after;
        return h;
    }
    // Where the plugin changes the sound most: the shallowest band.
    int worst = -1;
    for (int b = 0; b < 3; ++b)
        if (r.bandValid[(size_t) b] && (worst < 0 || r.bandDepthDb[(size_t) b] > r.bandDepthDb[(size_t) worst]))
            worst = b;
    const juce::String where = worst >= 0 ? juce::String ("; most in the ") + NullEngine::kBandNames[worst]
                                            + " (" + juce::String (juce::roundToInt (r.bandDepthDb[(size_t) worst])) + " dB)"
                                          : juce::String();
    if (r.nullDepthDb <= kNullTransparentDb)
        h.text = "Nulls to " + num + "  -  practically no change" + after;
    else if (r.nullDepthDb <= kNullSubtleDb)
        h.text = "Nulls to " + num + "  -  a small change" + after + where;
    else
        h.text = "Nulls only to " + num + "  -  the plugin clearly changes the sound" + after + where;
    return h;
}

} // namespace pns
