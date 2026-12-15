/*
  ==============================================================================
    PnsNull.h - null (difference) measurement: Post minus delay- and
    gain-matched Pre (kevin-jenkins/biltroy-bench-backlog#51).

    Pre arrives already delayed by the processor's alignment lag (the same
    m_anaPreAligned the EQ and dynamics engines read), so this engine only
    matches gain and measures what is left.

    Spectra are averaged as auto- and cross-spectra, not as the spectrum of a
    time-domain residual. For any gain g the residual power in a bin is

        |Y - gX|^2 = Pyy - 2 g Re(Pxy) + g^2 Pxx

    so the gain can be re-fitted from all frames so far (least squares,
    g = sum Re(Pxy) / sum Pxx over the band) and the whole average stays valid,
    instead of mixing frames taken with different gains.

    The time-domain difference (for listening, S2) uses the latest fitted gain.

    No JUCE GUI dependency; driven from the audio thread, read from any thread.
  ==============================================================================
*/
#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

namespace pns
{

class NullEngine
{
public:
    static constexpr int    kFftOrder = 13;                 // 8192 points
    static constexpr int    kFftSize  = 1 << kFftOrder;
    static constexpr int    kHop      = kFftSize / 2;       // 50 % overlap
    static constexpr int    kNumBins  = kFftSize / 2 + 1;
    static constexpr double kFloorDb  = -200.0;             // reported when nothing is left

    struct Result
    {
        int    frames      = 0;        // frames averaged since the last reset
        double sampleRate  = 48000.0;
        double gain        = 1.0;      // fitted Post/Pre gain (linear)
        double gainDb      = 0.0;      // of |gain|
        bool   polarityInverted = false; // the fit needed a negative gain
        double nullDepthDb = 0.0;      // residual / Post power, 20 Hz..20 kHz
        double residualDbfs = kFloorDb;// residual level, 20 Hz..20 kHz, dBFS (sine-referenced RMS)
        double postDbfs     = kFloorDb;// Post level over the same band
        int    alignLag    = 0;        // the lag the average was taken at
        // Per bin, 0..kNumBins-1 (bin k is k * sampleRate / kFftSize Hz):
        std::vector<float> residualDb;   // residual power, dB re full-scale sine
        std::vector<float> relativeDb;   // residual / Pre: |H - g| for a linear plugin H
    };

    NullEngine()
    {
        m_pre.resize ((size_t) kFftSize, 0.0f);
        m_post.resize ((size_t) kFftSize, 0.0f);
        m_work.resize ((size_t) (2 * kFftSize), 0.0f);
        m_workPost.resize ((size_t) (2 * kFftSize), 0.0f);
        m_win.resize ((size_t) kFftSize);
        double winPow = 0.0;
        for (int i = 0; i < kFftSize; ++i)
        {
            const double w = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / kFftSize);
            m_win[(size_t) i] = (float) w;
            winPow += w * w;
        }
        // One-sided power of a full-scale sine lands as (A^2 N^2 / 4) * mean(w)^2
        // in its bin; reference levels so a 0 dBFS sine reads 0 dB.
        const double wSum = kFftSize * 0.5;
        m_sineRef = 0.25 * wSum * wSum;
        m_noiseNorm = winPow;   // for band power: sum over bins / (N * mean(w^2))
        m_pxx.assign ((size_t) kNumBins, 0.0);
        m_pyy.assign ((size_t) kNumBins, 0.0);
        m_rxy.assign ((size_t) kNumBins, 0.0);
    }

    void prepare (double sampleRate)
    {
        const juce::SpinLock::ScopedLockType sl (m_lock);
        m_sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        clearLocked();
    }

    // Any thread. Taken by the next push, so the audio thread never blocks.
    void reset() { m_resetPending.store (true); }

