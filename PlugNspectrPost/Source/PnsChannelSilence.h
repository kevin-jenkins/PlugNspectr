/*
  ==============================================================================
    PnsChannelSilence.h - whether the analysis channel is silent while Post
    has audio (kevin-jenkins/biltroy-bench-backlog#164).

    Side of a mono or centered track is exactly zero, and so is Left or
    Right of a hard-panned one. A tab that waits for audio would then ask for
    audio that is already playing. This tells the two apart, once, beside
    where the channel is derived, for every view to read.

    Fed once per analysis block on the audio thread with two mean squares:
    Post's loudest raw channel and the derived channel. Both are smoothed
    over kSmoothSeconds, so a blip on the channel (a plugin's faint trace)
    doesn't keep it from reading silent. It reads silent once the channel
    has been more than kSilentBelowInputDb under the input, with the input
    above kAudioPresentDb, for kHoldSeconds in a row. A change of channel
    starts over. Stereo (L+R) is never called silent: there is no other
    channel to suggest.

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
    static constexpr double kAudioPresentDb     = -70.0;  // Post has audio
    static constexpr double kSilentBelowInputDb = 50.0;   // the channel this far under it is silent
    static constexpr double kHoldSeconds        = 1.0;
    static constexpr double kSmoothSeconds      = 0.3;
    static constexpr int    kStereoMode         = 0;      // PlugNspectrPostProcessor::ChanLR

    // One block: the mean squares of Post's loudest raw channel and of the
    // derived channel `mode`, over `numSamples` at `sampleRate`.
    void push (double inputMs, double channelMs, int numSamples, double sampleRate, int mode) noexcept
    {
        if (mode != m_mode) { m_mode = mode; restart(); }
        if (numSamples <= 0 || sampleRate <= 0.0) return;
        const double keep = std::exp (-(double) numSamples / (kSmoothSeconds * sampleRate));
        m_inputMs   = m_inputMs   * keep + inputMs   * (1.0 - keep);
        m_channelMs = m_channelMs * keep + channelMs * (1.0 - keep);
        const bool quiet = mode != kStereoMode
                        && toDb (m_inputMs) > kAudioPresentDb
                        && toDb (m_channelMs) < toDb (m_inputMs) - kSilentBelowInputDb;
        m_quietSeconds = quiet ? m_quietSeconds + (double) numSamples / sampleRate : 0.0;
    }

    bool silent() const noexcept { return m_quietSeconds >= kHoldSeconds; }

    void restart() noexcept { m_inputMs = m_channelMs = 0.0; m_quietSeconds = 0.0; }

private:
    static double toDb (double ms) noexcept { return 10.0 * std::log10 (std::max (ms, 1.0e-20)); }

    int    m_mode = kStereoMode;
    double m_inputMs = 0.0, m_channelMs = 0.0;
    double m_quietSeconds = 0.0;
};

} // namespace pns
