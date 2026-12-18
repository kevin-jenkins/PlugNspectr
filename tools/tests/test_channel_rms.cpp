// Channel derivation (L+R combined / Side) feeding the RMS readout. Drives
// processBlock with a known stereo signal and checks getRms().postDb.
#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"

#include <limits>

using P = PostProcessor;

namespace
{
// RMS (dB) of the derived analysis channel for a constant L/R pair, in a given mode.
float postDbFor (P& proc, int mode, float L, float R)
{
    proc.setChannelMode (mode);
    juce::MidiBuffer midi;
    float db = -200.0f;
    for (int n = 0; n < 4; ++n)             // a few blocks; RMS is per-block, no smoothing
    {
        juce::AudioBuffer<float> buf (2, scopetest::kBlk);
        for (int i = 0; i < scopetest::kBlk; ++i) { buf.setSample (0, i, L); buf.setSample (1, i, R); }
        proc.processBlock (buf, midi);
        db = proc.getRms().postDb;
    }
    return db;
}
} // namespace

TEST_CASE ("Channel: L+R (combined) / Side derivation drives RMS")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);

    const float L = 0.5f, R = 0.1f;         // constant (DC) → RMS == |value|
    auto dbOf = [] (float v) { return 20.0f * std::log10 (v); };

    const float lr   = postDbFor (proc, 0, L, R);   // L+R combined = (L+R)/2
    const float side = postDbFor (proc, 1, L, R);   // Side = (L-R)/2

    const float left  = postDbFor (proc, P::ChanL, L, R);   // L only
    const float right = postDbFor (proc, P::ChanR, L, R);   // R only

    INFO ("L+R=" << lr << " Side=" << side << " L=" << left << " R=" << right);
    CHECK (std::abs (lr   - dbOf (0.5f * (L + R))) < 0.1f);   // (0.3) -10.46
    CHECK (std::abs (side - dbOf (0.5f * (L - R))) < 0.1f);   // (0.2) -13.98
    CHECK (std::abs (left  - dbOf (L)) < 0.1f);               // (0.5)  -6.02
    CHECK (std::abs (right - dbOf (R)) < 0.1f);               // (0.1) -20.00
    CHECK (P::ChanLR == 0);                                   // saved projects keep these numbers
    CHECK (P::ChanSide == 1);
}

// Note: there is intentionally no "preValid == false when not connected" case.
// processBlock opens the *global* named shared memory, so that flag flips true
// whenever a real Pre is live on the machine (e.g. a DAW session
// open) — it isn't hermetic. Pre-connection is integration behavior, not a unit
// test. The derivation check above stays hermetic: postDb comes from the buffer.

// The levels go to the editor in one lock-free word: each pair reads
// back exactly, Post's level never mixes with another block's Pre level, and
// a Pre level that isn't a number reads as no Pre, not as a NaN on the meter.
TEST_CASE ("RMS: the published levels read back exactly")
{
    P proc;
    proc.prepareToPlay (scopetest::kSR, scopetest::kBlk);
    juce::AudioBuffer<float> pre (1, 16), post (1, 16);
    pre.clear(); post.clear();

    proc.injectTestCapture (pre, post, -12.25f, -3.5f);
    auto r = proc.getRms();
    CHECK (r.preValid);
    CHECK (r.preDb  == -12.25f);
    CHECK (r.postDb == -3.5f);

    proc.injectTestCapture (pre, post, std::numeric_limits<float>::quiet_NaN(), -7.0f);
    r = proc.getRms();
    CHECK_FALSE (r.preValid);
    CHECK (r.preDb  == -90.0f);
    CHECK (r.postDb == -7.0f);
}
