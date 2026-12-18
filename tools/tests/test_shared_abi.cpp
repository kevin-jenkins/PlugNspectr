// Shared-memory ABI guard. Pre and Post may be separate processes mapping the
// same SharedHeader; these checks pin the invariants the layout depends on.
#include "doctest.h"
#include "Transport/SharedMemoryBlock.h"

#include <cstddef>
#include <type_traits>
#include <juce_core/juce_core.h>

// Cross-process sharing requires lock-free atomics and POD payloads; the magic
// is version-stamped so a stale segment from an older build is rejected.
static_assert (pns::kLayoutVersion == 9, "shared layout version changed: update the pins below with it");
static_assert (pns::kMagic == 0x504E5339u, "shared-memory magic/version changed");
static_assert (std::atomic<uint32_t>::is_always_lock_free, "atomics must be lock-free in shared memory");
static_assert (std::is_trivially_copyable<pns::AudioPayload>::value, "AudioPayload must be POD");
static_assert (std::is_trivially_copyable<pns::CmdBlock>::value, "CmdBlock must be POD");
static_assert (std::is_standard_layout<pns::SharedHeader>::value,    "SharedHeader must be standard-layout");
static_assert (pns::kMaxChannels == 2,    "channel count changed");
static_assert (pns::kMaxSamples  == 32768, "block size changed");
// The whole layout: its size and every field's offset. Any change to it must
// bump pns::kLayoutVersion (which renames the segment and changes kMagic), or
// a new build would map an older build's leftover segment as its own. Bump
// the version and these pins together.
#define SCOPE_PIN(expr, value) static_assert ((expr) == (value), "shared layout changed: bump pns::kLayoutVersion")
SCOPE_PIN (sizeof (pns::SharedHeader), 262464);
SCOPE_PIN (offsetof (pns::SharedHeader, magic),         0);
SCOPE_PIN (offsetof (pns::SharedHeader, preHeartbeat),  4);
SCOPE_PIN (offsetof (pns::SharedHeader, postHeartbeat), 8);
SCOPE_PIN (offsetof (pns::SharedHeader, audioSeq),      12);
SCOPE_PIN (offsetof (pns::SharedHeader, cmdSeq),        16);
SCOPE_PIN (offsetof (pns::SharedHeader, preOwner),      20);
SCOPE_PIN (offsetof (pns::SharedHeader, preConflict),   24);
SCOPE_PIN (offsetof (pns::SharedHeader, audio),         32);
SCOPE_PIN (offsetof (pns::SharedHeader, cmd),           262232);
SCOPE_PIN (sizeof (pns::AudioPayload), 262200);
SCOPE_PIN (offsetof (pns::AudioPayload, numChannels),   0);
SCOPE_PIN (offsetof (pns::AudioPayload, numSamples),    4);
SCOPE_PIN (offsetof (pns::AudioPayload, sampleRate),    8);
SCOPE_PIN (offsetof (pns::AudioPayload, dynEnvPos),     16);
SCOPE_PIN (offsetof (pns::AudioPayload, dynModeActive), 20);
SCOPE_PIN (offsetof (pns::AudioPayload, sweepLength),   24);
SCOPE_PIN (offsetof (pns::AudioPayload, noiseLevelDb),  32);
SCOPE_PIN (offsetof (pns::AudioPayload, stimulusId),    40);
SCOPE_PIN (offsetof (pns::AudioPayload, cycleLength),   44);
SCOPE_PIN (offsetof (pns::AudioPayload, riseLength),    48);
SCOPE_PIN (offsetof (pns::AudioPayload, reserved1),     52);
SCOPE_PIN (offsetof (pns::AudioPayload, preData),       56);
SCOPE_PIN (sizeof (pns::PreTiming), 48);
SCOPE_PIN (offsetof (pns::PreTiming, seq),      0);
SCOPE_PIN (offsetof (pns::PreTiming, process),  4);
SCOPE_PIN (offsetof (pns::PreTiming, thread),   8);
SCOPE_PIN (offsetof (pns::PreTiming, endTicks), 16);
SCOPE_PIN (offsetof (pns::PreTiming, hostTimeNs), 24);
SCOPE_PIN (offsetof (pns::PreTiming, position), 32);
SCOPE_PIN (offsetof (pns::PreTiming, track),    40);
SCOPE_PIN (sizeof (pns::CmdBlock), 144);
SCOPE_PIN (offsetof (pns::CmdBlock, testToneActive),    0);
SCOPE_PIN (offsetof (pns::CmdBlock, testToneFrequency), 8);
SCOPE_PIN (offsetof (pns::CmdBlock, measureActive),     16);
SCOPE_PIN (offsetof (pns::CmdBlock, dynMeasureMode),    20);
SCOPE_PIN (offsetof (pns::CmdBlock, testToneLevelDb),   24);
SCOPE_PIN (offsetof (pns::CmdBlock, stimRouting),       32);
SCOPE_PIN (offsetof (pns::CmdBlock, sweepLength),       36);
SCOPE_PIN (offsetof (pns::CmdBlock, noiseLevelDb),      40);
SCOPE_PIN (offsetof (pns::CmdBlock, rampStartDb),       48);
SCOPE_PIN (offsetof (pns::CmdBlock, rampEndDb),         56);
SCOPE_PIN (offsetof (pns::CmdBlock, rampToneHz),        64);
SCOPE_PIN (offsetof (pns::CmdBlock, rampSeconds),       72);
SCOPE_PIN (offsetof (pns::CmdBlock, rampBack),          80);
SCOPE_PIN (offsetof (pns::CmdBlock, stimulusId),        84);
SCOPE_PIN (offsetof (pns::CmdBlock, stepLevelDb),       88);
SCOPE_PIN (offsetof (pns::CmdBlock, stepSeconds),       112);
SCOPE_PIN (offsetof (pns::CmdBlock, stepToneHz),        136);
// Renaming a reserved field below to use it is a layout change too (an older
// peer writes 0 there): bump pns::kLayoutVersion with it.
// No padding anywhere: each struct ends where its last member does, and the
// reserved fields fill what would be holes. So a new field can't hide in a
// hole; it moves an offset or a size above.
SCOPE_PIN (offsetof (pns::CmdBlock, toneShape),     4);
SCOPE_PIN (offsetof (pns::CmdBlock, stepToneHz) + sizeof (pns::CmdBlock::stepToneHz), sizeof (pns::CmdBlock));
SCOPE_PIN (offsetof (pns::AudioPayload, reserved0),     28);
SCOPE_PIN (offsetof (pns::AudioPayload, preData) + sizeof (pns::AudioPayload::preData), sizeof (pns::AudioPayload));
SCOPE_PIN (offsetof (pns::SharedHeader, reserved0),     28);
SCOPE_PIN (offsetof (pns::SharedHeader, preTiming),     262376);
SCOPE_PIN (offsetof (pns::SharedHeader, reservedTail),  262424);
SCOPE_PIN (offsetof (pns::SharedHeader, reservedTail) + sizeof (pns::SharedHeader::reservedTail), sizeof (pns::SharedHeader));
#undef SCOPE_PIN

TEST_CASE ("Shared ABI: layout invariants are pinned")
{
    CHECK (pns::kMagic == 0x504E5339u);
    CHECK (std::atomic<uint32_t>::is_always_lock_free);
    // The audio buffer dominates the segment, which holds both payloads + atomics.
    const size_t audioBytes = (size_t) pns::kMaxChannels * pns::kMaxSamples * sizeof (float);
    CHECK (sizeof (pns::AudioPayload) >= audioBytes);
    CHECK (sizeof (pns::SharedHeader) >= sizeof (pns::AudioPayload) + sizeof (pns::CmdBlock));
}
