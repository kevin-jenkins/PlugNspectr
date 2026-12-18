// How much audio a tick's cut is measured over, and whether it reaches the
// plugin's invalid output.

#include "doctest.h"
#include "helpers.h"
#include "Engines/CutWindow.h"

using namespace scope::cut;

TEST_CASE ("cut window: kWindowSeconds of audio, never under kMinWindow samples")
{
    CHECK (windowSamples (scopetest::kSR) == 1440);
    CHECK (windowSamples (44100.0) == 1323);
    CHECK (windowSamples (1000.0) == kMinWindow);    // 30 samples
    CHECK (windowSamples (0.0) == kMinWindow);       // no rate yet
}

TEST_CASE ("cut window: everything drained, at least a window, within the history behind the lag")
{
    CHECK (measureLength (4800, 1440, 0, 576000) == 4800);
    CHECK (measureLength (100, 1440, 0, 576000) == 1440);
    CHECK (measureLength (576000, 1440, 0, 576000) == 575999);
    CHECK (measureLength (576000, 1440, 1000, 576000) == 574999);
}

TEST_CASE ("cut window: it reaches invalid output that ends inside it, Pre's lag included")
{
    // The stretch ends at 10000, 1000 long with a lag of 500: it starts at 8500.
    CHECK_FALSE (reachesInvalid (0, 10000, 1000, 500));       // none ever
    CHECK_FALSE (reachesInvalid (8500, 10000, 1000, 500));    // ended just before it
    CHECK (reachesInvalid (8501, 10000, 1000, 500));          // the last bad sample is its first
    CHECK (reachesInvalid (8800, 10000, 1000, 0) == false);   // without the lag it starts at 9000
    CHECK (reachesInvalid (9001, 10000, 1000, 0));
}

TEST_CASE ("cut window: early in the ring, any invalid output at all is reached")
{
    CHECK (reachesInvalid (1, 300, 1000, 0));
    CHECK_FALSE (reachesInvalid (0, 300, 1000, 0));
}
