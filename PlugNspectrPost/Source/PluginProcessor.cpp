/*
  ==============================================================================
    PlugNspectrPost  –  PluginProcessor.cpp
  ==============================================================================
*/

#include "PluginProcessor.h"
#ifndef PNS_HEADLESS_TESTS          // editor-free in the unit-test target
#include "PluginEditor.h"
#endif

#include <cstring>
#include <cmath>

//==============================================================================
PlugNspectrPostProcessor::PlugNspectrPostProcessor()
#ifndef JucePlugin_PreferredChannelConfigurations
    : AudioProcessor (BusesProperties()
                     .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                     .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
#endif
{
    setEqFftSize (kEqFftDefault);
}

PlugNspectrPostProcessor::~PlugNspectrPostProcessor()
{
    if (m_eqWorker != nullptr)
    {
        m_eqWorker->signalThreadShouldExit();
        m_eqWake.signal();
        m_eqWorker->stopThread (2000);
    }
    m_ipc.close();
}

//==============================================================================
void PlugNspectrPostProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    m_ipc.open();          // create-or-open the IPC segment, off the audio thread
    m_measSampleRate = sampleRate;
    m_null.prepare (sampleRate);
    if (m_eqWorker == nullptr)
    {
        m_eqWorker = std::make_unique<EqWorker> (*this);
        m_eqWorker->startThread();
    }

    // The ring is a fixed size independent of the host block size — that
    // independence is the point, so there is no samplesPerBlock-derived
    // allocation here any more.
    juce::ignoreUnused (samplesPerBlock);
    {
        juce::ScopedLock sl (m_captureLock);
        // 3 channels: 0 = derived analysis signal (waveform / oscilloscope),
        // 1 = raw L, 2 = raw R (goniometer on the Stereo tab).
        m_capRingPre .setSize (kCaptureChannels, kCaptureRingLen, false, true, false);
        m_capRingPost.setSize (kCaptureChannels, kCaptureRingLen, false, true, false);
        m_capRingPre .clear();
        m_capRingPost.clear();
        m_capWritePos = 0;
    }

    resetMeasurement();
    resetStereoMeasurement();
    resetDynamics();
    resetEnvelope();
    {   // full wipe on (re)prepare — no ghost carried across a sample-rate change
        juce::ScopedLock sl (m_thdLock);
        m_thdPct.fill (0.0f); m_thdValid.fill (0); m_thdFresh.fill (0); m_thdPos = 0;
    }
    resetStereo();
    prepareHarmonics (sampleRate);
    m_stPrePos = m_stPostPos = 0;
    std::fill (m_alignRing.begin(),  m_alignRing.end(),  0.0f);
    std::fill (m_alignRingL.begin(), m_alignRingL.end(), 0.0f);
    std::fill (m_alignRingR.begin(), m_alignRingR.end(), 0.0f);
    m_alignWrite = 0;
    m_staleCount = 0;   // positions below 0 are stale by rule
    // Listening starts over from Post: a re-prepare forgets the gain, so the
    // difference must fade in again once the new session fits.
    m_listenMix = m_listenGate = 0.0f;
    m_listenCap = 1.0f;
    m_listenEnvPost = m_listenEnvDiff = 0.0f;
    m_appliedMode = -1;
    m_appliedLag  = 0;
    m_listenHold  = false;
    m_nullLive    = false;
}

void PlugNspectrPostProcessor::markStale (int64_t from, int64_t until) noexcept
{
    if (until < from) return;
    if (m_staleCount > 0 && from <= m_stale[(size_t) m_staleCount - 1].until + 1)
    {
        auto& last = m_stale[(size_t) m_staleCount - 1];
        last.from  = juce::jmin (last.from, from);
        last.until = juce::jmax (last.until, until);
        return;
    }
    if (m_staleCount == kMaxStaleRanges)
    {
        m_stale[(size_t) m_staleCount - 1].until = until;   // covers more, never less
        return;
    }
    m_stale[(size_t) m_staleCount++] = { from, until };
}

void PlugNspectrPostProcessor::dropStaleBefore (int64_t pos) noexcept
{
    int k = 0;
    while (k < m_staleCount && m_stale[(size_t) k].until < pos) ++k;
    if (k == 0) return;
    std::copy (m_stale.begin() + k, m_stale.begin() + m_staleCount, m_stale.begin());
    m_staleCount -= k;
}

bool PlugNspectrPostProcessor::staleWithin (int64_t from, int64_t until) const noexcept
{
    if (from < 0) return true;
    for (int k = 0; k < m_staleCount; ++k)
        if (m_stale[(size_t) k].from <= until && m_stale[(size_t) k].until >= from)
            return true;
    return false;
}

bool PlugNspectrPostProcessor::isStale (int64_t pos) const noexcept { return staleWithin (pos, pos); }

void PlugNspectrPostProcessor::releaseResources()
{
    m_ipc.close();
}

#ifndef JucePlugin_PreferredChannelConfigurations
bool PlugNspectrPostProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    return layouts.getMainOutputChannelSet() == layouts.getMainInputChannelSet();
}
#endif

//==============================================================================
void PlugNspectrPostProcessor::pushSamplesToAccum (
    const float* src, int count,
    std::array<float, kFftSize>& accum,
    int& pos,
    std::array<float, kNumSpecBins>& outSpectrum)
{
    for (int i = 0; i < count; ++i)
    {
        accum[pos++] = src[i];

        if (pos >= kFftSize)
        {
            pos = 0;

            std::copy (accum.begin(), accum.end(), m_fftWorkBuf.begin());
            std::fill (m_fftWorkBuf.begin() + kFftSize, m_fftWorkBuf.end(), 0.0f);

            m_window.multiplyWithWindowingTable (m_fftWorkBuf.data(), kFftSize);
            m_fft.performRealOnlyForwardTransform (m_fftWorkBuf.data(), true);

            juce::ScopedLock sl (m_specLock);
            for (int k = 0; k < kNumSpecBins; ++k)
            {
                const float re = m_fftWorkBuf[k * 2];
                const float im = m_fftWorkBuf[k * 2 + 1];
                outSpectrum[k] = std::sqrt (re * re + im * im) / (float)(kFftSize / 2);
            }
        }
    }
}

//==============================================================================
// EQ Curve FFT size: reallocate both EQ engines for n points. Message thread.
void PlugNspectrPostProcessor::setEqFftSize (int n)
{
    n = juce::jlimit (kEqFftMin, kEqFftMax, juce::nextPowerOfTwo (juce::jmax (1, n)));
    if (n == m_eqN) return;
    const int bins = n / 2 + 1;

    juce::SpinLock::ScopedLockType resize (m_eqResizeLock);   // audio thread skips the EQ engines meanwhile
    juce::ScopedLock work (m_eqWorkLock);                       // and the worker is between frames
    juce::ScopedLock sl1 (m_measLock), sl2 (m_mimoLock);
    m_eqN      = n;
    for (auto& v : m_eqJobMono) v.assign ((size_t) n, 0.0f);
    for (auto& v : m_eqJobSt)   v.assign ((size_t) n, 0.0f);
    m_eqJobMonoReady.store (false);
    m_eqJobStReady  .store (false);
    ++m_measGen; ++m_mimoGen;
    m_eqFft    = std::make_unique<juce::dsp::FFT> (juce::roundToInt (std::log2 ((double) n)));
    m_eqWindow = std::make_unique<juce::dsp::WindowingFunction<float>> ((size_t) n,
                     juce::dsp::WindowingFunction<float>::hann);

    m_measPreAccum .assign ((size_t) n, 0.0f);
    m_measPostAccum.assign ((size_t) n, 0.0f);
    m_measPreFft   .assign ((size_t) (2 * n), 0.0f);
    m_measPostFft  .assign ((size_t) (2 * n), 0.0f);
    m_measIfft     .assign ((size_t) (2 * n), 0.0f);
    for (auto* v : { &m_Sxx, &m_Syy, &m_SxyRe, &m_SxyIm }) v->assign ((size_t) bins, 0.0);
    m_measPos = 0; m_measFrames = 0; m_latencySamples = 0;

    for (int c = 0; c < 4; ++c)
    {
        m_mimoAcc[c].assign ((size_t) n, 0.0f);
        m_mimoFft[c].assign ((size_t) (2 * n), 0.0f);
    }
    m_mimo = MimoAccum (bins);
    m_mimoLatRe.assign ((size_t) bins, 0.0);
    m_mimoLatIm.assign ((size_t) bins, 0.0);
    m_mimoPos = 0; m_mimoFrames = 0; m_mimoLatency = 0;
}

//==============================================================================
// Linear measurement: frame time-aligned Pre/Post, FFT both, and accumulate the
// cross-spectrum (H1 estimator) with exponential averaging. Frames overlap by
// half, so a 16k frame (0.34 s at 48 kHz) updates every 0.17 s.
void PlugNspectrPostProcessor::pushMeasurementSamples (const float* pre,
                                                       const float* post, int n, bool inlineFft)
{
    if (pre == nullptr || post == nullptr) return;
    const int N = m_eqN;

    // A reset from the UI: the frame being filled is ours, restart it here.
    const uint32_t gen = m_measGen.load();
    if (gen != m_measSeenGen) { m_measSeenGen = gen; m_measPos = 0; }

    for (int i = 0; i < n; ++i)
    {
        m_measPreAccum [(size_t) m_measPos] = pre [i];
        m_measPostAccum[(size_t) m_measPos] = post[i];
        if (++m_measPos < N) continue;

        if (inlineFft)
        {
            const juce::ScopedLock work (m_eqWorkLock);
            processMeasurementFrame (m_measPreAccum.data(), m_measPostAccum.data(), gen);
        }
        else if (! m_eqJobMonoReady.load (std::memory_order_acquire))
        {
            // Hand the frame to the worker; if it is still busy with the last
            // one, this one is dropped (the average just takes a frame longer).
            std::copy (m_measPreAccum .begin(), m_measPreAccum .end(), m_eqJobMono[0].begin());
            std::copy (m_measPostAccum.begin(), m_measPostAccum.end(), m_eqJobMono[1].begin());
            m_eqJobMonoGen = gen;
            m_eqJobMonoReady.store (true, std::memory_order_release);
            m_eqWake.signal();
        }
        // Keep the newer half as the start of the next frame (50 % overlap).
        std::copy (m_measPreAccum.begin()  + N / 2, m_measPreAccum.end(),  m_measPreAccum.begin());
        std::copy (m_measPostAccum.begin() + N / 2, m_measPostAccum.end(), m_measPostAccum.begin());
        m_measPos = N / 2;
    }
}

