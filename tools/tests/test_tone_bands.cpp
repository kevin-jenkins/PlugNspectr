// Tone headline bands (kevin-jenkins/biltroy-bench-backlog#29): a channel
// where Pre had next to nothing must read as "content added", not as a huge
// dB change, while real changes on real content still read in dB.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsAnalysis.h"

#include <algorithm>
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

TEST_CASE ("Tone bands: a Side cut on near-mono material reads as too quiet, not as no change")
{
    // Pre Side 35 dB under L+R; a mono-maker takes it down 12 dB more.
    const Spec preRef = flat (1.0e-2f);
    const Spec preSide = flat (1.0e-2f * std::pow (10.0f, -35.0f / 20.0f));
    Spec postSide = preSide;
    for (auto& v : postSide) v *= std::pow (10.0f, -12.0f / 20.0f);

    const auto b = an::toneBands (preSide.data(), postSide.data(), preRef.data(), kBins, kBinW);
    for (const auto& x : b)
    {
        CHECK (x.tooQuiet);
        CHECK_FALSE (x.valid);
        CHECK_FALSE (x.contentAdded);
    }
}

TEST_CASE ("Tone bands: a faint spill into an empty channel is not called added")
{
    // A high shelf on L only, heard in the lows of a mono source: Side rises
    // from -60 to -45 dB under L+R. Real, but not content worth naming.
    const Spec preRef = flat (1.0e-2f);
    const Spec preSide  = flat (1.0e-2f * std::pow (10.0f, -60.0f / 20.0f));
    const Spec postSide = flat (1.0e-2f * std::pow (10.0f, -45.0f / 20.0f));
    for (const auto& x : an::toneBands (preSide.data(), postSide.data(), preRef.data(), kBins, kBinW))
        CHECK_FALSE ((x.valid || x.contentAdded || x.tooQuiet));
}

TEST_CASE ("Tone bands: with no Pre at all nothing is called added")
{
    const Spec zero {}, post = flat (1.0e-3f);
    // L+R: no reference.
    for (const auto& x : an::toneBands (zero.data(), post.data(), nullptr, kBins, kBinW))
        CHECK_FALSE ((x.valid || x.contentAdded || x.tooQuiet));
    // Side, L or R with Pre missing: the reference is empty too.
    for (const auto& x : an::toneBands (zero.data(), post.data(), zero.data(), kBins, kBinW))
        CHECK_FALSE ((x.valid || x.contentAdded || x.tooQuiet));
}

namespace
{
// Pre: mono noise plus a little Side (sideGain of it), so Pre's Side is never
// exactly zero and only the L+R reference can call it negligible. Post: the
// mono part panned hard left.
void feedPanned (P& proc, int blocks, float sideGain, unsigned seed)
{
    juce::AudioBuffer<float> pre (2, 4800), post (2, 4800);
    juce::Random rng ((juce::int64) seed);
    for (int blk = 0; blk < blocks; ++blk)
    {
        for (int i = 0; i < 4800; ++i)
        {
            const float x = rng.nextFloat() - 0.5f;
            const float s = sideGain * (rng.nextFloat() - 0.5f);
            pre.setSample (0, i, x + s);  pre.setSample (1, i, x - s);
            post.setSample (0, i, x);     post.setSample (1, i, 0.0f);
        }
        proc.injectProgramBlock (pre, post);
    }
}
} // namespace

TEST_CASE ("Processor: the L+R reference is what calls a panned near-mono source 'added'")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);

    Spec pre {}, post {}, ref {};
    CHECK (proc->getToneSpectra (pre, post, ref) == P::ChanLR);

    proc->setChannelMode (P::ChanSide);
    feedPanned (*proc, 10, 0.01f, 29);   // Pre Side 40 dB under its L+R
    REQUIRE (proc->getToneSpectra (pre, post, ref) == P::ChanSide);

    // The reference really is Pre's L+R: about 40 dB above Pre's Side.
    double ePre = 0.0, eRef = 0.0;
    for (int k = 1; k < kBins; ++k) { ePre += (double) pre[(size_t) k] * pre[(size_t) k];
                                      eRef += (double) ref[(size_t) k] * ref[(size_t) k]; }
    REQUIRE (ePre > 1.0e-12);
    CHECK (10.0 * std::log10 (eRef / ePre) == doctest::Approx (40.0).epsilon (0.05));

    const double binW = pnst::kSR / P::kFftSize;
    for (const auto& x : an::toneBands (pre.data(), post.data(), ref.data(), kBins, binW))
        CHECK (x.contentAdded);
    // Without the reference the same spectra read as a huge tone change.
    for (const auto& x : an::toneBands (pre.data(), post.data(), nullptr, kBins, binW))
        CHECK ((x.valid && x.changeDb > 30.0f));
}

TEST_CASE ("Processor: a channel change drops the old channel's spectra")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);
    proc->setChannelMode (P::ChanSide);
    feedPanned (*proc, 5, 0.01f, 3);

    proc->setChannelMode (P::ChanLR);
    juce::AudioBuffer<float> pre (2, 1024), post (2, 1024);   // less than one 2048-sample frame
    pre.clear(); post.clear();
    proc->injectProgramBlock (pre, post);

    Spec p {}, q {}, ref {};
    p.fill (1.0f); q.fill (1.0f);
    CHECK (proc->getToneSpectra (p, q, ref) == P::ChanLR);
    float most = 0.0f;
    for (int k = 0; k < kBins; ++k) most = std::max ({ most, p[(size_t) k], q[(size_t) k] });
    CHECK (most == 0.0f);   // nothing from the Side readings survives the switch
}

TEST_CASE ("Processor: Post's input level is reported whatever the channel, so an empty Side is told from silence")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);
    proc->setChannelMode (P::ChanSide);

    // Mono music: Side is exactly zero, but audio is plainly arriving.
    juce::AudioBuffer<float> pre (2, 4800), post (2, 4800);
    juce::Random rng (16);
    for (int i = 0; i < 4800; ++i)
    {
        const float x = 0.5f * (rng.nextFloat() - 0.5f);
        pre.setSample (0, i, x); pre.setSample (1, i, x);
        post.setSample (0, i, x); post.setSample (1, i, x);
    }
    proc->injectProgramBlock (pre, post);
    CHECK (proc->getRms().postDb < -100.0f);        // the Side channel: silent
    CHECK (proc->getPostInputDb() > -30.0f);        // Post itself: about -22 dB

    post.clear(); pre.clear();
    proc->injectProgramBlock (pre, post);
    CHECK (proc->getPostInputDb() < -100.0f);       // real silence reads as silence
}
