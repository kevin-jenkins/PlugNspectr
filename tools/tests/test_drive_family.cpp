// The frequency response at several drive levels: the sweep
// played at each level in turn, each capture filed under the level Pre
// played it at (DriveFamily.h, through Post's processor).

#include "doctest.h"
#include "helpers.h"
#include "sweep_helpers.h"
#include "Engines/DriveFamily.h"
#include "Post/PostProcessor.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace
{
using P = PostProcessor;
constexpr int kLength = 0;   // the 1 s sweep

// Post's response to Pre's sample x, at the sample's place `at` in the
// cycle, when Pre plays the sweep at amplitude `amp`.
using Device = std::function<double (int at, double x, double amp)>;

// One whole cycle at the level Post's command asks Pre for, through
// `device`, at sweep length `length` (Post set to it too), recorded and,
// with `analyse`, analysed. Returns the level it was played at.
float playNext (P& p, const Device& device, bool analyse = true, int length = kLength)
{
    p.setSweepLength (length);
    const float db = p.withSweepCommand ({}).testToneLevelDb;
    auto feed = scopetest::feedFor (length);
    feed.amp = std::pow (10.0, db / 20.0);
    feed.device = [&device, &feed] (int at, double x) { return device (at, x, feed.amp); };
    feed.run (p, feed.plan.cycleSamples + scopetest::kBlk);
    if (analyse) p.analyseSweepPendingForTest();
    return db;
}

const Device dry = [] (int, double x, double) { return x; };

scope::DriveFamilyResult familyOf (const P& p)
{
    scope::DriveFamilyResult r;
    p.getDriveFamily (r);
    return r;
}

std::unique_ptr<P> familyPost()
{
    auto p = scopetest::sweepPost (kLength);
    p->setDriveFamilyOn (true);
    return p;
}

// A filter that starts afresh at each cycle's start (Pre's gap before it
// is silent, so nothing of the last cycle is left in it anyway).
Device filtered (std::function<scopetest::Biquad()> make, std::function<double (double y, double x, double amp)> mix)
{
    auto f = std::make_shared<scopetest::Biquad>();
    return [f, make, mix] (int at, double x, double amp)
    {
        if (at == 0) *f = make();
        return mix (f->process (x), x, amp);
    };
}

int indexNear (const scope::DriveFamilyResult& r, double hz)
{
    int best = 0;
    for (int i = 0; i < (int) r.freqHz.size(); ++i)
        if (std::abs (std::log (r.freqHz[(size_t) i] / hz)) < std::abs (std::log (r.freqHz[(size_t) best] / hz))) best = i;
    return best;
}
} // namespace

TEST_CASE ("Drive family: three to five levels, set by the user, quietest first")
{
    scope::DriveFamily f;
    CHECK (f.levels() == scope::drive::defaultLevels());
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
    auto p = std::make_unique<P>();
    CHECK (p->getDriveLevels() == scope::drive::defaultLevels());
    CHECK (p->setDriveLevels ({ -36.0f, -24.0f, -12.0f, -3.0f }));
    CHECK (p->getDriveLevels() == std::vector<float> { -36.0f, -24.0f, -12.0f, -3.0f });
    CHECK_FALSE (p->setDriveLevels ({ -12.0f }));
    CHECK (p->getDriveLevels().size() == 4);
}

TEST_CASE ("Drive family: the sweep steps through the levels, each capture filed under the level played")
{
    auto p = familyPost();
    std::vector<float> played;
    for (int k = 0; k < 4; ++k) played.push_back (playNext (*p, dry));
    CHECK (played == std::vector<float> { -30.0f, -18.0f, -6.0f, -30.0f });

    auto r = familyOf (*p);
    REQUIRE (r.curves.size() == 3);
    CHECK (r.validCount() == 3);
    CHECK (r.sampleRate == scopetest::kSR);
    for (const auto& c : r.curves)
    {
        CHECK (c.heard);
        CHECK (c.gainDb.size() == r.freqHz.size());
    }

    // It moves on only when a capture is filed: asking again, or an
    // analysis with no new capture, leaves it where it is.
    const float next = p->withSweepCommand ({}).testToneLevelDb;
    CHECK (p->getDriveNextLevelDb() == next);
    CHECK (p->withSweepCommand ({}).testToneLevelDb == next);
    p->analyseSweepPendingForTest();
    CHECK (p->withSweepCommand ({}).testToneLevelDb == next);
}

