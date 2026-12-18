// The Tone tab's fluctuation markers (#144): the five slots, the spacing,
// the hysteresis, the dedupe, and how markers glide and fade.

#include "doctest.h"
#include "PnsPeakMarkers.h"

#include <algorithm>
#include <cmath>

namespace
{
// 512 bins 40 Hz apart; placed 1 unit per bin so spacing is in bins.
constexpr int   kBins = 512;
constexpr float kBinHz = 40.0f;
using P = pns::PeakMarkers<kBins>;
auto place = [] (int k) { return (float) k; };

float dbToMag (float db) { return std::pow (10.0f, db / 20.0f); }

struct Curves
{
    P::Spectrum pre {}, post {};
    Curves() { pre.fill (dbToMag (-30.0f)); post.fill (dbToMag (-30.0f)); }
    void change (int k, float postDb) { post[(size_t) k] = dbToMag (postDb); }
};

void pick (P& p, const Curves& c) { p.pick (c.pre, c.post, kBinHz, 20.0f, 20000.0f, place); }

bool marked (const P& p, int bin)
{
    for (auto& m : p.markers()) if (m.bin == bin && m.fadingIn) return true;
    return false;
}

const P::Marker* find (const P& p, int bin)
{
    for (auto& m : p.markers()) if (m.bin == bin) return &m;
    return nullptr;
}

// A change elsewhere, far from bin 300: the next pick's slots go there.
Curves elsewhere()
{
    Curves c;
    c.change (20, -10.0f); c.change (130, -11.0f); c.change (480, -12.0f);
    return c;
}
} // namespace

TEST_CASE ("peak markers: the biggest changes from 200 Hz up are marked, spaced apart")
{
    P p;
    Curves c;
    c.change (100, -18.0f);   // 4 kHz, 12 dB
    c.change (120, -20.0f);   // 10 dB, but too close to bin 100
    c.change (300, -21.0f);   // 9 dB
    c.change (400, -22.0f);   // 8 dB
    pick (p, c);
    CHECK (marked (p, 100));
    CHECK_FALSE (marked (p, 120));
    CHECK (marked (p, 300));
    CHECK (marked (p, 400));
}

TEST_CASE ("peak markers: slot 0 takes the best change up to 200 Hz, unspaced, from kLowMinDb")
{
    P p;
    Curves c;
    c.change (3, -28.5f);     // 120 Hz, 1.5 dB: under kLowMinDb
    pick (p, c);
    CHECK_FALSE (marked (p, 3));
    c.change (4, -27.0f);     // 160 Hz, 3 dB
    pick (p, c);
    CHECK (marked (p, 4));
}

TEST_CASE ("peak markers: a boost where Pre dropped out is marked, and flagged")
{
    P p;
    Curves c;
    c.pre[250] = dbToMag (-84.0f);
    c.post[250] = dbToMag (-60.0f);
    pick (p, c);
    REQUIRE (marked (p, 250));
    for (auto& m : p.markers()) if (m.bin == 250) CHECK (m.isBoost);
}

TEST_CASE ("peak markers: bins under the floor on both sides are never scored")
{
    P p;
    Curves c;
    c.pre[300] = dbToMag (-120.0f);
    c.post[300] = dbToMag (-90.0f);   // a 30 dB gap, all under kNoiseFloorDb
    pick (p, c);
    CHECK_FALSE (marked (p, 300));
}

TEST_CASE ("peak markers: a slot keeps its bin unless a new one scores kScoreHysteresis times more")
{
    P p;
    Curves c;
    c.change (300, -20.0f);   // 10 dB
    pick (p, c);
    REQUIRE (marked (p, 300));
    c.change (305, -19.0f);   // 11 dB nearby: not 20% more, too close to share
    pick (p, c);
    CHECK (marked (p, 300));
    CHECK_FALSE (marked (p, 305));
    c.change (305, -17.0f);   // 13 dB: 30% more
    pick (p, c);
    CHECK (marked (p, 305));
    CHECK_FALSE (marked (p, 300));
}

TEST_CASE ("peak markers: of two slots that land close together the weaker goes")
{
    P p;
    Curves c;
    c.change (4, -27.0f);     // 160 Hz low slot, 3 dB
    c.change (60, -20.0f);    // 2.4 kHz, 10 dB, within kMinSpacing of bin 4
    pick (p, c);
    CHECK (marked (p, 60));
    CHECK_FALSE (marked (p, 4));
}

TEST_CASE ("peak markers: a plugin that changes nothing gets no markers (#158)")
{
    P p;
    Curves flat;
    pick (p, flat);
    CHECK (p.markers().empty());
}

TEST_CASE ("peak markers: the upper slots mark a change from kHighMinDb (#158)")
{
    P p;
    Curves c;
    c.change (300, -30.0f + 0.9f * P::kHighMinDb);   // just under
    pick (p, c);
    CHECK (p.markers().empty());
    c.change (300, -30.0f + 1.1f * P::kHighMinDb);   // just over
    pick (p, c);
    CHECK (marked (p, 300));
    CHECK (p.markers().size() == 1);   // and nothing else, where nothing changed
}