// One N-point frame of Pre / Post into the averaged spectra. Runs on the EQ
// worker (or the caller of a test seam) under m_eqWorkLock, never on the
// audio thread: at 64k it takes several milliseconds.
void PlugNspectrPostProcessor::processMeasurementFrame (const float* pre, const float* post, uint32_t gen)
{
    if (gen != m_measGen.load()) return;   // reset or resized since: stale
    countEqFrame();
    // Exponential forgetting — converges in a few seconds while still
    // tracking parameter changes on the plugin under analysis.
    constexpr double kDecay = 0.9;
    const int N = m_eqN, bins = eqBins();

    std::copy (pre,  pre  + N, m_measPreFft.begin());
    std::copy (post, post + N, m_measPostFft.begin());
    std::fill (m_measPreFft.begin()  + N, m_measPreFft.end(),  0.0f);
    std::fill (m_measPostFft.begin() + N, m_measPostFft.end(), 0.0f);
    m_eqWindow->multiplyWithWindowingTable (m_measPreFft.data(),  (size_t) N);
    m_eqWindow->multiplyWithWindowingTable (m_measPostFft.data(), (size_t) N);
    m_eqFft->performRealOnlyForwardTransform (m_measPreFft.data(),  true);
    m_eqFft->performRealOnlyForwardTransform (m_measPostFft.data(), true);

    juce::ScopedLock sl (m_measLock);
    for (int k = 0; k < bins; ++k)
    {
        const double pr = m_measPreFft [(size_t) (k * 2)], pi = m_measPreFft [(size_t) (k * 2 + 1)];
        const double qr = m_measPostFft[(size_t) (k * 2)], qi = m_measPostFft[(size_t) (k * 2 + 1)];

        const double sxx = pr * pr + pi * pi;
        const double syy = qr * qr + qi * qi;
        const double sxyRe = pr * qr + pi * qi;   // Re{conj(P)·Q}
        const double sxyIm = pr * qi - pi * qr;   // Im{conj(P)·Q}

        const auto K = (size_t) k;
        m_Sxx  [K] = m_Sxx  [K] * kDecay + sxx   * (1.0 - kDecay);
        m_Syy  [K] = m_Syy  [K] * kDecay + syy   * (1.0 - kDecay);
        m_SxyRe[K] = m_SxyRe[K] * kDecay + sxyRe * (1.0 - kDecay);
        m_SxyIm[K] = m_SxyIm[K] * kDecay + sxyIm * (1.0 - kDecay);
    }
    m_measFrames = juce::jmin (m_measFrames + 1, 1 << 20);

    // Bulk latency: every frame until the eighth (a large frame takes a
    // while to arrive), then every eighth.
    if (m_measFrames <= 8 || m_measFrames % 8 == 0) computeLatency();
}

void PlugNspectrPostProcessor::computeLatency()
{
    m_latencySamples = phatLatency (m_SxyRe.data(), m_SxyIm.data());
}

int PlugNspectrPostProcessor::phatLatency (const double* re, const double* im, float* peakOut)
{
    // PHAT (phase-transform) weighting → unit-magnitude cross-spectrum, whose
    // inverse FFT is a sharp correlation peak at the bulk delay.
    const int N = m_eqN;
    for (int k = 0; k <= N / 2; ++k)
    {
        const double mag = std::sqrt (re[k] * re[k] + im[k] * im[k]);
        const auto K = (size_t) k;
        if (mag > 1.0e-12)
        {
            m_measIfft[K * 2]     = (float) (re[k] / mag);
            m_measIfft[K * 2 + 1] = (float) (im[k] / mag);
        }
        else { m_measIfft[K * 2] = 0.0f; m_measIfft[K * 2 + 1] = 0.0f; }
    }

    m_eqFft->performRealOnlyInverseTransform (m_measIfft.data());

    int   peak = 0;
    float best = -1.0f;
    for (int n = 0; n < N; ++n)
    {
        const float v = std::abs (m_measIfft[(size_t) n]);
        if (v > best) { best = v; peak = n; }
    }
    if (peakOut != nullptr) *peakOut = best;   // compare between calls only
    // Indices past N/2 are negative lags; Post lagging Pre (causal) is positive.
    return (peak <= N / 2) ? peak : peak - N;
}

void PlugNspectrPostProcessor::getMeasurement (MeasResult& out) const
{
    // Snapshot under the lock, then do the ~8k sqrt/log/atan2 outside it — the
    // audio thread takes this lock to publish every measurement frame (same
    // pattern as getStereo).
    {
        juce::ScopedLock sl (m_measLock);
        out.frames         = m_measFrames;
        out.latencySamples = m_latencySamples;
        out.alignSamples   = m_alignLag.load();
        out.sampleRate     = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
        out.fftSize        = m_eqN;
        m_snapSxx  .assign (m_Sxx  .begin(), m_Sxx  .end());
        m_snapSyy  .assign (m_Syy  .begin(), m_Syy  .end());
        m_snapSxyRe.assign (m_SxyRe.begin(), m_SxyRe.end());
        m_snapSxyIm.assign (m_SxyIm.begin(), m_SxyIm.end());
    }
    const auto& Sxx = m_snapSxx;  const auto& Syy = m_snapSyy;
    const auto& SxyRe = m_snapSxyRe; const auto& SxyIm = m_snapSxyIm;

    const int bins = (int) Sxx.size();
    out.magDb.resize ((size_t) bins);
    out.phase.resize ((size_t) bins);
    out.coh  .resize ((size_t) bins);
    for (size_t k = 0; k < (size_t) bins; ++k)
    {
        const double sxx = Sxx[k];
        if (sxx > 1.0e-20)
        {
            const double hre = SxyRe[k] / sxx;          // H = Sxy / Sxx
            const double him = SxyIm[k] / sxx;
            const double mag = std::sqrt (hre * hre + him * him);
            out.magDb[k] = 20.0f * std::log10 ((float) juce::jmax (mag, 1.0e-9));
            out.phase[k] = std::atan2 ((float) him, (float) hre);

            const double sxy2 = SxyRe[k] * SxyRe[k] + SxyIm[k] * SxyIm[k];
            const double den  = sxx * Syy[k];
            out.coh[k] = (den > 1.0e-20) ? (float) juce::jlimit (0.0, 1.0, sxy2 / den) : 0.0f;
        }
        else
        {
            out.magDb[k] = -120.0f;
            out.phase[k] = 0.0f;
            out.coh  [k] = 0.0f;
        }
    }
}

void PlugNspectrPostProcessor::resetMeasurement()
{
    juce::ScopedLock sl (m_measLock);
    for (auto* v : { &m_Sxx, &m_Syy, &m_SxyRe, &m_SxyIm }) std::fill (v->begin(), v->end(), 0.0);
    m_measFrames     = 0;
    m_latencySamples = 0;
    ++m_measGen;   // the audio thread restarts its frame; frames in flight are dropped
}

void PlugNspectrPostProcessor::injectMeasurementBlock (const float* pre, const float* post, int n)
{
    juce::SpinLock::ScopedTryLockType resize (m_eqResizeLock);
    if (resize.isLocked()) pushMeasurementSamples (pre, post, n, true);
}

//==============================================================================
// Two-curve (2x2) measurement: average the input / output spectral matrices.
PlugNspectrPostProcessor::MimoAccum::MimoAccum (int bins)
{
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j)
        {
            sxx[i][j].assign ((size_t) bins, {});
            syx[i][j].assign ((size_t) bins, {});
            syy[i][j].assign ((size_t) bins, {});
        }
}

void PlugNspectrPostProcessor::pushStereoMeasurementSamples (const float* preL, const float* preR,
                                                             const float* postL, const float* postR, int n,
                                                             bool inlineFft)
{
    if (preL == nullptr || preR == nullptr || postL == nullptr || postR == nullptr) return;
    const float* src[4] = { preL, preR, postL, postR };
    const int N = m_eqN;

    // A reset from the UI: the frame being filled is ours, restart it here.
    const uint32_t gen = m_mimoGen.load();
    if (gen != m_mimoSeenGen) { m_mimoSeenGen = gen; m_mimoPos = 0; }

    for (int i = 0; i < n; ++i)
    {
        for (int c = 0; c < 4; ++c) m_mimoAcc[c][(size_t) m_mimoPos] = src[c][i];
        if (++m_mimoPos < N) continue;

        if (inlineFft)
        {
            const juce::ScopedLock work (m_eqWorkLock);
            const float* f[4] = { m_mimoAcc[0].data(), m_mimoAcc[1].data(), m_mimoAcc[2].data(), m_mimoAcc[3].data() };
            processStereoFrame (f, gen);
        }
        else if (! m_eqJobStReady.load (std::memory_order_acquire))
        {
            for (int c = 0; c < 4; ++c) std::copy (m_mimoAcc[c].begin(), m_mimoAcc[c].end(), m_eqJobSt[c].begin());
            m_eqJobStGen = gen;
            m_eqJobStReady.store (true, std::memory_order_release);
            m_eqWake.signal();
        }
        for (int c = 0; c < 4; ++c)                          // 50 % overlap, as the mono engine
            std::copy (m_mimoAcc[c].begin() + N / 2, m_mimoAcc[c].end(), m_mimoAcc[c].begin());
        m_mimoPos = N / 2;
    }
}

// One frame of Pre L/R and Post L/R into the spectral matrices: EQ worker
// (or a test seam's caller), under m_eqWorkLock.
void PlugNspectrPostProcessor::processStereoFrame (const float* const* frame, uint32_t gen)
{
    if (gen != m_mimoGen.load()) return;   // reset or resized since: stale
    countEqFrame();
    constexpr double kDecay = 0.9;         // as processMeasurementFrame
    const int N = m_eqN, bins = eqBins();
    {
        for (int c = 0; c < 4; ++c)
        {
            std::copy (frame[c], frame[c] + N, m_mimoFft[c].begin());
            std::fill (m_mimoFft[c].begin() + N, m_mimoFft[c].end(), 0.0f);
            m_eqWindow->multiplyWithWindowingTable (m_mimoFft[c].data(), (size_t) N);
            m_eqFft->performRealOnlyForwardTransform (m_mimoFft[c].data(), true);
        }
        juce::ScopedLock sl (m_mimoLock);
        for (int k = 0; k < bins; ++k)
        {
            using C = std::complex<double>;
            const C x[2] = { { m_mimoFft[0][(size_t) (2 * k)], m_mimoFft[0][(size_t) (2 * k + 1)] },
                             { m_mimoFft[1][(size_t) (2 * k)], m_mimoFft[1][(size_t) (2 * k + 1)] } };
            const C y[2] = { { m_mimoFft[2][(size_t) (2 * k)], m_mimoFft[2][(size_t) (2 * k + 1)] },
                             { m_mimoFft[3][(size_t) (2 * k)], m_mimoFft[3][(size_t) (2 * k + 1)] } };
            for (int a = 0; a < 2; ++a)
                for (int b = 0; b < 2; ++b)
                {
                    auto upd = [&] (std::vector<C>& v, C s) { v[(size_t) k] = v[(size_t) k] * kDecay + s * (1.0 - kDecay); };
                    upd (m_mimo.sxx[a][b], x[a] * std::conj (x[b]));
                    upd (m_mimo.syx[a][b], y[a] * std::conj (x[b]));
                    upd (m_mimo.syy[a][b], y[a] * std::conj (y[b]));
                }
        }
        m_mimoFrames = juce::jmin (m_mimoFrames + 1, 1 << 20);

        // Bulk latency (PHAT, as computeLatency), from whichever of the four
        // paths correlates best: summing the direct paths cancels on a plugin
        // that flips one channel, encodes M/S or swaps L and R. Every frame
        // until the first estimate, then every eighth.
        // conj: phatLatency takes conj(Pre)·Post, the mono engine's convention.
        if (m_mimoFrames <= 8 || m_mimoFrames % 8 == 0)
        {
            float bestPeak = -1.0f;
            for (int path = 0; path < 4; ++path)
            {
                const auto& s = m_mimo.syx[path / 2][path % 2];
                for (int k = 0; k < bins; ++k)
                {
                    m_mimoLatRe[(size_t) k] = s[(size_t) k].real();
                    m_mimoLatIm[(size_t) k] = s[(size_t) k].imag();
                }
                float pk = 0.0f;
                const int lat = phatLatency (m_mimoLatRe.data(), m_mimoLatIm.data(), &pk);
                if (pk > bestPeak) { bestPeak = pk; m_mimoLatency = lat; }
            }
        }
    }
}

