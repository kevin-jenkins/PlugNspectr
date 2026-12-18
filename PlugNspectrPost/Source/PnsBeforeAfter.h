/*
  ==============================================================================
    PnsBeforeAfter.h - hear the plugin bypassed and engaged at the same
    loudness (kevin-jenkins/biltroy-bench-backlog#54), so "louder sounds
    better" stops deciding.

    Two parts, both on the audio thread:
    - The match: the short-term loudness (PnsLoudness.h) of Post's own
      output and of Pre, aligned to it, over the same 3 s. The match is Post
      minus Pre, in dB. It is updated every 100 ms while both are above
      BS.1770's absolute gate, and otherwise held (a pause, a plugin's
      tail, a stale Pre block), or dropped when Post leaves it (see
      measure()). It is only measured on real Pre: a block with stale
      aligned Pre is left out of both meters, so they stay in step.
    - The monitor: Post's output becomes the aligned Pre ("Before") or Post
      ("After"), crossfaded over kFadeMs. With the match on, the louder of
      the two is turned down by the match (never up: nothing new can clip),
      smoothed over kGainMs. Until there is a match, Before is silent rather
      than unmatched, which could be far louder than what was playing.
      Stale Pre plays silence, faded out a fade ahead of it, as the null's
      listen does. Inactive, the output is Post, untouched, once the fades
      have run out.

    No JUCE, no locks, no allocation after prepare(). The owner publishes
    matchDb() for the readout and decides when the monitor may run (never
    in an offline render: a bounce must be the track).
  ==============================================================================
*/
#pragma once

