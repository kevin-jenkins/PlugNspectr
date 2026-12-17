/*
  ==============================================================================
    PnsWaveLag.h
    The plugin's delay, found from the Waveform tab's own test wave (#67).

    The delay tracker (PnsLagTracker.h) finds the delay from music and gives
    no answer on a steady tone: one cycle looks like the next. Until it has
    found one, the Waveform tab would wait on it, and a test wave alone never
    gives it one. But a wave Pre plays is known to be steady, so its delay
    can be found by correlating the newest Post against Pre over the whole
    range the tracker searches (0 to kMaxLagMs), once the wave has played long
    enough for both windows to hold it.

    A plugin that flips the wave over is lined up flipped, where the wave
    shows it (a saw); a square, triangle or sine flipped over is the same
    wave half a cycle on, and is lined up the same way up. On a wave that repeats in a whole number of
    samples, the delays a repeat apart match equally well, and each shows the
    same picture of a steady wave: Post beside the Pre that made it. The
    smallest is taken, so no Post is paired with Pre from before the wave
    began. A square or triangle flipped over is the same wave half a cycle
    on, so a plugin that flips one can't be told from one that delays it
    half a cycle; and a filter that shifts the wave's phase is lined up by
    the best match of its shape, not its delay alone. The tracker's own
    answer, found from music, is used whenever it has one.

    Message thread. It allocates its buffers once, and does its FFTs every
    kLookSeconds for the first few looks, then every kSlowLookSeconds until
    it has an answer, then every kRecheckSeconds.
  ==============================================================================
*/

#pragma once
#include "PnsFft.h"
#include "PnsLag.h"   // kMaxLagMs

#include <algorithm>
#include <cmath>
#include <vector>

namespace pns::analysis
{

class WaveLag
{
public:
    static constexpr double kLookSeconds = 0.25, kSlowLookSeconds = 1.0, kRecheckSeconds = 2.0;
    static constexpr int    kQuickLooks = 4;
    static constexpr double kMinMatch = 0.3;     // Post's shape against Pre's at the delay, 1 = the same
    static constexpr double kFlipBetter = 1.01;  // how much better flipped over must match to be drawn so
    static constexpr double kTie = 1.0e-4;       // matches this close to the best are as good

    // The wave stopped: start over, sized afresh for the next.
    void reset() { retune(); m_lag = -1; m_misses = 0; }
    // A new tone or wave: the windows start again, sized for it, but the
    // delay found stays: it is the plugin's, not the wave's.
    void retune() { m_have = 0; m_sinceLook = 0; m_write = 0; m_pre.clear(); m_post.clear(); }

    // The newest capture, n samples of Pre and Post (newest last); `elapsed`
    // is the audio since the last call, more than n after a stall.
    void update (const float* pre, const float* post, int n, uint64_t elapsed, double sampleRate, double waveHz)
    {
        if (pre == nullptr || post == nullptr || n <= 0 || ! (sampleRate > 0.0) || ! (waveHz > 0.0)) return;
        if (sampleRate != m_rate || elapsed > (uint64_t) n) reset();   // a new rate, or audio lost: the windows no longer join
        if (m_pre.empty()) size (sampleRate, waveHz);
        for (int i = 0; i < n; ++i)
        {
            m_pre [(size_t) m_write] = pre[i];
            m_post[(size_t) m_write] = post[i];
            m_write = (m_write + 1) & (m_ring - 1);
        }
        m_have += (uint64_t) n;
        m_sinceLook += n;
        const double wait = m_lag >= 0 ? kRecheckSeconds : m_misses < kQuickLooks ? kLookSeconds : kSlowLookSeconds;
        if (m_have < (uint64_t) (m_window + m_maxLag) || m_sinceLook < (int) (wait * sampleRate)) return;
        m_sinceLook = 0;
        const int found = find();
        if (found >= 0) m_lag = found;
        else            ++m_misses;
    }

    // The delay in samples, or -1 while none is found.
    int lag() const noexcept { return m_lag; }