void PlugNspectrPostProcessor::getStereoMeasurement (StereoMeasResult& out, bool midSide) const
{
    using C = std::complex<double>;
    {
        juce::ScopedLock sl (m_mimoLock);
        m_mimoSnap         = m_mimo;
        out.frames         = m_mimoFrames;
        out.latencySamples = m_mimoLatency;
    }
    out.alignSamples = m_alignLag.load();
    out.sampleRate   = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
    const int bins   = (int) m_mimoSnap.sxx[0][0].size();
    out.fftSize      = (bins - 1) * 2;
    for (int i = 0; i < 2; ++i)
        for (auto* v : { &out.magDb[i], &out.phase[i], &out.coh[i], &out.xtalkDb[i] })
            v->resize ((size_t) bins);

    for (int k = 0; k < bins; ++k)
    {
        C sxx[2][2], syx[2][2], syy[2][2];
        for (int a = 0; a < 2; ++a)
            for (int b = 0; b < 2; ++b)
            {
                sxx[a][b] = m_mimoSnap.sxx[a][b][(size_t) k];
                syx[a][b] = m_mimoSnap.syx[a][b][(size_t) k];
                syy[a][b] = m_mimoSnap.syy[a][b][(size_t) k];
            }

        // Mid/Side basis: every spectral matrix becomes T·S·T (T real, symmetric).
        if (midSide)
        {
            auto toMs = [] (C s[2][2])
            {
                const C a = s[0][0], b = s[0][1], c = s[1][0], d = s[1][1];
                s[0][0] = 0.25 * (a + b + c + d);  s[0][1] = 0.25 * (a - b + c - d);
                s[1][0] = 0.25 * (a + b - c - d);  s[1][1] = 0.25 * (a - b - c + d);
            };
            toMs (sxx); toMs (syx); toMs (syy);
        }

        // H = Syx · Sxx⁻¹ (Sxx is Hermitian, so its determinant is real).
        const double det = (sxx[0][0] * sxx[1][1] - sxx[0][1] * sxx[1][0]).real();
        const double scale = sxx[0][0].real() * sxx[1][1].real();
        C H[2][2] {};
        const bool ok = scale > 1.0e-30 && det > 1.0e-9 * scale;   // both inputs driven, independently
        if (ok)
            for (int i = 0; i < 2; ++i)
            {
                H[i][0] = ( syx[i][0] * sxx[1][1] - syx[i][1] * sxx[1][0]) / det;
                H[i][1] = (-syx[i][0] * sxx[0][1] + syx[i][1] * sxx[0][0]) / det;
            }

        auto toDb = [] (C h) { return (float) (20.0 * std::log10 (juce::jmax (std::abs (h), 1.0e-9))); };
        for (int i = 0; i < 2; ++i)
        {
            out.magDb[i][(size_t) k] = ok ? toDb (H[i][i]) : -120.0f;
            out.phase[i][(size_t) k] = ok ? (float) std::arg (H[i][i]) : 0.0f;
            // Multiple coherence of output i: the share of its power the two
            // inputs explain, h·Sxx·hᴴ / Syy = Re Σ_j Syx[i][j]·conj(H[i][j]) / Syy.
            const double yy = syy[i][i].real();
            const double ex = (syx[i][0] * std::conj (H[i][0]) + syx[i][1] * std::conj (H[i][1])).real();
            out.coh[i][(size_t) k] = (ok && yy > 1.0e-30) ? (float) juce::jlimit (0.0, 1.0, ex / yy) : 0.0f;
        }
        out.xtalkDb[0][(size_t) k] = ok ? toDb (H[1][0]) : -120.0f;
        out.xtalkDb[1][(size_t) k] = ok ? toDb (H[0][1]) : -120.0f;
    }
}

void PlugNspectrPostProcessor::resetStereoMeasurement()
{
    MimoAccum fresh (eqBins());           // allocate outside the lock the worker takes
    {
        juce::ScopedLock sl (m_mimoLock);
        std::swap (m_mimo, fresh);
        m_mimoFrames  = 0;
        m_mimoLatency = 0;
    }
    ++m_mimoGen;                          // the audio thread restarts its frame; frames in flight are dropped
}                                         // (and the old vectors are freed here, unlocked)

void PlugNspectrPostProcessor::setChannelMode (int m)
{
    m = juce::jlimit (0, 3, m);
    if (m_channelMode.exchange (m) == m) return;
    // The derived signal changed: restart what averages it, rather than
    // blending two channels' readings (the two-curve EQ reads raw L/R).
    resetHarmonics();
    resetMeasurement();
    resetDynamics();
    resetEnvelope();
    resetNull();
}

void PlugNspectrPostProcessor::injectStereoMeasurementBlock (const float* preL, const float* preR,
                                                             const float* postL, const float* postR, int n)
{
    juce::SpinLock::ScopedTryLockType resize (m_eqResizeLock);
    if (resize.isLocked()) pushStereoMeasurementSamples (preL, preR, postL, postR, n, true);
}

//==============================================================================
// EQ worker: takes the frames the audio thread hands over and does the FFTs.
void PlugNspectrPostProcessor::EqWorker::run()
{
    while (! threadShouldExit())
    {
        m_p.m_eqWake.wait (200);
        m_p.runEqJobs();
    }
}

void PlugNspectrPostProcessor::runEqJobs()
{
    const juce::ScopedLock work (m_eqWorkLock);
    if (m_eqJobMonoReady.load (std::memory_order_acquire))
    {
        processMeasurementFrame (m_eqJobMono[0].data(), m_eqJobMono[1].data(), m_eqJobMonoGen);
        m_eqJobMonoReady.store (false, std::memory_order_release);
    }
    if (m_eqJobStReady.load (std::memory_order_acquire))
    {
        const float* f[4] = { m_eqJobSt[0].data(), m_eqJobSt[1].data(), m_eqJobSt[2].data(), m_eqJobSt[3].data() };
        processStereoFrame (f, m_eqJobStGen);
        m_eqJobStReady.store (false, std::memory_order_release);
    }
}

bool PlugNspectrPostProcessor::waitForEqWorkerForTest (int timeoutMs)
{
    const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) timeoutMs;
    while (m_eqJobMonoReady.load() || m_eqJobStReady.load())
    {
        if (juce::Time::getMillisecondCounter() > end) return false;
        juce::Thread::sleep (1);
    }
    const juce::ScopedLock work (m_eqWorkLock);   // and the last one has finished
    return true;
}

//==============================================================================
// Dynamics transfer curve: windowed RMS of Pre (input) and Post (output), with
// each window's output level binned against its input level.
void PlugNspectrPostProcessor::pushDynamicsSamples (const float* pre, const float* post, int n)
{
    if (pre == nullptr || post == nullptr) return;
    constexpr double kDecay = 0.9;

    for (int i = 0; i < n; ++i)
    {
        m_dynSumSqPre  += (double) pre [i] * pre [i];
        m_dynSumSqPost += (double) post[i] * post[i];

        if (++m_dynWinCount < kDynWin) continue;

        const double preRms  = std::sqrt (m_dynSumSqPre  / kDynWin);
        const double postRms = std::sqrt (m_dynSumSqPost / kDynWin);
        m_dynSumSqPre = m_dynSumSqPost = 0.0;
        m_dynWinCount = 0;

        const double inDb  = 20.0 * std::log10 (juce::jmax (preRms,  1.0e-7));
        const double outDb = 20.0 * std::log10 (juce::jmax (postRms, 1.0e-7));
        if (inDb < kDynMinDb || inDb > 0.0) continue;

        const int b = juce::jlimit (0, kDynBins - 1,
                                    (int) std::lround ((inDb - kDynMinDb) / kDynBinW));

        juce::ScopedLock sl (m_dynLock);
        if (m_dynValid[b]) m_dynOutDb[b] = (float) (m_dynOutDb[b] * kDecay + outDb * (1.0 - kDecay));
        else             { m_dynOutDb[b] = (float) outDb; m_dynValid[b] = 1; }
    }
}

void PlugNspectrPostProcessor::getDynamics (DynResult& out) const
{
    juce::ScopedLock sl (m_dynLock);
    out.sampleRate = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
    for (int b = 0; b < kDynBins; ++b)
    {
        out.outDb[b] = m_dynOutDb[b];
        out.valid[b] = (m_dynValid[b] != 0);
    }
}

void PlugNspectrPostProcessor::resetDynamics()
{
    juce::ScopedLock sl (m_dynLock);
    m_dynOutDb.fill (0.0f);
    m_dynValid.fill (0);
    m_dynSumSqPre = m_dynSumSqPost = 0.0;
    m_dynWinCount = 0;
}

void PlugNspectrPostProcessor::injectDynamicsBlock (const float* pre, const float* post, int n)
{
    pushDynamicsSamples (pre, post, n);
}

//==============================================================================
// Attack/release envelope: short-window gain reduction (in dB) binned by the
// Pre stimulus's cycle phase, so repeated step cycles synchronously average.
void PlugNspectrPostProcessor::pushEnvelopeSamples (const float* pre, const float* post,
                                                    int n, uint32_t envPosAtStart)
{
    if (pre == nullptr || post == nullptr) return;
    const double sr = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
    if (sr <= 0.0) return;

    const uint32_t period = juce::jmax (1u, (uint32_t) sr);   // 1 s cycle
    constexpr double kDecay = 0.85;
    m_envPos = envPosAtStart % period;

    for (int i = 0; i < n; ++i)
    {
        m_envSumSqPre  += (double) pre [i] * pre [i];
        m_envSumSqPost += (double) post[i] * post[i];
        if (++m_envPos >= period) m_envPos = 0;

        if (++m_envWinCount < kEnvWin) continue;

        const double preRms  = std::sqrt (m_envSumSqPre  / kEnvWin);
        const double postRms = std::sqrt (m_envSumSqPost / kEnvWin);
        m_envSumSqPre = m_envSumSqPost = 0.0;
        m_envWinCount = 0;

        const double inDb  = 20.0 * std::log10 (juce::jmax (preRms,  1.0e-7));
        const double outDb = 20.0 * std::log10 (juce::jmax (postRms, 1.0e-7));
        if (inDb < -70.0) continue;                 // no stimulus present
        const double gr = inDb - outDb;             // gain reduction (dB, +)

        const int b = juce::jlimit (0, kEnvBins - 1,
                                    (int) ((uint64_t) m_envPos * kEnvBins / period));

        juce::ScopedLock sl (m_envLock);
        if (m_envValid[b]) m_envGrDb[b] = (float) (m_envGrDb[b] * kDecay + gr * (1.0 - kDecay));
        else             { m_envGrDb[b] = (float) gr; m_envValid[b] = 1; }
    }
}

