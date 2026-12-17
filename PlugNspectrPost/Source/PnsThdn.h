/*
  ==============================================================================
    PnsThdn.h - THD+N (backlog #64): the maths of one reading, from the
    amplitude spectra of whole frames. pns::HarmonicsEngine (PnsHarmonics.h)
    feeds it frames and keeps the readings; nothing here knows about threads,
    the editor or saved state.
  ==============================================================================
*/
#pragma once

#include "PnsAnalysis.h"   // kBh7Lobe: the window the spectra are made with
#include <algorithm>
#include <cmath>
#include <vector>

namespace pns::analysis
{
    //==========================================================================
    // THD+N (backlog #64): everything in the band except the fundamental,
    // over the fundamental. Read from the spectra of whole frames, not the
    // coherent average: the average keeps what repeats every frame (the
    // tone and its harmonics) and cancels the noise THD+N has to include.
    // To settle the reading, the caller sums the powers of the last few
    // frames (a power average, which keeps the noise in) before the ratio.
    //
    // Both powers are sums of the peak-scaled amplitude² through the same
    // window, so its gain and ENBW cancel in the ratio. The fundamental is
    // its main lobe (±kThdnLobe bins); the noise that would have sat in
    // those bins is put back from the mean of the rest of the band.
    //==========================================================================
    struct Thdn
    {
        bool   valid = false;
        double ratio = 0.0;       // linear, residual RMS over fundamental RMS
        double db    = -300.0;    // 20 log10 ratio
        double loHz  = 0.0, hiHz = 0.0;   // the band it was read over (hi clamped to Nyquist)
    };

    // `key` is what a project saves: keep it when a name or the order changes.
    struct ThdnBand { const char* key; const char* name; double loHz, hiHz; };
    inline constexpr ThdnBand kThdnBands[] = {
        { "20-20k",  "20 Hz - 20 kHz",  20.0, 20000.0 },
        { "22-22k",  "22 Hz - 22 kHz",  22.0, 22000.0 },
        { "20-nyq",  "20 Hz - Nyquist", 20.0, 1.0e9 },
    };
    inline constexpr int kNumThdnBands = (int) (sizeof (kThdnBands) / sizeof (kThdnBands[0]));

    // Frames power-averaged into one reading: about 1.4 s at 48 kHz.
    inline constexpr int kThdnFrames = 2;

    // One frame's powers: the band less the fundamental, and the fundamental.
    struct ThdnPower
    {
        bool   valid = false;
        double rest = 0.0, fund = 0.0;
        double loHz = 0.0, hiHz = 0.0;
    };

    // A reading this close to the floor (dB), either side, can't be told
    // from it. Once marked, it stays marked until kThdnFloorLeaveDb away,
    // so a reading sitting on the edge doesn't flicker.
    inline constexpr double kThdnNearFloorDb  = 6.0;
    inline constexpr double kThdnFloorLeaveDb = 7.5;

    inline ThdnPower thdnPower (const std::vector<double>& ampSpec, int n, double sampleRate, double f0,
                                double loHz, double hiHz)
    {
        ThdnPower r;
        const int bins = (int) ampSpec.size();
        if (n <= 0 || sampleRate <= 0.0 || f0 <= 0.0 || bins < n / 2 + 1) return r;
        constexpr int kThdnLobe = kBh7Lobe;   // the 7-term window's main lobe, as measureHarmonics
        const double binW = sampleRate / n;
        r.loHz = loHz;
        r.hiHz = std::min (hiHz, 0.5 * sampleRate);
        const int c   = (int) std::lround (f0 / binW);
        // Never into DC's main lobe (at 768 kHz 20 Hz is bin 4).
        const int klo = std::max (kThdnLobe + 1, (int) std::ceil (loHz / binW - 1.0e-9));
        const int khi = std::min (bins - 2, (int) std::floor (r.hiHz / binW + 1.0e-9));   // not the Nyquist bin
        if (c < 1 || c + kThdnLobe > bins - 1 || klo > khi) return r;

        double fund = 0.0;
        for (int k = c - kThdnLobe; k <= c + kThdnLobe; ++k)
            fund += ampSpec[(size_t) k] * ampSpec[(size_t) k];
        double rest = 0.0;
        int counted = 0, notched = 0;
        for (int k = klo; k <= khi; ++k)
        {
            if (std::abs (k - c) <= kThdnLobe) { ++notched; continue; }
            rest += ampSpec[(size_t) k] * ampSpec[(size_t) k];
            ++counted;
        }
        if (counted == 0 || fund <= 0.0) return r;
        rest += rest / counted * notched;   // the noise under the notch
        r.valid = true;
        r.rest  = rest;
        r.fund  = fund;
        return r;
    }

    // The ratio of the summed powers of the valid frames given.
    inline Thdn thdnFrom (const ThdnPower* p, int count)
    {
        Thdn r;
        double rest = 0.0, fund = 0.0;
        for (int i = 0; i < count; ++i)
        {
            if (! p[i].valid) continue;
            rest += p[i].rest; fund += p[i].fund;
            r.loHz = p[i].loHz; r.hiHz = p[i].hiHz;
        }
        if (fund <= 0.0) return r;
        r.valid = true;
        r.ratio = std::sqrt (rest / fund);
        r.db    = 20.0 * std::log10 (std::max (r.ratio, 1.0e-15));
        return r;
    }

    // Post's reading marked as at the floor (Pre's): `was` is the last mark,
    // for the hysteresis.
    inline bool thdnAtFloor (const Thdn& pre, const Thdn& post, bool was)
    {
        if (! pre.valid || ! post.valid) return false;
        return std::abs (post.db - pre.db) < (was ? kThdnFloorLeaveDb : kThdnNearFloorDb);
    }

    // One frame on its own.
    inline Thdn measureThdn (const std::vector<double>& ampSpec, int n, double sampleRate, double f0,
                             double loHz, double hiHz)
    {
        const auto p = thdnPower (ampSpec, n, sampleRate, f0, loHz, hiHz);
        return thdnFrom (&p, 1);
    }
} // namespace pns::analysis
