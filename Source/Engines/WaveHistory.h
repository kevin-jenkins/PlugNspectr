/*
  ==============================================================================
    WaveHistory.h
    The Dynamics tab's audio history: the last kLen samples of Pre and Post,
    and the per-column min/max envelope the waveform is drawn from.

    Every reader indexes the ring by absolute sample (a % kLen), so the
    writer does too. Audio lost to a stall is blanked at its true position
    rather than the survivors packed in early; otherwise the write position
    and the absolute clock drift apart for good and every later read mixes
    eras.

    Columns are anchored to absolute positions: column bin k always covers
    the same audio [k*binSamples, (k+1)*binSamples), so a chunk keeps a
    stable height instead of breathing as the window scrolls. Smooth scroll
    comes from scrollFrac, the newest bin's fill.

    So a whole bin, once in the ring, never changes until the ring writes
    over it (or the history is cleared): its column is kept, and each call
    scans only the bins that are new or not whole: the newest, and
    with Pre read a delay back, the oldest whose Pre the ring is writing
    over (about the delay's worth). Up to 576k samples a frame before.

    Message thread only.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include "Dsp/InvalidOutput.h"
#include <array>
#include <vector>

namespace scope
{

// Per-column waveform envelope, in amplitude. Newest column on the right.
struct WaveEnvelope
{
    static constexpr int kCols = 120;
    std::array<float, kCols> preTop {}, preBot {}, postTop {}, postBot {};
    int   colsValid  = 0;      // columns with data (0 = none yet)
    float scrollFrac = 0.0f;   // 0..1 fill of the newest bin

    void clear()
    {
        preTop.fill (0.0f);  preBot.fill (0.0f);
        postTop.fill (0.0f); postBot.fill (0.0f);
        colsValid  = 0;
        scrollFrac = 0.0f;
    }
};

class WaveHistory
{
public:
    static constexpr int kLen = 576000;   // about 12 s at 48 kHz

    // n new samples of Pre and Post (null: silence), `elapsed` samples since
    // the last push (n, plus any lost to a stall). A runaway level from the
    // plugin is kept as silence, so it neither draws nor sets the scale.
    void push (const float* pre, const float* post, int n, uint64_t elapsed)
    {
        if (n <= 0) return;
        const juce::int64 lost = juce::jmax ((juce::int64) 0, (juce::int64) elapsed - n);
        for (juce::int64 g = 0, ng = juce::jmin (lost, (juce::int64) kLen); g < ng; ++g)
        {
            const auto idx = (size_t) ((m_total + lost - ng + g) % kLen);
            m_pre[idx] = m_post[idx] = 0.0f;
        }
        m_total += lost;

        const int skip = juce::jmax (0, n - kLen);   // only the newest ring-full survives
        auto keep = [] (float x) { return InvalidOutputWatch::invalid (x) ? 0.0f : x; };
        for (int i = skip; i < n; ++i)
        {
            const auto idx = (size_t) ((m_total + i) % kLen);
            m_post[idx] = post ? keep (post[i]) : 0.0f;
            m_pre [idx] = pre  ? keep (pre[i])  : 0.0f;
        }
        m_total  += n;
        m_stored  = (int) juce::jmin ((juce::int64) kLen, (juce::int64) m_stored + lost + n);
    }

    void clear()
    {
        m_pre.fill (0.0f);
        m_post.fill (0.0f);
        m_stored = 0;
        m_total  = 0;
        forgetColumns();
    }

    juce::int64 total() const noexcept { return m_total; }
    int stored() const noexcept { return m_stored; }

    // The envelope of the last displaySamples, Pre read `lag` samples back,
    // into env. Returns the loudest sample over it, Pre or Post.
    float envelope (int displaySamples, int lag, WaveEnvelope& env) const
    {
        return columns (displaySamples, lag, env, true);
    }

    // Test seams: the same, scanning every bin; and how many samples the
    // last call scanned.
    float envelopeScanningAllForTest (int displaySamples, int lag, WaveEnvelope& env) const
    {
        return columns (displaySamples, lag, env, false);
    }
    juce::int64 scannedForTest() const noexcept { return m_scanned; }

private:
    // A whole bin's column, kept: its min and max, Pre and Post.
    struct Column
    {
        juce::int64 bin = -1;   // -1: none
        float preMin = 0.0f, preMax = 0.0f, postMin = 0.0f, postMax = 0.0f;
    };
    static constexpr int kKept = WaveEnvelope::kCols + 1;   // the window's bins, by bin % kKept

    void forgetColumns() const
    {
        for (auto& c : m_kept) c.bin = -1;
    }

    float columns (int displaySamples, int lag, WaveEnvelope& env, bool useKept) const
    {
        constexpr int kCols = WaveEnvelope::kCols;
        const int         binSamples  = juce::jmax (1, displaySamples / kCols);
        const juce::int64 total       = m_total;
        const juce::int64 oldestAvail = total - juce::jmin ((juce::int64) m_stored, (juce::int64) kLen);
        const juce::int64 curBin      = total / binSamples;   // rightmost (partial) bin
        // The ring holds [total - kLen, total): a slot is written again only
        // past that. Kept columns are for one bin width and one lag.
        const juce::int64 ringStart   = total - kLen;
        if (binSamples != m_keptBinSamples || lag != m_keptLag)
        {
            forgetColumns();
            m_keptBinSamples = binSamples;
            m_keptLag        = lag;
        }
        m_scanned = 0;

        env.scrollFrac = (float) ((double) (total % binSamples) / (double) binSamples);

        float winPeak = 0.0f;
        bool  anyData = false;
        for (int col = 0; col < kCols; ++col)
        {
            const juce::int64 binIndex = curBin - (juce::int64) (kCols - 1) + col;
            float preMin = 0.0f, preMax = 0.0f, postMin = 0.0f, postMax = 0.0f;
            if (binIndex >= 0)
            {
                const juce::int64 b0 = binIndex * (juce::int64) binSamples, b1 = b0 + binSamples;
                const juce::int64 a0 = juce::jmax (b0, oldestAvail);
                const juce::int64 a1 = juce::jmin (b1, total);
                // Whole, and its Pre and Post not yet written over: it reads
                // the same until the ring reaches it. (Stored is total, up to
                // a ring-full, so all of it is stored too.)
                const bool keepable = useKept && b1 <= total && b0 - lag >= ringStart;
                auto& kept = m_kept[(size_t) (binIndex % kKept)];
                if (keepable && kept.bin == binIndex)
                {
                    preMin = kept.preMin; preMax = kept.preMax; postMin = kept.postMin; postMax = kept.postMax;
                    anyData = true;
                }
                else
                {
                    // Contiguous ranges: one modulo to seed each ring index, then
                    // increment-with-wrap in the hot loops. Pre, the delay back,
                    // from before the oldest audio held is silence: its slots
                    // hold the newest audio by now.
                    int idx = (int) (a0 % kLen);
                    for (juce::int64 a = a0; a < a1; ++a)
                    {
                        const float qs = m_post[(size_t) idx];
                        if (qs < postMin) postMin = qs;
                        if (qs > postMax) postMax = qs;
                        if (++idx == kLen) idx = 0;
                    }
                    const juce::int64 p0 = juce::jmax (a0, oldestAvail + lag);
                    int preIdx = (int) (((p0 - lag) % kLen + kLen) % kLen);
                    for (juce::int64 a = p0; a < a1; ++a)
                    {
                        const float ps = m_pre[(size_t) preIdx];
                        if (ps < preMin) preMin = ps;
                        if (ps > preMax) preMax = ps;
                        if (++preIdx == kLen) preIdx = 0;
                    }
                    m_scanned += juce::jmax ((juce::int64) 0, a1 - a0);
                    if (a1 > a0) anyData = true;
                    if (keepable) kept = { binIndex, preMin, preMax, postMin, postMax };
                }
            }
            winPeak = juce::jmax (winPeak, preMax, -preMin);
            winPeak = juce::jmax (winPeak, postMax, -postMin);
            env.preTop [(size_t) col] = preMax;  env.preBot [(size_t) col] = preMin;
            env.postTop[(size_t) col] = postMax; env.postBot[(size_t) col] = postMin;
        }
        if (anyData) env.colsValid = kCols;
        return winPeak;
    }

public:
    // The newest len samples of Post, and of Pre read `lag` back, when the
    // ring holds them all.
    bool alignedCopy (int len, int lag, std::vector<float>& pre, std::vector<float>& post) const
    {
        if (len <= 0 || (juce::int64) m_stored < (juce::int64) len + lag) return false;
        pre .resize ((size_t) len);
        post.resize ((size_t) len);
        const juce::int64 start = m_total - len;
        for (int i = 0; i < len; ++i)
        {
            post[(size_t) i] = m_post[(size_t) ((start + i) % kLen)];
            pre [(size_t) i] = m_pre [(size_t) ((start + i - lag) % kLen)];
        }
        return true;
    }

private:
    std::array<float, kLen> m_pre {}, m_post {};
    int         m_stored = 0;
    juce::int64 m_total  = 0;   // monotonic; anchors the absolute bins

    // The kept columns (a cache: the calls that read them are const).
    mutable std::array<Column, kKept> m_kept {};
    mutable int         m_keptBinSamples = 0, m_keptLag = 0;
    mutable juce::int64 m_scanned = 0;
};

} // namespace scope
