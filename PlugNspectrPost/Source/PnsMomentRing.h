/*
  ==============================================================================
    PnsMomentRing.h
    The Waveform tab's history (kevin-jenkins/biltroy-bench-backlog#103): every
    captured sample of the analysed Pre and Post, and of the four raw
    channels the curve pairs (#68), in a ring counted from its last reset.

    A sample's index is its place in that count, so a moment keeps its name
    while the ring moves on. Silence put in for audio lost to a stall marks
    where the last gap ended: nothing is paired across it.

    Message thread only.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pns
{

class MomentRing
{
public:
    // The analysed pair, then the raw channels: Pre L, Pre R, Post L, Post R.
    enum Channel { kPre, kPost, kPreL, kPreR, kPostL, kPostR, kChannels };
    using Frame = std::array<float, kChannels>;
    // Pre's channels are read the plugin's delay earlier than Post's.
    static constexpr bool preSide (int c) noexcept { return c == kPre || c == kPreL || c == kPreR; }

    struct Peak { uint64_t at = 0; float level = -1.0f; };

    // Empty, `samples` long, the count from zero.
    void reset (int samples)
    {
        m_len = samples;
        for (auto& c : m_ring) c.assign ((size_t) m_len, 0.0f);
        m_write = 0;
        m_avail = 0;
        m_total = 0;
        m_gapEnd = 0;
    }

    void push (const Frame& f)
    {
        for (int c = 0; c < kChannels; ++c) m_ring[(size_t) c][(size_t) m_write] = f[(size_t) c];
        if (++m_write == m_len) m_write = 0;
        if (m_avail < m_len) ++m_avail;
        ++m_total;
    }

    // Silence for audio lost to a stall, a ring's length at most.
    void pushGap (uint64_t samples)
    {
        for (uint64_t k = 0, gap = juce::jmin<uint64_t> (samples, (uint64_t) m_len); k < gap; ++k)
        {
            push ({});
            m_gapEnd = m_total;   // the curve pairs nothing across the silence put in
        }
    }

    int      length() const noexcept    { return m_len; }
    int      available() const noexcept { return m_avail; }
    uint64_t written() const noexcept   { return m_total; }
    uint64_t oldest() const noexcept    { return m_total - (uint64_t) m_avail; }
    uint64_t gapEnd() const noexcept    { return m_gapEnd; }   // just past the last gap's silence

    // The sample at idx, in [oldest(), written()).
    float at (int channel, uint64_t idx) const { return m_ring[(size_t) channel][(size_t) pos (idx)]; }

    // The loudest sample of a channel over indices lo..hi, read `offset`
    // earlier (Pre: the plugin's delay).
    Peak loudest (int channel, uint64_t lo, uint64_t hi, int offset) const
    {
        const auto& ring = m_ring[(size_t) channel];
        Peak peak { lo, -1.0f };
        int p = pos (lo - (uint64_t) offset);
        for (uint64_t i = lo; i <= hi; ++i)
        {
            const float v = std::abs (ring[(size_t) p]);
            if (v > peak.level) peak = { i, v };
            if (++p == m_len) p = 0;
        }
        return peak;
    }

private:
    std::array<std::vector<float>, kChannels> m_ring;
    int      m_len   = 0;
    int      m_write = 0;
    int      m_avail = 0;
    uint64_t m_total = 0;
    uint64_t m_gapEnd = 0;

    int pos (uint64_t idx) const
    {
        const int back = (int) (m_total - idx);   // 1 .. m_avail
        const int p    = m_write - back;
        return p < 0 ? p + m_len : p;
    }
};

} // namespace pns