#include "PnsLoudness.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pns
{
namespace beforeafter
{
    constexpr double kFadeMs     = 10.0;   // Before <-> After, and the stale-Pre gate
    constexpr double kGainMs     = 50.0;   // the match gain's smoothing
    constexpr double kMaxMatchDb = 40.0;   // a bigger difference is not matched: Before goes silent
    constexpr double kStoppingDb = 20.0;   // newest 100 ms this far under its 3 s: the music is stopping
    constexpr double kRelaxDbPerSegment = 0.1;   // the music's reference level falls 1 dB a second
    constexpr double kDropDb = 20.0;       // Post this far under what the match says...
    constexpr int    kDropSegments = 2;    // ...on 2 of Pre's loud segments in a row: drop it
}

class BeforeAfter
{
public:
    void prepare (double sampleRate)
    {
        const double sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        m_step = (float) (1000.0 / (beforeafter::kFadeMs * sr));
        m_gainCoef = (float) (1.0 - std::exp (-1000.0 / (beforeafter::kGainMs * sr)));
        m_pre.prepare (sr);
        m_post.prepare (sr);
        reset();
    }

    // Post untouched from the next sample (host bypass, a new rate).
    void reset()
    {
        m_mix = m_gate = 0.0f;
        m_preGain = m_postGain = 1.0f;
    }

    // A new session: the match is measured afresh, and After's gain from the
    // old one doesn't linger (it would glide back to 1 over the first notes).
    // Before's is left to the gate, which closes until a new match forms.
    void forgetMatch()
    {
        m_postGain = 1.0f;
        m_pre.reset();
        m_post.reset();
        m_matchValid = m_hasMatch = false;
        m_matchDb = 0.0f;
        m_seen = m_droppedAt = 0;
        m_dropRun = 0;
        m_preRef = -200.0;
    }

    // Post's own output (before the monitor) and Pre aligned to it. `preReal`
    // false: some of this Pre is stale, and the block is left out. `monoOut`:
    // Post plays one channel, so Pre is heard (and measured) as (L + R) / 2.
    //
    // The match moves only while both sides are playing: the newest 100 ms
    // above the gate and within kStoppingDb of the 3 s window. When the music
    // stops, Pre falls to silence or its noise floor first while a plugin's
    // tail (a reverb, a delay) still sounds in Post, and those last windows
    // would read Post as louder than it is. They are held instead, and so is
    // everything while Pre is more than kStoppingDb under the music the
    // match was made on (its noise floor, a room, under a tail still
    // ringing). That reference relaxes 1 dB a second, so quieter music gets
    // matched again in its turn.
    //
    // While Pre plays on, a Post whose whole window is under the gate, or
    // more than kMaxMatchDb from Pre, is no longer the sound the match was
    // made on (a trim pulled right down, a mute): the match is dropped, and
    // Before goes silent until there is a new one, made on a window wholly
    // after the drop. A sudden drop is caught in a few hundred ms, before
    // the window shows it: Post's newest segment more than kDropDb under
    // what the match says for Pre's, on kDropSegments of Pre's loud segments
    // in a row (its newest 100 ms at or over its 3 s window: the music's
    // main content, about half of steady music). A trim pulled down is low
    // on those too; a gate, an expander or a denoiser is open on them, and
    // only takes the quiet parts (gaps, bleed between hits) far under. The
    // quiet segments leave the count as it is; two in a row keep a limiter
    // flattening one hit from dropping it. Only that direction: Post louder
    // makes Before quieter, never louder, and a tail is Post louder. A
    // dropped match still sets After's gain, so After doesn't jump while
    // Before waits.
    void measure (const float* postL, const float* postR, const float* preL, const float* preR, int n,
                  bool preReal, bool monoOut = false)
    {
        if (! preReal || postL == nullptr || preL == nullptr) return;
        m_post.push (postL, monoOut ? nullptr : postR, n);
        m_pre .push (preL,  preR, n, monoOut);
        if (m_post.segments() == m_seen || ! m_post.ready() || ! m_pre.ready()) return;
        m_seen = m_post.segments();
        const double post = m_post.lufs(), pre = m_pre.lufs();
        const double preNew = m_pre.lastSegmentLufs(), postNew = m_post.lastSegmentLufs();
        auto playing = [] (double window, double newest)
        {
            return window >= loudness::kSilentLufs && newest >= loudness::kSilentLufs
                && newest >= window - beforeafter::kStoppingDb;
        };
        if (pre >= loudness::kSilentLufs && preNew >= pre)
            m_dropRun = postNew - preNew < m_matchDb - beforeafter::kDropDb ? m_dropRun + 1 : 0;
        if (m_matchValid && m_dropRun >= beforeafter::kDropSegments)
        {
            m_matchValid = false;   // Post dropped away from the match: don't play it
            m_droppedAt  = m_seen;  // and make the next one on a window wholly after the drop
            m_dropRun    = 0;
            return;
        }
        m_preRef = std::max (pre, m_preRef - beforeafter::kRelaxDbPerSegment);
        if (! playing (pre, preNew) || pre < m_preRef - beforeafter::kStoppingDb)
            return;   // held: silence, the music stopping, or only Pre's noise floor
        if (post < loudness::kSilentLufs || std::abs (post - pre) > beforeafter::kMaxMatchDb)
        {
            m_matchValid = false;
            return;
        }
        if (! playing (post, postNew)) return;
        if (m_seen < m_droppedAt + (uint64_t) loudness::kSegments) return;
        m_matchDb = (float) (post - pre);
        m_matchValid = m_hasMatch = true;
    }

    // How much louder Post is than Pre (dB); valid once both have been heard
    // for a whole window above the gate.
    bool  matchValid() const { return m_matchValid; }
    // A match the gains use: made since forgetMatch(), valid or dropped.
    // matchDb() is it.
    bool  matchInForce() const { return m_hasMatch; }
    float matchDb()    const { return m_matchDb; }

    // Pre is being heard: a change of what "aligned Pre" means (the lag, the
    // channel) waits for `hold` to fade it out.
    bool preAudible() const { return m_mix > 0.0f && m_gate > 0.0f; }

    // The output, in place: `out` holds Post's output. `preL`/`preR` the
    // aligned Pre; `real` whether each Pre sample is current, `gateOk`
    // whether none within a fade ahead is stale. `hold`: fade Pre out, a
    // change is waiting for it. Matched, Before stays silent until there is
    // a match: unmatched, it could be far louder than what was playing.
    void process (float* const* out, int numOut, const float* preL, const float* preR,
                  const uint8_t* real, const uint8_t* gateOk, int n, bool active, bool before, bool match,
                  bool hold = false)
    {
        const float mixTo = active && before ? 1.0f : 0.0f;
        const bool  gateShut = hold || (match && ! m_matchValid);
        float preTo = 1.0f, postTo = 1.0f;
        if (active && match && m_hasMatch)   // a dropped match still sets the gains: only Before's gate shuts
        {
            if (m_matchDb > 0.0f) postTo = std::pow (10.0f, -m_matchDb / 20.0f);
            else                  preTo  = std::pow (10.0f,  m_matchDb / 20.0f);
        }
        if (idle (mixTo, preTo, postTo) || out == nullptr || numOut <= 0) return;

        auto toward = [this] (float v, float to) { return v + std::clamp (to - v, -m_step, m_step); };
        for (int i = 0; i < n; ++i)
        {
            // A side that isn't heard yet takes its gain at once: gliding
            // there over kGainMs as it fades in would play it unmatched.
            if (m_mix * m_gate <= 0.0f) m_preGain = preTo;
            else                        m_preGain += m_gainCoef * (preTo - m_preGain);
            if (m_mix >= 1.0f)          m_postGain = postTo;
            else                        m_postGain += m_gainCoef * (postTo - m_postGain);
            m_mix  = toward (m_mix, mixTo);
            m_gate = (real != nullptr && real[i]) ? toward (m_gate, gateOk[i] && ! gateShut ? 1.0f : 0.0f) : 0.0f;
            const float l = preL != nullptr ? preL[i] : 0.0f;
            const float r = preR != nullptr ? preR[i] : l;
            for (int c = 0; c < numOut; ++c)
            {
                const float pre  = (numOut == 1 ? 0.5f * (l + r) : (c % 2 == 0 ? l : r)) * m_preGain * m_gate;
                const float post = out[c][i] * m_postGain;
                const float y    = post + m_mix * (pre - post);
                out[c][i] = std::isfinite (y) ? y : 0.0f;
            }
        }
    }

    // Test seams: where the fades stand.
    float mixForTest()      const { return m_mix; }
    float postGainForTest() const { return m_postGain; }
    float preGainForTest()  const { return m_preGain; }

private:
    // Nothing to do: Post plays untouched (the gains snap the last hair to 1).
    bool idle (float mixTo, float preTo, float postTo)
    {
        if (mixTo > 0.0f || m_mix > 0.0f || preTo != 1.0f || postTo != 1.0f) return false;
        if (std::abs (m_postGain - 1.0f) > 1.0e-4f || std::abs (m_preGain - 1.0f) > 1.0e-4f) return false;
        m_preGain = m_postGain = 1.0f;
        m_gate = 0.0f;
        return true;
    }

    ShortTermLoudness m_pre, m_post;
    float m_step = 0.0f, m_gainCoef = 1.0f;
    float m_mix = 0.0f, m_gate = 0.0f, m_preGain = 1.0f, m_postGain = 1.0f;
    float m_matchDb = 0.0f;
    bool  m_matchValid = false;
    bool  m_hasMatch = false;     // a match was made since forgetMatch(), dropped or not
    uint64_t m_seen = 0, m_droppedAt = 0;
    int      m_dropRun = 0;   // segments in a row of Pre playing with Post dropped away
    double   m_preRef = -200.0;   // Pre's loudness while the music played, LUFS
};
} // namespace pns
