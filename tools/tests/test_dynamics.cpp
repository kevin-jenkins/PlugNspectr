// Dynamics transfer curve: feed a known static compressor (threshold -20, 2:1)
// at swept input levels and assert the measured output level per input bin.
#include "doctest.h"
#include "helpers.h"
#include "PluginProcessor.h"

#include <vector>

using P = PlugNspectrPostProcessor;

TEST_CASE ("Dynamics: 2:1 compressor (T=-20) transfer points")
{
    constexpr int blk = pnst::kBlk;
    const double  PI  = 3.14159265358979323846;
    auto compOut = [] (double L) { return L <= -20.0 ? L : -20.0 + (L + 20.0) / 2.0; };

    P proc;
    proc.prepareToPlay (pnst::kSR, blk);
    proc.resetDynamics();

    std::vector<float> pre ((size_t) blk), post ((size_t) blk);
    double phase = 0.0;
    const double pinc = 2.0 * PI * 1000.0 / pnst::kSR;

    for (int step = 0; step < 2400; ++step)
    {
        const double L = -55.0 + (step % 520) * 0.1;     // sweep -55..-3 dB, repeating
        if (L > -2.0) continue;
        const double amp  = std::pow (10.0, L / 20.0) * std::sqrt (2.0);  // sine peak for RMS=L
        const double gain = std::pow (10.0, (compOut (L) - L) / 20.0);
        for (int i = 0; i < blk; ++i)
        {
            phase += pinc; if (phase > 2.0 * PI) phase -= 2.0 * PI;
            const float s = (float) (amp * std::sin (phase));
            pre[(size_t) i]  = s;
            post[(size_t) i] = (float) (s * gain);
        }
        proc.injectDynamicsBlock (pre.data(), post.data(), blk);
    }

    P::DynResult d;
    proc.getDynamics (d);
    auto at = [&] (double L)
    {
        const int b = (int) std::lround ((L - P::kDynMinDb) / P::kDynBinW);
        REQUIRE (b >= 0);
        REQUIRE (b < P::kDynBins);
        REQUIRE (d.valid[(size_t) b]);
        return d.outDb[(size_t) b];
    };

    INFO ("out@-40=" << at (-40) << " out@-20=" << at (-20)
                     << " out@-10=" << at (-10) << " out@-4=" << at (-4));
    CHECK (std::abs (at (-40) - (-40.0f)) < 0.7f);   // below knee → 1:1
    CHECK (std::abs (at (-20) - (-20.0f)) < 0.7f);   // at knee
    CHECK (std::abs (at (-10) - (-15.0f)) < 0.7f);   // 10 dB over → 5 dB out → -15
    CHECK (std::abs (at (-4)  - (-12.0f)) < 0.7f);   // 16 dB over → 8 dB out → -12
}

// The ramp can reach -100 dBFS and come back down (kevin-jenkins/biltroy-
// bench-backlog#69). Post keeps the rising and falling halves apart, so a gate
// or expander with hysteresis shows both of its thresholds.
namespace
{
// A tone ramping between lowDb and highDb (RMS), `seconds` each way, `cycles`
// times, through `plugin` (input level dB, sample -> output sample), into the
// engine. Back down after each rise when `back`, else jump back to lowDb.
template <typename Plugin>
void rampThrough (P& proc, double lowDb, double highDb, double seconds, int cycles, bool back, Plugin&& plugin)
{
    const double PI = 3.14159265358979323846;
    const int half = (int) (seconds * pnst::kSR), cycle = back ? 2 * half : half;
    std::vector<float> pre ((size_t) pnst::kBlk), post ((size_t) pnst::kBlk);
    double phase = 0.0;
    const double inc = 2.0 * PI * 1000.0 / pnst::kSR;
    int k = 0;
    for (int64_t i = 0; i < (int64_t) cycle * cycles; ++i)
    {
        const int pos = (int) (i % cycle);
        const double t = pos < half ? (double) pos / half : 1.0 - (double) (pos - half) / half;
        const double L = lowDb + (highDb - lowDb) * t;
        phase += inc; if (phase > 2.0 * PI) phase -= 2.0 * PI;
        const float s = (float) (std::pow (10.0, L / 20.0) * std::sqrt (2.0) * std::sin (phase));
        pre[(size_t) k] = s;
        post[(size_t) k] = plugin (L, s);
        if (++k == pnst::kBlk) { proc.injectDynamicsBlock (pre.data(), post.data(), k); k = 0; }
    }
}

// The output level at input level L on one curve (NaN if the bin is empty).
float outAt (const P::TransferResult& r, P::TransferCurve c, double L)
{
    const int b = (int) std::lround ((L - P::kTransferMinDb) / P::kTransferBinW);
    return r.valid[c][(size_t) b] ? r.outDb[c][(size_t) b] : std::nanf ("");
}

// Where a curve's gain crosses -20 dB, searching up from lowDb.
double opensAt (const P::TransferResult& r, P::TransferCurve c, double lowDb)
{
    for (double L = lowDb; L <= 0.0; L += P::kTransferBinW)
        if (outAt (r, c, L) - L > -20.0) return L;
    return 1.0;
}
} // namespace

