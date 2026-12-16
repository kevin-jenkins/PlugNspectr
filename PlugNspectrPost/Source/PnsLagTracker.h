/*
  ==============================================================================
    PnsLagTracker.h  —  how far Post lags Pre: the latency of everything
    between the two plugins, which a host keeps even when those plugins are
    bypassed. Measured from the audio (estimateLag every
    kLagEstimateIntervalMs) and held through an estimate's wander (LagHold),
    so every view that compares Pre with Post lines them up the same way.

    Not for the audio thread: update() runs on the message thread, from the
    editor's tick, with that tick's capture. The processor owns it, so the
    lag outlives the window; a new window calls reconfirm().
  ==============================================================================
*/

#pragma once

#include "PnsLag.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace pns
{
    class LagTracker
    {
    public:
        // Drain one capture (n samples of Pre and Post, newest last, ending at
        // the capture's running position `endPos`) and, every ~0.5 s of
        // audio, re-estimate. Samples at or before the last position heard
        // are dropped: a new window reads the capture's newest audio again.
        // Keeps the last confident answer when the audio gives none (silence,
        // a steady tone). A new sample rate starts over.
        void update (const float* pre, const float* post, int n, double sampleRate, uint64_t endPos)
        {
            if (sampleRate <= 0.0) return;
            const int need = analysis::requiredLagSamples (sampleRate);
            if (sampleRate != m_sr) restart (sampleRate, need);
            if (n <= 0) return;

            // Heard already (the capture restarted from 0 if endPos went back).
            const uint64_t start = endPos - (uint64_t) std::min<uint64_t> ((uint64_t) n, endPos);
            if (endPos >= m_heardTo && m_heardTo > start)
            {
                const int skip = (int) std::min<uint64_t> (m_heardTo - start, (uint64_t) n);
                pre += skip; post += skip; n -= skip;
            }
            m_heardTo = endPos;
            if (n <= 0) return;

            remember (pre, post, n, need);
            m_sinceEstimate += n;
            if (! m_locked) m_heardUnlocked += n;
            if (m_filled >= need && m_sinceEstimate >= (int) (sampleRate * analysis::kLagEstimateIntervalMs * 1.0e-3))
            {
                m_sinceEstimate = 0;
                estimate (need);
            }
        }

        int  lagSamples() const { return m_lag; }
        // A lag a fresh estimate has confirmed: show what depends on it.
        bool locked()     const { return m_locked; }
        // The lag to line Pre up by: the locked one, or the one kept from
        // before while reconfirm() waits for a fresh estimate.
        bool aligning()   const { return m_locked || m_confirming; }

        // The window was closed, and the chain may have changed meanwhile
        // (a plugin swapped, a lookahead changed, Biltroy Scope moved). The
        // kept lag stays in force for alignment, but is not locked again
        // until an estimate from audio heard from now on agrees with it
        // exactly. One that differs starts the tracking over, as a new
        // tracker would. Called again before that estimate, it drops what
        // the last window heard too: that may be the old chain's audio.
        void reconfirm()
        {
            if (! m_locked && ! m_confirming) return;   // nothing kept to confirm
            m_locked = false;
            m_confirming = true;
            m_write = m_filled = m_sinceEstimate = 0;   // only audio from now on
            m_heardUnlocked = 0;
        }

        // True once a confident estimate exists, or after 4 s of audio without
        // one: steady material (a held tone, a drone) gives no answer, and for
        // it alignment doesn't matter.
        bool settled() const { return m_locked || m_heardUnlocked >= (int64_t) (4.0 * m_sr); }

    private:
        void restart (double sampleRate, int need)
        {
            m_sr = sampleRate;
            for (auto* v : { &m_ringPre, &m_ringPost, &m_pre, &m_post }) v->assign ((size_t) need, 0.0f);
            m_write = m_filled = m_sinceEstimate = 0;
            m_locked = m_confirming = false;
            m_heardUnlocked = 0;
            m_hold = analysis::LagHold (sampleRate);
        }

        // Ring history; straightened into m_pre / m_post only when an estimate
        // is due (twice a second) instead of sliding ~84k samples every tick.
        void remember (const float* pre, const float* post, int n, int need)
        {
            const int k = std::min (n, need);
            for (int i = n - k; i < n; ++i)
            {
                m_ringPre [(size_t) m_write] = pre[i];
                m_ringPost[(size_t) m_write] = post[i];
                if (++m_write == need) m_write = 0;
            }
            m_filled = std::min (need, m_filled + n);
        }

        void estimate (int need)
        {
            // Oldest sample first: the ring from the write position onwards.
            std::copy (m_ringPre.begin() + m_write,  m_ringPre.end(),  m_pre.begin());
            std::copy (m_ringPre.begin(),            m_ringPre.begin() + m_write,  m_pre.end()  - m_write);
            std::copy (m_ringPost.begin() + m_write, m_ringPost.end(), m_post.begin());
            std::copy (m_ringPost.begin(),           m_ringPost.begin() + m_write, m_post.end() - m_write);
            const int lag = analysis::estimateLag (m_pre.data(), m_post.data(), need, m_sr);
            if (lag < 0) return;
            if (m_confirming && lag != m_lag)
                m_hold = analysis::LagHold (m_sr);   // the chain changed: start over
            m_confirming = false;
            m_lag = m_hold.offer (lag);
            m_locked = true;
        }

        std::vector<float> m_ringPre, m_ringPost;   // history ring
        std::vector<float> m_pre, m_post;           // ring straightened for an estimate
        int     m_write = 0, m_filled = 0, m_sinceEstimate = 0, m_lag = 0;
        double  m_sr = 0.0;
        analysis::LagHold m_hold { 0.0 };   // rebuilt for the sample rate on the first update
        bool    m_locked = false;
        bool    m_confirming = false;   // reconfirm(): the kept lag awaits a fresh estimate
        int64_t m_heardUnlocked = 0;
        uint64_t m_heardTo = 0;         // capture position of the last sample taken
    };
}
