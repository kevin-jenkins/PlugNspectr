/*
  ==============================================================================
    PlugNspectrPost  -  LagTracker.h
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PluginProcessor.h"
#include "PnsAnalysis.h"
#include "Views/ViewCommon.h"

//==============================================================================
// LagTracker — how far Post lags Pre: the latency of everything between the two
// plugins, which a host keeps even when those plugins are bypassed. Owned by
// PostTabs and measured once from the audio, so every view that compares Pre with
// Post (Dynamics, Waveform) lines them up the same way, whichever tab is open.
//==============================================================================
class LagTracker
{
public:
    explicit LagTracker (PlugNspectrPostProcessor& p) : m_proc (p) {}

    // Drain the capture and, every ~0.5 s of audio, re-estimate. Keeps the last
    // confident answer when the audio gives none (silence, a steady tone), and
    // holds it through an estimate's wander (pns::analysis::LagHold).
    void update (const CaptureChunk& cap)
    {
        const double sr = m_proc.getSampleRate();
        if (sr <= 0.0) return;
        const int need = pns::analysis::requiredLagSamples (sr);
        if (sr != m_sr)
        {
            m_sr = sr;
            m_ringPre.assign ((size_t) need, 0.0f);
            m_ringPost.assign ((size_t) need, 0.0f);
            m_pre.assign ((size_t) need, 0.0f);
            m_post.assign ((size_t) need, 0.0f);
            m_write = m_filled = m_sinceEstimate = 0;
            m_locked = false; m_heardUnlocked = 0;
            m_hold = pns::analysis::LagHold (sr);
        }

        const int n = cap.n;
        if (n <= 0) return;

        // Ring history; straightened into m_pre / m_post only when an estimate
        // is due (twice a second) instead of sliding ~84k samples every tick.
        const int k = juce::jmin (n, need);
        const float* srcPre  = cap.pre .getReadPointer (0) + (n - k);
        const float* srcPost = cap.post.getReadPointer (0) + (n - k);
        for (int i = 0; i < k; ++i)
        {
            m_ringPre [(size_t) m_write] = srcPre[i];
            m_ringPost[(size_t) m_write] = srcPost[i];
            if (++m_write == need) m_write = 0;
        }
        m_filled = juce::jmin (need, m_filled + n);

        m_sinceEstimate += n;
        if (! m_locked) m_heardUnlocked += n;
        if (m_filled >= need && m_sinceEstimate >= (int) (sr * pns::analysis::kLagEstimateIntervalMs * 1.0e-3))
        {
            m_sinceEstimate = 0;
            // Oldest sample first: the ring from the write position onwards.
            std::copy (m_ringPre.begin() + m_write,  m_ringPre.end(),  m_pre.begin());
            std::copy (m_ringPre.begin(),            m_ringPre.begin() + m_write,  m_pre.end()  - m_write);
            std::copy (m_ringPost.begin() + m_write, m_ringPost.end(), m_post.begin());
            std::copy (m_ringPost.begin(),           m_ringPost.begin() + m_write, m_post.end() - m_write);
            const int lag = pns::analysis::estimateLag (m_pre.data(), m_post.data(), need, sr);
            if (lag >= 0) { m_lag = m_hold.offer (lag); m_locked = true; }
        }
    }

    int  lagSamples() const { return m_lag; }
    bool locked()     const { return m_locked; }

    // True once a confident estimate exists, or after 4 s of audio without
    // one: steady material (a held tone, a drone) gives no answer, and for it
    // alignment doesn't matter.
    bool settled() const { return m_locked || m_heardUnlocked >= (juce::int64) (4.0 * m_sr); }

private:
    PlugNspectrPostProcessor& m_proc;
    std::vector<float>        m_ringPre, m_ringPost;   // history ring
    std::vector<float>        m_pre, m_post;           // ring straightened for an estimate
    int                       m_write = 0;
    double m_sr = 0.0;
    int    m_filled = 0, m_sinceEstimate = 0, m_lag = 0;
    pns::analysis::LagHold m_hold { 0.0 };   // rebuilt for the sample rate on the first update
    bool   m_locked = false;
    juce::int64 m_heardUnlocked = 0;
};
