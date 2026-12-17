/*
  ==============================================================================
    PnsSweep.h - the exponential sine sweep engine (Farina; synchronized, as
    Novák et al.): one sweep gives the linear response (magnitude and phase)
    and every harmonic's response against frequency
    (kevin-jenkins/biltroy-bench-backlog#60).

    The sweep and its plan are in PnsSweepPlan.h. Because its n-th
    harmonic is the sweep itself L ln n earlier, a distorting plugin's
    output, deconvolved by the sweep, holds the linear impulse response at
    t = 0 and each harmonic's at t = -L ln n, apart in time; a window around
    each gives its response.

    Post deconvolves by the Pre it recorded (aligned for latency), not by a
    sweep it synthesizes: whatever Pre played, level and fade included, is
    the reference, so only the plan (f1, L, lengths) has to agree between
    the Pre and Post roles. A cycle is the sweep and then kGapSeconds of silence,
    for the response to ring out; Pre plays cycles back to back and
    publishes where in the cycle each block starts.

    Threads: prepare() and arm() off the audio thread. push() on the audio
    thread: it owns the recording and only try-locks to hand a finished
    cycle over. analyse() on any other thread (it allocates and runs the
    FFTs: about a second for a 4 s sweep at 192 kHz).
  ==============================================================================
*/
#pragma once

#include <JuceHeader.h>
#include "PnsAnalysis.h"
#include "PnsSweepPlan.h"
#include "PnsSweepFloor.h"
#include "PnsInvalidOutput.h"

#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <vector>

namespace pns
{
//==============================================================================
// One analysed sweep. Responses are complex gains on the log grid: the
// linear one (Post over Pre), and for each harmonic n the n-th harmonic's
// amplitude at the output over the input tone's, for an input at freqHz[i]
// (so it is read at n freqHz[i]). A harmonic is not valid past the swept
// range, nor where its window is too short to resolve it
// (sweep::kMinWindowCycles): the low end of a short sweep.
//
// Every window is centred on the linear response's peak, so latency left
// after alignment (an uncompensated look-ahead, or alignment overshooting)
// doesn't move one harmonic into its neighbour's window. The peak is
// searched up to half way to H2 either side (L ln 2 / 2: 35 ms for the 1 s
// sweep, 173 ms for the 4 s one) and reported. It moves only the windows:
// phases stay referenced to Pre as aligned, as on the Linear tab, since a
// filter's peak is not its latency (a low-pass peaks after its start).
// Limits: a response that rings longer than that before its peak (a long
// linear-phase filter) reaches H2's window, so use a longer sweep. Where the
// largest sample in reach isn't the direct sound (a wet echo louder than
// the dry, a plugin with no fundamental), the windows follow it instead.
struct SweepResult
{
    bool     valid = false;         // false too when Pre was silent: nothing to divide by
    uint32_t capture = 0;           // which capture it is (SweepEngine::captures())
    uint32_t epoch   = 0;           // the recording epoch its cycle began in (SweepEngine::newEpoch)
    int      delaySamples = 0;      // where the linear response peaks, from Pre's alignment (windows only)
    // The sweep's peak in Pre's capture, dBFS: the level Pre played it at,
    // read from what it played (backlog #62 files each capture by it).
    double   preLevelDb = -200.0;
    sweep::Plan plan;
    std::vector<double> freqHz;
    std::vector<std::complex<double>> linear;
    std::array<std::vector<std::complex<double>>, sweep::kNumHarmonics> harmonic;   // H2 .. H7
    std::array<std::vector<uint8_t>, sweep::kNumHarmonics> harmonicValid;
    // The noise each response holds (PnsSweepFloor.h): the rms a response
    // of noise alone would read at that point, in the same units; 0 where
    // it couldn't be measured.
    std::vector<double> linearFloor;
    std::array<std::vector<double>, sweep::kNumHarmonics> harmonicFloor;