TEST_CASE ("Drive family: off, the sweep plays at its own level and nothing is filed; on again, it starts over")
{
    auto p = familyPost();
    playNext (*p, dry);
    playNext (*p, dry);
    CHECK (familyOf (*p).validCount() == 2);

    p->setDriveFamilyOn (false);
    p->setSweepLevelDb (-18.0f);   // a listed level, but the family is off
    const auto gen = p->driveFamilyGeneration();
    CHECK (playNext (*p, dry) == -18.0f);
    CHECK (familyOf (*p).validCount() == 2);
    CHECK (p->driveFamilyGeneration() == gen);

    p->setDriveFamilyOn (true);
    CHECK (familyOf (*p).validCount() == 0);
    CHECK (p->withSweepCommand ({}).testToneLevelDb == -30.0f);
}

TEST_CASE ("Drive family: the THD result keeps the user's own level while the family steps")
{
    auto p = scopetest::sweepPost (kLength);
    p->setSweepLevelDb (-12.0f);
    playNext (*p, dry);
    scope::SweepDistortion before;
    p->getSweepDistortion (before);
    REQUIRE (before.valid);

    p->setDriveFamilyOn (true);
    for (int k = 0; k < 3; ++k) playNext (*p, dry);
    scope::SweepDistortion after;
    p->getSweepDistortion (after);
    CHECK (after.capture == before.capture);
    CHECK (familyOf (*p).validCount() == 3);

    // Turned off with a family-level cycle recorded but not yet analysed:
    // that cycle isn't published as THD at the user's level.
    playNext (*p, dry, false);
    p->setDriveFamilyOn (false);
    p->analyseSweepPendingForTest();
    p->getSweepDistortion (after);
    CHECK (after.capture == before.capture);
    playNext (*p, dry);   // at the user's level again
    p->getSweepDistortion (after);
    CHECK (after.capture != before.capture);
}

TEST_CASE ("Drive family: a level where Post is silent is filed as heard nothing, and the steps go on")
{
    // A gate shut below -20 dBFS: nothing at all comes out at -30.
    auto p = familyPost();
    const Device gate = [] (int, double x, double amp) { return amp < 0.1 ? 0.0 : x; };
    for (int k = 0; k < 3; ++k) playNext (*p, gate);
    CHECK (p->withSweepCommand ({}).testToneLevelDb == -30.0f);   // round again

    const auto r = familyOf (*p);
    REQUIRE (r.validCount() == 3);
    CHECK_FALSE (r.curves[0].heard);
    CHECK (std::none_of (r.curves[0].ok.begin(), r.curves[0].ok.end(), [] (uint8_t k) { return k != 0; }));
    CHECK (r.curves[1].heard);
    CHECK (r.curves[2].heard);
}

TEST_CASE ("Drive family: a capture taken before the curves start over isn't filed")
{
    auto p = familyPost();
    playNext (*p, dry, false);   // recorded, its analysis not yet run
    p->clearDriveFamily();
    p->analyseSweepPendingForTest();
    CHECK (familyOf (*p).validCount() == 0);

    playNext (*p, dry, false);
    CHECK (p->setDriveLevels ({ -40.0f, -30.0f, -20.0f }));
    p->analyseSweepPendingForTest();
    CHECK (familyOf (*p).validCount() == 0);

    playNext (*p, dry);
    CHECK (familyOf (*p).validCount() == 1);

    // Nor one still being recorded: half of it before the clear (the old
    // setting of the device), the rest after.
    p->clearDriveFamily();
    auto feed = scopetest::feedFor (kLength);
    feed.amp = std::pow (10.0, p->getDriveNextLevelDb() / 20.0);
    feed.run (*p, feed.plan.cycleSamples / 2);
    p->clearDriveFamily();
    feed.run (*p, feed.plan.cycleSamples - feed.plan.cycleSamples / 2 + scopetest::kBlk);
    p->analyseSweepPendingForTest();
    CHECK (familyOf (*p).validCount() == 0);
    playNext (*p, dry);
    CHECK (familyOf (*p).validCount() == 1);
}

