/*
  ==============================================================================
    PnsTestWave.h
    Pre's square, saw and triangle test waves (backlog #67), band-limited so
    the stimulus itself doesn't alias.

    Each wave is a single cycle held in a table, made from its Fourier series
    with harmonics below Nyquist only (an inverse FFT of exactly those),
    then scaled so the wave as played peaks at 1: at the level asked for, Gibbs
    ripple included, and never over it. A double phase accumulator reads it
    with 4-point Lagrange interpolation. The table has kPointsPerCycle points
    to a cycle of its highest harmonic (up to 65536 in all): the
    interpolation's error, the only part that isn't one of the wave's own
    harmonics, goes as each harmonic's level times (2 pi k / N)^4, which keeps
    it under -110 dB.

    A table depends on the wave and how many harmonics it holds, not on the
    tone itself. The harmonics asked for are on a ladder of eighth-octave
    steps, one step below the most that fit (so the top rung or so under
    Nyquist is left out), and a turn of TONE plays on with the same table.
    While TONE rises the table asked for is the one its next step will need,
    taken to be like the steepest of the last 50 ms (at most an octave), so a quick turn upward
    keeps playing the wave, with most of its harmonics. A new table takes up to about 2 ms (65536 points, a
    low tone at 96 kHz), too long for the audio thread, so it is made off it
    (build(), on Pre's worker) into the table not playing, and handed over
    with an atomic. Until it is ready the audio thread plays the last table,
    while that is still band-limited at the new tone (the same wave, no more
    harmonics than now fit), or else the wave's fundamental alone: a sine at
    the level, the one harmonic every tone keeps. A wave starting with no
    table of its own yet is silent, its phase held at 0, so it starts cleanly
    when its table is ready. render() never allocates, locks or builds.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include "../../PlugNspectrPost/Source/SharedMemoryBlock.h"   // ToneShape

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

namespace pns
{

class TestWaveGenerator
{
public:
    static constexpr int kMaxOrder       = 16;              // tables up to 65536 points
    static constexpr int kMaxSize        = 1 << kMaxOrder;
    static constexpr int kPointsPerCycle = 64;              // of the highest harmonic

    static bool isWave (uint32_t shape) { return shape == ToneSquare || shape == ToneSaw || shape == ToneTriangle; }

    // Nothing is allocated until the worker makes the first table: a Pre
    // that never plays a wave holds none of it.
    TestWaveGenerator() = default;

    // Audio thread: the wave stopped. The next render starts at phase 0, and
    // the worker has nothing to make.
    void reset()
    {
        m_phase = 0.0; m_started = false; m_lastTop = 0; m_holdLeft = 0;
        m_want.store (0, std::memory_order_release);
    }
    // Audio thread: another tone plays (the sine, a twin tone). As reset(),
    // but a wave turned on next goes on from it: its fundamental bridges
    // until its table is in, never a gap.
    void standBy() { reset(); m_started = true; }
    // Worker: a wave is playing (or was asked for), so tables may be wanted soon.
    bool wanted() const { return m_want.load (std::memory_order_acquire) != 0; }

    // The harmonics a table for a wave keeping `top` is made with: the ladder
    // step one below the highest step at or under `top` (at least 1). Any tone
    // whose top is at or over it plays that table band-limited.
    static int tableHarmonics (int top)
    {
        if (top <= 1) return std::max (0, top);
        const double steps = std::floor (8.0 * std::log2 ((double) top) + 1e-9) - 1.0;
        return std::max (1, (int) std::floor (std::pow (2.0, steps / 8.0) + 1e-9));
    }

    // The harmonics a wave at `hz` keeps at `sampleRate`: all below Nyquist.
    static int harmonicsBelowNyquist (double hz, double sampleRate)
    {
        if (! (hz > 0.0) || ! (sampleRate > 0.0)) return 0;
        const double k = std::ceil (0.5 * sampleRate / hz) - 1.0;   // k * hz < Nyquist, strictly
        return (int) std::max (0.0, std::min (k, (double) (kMaxSize / 2 - 1)));
    }

    // Harmonic k's amplitude in the wave's Fourier series (sine terms), before
    // the table is scaled to its peak. 0: the wave has none.
    static double seriesAmp (uint32_t shape, int k)
    {
        if (k < 1) return 0.0;
        switch (shape)
        {
            case ToneSquare:   return (k % 2 == 1) ? 1.0 / k : 0.0;
            case ToneSaw:      return ((k % 2 == 1) ? 1.0 : -1.0) / k;                    // rising, then the drop
            case ToneTriangle: return (k % 2 == 1) ? ((k / 2) % 2 == 0 ? 1.0 : -1.0) / ((double) k * k) : 0.0;
            default:           return k == 1 ? 1.0 : 0.0;
        }
    }

    // Audio thread. `n` samples of the wave at `hz`, peaking at `amp`, into
    // `out`; asks for the table it wants, which build() makes.
    void render (float* out, int n, uint32_t shape, double hz, double sampleRate, double amp)
    {
        const int top = harmonicsBelowNyquist (hz, sampleRate);
        // No wave, or a tone over Nyquist (a low rate): nothing it could play is band-limited.
        if (! isWave (shape) || top < 1) { std::fill (out, out + n, 0.0f); reset(); m_playing = 0; return; }
        ask (shape, tableHarmonics (aheadOf (top, n, sampleRate)));
        // A table handed over: played from now if it still fits. The new front
        // is published before the hand-over is cleared, so build(), which
        // waits for the clear, never fills the table now playing.
        const int ready = m_ready.load (std::memory_order_acquire);
        if (ready >= 0)
        {
            m_front = ready;
            m_frontShared.store (ready, std::memory_order_release);
            m_ready.store (-1, std::memory_order_release);
        }
        const Slot& s = m_slot[(size_t) m_front];
        const bool fits = s.size > 0 && s.shape == shape && s.top <= top;
        m_playing = fits ? s.top : 0;
        const double inc = hz / sampleRate;   // cycles a sample
        if (! fits && ! (s.size > 0 && s.shape == shape) && ! m_started)
        {
            // Starting, with no table of this wave yet: silent, at phase 0.
            std::fill (out, out + n, 0.0f);
            m_phase = 0.0;
            m_playing = -1;
            return;
        }
        m_started = true;
        if (! fits)
        {
            // The fundamental alone, at the level: band-limited, and the
            // wave's own first harmonic. It bridges a wave already playing
            // (a turn of TONE or WAVE) until the table is in.
            const double sign = seriesAmp (shape, 1) < 0.0 ? -1.0 : 1.0;
            for (int i = 0; i < n; ++i)
            {
                out[i] = (float) (sign * amp * std::sin (juce::MathConstants<double>::twoPi * m_phase));
                m_phase += inc;
                if (m_phase >= 1.0) m_phase -= 1.0;
            }
            return;
        }
        for (int i = 0; i < n; ++i)
        {
            const double pos = m_phase * s.size;
            const int    i0  = (int) pos;
            out[i] = (float) (amp * s.at (i0, pos - i0));
            m_phase += inc;
            if (m_phase >= 1.0) m_phase -= 1.0;
        }
    }

    // Worker thread (or a test). Makes the table render() last asked for, if
    // the one playing isn't it, into the other; render() takes it from there.
    // True when it made one.
    bool build()
    {
        if (m_ready.load (std::memory_order_acquire) >= 0) return false;   // the last not yet taken
        const uint32_t want = m_want.load (std::memory_order_acquire);
        if (want == 0) return false;
        const uint32_t shape = want >> 24;
        const int top = (int) (want & 0xffffffu);
        const int front = m_frontShared.load (std::memory_order_acquire);
        if (m_slot[(size_t) front].shape == shape && m_slot[(size_t) front].top == top) return false;
        const int back = 1 - front;
        allocate();
        // The other table may already be it (a turn of WAVE and back): handed over as it is.
        const Slot& b = m_slot[(size_t) back];
        if (! (b.size > 0 && b.shape == shape && b.top == top))
        {
            fill (m_slot[(size_t) back], shape, top);
            ++m_made;
        }
        m_ready.store (back, std::memory_order_release);
        return true;
    }

    // What the last render played: the table's harmonics, 0 for the
    // fundamental alone while a new table was made, -1 for silence while the
    // wave's first was. For the tests.
    int playingHarmonics() const { return m_playing; }
    int tablesMade() const { return m_made; }   // build()'s count of tables filled, for the tests

private:
    struct Slot
    {
        std::vector<double> table;   // one cycle, then its first three points again
        int      size = 0, top = 0;
        uint32_t shape = ToneSine;

        // The interpolation at point i + t (any i: it wraps).
        double at (int i, double t) const
        {
            const int mask = size - 1;
            return lagrange (table[(size_t) ((i - 1) & mask)], table[(size_t) (i & mask)],
                             table[(size_t) ((i + 1) & mask)], table[(size_t) ((i + 2) & mask)], t);
        }
    };

    // 4-point (cubic) Lagrange through ym, y0, y1, y2 at -1, 0, 1, 2.
    static double lagrange (double ym, double y0, double y1, double y2, double t)
    {
        const double c0 = -t * (t - 1.0) * (t - 2.0) / 6.0;
        const double c1 = (t + 1.0) * (t - 1.0) * (t - 2.0) / 2.0;
        const double c2 = -(t + 1.0) * t * (t - 2.0) / 2.0;
        const double c3 = (t + 1.0) * t * (t - 1.0) / 6.0;
        return c0 * ym + c1 * y0 + c2 * y1 + c3 * y2;
    }

    // The harmonics to ask for: those that fit now, or while the tone rises,
    // those that will fit after one more step like the steepest of the last
    // kHoldSeconds (a knob's turn comes in steps, one a UI frame, not all
    // alike), held for kHoldSeconds after the last.
    // A step is taken as an octave at most, so a leap asks for no fewer than
    // half the harmonics that fit.
    static constexpr double kHoldSeconds = 0.05, kMaxStep = 0.5;
    int aheadOf (int top, int n, double sampleRate)
    {
        if (n > 0)   // a block of no samples: no time passes, and its step is the next block's
        {
            if (m_lastTop > 0 && top < m_lastTop)
            {
                const double ratio = std::max (kMaxStep, (double) top / m_lastTop);
                m_steepest = m_holdLeft > 0 ? std::min (m_steepest, ratio) : ratio;
                m_lowTop   = std::max (1, (int) std::floor (top * m_steepest));
                m_holdLeft = (int) (kHoldSeconds * sampleRate);
            }
            else if (m_holdLeft > 0)
                m_holdLeft -= n;
            m_lastTop = top;
        }
        return m_holdLeft > 0 ? std::min (m_lowTop, top) : top;
    }

    void ask (uint32_t shape, int top)
    {
        m_want.store ((shape << 24) | (uint32_t) std::min (top, 0xffffff), std::memory_order_release);
    }

    // Worker: the scratch, twiddles and tables, once.
    void allocate()
    {
        if (! m_cos.empty()) return;
        m_re.assign ((size_t) kMaxSize, 0.0);
        m_im.assign ((size_t) kMaxSize, 0.0);
        m_cos.resize ((size_t) kMaxSize / 2);
        m_sin.resize ((size_t) kMaxSize / 2);
        constexpr double twoPi = juce::MathConstants<double>::twoPi;
        for (int k = 0; k < kMaxSize / 2; ++k)
        {
            m_cos[(size_t) k] = std::cos (twoPi * k / kMaxSize);
            m_sin[(size_t) k] = std::sin (twoPi * k / kMaxSize);
        }
        // Both now, while neither plays (size 0): render() never reads a table being sized.
        for (auto& slot : m_slot) slot.table.assign ((size_t) kMaxSize + 3, 0.0);
    }

    void fill (Slot& s, uint32_t shape, int top)
    {
        int size = 256;
        while (size < kPointsPerCycle * top && size < kMaxSize) size <<= 1;
        // The spectrum: harmonic k as a sine, x[n] = sum a_k sin(2 pi k n / N),
        // the inverse transform of X[k] = -j a_k / 2, X[N-k] its conjugate.
        std::fill (m_re.begin(), m_re.begin() + size, 0.0);
        std::fill (m_im.begin(), m_im.begin() + size, 0.0);
        for (int k = 1; k <= top && k < size / 2; ++k)
        {
            const double a = seriesAmp (shape, k);
            m_im[(size_t) k]          = -0.5 * a;
            m_im[(size_t) (size - k)] =  0.5 * a;
        }
        inverse (size);
        s.size = size; s.top = top; s.shape = shape;
        for (int i = 0; i < size; ++i) s.table[(size_t) i] = m_re[(size_t) i];
        for (int i = 0; i < 3; ++i) s.table[(size_t) (size + i)] = s.table[(size_t) i];
        // The peak as played: the interpolation between the points around
        // the table's highest and lowest, finely.
        int hi = 0, lo = 0;
        for (int i = 1; i < size; ++i)
        {
            if (s.table[(size_t) i] > s.table[(size_t) hi]) hi = i;
            if (s.table[(size_t) i] < s.table[(size_t) lo]) lo = i;
        }
        double peak = 0.0;
        for (int c : { hi, lo })
            for (int i = c - 2; i <= c + 1; ++i)
                for (int f = 0; f <= 64; ++f)
                    peak = std::max (peak, std::abs (s.at (i, f / 64.0)));
        const double g = peak > 0.0 ? 1.0 / peak : 0.0;
        for (int i = 0; i < size + 3; ++i) s.table[(size_t) i] *= g;
    }

    // In-place inverse DFT (unscaled: x[n] = sum X[k] e^{+j 2 pi k n / N}),
    // radix 2, twiddles from the table made in the constructor.
    void inverse (int n)
    {
        auto& re = m_re; auto& im = m_im;
        for (int i = 1, j = 0; i < n; ++i)
        {
            int bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) { std::swap (re[(size_t) i], re[(size_t) j]); std::swap (im[(size_t) i], im[(size_t) j]); }
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            const int half = len >> 1, stride = kMaxSize / len;
            for (int s = 0; s < n; s += len)
                for (int k = 0; k < half; ++k)
                {
                    const double wr = m_cos[(size_t) (k * stride)], wi = m_sin[(size_t) (k * stride)];   // e^{+j...}
                    const size_t a = (size_t) (s + k), b = a + (size_t) half;
                    const double tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr;        im[a] += ti;
                }
        }
    }

    // build()'s own: the worker's scratch and twiddles, made on its first table.
    std::vector<double> m_re, m_im, m_cos, m_sin;
    // Two tables: render() plays m_front; build() fills the other and hands
    // it over in m_ready (-1: none waiting), making no other while one waits,
    // so the table playing is never written.
    Slot m_slot[2];
    int  m_front = 0;                       // render()'s
    std::atomic<int>      m_frontShared { 0 };
    std::atomic<int>      m_ready { -1 };
    std::atomic<uint32_t> m_want { 0 };     // shape << 24 | harmonics; 0: none asked for
    double m_phase = 0.0;                   // render()'s, as are the rest
    int    m_made = 0;                      // build()'s
    bool   m_started = false;               // a sample played since the last reset
    int    m_lastTop = 0, m_lowTop = 0, m_holdLeft = 0;
    double m_steepest = 1.0;
    int    m_playing = 0;
};

} // namespace pns