    static double db (std::complex<double> h)
    {
        const double a = std::abs (h);
        return 20.0 * std::log10 (a > 1.0e-15 ? a : 1.0e-15);   // NaN reads as the floor too
    }
    double linearDb  (int i) const { return db (linear[(size_t) i]); }
    double phaseDeg  (int i) const { return std::arg (linear[(size_t) i]) * 180.0 / 3.14159265358979323846; }
    double harmonicDb (int n, int i) const { return db (harmonic[(size_t) (n - 2)][(size_t) i]); }
    bool   harmonicOk (int n, int i) const { return harmonicValid[(size_t) (n - 2)][(size_t) i] != 0; }
};

//==============================================================================
class SweepEngine
{
public:
    // Off the audio thread: room for the longest cycle at this rate. The
    // last capture is forgotten (its buffers are sized for this rate now).
    void prepare (double sampleRate)
    {
        const juce::ScopedLock sl (m_lock);
        m_sampleRate = sampleRate;
        const auto longest = sweep::planFor (sampleRate, sweep::kLengths[sweep::kNumLengths - 1].seconds);
        for (auto* v : { &m_recPre, &m_recPost, &m_readyPre, &m_readyPost })
            v->assign ((size_t) std::max (1, longest.cycleSamples), 0.0f);
        m_readyPlan = {};
        m_plan = sweep::planFor (sampleRate, sweep::kLengths[m_length.load()].seconds);
        m_cycle.store (m_plan.cycleSamples);
        m_restart.store (true);
        m_progress.store (0.0f);
    }

    // Off the audio thread: the length (an index into sweep::kLengths) for
    // the next cycles; a capture under way is dropped.
    void setLength (int index)
    {
        const int i = juce::jlimit (0, sweep::kNumLengths - 1, index);
        m_length.store (i);
        const juce::ScopedLock sl (m_lock);
        m_plan = sweep::planFor (m_sampleRate, sweep::kLengths[i].seconds);
        m_cycle.store (m_plan.cycleSamples);
        m_restart.store (true);
    }
    int length() const { return m_length.load(); }
    // The cycle (sweep and gap) in samples, for the length set (any thread).
    int cycleSamples() const { return m_cycle.load(); }

    // The plan Pre must play (any thread).
    sweep::Plan plan() const
    {
        const juce::ScopedLock sl (m_lock);
        return m_plan;
    }

    // Audio thread: `n` samples of aligned Pre and Post whose first sample
    // sits at `cyclePos` in Pre's cycle. `valid` false: some of this Pre is
    // not real (a missed block), and the capture under way is dropped. A
    // capture starts at position 0 and ends with the cycle.
    void push (const float* pre, const float* post, int n, int cyclePos, bool valid)
    {
        const int cycle = m_cycle.load();
        if (pre == nullptr || post == nullptr || cycle <= 0 || cycle > (int) m_recPre.size()) return;
        if (m_restart.exchange (false)) m_recording = false;
        const uint32_t epoch = m_epochAsked.load();
        if (epoch != m_epoch) { m_epoch = epoch; m_recording = false; }
        if (! valid) m_recording = false;
        for (int i = 0; i < n; ++i)
        {
            const int p = (cyclePos + i) % cycle;
            if (p == 0) { m_recording = valid; m_next = 0; m_recordEpoch = m_epoch; }
            if (! m_recording || p != m_next) { m_recording = false; continue; }
            // NaN, Inf or a runaway level from the plugin: the cycle is
            // dropped, never analysed into the result or filed (#138).
            if (InvalidOutputWatch::invalid (post[i])) { m_recording = false; continue; }
            m_recPre [(size_t) p] = pre[i];
            m_recPost[(size_t) p] = post[i];
            m_next = p + 1;
            if (m_next == cycle) { handOver (cycle); m_recording = false; }
        }
        m_progress.store (m_recording ? (float) m_next / (float) cycle : 0.0f);
    }

    // Any thread: starts a new recording epoch and returns it. The cycle
    // being recorded is dropped (at the audio thread's next block), and
    // every capture from then on carries this epoch or a later one, so a
    // reader can tell a cycle begun before some change (a new mode, a
    // cleared measurement) from one begun after it, whenever either is
    // finished or analysed.
    uint32_t newEpoch() { return m_epochAsked.fetch_add (1) + 1; }

    // How far the capture under way is (0..1; 0 when none is).
    float progress() const { return m_progress.load(); }
    // Finished cycles handed over: moves when there is something new to analyse.
    uint32_t captures() const { return m_captures.load(); }

    // Audio thread: nothing recorded this block (not measuring, or Pre not
    // playing this sweep): the capture under way is dropped.
    void idle()
    {
        m_recording = false;
        m_progress.store (0.0f);
    }

    // Any thread but the audio thread: analyses the latest finished cycle.
    // False if there is none (`out` untouched) or it can't be read (silent
    // Pre: `out.valid` false).
    bool analyse (SweepResult& out) const
    {
        std::vector<float> pre, post;
        sweep::Plan plan;
        uint32_t capture = 0, epoch = 0;
        {
            const juce::ScopedLock sl (m_lock);
            if (! m_readyPlan.valid) return false;
            plan = m_readyPlan;
            capture = m_readyCapture;
            epoch = m_readyEpoch;
            pre .assign (m_readyPre .begin(), m_readyPre .begin() + plan.cycleSamples);
            post.assign (m_readyPost.begin(), m_readyPost.begin() + plan.cycleSamples);
        }
        analyseCycle (plan, pre, post, out);
        out.capture = capture;
        out.epoch = epoch;
        return out.valid;
    }

