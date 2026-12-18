/*
  ==============================================================================
    PnsAlignRing.h  —  Pre delayed by the plugin's latency, for the
    measurement engines: the derived analysis signal and raw L and R, with a
    record of which positions are not real, current Pre.

    The ring runs on Post's clock: it is written every block, Pre or not
    (zero-filled when absent), so the delay holds. Audio thread only, apart
    from construction and reset().
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace pns
{
    class AlignRing
    {
    public:
        static constexpr int kLen      = 1 << 16;   // 341 ms at 192 kHz
        static constexpr int kMaxBlock = 4096;      // the most one write() takes
        static constexpr int kMaxLag   = kLen - kMaxBlock - 1;

        // Off the audio thread: silence, and nothing real yet.
        void reset()
        {
            std::fill (m_ring.begin(),  m_ring.end(),  0.0f);
            std::fill (m_ringL.begin(), m_ringL.end(), 0.0f);
            std::fill (m_ringR.begin(), m_ringR.end(), 0.0f);
            m_write = 0;
            m_staleCount = 0;   // positions below 0 are stale by rule
        }

        // One block on Post's clock: numSmp samples, of which the first preSmp
        // are Pre's (the rest zero-filled). mode: the analysis channel the
        // derived signal is in; afterGap: Pre lost blocks before this one.
        // Writes the block numSmp samples `lag` behind into aligned, alignedL
        // and alignedR.
        void write (int mode, bool afterGap,
                    const float* pre, const float* preL, const float* preR, int preSmp, int numSmp, int lag,
                    float* aligned, float* alignedL, float* alignedR)
        {
            // Track which ring samples are not real, current Pre, for the null.
            const int64_t w = (int64_t) m_write;
            if (mode != m_mode)
            {
                markStale (w - kLen, w - 1);   // everything already in the ring
                m_mode = mode;
            }
            if (afterGap)
                markStale (w, w + numSmp - 1);          // Pre lost blocks: this one follows a gap
            else if (preSmp < numSmp)
                markStale (w + preSmp, w + numSmp - 1); // only the missing tail
            constexpr int mask = kLen - 1;
            for (int i = 0; i < numSmp; ++i)
                m_ring[(size_t) ((m_write + (uint64_t) i) & mask)] = (i < preSmp) ? pre[(size_t) i] : 0.0f;
            for (int i = 0; i < numSmp; ++i)
                aligned[(size_t) i] = m_ring[(size_t) ((m_write + (uint64_t) i - (uint64_t) lag) & mask)];
            // Raw L and R too, for the two-curve EQ measurement.
            for (int i = 0; i < numSmp; ++i)
            {
                const size_t wi = (size_t) ((m_write + (uint64_t) i) & mask);
                m_ringL[wi] = (i < preSmp) ? preL[i] : 0.0f;
                m_ringR[wi] = (i < preSmp) ? preR[i] : 0.0f;
            }
            for (int i = 0; i < numSmp; ++i)
            {
                const size_t r = (size_t) ((m_write + (uint64_t) i - (uint64_t) lag) & mask);
                alignedL[(size_t) i] = m_ringL[r];
                alignedR[(size_t) i] = m_ringR[r];
            }
            m_write += (uint64_t) numSmp;
            // A stale range goes only once no allowed lag can read it: a later, larger
            // lag reads back over positions the current one has passed. Every block,
            // so the list never fills (a full list stretches its last range over
            // everything since: real Pre read as stale).
            dropStaleBefore ((int64_t) (m_write - (uint64_t) numSmp) - kMaxLag);
        }

        // Where the last block's aligned Pre starts on the ring's timeline.
        int64_t firstAligned (int numSmp, int lag) const noexcept
        {
            return (int64_t) (m_write - (uint64_t) numSmp) - lag;
        }

        bool staleWithin (int64_t from, int64_t until) const noexcept
        {
            if (from < 0) return true;
            for (int k = 0; k < m_staleCount; ++k)
                if (m_stale[(size_t) k].from <= until && m_stale[(size_t) k].until >= from)
                    return true;
            return false;
        }
        bool isStale (int64_t pos) const noexcept { return staleWithin (pos, pos); }

        // Per sample of the last block's aligned Pre: is it real, and is there
        // stale Pre within `fade` samples ahead (as far as the ring has been
        // written: `lag` samples past the read position)? True if every sample
        // is real.
        bool realFlags (int numSmp, int lag, int64_t fade, uint8_t* real, uint8_t* gateOk) const noexcept
        {
            const int64_t first = firstAligned (numSmp, lag);
            bool allReal = true;
            for (int i = 0; i < numSmp; ++i)
            {
                const int64_t p = first + i;
                real[i]   = isStale (p) ? 0 : 1;
                gateOk[i] = staleWithin (p, p + fade) ? 0 : 1;
                allReal &= real[i] != 0;
            }
            return allReal;
        }

    private:
        void markStale (int64_t from, int64_t until) noexcept
        {
            if (until < from) return;
            if (m_staleCount > 0 && from <= m_stale[(size_t) m_staleCount - 1].until + 1)
            {
                auto& last = m_stale[(size_t) m_staleCount - 1];
                last.from  = juce::jmin (last.from, from);
                last.until = juce::jmax (last.until, until);
                return;
            }
            if (m_staleCount == kMaxStaleRanges)
            {
                m_stale[(size_t) m_staleCount - 1].until = until;   // covers more, never less
                return;
            }
            m_stale[(size_t) m_staleCount++] = { from, until };
        }

        void dropStaleBefore (int64_t pos) noexcept
        {
            int k = 0;
            while (k < m_staleCount && m_stale[(size_t) k].until < pos) ++k;
            if (k == 0) return;
            std::copy (m_stale.begin() + k, m_stale.begin() + m_staleCount, m_stale.begin());
            m_staleCount -= k;
        }

        // On the heap: the processor is already large, and tests and the
        // harness hold one on the stack.
        std::vector<float> m_ring  = std::vector<float> ((size_t) kLen, 0.0f);
        std::vector<float> m_ringL = std::vector<float> ((size_t) kLen, 0.0f);
        std::vector<float> m_ringR = std::vector<float> ((size_t) kLen, 0.0f);
        uint64_t           m_write = 0;
        int                m_mode = -1;   // the channel last written; kept across reset()

        // Ranges of ring positions (the m_write timeline) that are not real,
        // current Pre: zero-filled for a missed Pre block, or written under
        // another channel mode. Positions below 0 (before the first write since
        // reset) are never real. Kept as ranges, not a high-water mark, so the
        // real Pre still in the ring ahead of a gap stays real, and the listen
        // gate can see a gap coming `lag` samples before it plays. Few at once
        // (a range is dropped once no allowed lag can read it, about 1.3 s at
        // 48 kHz, since a lag increase reads back); when full, the last one
        // grows to cover the new one, which only marks more as stale.
        struct StaleRange { int64_t from, until; };
        static constexpr int kMaxStaleRanges = 8;
        std::array<StaleRange, kMaxStaleRanges> m_stale {};
        int                                     m_staleCount = 0;
    };
}
