// Shared-memory ABI guard. Pre and Post are separate processes mapping the same
// SharedHeader; these checks pin the invariants the layout depends on and verify
// the two copies of the header stay byte-identical.
#include "doctest.h"
#include "SharedMemoryBlock.h"

#include <cstddef>
#include <type_traits>
#include <juce_core/juce_core.h>

// Cross-process sharing requires lock-free atomics and POD payloads; the magic
// is version-stamped so a stale segment from an older build is rejected.
static_assert (pns::kLayoutVersion == 7, "shared layout version changed: update the pins below with it");
static_assert (pns::kMagic == 0x504E5337u, "shared-memory magic/version changed");
static_assert (std::atomic<uint32_t>::is_always_lock_free, "atomics must be lock-free in shared memory");
static_assert (std::is_trivially_copyable<pns::AudioPayload>::value, "AudioPayload must be POD");
static_assert (std::is_trivially_copyable<pns::PNS_CmdBlock>::value, "PNS_CmdBlock must be POD");
static_assert (std::is_standard_layout<pns::SharedHeader>::value,    "SharedHeader must be standard-layout");
static_assert (pns::kMaxChannels == 2,    "channel count changed");
static_assert (pns::kMaxSamples  == 32768, "block size changed");
// The whole layout: its size and every field's offset. Any change to it must
// bump pns::kLayoutVersion (which renames the segment and changes kMagic), or
// a new build would map an older build's leftover segment as its own. Bump
// the version and these pins together.
#define PNS_PIN(expr, value) static_assert ((expr) == (value), "shared layout changed: bump pns::kLayoutVersion")
PNS_PIN (sizeof (pns::SharedHeader), 262400);
PNS_PIN (offsetof (pns::SharedHeader, magic),         0);
PNS_PIN (offsetof (pns::SharedHeader, preHeartbeat),  4);
PNS_PIN (offsetof (pns::SharedHeader, postHeartbeat), 8);
PNS_PIN (offsetof (pns::SharedHeader, audioSeq),      12);
PNS_PIN (offsetof (pns::SharedHeader, cmdSeq),        16);
PNS_PIN (offsetof (pns::SharedHeader, preOwner),      20);
PNS_PIN (offsetof (pns::SharedHeader, preConflict),   24);
PNS_PIN (offsetof (pns::SharedHeader, audio),         32);
PNS_PIN (offsetof (pns::SharedHeader, cmd),           262232);
PNS_PIN (sizeof (pns::AudioPayload), 262200);
PNS_PIN (offsetof (pns::AudioPayload, numChannels),   0);
PNS_PIN (offsetof (pns::AudioPayload, numSamples),    4);
PNS_PIN (offsetof (pns::AudioPayload, sampleRate),    8);
PNS_PIN (offsetof (pns::AudioPayload, dynEnvPos),     16);
PNS_PIN (offsetof (pns::AudioPayload, dynModeActive), 20);
PNS_PIN (offsetof (pns::AudioPayload, sweepLength),   24);
PNS_PIN (offsetof (pns::AudioPayload, noiseLevelDb),  32);
PNS_PIN (offsetof (pns::AudioPayload, stimulusId),    40);
PNS_PIN (offsetof (pns::AudioPayload, cycleLength),   44);
PNS_PIN (offsetof (pns::AudioPayload, riseLength),    48);
PNS_PIN (offsetof (pns::AudioPayload, reserved1),     52);
PNS_PIN (offsetof (pns::AudioPayload, preData),       56);
PNS_PIN (sizeof (pns::PNS_CmdBlock), 144);
PNS_PIN (offsetof (pns::PNS_CmdBlock, testToneActive),    0);
PNS_PIN (offsetof (pns::PNS_CmdBlock, testToneFrequency), 8);
PNS_PIN (offsetof (pns::PNS_CmdBlock, measureActive),     16);
PNS_PIN (offsetof (pns::PNS_CmdBlock, dynMeasureMode),    20);
PNS_PIN (offsetof (pns::PNS_CmdBlock, testToneLevelDb),   24);
PNS_PIN (offsetof (pns::PNS_CmdBlock, stimRouting),       32);
PNS_PIN (offsetof (pns::PNS_CmdBlock, sweepLength),       36);
PNS_PIN (offsetof (pns::PNS_CmdBlock, noiseLevelDb),      40);
PNS_PIN (offsetof (pns::PNS_CmdBlock, rampStartDb),       48);
PNS_PIN (offsetof (pns::PNS_CmdBlock, rampEndDb),         56);
PNS_PIN (offsetof (pns::PNS_CmdBlock, rampToneHz),        64);
PNS_PIN (offsetof (pns::PNS_CmdBlock, rampSeconds),       72);
PNS_PIN (offsetof (pns::PNS_CmdBlock, rampBack),          80);
PNS_PIN (offsetof (pns::PNS_CmdBlock, stimulusId),        84);
PNS_PIN (offsetof (pns::PNS_CmdBlock, stepLevelDb),       88);
PNS_PIN (offsetof (pns::PNS_CmdBlock, stepSeconds),       112);
PNS_PIN (offsetof (pns::PNS_CmdBlock, stepToneHz),        136);
// Renaming a reserved field below to use it is a layout change too (an older
// peer writes 0 there): bump pns::kLayoutVersion with it.
// No padding anywhere: each struct ends where its last member does, and the
// reserved fields fill what would be holes. So a new field can't hide in a
// hole; it moves an offset or a size above.
PNS_PIN (offsetof (pns::PNS_CmdBlock, reserved0),     4);
PNS_PIN (offsetof (pns::PNS_CmdBlock, stepToneHz) + sizeof (pns::PNS_CmdBlock::stepToneHz), sizeof (pns::PNS_CmdBlock));
PNS_PIN (offsetof (pns::AudioPayload, reserved0),     28);
PNS_PIN (offsetof (pns::AudioPayload, preData) + sizeof (pns::AudioPayload::preData), sizeof (pns::AudioPayload));
PNS_PIN (offsetof (pns::SharedHeader, reserved0),     28);
PNS_PIN (offsetof (pns::SharedHeader, reservedTail),  262376);
PNS_PIN (offsetof (pns::SharedHeader, reservedTail) + sizeof (pns::SharedHeader::reservedTail), sizeof (pns::SharedHeader));
#undef PNS_PIN

