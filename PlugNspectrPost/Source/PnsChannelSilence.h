/*
  ==============================================================================
    PnsChannelSilence.h - whether the analysis channel is silent on the track
    while it has audio (kevin-jenkins/biltroy-bench-backlog#164).

    Side of a mono or centered track is exactly zero, and so is Left or
    Right of a hard-panned one. A tab that waits for audio would then ask for
    audio that is already playing. This tells the two apart, once, beside
    where the channel is derived, for every view to read.

    Fed once per analysis block on the audio thread with Post's levels and,
    when Pre is sending, Pre's: each the mean square of the loudest raw
    channel and of the derived channel. All are smoothed over kSmoothSeconds,
    so a blip on the channel (a plugin's faint trace) doesn't keep it from
    reading silent. A side counts as quiet when its channel is more than
    kSilentBelowInputDb under its input, with the input above kAudioPresentDb.
    The channel reads silent once Post is quiet, and Pre too when it is
    sending, for kHoldSeconds in a row: where Pre has the channel and Post
    doesn't, the plugin removed it, and that is a finding for the tabs to
    show, not a property of the track. A change of channel starts over.
    Stereo (L+R) is never called silent: there is no other channel to suggest.

    No JUCE, no locks, no allocation.
  ==============================================================================
*/
#pragma once

#include <algorithm>
#include <cmath>

namespace pns
{

class ChannelSilence
{
public:
    static constexpr double kAudioPresentDb     = -70.0;  // the side has audio
    static constexpr double kSilentBelowInputDb = 50.0;   // the channel this far under it is silent
    static constexpr double kHoldSeconds        = 1.0;
    static constexpr double kSmoothSeconds      = 0.3;
    static constexpr int    kStereoMode         = 0;      // PlugNspectrPostProcessor::ChanLR (asserted there)

    // One side's mean squares in a block: its loudest raw channel, and the
    // derived analysis channel.
    struct Levels { double inputMs = 0.0, channelMs = 0.0; };

    // One block of `numSamples` at `sampleRate` on channel `mode`. `pre` is
    // null when Pre isn't sending.
    void push (Levels post, const Levels* pre, int numSamples, double sampleRate, int mode) noexcept
    {
        if (mode != m_mode) { m_mode = mode; restart(); }
        if (numSamples <= 0 || sampleRate <= 0.0) return;
        const double keep = std::exp (-(double) numSamples / (kSmoothSeconds * sampleRate));
        smooth (m_post, post, keep);
        if (pre != nullptr) smooth (m_pre, *pre, keep);
        const bool quiet = mode != kStereoMode && isQuiet (m_post) && (pre == nullptr || isQuiet (m_pre));
        m_quietSeconds = quiet ? m_quietSeconds + (double) numSamples / sampleRate : 0.0;
    }

    bool silent() const noexcept { return m_quietSeconds >= kHoldSeconds; }
    int  mode()   const noexcept { return m_mode; }

    void restart() noexcept { m_post = {}; m_pre = {}; m_quietSeconds = 0.0; }

private:
    static double toDb (double ms) noexcept { return 10.0 * std::log10 (std::max (ms, 1.0e-20)); }
    static void smooth (Levels& s, Levels x, double keep) noexcept
    {
        s.inputMs   = s.inputMs   * keep + x.inputMs   * (1.0 - keep);
        s.channelMs = s.channelMs * keep + x.channelMs * (1.0 - keep);
    }
    static bool isQuiet (const Levels& s) noexcept
    {
        return toDb (s.inputMs) > kAudioPresentDb
            && toDb (s.channelMs) < toDb (s.inputMs) - kSilentBelowInputDb;
    }

    int    m_mode = kStereoMode;
    Levels m_post, m_pre;   // smoothed
    double m_quietSeconds = 0.0;
};

} // namespace pns
