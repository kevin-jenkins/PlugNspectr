// The frequency response at several drive levels (backlog #62): the sweep
// played at each level in turn, each capture filed under the level Pre
// played it at (PnsDriveFamily.h, through Post's processor).

#include "doctest.h"
#include "helpers.h"
#include "sweep_helpers.h"
#include "PnsDriveFamily.h"
#include "PluginProcessor.h"

#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace
{
using P = PlugNspectrPostProcessor;
constexpr int kLength = 0;   // the 1 s sweep

// Post's response to Pre's sample x, at the sample's place `at` in the
// cycle, when Pre plays the sweep at amplitude `amp`.
using Device = std::function<double (int at, double x, double amp)>;

// One whole cycle at the level Post's command asks Pre for, through
// `device`, then analysed. Returns the level it was played at.
float playNext (P& p, const Device& device)
{
    const float db = p.withSweepCommand ({}).testToneLevelDb;
    auto feed = pnst::feedFor (kLength);
    feed.amp = std::pow (10.0, db / 20.0);
    feed.device = [&device, &feed] (int at, double x) { return device (at, x, feed.amp); };
    feed.run (p, feed.plan.cycleSamples + pnst::kBlk);
    p.analyseSweepPendingForTest();
    return db;
}

std::unique_ptr<P> familyPost()
{
    auto p = pnst::sweepPost (kLength);
    p->setDriveFamilyOn (true);
    return p;
}

// A filter that starts afresh at each cycle's start (Pre's gap before it
// is silent, so nothing of the last cycle is left in it anyway).
Device filtered (std::function<pnst::Biquad()> make, std::function<double (double y, double x, double amp)> mix)
{
    auto f = std::make_shared<pnst::Biquad>();
    return [f, make, mix] (int at, double x, double amp)
    {
        if (at == 0) *f = make();
        return mix (f->process (x), x, amp);
    };
}

int indexNear (const pns::DriveFamilyResult& r, double hz)
{
    int best = 0;
    for (int i = 0; i < (int) r.freqHz.size(); ++i)
        if (std::abs (std::log (r.freqHz[(size_t) i] / hz)) < std::abs (std::log (r.freqHz[(size_t) best] / hz))) best = i;
    return best;
}
} // namespace

TEST_CASE ("Drive family (#62): three to five levels, set by the user, quietest first")
{
    pns::DriveFamily f;
    CHECK (f.levels() == pns::drive::defaultLevels());
    CHECK (f.setLevels ({ -6.0f, -40.0f, -20.0f }));
    CHECK (f.levels() == std::vector<float> { -40.0f, -20.0f, -6.0f });
    CHECK (f.setLevels ({ -50.0f, -40.0f, -30.0f, -20.0f, -10.0f }));
    CHECK (f.levels().size() == 5);

    // Refused, and the levels left as they were.
    CHECK_FALSE (f.setLevels ({ -30.0f, -6.0f }));                                   // two
    CHECK_FALSE (f.setLevels ({ -60.0f, -50.0f, -40.0f, -30.0f, -20.0f, -10.0f }));   // six
    CHECK_FALSE (f.setLevels ({ -30.0f, -18.0f, 3.0f }));                            // over 0 dBFS
    CHECK_FALSE (f.setLevels ({ -70.0f, -18.0f, -6.0f }));                           // under -60
    CHECK_FALSE (f.setLevels ({ -18.5f, -18.0f, -6.0f }));                           // closer than 1 dB
    CHECK_FALSE (f.setLevels ({ std::nanf (""), -18.0f, -6.0f }));
    CHECK (f.levels().size() == 5);

    // Through the processor too.
    P p;
    CHECK (p.getDriveLevels() == pns::drive::defaultLevels());
    CHECK (p.setDriveLevels ({ -36.0f, -24.0f, -12.0f, -3.0f }));
    CHECK (p.getDriveLevels() == std::vector<float> { -36.0f, -24.0f, -12.0f, -3.0f });
    CHECK_FALSE (p.setDriveLevels ({ -12.0f }));
    CHECK (p.getDriveLevels().size() == 4);
}

