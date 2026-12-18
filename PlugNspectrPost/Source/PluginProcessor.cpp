/*
  ==============================================================================
    PlugNspectrPost  –  PluginProcessor.cpp
  ==============================================================================
*/

#include "PluginProcessor.h"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <limits>

namespace
{
// A NaN or Inf from the plugin, or a level so huge the FFT overflows (#138).
// A frame holding one is left out of an average, which would otherwise stay
// NaN for good (decay * NaN is NaN).
bool allFinite (const float* v, size_t n)
{
    return std::all_of (v, v + n, [] (float x) { return std::isfinite (x); });
}
} // namespace

//==============================================================================
PlugNspectrPostProcessor::PlugNspectrPostProcessor()
    : AudioProcessor (BusesProperties()
                     .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                     .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    // A stored, cleared or renamed curve is a change to the project.
    m_refs.onChanged = [this] { updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true)); };
    setEqFftSize (kEqFftDefault);
    // 3 channels: 0 = derived analysis signal (waveform / oscilloscope),
    // 1 = raw L, 2 = raw R (goniometer on the Stereo tab). Never resized: a
    // reader may copy from it at any time.
    m_capRingPre .setSize (kCaptureChannels, kCaptureRingLen);
    m_capRingPost.setSize (kCaptureChannels, kCaptureRingLen);
    m_capRingPre .clear();
    m_capRingPost.clear();
}

PlugNspectrPostProcessor::~PlugNspectrPostProcessor()
{
    if (m_eqWorker != nullptr)
    {
        m_eqWorker->signalThreadShouldExit();
        m_eqWake.post();
        m_eqWorker->stopThread (2000);
    }
    m_ipc.close();
}

//==============================================================================
void PlugNspectrPostProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    m_ipc.open();          // create-or-open the IPC segment, off the audio thread
    m_released.store (false);
    m_measSampleRate = sampleRate;
    m_null.prepare (sampleRate);
    m_sweep.prepare (sampleRate);
    m_sweepAnalyser.clearStatus();   // the captures it spoke of are gone
    if (m_eqWorker == nullptr)
    {
        m_eqWorker = std::make_unique<EqWorker> (*this);
        m_eqWorker->startThread();
    }

    // The ring is a fixed size independent of the host block size — that
    // independence is the point, so there is no samplesPerBlock-derived
    // allocation here any more.
    juce::ignoreUnused (samplesPerBlock);
    // The audio thread isn't running here. The ring keeps its old samples (a
    // reader's cursor is clamped to the new positions, so none is read again);
    // a reader copying now sees the epoch move and starts over.
    m_capEpoch.fetch_add (1);
    m_capReserve .store (0);
    m_capWritePos.store (0);
    m_capInvalidEnd.store (0);   // a position in the old numbering would hold readings for that long

    resetMeasurement();
    resetStereoMeasurement();
    m_transfer.prepare (sampleRate);
    resetEnvelope();
    resetStereo();
    m_harm.prepare (sampleRate);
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
    m_invalidOut.prepare (sampleRate);
    m_ba.prepare (sampleRate);   // and the match is measured afresh
    m_ba.forgetMatch();
    m_baReadout.store (kNoMatch);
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

// Per sample of this block's aligned Pre: is it real, and is there stale Pre
// within one fade ahead (as far as the ring has been written: `alignLag`
// samples past the read position)? True if every sample is real.
bool PlugNspectrPostProcessor::alignedRealFlags (int numSmp, int alignLag, uint8_t* real, uint8_t* gateOk) const noexcept
{
    const int64_t firstAligned = (int64_t) (m_alignWrite - (uint64_t) numSmp) - alignLag;
    const double  sr   = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
    const int64_t fade = (int64_t) std::ceil (kListenFadeMs * 1.0e-3 * sr);
    bool allReal = true;
    for (int i = 0; i < numSmp; ++i)
    {
        const int64_t p = firstAligned + i;
        real[i]   = isStale (p) ? 0 : 1;
        gateOk[i] = staleWithin (p, p + fade) ? 0 : 1;
        allReal &= real[i] != 0;
    }
    return allReal;
}

void PlugNspectrPostProcessor::releaseResources()
{
    // The segment stays mapped: a host may call this off the message thread
    // while the editor reads the link status from it (#127). Post's
    // heartbeat stops with its blocks; the destructor unmaps it. Kept
    // mapped, it would still carry the editor's commands to Pre, so no
    // stimulus starts until the host prepares Post again.
    m_released.store (true);
}

bool PlugNspectrPostProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
     && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    return layouts.getMainOutputChannelSet() == layouts.getMainInputChannelSet();
}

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

            // A channel change still waiting to land, or the editor copying
            // the spectra: skip publishing this frame rather than label it
            // wrong or wait for the lock on the audio thread (#139).
            if (m_specChangePending) continue;
            // While the plugin's output is invalid (and its hold after), no
            // spectrum is published, Pre's included: the views' averages and
            // peaks hold together, never NaN for good or pinned by a blow-up,
            // and never live Pre against held Post (#138).
            if (m_invalidOut.holding() || ! allFinite (m_fftWorkBuf.data(), (size_t) (2 * kNumSpecBins))) continue;
            const juce::ScopedTryLock sl (m_specLock);
            if (! sl.isLocked()) continue;
            for (int k = 0; k < kNumSpecBins; ++k)
            {
                // In double: a loud enough frame's re * re overflows a float.
                const double re = m_fftWorkBuf[k * 2];
                const double im = m_fftWorkBuf[k * 2 + 1];
                outSpectrum[k] = (float) (std::sqrt (re * re + im * im) / (kFftSize / 2));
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
                                                       const float* post, int n, bool inlineFft, uint32_t gen)
{
    if (pre == nullptr || post == nullptr) return;
    const int N = m_eqN;

    // A reset from the UI (`gen`, read by the caller before it decided to
    // push this block): the frame being filled is ours, restart it here.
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
            m_eqWake.post();   // never blocks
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
    const int N = m_eqN, bins = eqBins();
    if (! pns::allValid (pre, (size_t) N) || ! pns::allValid (post, (size_t) N)) return;   // #138
    countEqFrame();
    // Exponential forgetting — converges in a few seconds while still
    // tracking parameter changes on the plugin under analysis.
    constexpr double kDecay = 0.9;

    std::copy (pre,  pre  + N, m_measPreFft.begin());
    std::copy (post, post + N, m_measPostFft.begin());
    std::fill (m_measPreFft.begin()  + N, m_measPreFft.end(),  0.0f);
    std::fill (m_measPostFft.begin() + N, m_measPostFft.end(), 0.0f);
    m_eqWindow->multiplyWithWindowingTable (m_measPreFft.data(),  (size_t) N);
    m_eqWindow->multiplyWithWindowingTable (m_measPostFft.data(), (size_t) N);
    m_eqFft->performRealOnlyForwardTransform (m_measPreFft.data(),  true);
    m_eqFft->performRealOnlyForwardTransform (m_measPostFft.data(), true);
    if (! allFinite (m_measPreFft.data(), (size_t) (2 * N)) || ! allFinite (m_measPostFft.data(), (size_t) (2 * N)))
        return;

    juce::ScopedLock sl (m_measLock);
    if (gen != m_measGen.load()) return;   // reset during the FFTs: this frame is from before it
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
    // Snapshot under the lock, then do the ~8k sqrt/log/atan2 outside it: the
    // EQ worker takes this lock to publish every measurement frame.
    {
        juce::ScopedLock sl (m_measLock);
        out.frames         = m_measFrames;
        out.latencySamples = m_latencySamples;
        out.alignSamples   = m_alignLag.load();
        out.sampleRate     = measSampleRate();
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
    if (resize.isLocked()) pushMeasurementSamples (pre, post, n, true, m_measGen.load());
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
                                                             bool inlineFft, uint32_t gen)
{
    if (preL == nullptr || preR == nullptr || postL == nullptr || postR == nullptr) return;
    const float* src[4] = { preL, preR, postL, postR };
    const int N = m_eqN;

    // A reset from the UI (`gen`, as in pushMeasurementSamples): the frame
    // being filled is ours, restart it here.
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
            m_eqWake.post();   // never blocks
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
    for (int c = 0; c < 4; ++c)
        if (! pns::allValid (frame[c], (size_t) m_eqN)) return;   // #138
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
            if (! allFinite (m_mimoFft[c].data(), (size_t) (2 * N))) return;
        }
        juce::ScopedLock sl (m_mimoLock);
        if (gen != m_mimoGen.load()) return;   // reset during the FFTs: this frame is from before it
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
    out.sampleRate   = measSampleRate();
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
    for (;;)
    {
        const int bins = eqBins();
        MimoAccum fresh (bins);           // allocate outside the lock the worker takes
        if (m_mimoResetPauseForTest) m_mimoResetPauseForTest();
        const juce::ScopedLock sl (m_mimoLock);
        if (bins != eqBins()) continue;   // resized since (setEqFftSize holds this lock): size it again
        std::swap (m_mimo, fresh);
        m_mimoFrames  = 0;
        m_mimoLatency = 0;
        ++m_mimoGen;                      // the audio thread restarts its frame; frames in flight are dropped
        return;
    }                                     // (the lock is let go before the old vectors are freed)
}

