/*
  ==============================================================================
    WaveScale.h
    The Dynamics waveform's vertical zoom, set from the start of playback and
    then held, so the song's loud and soft passages stay visible.

    Calibration follows the running peak of the first kCalibSeconds of audio
    with signal: the first tick jumps to the right ballpark, then the scale
    eases towards the target. The peak only grows, so the zoom only widens,
    with no hunting; then it locks. kRearmTicks silent ticks in a row (a
    stopped transport) re-arm it, so the next playback calibrates again.

    Never past the edges: audio louder than the scale was set for (a quiet
    start, then the band comes in) widens it at once, as far as full scale.
    It narrows again only when it re-arms after silence.

    The audio is counted as it arrives, not as ticks: the timer does not
    really run at 60 Hz under load.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>

namespace scope
{

class WaveScale
{
public:
    // Before calibration: a -12 dBFS RMS opening at about half the height.
    static constexpr float kInitial = 2.0f;
    static constexpr float kSilence = 1.0e-3f;       // about -60 dBFS
    static constexpr float kFill = 0.65f;            // the peak's share of the half-height
    static constexpr float kMinScale = 1.0f, kMaxScale = 64.0f;
    static constexpr float kEase = 0.18f;            // per tick
    static constexpr double kCalibSeconds = 2.0;
    static constexpr int   kRearmTicks = 60;         // about 1 s at the UI rate

    float scale() const noexcept { return m_scale; }
    bool  locked() const noexcept { return m_locked; }
    void  setForTest (float s) noexcept { m_scale = s; }

    // One tick: the loudest sample on show, the samples that arrived, the rate.
    void follow (float peak, int samples, double sampleRate)
    {
        const bool hasSignal = peak > kSilence;
        if (! m_locked)
            calibrate (peak, samples, sampleRate);
        else if (hasSignal)
            m_silentTicks = 0;
        else if (++m_silentTicks >= kRearmTicks)
        {
            m_locked       = false;
            m_calibPeak    = 0.0f;
            m_calibSamples = 0;
            m_silentTicks  = 0;
        }
        if (peak * m_scale > 1.0f)
            m_scale = juce::jlimit (kMinScale, kMaxScale, kFill / peak);
    }

private:
    float m_scale        = kInitial;
    bool  m_locked       = false;
    int   m_calibSamples = 0;      // audio this calibration
    float m_calibPeak    = 0.0f;   // running peak this calibration
    int   m_silentTicks  = 0;      // in a row, while locked

    // Before the lock: follow the running peak, then lock on it.
    void calibrate (float peak, int samples, double sampleRate)
    {
        if (peak <= kSilence) return;
        const bool first = (m_calibSamples == 0);
        m_calibPeak     = juce::jmax (m_calibPeak, peak);
        m_calibSamples += samples;
        const float target = juce::jlimit (kMinScale, kMaxScale, kFill / m_calibPeak);
        m_scale = first ? target : m_scale + (target - m_scale) * kEase;
        if (m_calibSamples >= (int) (sampleRate * kCalibSeconds) && m_calibPeak > kSilence)
        {
            m_scale  = target;
            m_locked = true;
        }
    }
};

} // namespace scope