    // The analysis on its own: Pre and Post of one whole cycle (any length
    // up to plan.fftSize; the rest is silence).
    static void analyseCycle (const sweep::Plan& plan, const std::vector<float>& pre,
                              const std::vector<float>& post, SweepResult& out)
    {
        out = {};
        out.plan = plan;
        if (! plan.valid) return;
        float peak = 0.0f;
        for (int i = 0, n = std::min (plan.sweepSamples, (int) pre.size()); i < n; ++i)
            peak = std::max (peak, std::abs (pre[(size_t) i]));
        out.preLevelDb = peak > 0.0f ? 20.0 * std::log10 ((double) peak) : -200.0;
        const auto h = deconvolve (plan, pre, post);
        if (h.empty()) return;
        out.delaySamples = peakDelay (plan, h);
        makeGrid (plan, out);
        const auto noise = sweepfloor::estimate (plan, h, out.delaySamples, harmonicSpan (plan, 2, 0).len);
        linearResponse (plan, h, out.delaySamples, noise, out);
        for (int n = 2; n <= sweep::kMaxHarmonic; ++n)
            harmonicResponse (plan, h, n, out.delaySamples, noise, out);
        out.valid = true;
    }

private:
    // Audio thread: a finished cycle to the reader (try-lock: lost if busy).
    // The plan check catches a setLength that lands between push() reading
    // the cycle and this hand-over (a race no single-threaded test reaches):
    // a cycle recorded at the old length is not handed over as the new one.
    void handOver (int cycle)
    {
        const juce::ScopedTryLock sl (m_lock);
        if (! sl.isLocked() || m_plan.cycleSamples != cycle) return;
        std::swap (m_recPre,  m_readyPre);
        std::swap (m_recPost, m_readyPost);
        m_readyPlan = m_plan;
        m_readyCapture = ++m_captures;
        m_readyEpoch = m_recordEpoch;
    }

    static void fft (std::vector<double>& re, std::vector<double>& im) { analysis::fftInPlace (re, im); }

    // Inverse FFT through the forward one: x = conj (FFT (conj X)) / M.
    static void ifft (std::vector<double>& re, std::vector<double>& im)
    {
        for (auto& v : im) v = -v;
        fft (re, im);
        const double s = 1.0 / (double) re.size();
        for (size_t k = 0; k < re.size(); ++k) { re[k] *= s; im[k] = -im[k] * s; }
    }

    // The band the inverse keeps, applied to every response and divided out
    // again once each is cut from the rest:
    // - At the bottom a 2nd-order Butterworth high-pass at f1 (its analog
    //   response). It is causal, so its ringing (tens of ms) follows each
    //   response into the time after it, inside that response's window. A
    //   zero-phase edge would ring both ways for seconds, out of the windows,
    //   costing the low end and leaking into the harmonics.
    // - At the top a half-cosine fade over kEdgeOctaves under f2 (it rings for
    //   about a millisecond), and nothing from f2 up: Pre has no energy there.
    static std::complex<double> lowCut (const sweep::Plan& p, double f)
    {
        const std::complex<double> s (0.0, f / p.f1);
        return s * s / (s * s + std::sqrt (2.0) * s + 1.0);
    }
    static double topFade (const sweep::Plan& p, double f)
    {
        if (f >= p.f2) return 0.0;
        const double t = std::min (1.0, std::log2 (p.f2 / f) / sweep::kEdgeOctaves);
        return 0.5 * (1.0 - std::cos (3.14159265358979323846 * t));
    }
    static std::complex<double> bandWeight (const sweep::Plan& p, double f)
    {
        return f <= 0.0 ? std::complex<double>() : lowCut (p, f) * topFade (p, f);
    }

