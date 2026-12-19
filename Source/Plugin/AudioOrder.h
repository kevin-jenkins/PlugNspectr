/*
  ==============================================================================
    AudioOrder.h  -  Biltroy Scope: which of two Scopes is later in the chain,
    from their audio.

    A host that compensates plugin delay hands a later insert the timeline
    position of the audio it receives (Cubase), so with more than a block of
    latency between the Scopes no two timelines pair (ScopeRole.h). The audio
    still says it: the downstream Scope's input is the upstream one's,
    delayed by the plugin's latency.

    Each Scope, whatever its role, writes its input's energy envelope
    (kBinSeconds bins, in dB) into its slot, with how many samples it has
    processed. Its own counter places its bins; the partner's counter, read
    at the start of each block, says how the two counters line up. Call
    order can't say whether the partner already ran this cycle, so that is
    known to within a block either way: the midpoint is within half the
    largest block seen. A Scope the host doesn't call for a while (Cubase
    suspends a plugin whose input is silent) falls behind on its counter,
    so only history since the last forward jump in its timeline counts, and
    only while playing. About twice a second a Scope matches kWindowBins of
    its envelope against the partner's (Pearson) over lags up to
    kMaxLagSeconds past that uncertainty. A partner whose audio arrives later
    is downstream: this Scope leans Pre; earlier, Post.

    No lean at all (never a guess) when:
      - either envelope is flat (silence, a steady tone);
      - the best match is weak, or not a sharp peak, or on the range's edge;
      - the best lag is within the alignment's uncertainty of 0: the sign
        could be the alignment's, not the audio's;
      - another match anywhere comes close (periodic material: the audio
        repeats, so it is as late one way as another), or the range's edge
        does (the true match may lie past it).
    The range takes in the longest latency a single plugin has (a linear-
    phase EQ at its highest setting, 1.5 s), so a true match past it, whose
    repeats could fall inside it the wrong side of 0, takes more than one
    such plugin and a beat that repeats no faster than the range.
    kLockEstimates leans in a row the same way make the lean "ready";
    kStaleEstimates in a row with no lean drop it. ScopeRole.h decides what
    a ready lean may lock.

    Audio thread only, never allocating, locking or waiting: the match runs
    a few lags per block, in proportion to the block's length. Header-only and clock-free, so it is tested
    headless over plain memory.
  ==============================================================================
*/

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace scope
{

// One Scope's share of the segment. Lock-free atomics only.
struct AudioOrderShared
{
    static constexpr int kRingBins = 2048;   // ~10 s of envelope

    std::atomic<uint32_t> epoch;        // bumped when it all starts over
    std::atomic<uint64_t> samples;      // processed so far, from 0 (its counter)
    std::atomic<uint32_t> binSamples;   // samples per envelope bin (0: none yet)
    std::atomic<uint64_t> writing;      // 1 + the bin being written, set before its value
    std::atomic<uint64_t> bins;         // bins written so far; bin i covers samples [i, i + 1) * binSamples
    std::atomic<uint64_t> contiguous;   // bins from here on came from blocks played without a gap
    std::atomic<int32_t>  ready;        // +1 Pre, -1 Post: kLockEstimates leans in a row; 0 none
    std::atomic<float>    env[kRingBins];
};

static_assert (std::atomic<float>::is_always_lock_free,   "atomics must be lock-free in shared memory");
static_assert (std::atomic<int32_t>::is_always_lock_free, "atomics must be lock-free in shared memory");

class AudioOrder
{
public:
    static constexpr double kBinSeconds     = 0.005;
    static constexpr double kMaxLagSeconds  = 1.6;     // a linear-phase EQ at its highest setting: 1.5 s
    static constexpr int    kLagBins        = (int) (kMaxLagSeconds / kBinSeconds + 0.5);
    static constexpr int    kWindowBins     = 400;     // 2 s compared
    static constexpr int    kMaxGuardBins   = 40;      // blocks past ~400 ms: no lean
    static constexpr int    kApartBins      = 2;       // a sharp peak beats the match this far either side
    static constexpr int    kLobeBins       = 4;       // the best match's own lobe, left out of the rivals
    static constexpr int    kMinLagsPerBlock = 16;
    static constexpr int    kSamplesPerLag  = 32;      // a block matches one lag per this many samples, at least the minimum
    static constexpr double kEverySeconds   = 0.5;
    static constexpr int    kLockEstimates  = 3;
    static constexpr int    kStaleEstimates = 20;      // ~10 s with no lean: what was ready isn't any more
    static constexpr float  kMinMatch       = 0.7f;
    static constexpr float  kSharpMargin    = 0.05f;
    static constexpr float  kOtherSideMargin = 0.1f;   // a rival match this close: no lean
    static constexpr float  kMinSdDb        = 0.1f;    // a flatter envelope says nothing
    static constexpr float  kFloorDb        = -100.0f;

    struct Input
    {
        const float* l = nullptr;
        const float* r = nullptr;   // null: mono
        int    n = 0;
        double sampleRate = 0.0;
        int64_t position = -1;      // the timeline while playing; -1 stopped, or none
    };

    // The lean from a match r[0 .. 2 * lr] (r[lr + t] at lag t: the partner
    // t bins later), when lags within `guard` of 0 can't be told from it:
    // +1 the partner is later (this Scope is upstream), -1 earlier, 0 none.
    static int decide (const float* r, int lr, int guard)
    {
        int best = 0;
        for (int i = 1; i <= 2 * lr; ++i)
            if (r[i] > r[best]) best = i;
        const int t = best - lr;
        if (r[best] < kMinMatch) return 0;
        if (best - kApartBins < 0 || best + kApartBins > 2 * lr) return 0;   // on the edge: the peak may lie past it
        if (r[best] - std::max (r[best - kApartBins], r[best + kApartBins]) < kSharpMargin) return 0;
        if (std::abs (t) <= guard + kApartBins) return 0;                   // the sign could be the alignment's
        const int sign = t > 0 ? 1 : -1;
        // Rivals: anything across 0 (or near it), anything outside the best
        // match's lobe, and the range's edges.
        float rival = -1.0f;
        for (int i = 0; i <= 2 * lr; ++i)
            if ((i - lr) * sign <= guard || std::abs (i - best) > kLobeBins
                || i <= kApartBins || i >= 2 * lr - kApartBins)
                rival = std::max (rival, r[i]);
        if (rival > r[best] - kOtherSideMargin) return 0;
        return sign;
    }

    // Off the audio thread while no block runs, or from it on a new rate:
    // everything starts over.
    void reset (AudioOrderShared& mine)
    {
        mine.epoch.fetch_add (1, std::memory_order_acq_rel);   // a reader mid-copy throws its copy away
        m_samples = m_bins = 0;
        m_contiguous = 1;
        m_lastPos = -1; m_lastN = 0;
        m_quiet = 0;
        m_partnerReady = 0;
        m_acc = 0.0; m_accN = 0;
        m_blockMax.fill (0);
        m_since = 0;
        m_stage = Stage::Idle;
        m_lean = 0; m_agree = 0;
        m_partnerId = 0;
        mine.ready     .store (0, std::memory_order_relaxed);
        mine.writing   .store (0, std::memory_order_relaxed);
        mine.bins      .store (0, std::memory_order_relaxed);
        mine.contiguous.store (1, std::memory_order_relaxed);
        mine.binSamples.store ((uint32_t) m_binSamples, std::memory_order_relaxed);
        mine.samples   .store (0, std::memory_order_release);
    }

    // Audio thread, once per block, before anything replaces the input.
    // `partnerId`: the partner's instance (0: none there).
    void onBlock (AudioOrderShared& mine, const AudioOrderShared& other, uint32_t partnerId, const Input& in)
    {
        if (in.n <= 0 || in.sampleRate <= 0.0 || in.l == nullptr) return;
        const int bs = std::max (1, (int) std::lround (in.sampleRate * kBinSeconds));
        if (bs != m_binSamples) { m_binSamples = bs; reset (mine); }
        const uint32_t epoch = other.epoch.load (std::memory_order_acquire);
        if (partnerId != m_partnerId || epoch != m_partnerEpoch)
        {
            m_partnerId = partnerId; m_partnerEpoch = epoch;
            restartEstimates (mine);
        }

        // A gap in this Scope's own blocks (a forward jump in its timeline,
        // or no timeline to tell by) and its counter no longer keeps time
        // with the partner's: only bins after it count. A jump back (a loop)
        // skips no block.
        if (in.position < 0 || m_lastPos < 0 || in.position > m_lastPos + m_lastN)
        {
            m_contiguous = m_bins + 1;   // the bin under way straddles the gap
            mine.contiguous.store ((uint64_t) m_contiguous, std::memory_order_release);
        }
        m_lastPos = in.position; m_lastN = in.n;

        // Before ours moves on: where the partner's counter stands against ours.
        const bool partner = partnerId != 0
                          && other.binSamples.load (std::memory_order_relaxed) == (uint32_t) bs;
        m_partnerReady = partner ? other.ready.load (std::memory_order_acquire) : 0;
        const int64_t theirs = (int64_t) other.samples.load (std::memory_order_acquire);
        const double mid = (double) (theirs - m_samples) - 0.5 * in.n;
        // The host called the partner since this Scope's last block. If not,
        // it is suspended, and its counter no longer keeps time with ours;
        // the gap shows in its history only once it runs again.
        const bool partnerMoved = theirs != m_lastTheirs;
        m_lastTheirs = theirs;
        m_blockMax[m_period] = std::max (m_blockMax[m_period], in.n);

        writeEnvelope (mine, in);
        m_samples += in.n;
        mine.samples.store ((uint64_t) m_samples, std::memory_order_release);

        if (! partner) { m_stage = Stage::Idle; return; }
        m_since += in.n;   // an estimate every kEverySeconds, the match's own time included
        if (m_stage == Stage::Idle)
        {
            if (partnerMoved && m_since >= (int64_t) (kEverySeconds * in.sampleRate) && start (mine, other, mid))
            {
                m_since = 0;
                m_period = (m_period + 1) % kPeriods;   // a block from more than kPeriods ago no longer counts
                m_blockMax[m_period] = in.n;
            }
        }
        else
            correlate (mine, std::max (kMinLagsPerBlock, in.n / kSamplesPerLag));
    }

    // +1 Pre, -1 Post: kLockEstimates leans in a row; 0 none.
    int ready() const noexcept { return m_agree >= kLockEstimates ? m_lean : 0; }
    // This Scope's audio is ready as the later one and the partner's as the
    // earlier, as of this block.
    bool downstreamAgreed() const noexcept { return ready() < 0 && m_partnerReady > 0; }

private:
    enum class Stage { Idle, Matching };

    void restartEstimates (AudioOrderShared& mine)
    {
        m_stage = Stage::Idle;
        m_lean = 0; m_agree = 0; m_quiet = 0;
        mine.ready.store (0, std::memory_order_release);
    }

    void writeEnvelope (AudioOrderShared& mine, const Input& in)
    {
        for (int i = 0; i < in.n; ++i)
        {
            const double v = in.r != nullptr ? 0.5 * ((double) in.l[i] + (double) in.r[i]) : (double) in.l[i];
            m_acc += std::isfinite (v) ? v * v : 0.0;
            if (++m_accN < m_binSamples) continue;
            const double ms = m_acc / m_binSamples;
            const float db = ms > 1.0e-10 ? (float) (10.0 * std::log10 (ms)) : kFloorDb;
            // Said before the value changes, so a reader that saw the value sees this too.
            mine.writing.store ((uint64_t) m_bins + 1, std::memory_order_relaxed);
            std::atomic_thread_fence (std::memory_order_release);
            mine.env[(size_t) (m_bins % AudioOrderShared::kRingBins)].store (db, std::memory_order_relaxed);
            ++m_bins;
            mine.bins.store ((uint64_t) m_bins, std::memory_order_release);
            m_acc = 0.0; m_accN = 0;
        }
    }

    // Copies the two windows to compare, if both are there. False: not yet.
    bool start (const AudioOrderShared& mine, const AudioOrderShared& other, double mid)
    {
        constexpr int ring = AudioOrderShared::kRingBins;
        const int maxBlock = *std::max_element (m_blockMax.begin(), m_blockMax.end());
        m_guard = (int) std::ceil (0.5 * maxBlock / m_binSamples) + 1;
        if (m_guard > kMaxGuardBins) return false;
        m_lr = kLagBins + m_guard + kApartBins;
        const int64_t d = (int64_t) std::llround (mid / m_binSamples);   // partner bin = my bin + d (+ lag)

        const uint32_t epoch = other.epoch.load (std::memory_order_acquire);
        if (epoch != m_partnerEpoch) return false;
        const int64_t theirBins = (int64_t) other.bins.load (std::memory_order_acquire);
        const int64_t theirStart = (int64_t) other.contiguous.load (std::memory_order_acquire);
        const int64_t e = std::min (m_bins - 1, theirBins - 1 - d - m_lr);   // my window's last bin
        const int64_t s = e - kWindowBins + 1;
        const int64_t ps = s + d - m_lr, pn = kWindowBins + 2 * m_lr;         // the partner's span
        if (s < m_contiguous || s < m_bins - ring || ps < theirStart || ps < theirBins - ring) return false;

        for (int i = 0; i < kWindowBins; ++i)
            m_a[(size_t) i] = mine.env[(size_t) ((s + i) % ring)].load (std::memory_order_relaxed);
        for (int i = 0; i < pn; ++i)
            m_b[(size_t) i] = other.env[(size_t) ((ps + i) % ring)].load (std::memory_order_relaxed);
        // A seqlock's check: nothing in the span overwritten, nothing started over, while it was read.
        std::atomic_thread_fence (std::memory_order_acquire);
        if ((int64_t) other.writing.load (std::memory_order_relaxed) - ps > ring) return false;
        if (other.epoch.load (std::memory_order_relaxed) != epoch) return false;
        if ((int64_t) other.contiguous.load (std::memory_order_relaxed) > ps) return false;   // a gap since

        // Mine, centred; the partner's, as running sums for each lag's mean and spread.
        double sum = 0.0;
        for (int i = 0; i < kWindowBins; ++i) sum += m_a[(size_t) i];
        const double mean = sum / kWindowBins;
        m_varA = 0.0;
        for (int i = 0; i < kWindowBins; ++i) { m_a[(size_t) i] -= (float) mean; m_varA += (double) m_a[(size_t) i] * m_a[(size_t) i]; }
        m_sum[0] = m_sum2[0] = 0.0;
        for (int i = 0; i < pn; ++i)
        {
            m_sum [(size_t) i + 1] = m_sum [(size_t) i] + m_b[(size_t) i];
            m_sum2[(size_t) i + 1] = m_sum2[(size_t) i] + (double) m_b[(size_t) i] * m_b[(size_t) i];
        }
        m_next = 0;
        m_stage = Stage::Matching;
        return true;
    }

    void correlate (AudioOrderShared& mine, int lagsThisBlock)
    {
        const int lags = 2 * m_lr + 1;
        const double minVar = (double) kMinSdDb * kMinSdDb * kWindowBins;
        for (int done = 0; done < lagsThisBlock && m_next < lags; ++done, ++m_next)
        {
            const int o = m_next;
            const double sb  = m_sum [(size_t) (o + kWindowBins)] - m_sum [(size_t) o];
            const double sb2 = m_sum2[(size_t) (o + kWindowBins)] - m_sum2[(size_t) o];
            const double varB = sb2 - sb * sb / kWindowBins;
            float r = 0.0f;
            if (m_varA > minVar && varB > minVar)
            {
                double cov = 0.0;
                for (int i = 0; i < kWindowBins; ++i) cov += (double) m_a[(size_t) i] * m_b[(size_t) (o + i)];
                r = (float) (cov / std::sqrt (m_varA * varB));
            }
            m_r[(size_t) o] = r;
        }
        if (m_next < lags) return;
        m_stage = Stage::Idle;
        const int lean = decide (m_r.data(), m_lr, m_guard);
        if (lean == 0)
        {
            // No evidence either way: the streak stands, for a while.
            if (++m_quiet >= kStaleEstimates && m_agree > 0)
            {
                m_agree = 0;
                mine.ready.store (0, std::memory_order_release);
            }
            return;
        }
        m_quiet = 0;
        m_agree = lean == m_lean ? std::min (m_agree + 1, kLockEstimates) : 1;
        m_lean = lean;
        mine.ready.store (ready(), std::memory_order_release);
    }

    // Lags at most: the range, plus the guard and a sharp peak's neighbours.
    static constexpr int kMaxLr   = kLagBins + kMaxGuardBins + kApartBins;
    static constexpr int kMaxSpan = kWindowBins + 2 * kMaxLr;
    static_assert (kMaxSpan < AudioOrderShared::kRingBins, "the ring holds a whole span to compare");

    int     m_binSamples = 0;
    int64_t m_samples = 0, m_bins = 0, m_since = 0;
    double  m_acc = 0.0;
    int     m_accN = 0;
    // The largest block in each of the last kPeriods estimate periods: the
    // alignment's uncertainty over all the audio a match can reach.
    static constexpr int kPeriods = 8;
    std::array<int, kPeriods> m_blockMax {};
    int     m_period = 0;
    uint32_t m_partnerId = 0, m_partnerEpoch = 0;
    int     m_partnerReady = 0;
    int64_t m_contiguous = 1, m_lastPos = -1, m_lastTheirs = -1;
    int     m_lastN = 0, m_quiet = 0;
    Stage   m_stage = Stage::Idle;
    int     m_guard = 0, m_lr = 0, m_next = 0;
    double  m_varA = 0.0;
    int     m_lean = 0, m_agree = 0;
    std::array<float,  kWindowBins> m_a {};
    std::array<float,  kMaxSpan>    m_b {};
    std::array<double, kMaxSpan + 1> m_sum {}, m_sum2 {};
    std::array<float,  2 * kMaxLr + 1> m_r {};
};

} // namespace scope
