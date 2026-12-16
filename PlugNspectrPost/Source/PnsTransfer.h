/*
  ==============================================================================
    PnsTransfer.h
    The Compression tab's transfer curve: output level against input level.

    Pre plays a tone whose level ramps; Post's windowed RMS of the aligned Pre
    (input) and of Post (output) gives one point per window, binned by input
    level and exponentially averaged per bin.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <array>
#include <cmath>
#include <cstdint>

namespace pns
{

class TransferEngine
{
public:
    // Input range and resolution of the curve.
    static constexpr float kMinDb = -60.0f;
    static constexpr float kBinW  = 0.5f;
    static constexpr int   kBins  = 121;
    static constexpr int   kWin   = 2048;   // RMS window, samples

    // Audio thread.
    void push (const float* pre, const float* post, int n)
    {
        if (pre == nullptr || post == nullptr) return;
        constexpr double kDecay = 0.9;

        for (int i = 0; i < n; ++i)
        {
            m_sumSqPre  += (double) pre [i] * pre [i];
            m_sumSqPost += (double) post[i] * post[i];

            if (++m_winCount < kWin) continue;

            const double preRms  = std::sqrt (m_sumSqPre  / kWin);
            const double postRms = std::sqrt (m_sumSqPost / kWin);
            m_sumSqPre = m_sumSqPost = 0.0;
            m_winCount = 0;

            const double inDb  = 20.0 * std::log10 (juce::jmax (preRms,  1.0e-7));
            const double outDb = 20.0 * std::log10 (juce::jmax (postRms, 1.0e-7));
            if (inDb < kMinDb || inDb > 0.0) continue;

            const int b = juce::jlimit (0, kBins - 1,
                                        (int) std::lround ((inDb - kMinDb) / kBinW));

            juce::ScopedLock sl (m_lock);
            if (m_valid[b]) m_outDb[b] = (float) (m_outDb[b] * kDecay + outDb * (1.0 - kDecay));
            else          { m_outDb[b] = (float) outDb; m_valid[b] = 1; }
        }
    }

    // The averaged output level per input bin, and which bins have one.
    void read (std::array<float, kBins>& outDb, std::array<bool, kBins>& valid) const
    {
        juce::ScopedLock sl (m_lock);
        for (int b = 0; b < kBins; ++b)
        {
            outDb[(size_t) b] = m_outDb[(size_t) b];
            valid[(size_t) b] = (m_valid[(size_t) b] != 0);
        }
    }

    void reset()
    {
        juce::ScopedLock sl (m_lock);
        m_outDb.fill (0.0f);
        m_valid.fill (0);
        m_sumSqPre = m_sumSqPost = 0.0;
        m_winCount = 0;
    }

private:
    double                       m_sumSqPre  = 0.0;
    double                       m_sumSqPost = 0.0;
    int                          m_winCount  = 0;
    std::array<float,   kBins>   m_outDb {};
    std::array<uint8_t, kBins>   m_valid {};
    mutable juce::CriticalSection m_lock;
};

} // namespace pns
