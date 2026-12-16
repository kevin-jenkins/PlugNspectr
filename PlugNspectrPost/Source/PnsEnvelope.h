/*
  ==============================================================================
    PnsEnvelope.h
    The Attack/Release tab's engine: gain reduction against time.

    Pre steps a tone's level up and down in a 1 s cycle and publishes where
    each block falls in it. A short-window RMS of the aligned Pre (input) and
    of Post (output) gives the gain reduction, binned by the cycle position,
    so the cycles average synchronously.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <array>
#include <cmath>
#include <cstdint>

namespace pns
{

class EnvelopeEngine
{
public:
    static constexpr int kBins = 250;   // over the 1 s cycle: 4 ms each
    static constexpr int kWin  = 128;   // level-follower window, samples

    // Audio thread: `n` samples, the first at `posAtStart` in the cycle.
    void push (const float* pre, const float* post, int n, uint32_t posAtStart, double sampleRate)
    {
        if (pre == nullptr || post == nullptr) return;
        if (sampleRate <= 0.0) return;

        const uint32_t period = juce::jmax (1u, (uint32_t) sampleRate);   // 1 s cycle
        constexpr double kDecay = 0.85;
        m_pos = posAtStart % period;

        for (int i = 0; i < n; ++i)
        {
            m_sumSqPre  += (double) pre [i] * pre [i];
            m_sumSqPost += (double) post[i] * post[i];
            if (++m_pos >= period) m_pos = 0;

            if (++m_winCount < kWin) continue;

            const double preRms  = std::sqrt (m_sumSqPre  / kWin);
            const double postRms = std::sqrt (m_sumSqPost / kWin);
            m_sumSqPre = m_sumSqPost = 0.0;
            m_winCount = 0;

            const double inDb  = 20.0 * std::log10 (juce::jmax (preRms,  1.0e-7));
            const double outDb = 20.0 * std::log10 (juce::jmax (postRms, 1.0e-7));
            if (inDb < -70.0) continue;                 // no stimulus present
            const double gr = inDb - outDb;             // gain reduction (dB, +)

            const int b = juce::jlimit (0, kBins - 1,
                                        (int) ((uint64_t) m_pos * kBins / period));

            juce::ScopedLock sl (m_lock);
            if (m_valid[b]) m_grDb[b] = (float) (m_grDb[b] * kDecay + gr * (1.0 - kDecay));
            else          { m_grDb[b] = (float) gr; m_valid[b] = 1; }
        }
    }

    // The averaged gain reduction per time bin, and which bins have one.
    void read (std::array<float, kBins>& grDb, std::array<bool, kBins>& valid) const
    {
        juce::ScopedLock sl (m_lock);
        for (int b = 0; b < kBins; ++b)
        {
            grDb [(size_t) b] = m_grDb[(size_t) b];
            valid[(size_t) b] = (m_valid[(size_t) b] != 0);
        }
    }

    void reset()
    {
        juce::ScopedLock sl (m_lock);
        m_grDb.fill (0.0f);
        m_valid.fill (0);
        m_sumSqPre = m_sumSqPost = 0.0;
        m_winCount = 0;
        m_pos = 0;
    }

private:
    double                        m_sumSqPre  = 0.0;
    double                        m_sumSqPost = 0.0;
    int                           m_winCount  = 0;
    uint32_t                      m_pos = 0;     // current cycle position (samples)
    std::array<float,   kBins>    m_grDb {};
    std::array<uint8_t, kBins>    m_valid {};
    mutable juce::CriticalSection m_lock;
};

} // namespace pns