    // The sizes for a wave at `waveHz`: a window of three cycles at least.
    void size (double sampleRate, double waveHz)
    {
        m_rate   = sampleRate;
        m_maxLag = (int) std::lround (kMaxLagMs * 1.0e-3 * sampleRate);
        const int want = std::max (4096, (int) std::ceil (3.0 * sampleRate / waveHz));
        m_window = 1;
        while (m_window < want && m_window < (1 << 15)) m_window <<= 1;
        m_ring = 1;
        while (m_ring < m_window + m_maxLag) m_ring <<= 1;
        m_pre.assign ((size_t) m_ring, 0.0f);
        m_post.assign ((size_t) m_ring, 0.0f);
        m_write = 0;
        m_have = 0;
    }

private:
    // r[e] = sum_i post[i] * pre[i + e], post the newest m_window samples and
    // pre the newest m_window + m_maxLag: Post at delay d = m_maxLag - e.
    int find()
    {
        const int W = m_window, D = m_maxLag;
        size_t N = 1;
        while (N < (size_t) (2 * (W + D))) N <<= 1;
        auto& ar = m_ar; auto& ai = m_ai; auto& br = m_br; auto& bi = m_bi;
        for (auto* v : { &ar, &ai, &br, &bi }) v->assign (N, 0.0);   // kept between looks: no new allocation
        const int mask = m_ring - 1;
        const int newest = (m_write - 1) & mask;
        double ePost = 0.0;
        for (int i = 0; i < W; ++i)
        {
            const double v = m_post[(size_t) ((newest - (W - 1) + i) & mask)];
            ar[(size_t) i] = v;
            ePost += v * v;
        }
        // Pre's energy under each delay's window, to weigh each match by its
        // own: a window that isn't a whole number of cycles holds more or
        // less of the wave from one delay to the next.
        auto& ePre = m_ePre;
        ePre.assign ((size_t) (W + D + 1), 0.0);   // running sums
        for (int j = 0; j < W + D; ++j)
        {
            const double v = m_pre[(size_t) ((newest - (W + D - 1) + j) & mask)];
            br[(size_t) j] = v;
            ePre[(size_t) j + 1] = ePre[(size_t) j] + v * v;
        }
        if (! (ePost > 0.0)) return -1;
        fftInPlace (ar, ai);
        fftInPlace (br, bi);
        // conj(A) * B, then the inverse as the conjugate of the forward of the conjugate.
        for (size_t k = 0; k < N; ++k)
        {
            const double re = ar[k] * br[k] + ai[k] * bi[k];
            const double im = ar[k] * bi[k] - ai[k] * br[k];
            ar[k] = re; ai[k] = -im;
        }
        fftInPlace (ar, ai);
        // Each delay's match, 1 = Post is Pre's shape, -1 = flipped over.
        const auto match = [&] (int e)
        {
            const double eP = ePre[(size_t) (e + W)] - ePre[(size_t) e];
            return ar[(size_t) e] / (double) N / std::sqrt (ePost * std::max (eP, 0.0) + 1e-30);
        };
        // The best match, the same way up where one is as good as any:
        // a square, a triangle or a sine flipped over is the same wave half
        // a cycle on, and a plugin that changes nothing must not be drawn
        // flipped. Flipped over only when that matches clearly better (a
        // plugin that flips a saw). Among delays that match it as well (a
        // wave repeating in a whole number of samples matches equally a
        // repeat apart, and one that doesn't all but equally) the smallest,
        // so Post is paired only with Pre that is the wave too, even just
        // after it began.
        double up = 0.0, down = 0.0;
        for (int e = 0; e <= D; ++e) { const double m = match (e); up = std::max (up, m); down = std::max (down, -m); }
        const double sign = down > up * kFlipBetter ? -1.0 : 1.0;
        const double bestV = sign > 0.0 ? up : down;
        if (! (bestV > kMinMatch)) return -1;
        for (int e = D; e >= 0; --e)
            if (sign * match (e) >= bestV - kTie) return D - e;
        return -1;
    }

    std::vector<float> m_pre, m_post;
    std::vector<double> m_ar, m_ai, m_br, m_bi, m_ePre;   // find()'s
    int      m_ring = 0, m_write = 0, m_window = 0, m_maxLag = 0, m_sinceLook = 0, m_misses = 0;
    int      m_lag = -1;
    uint64_t m_have = 0;
    double   m_rate = 0.0;
};

} // namespace pns::analysis