TEST_CASE ("Drive family (#62): the sweep steps through the levels, each capture filed under the level played")
{
    auto p = familyPost();
    const Device dry = [] (int, double x, double) { return x; };
    std::vector<float> played;
    for (int k = 0; k < 4; ++k) played.push_back (playNext (*p, dry));
    CHECK (played == std::vector<float> { -30.0f, -18.0f, -6.0f, -30.0f });

    pns::DriveFamilyResult r;
    p->getDriveFamily (r);
    REQUIRE (r.curves.size() == 3);
    CHECK (r.validCount() == 3);
    CHECK (r.sampleRate == pnst::kSR);
    for (const auto& c : r.curves) CHECK (c.gainDb.size() == r.freqHz.size());

    // Off: the sweep plays at its own level, and a capture there (not a
    // level listed) is filed nowhere.
    p->clearDriveFamily();
    p->setDriveFamilyOn (false);
    p->setSweepLevelDb (-12.0f);
    const auto gen = p->driveFamilyGeneration();
    CHECK (playNext (*p, dry) == -12.0f);
    p->getDriveFamily (r);
    CHECK (r.validCount() == 0);
    CHECK (p->driveFamilyGeneration() == gen);

    // A capture played at a listed level is filed under it, on or off.
    p->setSweepLevelDb (-18.0f);
    playNext (*p, dry);
    p->getDriveFamily (r);
    CHECK (r.validCount() == 1);
    CHECK (r.curves[1].valid);
}

TEST_CASE ("Drive family (#62): a linear EQ gives the same curve at every level, within 0.1 dB")
{
    auto p = familyPost();
    const auto eq = filtered ([] { return pnst::Biquad::peak (pnst::kSR, 1000.0, 1.0, 6.0); },
                              [] (double y, double, double) { return y; });
    for (int k = 0; k < 3; ++k) playNext (*p, eq);

    pns::DriveFamilyResult r;
    p->getDriveFamily (r);
    REQUIRE (r.validCount() == 3);
    const int k1 = indexNear (r, 1000.0);
    CHECK (std::abs (r.curves[2].gainDb[(size_t) k1] - 6.0) < 0.2);   // it is the EQ that was measured
    int compared = 0;
    double worst = 0.0;
    for (size_t i = 0; i < r.freqHz.size(); ++i)
    {
        if (! (r.curves[0].ok[i] && r.curves[1].ok[i] && r.curves[2].ok[i])) continue;
        ++compared;
        for (int c = 1; c < 3; ++c)
            worst = std::max (worst, (double) std::abs (r.curves[(size_t) c].gainDb[i] - r.curves[0].gainDb[i]));
    }
    CHECK (compared > (int) r.freqHz.size() * 9 / 10);
    CHECK (worst < 0.1);
}

TEST_CASE ("Drive family (#62): a level-dependent device gives a distinct curve at each level")
{
    // A dynamic EQ: a low-pass band mixed in by how hard it is driven, so
    // the lows rise with level and the highs stay put.
    auto p = familyPost();
    const auto dyn = filtered ([] { return pnst::Biquad::lowPass (pnst::kSR, 200.0, 0.7071); },
                               [] (double y, double x, double amp) { return x + 4.0 * amp * y; });
    for (int k = 0; k < 3; ++k) playNext (*p, dyn);

    pns::DriveFamilyResult r;
    p->getDriveFamily (r);
    REQUIRE (r.validCount() == 3);
    const int lo = indexNear (r, 30.0), hi = indexNear (r, 10000.0);
    for (int c = 1; c < 3; ++c)
    {
        CHECK (r.curves[(size_t) c].gainDb[(size_t) lo] > r.curves[(size_t) c - 1].gainDb[(size_t) lo] + 1.0f);
        CHECK (std::abs (r.curves[(size_t) c].gainDb[(size_t) hi] - r.curves[(size_t) c - 1].gainDb[(size_t) hi]) < 0.1f);
    }
    // Against the device's own sums: 1 + 4 a at the lows, 0 dB at the top.
    for (int c = 0; c < 3; ++c)
    {
        const double a = std::pow (10.0, r.curves[(size_t) c].levelDb / 20.0);
        CHECK (std::abs (r.curves[(size_t) c].gainDb[(size_t) lo] - 20.0 * std::log10 (1.0 + 4.0 * a)) < 0.15);
    }
}
