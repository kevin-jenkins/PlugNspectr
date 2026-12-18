/*
  ==============================================================================
    PnsCutWindow.h
    How much of the Dynamics tab's history one tick's cut is measured over,
    and whether that stretch reaches audio the plugin put out as NaN, Inf
    or a runaway level.

    The cut is read over everything drained this tick, but never less than
    one kWindowSeconds window (and never under kMinWindow samples), and Pre
    is read back by the measured lag, so the stretch must fit the history
    with the lag behind it. Such samples are held as silence in the
    history, which would read as a full cut: while the stretch, Pre's lag
    included, reaches any of them, the readings hold (#138). By position in
    the capture ring, not by the warning, so a late drain is caught too.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <cstdint>

namespace pns::cut
{

inline constexpr double kWindowSeconds = 0.03;
inline constexpr int    kMinWindow = 64;

// One window of the gain-reduction measurement, in samples.
inline int windowSamples (double sampleRate)
{
    return juce::jmax (kMinWindow, juce::roundToInt (juce::jmax (1.0, sampleRate) * kWindowSeconds));
}

// The samples measured: the drained ones, at least one window, within a
// history of historyLen with `lag` more behind it.
inline int measureLength (int drained, int window, int lag, int historyLen)
{
    return juce::jmin (juce::jmax (drained, window), historyLen - lag - 1);
}

// The stretch ending at ring position endPos, `len` samples and `lag`
// more, reaches past invalidEnd (one past the last invalid sample).
inline bool reachesInvalid (uint64_t invalidEnd, uint64_t endPos, int len, int lag)
{
    const uint64_t reach = (uint64_t) len + (uint64_t) lag;
    return invalidEnd > (endPos > reach ? endPos - reach : 0);
}

} // namespace pns::cut