void PlugNspectrPostProcessor::setNoiseLevelDb (double db)
{
    db = pns::clampNoiseLevelDb (db);
    if (m_noiseLevelDb.exchange (db) == db) return;
    ++m_noiseLevelGen;   // the audio thread waits again, whatever Pre reports next
    // Start the curves over rather than average two levels into one.
    resetMeasurement();
    resetStereoMeasurement();
}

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
    clearDriveFamily();   // one family, one channel
}

void PlugNspectrPostProcessor::injectStereoMeasurementBlock (const float* preL, const float* preR,
                                                             const float* postL, const float* postR, int n)
{
    juce::SpinLock::ScopedTryLockType resize (m_eqResizeLock);
    if (resize.isLocked()) pushStereoMeasurementSamples (preL, preR, postL, postR, n, true, m_mimoGen.load());
}

//==============================================================================
// EQ worker: takes the frames the audio thread hands over and does the FFTs.
void PlugNspectrPostProcessor::EqWorker::run()
{
    while (! threadShouldExit())
    {
        m_p.m_eqWake.wait (200);   // a post, or a look now and then
        if (threadShouldExit()) break;
        if (m_p.m_eqWorkHookForTest) m_p.m_eqWorkHookForTest();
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
// Dynamics transfer curve (PnsTransfer.h).
void PlugNspectrPostProcessor::getDynamics (DynResult& out) const
{
    TransferResult t;
    getTransfer (t);
    out.sampleRate = t.sampleRate;
    constexpr int from = (int) ((kDynMinDb - kTransferMinDb) / kTransferBinW);
    static_assert (from + kDynBins == kTransferBins, "the view's range ends at 0 dBFS, as the engine's");
    for (int b = 0; b < kDynBins; ++b)
    {
        out.outDb[(size_t) b] = t.outDb[AllWindows][(size_t) (from + b)];
        out.valid[(size_t) b] = t.valid[AllWindows][(size_t) (from + b)];
    }
}

void PlugNspectrPostProcessor::getTransfer (TransferResult& out) const
{
    out.sampleRate = measSampleRate();
    m_transfer.read (out);
}

// The ramp Post asks Pre for. New settings get a new stimulus id (which Pre
// echoes) and empty the curves: Post averages again once Pre plays them.
void PlugNspectrPostProcessor::setRamp (const pns::PNS_CmdBlock& c)
{
    const bool same = c.rampStartDb == m_rampAsked.rampStartDb && c.rampEndDb == m_rampAsked.rampEndDb
                   && c.rampToneHz  == m_rampAsked.rampToneHz  && c.rampSeconds == m_rampAsked.rampSeconds
                   && c.rampBack    == m_rampAsked.rampBack;
    if (same) return;
    m_rampAsked = c;
    ++m_stimulusId;
    resetDynamics();
}

void PlugNspectrPostProcessor::resetDynamics()
{
    m_transfer.reset();
}

void PlugNspectrPostProcessor::injectDynamicsBlock (const float* pre, const float* post, int n)
{   // no ramp position: AllWindows only
    m_transfer.push (pre, post, n, 0, 0, 0, true);
}

//==============================================================================
// Attack/release envelope (PnsEnvelope.h).
void PlugNspectrPostProcessor::getEnvelope (EnvResult& out) const
{
    out.sampleRate = measSampleRate();
    m_envelope.read (out.grDb, out.valid);
}

void PlugNspectrPostProcessor::getEnvelopeCurve (EnvelopeCurve& out) const
{
    m_envelope.read (out);
}

pns::EnvelopeFit PlugNspectrPostProcessor::getEnvelopeFit() const
{
    const double sr = measSampleRate();
    auto curve = std::make_unique<EnvelopeCurve>();   // ~40 KB: not on the stack
    m_envelope.read (*curve);
    const auto shape = pns::StepShape::of (m_stepAsked.stepLevelDb, m_stepAsked.stepSeconds,
                                           m_stepAsked.stepToneHz, sr);
    return pns::fitEnvelope (*curve, shape, sr);
}

void PlugNspectrPostProcessor::resetEnvelope()
{
    m_envelope.reset();
}

// The step Post asks Pre for. New settings get a new stimulus id (which Pre
// echoes) and empty the bins: Post averages again once Pre plays them.
void PlugNspectrPostProcessor::setStep (const pns::PNS_CmdBlock& c)
{
    // As Pre will play them, so settings that play the same (a NaN, or two
    // values past a limit) are no change.
    const double sr = (measSampleRate() > 0.0 ? measSampleRate() : 48000.0);
    const auto asked = pns::StepShape::of (c.stepLevelDb, c.stepSeconds, c.stepToneHz, sr);
    const auto now   = pns::StepShape::of (m_stepAsked.stepLevelDb, m_stepAsked.stepSeconds, m_stepAsked.stepToneHz, sr);
    if (asked == now) return;
    m_stepAsked = c;
    m_stepToneHz = asked.toneHz;
    ++m_stimulusId;
    resetEnvelope();
}

void PlugNspectrPostProcessor::injectEnvelopeBlock (const float* pre, const float* post,
                                                    int n, uint32_t envPosAtStart, uint32_t period)
{
    const double sr = measSampleRate();
    m_envelope.push (pre, post, n, envPosAtStart, period > 0 ? period : (uint32_t) juce::jmax (1.0, sr), sr, true,
                     pns::EnvelopeEngine::windowFor (m_stepToneHz.load(), sr));
}

//==============================================================================
void PlugNspectrPostProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                             juce::MidiBuffer& /*midiMessages*/)
{
    juce::ScopedNoDenormals noDenormals;
    watchPluginOutput (buffer);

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
    const AnaBlock in = anaBlockInputs (buffer, preReady, preOffset);
    dropSpectraOnChannelChange (in.mode);
    deriveAnalysisChannel (buffer, in);
    writeCaptureBlock (buffer, in);
    pushSamplesToAccum (m_anaPost.data(), in.numSmp, m_postAccum, m_postAccumPos, m_postSpectrum);
    pushHarmonicsBlock (in);
    alignPreBlock (in);
    runNullBlock (in);
    pushSweepBlock (in);
    if (in.preReady)
        pushPreMeasurements (buffer, in);
    updateBlockRms (in);
    updatePostInputLevel (buffer, in);
    measureBeforeAfter (buffer, in);
    playDifference (buffer, in);   // after everything above has read Post's own audio
    playBeforeAfter (buffer, in);
}

PlugNspectrPostProcessor::AnaBlock PlugNspectrPostProcessor::anaBlockInputs (const juce::AudioBuffer<float>& buffer,
                                                                             bool preReady, int preOffset)
{
    AnaBlock in;
    in.numCh     = juce::jmin (buffer.getNumChannels(), pns::kMaxChannels);
    in.numSmp    = juce::jmin (buffer.getNumSamples(),  kAnaBlock);
    in.preReady  = preReady && preOffset < m_preIn.numSamples;
    in.preOffset = preOffset;
    in.preCh     = in.preReady ? juce::jmin (m_preIn.numChannels, pns::kMaxChannels) : 0;
    in.preSmp    = in.preReady ? juce::jlimit (0, kAnaBlock, m_preIn.numSamples - preOffset) : 0;
    in.preRaw0   = in.preReady ? m_preIn.preData[0] + preOffset : nullptr;
    in.preRaw1   = (in.preReady && in.preCh > 1) ? m_preIn.preData[1] + preOffset : in.preRaw0;
    holdModeWhileListening (in);
    return in;
}

// The analysis channel and the alignment lag, read once per block: every use
// must agree. While Post is playing the difference (#53), a change to either
// is held until the difference has faded out: it replaces the difference from
// the first sample of a block, too late for a fade that starts there to hide.
void PlugNspectrPostProcessor::holdModeWhileListening (AnaBlock& in)
{
    int mode = m_channelMode.load();
    int alignLag = m_alignLag.load();
    // Before/after's Pre too (#54): it plays the whole programme, not a residual.
    m_listenHold = (mode != m_appliedMode || alignLag != m_appliedLag)
                && ((m_listenMix > 0.0f && m_listenGate > 0.0f) || m_ba.preAudible());
    if (m_listenHold) { mode = m_appliedMode; alignLag = m_appliedLag; }
    else              { m_appliedMode = mode; m_appliedLag = alignLag; }
    in.mode = mode;
    in.alignLag = alignLag;
}

// A new channel is a new signal: drop the spectra and part-filled frames of
// the old one, so the Tone view's averages restart from this channel only
// (#29). Audio thread owns the accumulators; spectra under the lock.
void PlugNspectrPostProcessor::dropSpectraOnChannelChange (int mode)
{
    if (mode == m_specMode)
    {
        // Switched back before a pending change landed: the partial frames
        // hold the other channel.
        if (m_specChangePending) m_preAccumPos = m_postAccumPos = m_preRefAccumPos = 0;
        m_specChangePending = false;
        return;
    }
    // The partial frames are the audio thread's own: restart them now, so no
    // frame mixes two channels. If the editor holds the lock, the change lands
    // on a later block and nothing is published until it does, rather than
    // wait for the lock on the audio thread (#139).
    m_preAccumPos = m_postAccumPos = m_preRefAccumPos = 0;
    const juce::ScopedTryLock sl (m_specLock);
    m_specChangePending = ! sl.isLocked() || m_spectraBusyForTest;
    if (m_specChangePending) return;
    m_specMode = mode;   // the audio thread is the only writer, so reading it unlocked above is safe
    m_preSpectrum.fill (0.0f);
    m_postSpectrum.fill (0.0f);
    m_preRefSpectrum.fill (0.0f);
}

// The analysis channel (L / R / Mid / Side), derived once and fed to every
// downstream measurement; and the stereo image analysis on the raw pairs.
void PlugNspectrPostProcessor::deriveAnalysisChannel (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    const int mode = in.mode;
    auto derive = [mode] (float l, float r) -> float
    {
        return (mode == ChanSide) ? 0.5f * (l - r)     // Side — stereo difference (L-R)/2
             : (mode == ChanL)    ? l                  // L only
             : (mode == ChanR)    ? r                  // R only
                                  : 0.5f * (l + r);    // L+R  — both channels combined (L+R)/2 [default]
    };

    const float* post0 = (in.numCh > 0) ? buffer.getReadPointer (0) : nullptr;
    const float* post1 = (in.numCh > 1) ? buffer.getReadPointer (1) : post0;
    for (int i = 0; i < in.numSmp; ++i)
        m_anaPost[i] = (post0 != nullptr) ? derive (post0[i], post1[i]) : 0.0f;

    const float* pre0 = in.preRaw0;
    const float* pre1 = in.preRaw1;
    for (int i = 0; i < in.preSmp; ++i)
        m_anaPre[i] = (pre0 != nullptr) ? derive (pre0[i], pre1[i]) : 0.0f;
    if (mode != ChanLR)
        for (int i = 0; i < in.preSmp; ++i)
            m_anaPreRef[i] = (pre0 != nullptr) ? 0.5f * (pre0[i] + pre1[i]) : 0.0f;

    // Stereo image: four extra FFTs per frame, so only while the Stereo tab
    // is showing (set from switchTab).
    m_stereoSource.store (in.numCh > 1 && in.preCh > 1);
    if (m_stereoActive.load())
    {
        if (post0 != nullptr)
            pushStereoSamples (post0, post1, in.numSmp, m_stPostL, m_stPostR,
                               m_stPostPos, m_stPostAcc, m_stPostAccPub, m_stBbPostLive, m_stBbPost);
        if (pre0 != nullptr)
            pushStereoSamples (pre0, pre1, in.preSmp, m_stPreL, m_stPreR,
                               m_stPrePos, m_stPreAcc, m_stPreAccPub, m_stBbPreLive, m_stBbPre);
    }
}

// The capture ring: channel 0 holds the derived analysis signal so the
// waveform / oscilloscope views follow the L+R/Side selection; channels 1/2
// carry raw L/R for the Stereo goniometer, which needs the untouched pair.
// The ring advances by the Post count, and Pre is zero-filled past preSmp so
// the two stay aligned.
void PlugNspectrPostProcessor::writeCaptureBlock (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    const float* post0 = (in.numCh > 0) ? buffer.getReadPointer (0) : nullptr;
    const float* post1 = (in.numCh > 1) ? buffer.getReadPointer (1) : post0;
    const float* pre0  = (in.preSmp > 0) ? in.preRaw0 : nullptr;
    const float* pre1  = (in.preSmp > 0) ? in.preRaw1 : nullptr;
    writeCaptureRing (m_anaPost.data(), post0, post1,
                      (in.preSmp > 0) ? m_anaPre.data() : nullptr, pre0, pre1,
                      in.numSmp, in.preSmp);
}

// Intermodulation (#65): the twin tone's two sides, from the Harmonics averages.
void PlugNspectrPostProcessor::getImd (ImdResult& out) const
{
    HarmResult h;
    m_harm.read (h, measSampleRate());
    pns::imd::readAverages (out, pns::imd::standardFor (m_harmShape.load()), h.sampleRate, h.fftSize,
                            h.specPreDb, h.preFrames, h.specPostDb, h.frames);
}

// Harmonics: coherent averaging, only while the test tone is on.
void PlugNspectrPostProcessor::pushHarmonicsBlock (const AnaBlock& in)
{
    // Pre's block missed or short: its frame grid keeps Post's clock.
    if (m_harm.measuring())
        m_harm.pushBlock (m_anaPost.data(), in.numSmp, m_anaPre.data(), in.preSmp);
}

// Pre aligned to Post for the measurement engines. Written every block, Pre
// or not, so the ring stays on Post's clock.
void PlugNspectrPostProcessor::alignPreBlock (const AnaBlock& in)
{
    const int numSmp = in.numSmp, preSmp = in.preSmp, alignLag = in.alignLag;
    // Track which ring samples are not real, current Pre, for the null.
    const int64_t w = (int64_t) m_alignWrite;
    if (in.mode != m_nullMode)
    {
        markStale (w - kAlignRingLen, w - 1);   // everything already in the ring
        m_nullMode = in.mode;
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
        const size_t wi = (size_t) ((m_alignWrite + (uint64_t) i) & mask);
        m_alignRingL[wi] = (i < preSmp) ? in.preRaw0[i] : 0.0f;
        m_alignRingR[wi] = (i < preSmp) ? in.preRaw1[i] : 0.0f;
    }
    for (int i = 0; i < numSmp; ++i)
    {
        const size_t r = (size_t) ((m_alignWrite + (uint64_t) i - (uint64_t) alignLag) & mask);
        m_anaPreAlignedL[(size_t) i] = m_alignRingL[r];
        m_anaPreAlignedR[(size_t) i] = m_alignRingR[r];
    }
    m_alignWrite += (uint64_t) numSmp;
    // A stale range goes only once no allowed lag can read it: a later, larger
    // lag reads back over positions the current one has passed. Every block,
    // so the list never fills (a full list stretches its last range over
    // everything since: real Pre read as stale).
    dropStaleBefore ((int64_t) (m_alignWrite - (uint64_t) numSmp) - kMaxAlignLag);
}

// Null: Post minus aligned, gain-matched Pre. Every block while active, Pre
// or not, so the engine stays on Post's clock; a block whose aligned Pre isn't
// all real, current Pre is pushed as invalid and keeps its frames out of the
// average. Each activation is a new session (the gain is forgotten). While
// listening fades out after the tab closes, the engine keeps running so the
// fade has a real difference to fade.
void PlugNspectrPostProcessor::runNullBlock (const AnaBlock& in)
{
    const int numSmp = in.numSmp, alignLag = in.alignLag;
    const bool active = m_nullActive.load();
    if (active && ! m_nullWasActive) m_null.startSession();
    m_nullWasActive = active;
    if (! active && m_listenMix <= 0.0f)
    {
        std::fill_n (m_anaNull.begin(), numSmp, 0.0f);
        std::fill_n (m_anaGateOk.begin(), numSmp, (uint8_t) 0);
        std::fill_n (m_anaReal.begin(),   numSmp, (uint8_t) 0);
        m_nullLive = false;
        return;
    }
    const bool allReal = alignedRealFlags (numSmp, alignLag, m_anaReal.data(), m_anaGateOk.data());
    m_nullLive = m_null.push (m_anaPreAligned.data(), m_anaPost.data(), numSmp, alignLag,
                              allReal, m_anaNull.data(), m_anaReal.data());
}

// With a Pre block: Pre's spectra, then the Pre -> Post measurements.
void PlugNspectrPostProcessor::pushPreMeasurements (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    pushSamplesToAccum (m_anaPre.data(), in.preSmp, m_preAccum, m_preAccumPos, m_preSpectrum);
    if (in.mode != ChanLR)
        pushSamplesToAccum (m_anaPreRef.data(), in.preSmp, m_preRefAccum, m_preRefAccumPos, m_preRefSpectrum);

    // Linear transfer function: only while the noise stimulus is armed, so
    // pausing Measure holds the last curve instead of drifting onto program.
    const int measN = juce::jmin (in.preSmp, in.numSmp);
    // The averages' generations first, then whether this block is at the
    // level asked for: a level change between the two restarts the frame
    // with the block left out rather than in.
    const uint32_t measGen = m_measGen.load(), mimoGen = m_mimoGen.load();
    int frame = kEqFftMax;   // the frame length, read as the EQ engines read it (never mid-resize)
    {
        juce::SpinLock::ScopedTryLockType resize (m_eqResizeLock);
        if (resize.isLocked()) frame = m_eqN;
    }
    const double playing = m_preIn.noiseLevelDb;
    const uint32_t levelGen = m_noiseLevelGen.load();
    const bool atLevel = m_noiseMatch.accept (playing != pns::kNoNoiseDb, playing, m_noiseLevelDb.load(),
                                              in.alignLag + frame, measN, levelGen != m_noiseLevelSeen);
    m_noiseLevelSeen = levelGen;
    if (m_linearMeasuring.load() && atLevel)
    {
        juce::SpinLock::ScopedTryLockType resize (m_eqResizeLock);   // skip while resizing
        if (resize.isLocked())
            pushMeasurementSamples (m_anaPreAligned.data(), m_anaPost.data(), measN, false, measGen);
    }
    // Two-curve EQ: raw L/R in and out (needs a stereo bus on both sides).
    if (m_stereoMeasuring.load() && measN > 0)
        m_stereoMeasBlocked.store (in.numCh < 2 || in.preCh < 2);
    else if (! m_stereoMeasuring.load())
        m_stereoMeasBlocked.store (false);
    if (m_stereoMeasuring.load() && atLevel && in.numCh > 1 && in.preCh > 1)
    {
        juce::SpinLock::ScopedTryLockType resize (m_eqResizeLock);
        if (resize.isLocked())
            pushStereoMeasurementSamples (m_anaPreAlignedL.data(), m_anaPreAlignedR.data(),
                                          buffer.getReadPointer (0), buffer.getReadPointer (1), measN, false, mimoGen);
    }
    pushDynamicsBlock (in, measN);
}

// The dynamics engines, gated by Pre's active stimulus mode so each only runs
// (and interprets dynEnvPos) while its stimulus is live.
void PlugNspectrPostProcessor::pushDynamicsBlock (const AnaBlock& in, int measN)
{
    const uint32_t dynMode = m_preIn.dynModeActive;
    // Pre reports the mode asked for; with the tone on it plays the tone,
    // and reports no ramp cycle.
    const bool rampPlays = dynMode == pns::StimLevelRamp && m_preIn.cycleLength > 0;
    if (! rampPlays) m_rampPlaying = false;
    if (rampPlays)
    {
        // Only blocks Pre played with the ramp asked for, once the aligned
        // Pre has caught up with them (alignLag) and a window has passed;
        // and no stale Pre. The ramp starting (armed again, or after the
        // tone) waits too: until then the aligned Pre is what played before.
        const uint32_t id = m_stimulusId.load();
        const bool asked = m_rampMatch.accept (true, (double) m_preIn.stimulusId, (double) id,
                                               in.alignLag + m_transfer.windowLength(), measN,
                                               id != m_stimulusSeen || ! m_rampPlaying);
        m_stimulusSeen = id;
        m_rampPlaying  = true;
        const int64_t firstAligned = (int64_t) (m_alignWrite - (uint64_t) in.numSmp) - in.alignLag;
        const bool    real  = ! staleWithin (firstAligned, firstAligned + measN - 1);
        // The aligned Pre is alignLag samples older: that much earlier in the cycle.
        const int64_t cycle = m_preIn.cycleLength;
        const int64_t pos   = cycle > 0 ? (((int64_t) m_preIn.dynEnvPos + in.preOffset - in.alignLag) % cycle + cycle) % cycle : 0;
        m_transfer.push (m_anaPreAligned.data(), m_anaPost.data(), measN, (uint32_t) pos,
                         m_preIn.riseLength, (uint32_t) cycle, asked && real);
    }

    // The step, as the ramp: only blocks Pre played with the step asked
    // for, a window after the aligned Pre has caught up with them (on new
    // settings, and whenever the step starts), and no stale Pre.
    const bool stepPlays = dynMode == pns::StimLevelStep && m_preIn.cycleLength > 0;
    if (! stepPlays) m_stepPlaying = false;
    if (stepPlays)
    {
        const double   sr = measSampleRate();
        const uint32_t id = m_stimulusId.load();
        if (! m_stepPlaying) m_envelope.restartCycle();   // the plugin comes to it from whatever it did
        const bool asked = m_stepMatch.accept (true, (double) m_preIn.stimulusId, (double) id,
                                               in.alignLag + pns::EnvelopeEngine::kMaxWin, measN,
                                               id != m_stepSeen || ! m_stepPlaying);
        m_stepSeen    = id;
        m_stepPlaying = true;
        const int64_t firstAligned = (int64_t) (m_alignWrite - (uint64_t) in.numSmp) - in.alignLag;
        const bool    real  = ! staleWithin (firstAligned, firstAligned + measN - 1);
        // The aligned Pre is alignLag samples older: that much earlier in the cycle.
        const int64_t cycle = m_preIn.cycleLength;
        const int64_t pos   = (((int64_t) m_preIn.dynEnvPos + in.preOffset - in.alignLag) % cycle + cycle) % cycle;
        m_envelope.push (m_anaPreAligned.data(), m_anaPost.data(), measN, (uint32_t) pos, (uint32_t) cycle, sr,
                         asked && real, pns::EnvelopeEngine::windowFor (m_stepToneHz.load(), sr));
    }
}

// The sweep, every block: aligned Pre and Post, with where they fall in
// Pre's cycle (the aligned Pre is alignLag samples older, so that much
// earlier in it). Only while measuring and while Pre plays the sweep the
// engine records (its length, at the engine's rate); otherwise the capture
// under way is dropped. A block whose aligned Pre isn't all real, current
// Pre goes in as invalid, and the cycle it is in is dropped.
void PlugNspectrPostProcessor::pushSweepBlock (const AnaBlock& in)
{
    const int measN = juce::jmin (in.preSmp, in.numSmp);
    const int cycle = m_sweep.cycleSamples();
    const bool running = in.preReady && measN > 0 && cycle > 0
                      && m_preIn.dynModeActive == pns::StimSweep
                      && (int) m_preIn.sweepLength == m_sweep.length()
                      && std::abs (m_preIn.sampleRate - m_measSampleRate.load()) <= 0.5;
    m_sweepRunning.store (running);
    if (! running || ! m_sweepMeasuring.load()) { m_sweep.idle(); return; }
    const int64_t firstAligned = (int64_t) (m_alignWrite - (uint64_t) in.numSmp) - in.alignLag;
    const bool    real = ! staleWithin (firstAligned, firstAligned + measN - 1);
    const int64_t pos  = ((int64_t) m_preIn.dynEnvPos + in.preOffset - in.alignLag) % cycle;
    m_sweep.push (m_anaPreAligned.data(), m_anaPost.data(), measN, (int) ((pos + cycle) % cycle), real);
}

pns::PNS_CmdBlock PlugNspectrPostProcessor::withSweepCommand (pns::PNS_CmdBlock c) const
{
    const bool other = c.testToneActive != 0 || c.measureActive != 0 || c.dynMeasureMode != pns::StimOff;
    if (! m_sweepMeasuring.load() || other) return c;
    c.dynMeasureMode  = pns::StimSweep;
    c.sweepLength     = (uint32_t) m_sweep.length();
    c.testToneLevelDb = m_sweepAnalyser.driveFamilyOn() ? m_sweepAnalyser.nextDriveLevelDb() : m_sweepLevelDb.load();
    return c;
}

// RMS for the dynamics display, on the derived analysis channel.
// The mean square of x's valid samples (pns::InvalidOutputWatch), or -1 when
// none is or the sum overflows: such a block is left out, so a level read
// from it holds rather than turning NaN for good in a view's smoothing (#138).
static double validMeanSquare (const float* x, int n)
{
    double sumSq = 0.0;
    int    k = 0;
    for (int i = 0; i < n; ++i)
        if (! pns::InvalidOutputWatch::invalid (x[i])) { sumSq += (double) x[i] * x[i]; ++k; }
    return k > 0 && std::isfinite (sumSq) ? sumSq / k : -1.0;
}

void PlugNspectrPostProcessor::updateBlockRms (const AnaBlock& in)
{
    const double postMs = validMeanSquare (m_anaPost.data(), in.numSmp);
    if (postMs < 0.0) return;   // held: nothing valid from the plugin
    const float postDb = 20.0f * std::log10 (juce::jmax ((float) std::sqrt (postMs), 1.0e-6f));

    float preDb    = -90.0f;
    bool  preValid = false;
    if (in.preSmp > 0)
    {
        const double preMs = validMeanSquare (m_anaPre.data(), in.preSmp);
        if (preMs < 0.0)
        {
            const auto last = getRms();   // Pre's level holds; Post's still moves
            preDb = last.preDb;
            preValid = last.preValid;
        }
        else
        {
            preDb   = 20.0f * std::log10 (juce::jmax ((float) std::sqrt (preMs), 1.0e-6f));
            preValid = true;
        }
    }
    publishRms ({ preDb, postDb, preValid });
}

// Post's level before the channel is derived: the loudest of its raw
// channels. Lets the Tone view tell "Side is empty" from "no audio".
void PlugNspectrPostProcessor::updatePostInputLevel (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    double most = -1.0;
    for (int c = 0; c < in.numCh; ++c)
        most = juce::jmax (most, validMeanSquare (buffer.getReadPointer (c), in.numSmp));
    if (most < 0.0) return;   // held: nothing valid from the plugin (#138)
    m_postInputDb.store (10.0f * std::log10 (juce::jmax ((float) most, 1.0e-12f)));
}

// Listen to the difference (backlog #53). Every edge we can see coming goes
// through one of two gains smoothed over kListenFadeMs: the mix (Post ->
// difference: the Listen switch, the tab, the window) and the gate on the
// difference (open only while the engine's gain is real: a fit this session;
// and held at 0 while a channel or lag change waits, see
// holdModeWhileListening). Stale Pre (a missed block) is seen in the ring
// `alignLag` samples before it plays, so the gate closes a fade ahead of it
// and opens again after; the engine plays silence, never Post, on the stale
// samples themselves. Only a chain with less latency than the fade gets a
// shorter fade (none at zero latency). Then a safety cap: the difference is
// never louder than Post's own recent peak, whatever the plugin under test
// just did (a polarity flip plays 2x Post until the gain re-fits). Never in
// an offline render: a bounce must be the track.
void PlugNspectrPostProcessor::playDifference (juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    const bool  listen = m_nullListen.load() && m_nullActive.load() && ! isNonRealtime();
    const float mixTo  = listen ? 1.0f : 0.0f;
    const float gateTo = (listen && m_nullLive && ! m_listenHold) ? 1.0f : 0.0f;
    if (mixTo <= 0.0f && m_listenMix <= 0.0f)
    {
        m_listenGate = 0.0f;
        m_listenCap  = 1.0f;
        m_listenEnvPost = m_listenEnvDiff = 0.0f;
        return;
    }
    const double sr   = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
    const float  step = (float) (1000.0 / (kListenFadeMs * sr));
    const float  rel  = (float) std::exp (-1.0 / (kListenCapReleaseMs * 1.0e-3 * sr));
    const float  rise = (float) (1000.0 / (kListenCapReleaseMs * sr));
    const int outCh = buffer.getNumChannels();
    for (int i = 0; i < in.numSmp; ++i)
    {
        const float d = listenSample (buffer, i, mixTo, gateTo, step, rel, rise);
        for (int c = 0; c < outCh; ++c)
        {
            // A NaN or Inf from the plugin is played as silence (#138).
            float* x = buffer.getWritePointer (c);
            const float post = std::isfinite (x[i]) ? x[i] : 0.0f;
            x[i] = post + m_listenMix * (d - post);
        }
    }
}

// One sample of the difference to play: the mix and gate moved one step, the
// capped difference returned.
float PlugNspectrPostProcessor::listenSample (const juce::AudioBuffer<float>& buffer, int i, float mixTo,
                                              float gateTo, float step, float rel, float rise)
{
    auto toward = [step] (float v, float to) { return v + juce::jlimit (-step, step, to - v); };
    m_listenMix  = toward (m_listenMix,  mixTo);
    // On stale Pre the difference is silence anyway: shut the gate there, so
    // the way back always fades in from 0.
    m_listenGate = m_anaReal[(size_t) i] ? toward (m_listenGate, m_anaGateOk[(size_t) i] ? gateTo : 0.0f)
                                         : 0.0f;
    // A NaN or Inf from the plugin counts as silence (#138): one Inf would
    // hold the envelopes at Inf, and the cap open, for good.
    const float n = m_anaNull[(size_t) i];
    const float d = std::isfinite (n) ? m_listenGate * n : 0.0f;
    // Peak envelopes, instant attack: Post's loudest channel, and the
    // difference. The cap drops at once, recovers slowly.
    float pk = 0.0f;
    for (int c = 0; c < buffer.getNumChannels(); ++c)
    {
        const float x = buffer.getReadPointer (c)[i];
        if (std::isfinite (x)) pk = juce::jmax (pk, std::abs (x));
    }
    m_listenEnvPost = juce::jmax (pk, m_listenEnvPost * rel);
    m_listenEnvDiff = juce::jmax (std::abs (d), m_listenEnvDiff * rel);
    const float capTo = m_listenEnvDiff > m_listenEnvPost ? m_listenEnvPost / m_listenEnvDiff : 1.0f;
    m_listenCap = juce::jmin (capTo, m_listenCap + rise);
    return juce::jlimit (-1.0f, 1.0f, d * m_listenCap);
}

// The loudness of Post's own output (before any listening) and of the
// aligned Pre, on real Pre only.
void PlugNspectrPostProcessor::measureBeforeAfter (const juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    // Play after a stop starts a new match. The one held over the stop may
    // be from other audio, or another setting of the plugin, and would turn
    // After down until a new one formed. Before stays silent meanwhile, and
    // After starts at its own level rather than gliding up from the old match.
    // Only a stop of a quarter of a second or more: a host that reports one
    // stopped block at a loop or a locate keeps its match.
    if (! m_transportPlaying.load())
        m_baStopped += (juce::int64) in.numSmp;
    else
    {
        const double sr = getSampleRate() > 0.0 ? getSampleRate() : 48000.0;
        if (m_baStopped > 0 && m_baStopped >= (juce::int64) (0.25 * sr))
            m_ba.forgetMatch();
        m_baStopped = 0;
    }

    const int n = in.numSmp, outCh = buffer.getNumChannels();
    if (n <= 0 || outCh <= 0) return;
    const bool allReal = alignedRealFlags (n, in.alignLag, m_baReal.data(), m_baGateOk.data());
    const float* postL = buffer.getReadPointer (0);
    const float* postR = outCh > 1 ? buffer.getReadPointer (1) : postL;
    m_ba.measure (postL, postR, m_anaPreAlignedL.data(), m_anaPreAlignedR.data(), n, allReal, outCh == 1);
    const float none = std::numeric_limits<float>::quiet_NaN();
    m_baReadout.store ({ m_ba.matchValid()   ? m_ba.matchDb() : none,
                         m_ba.matchInForce() ? m_ba.matchDb() : none });
}

void PlugNspectrPostProcessor::playBeforeAfter (juce::AudioBuffer<float>& buffer, const AnaBlock& in)
{
    // An offline render is the track from its first sample: no fade out of
    // the monitor into it.
    if (isNonRealtime()) { m_ba.reset(); return; }
    const bool active = m_baOn.load() && ! (m_nullListen.load() && m_nullActive.load());
    m_ba.process (buffer.getArrayOfWritePointers(), juce::jmin (buffer.getNumChannels(), pns::kMaxChannels),
                  m_anaPreAlignedL.data(), m_anaPreAlignedR.data(), m_baReal.data(), m_baGateOk.data(),
                  in.numSmp, active, m_baBefore.load(), m_baMatch.load(), m_listenHold);
}

void PlugNspectrPostProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    // Host bypass passes Post's input through. Listening starts over from
    // Post when it comes back, faded, instead of jumping to the difference.
    m_listenMix = m_listenGate = 0.0f;
    m_listenCap = 1.0f;
    m_listenEnvPost = m_listenEnvDiff = 0.0f;
    m_ba.reset();
    juce::AudioProcessor::processBlockBypassed (buffer, midi);
}