    // Audio thread. `preAligned` is Pre already delayed to line up with
    // `post`; `alignLag` is that delay, so a lag change restarts the average.
    // `diffOut` (may be null) receives post - g * preAligned for these samples.
    void push (const float* preAligned, const float* post, int n, int alignLag, float* diffOut)
    {
        if (m_resetPending.exchange (false) || alignLag != m_lag)
        {
            const juce::SpinLock::ScopedTryLockType sl (m_lock);
            if (sl.isLocked()) { clearLocked(); m_lag = alignLag; }
            else { m_resetPending.store (true); }
        }

        const float g = (float) m_gainLive.load();
        for (int i = 0; i < n; ++i)
        {
            if (diffOut != nullptr)
                diffOut[i] = post[i] - g * preAligned[i];

            m_pre[(size_t) m_pos]  = preAligned[i];
            m_post[(size_t) m_pos] = post[i];
            if (++m_pos == kFftSize)
            {
                analyseFrame();
                // Keep the second half as the start of the next frame.
                std::copy (m_pre.begin() + kHop,  m_pre.end(),  m_pre.begin());
                std::copy (m_post.begin() + kHop, m_post.end(), m_post.begin());
                m_pos = kFftSize - kHop;
            }
        }
    }

    // Any thread. Copies the sums under the lock (no allocation there, so the
    // audio thread's try-lock rarely misses) and does the maths outside it.
    void getResult (Result& out) const
    {
        Snapshot sn;
        sn.pxx.resize ((size_t) kNumBins); sn.pyy.resize ((size_t) kNumBins); sn.rxy.resize ((size_t) kNumBins);
        out.residualDb.assign ((size_t) kNumBins, (float) kFloorDb);
        out.relativeDb.assign ((size_t) kNumBins, (float) kFloorDb);
        {
            const juce::SpinLock::ScopedLockType sl (m_lock);
            std::copy (m_pxx.begin(), m_pxx.end(), sn.pxx.begin());
            std::copy (m_pyy.begin(), m_pyy.end(), sn.pyy.begin());
            std::copy (m_rxy.begin(), m_rxy.end(), sn.rxy.begin());
            sn.frames = m_frames; sn.sr = m_sr; sn.lag = m_lag;
        }
        out.frames     = sn.frames;
        out.sampleRate = sn.sr;
        out.alignLag   = sn.lag;
        if (sn.frames == 0)
        {
            out.gain = 1.0; out.gainDb = 0.0; out.polarityInverted = false; out.nullDepthDb = 0.0;
            out.residualDbfs = out.postDbfs = kFloorDb;
            return;
        }

        const auto [k0, k1] = bandBins (sn.sr);
        const double g = fittedGain (sn.pxx, sn.rxy, k0, k1);
        out.gain   = g;
        out.gainDb = g != 0.0 ? 20.0 * std::log10 (std::abs (g)) : kFloorDb;
        out.polarityInverted = g < 0.0;

        double resBand = 0.0, postBand = 0.0;
        const double inv = 1.0 / sn.frames;
        for (int k = 0; k < kNumBins; ++k)
        {
            const double res = juce::jmax (0.0, sn.pyy[(size_t) k] - 2.0 * g * sn.rxy[(size_t) k] + g * g * sn.pxx[(size_t) k]) * inv;
            const double pxx = sn.pxx[(size_t) k] * inv;
            out.residualDb[(size_t) k] = (float) toDb (res / m_sineRef);
            out.relativeDb[(size_t) k] = (float) (pxx > 0.0 ? toDb (res / pxx) : kFloorDb);
            if (k >= k0 && k <= k1)
            {
                resBand  += res;
                postBand += sn.pyy[(size_t) k] * inv;
            }
        }
        // Band power as the mean square of a time signal: Parseval with the
        // window's power, one-sided (x2), referenced to a full-scale sine (0.5).
        const double toMs = 2.0 / ((double) kFftSize * m_noiseNorm);
        out.residualDbfs = toDb (resBand  * toMs / 0.5);
        out.postDbfs     = toDb (postBand * toMs / 0.5);
        out.nullDepthDb  = postBand > 0.0 ? toDb (resBand / postBand) : 0.0;
    }

private:
    static double toDb (double p) { return p > 0.0 ? juce::jmax (kFloorDb, 10.0 * std::log10 (p)) : kFloorDb; }

