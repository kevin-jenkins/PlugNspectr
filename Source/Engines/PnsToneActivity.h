/*
  ==============================================================================
    PnsToneActivity.h
    The Tone tab's sense of what is playing, frame by frame: silence, the
    warm-up before the fluctuation markers show, and their cadence. (A chosen
    channel that is silent while the track plays is the processor's to say:
    PnsChannelSilence.h.)

    - Silence: kSilenceFrames frames in a row with Post under kSilentMag
      (about -100 dB) start the warm-up again, and the markers are cleared.
    - Warm-up: nothing is marked until kWarmupFrames frames with audio; the
      markers are then picked at once and every kMarkerUpdateFrames after.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>

namespace pns
{

class ToneActivity
{
public:
    static constexpr int   kMarkerUpdateFrames = 150;      // 5 s at 30 fps
    static constexpr int   kWarmupFrames       = 90;       // 3 s
    static constexpr int   kSilenceFrames      = 90;       // 3 s
    static constexpr float kSilentMag          = 1.0e-5f;  // about -100 dB
    struct Step
    {
        bool silenceReset = false;   // the warm-up starts again: clear the markers
        bool markersDue   = false;   // pick the markers this frame
    };

    // The loudest of mag[1..n), as step() wants.
    static float loudest (const float* mag, int n)
    {
        float m = 0.0f;
        for (int k = 1; k < n; ++k) m = juce::jmax (m, mag[k]);
        return m;
    }

    // One frame, given the loudest bin of Post's spectrum (DC left out).
    Step step (float loudestPostMag)
    {
        Step s;
        if (loudestPostMag < kSilentMag)
        {
            if (++m_silenceN >= kSilenceFrames)
            {
                m_warmupN = m_markerN = m_silenceN = 0;
                s.silenceReset = true;
            }
        }
        else
        {
            m_silenceN = 0;
            if (m_warmupN < kWarmupFrames && ++m_warmupN == kWarmupFrames)
                m_markerN = kMarkerUpdateFrames;   // the first pick right after the warm-up
        }
        if (warmedUp() && ++m_markerN >= kMarkerUpdateFrames)
        {
            m_markerN = 0;
            s.markersDue = true;
        }
        return s;
    }

    bool warmedUp() const noexcept { return m_warmupN >= kWarmupFrames; }

    // The warm-up starts again.
    void reset() noexcept { m_warmupN = m_markerN = m_silenceN = 0; }
    void setWarmedUpForTest() noexcept { m_warmupN = kWarmupFrames; }

private:
    int   m_markerN = 0;    // frames since the last pick
    int   m_warmupN = 0;    // frames with audio, up to kWarmupFrames
    int   m_silenceN = 0;   // silent frames in a row
};

} // namespace pns