void PlugNspectrPostProcessor::getEnvelope (EnvResult& out) const
{
    juce::ScopedLock sl (m_envLock);
    out.sampleRate = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
    for (int b = 0; b < kEnvBins; ++b)
    {
        out.grDb[b]  = m_envGrDb[b];
        out.valid[b] = (m_envValid[b] != 0);
    }
}

void PlugNspectrPostProcessor::resetEnvelope()
{
    juce::ScopedLock sl (m_envLock);
    m_envGrDb.fill (0.0f);
    m_envValid.fill (0);
    m_envSumSqPre = m_envSumSqPost = 0.0;
    m_envWinCount = 0;
    m_envPos = 0;
}

void PlugNspectrPostProcessor::injectEnvelopeBlock (const float* pre, const float* post,
                                                    int n, uint32_t envPosAtStart)
{
    pushEnvelopeSamples (pre, post, n, envPosAtStart);
}

//==============================================================================
// THD vs frequency: frame the Post signal, FFT, pick the fundamental + harmonic
// peaks, and bin %THD by the (swept) fundamental's log-frequency.
void PlugNspectrPostProcessor::pushThdSweepSamples (const float* post, int n, double fundamentalHz)
{
    if (post == nullptr) return;
    const double sr = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
    if (sr <= 0.0) return;

    // The sweep holds each frequency for ~0.15 s but the FFT frame is shorter, so
    // unless we realign, a frame can straddle a step boundary and mix two tones —
    // smearing the harmonic search and reading garbage (near-zero at high freq,
    // which slams the curve into the grid floor). Drop the partial frame whenever
    // the swept fundamental changes, so every frame holds a single pure tone.
    if (fundamentalHz != m_thdLastFundHz)
    {
        m_thdPos = 0;
        m_thdLastFundHz = fundamentalHz;
    }

    for (int i = 0; i < n; ++i)
    {
        m_thdAccum[m_thdPos++] = post[i];
        if (m_thdPos < kThdFftSize) continue;
        m_thdPos = 0;

        const double f0 = m_thdLastFundHz;
        if (f0 < (double) kThdLoHz * 0.9 || f0 > (double) kThdHiHz * 1.1) continue;

        std::copy (m_thdAccum.begin(), m_thdAccum.end(), m_thdWork.begin());
        std::fill (m_thdWork.begin() + kThdFftSize, m_thdWork.end(), 0.0f);
        m_thdWindow.multiplyWithWindowingTable (m_thdWork.data(), kThdFftSize);
        m_thdFft.performRealOnlyForwardTransform (m_thdWork.data(), true);

        const double binW = sr / kThdFftSize;
        // Search radius must stay below half the harmonic spacing (f0 in bins),
        // or at low frequencies H2's window would grab the fundamental.
        const int rad = juce::jlimit (0, 6, (int) (f0 / binW / 2.0) - 1);   // 0: never reach into the fundamental's lobe
        auto peak = [&] (double freq) -> double
        {
            const int b  = (int) std::lround (freq / binW);
            const int lo = juce::jmax (1, b - rad);
            const int hi = juce::jmin (kThdFftBins - 1, b + rad);
            double pk = 0.0;
            for (int k = lo; k <= hi; ++k)
            {
                const double re = m_thdWork[k * 2], im = m_thdWork[k * 2 + 1];
                pk = juce::jmax (pk, std::sqrt (re * re + im * im));
            }
            return pk;
        };

        const double h1 = peak (f0);
        if (h1 < 1.0e-6) continue;
        double sumSq = 0.0;
        for (int h = 2; h <= 8; ++h)
        {
            const double fh = f0 * h;
            if (fh > sr * 0.5) break;
            const double hh = peak (fh);
            sumSq += hh * hh;
        }
        const double thd = 100.0 * std::sqrt (sumSq) / h1;

        const double t = std::log (f0 / kThdLoHz) / std::log ((double) kThdHiHz / kThdLoHz);
        const int tb = juce::jlimit (0, kThdBins - 1, (int) std::lround (t * (kThdBins - 1)));

        juce::ScopedLock sl (m_thdLock);
        if (m_thdFresh[tb]) m_thdPct[tb] = (float) (m_thdPct[tb] * 0.8 + thd * 0.2);  // smooth within cycle
        else                m_thdPct[tb] = (float) thd;   // first hit this cycle: overwrite the ghost raw
        m_thdFresh[tb] = 1;
        m_thdValid[tb] = 1;
    }
}

void PlugNspectrPostProcessor::getThdSweep (ThdResult& out) const
{
    juce::ScopedLock sl (m_thdLock);
    out.sampleRate = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
    for (int b = 0; b < kThdBins; ++b)
    {
        out.thdPct[b] = m_thdPct[b];
        out.valid[b]  = (m_thdValid[b] != 0);
        out.fresh[b]  = (m_thdFresh[b] != 0);
    }
}

void PlugNspectrPostProcessor::startThdSweepCycle()
{
    // Begin a new sweep cycle: clear only the "fresh" flags so the bright curve
    // rebuilds from scratch, while m_thdPct/m_thdValid stay as the dimmed ghost
    // (the previous sweep) that the new sweep overwrites bin-by-bin, low→high.
    // m_thdPos is owned solely by the audio thread (pushThdSweepSamples) — its
    // realign-on-fundamental-change zeroes it, and the sweep restarts at 50 Hz on
    // re-arm, so the first injected block resets it there. Don't race it from here.
    juce::ScopedLock sl (m_thdLock);
    m_thdFresh.fill (0);
}

void PlugNspectrPostProcessor::injectThdSweepBlock (const float* post, int n, double fundamentalHz)
{
    pushThdSweepSamples (post, n, fundamentalHz);
}

//==============================================================================
// Harmonics: coherent averaging on the audio thread, FFT on the reader's.
void PlugNspectrPostProcessor::prepareHarmonics (double sampleRate)
{
    juce::ScopedLock sl (m_harmLock);   // m_harmRequestedHz is the editor's
    const int maxN = pns::analysis::harmonicsMaxFftSize (sampleRate);
    const double req = m_harmRequestedHz > 0.0 ? m_harmRequestedHz : 1000.0;
    const int n    = pns::analysis::harmonicsFftSize (sampleRate, req);
    m_harmPendingN.store (n);
    for (auto* ch : { &m_harmPre, &m_harmPost })
    {
        ch->frame.assign ((size_t) maxN, 0.0f);
        for (auto& l : ch->last) l.assign ((size_t) maxN, 0.0f);
        ch->lastHead = 0;
        ch->lastSeq.fill (0);
        ch->avg  .assign ((size_t) maxN, 0.0);
        ch->n = n; ch->pos = 0; ch->frames = 0; ch->skip = kHarmWarmup; ch->dirty = false;
    }
    // A new rate moves the odd bins: re-snap the tone, and tell the editor
    // (harmonicsToneRevision) so it sends Pre the new frequency.
    if (m_harmRequestedHz > 0.0)
    {
        const double hz = pns::analysis::coherentToneHz (m_harmRequestedHz, sampleRate, n);
        if (hz != m_harmToneHz) { m_harmToneHz = hz; ++m_harmToneRev; }
    }
    m_harmRunToneHz = m_harmToneHz;
    m_harmResetReq.store (false);
    ++m_harmGen;
}

double PlugNspectrPostProcessor::harmonicsToneHz (double requestedHz) const
{
    const double sr = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
    if (sr <= 0.0) return requestedHz;
    return pns::analysis::coherentToneHz (requestedHz, sr,
                                          pns::analysis::harmonicsFftSize (sr, requestedHz));
}

double PlugNspectrPostProcessor::setHarmonicsTone (double requestedHz, double levelDb, bool measuring)
{
    const double sr    = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
    const double toneHz = harmonicsToneHz (requestedHz);
    const bool wasOn = m_harmMeasuring.load();
    bool restart = false;
    {
        juce::ScopedLock sl (m_harmLock);
        m_harmRequestedHz = requestedHz;
        restart = measuring && (! wasOn || toneHz != m_harmToneHz || levelDb != m_harmLevelDb);
        m_harmToneHz  = toneHz;
        m_harmLevelDb = levelDb;
        if (sr > 0.0)
            m_harmPendingN.store (juce::jmin (pns::analysis::harmonicsFftSize (sr, requestedHz),
                                              (int) m_harmPost.frame.size()));
    }
    if (restart) resetHarmonics();
    m_harmMeasuring.store (measuring);
    return toneHz;
}

void PlugNspectrPostProcessor::resetHarmonics()
{
    {
        // frames = 0 is enough: the next frame overwrites the average (a = 1).
        juce::ScopedLock sl (m_harmLock);
        for (auto* ch : { &m_harmPre, &m_harmPost }) ch->frames = 0;
    }
    // The frame being filled belongs to the audio thread: ask it to restart.
    // It clears frames again when it does, so a frame it finished in between
    // (old tone or level) cannot stay in the new average.
    m_harmResetReq.store (true);
    ++m_harmGen;
}

void PlugNspectrPostProcessor::pushHarmonicsSamples (HarmChannel& ch, const float* x, int n)
{
    const int N = ch.n;
    if (x == nullptr || N == 0) return;
    for (int i = 0; i < n; ++i)
    {
        ch.frame[(size_t) ch.pos] = x[i];
        if (++ch.pos < N) continue;
        ch.pos = 0;
        // Drop the first frames after a (re)start: they hold the tone's onset
        // (and Pre's switch over IPC), whose splatter would sit in the average
        // long after. Drop a frame with a gap in it too (pushHarmonicsGap).
        if (ch.skip > 0) { --ch.skip; continue; }
        if (ch.dirty)    { ch.dirty = false; continue; }

        // Never wait on the reader here: if it holds the lock, lose the frame.
        const juce::ScopedTryLock sl (m_harmLock);
        if (! sl.isLocked()) continue;
        // Running mean over the first kHarmAvg frames, then exponential with the
        // same weight, so a long run keeps tracking a plugin being adjusted.
        const double a = 1.0 / (double) juce::jmin (ch.frames + 1, kHarmAvg);
        for (int k = 0; k < N; ++k)
            ch.avg[(size_t) k] += (ch.frame[(size_t) k] - ch.avg[(size_t) k]) * a;
        ch.lastHead = (ch.lastHead + 1) % pns::analysis::kThdnFrames;
        std::copy (ch.frame.begin(), ch.frame.begin() + N, ch.last[(size_t) ch.lastHead].begin());
        ch.lastSeq [(size_t) ch.lastHead] = ++m_harmFrameSeq;
        ch.lastTone[(size_t) ch.lastHead] = m_harmRunToneHz;
        ch.frames = juce::jmin (ch.frames + 1, 1 << 20);
        ++m_harmGen;
    }
}

// Samples of a channel that never arrived (Pre's block was missed or short).
// The frame grid keeps time, so later frames stay in phase with the tone; the
// frames the gap touches are dropped.
void PlugNspectrPostProcessor::pushHarmonicsGap (HarmChannel& ch, int n)
{
    const int N = ch.n;
    if (N == 0 || n <= 0) return;
    const long total = (long) ch.pos + n;
    if (total < N) { ch.pos = (int) total; ch.dirty = true; return; }
    long completed = total / N;            // frames that ended inside the gap: lost
    ch.pos   = (int) (total % N);
    ch.dirty = ch.pos > 0;                 // the frame now filling started in the gap
    // A warm-up frame lost to the gap still counts as dropped.
    ch.skip  = (int) juce::jmax (0L, (long) ch.skip - completed);
}

