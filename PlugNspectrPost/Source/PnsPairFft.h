/*
  ==============================================================================
    PnsPairFft.h  -  two real signals through one complex FFT, at once or in
    steps (kevin-jenkins/biltroy-bench-backlog#163).

    Two real frames a and b packed as z = a + i*b take one complex FFT, and
    the two spectra fall out of it exactly:
        A[k] = (Z[k] + conj Z[N-k]) / 2,   B[k] = (Z[k] - conj Z[N-k]) / 2i
    That halves the work of transforming them one at a time (JUCE's own
    real-only transform runs a full complex FFT of N points).

    StagedPairFft splits that FFT so the audio thread can spread it over
    several blocks: four FFTs of N/4 points over every fourth sample (one a
    step), then one step that combines them (radix-4 decimation in time):
        Z[k] = sum over q of W^(q*k) * S_q[k mod N/4],   W = exp(-2 pi i / N)
    Every buffer is allocated up front; a step never allocates or locks.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#include <cmath>
#include <vector>

namespace pns
{
    using Cf = juce::dsp::Complex<float>;

    // Bin k (0..N/2) of each of the two real signals packed in `z` (N points).
    inline void unpackPair (const Cf* z, int n, int k, double& ar, double& ai, double& br, double& bi) noexcept
    {
        const Cf zk = z[k];
        const Cf zn = z[(n - k) % n];
        // A = (Z[k] + conj Z[N-k]) / 2;  B = (Z[k] - conj Z[N-k]) / 2i
        ar = 0.5 * ((double) zk.real() + zn.real());
        ai = 0.5 * ((double) zk.imag() - zn.imag());
        br = 0.5 * ((double) zk.imag() + zn.imag());
        bi = 0.5 * ((double) zn.real() - zk.real());
    }

    class StagedPairFft
    {
    public:
        static constexpr int kSplit  = 4;            // sub-FFTs
        static constexpr int kStages = kSplit + 1;   // and the combine

        explicit StagedPairFft (int order)
            : m_n (1 << order), m_m (m_n / kSplit), m_sub (order - 2)
        {
            m_z.resize ((size_t) m_n);
            m_s.resize ((size_t) m_n);
            m_x.resize ((size_t) m_n);
            m_in.resize ((size_t) m_m);
            m_w.resize ((size_t) m_n);
            for (int j = 0; j < m_n; ++j)
            {
                const double ph = -2.0 * juce::MathConstants<double>::pi * j / m_n;
                m_w[(size_t) j] = Cf ((float) std::cos (ph), (float) std::sin (ph));
            }
        }

        int size() const noexcept { return m_n; }

        // The packed input, z = a + i*b, for the caller to fill; then start().
        Cf* input() noexcept { return m_z.data(); }
        void start() noexcept { m_stage = 0; }

        // Steps left before result() holds this input's spectrum (0: done, or
        // nothing started).
        int stagesLeft() const noexcept { return m_stage < 0 ? 0 : kStages - m_stage; }

        // One step; returns true when the spectrum is ready.
        bool step() noexcept
        {
            if (m_stage < 0) return false;
            if (m_stage < kSplit)
            {
                const int q = m_stage;
                for (int i = 0; i < m_m; ++i) m_in[(size_t) i] = m_z[(size_t) (kSplit * i + q)];
                m_sub.perform (m_in.data(), m_s.data() + q * m_m, false);
                m_points += m_m;
                ++m_stage;
                return false;
            }
            combine();
            m_stage = -1;
            return true;
        }

        // Forgets the transform under way.
        void cancel() noexcept { m_stage = -1; }

        // The packed spectrum Z, N points: read it with unpackPair().
        const Cf* result() const noexcept { return m_x.data(); }

        // Test seam: points transformed so far (N/4 a sub-FFT).
        long long pointsForTest() const noexcept { return m_points; }

    private:
        void combine() noexcept
        {
            const Cf* s0 = m_s.data();
            const Cf* s1 = s0 + m_m;
            const Cf* s2 = s1 + m_m;
            const Cf* s3 = s2 + m_m;
            const int mask = m_n - 1;
            for (int k = 0; k < m_n; ++k)
            {
                const int r = k & (m_m - 1);
                m_x[(size_t) k] = s0[r]
                                + m_w[(size_t) (k & mask)]           * s1[r]
                                + m_w[(size_t) ((2 * k) & mask)]     * s2[r]
                                + m_w[(size_t) ((3 * k) & mask)]     * s3[r];
            }
        }

        const int          m_n, m_m;
        juce::dsp::FFT     m_sub;
        std::vector<Cf>    m_z, m_s, m_x, m_in, m_w;
        int                m_stage = -1;
        long long          m_points = 0;
    };
}