    struct Snapshot
    {
        std::vector<double> pxx, pyy, rxy;
        int frames = 0, lag = 0;
        double sr = 48000.0;
    };

    // The 20 Hz..20 kHz band (to Nyquist when lower), in bins.
    static std::pair<int, int> bandBins (double sr)
    {
        const double binHz = sr / kFftSize;
        const int k0 = juce::jlimit (1, kNumBins - 1, (int) std::ceil  (20.0 / binHz));
        const int k1 = juce::jlimit (k0, kNumBins - 1, (int) std::floor (juce::jmin (20000.0, 0.5 * sr) / binHz));
        return { k0, k1 };
    }

    // Least-squares Post/Pre gain over the band. Rounding can take an exact
    // null's residual a hair below zero; callers clamp it.
    static double fittedGain (const std::vector<double>& pxx, const std::vector<double>& rxy, int k0, int k1)
    {
        double sxy = 0.0, sxx = 0.0;
        for (int k = k0; k <= k1; ++k) { sxy += rxy[(size_t) k]; sxx += pxx[(size_t) k]; }
        return sxx > 0.0 ? sxy / sxx : 1.0;
    }

    void clearLocked()
    {
        std::fill (m_pxx.begin(), m_pxx.end(), 0.0);
        std::fill (m_pyy.begin(), m_pyy.end(), 0.0);
        std::fill (m_rxy.begin(), m_rxy.end(), 0.0);
        m_frames = 0;
        m_pos = 0;
        m_gainLive.store (1.0);
    }

    void analyseFrame()
    {
        for (int i = 0; i < kFftSize; ++i)
        {
            m_work[(size_t) i]     = m_pre[(size_t) i]  * m_win[(size_t) i];
            m_workPost[(size_t) i] = m_post[(size_t) i] * m_win[(size_t) i];
        }
        std::fill (m_work.begin() + kFftSize, m_work.end(), 0.0f);
        std::fill (m_workPost.begin() + kFftSize, m_workPost.end(), 0.0f);
        m_fft.performRealOnlyForwardTransform (m_work.data(), true);
        m_fft.performRealOnlyForwardTransform (m_workPost.data(), true);

        // The reader holds the lock only to copy; skip the frame rather than wait.
        const juce::SpinLock::ScopedTryLockType sl (m_lock);
        if (! sl.isLocked()) return;
        for (int k = 0; k < kNumBins; ++k)
        {
            const double xr = m_work[(size_t) (2 * k)],     xi = m_work[(size_t) (2 * k + 1)];
            const double yr = m_workPost[(size_t) (2 * k)], yi = m_workPost[(size_t) (2 * k + 1)];
            m_pxx[(size_t) k] += xr * xr + xi * xi;
            m_pyy[(size_t) k] += yr * yr + yi * yi;
            m_rxy[(size_t) k] += xr * yr + xi * yi;
        }
        ++m_frames;
        const auto [k0, k1] = bandBins (m_sr);
        m_gainLive.store (fittedGain (m_pxx, m_rxy, k0, k1));
    }

    juce::dsp::FFT      m_fft { kFftOrder };
    std::vector<float>  m_pre, m_post, m_work, m_workPost, m_win;
    int                 m_pos = 0;
    int                 m_lag = 0;
    double              m_sineRef = 1.0, m_noiseNorm = 1.0;

    mutable juce::SpinLock m_lock;
    std::vector<double> m_pxx, m_pyy, m_rxy;   // guarded by m_lock
    int                 m_frames = 0;          // guarded by m_lock
    double              m_sr = 48000.0;        // guarded by m_lock
    std::atomic<double> m_gainLive { 1.0 };
    std::atomic<bool>   m_resetPending { false };
};

} // namespace pns
