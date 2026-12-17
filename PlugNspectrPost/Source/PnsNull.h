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

    so the gain is re-fitted from the whole average (least squares over
    20 Hz..20 kHz, g = sum Re(Pxy) / sum Pxx) and the average stays valid
    instead of mixing frames taken at different gains.

    What goes into the average:
    - Only frames whose every sample had real, current Pre. The caller marks
      a block invalid when its aligned Pre was zero-filled (a missed Pre
      block) or written under another channel mode; every frame that
      overlaps it is dropped. One glitch would otherwise cap the null for good.
    - Not frames where Pre is silent (a stopped transport). Post may still
      sound then (a reverb tail, noise), and counting it would wash the
      null out within seconds of pressing stop.
    - A running mean over the first kMaxAvgFrames frames, then an exponential
      average with that length (about 5.5 s at 48 kHz), so a change to the
      plugin under test shows within seconds.

    The time-domain difference (for listening, backlog #53) uses its own,
    fast gain fit (a few frames, about 0.35 s at 48 kHz), so it follows a
    change to the plugin within a fraction of a second while the measured
    null keeps its longer average. It is ramped across each block so a new
    fit doesn't click. push() reports whether the block's difference is real
    ("live": valid Pre, a fit since the session started, no lag change in
    the block); the caller fades it in and out on that. startSession()
    forgets the gain, so a new session never plays the previous chain's
    gain; reset() and a lag change restart the average but keep it.

    Threads: push() on the audio thread (owns the frame buffers, m_pos and
    every reset); getResult() and reset() from any thread. The audio thread
    only try-locks; the reader copies under the lock and computes outside it.
  ==============================================================================
*/
#pragma once

#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

namespace pns
{

class NullEngine
{
public:
    static constexpr int    kFftOrder     = 13;              // 8192 points
    static constexpr int    kFftSize      = 1 << kFftOrder;
    static constexpr int    kHop          = kFftSize / 2;    // 50 % overlap
    static constexpr int    kNumBins      = kFftSize / 2 + 1;
    static constexpr int    kMaxAvgFrames = 64;
    static constexpr double kFloorDb      = -200.0;          // reported when nothing is left
    static constexpr double kSilence      = 1e-14;           // frame mean square below this is silence (-140 dBFS)
    static constexpr int    kListenFitFrames = 4;            // the listening gain's average (~0.35 s at 48 kHz)

    struct Result
    {
        int    frames      = 0;         // frames in the average since the last reset
        double sampleRate  = 48000.0;
        bool   signalPresent = false;   // Pre and Post both had level in the band
        double gain        = 1.0;       // fitted Post/Pre gain (linear, can be negative)
        double gainDb      = 0.0;       // of |gain|
        bool   polarityInverted = false;
        double nullDepthDb = 0.0;       // residual / Post power, 20 Hz..20 kHz
        double residualDbfs = kFloorDb; // residual level over the band, dB re full-scale sine
        double postDbfs     = kFloorDb; // Post level over the band, same reference
        int    alignLag    = 0;         // the lag the average was taken at
        // Per bin, 0..kNumBins-1 (bin k is k * sampleRate / kFftSize Hz):
        std::vector<float> residualDb;  // residual power, dB re full-scale sine
        std::vector<float> relativeDb;  // residual / Pre: |H - g| for a linear plugin H
        // Null depth per band (kBandNames, edges kBandEdgesHz), residual /
        // Post; bandValid false where Post has nothing in the band.
        std::array<double, 3> bandDepthDb { 0.0, 0.0, 0.0 };
        std::array<bool, 3>   bandValid   { false, false, false };
    };
    static constexpr const char* kBandNames[3]   = { "Lows", "Mids", "Highs" };
    static constexpr double      kBandEdgesHz[4] = { 20.0, 250.0, 4000.0, 20000.0 };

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
        // A full-scale sine's bin holds (sum(w) / 2)^2: reference per-bin
        // levels to it so a 0 dBFS sine reads 0 dB.
        const double wSum = kFftSize * 0.5;
        m_sineRef = 0.25 * wSum * wSum;
        m_winPow  = winPow;
        m_pxx.assign ((size_t) kNumBins, 0.0);
        m_pyy.assign ((size_t) kNumBins, 0.0);
        m_rxy.assign ((size_t) kNumBins, 0.0);
    }

    // Message thread (prepareToPlay). The clear itself happens on the audio
    // thread at its next push; until then getResult reads as empty.
    void prepare (double sampleRate)
    {
        {
            const juce::SpinLock::ScopedLockType sl (m_lock);
            m_sr = sampleRate > 0.0 ? sampleRate : 48000.0;
        }
        startSession();
    }

    // Any thread. Taken by the next push; getResult reads as empty meanwhile.
    // The listening gain is kept (Start over, a channel switch).
    void reset() { m_resetPending.store (true); }

    // Any thread: reset() and forget the gain too, so the difference isn't
    // live until the first fit of the new session.
    void startSession() { m_forgetGain.store (true); m_resetPending.store (true); }

    // Any thread: a gain has been fitted since the session started.
    bool hasFit() const { return m_fitted.load(); }

    // Audio thread. `preAligned` is Pre already delayed to line up with
    // `post`, by `alignLag` samples (a change restarts the average).
    // `valid` is false when any of these aligned Pre samples is not real,
    // current Pre; it keeps the block out of the average. `real` (may be
    // null: every sample as `valid`) says it per sample. `diffOut` (may be
    // null) gets post - g * preAligned (also before a fit), or silence where
    // Pre isn't real: never Post itself. Returns whether g is real for this
    // block: fitted this session, and the lag unchanged (a new lag jumps the
    // aligned Pre, so the whole block is silence).
    bool push (const float* preAligned, const float* post, int n, int alignLag, bool valid, float* diffOut,
               const uint8_t* real = nullptr)
    {
        // Forgetting the gain needs no lock: the audio thread owns it. Taken
        // here, not with the clear below, so a lost try-lock can't play the
        // old gain for a block.
        if (m_forgetGain.exchange (false))
        {
            m_fitted.store (false);
            m_gainLive.store (1.0);
            m_gainOut = 1.0f;
            m_fastXY = 0.0; m_fastXX = 0.0; m_fastFrames = 0;
        }
        // A new lag jumps the aligned Pre: this block's difference isn't real.
        const bool lagJump = alignLag != m_lag;
        if (lagJump) valid = false;
        if (m_resetPending.load() || alignLag != m_lag)
        {
            const juce::SpinLock::ScopedTryLockType sl (m_lock);
            if (sl.isLocked())
            {
                clearLocked();
                m_lag = alignLag;
                m_pos = 0;
                m_dirty = 0;
                m_resetPending.store (false);
            }
            else
            {
                m_resetPending.store (true);   // retry next block; accumulate nothing meanwhile
            }
        }
        const bool accumulate = ! m_resetPending.load();
        // Every frame that overlaps this block is dropped: frames ending up to
        // kFftSize - 1 samples after its last sample.
        if (! valid) m_dirty = kFftSize + n;

        const float g1 = (float) m_gainLive.load();
        const bool  live = ! lagJump && m_fitted.load();
        // On the first fit, start on it rather than ramping from the
        // forgotten gain inside the first block.
        const float g0 = (live && ! m_liveLast) ? g1 : m_gainOut;
        m_liveLast = live;
        for (int i = 0; i < n; ++i)
        {
            if (diffOut != nullptr)
            {
                const bool r = lagJump ? false : (real != nullptr ? real[i] != 0 : valid);
                diffOut[i] = r ? post[i] - (g0 + (g1 - g0) * (float) (i + 1) / (float) n) * preAligned[i]
                               : 0.0f;   // never Post itself where Pre is missing
            }

            m_pre[(size_t) m_pos]  = preAligned[i];
            m_post[(size_t) m_pos] = post[i];
            if (m_dirty > 0) --m_dirty;
            if (++m_pos == kFftSize)
            {
                if (accumulate && m_dirty == 0) analyseFrame();
                std::copy (m_pre.begin() + kHop,  m_pre.end(),  m_pre.begin());
                std::copy (m_post.begin() + kHop, m_post.end(), m_post.begin());
                m_pos = kFftSize - kHop;
            }
        }
        m_gainOut = g1;
        return live;
    }

    // Any thread.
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
        if (m_resetPending.load()) sn.frames = 0;   // what is there is from before the reset
        out.frames     = sn.frames;
        out.sampleRate = sn.sr;
        out.alignLag   = sn.lag;
        out.gain = 1.0; out.gainDb = 0.0; out.polarityInverted = false;
        out.nullDepthDb = 0.0; out.signalPresent = false;
        out.residualDbfs = out.postDbfs = kFloorDb;
        out.bandDepthDb = { 0.0, 0.0, 0.0 };
        out.bandValid   = { false, false, false };
        if (sn.frames == 0) return;

        const auto [k0, k1] = bandBins (sn.sr);
        double preBand = 0.0, postBand = 0.0;
        for (int k = k0; k <= k1; ++k) { preBand += sn.pxx[(size_t) k]; postBand += sn.pyy[(size_t) k]; }
        out.postDbfs      = toDb (postBand * toMeanSquare() / 0.5);
        out.signalPresent = preBand > 0.0 && postBand > 0.0;
        if (! out.signalPresent) return;   // nothing to fit: no gain, no null to report

        const double g = fittedGain (sn.pxx, sn.rxy, k0, k1);
        out.gain   = g;
        out.gainDb = g != 0.0 ? 20.0 * std::log10 (std::abs (g)) : kFloorDb;
        out.polarityInverted = g < 0.0;

        double resBand = 0.0;
        std::array<double, 3> resB { 0.0, 0.0, 0.0 }, postB { 0.0, 0.0, 0.0 };
        const double binHz = sn.sr / kFftSize;
        for (int k = 0; k < kNumBins; ++k)
        {
            // Rounding can take an exact null's residual a hair below zero.
            const double res = juce::jmax (0.0, sn.pyy[(size_t) k] - 2.0 * g * sn.rxy[(size_t) k] + g * g * sn.pxx[(size_t) k]);
            const double pxx = sn.pxx[(size_t) k];
            out.residualDb[(size_t) k] = (float) toDb (res / m_sineRef);
            out.relativeDb[(size_t) k] = (float) (pxx > 0.0 ? toDb (res / pxx) : kFloorDb);
            if (k >= k0 && k <= k1) resBand += res;
            const double f = k * binHz;
            for (int b = 0; b < 3; ++b)
                if (f >= kBandEdgesHz[b] && f < kBandEdgesHz[b + 1])
                {
                    resB[(size_t) b]  += res;
                    postB[(size_t) b] += sn.pyy[(size_t) k];
                }
        }
        for (size_t b = 0; b < 3; ++b)
        {
            out.bandValid[b]   = postB[b] > 0.0;
            out.bandDepthDb[b] = out.bandValid[b] ? toDb (resB[b] / postB[b]) : 0.0;
        }
        out.residualDbfs = toDb (resBand * toMeanSquare() / 0.5);
        out.nullDepthDb  = toDb (resBand / postBand);
    }

private:
    struct Snapshot
    {
        std::vector<double> pxx, pyy, rxy;
        int frames = 0, lag = 0;
        double sr = 48000.0;
    };

    static bool allFinite (const std::vector<float>& v)
    {
        return std::all_of (v.begin(), v.end(), [] (float x) { return std::isfinite (x); });
    }

    static double toDb (double p) { return p > 0.0 ? juce::jmax (kFloorDb, 10.0 * std::log10 (p)) : kFloorDb; }

    // Band power (sum of one-sided bins) to the time signal's mean square:
    // Parseval with the window's power, x2 for the negative frequencies.
    double toMeanSquare() const { return 2.0 / ((double) kFftSize * m_winPow); }

    // The 20 Hz..20 kHz band (to Nyquist when lower), in bins.
    static std::pair<int, int> bandBins (double sr)
    {
        const double binHz = sr / kFftSize;
        const int k0 = juce::jlimit (1, kNumBins - 1, (int) std::ceil  (20.0 / binHz));
        const int k1 = juce::jlimit (k0, kNumBins - 1, (int) std::floor (juce::jmin (20000.0, 0.5 * sr) / binHz));
        return { k0, k1 };
    }

    // Least-squares Post/Pre gain over the band.
    static double fittedGain (const std::vector<double>& pxx, const std::vector<double>& rxy, int k0, int k1)
    {
        double sxy = 0.0, sxx = 0.0;
        for (int k = k0; k <= k1; ++k) { sxy += rxy[(size_t) k]; sxx += pxx[(size_t) k]; }
        return sxx > 0.0 ? sxy / sxx : 1.0;
    }

    // Under m_lock. The listening gain is kept, so the difference doesn't
    // jump on a Start over or a channel switch.
    void clearLocked()
    {
        std::fill (m_pxx.begin(), m_pxx.end(), 0.0);
        std::fill (m_pyy.begin(), m_pyy.end(), 0.0);
        std::fill (m_rxy.begin(), m_rxy.end(), 0.0);
        m_frames = 0;
    }

    void analyseFrame()
    {
        double msPre = 0.0, msPost = 0.0;
        for (int i = 0; i < kFftSize; ++i)
        {
            msPre  += (double) m_pre[(size_t) i]  * m_pre[(size_t) i];
            msPost += (double) m_post[(size_t) i] * m_post[(size_t) i];
            m_work[(size_t) i]     = m_pre[(size_t) i]  * m_win[(size_t) i];
            m_workPost[(size_t) i] = m_post[(size_t) i] * m_win[(size_t) i];
        }
        if (msPre / kFftSize < kSilence) return;   // Pre silent: transport stopped, hold the reading

        std::fill (m_work.begin() + kFftSize, m_work.end(), 0.0f);
        std::fill (m_workPost.begin() + kFftSize, m_workPost.end(), 0.0f);
        m_fft.performRealOnlyForwardTransform (m_work.data(), true);
        m_fft.performRealOnlyForwardTransform (m_workPost.data(), true);
        // A NaN or Inf from the plugin, or a level so huge the float FFT
        // overflows (#138): leave the frame out of the listening gain and the
        // average alike, or it stays in both for good.
        if (! allFinite (m_work) || ! allFinite (m_workPost)) return;

        // The listening gain: this frame's band sums, averaged over only a
        // few frames, so it re-fits quickly when the plugin changes.
        // Before the try-lock: a frame the reader makes us skip must still
        // update it. (m_sr only changes in prepare, with audio stopped.)
        const auto [k0, k1] = bandBins (m_sr);
        double fxy = 0.0, fxx = 0.0;
        for (int k = k0; k <= k1; ++k)
        {
            const double xr = m_work[(size_t) (2 * k)],     xi = m_work[(size_t) (2 * k + 1)];
            const double yr = m_workPost[(size_t) (2 * k)], yi = m_workPost[(size_t) (2 * k + 1)];
            fxy += xr * yr + xi * yi;
            fxx += xr * xr + xi * xi;
        }
        ++m_fastFrames;
        const double af = 1.0 / juce::jmin (m_fastFrames, kListenFitFrames);
        m_fastXY += af * (fxy - m_fastXY);
        m_fastXX += af * (fxx - m_fastXX);
        if (m_fastXX > 0.0)
        {
            m_gainLive.store (m_fastXY / m_fastXX);
            m_fitted.store (true);
        }

        // The reader holds the lock only to copy; skip the frame rather than wait.
        const juce::SpinLock::ScopedTryLockType sl (m_lock);
        if (! sl.isLocked()) return;
        ++m_frames;
        const double a = 1.0 / juce::jmin (m_frames, kMaxAvgFrames);
        for (int k = 0; k < kNumBins; ++k)
        {
            const double xr = m_work[(size_t) (2 * k)],     xi = m_work[(size_t) (2 * k + 1)];
            const double yr = m_workPost[(size_t) (2 * k)], yi = m_workPost[(size_t) (2 * k + 1)];
            m_pxx[(size_t) k] += a * (xr * xr + xi * xi - m_pxx[(size_t) k]);
            m_pyy[(size_t) k] += a * (yr * yr + yi * yi - m_pyy[(size_t) k]);
            m_rxy[(size_t) k] += a * (xr * yr + xi * yi - m_rxy[(size_t) k]);
        }
    }

    juce::dsp::FFT      m_fft { kFftOrder };
    // Audio thread only:
    std::vector<float>  m_pre, m_post, m_work, m_workPost, m_win;
    int                 m_pos = 0;
    int                 m_dirty = 0;           // samples until a frame may be used again
    float               m_gainOut = 1.0f;      // gain at the end of the last block's difference
    bool                m_liveLast = false;    // the last block's difference was real
    double              m_fastXY = 0.0, m_fastXX = 0.0;   // the listening gain's band sums
    int                 m_fastFrames = 0;
    double              m_sineRef = 1.0, m_winPow = 1.0;

    mutable juce::SpinLock m_lock;
    std::vector<double> m_pxx, m_pyy, m_rxy;   // guarded by m_lock: averages per frame
    int                 m_frames = 0;          // guarded by m_lock
    int                 m_lag = 0;             // written by the audio thread under m_lock
    double              m_sr = 48000.0;        // guarded by m_lock
    std::atomic<double> m_gainLive { 1.0 };
    std::atomic<bool>   m_resetPending { true };
    std::atomic<bool>   m_forgetGain { true };   // set by reset(): the next clear also drops the gain
    std::atomic<bool>   m_fitted { false };      // a gain fitted since the last reset
};