TEST_CASE ("Compression: a gate with hysteresis shows two thresholds, down to -100 dBFS")
{
    // Opens above -40 dBFS, closes below -50; 40 dB down while closed.
    bool open = false;
    auto gate = [&] (double L, float s)
    {
        if (! open && L > -40.0) open = true;
        if (open && L < -50.0)   open = false;
        return open ? s : s * 0.01f;
    };
    P proc;
    proc.prepareToPlay (pnst::kSR, pnst::kBlk);
    rampThrough (proc, -100.0, 0.0, 4.0, 3, true, gate);

    P::TransferResult r;
    proc.getTransfer (r);
    const double up = opensAt (r, P::Rising, -95.0), down = opensAt (r, P::Falling, -95.0);
    INFO ("opens at " << up << " dBFS rising, closes at " << down << " falling");
    CHECK (up   == doctest::Approx (-40.0).epsilon (0.03));
    CHECK (down == doctest::Approx (-50.0).epsilon (0.03));
    CHECK (outAt (r, P::Rising,  -45.0) == doctest::Approx (-85.0).epsilon (0.02));
    CHECK (outAt (r, P::Falling, -45.0) == doctest::Approx (-45.0).epsilon (0.02));
    // The whole range, to -100 dBFS.
    CHECK (outAt (r, P::Rising,  -95.0) == doctest::Approx (-135.0).epsilon (0.02));
    CHECK (outAt (r, P::Falling, -95.0) == doctest::Approx (-135.0).epsilon (0.02));
}

TEST_CASE ("Compression: today's ramp, which only rises, leaves the falling curve empty")
{
    auto comp = [] (double L, float s)
    {
        const double out = L <= -20.0 ? L : -20.0 + (L + 20.0) / 2.0;
        return (float) (s * std::pow (10.0, (out - L) / 20.0));
    };
    P proc;
    proc.prepareToPlay (pnst::kSR, pnst::kBlk);
    rampThrough (proc, -60.0, 0.0, 6.0, 3, false, comp);

    P::TransferResult r;
    proc.getTransfer (r);
    int falling = 0, rising = 0;
    for (int b = 0; b < P::kTransferBins; ++b)
    {
        falling += r.valid[P::Falling][(size_t) b] ? 1 : 0;
        rising  += r.valid[P::Rising] [(size_t) b] ? 1 : 0;
    }
    CHECK (falling == 0);
    CHECK (rising > 100);
    CHECK (outAt (r, P::Rising, -10.0) == doctest::Approx (-15.0).epsilon (0.02));
}

TEST_CASE ("Compression: the curve Dynamics draws is the same as before, -60 to 0 dBFS")
{
    P proc;
    proc.prepareToPlay (pnst::kSR, pnst::kBlk);
    rampThrough (proc, -80.0, 0.0, 4.0, 2, true, [] (double, float s) { return s * 0.5f; });
    P::DynResult d;
    proc.getDynamics (d);
    P::TransferResult r;
    proc.getTransfer (r);
    CHECK (P::kDynMinDb == -60.0f);
    CHECK (P::kDynBins == 121);
    for (int b = 0; b < P::kDynBins; ++b)
    {
        const int t = b + (int) std::lround ((P::kDynMinDb - P::kTransferMinDb) / P::kTransferBinW);
        CHECK (d.valid[(size_t) b] == r.valid[P::AllWindows][(size_t) t]);
        if (d.valid[(size_t) b]) CHECK (d.outDb[(size_t) b] == r.outDb[P::AllWindows][(size_t) t]);
    }
}
