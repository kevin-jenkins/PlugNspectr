// Tone headline bands (kevin-jenkins/biltroy-bench-backlog#29): a channel
// where Pre had next to nothing must read as "content added", not as a huge
// dB change, while real changes on real content still read in dB.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsAnalysis.h"

#include <array>
#include <cmath>
#include <string>

namespace an = pns::analysis;
using P = PlugNspectrPostProcessor;

namespace
{
constexpr int    kBins = P::kNumSpecBins;
constexpr double kBinW = 48000.0 / P::kFftSize;   // ~23.4 Hz

using Spec = std::array<float, kBins>;

Spec flat (float mag) { Spec s; s.fill (mag); return s; }

const an::ToneBand& band (const std::array<an::ToneBand, 3>& b, const char* name)
{
    for (const auto& x : b) if (std::string (x.name) == name) return x;
    return b[0];
}

float db (float g) { return 20.0f * std::log10 (g); }
} // namespace

TEST_CASE ("Tone bands: an equal gain reads as that gain in every band")
{
    const Spec pre = flat (1.0e-3f), post = flat (2.0e-3f);   // +6.02 dB everywhere
    const auto b = an::toneBands (pre.data(), post.data(), nullptr, kBins, kBinW);
    for (const auto& x : b)
    {
        CHECK (x.valid);
        CHECK_FALSE (x.contentAdded);
        CHECK (x.changeDb == doctest::Approx (db (2.0f)).epsilon (0.001));
    }
}

TEST_CASE ("Tone bands: Side created from a near-mono source reads as added, not as +50 dB")
{
    // Pre: strong L+R, Side 60 dB below it. Post: Side lifted to 20 dB below L+R
    // (a pan). Without the reference this is a +40 dB "tone change".
    const Spec preRef  = flat (1.0e-2f);
    const Spec preSide = flat (1.0e-5f);
    const Spec postSide = flat (1.0e-3f);

    const auto noRef = an::toneBands (preSide.data(), postSide.data(), nullptr, kBins, kBinW);
    CHECK (band (noRef, "Highs").changeDb == doctest::Approx (40.0).epsilon (0.001));   // the old reading

    const auto b = an::toneBands (preSide.data(), postSide.data(), preRef.data(), kBins, kBinW);
    for (const auto& x : b)
    {
        CHECK (x.contentAdded);
        CHECK_FALSE (x.valid);
    }
}

TEST_CASE ("Tone bands: a real Side boost on real stereo content still reads in dB")
{
    // Pre Side only 10 dB under L+R (a genuinely stereo source); the plugin
    // boosts Side by 6 dB. That is a tone change, not added content.
    const Spec preRef  = flat (1.0e-2f);
    const Spec preSide = flat (1.0e-2f / std::sqrt (10.0f));
    Spec postSide = preSide;
    for (auto& v : postSide) v *= 2.0f;

    const auto b = an::toneBands (preSide.data(), postSide.data(), preRef.data(), kBins, kBinW);
    for (const auto& x : b)
    {
        CHECK (x.valid);
        CHECK_FALSE (x.contentAdded);
        CHECK (x.changeDb == doctest::Approx (db (2.0f)).epsilon (0.001));
    }
}

TEST_CASE ("Tone bands: only the bands where Pre is empty are marked added")
{
    // Pre Side has real content below 4 kHz and nothing above (the guitar in
    // the original report). The plugin leaves the lows alone and adds highs.
    const Spec preRef = flat (1.0e-2f);
    Spec preSide = flat (1.0e-3f), postSide = flat (1.0e-3f);
    for (int k = 0; k < kBins; ++k)
        if (k * kBinW >= 4000.0) { preSide[(size_t) k] = 1.0e-6f; postSide[(size_t) k] = 1.0e-3f; }

    const auto b = an::toneBands (preSide.data(), postSide.data(), preRef.data(), kBins, kBinW);
    CHECK (band (b, "Lows").valid);
    CHECK (band (b, "Lows").changeDb == doctest::Approx (0.0).epsilon (0.001));
    CHECK (band (b, "Mids").valid);
    CHECK (band (b, "Highs").contentAdded);
}

TEST_CASE ("Tone bands: Pre empty and Post lower is neither a change nor added")
{
    const Spec preRef = flat (1.0e-2f), preSide = flat (1.0e-5f), postSide = flat (1.0e-6f);
    const auto b = an::toneBands (preSide.data(), postSide.data(), preRef.data(), kBins, kBinW);
    for (const auto& x : b)
    {
        CHECK_FALSE (x.valid);
        CHECK_FALSE (x.contentAdded);
    }
}

TEST_CASE ("Processor: Pre's L+R reference exists only off L+R, and sees a mono Pre's content")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);

    // Pre: mono noise (L = R, so Side is silent). Post: the same, panned hard
    // left, so Post has Side content that Pre never had.
    juce::AudioBuffer<float> pre (2, 4800), post (2, 4800);
    juce::Random rng (29);

    Spec ref {};
    CHECK_FALSE (proc->getPreReferenceSpectrum (ref));   // L+R: no reference needed

    proc->setChannelMode (P::ChanSide);
    for (int blk = 0; blk < 10; ++blk)
    {
        for (int i = 0; i < 4800; ++i)
        {
            const float x = rng.nextFloat() - 0.5f;
            pre.setSample (0, i, x);  pre.setSample (1, i, x);
            post.setSample (0, i, x); post.setSample (1, i, 0.0f);
        }
        proc->injectProgramBlock (pre, post);
    }

    Spec preSide {}, postSide {};
    proc->getSpectra (preSide, postSide);
    REQUIRE (proc->getPreReferenceSpectrum (ref));

    const auto b = an::toneBands (preSide.data(), postSide.data(), ref.data(), kBins,
                                  pnst::kSR / P::kFftSize);
    for (const auto& x : b)
        CHECK (x.contentAdded);
}