TEST_CASE ("Drive family: a channel change starts the curves over, so one family never mixes two channels")
{
    auto p = familyPost();
    playNext (*p, dry);
    playNext (*p, dry);
    REQUIRE (familyOf (*p).validCount() == 2);
    const auto gen = p->driveFamilyGeneration();
    p->setChannelMode (P::ChanL);
    CHECK (familyOf (*p).validCount() == 0);
    CHECK (p->driveFamilyGeneration() != gen);
    CHECK (p->isDriveFamilyOn());
    CHECK (p->withSweepCommand ({}).testToneLevelDb == -30.0f);
}

TEST_CASE ("Drive family: a new sweep length starts the curves over")
{
    auto p = familyPost();
    playNext (*p, dry);
    playNext (*p, dry);
    CHECK (familyOf (*p).validCount() == 2);
    playNext (*p, dry, true, 1);   // the 2 s sweep
    const auto r = familyOf (*p);
    CHECK (r.validCount() == 1);
    CHECK (r.curves[2].valid);
}

TEST_CASE ("Drive family: the levels are saved with the project; a project always loads with the family off")
{
    juce::MemoryBlock saved;
    {
        auto p = std::make_unique<P>();
        REQUIRE (p->setDriveLevels ({ -36.0f, -24.0f, -12.0f, -3.0f }));
        p->setDriveFamilyOn (true);
        p->getStateInformation (saved);
    }
    // Loaded into an instance that is running a family: it stops, so no
    // sweep is left playing with no view asking for it.
    auto q = std::make_unique<P>();
    q->setDriveFamilyOn (true);
    q->setStateInformation (saved.getData(), (int) saved.getSize());
    CHECK (q->getDriveLevels() == std::vector<float> { -36.0f, -24.0f, -12.0f, -3.0f });
    CHECK_FALSE (q->isDriveFamilyOn());

    // One saved by a build that stored the run: still off.
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
        REQUIRE (xml != nullptr);
        xml->setAttribute ("driveFamily", true);
        juce::MemoryBlock running;
        juce::AudioProcessor::copyXmlToBinary (*xml, running);
        auto r = std::make_unique<P>();
        r->setStateInformation (running.getData(), (int) running.getSize());
        CHECK_FALSE (r->isDriveFamilyOn());
    }

    // One saved before them: the defaults, off (not what the instance had).
    juce::MemoryBlock old;
    std::make_unique<P>()->getStateInformation (old);
    auto xml = juce::AudioProcessor::getXmlFromBinary (old.getData(), (int) old.getSize());
    REQUIRE (xml != nullptr);
    xml->removeAttribute ("driveLevels");
    xml->removeAttribute ("driveFamily");
    juce::MemoryBlock stripped;
    juce::AudioProcessor::copyXmlToBinary (*xml, stripped);
    q->setStateInformation (stripped.getData(), (int) stripped.getSize());
    CHECK (q->getDriveLevels() == scope::drive::defaultLevels());
    CHECK_FALSE (q->isDriveFamilyOn());
}

TEST_CASE ("Drive family: a linear EQ gives the same curve at every level, within 0.1 dB")
{
    auto p = familyPost();
    const auto eq = filtered ([] { return scopetest::Biquad::peak (scopetest::kSR, 1000.0, 1.0, 6.0); },
                              [] (double y, double, double) { return y; });
    for (int k = 0; k < 3; ++k) playNext (*p, eq);

    scope::DriveFamilyResult r;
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

TEST_CASE ("Drive family: a level-dependent device gives a distinct curve at each level")
{
    // A dynamic EQ: a low-pass band mixed in by how hard it is driven, so
    // the lows rise with level and the highs stay put.
    auto p = familyPost();
    const auto dyn = filtered ([] { return scopetest::Biquad::lowPass (scopetest::kSR, 200.0, 0.7071); },
                               [] (double y, double x, double amp) { return x + 4.0 * amp * y; });
    for (int k = 0; k < 3; ++k) playNext (*p, dyn);

    scope::DriveFamilyResult r;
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