    // The impulse responses, all in one: Post deconvolved by Pre (a
    // regularised inverse inside the swept band), M = plan.fftSize samples,
    // circular (the harmonics' land at the end). Empty if Pre was silent.
    static std::vector<double> deconvolve (const sweep::Plan& p, const std::vector<float>& pre,
                                           const std::vector<float>& post)
    {
        const size_t M = (size_t) p.fftSize;
        std::vector<double> xr (M, 0.0), xi (M, 0.0), yr (M, 0.0), yi (M, 0.0);
        for (size_t i = 0; i < std::min (M, pre.size());  ++i) xr[i] = pre[i];
        for (size_t i = 0; i < std::min (M, post.size()); ++i) yr[i] = post[i];
        fft (xr, xi);
        fft (yr, yi);
        double peak = 0.0;
        for (size_t k = 0; k <= M / 2; ++k) peak = std::max (peak, xr[k] * xr[k] + xi[k] * xi[k]);
        if (! (peak > 0.0)) return {};
        const double eps = sweep::kRegularise * peak;
        std::vector<double> hr (M, 0.0), hi (M, 0.0);
        for (size_t k = 0; k <= M / 2; ++k)
        {
            const auto w = bandWeight (p, (double) k * p.sampleRate / (double) M);
            if (std::norm (w) <= 0.0) continue;
            const std::complex<double> X (xr[k], xi[k]), Y (yr[k], yi[k]);
            const auto H = Y * std::conj (X) / (std::norm (X) + eps) * w;
            hr[k] = H.real(); hi[k] = H.imag();
            if (k > 0 && k < M / 2) { hr[M - k] = H.real(); hi[M - k] = -H.imag(); }
        }
        ifft (hr, hi);
        return hr;
    }

    // Where the linear response peaks: within half way to H2 either side of
    // where alignment put it (0).
    static int peakDelay (const sweep::Plan& p, const std::vector<double>& h)
    {
        const int M = (int) h.size();
        const int reach = (int) std::floor (0.5 * -sweep::harmonicDelaySamples (p, 2));
        int best = 0;
        for (int t = -reach; t <= reach; ++t)
            if (std::abs (h[(size_t) ((t + M) % M)]) > std::abs (h[(size_t) ((best + M) % M)])) best = t;
        return best;
    }

    static void makeGrid (const sweep::Plan& p, SweepResult& out)
    {
        const double lo = sweep::kGridLoHz, hi = sweep::gridHiHz (p);
        out.freqHz.resize ((size_t) sweep::kGridPoints);
        for (int i = 0; i < sweep::kGridPoints; ++i)
            out.freqHz[(size_t) i] = lo * std::pow (hi / lo, (double) i / (sweep::kGridPoints - 1));
    }

    // Samples of `h` from start (may be < 0: circular) for `len`, tapered over
    // `fadeIn` at the start and `fadeOut` at the end, into an m-point frame
    // with sample `zero` of h at index 0.
    static void cutWindow (const std::vector<double>& h, int start, int len, int zero, double fadeIn,
                           double fadeOut, int m, std::vector<double>& re)
    {
        const int M = (int) h.size();
        re.assign ((size_t) m, 0.0);
        for (int j = 0; j < len; ++j)
        {
            const int t = start + j;
            const double w = sweepfloor::Window::at (len, fadeIn, fadeOut, j);
            re[(size_t) (((t - zero) % m + m) % m)] = w * h[(size_t) ((t % M + M) % M)];
        }
    }

    // The noise a response cut with window `w` reads at f (divided by the
    // low cut, as the response is); 0 if not measured.
    static double floorAt (const sweep::Plan& p, const sweepfloor::NoiseFloor& noise, double f, const sweepfloor::Window& w)
    {
        const double power = noise.powerAt (f, w);
        return power < 0.0 ? 0.0 : std::sqrt (power) / std::abs (lowCut (p, f));
    }

    // A response's value at f: its m-point spectrum, linearly interpolated.
    static std::complex<double> at (const std::vector<double>& re, const std::vector<double>& im,
                                    double f, double sampleRate)
    {
        const int m = (int) re.size();
        const double b = f * m / sampleRate;
        const int k = (int) std::floor (b);
        if (k < 0 || k + 1 > m / 2) return {};
        const double a = b - k;
        return std::complex<double> (re[(size_t) k], im[(size_t) k]) * (1.0 - a)
             + std::complex<double> (re[(size_t) k + 1], im[(size_t) k + 1]) * a;
    }