void PlugNspectrPostProcessor::takeHarmonicsReset()
{
    if (! m_harmResetReq.exchange (false)) return;
    const int n = juce::jmin (m_harmPendingN.load(), (int) m_harmPost.frame.size());
    const juce::ScopedTryLock sl (m_harmLock);   // getHarmonics reads n
    if (! sl.isLocked()) { m_harmResetReq.store (true); return; }   // next block
    for (auto* ch : { &m_harmPre, &m_harmPost })
    {
        ch->n = n; ch->pos = 0; ch->skip = kHarmWarmup; ch->dirty = false;
        ch->frames = 0;
    }
    // Frames from here on are the new tone's. (A frame taken between the
    // editor's request and here is the old tone's, and is stamped so.)
    m_harmRunToneHz = m_harmToneHz;
    ++m_harmGen;
}

void PlugNspectrPostProcessor::injectHarmonicsBlock (const float* pre, const float* post, int n)
{
    takeHarmonicsReset();
    pushHarmonicsSamples (m_harmPre,  pre,  n);
    pushHarmonicsSamples (m_harmPost, post, n);
}

void PlugNspectrPostProcessor::getHarmonics (HarmResult& out) const
{
    int n = 0;
    {
        juce::ScopedLock sl (m_harmLock);
        n              = m_harmPost.n;
        out.toneHz     = m_harmToneHz;
        out.frames     = m_harmPost.frames;
        out.preFrames  = m_harmPre.frames;
        m_harmSnapPre .assign (m_harmPre .avg.begin(), m_harmPre .avg.begin() + n);
        m_harmSnapPost.assign (m_harmPost.avg.begin(), m_harmPost.avg.begin() + n);
    }
    out.fftSize    = n;
    out.sampleRate = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
    out.pre = out.post = {};
    out.specPreDb.assign  ((size_t) (n / 2 + 1), -300.0f);
    out.specPostDb.assign ((size_t) (n / 2 + 1), -300.0f);
    if (n == 0 || out.sampleRate <= 0.0) return;

    std::vector<double> amp;
    auto run = [&] (const std::vector<double>& frame, int frames, std::vector<float>& db,
                    pns::analysis::Harmonics& h)
    {
        if (frames == 0) return;
        pns::analysis::amplitudeSpectrum (frame.data(), n, amp);   // first n of the max-size buffer
        for (size_t k = 0; k < amp.size(); ++k)
            db[k] = (float) (20.0 * std::log10 (juce::jmax (amp[k], 1.0e-15)));
        h = pns::analysis::measureHarmonics (amp, n, out.sampleRate, out.toneHz);
    };
    run (m_harmSnapPre,  out.preFrames, out.specPreDb,  out.pre);
    run (m_harmSnapPost, out.frames,    out.specPostDb, out.post);

    readThdn (out, n);
}

// THD+N in every band: the powers of the latest frames of this run, summed,
// then the ratio. Each frame is analysed once (at its own run's tone) and
// cached by its sequence number, so a read costs one FFT per new frame.
void PlugNspectrPostProcessor::readThdn (HarmResult& out, int n) const
{
    namespace an = pns::analysis;
    constexpr int K = an::kThdnFrames;
    out.thdnBand = m_thdnBand.load();
    out.thdnPreBand = {};
    out.thdnPostBand = {};

    const juce::ScopedLock cl (m_thdnCacheLock);
    const HarmChannel* chans[2] = { &m_harmPre, &m_harmPost };
    struct Want { uint64_t seq = 0; double tone = 0.0; std::vector<double> frame; };
    std::array<std::array<Want, K>, 2> want;
    std::array<int, 2> count {};
    {
        juce::ScopedLock sl (m_harmLock);
        for (int c = 0; c < 2; ++c)
        {
            const auto& ch = *chans[c];
            if (ch.n != n) continue;   // a restart to another size since the snapshot
            count[(size_t) c] = juce::jmin (ch.frames, K);   // this run's frames only
            for (int i = 0; i < count[(size_t) c]; ++i)
            {
                const auto slot = (size_t) ((ch.lastHead - i + K) % K);
                auto& w = want[(size_t) c][(size_t) i];
                w.seq  = ch.lastSeq[slot];
                w.tone = ch.lastTone[slot];
                bool cached = false;
                for (const auto& e : m_thdnCache[(size_t) c]) cached = cached || (e.seq == w.seq);
                if (! cached) w.frame.assign (ch.last[slot].begin(), ch.last[slot].begin() + n);
            }
        }
    }

    std::vector<double> amp;
    for (int c = 0; c < 2; ++c)
    {
        std::array<ThdnCached, K> next {};
        for (int i = 0; i < count[(size_t) c]; ++i)
        {
            auto& w = want[(size_t) c][(size_t) i];
            auto& e = next[(size_t) i];
            e.seq = w.seq;
            if (w.frame.empty())
            {
                for (const auto& old : m_thdnCache[(size_t) c]) if (old.seq == w.seq) e = old;
                continue;
            }
            an::amplitudeSpectrum (w.frame.data(), n, amp);
            ++m_thdnAnalysed;
            for (int b = 0; b < an::kNumThdnBands; ++b)
                e.p[(size_t) b] = an::thdnPower (amp, n, out.sampleRate, w.tone,
                                                 an::kThdnBands[b].loHz, an::kThdnBands[b].hiHz);
        }
        m_thdnCache[(size_t) c] = next;
        auto& dst = c == 0 ? out.thdnPreBand : out.thdnPostBand;
        for (int b = 0; b < an::kNumThdnBands; ++b)
        {
            std::array<an::ThdnPower, K> p {};
            for (int i = 0; i < count[(size_t) c]; ++i) p[(size_t) i] = next[(size_t) i].p[(size_t) b];
            dst[(size_t) b] = an::thdnFrom (p.data(), count[(size_t) c]);
        }
    }
}

//==============================================================================
void PlugNspectrPostProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                             juce::MidiBuffer& /*midiMessages*/)
{
    juce::ScopedNoDenormals noDenormals;

    // Track host transport so the editor can auto-stop a measurement stimulus
    // when playback stops. Leave the last value if the host reports no playhead.
    if (auto* ph = getPlayHead())
        if (const auto pos = ph->getPosition())
            m_transportPlaying.store (pos->getIsPlaying());

    // Pull the latest Pre block (torn-free via the seqlock). It counts only if
    // Pre is live AND the block is new: when Pre stops writing (bypassed,
    // removed) its last block stays in the segment, and comparing live output
    // against that frozen input gives phantom readings until the heartbeat
    // times out.
    uint32_t seq = 0;
    bool preReady = isPreActive() && m_ipc.readBlock (m_preIn, &seq);
    if (preReady)
    {
        if (m_preSeqValid && seq == m_preSeq) preReady = false;
        // Pre wrote more than once since the last read (each write adds 2):
        // a Pre block was lost, so the align ring is no longer continuous.
        else if (m_preSeqValid && seq != m_preSeq + 2u) m_preSeqGap = true;
        m_preSeq = seq;
        m_preSeqValid = true;
    }

    // Analyse in pieces so a large host block is covered end to end. A block
    // beyond the payload's capacity reaches Post with less Pre than Post audio.
    const int n = buffer.getNumSamples();
    m_hostBlockTooLarge.store (n > pns::kMaxSamples);
    for (int start = 0; start < n; start += kAnaBlock)
    {
        const int len = juce::jmin (kAnaBlock, n - start);
        juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), buffer.getNumChannels(), start, len);
        analyseBlock (view, preReady, start);
    }

    // ── Post heartbeat — lets Pre editor detect that Post is running ──────
    m_ipc.postHeartbeat();
}