TEST_CASE ("peak markers: an upper bin fallen under its hold gives way to a new change that doesn't beat it (#158)")
{
    P p;
    Curves c;
    c.change (300, -30.0f + 1.5f * P::kHighMinDb);
    pick (p, c);
    REQUIRE (marked (p, 300));
    // It fades under the hold; a change far off, just over the minimum,
    // isn't kScoreHysteresis times more, but bin 300 no longer counts.
    c.change (300, -30.0f + 0.95f * P::kHoldShare * P::kHighMinDb);
    c.change (450, -30.0f + 1.05f * P::kHighMinDb);
    pick (p, c);
    CHECK (marked (p, 450));
    CHECK_FALSE (marked (p, 300));
}

TEST_CASE ("peak markers: a marked bin holds a little under the minimum, so it doesn't blink there (#158)")
{
    P p;
    Curves c;
    c.change (300, -30.0f + 1.1f * P::kHighMinDb);
    pick (p, c);
    REQUIRE (marked (p, 300));
    c.change (300, -30.0f + 0.9f * P::kHighMinDb);   // under the minimum, over the hold
    pick (p, c);
    CHECK (marked (p, 300));
    pick (p, c);
    CHECK (marked (p, 300));
    c.change (300, -30.0f + 0.7f * P::kHighMinDb);   // under the hold
    pick (p, c);
    CHECK_FALSE (marked (p, 300));
}

TEST_CASE ("peak markers: a stronger change takes the first upper slot; the held one stays marked too (#158)")
{
    P p;
    Curves c;
    c.change (300, -25.0f);     // 5 dB
    pick (p, c);
    REQUIRE (marked (p, 300));
    c.change (100, -24.5f);     // 5.5 dB: stronger, not kScoreHysteresis times more
    pick (p, c);
    CHECK (marked (p, 100));
    CHECK (marked (p, 300));
    pick (p, c);
    CHECK (marked (p, 100));
    CHECK (marked (p, 300));
}

TEST_CASE ("peak markers: the upper markers hold as a set: two new changes that don't beat them by kScoreHysteresis wait (#158)")
{
    P p;
    Curves c;
    c.change (100, -24.5f);   // A 5.5 dB
    c.change (200, -25.0f);   // B 5 dB
    c.change (300, -25.0f);   // C 5 dB
    pick (p, c);
    REQUIRE ((marked (p, 100) && marked (p, 200) && marked (p, 300)));
    c.change (400, -24.4f);   // X 5.6 dB
    c.change (490, -24.8f);   // D 5.2 dB
    for (int i = 0; i < 3; ++i)
    {
        pick (p, c);
        CHECK (marked (p, 100));
        CHECK (marked (p, 200));
        CHECK (marked (p, 300));
        CHECK_FALSE (marked (p, 400));
        CHECK_FALSE (marked (p, 490));
    }
    c.change (400, -23.0f);   // X 7 dB: more than 1.2 times B and C
    pick (p, c);
    CHECK (marked (p, 400));
    CHECK (marked (p, 100));
    CHECK (p.markers().size() - (size_t) std::count_if (p.markers().begin(), p.markers().end(),
                                                         [] (const P::Marker& m) { return ! m.fadingIn; }) == 3);
}

TEST_CASE ("peak markers: an upper bin that becomes the boost leaves its upper slot free")
{
    P p;
    Curves c;
    c.change (100, -25.0f);   // 5 dB
    c.change (200, -25.0f);   // 5 dB
    c.change (300, -24.0f);   // 6 dB
    pick (p, c);
    REQUIRE ((marked (p, 100) && marked (p, 200) && marked (p, 300)));
    c.pre[300] = dbToMag (-84.0f);
    c.post[300] = dbToMag (-60.0f);   // now content the plugin added
    c.change (400, -24.5f);   // 5.5 dB: room for it once 300 is the boost
    pick (p, c);
    REQUIRE (find (p, 300) != nullptr);
    CHECK (find (p, 300)->isBoost);
    CHECK (marked (p, 400));
    CHECK (marked (p, 100));
    CHECK (marked (p, 200));
}

TEST_CASE ("peak markers: a held boost picked among the upper changes too doesn't push one of them out")
{
    P p;
    Curves c;
    c.pre[250] = dbToMag (-84.0f);
    c.post[250] = dbToMag (-60.0f);   // the boost, 24 dB
    for (int k : { 20, 100, 490 }) c.change (k, -25.0f);   // three upper changes, 5 dB
    pick (p, c);
    REQUIRE (find (p, 250)->isBoost);
    REQUIRE ((marked (p, 20) && marked (p, 100) && marked (p, 490)));
    c.pre[400] = dbToMag (-84.0f);
    c.post[400] = dbToMag (-58.0f);   // a new boost, 26 dB: not 20% more, so the old one holds, and ranks as an upper change too
    pick (p, c);
    CHECK (find (p, 250)->isBoost);
    CHECK (marked (p, 20));
    CHECK (marked (p, 100));
    CHECK (marked (p, 490));
}