    // The linear response: from half way back to H2's response (which sits
    // L ln 2 earlier) to the end of the gap, in the full-length frame for
    // fine low-frequency resolution; all of it `delay` later. Phase from
    // Pre as aligned.
    static void linearResponse (const sweep::Plan& p, const std::vector<double>& h, int delay,
                                const sweepfloor::NoiseFloor& noise, SweepResult& out)
    {
        const int before = (int) std::floor (0.5 * -sweep::harmonicDelaySamples (p, 2));
        const int after  = p.gapSamples;
        std::vector<double> re, im;
        cutWindow (h, delay - before, before + after, delay, 0.5 * before, 0.1 * after, p.fftSize, re);
        im.assign (re.size(), 0.0);
        fft (re, im);
        const auto window = sweepfloor::Window::make (before + after, 0.5 * before, 0.1 * after, p.sampleRate);
        out.linear.resize (out.freqHz.size());
        out.linearFloor.resize (out.freqHz.size());
        for (size_t i = 0; i < out.freqHz.size(); ++i)
        {
            const double ph = -2.0 * 3.14159265358979323846 * out.freqHz[i] * delay / p.sampleRate;
            out.linear[i] = at (re, im, out.freqHz[i], p.sampleRate) * std::polar (1.0, ph) / lowCut (p, out.freqHz[i]);
            out.linearFloor[i] = floorAt (p, noise, out.freqHz[i], window);
        }
    }

    // The n-th harmonic's response: half way to its neighbours' either side
    // of where it lands (`delay` later than in theory), that sample at index
    // 0 (a smooth spectrum to interpolate), and the offset to its theoretical
    // place put back in the phase: phase from Pre as aligned, like the
    // linear response's.
    struct Span { int start = 0, len = 0, zero = 0; double c = 0.0; };
    static Span harmonicSpan (const sweep::Plan& p, int n, int delay)
    {
        Span s;
        s.c = sweep::harmonicDelaySamples (p, n);
        const double left  = 0.5 * (s.c - sweep::harmonicDelaySamples (p, n + 1));
        const double right = 0.5 * (sweep::harmonicDelaySamples (p, n - 1) - s.c);
        s.zero  = (int) std::lround (s.c + delay);
        s.start = (int) std::ceil (s.c + delay - left);
        s.len   = (int) std::floor (s.c + delay + right) - s.start + 1;
        return s;
    }

    static void harmonicResponse (const sweep::Plan& p, const std::vector<double>& h, int n, int delay,
                                  const sweepfloor::NoiseFloor& noise, SweepResult& out)
    {
        const auto span = harmonicSpan (p, n, delay);
        const double c = span.c;
        const int zero = span.zero, start = span.start, len = span.len;
        const int m    = sweep::nextPow2 (4 * len);
        std::vector<double> re, im;
        cutWindow (h, start, len, zero, 0.25 * len, 0.25 * len, m, re);
        im.assign (re.size(), 0.0);
        fft (re, im);
        const double frac = c - zero;
        auto& dst = out.harmonic[(size_t) (n - 2)];
        auto& ok  = out.harmonicValid[(size_t) (n - 2)];
        auto& fl  = out.harmonicFloor[(size_t) (n - 2)];
        dst.assign (out.freqHz.size(), {});
        ok.assign (out.freqHz.size(), 0);
        fl.assign (out.freqHz.size(), 0.0);
        const auto window = sweepfloor::Window::make (len, 0.25 * len, 0.25 * len, p.sampleRate);
        const double top = sweep::harmonicTopHz (p);
        const double bottom = n * p.f1 + sweep::kMinWindowCycles * p.sampleRate / len;
        for (size_t i = 0; i < out.freqHz.size(); ++i)
        {
            const double fn = n * out.freqHz[i];
            if (fn > top || fn < bottom) continue;
            const double ph = 2.0 * 3.14159265358979323846 * fn * frac / p.sampleRate;
            dst[i] = at (re, im, fn, p.sampleRate) * std::polar (1.0, ph) / lowCut (p, fn);
            fl[i]  = floorAt (p, noise, fn, window);
            ok[i] = 1;
        }
    }

    double            m_sampleRate = 0.0;
    std::atomic<int>  m_length { sweep::kDefaultLength };   // index into sweep::kLengths
    sweep::Plan       m_plan;                  // m_lock
    std::atomic<int>  m_cycle { 0 };           // m_plan.cycleSamples, for the audio thread
    std::atomic<bool> m_restart { false };
    std::atomic<uint32_t> m_epochAsked { 0 };   // newEpoch()
    // Audio thread: the cycle being recorded.
    std::vector<float> m_recPre, m_recPost;
    bool              m_recording = false;
    int               m_next = 0;
    uint32_t          m_epoch = 0, m_recordEpoch = 0;   // the epoch seen, and the one the cycle began in
    std::atomic<float> m_progress { 0.0f };
    // The last finished cycle (m_lock).
    std::vector<float> m_readyPre, m_readyPost;
    sweep::Plan       m_readyPlan;
    uint32_t          m_readyCapture = 0;
    uint32_t          m_readyEpoch = 0;
    std::atomic<uint32_t> m_captures { 0 };
    mutable juce::CriticalSection m_lock;
};

} // namespace pns