void PlugNspectrPostProcessor::injectProgramBlock (const juce::AudioBuffer<float>& pre,
                                                   juce::AudioBuffer<float>& post)
{
    injectProgramBlock (pre, post, {});   // programme material, no stimulus
}

void PlugNspectrPostProcessor::injectProgramBlock (const juce::AudioBuffer<float>& pre,
                                                   juce::AudioBuffer<float>& post, const PreStimulus& stim)
{
    // As processBlock: one Pre block per host block (at most a payload's
    // worth), analysed in kAnaBlock pieces at their offset into it.
    const int n  = juce::jmin (pre.getNumSamples(), post.getNumSamples());
    const int ch = juce::jmin (pre.getNumChannels(), pns::kMaxChannels);
    watchPluginOutput (post);
    for (int block = 0; block < n; block += pns::kMaxSamples)
    {
        const int len = juce::jmin (pns::kMaxSamples, n - block);
        m_preIn.numChannels   = ch;
        m_preIn.numSamples    = len;
        m_preIn.sampleRate    = getSampleRate();
        m_preIn.dynModeActive = stim.mode;
        m_preIn.dynEnvPos     = stim.position + (uint32_t) block;
        m_preIn.sweepLength   = stim.sweepLength;
        m_preIn.noiseLevelDb  = stim.noiseLevelDb;
        m_preIn.stimulusId    = stim.stimulusId;
        m_preIn.cycleLength   = stim.cycleLength;
        m_preIn.riseLength    = stim.riseLength;
        for (int c = 0; c < ch; ++c)
            std::copy_n (pre.getReadPointer (c, block), len, m_preIn.preData[c]);
        for (int start = 0; start < len; start += kAnaBlock)
        {
            juce::AudioBuffer<float> view (post.getArrayOfWritePointers(), post.getNumChannels(),
                                           block + start, juce::jmin (kAnaBlock, len - start));
            analyseBlock (view, true, start);
        }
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

    const uint64_t w = m_capWritePos.load (std::memory_order_relaxed);   // only this thread writes it
    m_capReserve.store (w + (uint64_t) n, std::memory_order_relaxed);
    std::atomic_thread_fence (std::memory_order_release);   // the reserve is seen before any sample it covers

    const int start = (int) (w % (uint64_t) kCaptureRingLen);
    const int first = juce::jmin (n, kCaptureRingLen - start);
    const int rest  = n - first;

    // src == nullptr writes silence, so a missing Pre still advances the ring and
    // stays time-aligned with Post rather than skewing it. NaN and Inf are
    // written as silence too, so no view draws or sums one (#138); a finite
    // runaway level is drawn as it is, and the views' readings skip it while
    // pluginOutputInvalid().
    auto clean = [] (float x) { return std::isfinite (x) ? x : 0.0f; };
    auto put = [&] (juce::AudioBuffer<float>& ring, int ch, const float* src, int valid)
    {
        float* d = ring.getWritePointer (ch);
        for (int i = 0; i < first; ++i)
            d[start + i] = (src != nullptr && i < valid) ? clean (src[i]) : 0.0f;
        for (int i = 0; i < rest; ++i)
            d[i] = (src != nullptr && (first + i) < valid) ? clean (src[first + i]) : 0.0f;
    };

    put (m_capRingPost, 0,     postDerived, n);
    put (m_capRingPost, kCapL, postL,       n);
    put (m_capRingPost, kCapR, postR,       n);
    put (m_capRingPre,  0,     preDerived,  preN);
    put (m_capRingPre,  kCapL, preL,        preN);
    put (m_capRingPre,  kCapR, preR,        preN);

    // Where the last invalid sample went, before the write position that
    // publishes it (#138).
    int lastBad = -1;
    for (const auto* src : { postDerived, postL, postR })
        if (src != nullptr)
            for (int i = n - 1; i > lastBad; --i)
                if (pns::InvalidOutputWatch::invalid (src[i])) { lastBad = i; break; }
    for (const auto* src : { preDerived, preL, preR })
        if (src != nullptr)
            for (int i = preN - 1; i > lastBad; --i)
                if (pns::InvalidOutputWatch::invalid (src[i])) { lastBad = i; break; }
    if (lastBad >= 0)
        m_capInvalidEnd.store (w + (uint64_t) lastBad + 1, std::memory_order_relaxed);

    m_capWritePos.store (w + (uint64_t) n, std::memory_order_release);
}

int PlugNspectrPostProcessor::readCaptureSince (uint64_t& readPos,
                                               juce::AudioBuffer<float>& outPre,
                                               juce::AudioBuffer<float>& outPost) const
{
    // Sized before anything is read, for the most a read can return.
    for (auto* out : { &outPre, &outPost })
        if (out->getNumChannels() != kCaptureChannels || out->getNumSamples() < kCaptureRingLen)
            out->setSize (kCaptureChannels, kCaptureRingLen, false, true, false);
    // A read the writer overtook whole tries again; if every try is overtaken,
    // the cursor stays put, so the time it spans isn't lost to a caller that
    // ignores an empty read: the next read reports it.
    for (int t = 0; t < kCaptureReadTries; ++t)
        if (const int n = tryReadCapture (readPos, outPre, outPost); n >= 0) return n;
    return 0;
}

int PlugNspectrPostProcessor::tryReadCapture (uint64_t& readPos, juce::AudioBuffer<float>& outPre,
                                              juce::AudioBuffer<float>& outPost) const
{
    const uint32_t epoch = m_capEpoch.load (std::memory_order_acquire);
    const uint64_t w = m_capWritePos.load (std::memory_order_acquire);
    if (readPos > w) readPos = w;             // ring was reset under us
    // A caller that fell behind gets the newest ring's worth; readPos still
    // ends up at w, so it can see the shortfall as (newReadPos - oldReadPos) - n.
    const uint64_t from = std::max (readPos, w > (uint64_t) kCaptureRingLen ? w - (uint64_t) kCaptureRingLen : 0);
    if (w == from) { readPos = w; return 0; }

    copyCapture (from, (int) (w - from), outPre, outPost);
    if (m_capReadPauseForTest) m_capReadPauseForTest();

    // Samples the writer may have reached while we copied: everything a ring
    // behind where it has reserved up to.
    std::atomic_thread_fence (std::memory_order_acquire);
    const uint64_t reserve = m_capReserve.load (std::memory_order_relaxed);
    if (m_capEpoch.load (std::memory_order_relaxed) != epoch)   // reset under us: start over from it
    {
        readPos = m_capWritePos.load (std::memory_order_acquire);
        return 0;
    }
    const uint64_t safe = reserve > (uint64_t) kCaptureRingLen ? reserve - (uint64_t) kCaptureRingLen : 0;
    const uint64_t dropped = safe > from ? safe - from : 0;
    if (dropped >= w - from) return -1;      // all of it overwritten
    const int n = (int) (w - from - dropped);
    if (dropped > 0)
        for (auto* out : { &outPre, &outPost })
            for (int ch = 0; ch < kCaptureChannels; ++ch)
                std::memmove (out->getWritePointer (ch), out->getReadPointer (ch) + dropped, (size_t) n * sizeof (float));
    readPos = w;
    return n;
}

// The ring from absolute position `from` for n samples (n <= the ring's
// length), into the start of outPre / outPost.
void PlugNspectrPostProcessor::copyCapture (uint64_t from, int n, juce::AudioBuffer<float>& outPre,
                                            juce::AudioBuffer<float>& outPost) const
{
    const int start = (int) (from % (uint64_t) kCaptureRingLen);
    const int first = juce::jmin (n, kCaptureRingLen - start);
    const int rest  = n - first;
    for (int ch = 0; ch < kCaptureChannels; ++ch)
    {
        outPost.copyFrom (ch, 0, m_capRingPost, ch, start, first);
        outPre .copyFrom (ch, 0, m_capRingPre,  ch, start, first);
        if (rest > 0)
        {
            outPost.copyFrom (ch, first, m_capRingPost, ch, 0, rest);
            outPre .copyFrom (ch, first, m_capRingPre,  ch, 0, rest);
        }
    }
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
        publishRms ({ preDb, postDb, true });
    }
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
    return unpackRms (m_lastRms.load (std::memory_order_relaxed));
}

