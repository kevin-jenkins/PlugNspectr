/*
  ==============================================================================
    PnsCaptureRing.h  —  the raw audio the views draw and measure from: Post
    and the Pre it is compared with, each as the derived analysis signal plus
    raw L and R, appended by the audio thread and drained by readers.

    This used to be a single latest-block snapshot that the UI polled, which
    silently dropped every block arriving between polls — at a 512-sample
    buffer that is ~68% of the audio, so any view deriving time from it ran
    its timebase ~3x fast, and peak readings missed transients entirely. It
    is a ring the consumers drain, so no audio is lost and the timebase is
    exact at any buffer size.

    A single-producer ring (#139): the audio thread writes, readers copy
    without a lock. A write first raises m_reserve to where it will end, then
    writes, then publishes m_writePos; a reader that finds m_reserve moved
    past what it copied knows which samples may have been overwritten under
    it, and drops them.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "PnsInvalidOutput.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>

namespace pns
{
    class CaptureRing
    {
    public:
        static constexpr int kLen      = 1 << 16;   // 65536 samples ≈ 1.4 s @48k
        // Layout: 0 = derived analysis signal, 1 = raw L, 2 = raw R.
        static constexpr int kChannels = 3;
        static constexpr int kL = 1, kR = 2;

        // kChannels x kLen each, sized once here (a reader may run any time).
        CaptureRing()
        {
            m_pre .setSize (kChannels, kLen);
            m_post.setSize (kChannels, kLen);
            m_pre .clear();
            m_post.clear();
        }

        // The audio thread isn't running here. The ring keeps its old samples
        // (a reader's cursor is clamped to the new positions, so none is read
        // again); a reader copying now sees the epoch move and starts over.
        void reset()
        {
            m_epoch.fetch_add (1);
            m_reserve .store (0);
            m_writePos.store (0);
            m_invalidEnd.store (0);   // a position in the old numbering would hold readings for that long
        }

        // Audio thread: append one block (wraps internally). Pre is zero-filled
        // beyond preN so Pre and Post stay time-aligned when Pre is absent or short.
        void write (const float* postDerived, const float* postL, const float* postR,
                    const float* preDerived,  const float* preL,  const float* preR,
                    int n, int preN)
        {
            if (n <= 0) return;

            // A block larger than the ring would make `rest` exceed it and walk the
            // second copy loop off the end. Unreachable while kAnaBlock (4096) is far
            // below kLen (65536), but the two live in different headers, so
            // fail loudly in debug and clamp in release rather than corrupt the heap.
            jassert (n <= kLen);
            n    = juce::jmin (n, kLen);
            preN = juce::jmin (preN, n);

            const uint64_t w = m_writePos.load (std::memory_order_relaxed);   // only this thread writes it
            m_reserve.store (w + (uint64_t) n, std::memory_order_relaxed);
            std::atomic_thread_fence (std::memory_order_release);   // the reserve is seen before any sample it covers

            const int start = (int) (w % (uint64_t) kLen);
            const int first = juce::jmin (n, kLen - start);
            const int rest  = n - first;

            // src == nullptr writes silence, so a missing Pre still advances the ring and
            // stays time-aligned with Post rather than skewing it. NaN and Inf are
            // written as silence too, so no view draws or sums one (#138); a finite
            // runaway level is drawn as it is, and the views' readings skip it while
            // pluginOutputInvalid().
            auto clean = [] (float x) { return std::isfinite (x) ? x : 0.0f; };
            auto put = [&] (juce::AudioBuffer<float>& ring, int ch, const float* src, int valid)
            {
                float* d = ring.getWritePointer (ch);
                for (int i = 0; i < first; ++i)
                    d[start + i] = (src != nullptr && i < valid) ? clean (src[i]) : 0.0f;
                for (int i = 0; i < rest; ++i)
                    d[i] = (src != nullptr && (first + i) < valid) ? clean (src[first + i]) : 0.0f;
            };

            put (m_post, 0,  postDerived, n);
            put (m_post, kL, postL,       n);
            put (m_post, kR, postR,       n);
            put (m_pre,  0,  preDerived,  preN);
            put (m_pre,  kL, preL,        preN);
            put (m_pre,  kR, preR,        preN);

            // Where the last invalid sample went, before the write position that
            // publishes it (#138).
            int lastBad = -1;
            for (const auto* src : { postDerived, postL, postR })
                if (src != nullptr)
                    for (int i = n - 1; i > lastBad; --i)
                        if (InvalidOutputWatch::invalid (src[i])) { lastBad = i; break; }
            for (const auto* src : { preDerived, preL, preR })
                if (src != nullptr)
                    for (int i = preN - 1; i > lastBad; --i)
                        if (InvalidOutputWatch::invalid (src[i])) { lastBad = i; break; }
            if (lastBad >= 0)
                m_invalidEnd.store (w + (uint64_t) lastBad + 1, std::memory_order_relaxed);

            m_writePos.store (w + (uint64_t) n, std::memory_order_release);
        }

        // Any thread: copies everything written since `readPos` into
        // outPre/outPost (each kChannels x n), advances readPos, returns n.
        // See PlugNspectrPostProcessor::readCaptureSince.
        int read (uint64_t& readPos, juce::AudioBuffer<float>& outPre, juce::AudioBuffer<float>& outPost) const
        {
            // Sized before anything is read, for the most a read can return.
            for (auto* out : { &outPre, &outPost })
                if (out->getNumChannels() != kChannels || out->getNumSamples() < kLen)
                    out->setSize (kChannels, kLen, false, true, false);
            // A read the writer overtook whole tries again; if every try is overtaken,
            // the cursor stays put, so the time it spans isn't lost to a caller that
            // ignores an empty read: the next read reports it.
            for (int t = 0; t < kReadTries; ++t)
                if (const int n = tryRead (readPos, outPre, outPost); n >= 0) return n;
            return 0;
        }

        // The ring position just past the last NaN, Inf or runaway sample
        // written (#138), 0 for none.
        uint64_t invalidEnd() const { return m_invalidEnd.load (std::memory_order_acquire); }

        // Test seam: run between a read's copy and its check for being overtaken.
        void setReadPauseForTest (std::function<void()> f) { m_readPauseForTest = std::move (f); }

    private:
        static constexpr int kReadTries = 4;   // a read overtaken whole tries again this often

        // One attempt at a read: -1 if the writer overtook all of it (readPos
        // untouched), else what read() returns.
        int tryRead (uint64_t& readPos, juce::AudioBuffer<float>& outPre, juce::AudioBuffer<float>& outPost) const
        {
            const uint32_t epoch = m_epoch.load (std::memory_order_acquire);
            const uint64_t w = m_writePos.load (std::memory_order_acquire);
            if (readPos > w) readPos = w;             // ring was reset under us
            // A caller that fell behind gets the newest ring's worth; readPos still
            // ends up at w, so it can see the shortfall as (newReadPos - oldReadPos) - n.
            const uint64_t from = std::max (readPos, w > (uint64_t) kLen ? w - (uint64_t) kLen : 0);
            if (w == from) { readPos = w; return 0; }

            copy (from, (int) (w - from), outPre, outPost);
            if (m_readPauseForTest) m_readPauseForTest();

            // Samples the writer may have reached while we copied: everything a ring
            // behind where it has reserved up to.
            std::atomic_thread_fence (std::memory_order_acquire);
            const uint64_t reserve = m_reserve.load (std::memory_order_relaxed);
            if (m_epoch.load (std::memory_order_relaxed) != epoch)   // reset under us: start over from it
            {
                readPos = m_writePos.load (std::memory_order_acquire);
                return 0;
            }
            const uint64_t safe = reserve > (uint64_t) kLen ? reserve - (uint64_t) kLen : 0;
            const uint64_t dropped = safe > from ? safe - from : 0;
            if (dropped >= w - from) return -1;      // all of it overwritten
            const int n = (int) (w - from - dropped);
            if (dropped > 0)
                for (auto* out : { &outPre, &outPost })
                    for (int ch = 0; ch < kChannels; ++ch)
                        std::memmove (out->getWritePointer (ch), out->getReadPointer (ch) + dropped, (size_t) n * sizeof (float));
            readPos = w;
            return n;
        }

        // The ring from absolute position `from` for n samples (n <= the ring's
        // length), into the start of outPre / outPost.
        void copy (uint64_t from, int n, juce::AudioBuffer<float>& outPre, juce::AudioBuffer<float>& outPost) const
        {
            const int start = (int) (from % (uint64_t) kLen);
            const int first = juce::jmin (n, kLen - start);
            const int rest  = n - first;
            for (int ch = 0; ch < kChannels; ++ch)
            {
                outPost.copyFrom (ch, 0, m_post, ch, start, first);
                outPre .copyFrom (ch, 0, m_pre,  ch, start, first);
                if (rest > 0)
                {
                    outPost.copyFrom (ch, first, m_post, ch, 0, rest);
                    outPre .copyFrom (ch, first, m_pre,  ch, 0, rest);
                }
            }
        }

        juce::AudioBuffer<float> m_pre, m_post;
        std::atomic<uint64_t>    m_invalidEnd { 0 };   // see invalidEnd()
        std::atomic<uint64_t>    m_writePos { 0 };     // monotonic, never wraps: written up to
        std::atomic<uint64_t>    m_reserve  { 0 };     // being written up to
        std::atomic<uint32_t>    m_epoch    { 0 };     // moved by each reset (prepareToPlay)
        std::function<void()>    m_readPauseForTest;
    };
}