//==============================================================================
// Everything processBlock does with a Post block and the matching Pre block in
// m_preIn: analysis channel, stereo, capture ring, spectra, measurement engines,
// RMS. Split out so the render harness can drive it with recorded audio.
void PlugNspectrPostProcessor::analyseBlock (juce::AudioBuffer<float>& buffer, bool preReady, int preOffset)
{
    const int numCh  = juce::jmin (buffer.getNumChannels(), pns::kMaxChannels);
    const int numSmp = juce::jmin (buffer.getNumSamples(),  kAnaBlock);
    preReady = preReady && preOffset < m_preIn.numSamples;
    const int  preCh    = preReady ? juce::jmin (m_preIn.numChannels, pns::kMaxChannels) : 0;
    const int  preSmp   = preReady ? juce::jlimit (0, kAnaBlock, m_preIn.numSamples - preOffset) : 0;
    const float* preRaw0 = preReady ? m_preIn.preData[0] + preOffset : nullptr;
    const float* preRaw1 = (preReady && preCh > 1) ? m_preIn.preData[1] + preOffset : preRaw0;

    // The analysis channel and the alignment lag, read once per block: every
    // use below must agree. While Post is playing the difference (#53), a
    // change to either is held until the difference has faded out: it
    // replaces the difference from the first sample of a block, too late for
    // a fade that starts there to hide.
    int mode = m_channelMode.load();
    int alignLag = m_alignLag.load();
    m_listenHold = (mode != m_appliedMode || alignLag != m_appliedLag) && m_listenMix > 0.0f && m_listenGate > 0.0f;
    if (m_listenHold) { mode = m_appliedMode; alignLag = m_appliedLag; }
    else              { m_appliedMode = mode; m_appliedLag = alignLag; }

    // A new channel is a new signal: drop the spectra and part-filled frames
    // of the old one, so the Tone view's averages restart from this channel
    // only (#29). Audio thread owns the accumulators; spectra under the lock.
    if (mode != m_specMode)
    {
        m_preAccumPos = m_postAccumPos = m_preRefAccumPos = 0;
        juce::ScopedLock sl (m_specLock);
        m_specMode = mode;   // the audio thread is the only writer, so reading it unlocked above is safe
        m_preSpectrum.fill (0.0f);
        m_postSpectrum.fill (0.0f);
        m_preRefSpectrum.fill (0.0f);
    }

    // ── Derive the analysis channel (L / R / Mid / Side) once, then feed it
    //    to every downstream measurement and the capture display ───────────
    {
        auto derive = [mode] (float l, float r) -> float
        {
            return (mode == ChanSide) ? 0.5f * (l - r)     // Side — stereo difference (L-R)/2
                 : (mode == ChanL)    ? l                  // L only
                 : (mode == ChanR)    ? r                  // R only
                                      : 0.5f * (l + r);    // L+R  — both channels combined (L+R)/2 [default]
        };

        const float* post0 = (numCh > 0) ? buffer.getReadPointer (0) : nullptr;
        const float* post1 = (numCh > 1) ? buffer.getReadPointer (1) : post0;
        for (int i = 0; i < numSmp; ++i)
            m_anaPost[i] = (post0 != nullptr) ? derive (post0[i], post1[i]) : 0.0f;

        const float* pre0 = preRaw0;
        const float* pre1 = preRaw1;
        for (int i = 0; i < preSmp; ++i)
            m_anaPre[i] = (pre0 != nullptr) ? derive (pre0[i], pre1[i]) : 0.0f;
        if (mode != ChanLR)
            for (int i = 0; i < preSmp; ++i)
                m_anaPreRef[i] = (pre0 != nullptr) ? 0.5f * (pre0[i] + pre1[i]) : 0.0f;

        // ── Stereo image analysis ─────────────────────────────────────────────
        // Reuses the raw L/R pointers above. Costs four extra FFTs per frame, so
        // it only runs while the Stereo tab is showing (set from switchTab).
        m_stereoSource.store (numCh > 1 && preCh > 1);
        if (m_stereoActive.load())
        {
            if (post0 != nullptr)
                pushStereoSamples (post0, post1, numSmp, m_stPostL, m_stPostR,
                                   m_stPostPos, m_stPostAcc, m_stBbPostLive, m_stBbPost);
            if (pre0 != nullptr)
                pushStereoSamples (pre0, pre1, preSmp, m_stPreL, m_stPreR,
                                   m_stPrePos, m_stPreAcc, m_stBbPreLive, m_stBbPre);
        }
    }

    // ── Append pre/post to the capture ring ───────────────────────────────
    // Channel 0 holds the derived analysis signal so the waveform / oscilloscope
    // views follow the L+R/Side selection; channels 1/2 carry raw L/R for the
    // Stereo goniometer, which needs the untouched pair. The ring advances by the
    // Post count, and Pre is zero-filled past preSmp so the two stay aligned.
    {
        const float* post0 = (numCh > 0) ? buffer.getReadPointer (0) : nullptr;
        const float* post1 = (numCh > 1) ? buffer.getReadPointer (1) : post0;
        const float* pre0  = (preSmp > 0) ? preRaw0 : nullptr;
        const float* pre1  = (preSmp > 0) ? preRaw1 : nullptr;

        writeCaptureRing (m_anaPost.data(), post0, post1,
                          (preSmp > 0) ? m_anaPre.data() : nullptr, pre0, pre1,
                          numSmp, preSmp);
    }

    // ── FFT accumulation (on the derived analysis channel) ────────────────
    pushSamplesToAccum (m_anaPost.data(), numSmp,
                        m_postAccum, m_postAccumPos, m_postSpectrum);

    // ── Harmonics: coherent averaging, only while the test tone is on ─────
    if (m_harmMeasuring.load())
    {
        takeHarmonicsReset();
        pushHarmonicsSamples (m_harmPost, m_anaPost.data(), numSmp);
        if (preSmp > 0)
            pushHarmonicsSamples (m_harmPre, m_anaPre.data(), preSmp);
        // Pre's block missed or short: keep its frame grid on Post's clock.
        pushHarmonicsGap (m_harmPre, numSmp - preSmp);
    }

    // ── Pre aligned to Post for the measurement engines ──────────────────
    // Written every block, Pre or not, so the ring stays on Post's clock.
    {
        // Track which ring samples are not real, current Pre, for the null.
        const int64_t w = (int64_t) m_alignWrite;
        if (mode != m_nullMode)
        {
            markStale (w - kAlignRingLen, w - 1);   // everything already in the ring
            m_nullMode = mode;
        }
        if (std::exchange (m_preSeqGap, false))
            markStale (w, w + numSmp - 1);          // Pre lost blocks: this one follows a gap
        else if (preSmp < numSmp)
            markStale (w + preSmp, w + numSmp - 1); // only the missing tail
        constexpr int mask = kAlignRingLen - 1;
        for (int i = 0; i < numSmp; ++i)
            m_alignRing[(size_t) ((m_alignWrite + (uint64_t) i) & mask)] = (i < preSmp) ? m_anaPre[(size_t) i] : 0.0f;
        for (int i = 0; i < numSmp; ++i)
            m_anaPreAligned[(size_t) i] = m_alignRing[(size_t) ((m_alignWrite + (uint64_t) i - (uint64_t) alignLag) & mask)];
        // Raw L and R too, for the two-curve EQ measurement.
        for (int i = 0; i < numSmp; ++i)
        {
            const size_t w = (size_t) ((m_alignWrite + (uint64_t) i) & mask);
            m_alignRingL[w] = (i < preSmp) ? preRaw0[i] : 0.0f;
            m_alignRingR[w] = (i < preSmp) ? preRaw1[i] : 0.0f;
        }
        for (int i = 0; i < numSmp; ++i)
        {
            const size_t r = (size_t) ((m_alignWrite + (uint64_t) i - (uint64_t) alignLag) & mask);
            m_anaPreAlignedL[(size_t) i] = m_alignRingL[r];
            m_anaPreAlignedR[(size_t) i] = m_alignRingR[r];
        }
        m_alignWrite += (uint64_t) numSmp;
    }

    // ── Null: Post minus aligned, gain-matched Pre ───────────────────────
    // Every block while active, Pre or not, so the engine stays on Post's
    // clock; a block whose aligned Pre isn't all real, current Pre is pushed
    // as invalid and keeps its frames out of the average. Each activation is
    // a new session (the gain is forgotten). While listening fades out after
    // the tab closes, the engine keeps running so the fade has a real
    // difference to fade.
    {
        const bool active = m_nullActive.load();
        if (active && ! m_nullWasActive) m_null.startSession();
        m_nullWasActive = active;
        if (active || m_listenMix > 0.0f)
        {
            // Per sample: is the aligned Pre real, and is there stale Pre
            // within one fade ahead (as far as the ring has been written:
            // `alignLag` samples past the read position)?
            const int64_t firstAligned = (int64_t) (m_alignWrite - (uint64_t) numSmp) - alignLag;
            // A range goes only once no allowed lag can read it: a later,
            // larger lag reads back over positions the current one has passed.
            dropStaleBefore ((int64_t) (m_alignWrite - (uint64_t) numSmp) - kMaxAlignLag);
            const double  sr   = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
            const int64_t fade = (int64_t) std::ceil (kListenFadeMs * 1.0e-3 * sr);
            bool allReal = true;
            for (int i = 0; i < numSmp; ++i)
            {
                const int64_t p = firstAligned + i;
                m_anaReal[(size_t) i]   = isStale (p) ? 0 : 1;
                m_anaGateOk[(size_t) i] = staleWithin (p, p + fade) ? 0 : 1;
                allReal &= m_anaReal[(size_t) i] != 0;
            }
            m_nullLive = m_null.push (m_anaPreAligned.data(), m_anaPost.data(), numSmp, alignLag,
                                      allReal, m_anaNull.data(), m_anaReal.data());
        }
        else
        {
            std::fill_n (m_anaNull.begin(), numSmp, 0.0f);
            std::fill_n (m_anaGateOk.begin(), numSmp, (uint8_t) 0);
            std::fill_n (m_anaReal.begin(),   numSmp, (uint8_t) 0);
            m_nullLive = false;
        }
    }

    if (preReady)
    {
        pushSamplesToAccum (m_anaPre.data(), preSmp,
                            m_preAccum, m_preAccumPos, m_preSpectrum);
        if (mode != ChanLR)
            pushSamplesToAccum (m_anaPreRef.data(), preSmp,
                                m_preRefAccum, m_preRefAccumPos, m_preRefSpectrum);

        // ── Linear transfer-function measurement (Pre → Post) ─────────────
        // Only while the noise stimulus is armed, so pausing Measure holds the
        // last curve instead of drifting onto program material.
        const int measN = juce::jmin (preSmp, numSmp);
        if (m_linearMeasuring.load())
        {
            juce::SpinLock::ScopedTryLockType resize (m_eqResizeLock);   // skip while resizing
            if (resize.isLocked())
                pushMeasurementSamples (m_anaPreAligned.data(), m_anaPost.data(), measN, false);
        }
        // Two-curve EQ: raw L/R in and out (needs a stereo bus on both sides).
        if (m_stereoMeasuring.load() && measN > 0)
            m_stereoMeasBlocked.store (numCh < 2 || preCh < 2);
        else if (! m_stereoMeasuring.load())
            m_stereoMeasBlocked.store (false);
        if (m_stereoMeasuring.load() && numCh > 1 && preCh > 1)
        {
            juce::SpinLock::ScopedTryLockType resize (m_eqResizeLock);
            if (resize.isLocked())
                pushStereoMeasurementSamples (m_anaPreAlignedL.data(), m_anaPreAlignedR.data(),
                                              buffer.getReadPointer (0), buffer.getReadPointer (1), measN, false);
        }

        // ── Dynamics engines — gated by Pre's active stimulus mode so each
        //    only runs (and interprets dynEnvPos) when its stimulus is live ──
        const uint32_t dynMode = m_preIn.dynModeActive;
        if (dynMode == 1)
            pushDynamicsSamples (m_anaPreAligned.data(), m_anaPost.data(), measN);
        else if (dynMode == 2)
        {
            // The aligned Pre is alignLag samples older, so it sits that much
            // earlier in the 1 s step cycle.
            const double   sr     = (m_measSampleRate > 0.0) ? m_measSampleRate : getSampleRate();
            const uint32_t period = (uint32_t) juce::jmax (1.0, sr);   // as pushEnvelopeSamples
            const uint32_t pos = (m_preIn.dynEnvPos + (uint32_t) preOffset) % period;
            pushEnvelopeSamples (m_anaPreAligned.data(), m_anaPost.data(), measN,
                                 (pos + period - (uint32_t) alignLag % period) % period);
        }
        else if (dynMode == 3)
            pushThdSweepSamples (m_anaPost.data(), measN, (double) m_preIn.dynEnvPos);
    }

    // ── RMS for dynamics display (on the derived analysis channel) ─────────
    {
        float postSumSq = 0.0f;
        for (int i = 0; i < numSmp; ++i)
            postSumSq += m_anaPost[i] * m_anaPost[i];
        const float postRms = std::sqrt (postSumSq / (float) juce::jmax (numSmp, 1));
        const float postDb  = 20.0f * std::log10 (juce::jmax (postRms, 1.0e-6f));

        float preDb    = -90.0f;
        bool  preValid = false;

        if (preSmp > 0)
        {
            float preSumSq = 0.0f;
            for (int i = 0; i < preSmp; ++i)
                preSumSq += m_anaPre[i] * m_anaPre[i];
            const float preRms = std::sqrt (preSumSq / (float) preSmp);
            preDb   = 20.0f * std::log10 (juce::jmax (preRms, 1.0e-6f));
            preValid = true;
        }

        juce::ScopedLock sl (m_rmsLock);
        m_lastRms = { preDb, postDb, preValid };
    }

    // ── Post's level before the channel is derived: the loudest of its raw
    //    channels. Lets the Tone view tell "Side is empty" from "no audio" ──
    {
        float most = 0.0f;
        for (int c = 0; c < numCh; ++c)
        {
            const float* x = buffer.getReadPointer (c);
            float sumSq = 0.0f;
            for (int i = 0; i < numSmp; ++i) sumSq += x[i] * x[i];
            most = juce::jmax (most, sumSq / (float) juce::jmax (numSmp, 1));
        }
        m_postInputDb.store (10.0f * std::log10 (juce::jmax (most, 1.0e-12f)));
    }

    // ── Listen to the difference (backlog #53). Last: everything above has
    //    read Post's own audio. Every edge we can see coming goes through one
    //    of two gains smoothed over kListenFadeMs: the mix (Post ->
    //    difference: the Listen switch, the tab, the window) and the gate on
    //    the difference (open only while the engine's gain is real: a fit
    //    this session; and held at 0 while a channel or lag change waits,
    //    see the top of analyseBlock). Stale Pre (a missed block) is seen in
    //    the ring `alignLag` samples before it plays, so the gate closes a
    //    fade ahead of it and opens again after; the engine plays silence,
    //    never Post, on the stale samples themselves. Only a chain with less
    //    latency than the fade gets a shorter fade (none at zero latency).
    //    Then a safety cap: the difference
    //    is never louder than Post's own recent peak, whatever the plugin
    //    under test just did (a polarity flip plays 2x Post until the gain
    //    re-fits). Never in an offline render: a bounce must be the track ─
    {
        const bool  listen = m_nullListen.load() && m_nullActive.load() && ! isNonRealtime();
        const float mixTo  = listen ? 1.0f : 0.0f;
        const float gateTo = (listen && m_nullLive && ! m_listenHold) ? 1.0f : 0.0f;
        if (mixTo > 0.0f || m_listenMix > 0.0f)
        {
            const double sr   = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
            const float  step = (float) (1000.0 / (kListenFadeMs * sr));
            const float  rel  = (float) std::exp (-1.0 / (kListenCapReleaseMs * 1.0e-3 * sr));
            const float  rise = (float) (1000.0 / (kListenCapReleaseMs * sr));
            auto toward = [step] (float v, float to) { return v + juce::jlimit (-step, step, to - v); };
            const int outCh = buffer.getNumChannels();
            for (int i = 0; i < numSmp; ++i)
            {
                m_listenMix  = toward (m_listenMix,  mixTo);
                // On stale Pre the difference is silence anyway: shut the
                // gate there, so the way back always fades in from 0.
                m_listenGate = m_anaReal[(size_t) i] ? toward (m_listenGate, m_anaGateOk[(size_t) i] ? gateTo : 0.0f)
                                                     : 0.0f;
                float d = m_listenGate * m_anaNull[(size_t) i];

                // Peak envelopes, instant attack: Post's loudest channel, and
                // the difference. The cap drops at once, recovers slowly.
                float pk = 0.0f;
                for (int c = 0; c < outCh; ++c) pk = juce::jmax (pk, std::abs (buffer.getReadPointer (c)[i]));
                m_listenEnvPost = juce::jmax (pk, m_listenEnvPost * rel);
                m_listenEnvDiff = juce::jmax (std::abs (d), m_listenEnvDiff * rel);
                const float capTo = m_listenEnvDiff > m_listenEnvPost ? m_listenEnvPost / m_listenEnvDiff : 1.0f;
                m_listenCap = juce::jmin (capTo, m_listenCap + rise);
                d = juce::jlimit (-1.0f, 1.0f, d * m_listenCap);

                for (int c = 0; c < outCh; ++c)
                {
                    float* x = buffer.getWritePointer (c);
                    x[i] += m_listenMix * (d - x[i]);
                }
            }
        }
        else
        {
            m_listenGate = 0.0f;
            m_listenCap  = 1.0f;
            m_listenEnvPost = m_listenEnvDiff = 0.0f;
        }
    }
}

void PlugNspectrPostProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    // Host bypass passes Post's input through. Listening starts over from
    // Post when it comes back, faded, instead of jumping to the difference.
    m_listenMix = m_listenGate = 0.0f;
    m_listenCap = 1.0f;
    m_listenEnvPost = m_listenEnvDiff = 0.0f;
    juce::AudioProcessor::processBlockBypassed (buffer, midi);
}

void PlugNspectrPostProcessor::injectProgramBlock (const juce::AudioBuffer<float>& pre,
                                                   juce::AudioBuffer<float>& post)
{
    const int n  = juce::jmin (pre.getNumSamples(), post.getNumSamples());
    const int ch = juce::jmin (pre.getNumChannels(), pns::kMaxChannels);
    for (int start = 0; start < n; start += kAnaBlock)
    {
        const int len = juce::jmin (kAnaBlock, n - start);
        m_preIn.numChannels   = ch;
        m_preIn.numSamples    = len;
        m_preIn.sampleRate    = getSampleRate();
        m_preIn.dynModeActive = 0;   // programme material, no stimulus
        for (int c = 0; c < ch; ++c)
            std::copy_n (pre.getReadPointer (c, start), len, m_preIn.preData[c]);
        juce::AudioBuffer<float> view (post.getArrayOfWritePointers(), post.getNumChannels(), start, len);
        analyseBlock (view, true, 0);
    }
}

//==============================================================================
// Capture ring: append with wraparound. Called from the audio thread.
void PlugNspectrPostProcessor::writeCaptureRing (
    const float* postDerived, const float* postL, const float* postR,
    const float* preDerived,  const float* preL,  const float* preR,
    int n, int preN)
{
    if (n <= 0) return;

    // A block larger than the ring would make `rest` exceed it and walk the
    // second copy loop off the end. Unreachable while kAnaBlock (4096) is far
    // below kCaptureRingLen (65536), but the two live in different headers, so
    // fail loudly in debug and clamp in release rather than corrupt the heap.
    jassert (n <= kCaptureRingLen);
    n    = juce::jmin (n, kCaptureRingLen);
    preN = juce::jmin (preN, n);

    juce::ScopedLock sl (m_captureLock);
    if (m_capRingPost.getNumSamples() < kCaptureRingLen) return;   // not prepared yet

    const int start = (int) (m_capWritePos % (uint64_t) kCaptureRingLen);
    const int first = juce::jmin (n, kCaptureRingLen - start);
    const int rest  = n - first;

    // src == nullptr writes silence, so a missing Pre still advances the ring and
    // stays time-aligned with Post rather than skewing it.
    auto put = [&] (juce::AudioBuffer<float>& ring, int ch, const float* src, int valid)
    {
        float* d = ring.getWritePointer (ch);
        for (int i = 0; i < first; ++i)
            d[start + i] = (src != nullptr && i < valid) ? src[i] : 0.0f;
        for (int i = 0; i < rest; ++i)
            d[i] = (src != nullptr && (first + i) < valid) ? src[first + i] : 0.0f;
    };

    put (m_capRingPost, 0,     postDerived, n);
    put (m_capRingPost, kCapL, postL,       n);
    put (m_capRingPost, kCapR, postR,       n);
    put (m_capRingPre,  0,     preDerived,  preN);
    put (m_capRingPre,  kCapL, preL,        preN);
    put (m_capRingPre,  kCapR, preR,        preN);

    m_capWritePos += (uint64_t) n;
}

int PlugNspectrPostProcessor::readCaptureSince (uint64_t& readPos,
                                               juce::AudioBuffer<float>& outPre,
                                               juce::AudioBuffer<float>& outPost) const
{
    juce::ScopedLock sl (m_captureLock);

    const uint64_t w = m_capWritePos;
    if (readPos > w) readPos = w;             // ring was reset under us
    uint64_t avail = w - readPos;
    if (avail == 0) return 0;

    if (avail > (uint64_t) kCaptureRingLen)   // caller fell behind; keep the newest
    {
        // readPos still ends up at w below, so the caller can see the shortfall
        // as (newReadPos - oldReadPos) - n and account for the lost time.
        avail = (uint64_t) kCaptureRingLen;
        readPos = w - avail;
    }

    const int n = (int) avail;
    if (outPre .getNumChannels() != kCaptureChannels || outPre .getNumSamples() < n)
        outPre .setSize (kCaptureChannels, n, false, true, false);
    if (outPost.getNumChannels() != kCaptureChannels || outPost.getNumSamples() < n)
        outPost.setSize (kCaptureChannels, n, false, true, false);

    const int start = (int) (readPos % (uint64_t) kCaptureRingLen);
    const int first = juce::jmin (n, kCaptureRingLen - start);
    const int rest  = n - first;

    for (int ch = 0; ch < kCaptureChannels; ++ch)
    {
        outPost.copyFrom (ch, 0,     m_capRingPost, ch, start, first);
        outPre .copyFrom (ch, 0,     m_capRingPre,  ch, start, first);
        if (rest > 0)
        {
            outPost.copyFrom (ch, first, m_capRingPost, ch, 0, rest);
            outPre .copyFrom (ch, first, m_capRingPre,  ch, 0, rest);
        }
    }

    readPos = w;
    return n;
}

void PlugNspectrPostProcessor::injectTestCapture (const juce::AudioBuffer<float>& pre,
                                                  const juce::AudioBuffer<float>& post,
                                                  float preDb, float postDb)
{
    {
        const int n    = post.getNumSamples();
        const int preN = pre.getNumSamples();
        auto ch = [] (const juce::AudioBuffer<float>& b, int c) -> const float*
                  { return b.getNumChannels() > c ? b.getReadPointer (c) : nullptr; };
        writeCaptureRing (ch (post, 0), ch (post, kCapL), ch (post, kCapR),
                          ch (pre,  0), ch (pre,  kCapL), ch (pre,  kCapR),
                          n, preN);
    }
    {
        juce::ScopedLock sl (m_rmsLock);
        m_lastRms = { preDb, postDb, true };
    }
}

void PlugNspectrPostProcessor::getSpectra (
    std::array<float, kNumSpecBins>& outPre,
    std::array<float, kNumSpecBins>& outPost) const
{
    juce::ScopedLock sl (m_specLock);
    outPre  = m_preSpectrum;
    outPost = m_postSpectrum;
}

int PlugNspectrPostProcessor::getToneSpectra (std::array<float, kNumSpecBins>& outPre,
                                              std::array<float, kNumSpecBins>& outPost,
                                              std::array<float, kNumSpecBins>& outPreRef) const
{
    juce::ScopedLock sl (m_specLock);
    outPre  = m_preSpectrum;
    outPost = m_postSpectrum;
    if (m_specMode != ChanLR) outPreRef = m_preRefSpectrum;
    return m_specMode;
}

PlugNspectrPostProcessor::RmsPair PlugNspectrPostProcessor::getRms() const
{
    juce::ScopedLock sl (m_rmsLock);
    return m_lastRms;
}

//==============================================================================
// Stereo engine. See StereoResult in the header for the maths; in short we FFT L
// and R, then accumulate |L|², |R|² and Re{L·conj(R)} per bin. Width and
// correlation both derive from those three exactly.
void PlugNspectrPostProcessor::accumulateStereoFrame (
    const std::array<float, kFftSize>& l,
    const std::array<float, kFftSize>& r,
    StereoAccum& acc,
    const StereoBroadband& bbLive, StereoBroadband& bbPub)
{
    auto forward = [this] (const std::array<float, kFftSize>& src,
                           std::array<float, 2 * kFftSize>& work)
    {
        std::copy (src.begin(), src.end(), work.begin());
        std::fill (work.begin() + kFftSize, work.end(), 0.0f);
        m_window.multiplyWithWindowingTable (work.data(), kFftSize);
        m_fft.performRealOnlyForwardTransform (work.data(), true);
    };

    forward (l, m_stWorkA);
    forward (r, m_stWorkB);

    // Exponential forgetting so the display tracks the material instead of
    // averaging the whole session. ~2 s at 2048-sample frames.
    constexpr double kDecay = 0.90;

    juce::ScopedLock sl (m_stereoLock);
    for (int k = 0; k < kNumSpecBins; ++k)
    {
        const double lr_ = m_stWorkA[k * 2], li = m_stWorkA[k * 2 + 1];
        const double rr_ = m_stWorkB[k * 2], ri = m_stWorkB[k * 2 + 1];

        const double sll   = lr_ * lr_ + li * li;
        const double srr   = rr_ * rr_ + ri * ri;
        const double slrRe = lr_ * rr_ + li * ri;      // Re{L·conj(R)}

        acc.sll  [k] = acc.sll  [k] * kDecay + sll   * (1.0 - kDecay);
        acc.srr  [k] = acc.srr  [k] * kDecay + srr   * (1.0 - kDecay);
        acc.slrRe[k] = acc.slrRe[k] * kDecay + slrRe * (1.0 - kDecay);
    }
    ++acc.frames;
    // Publish the broadband triple here so the reader always sees ll/rr/lr from
    // the same moment — correlation is meaningless if they are mixed.
    bbPub = bbLive;
}

