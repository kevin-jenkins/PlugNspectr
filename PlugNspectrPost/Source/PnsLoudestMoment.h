/*
  ==============================================================================
    PnsLoudestMoment.h
    The Waveform tab's moment (kevin-jenkins/biltroy-bench-backlog#103): the
    loudest sample of Post over the last kLookBackSeconds, with the longest
    window round it held, Pre read the plugin's delay earlier. Holding the
    longest window means every shorter one is a slice of the same moment,
    and a new one never needs the ring.

    tick() looks again at most every kRefreshMs of the caller's clock, once
    the plugin's delay is known. A plugin that silences a loud input (a
    closed gate, a mute) shows Pre's loudest moment instead, delay known or
    not: with no output there is no delay to find. Otherwise silence keeps
    the last moment.

    The curve (#68) needs the delay confirmed (`locked`), and pairs only audio
    heard since: a kept delay can be a swapped plugin's, audio from before a
    relock had the old one, and a stall's silence pairs with nothing.

    Message thread only. The clock is the caller's, in ms.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include "PnsAnalysis.h"
#include "PnsInvalidOutput.h"
#include "PnsLag.h"
#include "PnsMomentRing.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace pns
{

class LoudestMoment
{
public:
    using Channel = MomentRing::Channel;
    static constexpr double kLookBackSeconds = 2.0;   // the loudest moment is looked for this far back
    static constexpr double kMaxLagSeconds = analysis::kMaxLagMs / 1000.0;   // the LagTracker's longest delay
    static constexpr double kRefreshMs = 250.0;       // how often the look-back is scanned
    static constexpr float  kSilentPeak = 0.002f;     // a peak at or under this (about -54 dBFS) is silence
    static constexpr float  kLoudInputPeak = 0.02f;   // an input this loud (-34 dBFS) silenced is worth showing

    // longestWindowMs: the moment held; windowMs: the slice of it on show.
    LoudestMoment (int longestWindowMs, int windowMs) : m_longestMs (longestWindowMs), m_windowMs (windowMs) {}

    //==========================================================================
    // Input

    // A new rate starts the ring again and drops the moment: one at another
    // rate would be cut and labelled wrong. True when it did.
    bool setSampleRate (double sr)
    {
        if (! (sr > 0.0 && sr != m_rate)) return false;
        reset (sr);
        return true;
    }

    // n samples of each channel (a null channel: silence), `elapsed` samples
    // since the last push (n, plus any lost to a stall, put in as silence so
    // Pre and Post stay in step). A runaway level from the plugin is kept as
    // silence: the window would centre on it and diagnose clipping that
    // isn't there (#138).
    void push (const std::array<const float*, MomentRing::kChannels>& src, int n, uint64_t elapsed)
    {
        if (m_ring.length() == 0 || n <= 0) return;
        if (elapsed > (uint64_t) n) m_ring.pushGap (elapsed - (uint64_t) n);
        auto keep = [] (const float* p, int i) { return p != nullptr && ! InvalidOutputWatch::invalid (p[i]) ? p[i] : 0.0f; };
        for (int i = 0; i < n; ++i)
        {
            MomentRing::Frame f;
            for (size_t c = 0; c < f.size(); ++c) f[c] = keep (src[c], i);
            m_ring.push (f);
        }
    }

    // Post-vs-Pre delay. Until it is known (`aligned`: locked, or a kept one
    // being confirmed), no moment is taken from the output: an unaligned Pre
    // reads as a change of shape. Found or confirmed, the next tick looks
    // again rather than wait a refresh. True when a delay other than the
    // last confirmed one is confirmed.
    bool setLag (int lag, bool aligned, bool locked)
    {
        if (aligned && ! m_aligned) m_lastScanMs = kNeverMs;
        m_lag = juce::jmax (0, lag);
        m_aligned = aligned;
        bool newDelay = false;
        if (locked && (! m_locked || m_lag != m_lockedLag))
        {
            newDelay = m_lag != m_lockedLag;
            m_lockedSince = m_ring.written();
            m_lockedLag = m_lag;
            m_lastScanMs = kNeverMs;
        }
        m_locked = locked;
        return newDelay;
    }

    void rescanNow() noexcept { m_lastScanMs = kNeverMs; }

    // The slice on show changes: its shapes are measured again.
    void setWindowMs (int ms)
    {
        m_windowMs = ms;
        if (m_hasMoment) measureShown();
    }

    // rawOutputDb: the plugin's output over every channel this tick, so an
    // empty analysis channel (Side of mono, a hard pan) isn't taken for a
    // silenced output. Frozen, the moment stays. forCurve: the curve's
    // moment, heard since the lock and past any gap. True when a new moment
    // is held.
    bool tick (double nowMs, float rawOutputDb, bool frozen, bool forCurve)
    {
        if (m_ring.available() == 0) return false;
        if (rawOutputDb > juce::Decibels::gainToDecibels (kSilentPeak)) m_rawLoudMs = nowMs;
        if (frozen && m_hasMoment) return false;
        if (nowMs - m_lastScanMs < kRefreshMs) return false;
        m_lastScanMs = nowMs;
        return scan (nowMs, forCurve);
    }

    // A held moment without audio, Pre then Post, both channels alike and
    // lined up for the curve: all of it is the window.
    void setMomentForTest (const std::vector<float>& pre, const std::vector<float>& post)
    {
        const size_t n = std::min (pre.size(), post.size());
        auto& hp = m_held[Channel::kPre];
        auto& hq = m_held[Channel::kPost];
        hp.assign (pre.begin(),  pre.begin()  + (std::ptrdiff_t) n);
        hq.assign (post.begin(), post.begin() + (std::ptrdiff_t) n);
        m_held[Channel::kPreL] = m_held[Channel::kPreR] = hp;
        m_held[Channel::kPostL] = m_held[Channel::kPostR] = hq;
        m_rate = 0.0;   // no ring: the moment given is the window
        m_heldAt = m_ring.written();
        m_hasMoment = n > 1;
        m_heldForCurve = true;
        m_heldLag = m_lag;
        if (m_hasMoment) measureShown();
    }

    //==========================================================================
    // Output

    bool     hasMoment() const noexcept  { return m_hasMoment; }
    bool     hasAudio() const noexcept   { return m_ring.available() > 0; }
    bool     aligned() const noexcept    { return m_aligned; }
    bool     locked() const noexcept     { return m_locked; }
    double   sampleRate() const noexcept { return m_rate; }
    int      windowMs() const noexcept   { return m_windowMs; }
    const std::vector<float>& held (Channel c) const noexcept { return m_held[(size_t) c]; }
    uint64_t heldAt() const noexcept     { return m_heldAt; }
    // The held moment can be paired: locked, all of it heard since, no gap.
    bool     heldForCurve() const noexcept { return m_heldForCurve; }
    int      heldLag() const noexcept    { return m_heldLag; }   // the delay it was paired by

    // The window on show within the held moment.
    int shownCount() const
    {
        const int n = (int) m_held[Channel::kPost].size();
        if (m_rate <= 0.0) return n;   // a test's moment: all of it is the window
        return juce::jlimit (0, n, (int) std::lround (m_rate * m_windowMs / 1000.0));
    }
    int shownFirst() const { return ((int) m_held[Channel::kPost].size() - shownCount()) / 2; }
    const analysis::Shape& shapePre() const noexcept  { return m_shapePre; }
    const analysis::Shape& shapePost() const noexcept { return m_shapePost; }

    // The moment on show: a loud Pre, Post under the silence level.
    bool outputSilent() const
    {
        return m_hasMoment && m_shapePost.peak <= kSilentPeak && m_shapePre.peak >= kLoudInputPeak;
    }

    // The moment is older than the look-back: the audio since has been quiet.
    bool isHeldFromEarlier (bool frozen) const
    {
        return m_hasMoment && m_rate > 0.0 && ! frozen
            && m_ring.written() - m_heldAt > (uint64_t) (m_rate * kLookBackSeconds);
    }

private:
    MomentRing m_ring;
    double     m_rate = 0.0;
    int        m_longestMs, m_windowMs;

    std::array<std::vector<float>, MomentRing::kChannels> m_held;
    uint64_t m_heldAt = 0;        // the peak's index in the ring's count
    bool     m_hasMoment = false;
    bool     m_heldForCurve = false;
    int      m_heldLag = 0;
    analysis::Shape m_shapePre, m_shapePost;   // of the window on show

    // Never looked: the first tick looks, whatever the clock reads.
    static constexpr double kNeverMs = -std::numeric_limits<double>::infinity();
    double   m_lastScanMs = kNeverMs;
    double   m_rawLoudMs = -1.0e9;   // when the raw output was last heard
    int      m_lag = 0;
    bool     m_aligned = false;
    bool     m_locked = false;       // the delay is confirmed
    int      m_lockedLag = 0;        // the delay it confirmed
    uint64_t m_lockedSince = 0;      // the ring's count when it did

    // The ring holds the look-back, plus the longest window, plus the longest lag.
    void reset (double sr)
    {
        m_rate = sr;
        m_ring.reset ((int) std::ceil (sr * (kLookBackSeconds + m_longestMs / 1000.0 + kMaxLagSeconds)) + 1024);
        m_hasMoment = false;
        for (auto& h : m_held) h.clear();
        m_lockedSince = 0;
        m_heldForCurve = false;
    }

    uint64_t curveFrom() const noexcept { return std::max (m_lockedSince, m_ring.gapEnd()); }
    // The raw output's level is one block's: a tick that heard it holds it for the look-back.
    bool rawOutputSilent (double nowMs) const { return nowMs - m_rawLoudMs > kLookBackSeconds * 1000.0; }

    // Post's loudest sample of the look-back, or Pre's when a loud input is
    // silenced; held once the delay is known, or at once for a silenced output.
    bool scan (double nowMs, bool forCurve)
    {
        const double sr = m_rate;
        const int count = (int) std::lround (sr * m_longestMs / 1000.0);
        const int before = count / 2, after = count - before;
        const int lag = m_aligned ? juce::jmin (m_lag, (int) (sr * kMaxLagSeconds)) : 0;

        // A peak needs a whole window round it, and Pre's copy of it in the ring.
        if (m_ring.written() < (uint64_t) after) return false;
        const uint64_t back = (uint64_t) (sr * kLookBackSeconds);
        uint64_t lo = m_ring.oldest() + (uint64_t) before + (uint64_t) lag;
        if (m_ring.written() > back) lo = std::max (lo, m_ring.written() - back);
        if (forCurve && m_locked)
            lo = std::max (lo, curveFrom() + (uint64_t) before + (uint64_t) lag);
        const uint64_t hi = m_ring.written() - (uint64_t) after;   // the last index with a whole window after it
        if (lo > hi) return false;

        auto peak = m_ring.loudest (Channel::kPost, lo, hi, 0);
        bool fromInput = false;
        if (peak.level <= kSilentPeak && rawOutputSilent (nowMs))
        {
            const auto in = m_ring.loudest (Channel::kPre, lo, hi, lag);
            if (in.level >= kLoudInputPeak) { peak = in; fromInput = true; }
        }
        if (peak.level <= kSilentPeak) return false;
        if (! m_aligned && ! fromInput)   // the output has audio: wait for its delay
        {
            if (outputSilent()) m_hasMoment = false;   // the silent moment no longer says what plays
            return false;
        }
        m_lag = lag;
        hold (peak.at, count);
        return true;
    }

    // Hold the longest window round Post's sample at peakAt, Pre read m_lag earlier.
    void hold (uint64_t peakAt, int count)
    {
        for (auto& h : m_held) h.resize ((size_t) count);
        const uint64_t first = peakAt - (uint64_t) (count / 2);
        for (int s = 0; s < count; ++s)
        {
            const uint64_t post = first + (uint64_t) s, pre = post - (uint64_t) m_lag;
            for (int c = 0; c < MomentRing::kChannels; ++c)
                m_held[(size_t) c][(size_t) s] = m_ring.at (c, MomentRing::preSide (c) ? pre : post);
        }
        m_heldAt = peakAt;
        m_hasMoment = true;
        m_heldForCurve = m_locked && first >= curveFrom() + (uint64_t) m_lag;
        m_heldLag = m_lag;
        measureShown();
    }

    void measureShown()
    {
        const int n = shownCount(), first = shownFirst();
        m_shapePre  = analysis::measureShape (m_held[Channel::kPre] .data() + first, n);
        m_shapePost = analysis::measureShape (m_held[Channel::kPost].data() + first, n);
    }
};

} // namespace pns
