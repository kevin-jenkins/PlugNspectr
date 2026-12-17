/*
  ==============================================================================
    PnsNames.h  -  product names in Post's interface, and where its controls are.

    Biltroy Scope's wording, in one place: Post's views and Scope's frame
    read these.
  ==============================================================================
*/

#pragma once

namespace PnsNames
{
    inline constexpr const char* kProduct      = "Biltroy Scope";
    inline constexpr const char* kNeedsBoth    = "Biltroy Scope needs one instance before the plugin and one after it.";
    inline constexpr const char* kSearching    = "Searching for the first Scope...";
    inline constexpr const char* kVersionClash = "Can't reach the other Biltroy Scope: a different version is loaded somewhere. Update both, then restart the host.";
    inline constexpr const char* kTwoPres      = "Two Biltroy Scopes are sending. Only the first one is used: remove the other.";
    inline constexpr const char* kPluginOutputInvalid = "Your plugin is outputting invalid samples (NaN, Inf or a runaway level). Readings are held at the last good measurement.";
    inline constexpr const char* kNoPreSignal  = "No Pre signal - insert a Biltroy Scope before this plugin";
    // Where the test-signal controls are: Scope's dock, bottom right, on TEST tabs only.
    inline constexpr const char* kPressMeasure = "Press Measure (bottom right)";
    inline constexpr const char* kStartTone    = "Press Measure (bottom right)";
    inline constexpr const char* kStartToneNow = "Press Measure";
    inline constexpr const char* kOscIdle      = "Play some audio";
    // The Waveform curve (#68) before the plugin's delay is known.
    inline constexpr const char* kCurveWaiting = "Finding your plugin's delay first: each sample out is paired with the sample in that made it, so the curve waits until the two are lined up";
    inline constexpr const char* kCurveFound   = "Your plugin's delay is found: play some audio to draw its curve";
    // Over the curve, when another trim pairs the moment clearly thinner.
    inline constexpr const char* kCurveThinnerAt  = "Pairs thinner at trim ";
    inline constexpr const char* kCurveThinnerWhy = ": your plugin's delay may have changed since it was found, or it delays this sound (a filter's phase)";
    inline constexpr const char* kCurveThinnerThanSet = " than at the trim set";
    inline constexpr const char* kCurveNoInput = "Nothing came into your plugin to pair its output with";
    inline constexpr const char* kCurveSilent  = "Your plugin's output is silent: there is no curve to draw";
    inline constexpr const char* kOscToneTip   = "";   // none: the dock offers the test waves (#67)
}