static_assert (std::atomic<uint64_t>::is_always_lock_free, "the audio thread publishes the levels without a lock");

uint64_t PlugNspectrPostProcessor::packRms (const RmsPair& r) noexcept
{
    const float pre = r.preValid ? r.preDb : std::numeric_limits<float>::quiet_NaN();
    uint32_t a = 0, b = 0;
    std::memcpy (&a, &pre, sizeof a);
    std::memcpy (&b, &r.postDb, sizeof b);
    return (uint64_t) a << 32 | b;
}

PlugNspectrPostProcessor::RmsPair PlugNspectrPostProcessor::unpackRms (uint64_t bits) noexcept
{
    const auto a = (uint32_t) (bits >> 32), b = (uint32_t) bits;
    RmsPair r;
    float pre = 0.0f;
    std::memcpy (&pre, &a, sizeof pre);
    std::memcpy (&r.postDb, &b, sizeof r.postDb);
    r.preValid = ! std::isnan (pre);
    if (r.preValid) r.preDb = pre;
    return r;
}

//==============================================================================
// Stereo engine. See StereoResult in the header for the maths; in short we FFT L
// and R, then accumulate |L|², |R|² and Re{L·conj(R)} per bin. Width and
// correlation both derive from those three exactly.
void PlugNspectrPostProcessor::accumulateStereoFrame (
    const std::array<float, kFftSize>& l,
    const std::array<float, kFftSize>& r,
    StereoAccum& acc, StereoAccum& accPub,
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

    if (! pns::allValid (l.data(), l.size()) || ! pns::allValid (r.data(), r.size())) return;   // #138
    forward (l, m_stWorkA);
    forward (r, m_stWorkB);
    if (! allFinite (m_stWorkA.data(), m_stWorkA.size()) || ! allFinite (m_stWorkB.data(), m_stWorkB.size()))
        return;

    // Exponential forgetting so the display tracks the material instead of
    // averaging the whole session. ~2 s at 2048-sample frames.
    constexpr double kDecay = 0.90;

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
    // Publish, if no reader holds the lock (the next frame does otherwise),
    // with the broadband triple from the same moment: correlation is
    // meaningless if ll/rr/lr are mixed. Sums begun before a reset aren't.
    if (m_stereoBeforePublishForTest) m_stereoBeforePublishForTest();
    const juce::ScopedTryLock sl (m_stereoLock);
    if (! sl.isLocked() || m_stGen.load (std::memory_order_relaxed) != m_stGenSeen) return;
    accPub = acc;
    bbPub = bbLive;
}