//==============================================================================
// The null view's headline, in words (backlog #53). `depthDb` is what it
// quotes; identical Pre and Post (a null below kIdenticalDb) say so.
struct NullHeadline
{
    juce::String text;
    bool   hasDepth = false;
    double depthDb  = 0.0;
};

static constexpr double kNullIdenticalDb = -90.0;
static constexpr double kNullTransparentDb = -60.0;
static constexpr double kNullSubtleDb = -20.0;

inline NullHeadline nullHeadline (const NullEngine::Result& r)
{
    NullHeadline h;
    if (r.frames == 0 || ! r.signalPresent)
    {
        h.text = "Play some audio  -  this shows what the plugin changes: Post minus Pre, matched in delay and level";
        return h;
    }
    h.hasDepth = true;
    h.depthDb  = r.nullDepthDb;
    const juce::String num = juce::String (juce::roundToInt (r.nullDepthDb)) + " dB";

    juce::StringArray matched;
    if (std::abs (r.gainDb) >= 0.05)
        matched.add (juce::String (r.gainDb, 1) + " dB level match");
    if (r.polarityInverted)
        matched.add ("a polarity flip");
    const juce::String after = matched.isEmpty() ? juce::String()
                                                 : ", after a " + matched.joinIntoString (" and ");

    if (r.nullDepthDb <= kNullIdenticalDb)
    {
        h.text = "Nulls to " + num + "  -  Post is identical to Pre" + after;
        return h;
    }
    // Where the plugin changes the sound most: the shallowest band.
    int worst = -1;
    for (int b = 0; b < 3; ++b)
        if (r.bandValid[(size_t) b] && (worst < 0 || r.bandDepthDb[(size_t) b] > r.bandDepthDb[(size_t) worst]))
            worst = b;
    const juce::String where = worst >= 0 ? juce::String ("; most in the ") + NullEngine::kBandNames[worst]
                                            + " (" + juce::String (juce::roundToInt (r.bandDepthDb[(size_t) worst])) + " dB)"
                                          : juce::String();
    if (r.nullDepthDb <= kNullTransparentDb)
        h.text = "Nulls to " + num + "  -  practically no change" + after;
    else if (r.nullDepthDb <= kNullSubtleDb)
        h.text = "Nulls to " + num + "  -  a small change" + after + where;
    else
        h.text = "Nulls only to " + num + "  -  the plugin clearly changes the sound" + after + where;
    return h;
}

} // namespace pns