TEST_CASE ("peak markers: a boost whose Pre came back is no longer held as a boost")
{
    P p;
    Curves c;
    c.pre[250] = dbToMag (-84.0f);
    c.post[250] = dbToMag (-60.0f);
    pick (p, c);
    REQUIRE (find (p, 250)->isBoost);
    c.pre[250] = dbToMag (-70.0f);   // a 10 dB change still, but not content the plugin added
    c.pre[350] = dbToMag (-84.0f);
    c.post[350] = dbToMag (-73.0f);  // a boost of 11 dB: not 20% more than 10
    pick (p, c);
    REQUIRE (find (p, 350) != nullptr);
    CHECK (find (p, 350)->isBoost);
    REQUIRE (find (p, 250) != nullptr);
    CHECK_FALSE (find (p, 250)->isBoost);
}

TEST_CASE ("peak markers: the low and boost slots hold their bins down to their own holds (#158)")
{
    {
        P p;
        Curves c;
        c.change (4, -27.0f);     // 160 Hz, 3 dB
        pick (p, c);
        REQUIRE (marked (p, 4));
        c.change (4, -30.0f + 1.05f * P::kHoldShare * P::kLowMinDb);   // under the minimum, over the hold
        pick (p, c);
        CHECK (marked (p, 4));
        c.change (4, -30.0f + 0.95f * P::kHoldShare * P::kLowMinDb);   // under the hold
        pick (p, c);
        CHECK_FALSE (marked (p, 4));
    }
    {
        P p;
        Curves c;
        c.pre[250] = dbToMag (-84.0f);
        c.post[250] = dbToMag (-60.0f);
        pick (p, c);
        REQUIRE (find (p, 250) != nullptr);
        REQUIRE (find (p, 250)->isBoost);
        c.post[250] = dbToMag (-84.0f + 0.95f * P::kHoldShare * P::kBoostMinDb);   // under the hold
        c.pre[350] = dbToMag (-83.0f);
        c.post[350] = dbToMag (-83.0f + 1.06f * P::kBoostMinDb);   // a boost, not 20% more
        pick (p, c);
        REQUIRE (find (p, 350) != nullptr);
        CHECK (find (p, 350)->isBoost);
        CHECK_FALSE (find (p, 250)->isBoost);
    }
}

TEST_CASE ("peak markers: a new bin width starts over, so a held bin never moves off the plot")
{
    P p;
    Curves c;
    c.change (300, -25.0f);   // 12 kHz at 40 Hz a bin
    pick (p, c);
    REQUIRE (marked (p, 300));
    p.pick (c.pre, c.post, 2.0f * kBinHz, 20.0f, 20000.0f, place);   // a doubled rate: bin 300 is 24 kHz
    CHECK (find (p, 300) == nullptr);
}

TEST_CASE ("peak markers: a marker no longer picked fades out over a second and goes")
{
    P p;
    Curves c;
    c.change (300, -20.0f);
    pick (p, c);
    for (int i = 0; i < 15; ++i) p.fade();
    REQUIRE (find (p, 300) != nullptr);
    CHECK (find (p, 300)->alpha == doctest::Approx (1.0f));
    pick (p, elsewhere());
    REQUIRE (find (p, 300) != nullptr);
    CHECK_FALSE (find (p, 300)->fadingIn);
    for (int i = 0; i < 29; ++i) p.fade();
    CHECK (find (p, 300) != nullptr);
    p.fade();
    CHECK (find (p, 300) == nullptr);
}

TEST_CASE ("peak markers: picked again while fading out, it comes back")
{
    P p;
    Curves c;
    c.change (300, -20.0f);
    pick (p, c);
    p.fade();
    pick (p, elsewhere());
    REQUIRE_FALSE (find (p, 300)->fadingIn);
    pick (p, c);   // elsewhere's bins score 0 in c: bin 300 takes a slot back
    CHECK (find (p, 300)->fadingIn);
    int n300 = 0;
    for (auto& m : p.markers()) n300 += m.bin == 300 ? 1 : 0;
    CHECK (n300 == 1);   // the same marker, not a second one
}

TEST_CASE ("peak markers: a marker glides kGlide of the way to its bin a frame")
{
    P p;
    p.markersForTest().push_back ({ 100, 0.0f, 1.0f, true, 1.0f, false });
    p.glide();
    CHECK (p.markers()[0].displayBin == doctest::Approx (100.0f * P::kGlide));
}

TEST_CASE ("peak markers: clear forgets the markers and the slots' last bins")
{
    P p;
    Curves c;
    c.change (300, -20.0f);
    pick (p, c);
    p.clear();
    CHECK (p.markers().empty());
    c.change (305, -19.0f);   // with no last bin to beat, the best wins at once
    pick (p, c);
    CHECK (marked (p, 305));
}