TEST_CASE ("Shared ABI: layout invariants are pinned")
{
    CHECK (pns::kMagic == 0x504E5337u);
    CHECK (std::atomic<uint32_t>::is_always_lock_free);
    // The audio buffer dominates the segment, which holds both payloads + atomics.
    const size_t audioBytes = (size_t) pns::kMaxChannels * pns::kMaxSamples * sizeof (float);
    CHECK (sizeof (pns::AudioPayload) >= audioBytes);
    CHECK (sizeof (pns::SharedHeader) >= sizeof (pns::AudioPayload) + sizeof (pns::PNS_CmdBlock));
}

TEST_CASE ("Shared ABI: Pre and Post copies of SharedMemoryBlock.h are identical")
{
    const juce::File root (PNS_REPO_ROOT);
    const juce::File post = root.getChildFile ("PlugNspectrPost/Source/SharedMemoryBlock.h");
    const juce::File pre  = root.getChildFile ("PlugNspectrPre/Source/SharedMemoryBlock.h");

    REQUIRE (post.existsAsFile());
    REQUIRE (pre.existsAsFile());
    CHECK (post.loadFileAsString() == pre.loadFileAsString());
}

TEST_CASE ("Shared ABI: Pre and Post copies of PnsStepShape.h are identical")
{
    const juce::File root (PNS_REPO_ROOT);
    const juce::File post = root.getChildFile ("PlugNspectrPost/Source/PnsStepShape.h");
    const juce::File pre  = root.getChildFile ("PlugNspectrPre/Source/PnsStepShape.h");

    REQUIRE (post.existsAsFile());
    REQUIRE (pre.existsAsFile());
    CHECK (post.loadFileAsString() == pre.loadFileAsString());
}