void PlugNspectrPostProcessor::restartStereoIfReset()
{
    const uint32_t gen = m_stGen.load (std::memory_order_acquire);
    if (gen == m_stGenSeen) return;
    m_stGenSeen = gen;
    m_stPrePos = m_stPostPos = 0;   // the frames under way began before the reset
    m_stPreAcc = m_stPostAcc = StereoAccum {};
    m_stBbPreLive = m_stBbPostLive = StereoBroadband {};
}

void PlugNspectrPostProcessor::pushStereoSamples (
    const float* l, const float* r, int n,
    std::array<float, kFftSize>& accumL,
    std::array<float, kFftSize>& accumR,
    int& pos, StereoAccum& acc, StereoAccum& accPub,
    StereoBroadband& bbLive, StereoBroadband& bbPub)
{
    if (l == nullptr || r == nullptr) return;
    restartStereoIfReset();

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
    if (pns::allValid (l, (size_t) n) && pns::allValid (r, (size_t) n))   // NaN, Inf or a runaway level: skip the block (#138)
    {
        bb.ll = bb.ll * kBbDecay + (ll * inv) * (1.0 - kBbDecay);
        bb.rr = bb.rr * kBbDecay + (rr * inv) * (1.0 - kBbDecay);
        bb.lr = bb.lr * kBbDecay + (lr * inv) * (1.0 - kBbDecay);
    }

    for (int i = 0; i < n; ++i)
    {
        accumL[pos] = l[i];
        accumR[pos] = r[i];
        if (++pos >= kFftSize)
        {
            pos = 0;
            accumulateStereoFrame (accumL, accumR, acc, accPub, bbLive, bbPub);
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
                       m_stPreAcc,  m_stPreAccPub,  m_stBbPreLive,  m_stBbPre);
    pushStereoSamples (postL, postR, n, m_stPostL, m_stPostR, m_stPostPos,
                       m_stPostAcc, m_stPostAccPub, m_stBbPostLive, m_stBbPost);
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
        preAcc  = m_stPreAccPub;
        postAcc = m_stPostAccPub;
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
    m_stPreAccPub = StereoAccum {};
    m_stPostAccPub = StereoAccum {};
    m_stBbPre   = StereoBroadband {};
    m_stBbPost  = StereoBroadband {};
    // The live sums belong to the audio thread (updated without the lock), so
    // ask it to clear them rather than racing its read-modify-write; until it
    // does, nothing it publishes is kept.
    m_stGen.fetch_add (1, std::memory_order_release);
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
    root.setProperty ("sweepLength", pns::sweep::kLengths[getSweepLength()].key, nullptr);
    root.setProperty ("driveLevels", pns::state::encodeFloats (getDriveLevels()), nullptr);
    root.setProperty ("loudnessMatch", isLoudnessMatchOn(), nullptr);
    root.appendChild (getUiState(), nullptr);
    root.appendChild (m_refs.toTree(), nullptr);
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
    {
        // The same for the sweep's length (saved from #61 on).
        int length = pns::sweep::kDefaultLength;
        for (int i = 0; i < pns::sweep::kNumLengths; ++i)
            if (root["sweepLength"].toString() == pns::sweep::kLengths[i].key) length = i;
        setSweepLength (length);
    }
    {
        // The drive levels (#62): the project's, or the defaults for one
        // saved before them or holding a set DriveFamily refuses.
        std::vector<float> levels;
        if (! (pns::state::decodeFloats (root["driveLevels"].toString(), levels) && setDriveLevels (levels)))
            setDriveLevels (pns::drive::defaultLevels());
        // The family is a run, not a setting: a project loads with it off,
        // whatever an older build saved, so no sweep starts with no view
        // asking for it.
        setDriveFamilyOn (false);
        setLoudnessMatchOn ((bool) root.getProperty ("loudnessMatch", true));
        // A comparison is never carried into a loaded project, which may have
        // the match off: Before would play unmatched at once. Back to After.
        setBeforeAfterOn (false);
        setHearBefore (false);
    }
    const auto ui = root.getChildWithName ("UI");
    auto copy = (ui.isValid() ? ui : juce::ValueTree ("UI")).createCopy();
    juce::ScopedLock sl (m_stateLock);   // new tree, curves and generation together:
    const int gen = m_stateGen.load() + 1;   // an editor push can't land between them
    // The reference curves: a state from before them has none, and each tab
    // may bring its old frozen curve in once, for this load (Store::allowLegacy).
    m_refs.fromTree (root.getChildWithName ("References"), gen);
    if ((int) root.getProperty ("version", 0) < 2) m_refs.allowLegacy (gen);
    m_uiState = std::move (copy);
    m_stateGen = gen;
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
