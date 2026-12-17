/*
  ==============================================================================
    PnsListen.h  —  listen to the difference (backlog #53): Post's output
    becomes Post minus aligned, gain-matched Pre, crossfaded in and out.

    Every edge we can see coming goes through one of two gains smoothed over
    kFadeMs: the mix (Post -> difference: the Listen switch, the tab, the
    window) and the gate on the difference (open only while the engine's gain
    is real: a fit this session; and held at 0 while a channel or lag change
    waits, see holdMode). Stale Pre (a missed block) is seen in the ring
    `alignLag` samples before it plays, so the gate closes a fade ahead of it
    and opens again after; the engine plays silence, never Post, on the stale
    samples themselves. Only a chain with less latency than the fade gets a
    shorter fade (none at zero latency). Then a safety cap: the difference is
    never louder than Post's own recent peak, whatever the plugin under test
    just did (a polarity flip plays 2x Post until the gain re-fits).

    Audio thread only.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#include <cmath>
#include <cstdint>

namespace pns
{
    class ListenDifference
    {
    public:
        static constexpr double kFadeMs = 10.0;
        static constexpr double kCapReleaseMs = 50.0;   // the "never louder than Post" cap

        // Listening starts over from Post: the difference fades in again.
        void startFromPost()
        {
            m_mix = m_gate = 0.0f;
            m_cap = 1.0f;
            m_envPost = m_envDiff = 0.0f;
        }

        // A re-prepare: from Post, and no channel or lag in use yet.
        void prepare()
        {
            startFromPost();
            m_appliedMode = -1;
            m_appliedLag  = 0;
            m_hold        = false;
        }

        // The analysis channel and the alignment lag, read once per block:
        // every use must agree. While the difference is audible (or
        // `otherAudible`: something else playing Pre), a change to either is
        // held until it has faded out: it replaces the difference from the
        // first sample of a block, too late for a fade that starts there to
        // hide. Replaces mode and lag with the ones to use.
        void holdMode (int& mode, int& lag, bool otherAudible)
        {
            m_hold = (mode != m_appliedMode || lag != m_appliedLag)
                  && ((m_mix > 0.0f && m_gate > 0.0f) || otherAudible);
            if (m_hold) { mode = m_appliedMode; lag = m_appliedLag; }
            else        { m_appliedMode = mode; m_appliedLag = lag; }
        }

        // A channel or lag change is waiting for the fade.
        bool held() const { return m_hold; }
        // 0 Post .. 1 difference.
        float mix() const { return m_mix; }

        // One block: ch[0..numCh) is Post's output, replaced in place. diff is
        // the difference per sample; real and gateOk say, per sample, whether
        // the aligned Pre is real and whether no stale Pre is within a fade
        // ahead. listen: the difference is asked for; live: the difference is
        // real (a fit this session).
        void play (float* const* ch, int numCh, int n, const float* diff,
                   const uint8_t* real, const uint8_t* gateOk, bool listen, bool live, double sr)
        {
            const float mixTo  = listen ? 1.0f : 0.0f;
            const float gateTo = (listen && live && ! m_hold) ? 1.0f : 0.0f;
            if (mixTo <= 0.0f && m_mix <= 0.0f)
            {
                m_gate = 0.0f;
                m_cap  = 1.0f;
                m_envPost = m_envDiff = 0.0f;
                return;
            }
            const float step = (float) (1000.0 / (kFadeMs * sr));
            const float rel  = (float) std::exp (-1.0 / (kCapReleaseMs * 1.0e-3 * sr));
            const float rise = (float) (1000.0 / (kCapReleaseMs * sr));
            for (int i = 0; i < n; ++i)
            {
                const float d = sample (ch, numCh, i, diff[i], real[i] != 0, gateOk[i] != 0,
                                        mixTo, gateTo, step, rel, rise);
                for (int c = 0; c < numCh; ++c)
                {
                    // A NaN or Inf from the plugin is played as silence (#138).
                    float* x = ch[c];
                    const float post = std::isfinite (x[i]) ? x[i] : 0.0f;
                    x[i] = post + m_mix * (d - post);
                }
            }
        }

    private:
        // One sample of the difference to play: the mix and gate moved one step, the
        // capped difference returned.
        float sample (const float* const* ch, int numCh, int i, float diff, bool real, bool gateOk,
                      float mixTo, float gateTo, float step, float rel, float rise)
        {
            auto toward = [step] (float v, float to) { return v + juce::jlimit (-step, step, to - v); };
            m_mix  = toward (m_mix,  mixTo);
            // On stale Pre the difference is silence anyway: shut the gate there, so
            // the way back always fades in from 0.
            m_gate = real ? toward (m_gate, gateOk ? gateTo : 0.0f) : 0.0f;
            // A NaN or Inf from the plugin counts as silence (#138): one Inf would
            // hold the envelopes at Inf, and the cap open, for good.
            const float d = std::isfinite (diff) ? m_gate * diff : 0.0f;
            // Peak envelopes, instant attack: Post's loudest channel, and the
            // difference. The cap drops at once, recovers slowly.
            float pk = 0.0f;
            for (int c = 0; c < numCh; ++c)
            {
                const float x = ch[c][i];
                if (std::isfinite (x)) pk = juce::jmax (pk, std::abs (x));
            }
            m_envPost = juce::jmax (pk, m_envPost * rel);
            m_envDiff = juce::jmax (std::abs (d), m_envDiff * rel);
            const float capTo = m_envDiff > m_envPost ? m_envPost / m_envDiff : 1.0f;
            m_cap = juce::jmin (capTo, m_cap + rise);
            return juce::jlimit (-1.0f, 1.0f, d * m_cap);
        }

        float m_mix  = 0.0f;   // 0 Post .. 1 difference
        float m_gate = 0.0f;   // difference real (NullEngine::push)
        float m_cap  = 1.0f;   // the level cap's gain
        float m_envPost = 0.0f, m_envDiff = 0.0f;
        int   m_appliedMode = -1;   // channel mode in use
        int   m_appliedLag  = 0;    // alignment lag in use
        bool  m_hold = false;       // a mode/lag change waits for the fade
    };
}