void PlugNspectrPostProcessor::pushStereoSamples (
    const float* l, const float* r, int n,
    std::array<float, kFftSize>& accumL,
    std::array<float, kFftSize>& accumR,
    int& pos, StereoAccum& acc,
    StereoBroadband& bbLive, StereoBroadband& bbPub)
{
    if (l == nullptr || r == nullptr) return;
    if (m_stResetLive.exchange (false)) { m_stBbPreLive = {}; m_stBbPostLive = {}; }

    // Broadband sums, decayed per block, for the correlation / mono-loss readouts.
    // Accumulated privately here; published under the lock on frame completion.
    constexpr double kBbDecay = 0.95;
    StereoBroadband& bb = bbLive;
    double ll = 0.0, rr = 0.0, lr = 0.0;
    for (int i = 0; i < n; ++i)
    {
        ll += (double) l[i] * l[i];
        rr += (double) r[i] * r[i];
        lr += (double) l[i] * r[i];
    }
    const double inv = 1.0 / juce::jmax (1, n);
    bb.ll = bb.ll * kBbDecay + (ll * inv) * (1.0 - kBbDecay);
    bb.rr = bb.rr * kBbDecay + (rr * inv) * (1.0 - kBbDecay);
    bb.lr = bb.lr * kBbDecay + (lr * inv) * (1.0 - kBbDecay);

    for (int i = 0; i < n; ++i)
    {
        accumL[pos] = l[i];
        accumR[pos] = r[i];
        if (++pos >= kFftSize)
        {
            pos = 0;
            accumulateStereoFrame (accumL, accumR, acc, bbLive, bbPub);
        }
    }
}

void PlugNspectrPostProcessor::injectStereoBlock (const float* preL, const float* preR,
                                                  const float* postL, const float* postR,
                                                  int n)
{
    // The caller is explicitly supplying an L/R pair, so this counts as a stereo
    // source — real mono detection stays in processBlock (numCh/preCh).
    m_stereoSource.store (true);
    pushStereoSamples (preL,  preR,  n, m_stPreL,  m_stPreR,  m_stPrePos,
                       m_stPreAcc,  m_stBbPreLive,  m_stBbPre);
    pushStereoSamples (postL, postR, n, m_stPostL, m_stPostR, m_stPostPos,
                       m_stPostAcc, m_stBbPostLive, m_stBbPost);
}

void PlugNspectrPostProcessor::getStereo (StereoResult& out) const
{
    // Snapshot under the lock, then do the logs/sqrts outside it. The audio
    // thread needs this same lock to publish frames, so holding it across ~4k
    // transcendental ops would make the audio thread wait on UI-thread maths.
    StereoAccum     preAcc, postAcc;
    StereoBroadband bbPre, bbPost;
    {
        juce::ScopedLock sl (m_stereoLock);
        preAcc  = m_stPreAcc;
        postAcc = m_stPostAcc;
        bbPre   = m_stBbPre;
        bbPost  = m_stBbPost;
    }

    // A bin is only trustworthy once there is real energy in it; below that the
    // width ratio is noise divided by noise.
    auto fill = [] (const StereoAccum& acc,
                    std::array<float, kNumSpecBins>& width,
                    std::array<float, kNumSpecBins>& corr,
                    std::array<bool,  kNumSpecBins>* valid)
    {
        double peak = 0.0;
        for (int k = 0; k < kNumSpecBins; ++k)
            peak = juce::jmax (peak, acc.sll[k] + acc.srr[k]);
        const double gate = peak * 1.0e-6;   // -60 dB below the loudest bin

        for (int k = 0; k < kNumSpecBins; ++k)
        {
            const double sll = acc.sll[k], srr = acc.srr[k], slr = acc.slrRe[k];
            const double mid  = juce::jmax (0.0, (sll + srr + 2.0 * slr) * 0.25);
            const double side = juce::jmax (0.0, (sll + srr - 2.0 * slr) * 0.25);

            width[k] = (mid > 0.0 && side > 0.0)
                     ? (float) juce::jmax ((double) kStereoFloorDb, 10.0 * std::log10 (side / mid))
                     : kStereoFloorDb;

            const double den = std::sqrt (sll * srr);
            corr[k] = (den > 0.0) ? (float) juce::jlimit (-1.0, 1.0, slr / den) : 1.0f;

            if (valid != nullptr)
                (*valid)[k] = (sll + srr) > gate;
        }
    };

    fill (preAcc,  out.widthPre,  out.corrPre,  &out.valid);
    // Post shares the Pre validity mask: a bin is comparable only where both have
    // energy, and Pre is the reference.
    std::array<bool, kNumSpecBins> postValid {};
    fill (postAcc, out.widthPost, out.corrPost, &postValid);
    for (int k = 0; k < kNumSpecBins; ++k)
        out.valid[k] = out.valid[k] && postValid[k];

    // ── Broadband readouts ────────────────────────────────────────────────────
    auto broadband = [] (const StereoBroadband& bb, float& widthDb, float& corr, float& monoLoss)
    {
        const double den = std::sqrt (bb.ll * bb.rr);
        corr = (den > 0.0) ? (float) juce::jlimit (-1.0, 1.0, bb.lr / den) : 1.0f;

        const double mid  = juce::jmax (0.0, (bb.ll + bb.rr + 2.0 * bb.lr) * 0.25);
        const double side = juce::jmax (0.0, (bb.ll + bb.rr - 2.0 * bb.lr) * 0.25);
        widthDb = (mid > 0.0 && side > 0.0)
                ? (float) juce::jmax ((double) kStereoFloorDb, 10.0 * std::log10 (side / mid))
                : kStereoFloorDb;

        // Level lost when summed to mono: mid RMS against the stereo RMS.
        const double stereoPow = (bb.ll + bb.rr) * 0.5;
        monoLoss = (stereoPow > 0.0 && mid > 0.0)
                 ? (float) juce::jmax (-40.0, 10.0 * std::log10 (mid / stereoPow))
                 : (stereoPow > 0.0 ? -40.0f : 0.0f);
    };

    broadband (bbPre,  out.bbWidthPre,  out.bbCorrPre,  out.monoLossPre);
    broadband (bbPost, out.bbWidthPost, out.bbCorrPost, out.monoLossPost);

    out.stereoSource = m_stereoSource.load();
}

void PlugNspectrPostProcessor::resetStereo()
{
    juce::ScopedLock sl (m_stereoLock);
    m_stPreAcc  = StereoAccum {};
    m_stPostAcc = StereoAccum {};
    m_stBbPre   = StereoBroadband {};
    m_stBbPost  = StereoBroadband {};
    // The live sums belong to the audio thread (updated without the lock), so
    // ask it to clear them rather than racing its read-modify-write.
    m_stResetLive.store (true);
}

//==============================================================================
// Saved state. <PlugNspectrPostState version="1" channelMode=".." eqFftSize="..">
// with the editor's tree as a <UI> child. Unknown properties and children are
// ignored on load, and missing ones keep their defaults (PnsState.h).
void PlugNspectrPostProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::ValueTree root (kStateTag);
    root.setProperty ("version",     kStateVersion,     nullptr);
    root.setProperty ("channelMode", getChannelMode(),  nullptr);
    root.setProperty ("eqFftSize",   getEqFftSize(),    nullptr);
    root.setProperty ("thdnBand",    pns::analysis::kThdnBands[thdnBand()].key, nullptr);
    root.appendChild (getUiState(), nullptr);
    if (auto xml = root.createXml())
        copyXmlToBinary (*xml, dest);
}

void PlugNspectrPostProcessor::setStateInformation (const void* data, int size)
{
    if (data == nullptr || size <= 0) return;
    const auto xml = getXmlFromBinary (data, size);
    if (xml == nullptr || ! xml->hasTagName (kStateTag)) return;   // not ours: keep the defaults
    const auto root = juce::ValueTree::fromXml (*xml);
    if (! root.isValid() || (int) root.getProperty ("version", 0) < 1) return;

    if (root.hasProperty ("channelMode")) setChannelMode ((int) root["channelMode"]);
    if (root.hasProperty ("eqFftSize"))   setEqFftSize   ((int) root["eqFftSize"]);
    {
        // The project's band; one saved before #64, or one this build doesn't
        // know, is the default (not whatever the instance had: a preset
        // recall into a live instance must not carry it over).
        int band = 0;
        for (int b = 0; b < pns::analysis::kNumThdnBands; ++b)
            if (root["thdnBand"].toString() == pns::analysis::kThdnBands[b].key) band = b;
        setThdnBand (band);
    }
    const auto ui = root.getChildWithName ("UI");
    auto copy = (ui.isValid() ? ui : juce::ValueTree ("UI")).createCopy();
    juce::ScopedLock sl (m_stateLock);   // new tree and generation together:
    m_uiState = std::move (copy);        // an editor push can't land between them
    ++m_stateGen;
}

juce::ValueTree PlugNspectrPostProcessor::getUiState() const
{
    juce::ScopedLock sl (m_stateLock);
    return m_uiState.createCopy();
}

void PlugNspectrPostProcessor::setUiState (const juce::ValueTree& ui)
{
    auto copy = ui.createCopy();
    juce::ScopedLock sl (m_stateLock);
    m_uiState = std::move (copy);
}

bool PlugNspectrPostProcessor::setUiStateFromEditor (const juce::ValueTree& ui, int gen)
{
    {
        auto copy = ui.createCopy();
        juce::ScopedLock sl (m_stateLock);
        if (gen != m_stateGen.load() || m_uiState.isEquivalentTo (copy)) return false;
        m_uiState = std::move (copy);
    }
    // Post has no parameters, so this is how a host learns the project changed
    // (VST3: setDirty). Without it a freeze could be lost with no save prompt.
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
    return true;
}

//==============================================================================
juce::AudioProcessorEditor* PlugNspectrPostProcessor::createEditor()
{
#ifndef PNS_HEADLESS_TESTS
    return new PlugNspectrPostEditor (*this);
#else
    return nullptr;                 // unit-test target links no editor
#endif
}

#ifndef PNS_NO_PLUGIN_ENTRY   // Biltroy Scope wraps this processor and has its own entry point
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PlugNspectrPostProcessor();
}
#endif
