// The analysis channel silent while Post has audio (kevin-jenkins/biltroy-bench-backlog#164):
// Side of a mono track, or the empty side of a hard-panned one. The rule on
// its own (PnsChannelSilence.h), then the processor's flag on real blocks.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"
#include "PnsChannelSilence.h"

#include <memory>

using P = PlugNspectrPostProcessor;
using pns::ChannelSilence;

namespace
{
constexpr double kSr  = 48000.0;
constexpr int    kBlk = 4800;   // 0.1 s
constexpr double kLoudMs = 0.01;   // -20 dBFS

// `blocks` blocks of 0.1 s with the given mean squares for Post, and no Pre.
void feed (ChannelSilence& s, int blocks, double inputMs, double channelMs, int mode)
{
    for (int b = 0; b < blocks; ++b) s.push ({ inputMs, channelMs }, nullptr, kBlk, kSr, mode);
}

// Noise through the processor: `left` and `right` scale L and R of both Pre
// and Post. With `preStereo`, Pre's R is noise of its own (a track with Side)
// while Post keeps its scaled mono, as a plugin that sums to mono makes it.
void feedNoise (P& p, double seconds, float left, float right, unsigned seed, bool preStereo = false)
{
    juce::AudioBuffer<float> pre (2, kBlk), post (2, kBlk);
    juce::Random rng ((juce::int64) seed);
    for (int b = 0; b < (int) (seconds * 10.0); ++b)
    {
        for (int i = 0; i < kBlk; ++i)
        {
            const float x = 0.5f * (rng.nextFloat() - 0.5f);
            const float y = 0.5f * (rng.nextFloat() - 0.5f);
            pre.setSample  (0, i, left * x); pre.setSample  (1, i, preStereo ? y : right * x);
            post.setSample (0, i, left * x); post.setSample (1, i, right * x);
        }
        p.injectProgramBlock (pre, post);
    }
}

std::unique_ptr<P> prepared (int mode)
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (kSr, kBlk);
    p->prepareToPlay (kSr, kBlk);
    p->setTestPreActive (true);
    p->setChannelMode (mode);
    return p;
}
} // namespace

TEST_CASE ("Channel silence: a silent channel under loud input reads silent after the hold, not before")
{
    ChannelSilence s;
    feed (s, 9, kLoudMs, 0.0, P::ChanSide);    // 0.9 s
    CHECK_FALSE (s.silent());
    feed (s, 2, kLoudMs, 0.0, P::ChanSide);    // 1.1 s
    CHECK (s.silent());
}

TEST_CASE ("Channel silence: a channel with audio of its own never reads silent")
{
    ChannelSilence s;
    feed (s, 30, kLoudMs, kLoudMs * 0.01, P::ChanSide);   // 20 dB under: real Side content
    CHECK_FALSE (s.silent());
}

TEST_CASE ("Channel silence: real silence is silence, not a silent channel")
{
    ChannelSilence s;
    feed (s, 30, 1.0e-9, 0.0, P::ChanSide);   // -90 dB input: nothing is playing
    CHECK_FALSE (s.silent());
}

TEST_CASE ("Channel silence: Stereo is never called silent")
{
    ChannelSilence s;
    feed (s, 30, kLoudMs, 0.0, P::ChanLR);
    CHECK_FALSE (s.silent());
}

TEST_CASE ("Channel silence: a change of channel starts over, and so does audio on the channel")
{
    ChannelSilence s;
    feed (s, 15, kLoudMs, 0.0, P::ChanSide);
    REQUIRE (s.silent());
    feed (s, 1, kLoudMs, 0.0, P::ChanR);
    CHECK_FALSE (s.silent());
    feed (s, 15, kLoudMs, 0.0, P::ChanR);
    REQUIRE (s.silent());
    feed (s, 5, kLoudMs, kLoudMs, P::ChanR);   // the channel plays: no longer silent
    CHECK_FALSE (s.silent());
}

TEST_CASE ("Channel silence: a faint bursty trace on the channel still reads silent")
{
    // A plugin in the chain leaving about -60 dB on Side one block in five.
    ChannelSilence s;
    for (int b = 0; b < 30; ++b) s.push ({ kLoudMs, (b % 5 == 0) ? kLoudMs * 1.0e-6 : 0.0 }, nullptr, kBlk, kSr, P::ChanSide);
    CHECK (s.silent());
}

TEST_CASE ("Channel silence: where Pre has the channel and Post doesn't, the plugin removed it: not silent")
{
    ChannelSilence s;
    const ChannelSilence::Levels pre { kLoudMs, kLoudMs * 0.1 };   // the track has Side
    for (int b = 0; b < 30; ++b) s.push ({ kLoudMs, 0.0 }, &pre, kBlk, kSr, P::ChanSide);
    CHECK_FALSE (s.silent());

    const ChannelSilence::Levels preMono { kLoudMs, 0.0 };         // the track is mono: once the smoothed Side has decayed
    for (int b = 0; b < 45; ++b) s.push ({ kLoudMs, 0.0 }, &preMono, kBlk, kSr, P::ChanSide);
    CHECK (s.silent());
}

TEST_CASE ("Processor: mono input on Side sets the silent-channel flag")
{
    auto p = prepared (P::ChanSide);
    feedNoise (*p, 2.0, 1.0f, 1.0f, 1);
    CHECK (p->isChannelSilent());
}

TEST_CASE ("Processor: left-only input on Right sets the flag; on Left or Stereo it doesn't")
{
    auto right = prepared (P::ChanR);
    feedNoise (*right, 2.0, 1.0f, 0.0f, 2);
    CHECK (right->isChannelSilent());

    auto left = prepared (P::ChanL);
    feedNoise (*left, 2.0, 1.0f, 0.0f, 3);
    CHECK_FALSE (left->isChannelSilent());

    auto stereo = prepared (P::ChanLR);
    feedNoise (*stereo, 2.0, 1.0f, 0.0f, 4);
    CHECK_FALSE (stereo->isChannelSilent());
}

TEST_CASE ("Processor: the flag clears once the chosen channel has audio again")
{
    auto p = prepared (P::ChanSide);
    feedNoise (*p, 2.0, 1.0f, 1.0f, 5);
    REQUIRE (p->isChannelSilent());
    p->setChannelMode (P::ChanL);
    feedNoise (*p, 0.1, 1.0f, 1.0f, 6);
    CHECK_FALSE (p->isChannelSilent());
}

TEST_CASE ("Processor: a plugin that sums a stereo track to mono doesn't make Side read silent")
{
    auto p = prepared (P::ChanSide);
    feedNoise (*p, 2.0, 1.0f, 1.0f, 7, true);   // Pre has Side; Post is mono
    CHECK_FALSE (p->isChannelSilent());
}

TEST_CASE ("Processor: a change of channel clears the flag with no audio running, and it doesn't come back by itself")
{
    auto p = prepared (P::ChanSide);
    feedNoise (*p, 2.0, 1.0f, 1.0f, 8);
    REQUIRE (p->isChannelSilent());
    p->setChannelMode (P::ChanLR);   // the host has stopped calling processBlock
    CHECK_FALSE (p->isChannelSilent());
    p->setChannelMode (P::ChanSide);
    CHECK_FALSE (p->isChannelSilent());
}
