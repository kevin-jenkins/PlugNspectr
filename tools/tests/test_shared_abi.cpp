// Shared-memory ABI guard. Pre and Post may be separate processes mapping the
// same SharedHeader; these checks pin the invariants the layout depends on.
#include "doctest.h"
#include "Transport/SharedMemoryBlock.h"

#include <cstddef>
#include <type_traits>
#include <juce_core/juce_core.h>

// Cross-process sharing requires lock-free atomics and POD payloads; the magic
// is version-stamped so a stale segment from an older build is rejected.
static_assert (scope::kLayoutVersion == 9, "shared layout version changed: update the pins below with it");
static_assert (scope::kMagic == 0x504E5339u, "shared-memory magic/version changed");
static_assert (std::atomic<uint32_t>::is_always_lock_free, "atomics must be lock-free in shared memory");
static_assert (std::is_trivially_copyable<scope::AudioPayload>::value, "AudioPayload must be POD");
static_assert (std::is_trivially_copyable<scope::CmdBlock>::value, "CmdBlock must be POD");
static_assert (std::is_standard_layout<scope::SharedHeader>::value,    "SharedHeader must be standard-layout");
static_assert (scope::kMaxChannels == 2,    "channel count changed");
static_assert (scope::kMaxSamples  == 32768, "block size changed");
// The whole layout: its size and every field's offset. Any change to it must
// bump scope::kLayoutVersion (which renames the segment and changes kMagic), or
// a new build would map an older build's leftover segment as its own. Bump
// the version and these pins together.
#define SCOPE_PIN(expr, value) static_assert ((expr) == (value), "shared layout changed: bump scope::kLayoutVersion")
SCOPE_PIN (sizeof (scope::SharedHeader), 262464);
SCOPE_PIN (offsetof (scope::SharedHeader, magic),         0);
SCOPE_PIN (offsetof (scope::SharedHeader, preHeartbeat),  4);
SCOPE_PIN (offsetof (scope::SharedHeader, postHeartbeat), 8);
SCOPE_PIN (offsetof (scope::SharedHeader, audioSeq),      12);
SCOPE_PIN (offsetof (scope::SharedHeader, cmdSeq),        16);
SCOPE_PIN (offsetof (scope::SharedHeader, preOwner),      20);
SCOPE_PIN (offsetof (scope::SharedHeader, preConflict),   24);
SCOPE_PIN (offsetof (scope::SharedHeader, audio),         32);
SCOPE_PIN (offsetof (scope::SharedHeader, cmd),           262232);
SCOPE_PIN (sizeof (scope::AudioPayload), 262200);
SCOPE_PIN (offsetof (scope::AudioPayload, numChannels),   0);
SCOPE_PIN (offsetof (scope::AudioPayload, numSamples),    4);
SCOPE_PIN (offsetof (scope::AudioPayload, sampleRate),    8);
SCOPE_PIN (offsetof (scope::AudioPayload, dynEnvPos),     16);
SCOPE_PIN (offsetof (scope::AudioPayload, dynModeActive), 20);
SCOPE_PIN (offsetof (scope::AudioPayload, sweepLength),   24);
SCOPE_PIN (offsetof (scope::AudioPayload, noiseLevelDb),  32);
SCOPE_PIN (offsetof (scope::AudioPayload, stimulusId),    40);
SCOPE_PIN (offsetof (scope::AudioPayload, cycleLength),   44);
SCOPE_PIN (offsetof (scope::AudioPayload, riseLength),    48);
SCOPE_PIN (offsetof (scope::AudioPayload, reserved1),     52);
SCOPE_PIN (offsetof (scope::AudioPayload, preData),       56);
SCOPE_PIN (sizeof (scope::PreTiming), 48);
SCOPE_PIN (offsetof (scope::PreTiming, seq),      0);
SCOPE_PIN (offsetof (scope::PreTiming, process),  4);
SCOPE_PIN (offsetof (scope::PreTiming, thread),   8);
SCOPE_PIN (offsetof (scope::PreTiming, endTicks), 16);
SCOPE_PIN (offsetof (scope::PreTiming, hostTimeNs), 24);
SCOPE_PIN (offsetof (scope::PreTiming, position), 32);
SCOPE_PIN (offsetof (scope::PreTiming, track),    40);
SCOPE_PIN (sizeof (scope::CmdBlock), 144);
SCOPE_PIN (offsetof (scope::CmdBlock, testToneActive),    0);
SCOPE_PIN (offsetof (scope::CmdBlock, testToneFrequency), 8);
SCOPE_PIN (offsetof (scope::CmdBlock, measureActive),     16);
SCOPE_PIN (offsetof (scope::CmdBlock, dynMeasureMode),    20);
SCOPE_PIN (offsetof (scope::CmdBlock, testToneLevelDb),   24);
SCOPE_PIN (offsetof (scope::CmdBlock, stimRouting),       32);
SCOPE_PIN (offsetof (scope::CmdBlock, sweepLength),       36);
SCOPE_PIN (offsetof (scope::CmdBlock, noiseLevelDb),      40);
SCOPE_PIN (offsetof (scope::CmdBlock, rampStartDb),       48);
SCOPE_PIN (offsetof (scope::CmdBlock, rampEndDb),         56);
SCOPE_PIN (offsetof (scope::CmdBlock, rampToneHz),        64);
SCOPE_PIN (offsetof (scope::CmdBlock, rampSeconds),       72);
SCOPE_PIN (offsetof (scope::CmdBlock, rampBack),          80);
SCOPE_PIN (offsetof (scope::CmdBlock, stimulusId),        84);
SCOPE_PIN (offsetof (scope::CmdBlock, stepLevelDb),       88);
SCOPE_PIN (offsetof (scope::CmdBlock, stepSeconds),       112);
SCOPE_PIN (offsetof (scope::CmdBlock, stepToneHz),        136);
// Renaming a reserved field below to use it is a layout change too (an older
// peer writes 0 there): bump scope::kLayoutVersion with it.
// No padding anywhere: each struct ends where its last member does, and the
// reserved fields fill what would be holes. So a new field can't hide in a
// hole; it moves an offset or a size above.
SCOPE_PIN (offsetof (scope::CmdBlock, toneShape),     4);
SCOPE_PIN (offsetof (scope::CmdBlock, stepToneHz) + sizeof (scope::CmdBlock::stepToneHz), sizeof (scope::CmdBlock));
SCOPE_PIN (offsetof (scope::AudioPayload, reserved0),     28);
SCOPE_PIN (offsetof (scope::AudioPayload, preData) + sizeof (scope::AudioPayload::preData), sizeof (scope::AudioPayload));
SCOPE_PIN (offsetof (scope::SharedHeader, reserved0),     28);
SCOPE_PIN (offsetof (scope::SharedHeader, preTiming),     262376);
SCOPE_PIN (offsetof (scope::SharedHeader, reservedTail),  262424);
SCOPE_PIN (offsetof (scope::SharedHeader, reservedTail) + sizeof (scope::SharedHeader::reservedTail), sizeof (scope::SharedHeader));
#undef SCOPE_PIN

TEST_CASE ("Shared ABI: layout invariants are pinned")
{
    CHECK (scope::kMagic == 0x504E5339u);
    CHECK (std::atomic<uint32_t>::is_always_lock_free);
    // The audio buffer dominates the segment, which holds both payloads + atomics.
    const size_t audioBytes = (size_t) scope::kMaxChannels * scope::kMaxSamples * sizeof (float);
    CHECK (sizeof (scope::AudioPayload) >= audioBytes);
    CHECK (sizeof (scope::SharedHeader) >= sizeof (scope::AudioPayload) + sizeof (scope::CmdBlock));
}
