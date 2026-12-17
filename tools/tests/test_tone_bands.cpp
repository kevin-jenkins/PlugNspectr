// Tone headline bands (kevin-jenkins/biltroy-bench-backlog#29): a channel
// where Pre had next to nothing must read as "content added", not as a huge
// dB change, while real changes on real content still read in dB.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsAnalysis.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <string>
#include <thread>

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

TEST_CASE ("Tone bands: the content-added edge has hysteresis, walked both ways (#52)")
{
    // Pre's Side walks from 20 dB under its L+R down to 36 dB under and back,
    // in 1 dB steps, half a dB off each edge so float rounding can't decide;
    // Post's Side sits 10 dB under L+R throughout (a widener).
    // With the edge state kept, a band goes "added" at 30 dB and only reads
    // in dB again once Pre is back within 24 dB. Without it, the hard 30 dB edge.
    const Spec preRef = flat (1.0e-2f);
    const Spec postSide = flat (1.0e-2f * std::pow (10.0f, -10.0f / 20.0f));
    auto preAt = [&] (float underDb) { return flat (1.0e-2f * std::pow (10.0f, -underDb / 20.0f)); };

    an::ToneEdgeState state {};
    auto added = [&] (float underDb, an::ToneEdgeState* st)
    {
        const Spec pre = preAt (underDb);
        const auto b = an::toneBands (pre.data(), postSide.data(), preRef.data(), kBins, kBinW, st);
        // Every band sees the same spectra, so every band must agree.
        for (const auto& x : b)
        {
            CHECK (x.contentAdded != x.valid);
            CHECK (x.contentAdded == b[0].contentAdded);
        }
        return b[0].contentAdded;
    };

    // Down: a dB figure until Pre is more than 30 dB under, then added.
    for (int d = 20; d <= 36; ++d)
    {
        CAPTURE (d);
        CHECK (added ((float) d + 0.5f, &state) == (d >= 30));
    }
    // Back up: stays added through the 30..24 dB band, a dB figure again only
    // once Pre is within 24 dB.
    for (int d = 36; d >= 20; --d)
    {
        CAPTURE (d);
        CHECK (added ((float) d + 0.5f, &state) == (d >= 24));
    }
    // Hovering just around 30 dB no longer flips once it has gone added...
    for (int i = 0; i < 10; ++i)
    {
        CHECK (added (31.0f, &state));
        CHECK (added (29.0f, &state));
    }
    // ...whereas the hard edge flips on every step.
    CHECK (added (31.0f, nullptr));
    CHECK_FALSE (added (29.0f, nullptr));

    // Clearing the state (the averages restart) starts from the 30 dB edge.
    state = {};
    CHECK_FALSE (added (27.0f, &state));

    // On L+R (no reference) the state can't stick a band as added.
    an::ToneEdgeState lr;
    lr.preEmpty = { true, true, true };
    lr.added    = { true, true, true };
    const Spec pre = preAt (27.0f);
    for (const auto& x : an::toneBands (pre.data(), postSide.data(), nullptr, kBins, kBinW, &lr))
        CHECK (x.valid);
    CHECK (lr == an::ToneEdgeState {});
}

TEST_CASE ("Tone bands: the 'faint, not worth naming' edge has hysteresis too (#52)")
{
    // Pre's Side is empty (60 dB under L+R). Post's Side walks from 20 dB
    // under L+R down to 40 dB under and back. Once added, a band stays added
    // until Post falls 36 dB under; it is named again within 30 dB.
    const Spec preRef  = flat (1.0e-2f);
    const Spec preSide = flat (1.0e-2f * std::pow (10.0f, -60.0f / 20.0f));
    auto added = [&] (float underDb, an::ToneEdgeState* st)
    {
        const Spec post = flat (1.0e-2f * std::pow (10.0f, -underDb / 20.0f));
        const auto b = an::toneBands (preSide.data(), post.data(), preRef.data(), kBins, kBinW, st);
        for (const auto& x : b) { CHECK_FALSE (x.valid); CHECK (x.contentAdded == b[0].contentAdded); }
        return b[0].contentAdded;
    };
    an::ToneEdgeState state;
    for (int d = 20; d <= 40; ++d) { CAPTURE (d); CHECK (added ((float) d + 0.5f, &state) == (d < 36)); }
    for (int d = 40; d >= 20; --d) { CAPTURE (d); CHECK (added ((float) d + 0.5f, &state) == (d < 30)); }
    // The hard edge, for comparison.
    CHECK (added (29.0f, nullptr));
    CHECK_FALSE (added (31.0f, nullptr));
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

// The audio thread never waits for the spectra's reader (#139). With the lock
// held elsewhere, as the editor holds it while it copies, blocks that finish
// spectrum frames and a block that changes the channel all still return; the
// channel change lands once the lock is free. Before, each of them waited.
TEST_CASE ("Processor: the audio thread never waits for the spectra's reader")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);
    constexpr double kHoldMs = 10000.0;   // far longer than the blocks take
    std::atomic<bool> held { false }, done { false };
    std::thread reader ([&]
    {
        const juce::ScopedLock sl (proc->spectraLockForTest());
        held = true;
        const double until = juce::Time::getMillisecondCounterHiRes() + kHoldMs;
        while (! done && juce::Time::getMillisecondCounterHiRes() < until) juce::Thread::sleep (1);
        held = false;
    });
    while (! held) std::this_thread::yield();
    feedPanned (*proc, 2, 0.01f, 5);   // finishes spectrum frames
    proc->setChannelMode (P::ChanSide);
    feedPanned (*proc, 1, 0.01f, 6);   // and changes the channel
    const bool stillHeld = held.load();
    done = true;
    reader.join();
    CHECK (stillHeld);

    feedPanned (*proc, 2, 0.01f, 7);
    Spec p {}, q {}, ref {};
    CHECK (proc->getToneSpectra (p, q, ref) == P::ChanSide);
}

// While a channel change waits for the lock, no frame is published (#139):
// it would hold the new channel's audio under the old channel's label. Post
// is the same in L and R, so its L+R spectrum is full and its Side empty; a
// frame published under L+R while Side is analysed would empty it.
TEST_CASE ("Processor: a channel change waiting for the lock publishes nothing in between")
{
    auto proc = std::make_unique<P>();
    proc->prepareToPlay (pnst::kSR, 4800);
    proc->setTestPreActive (true);
    auto feedMono = [&] (int blocks)
    {
        juce::AudioBuffer<float> pre (2, 4800), post (2, 4800);
        juce::Random rng (11);
        for (int blk = 0; blk < blocks; ++blk)
        {
            for (int i = 0; i < 4800; ++i)
            {
                const float x = rng.nextFloat() - 0.5f;
                for (int c = 0; c < 2; ++c) { pre.setSample (c, i, x); post.setSample (c, i, x); }
            }
            proc->injectProgramBlock (pre, post);
        }
    };
    feedMono (2);
    Spec pre0 {}, post0 {}, ref {};
    REQUIRE (proc->getToneSpectra (pre0, post0, ref) == P::ChanLR);

    proc->setSpectraBusyForTest (true);
    proc->setChannelMode (P::ChanSide);
    feedMono (2);                       // frames finish, the lock is free, the change waits
    Spec pre1 {}, post1 {};
    CHECK (proc->getToneSpectra (pre1, post1, ref) == P::ChanLR);
    CHECK (post1 == post0);             // nothing published under the old label

    proc->setSpectraBusyForTest (false);
    feedMono (1);
    CHECK (proc->getToneSpectra (pre1, post1, ref) == P::ChanSide);
}
