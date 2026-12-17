/*
  ==============================================================================
    PnsEqFrame.h  —  the EQ Curve's frame: its size (selectable, 16k by
    default), the FFT and Hann window both EQ engines use, and the bulk
    latency estimate from a cross-spectrum.

    Resizing holds resizeLock(); the audio thread only try-locks it and skips
    the EQ engines for that block (the measurement restarts anyway).
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

namespace pns
{
    class EqFrame
    {
    public:
        // Message thread, holding every EQ lock (resizeLock() included): n
        // points, a power of two.
        void resize (int n)
        {
            m_n = n;
            m_fft    = std::make_unique<juce::dsp::FFT> (juce::roundToInt (std::log2 ((double) n)));
            m_window = std::make_unique<juce::dsp::WindowingFunction<float>> ((size_t) n,
                           juce::dsp::WindowingFunction<float>::hann);
            m_ifft.assign ((size_t) (2 * n), 0.0f);
        }

        // Written under every EQ lock; read without one by the UI and the state.
        int size() const { return m_n; }
        int bins() const { return m_n / 2 + 1; }

        juce::dsp::FFT&                      fft()    { return *m_fft; }
        juce::dsp::WindowingFunction<float>& window() { return *m_window; }
        juce::SpinLock&                      resizeLock() { return m_resizeLock; }

        // PHAT (phase-transform) weighting → unit-magnitude cross-spectrum, whose
        // inverse FFT is a sharp correlation peak at the bulk delay. re and im
        // are conj(Pre)·Post over bins(). peakOut, if given, gets the peak's
        // height, to compare paths. The caller holds the EQ work lock: the
        // scratch is shared.
        int phatLatency (const double* re, const double* im, float* peakOut = nullptr)
        {
            const int N = m_n;
            for (int k = 0; k <= N / 2; ++k)
            {
                const double mag = std::sqrt (re[k] * re[k] + im[k] * im[k]);
                const auto K = (size_t) k;
                if (mag > 1.0e-12)
                {
                    m_ifft[K * 2]     = (float) (re[k] / mag);
                    m_ifft[K * 2 + 1] = (float) (im[k] / mag);
                }
                else { m_ifft[K * 2] = 0.0f; m_ifft[K * 2 + 1] = 0.0f; }
            }

            m_fft->performRealOnlyInverseTransform (m_ifft.data());

            int   peak = 0;
            float best = -1.0f;
            for (int n = 0; n < N; ++n)
            {
                const float v = std::abs (m_ifft[(size_t) n]);
                if (v > best) { best = v; peak = n; }
            }
            if (peakOut != nullptr) *peakOut = best;   // compare between calls only
            // Indices past N/2 are negative lags; Post lagging Pre (causal) is positive.
            return (peak <= N / 2) ? peak : peak - N;
        }

    private:
        std::atomic<int>                                     m_n { 0 };
        std::unique_ptr<juce::dsp::FFT>                      m_fft;
        std::unique_ptr<juce::dsp::WindowingFunction<float>> m_window;
        std::vector<float>                                   m_ifft;   // 2·size()
        juce::SpinLock                                       m_resizeLock;
    };
}
