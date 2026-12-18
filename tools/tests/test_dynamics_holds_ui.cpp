// Dynamics in a host that doesn't always run Pre before Post, through gaps
// in the music, and when the music gets louder after the scale is set.

#include "doctest.h"
#include "helpers.h"
#include "Post/PostProcessor.h"
#include "Views/DynamicsView.h"

#include <cmath>
#include <memory>
#include <vector>

namespace
{
using P = PostProcessor;

// Plucked notes, every 0.43 s, through a compressor (3 ms attack, 4 s
// release, 3.5:1 over -19.1 dBFS) and 67 samples of delay, into a Dynamics
// view drained at about 60 Hz. One Post block in `missOneIn` runs before
// Pre has written its own (0: never); `gapMs` of silence end each period.
struct Plucks
{
    std::unique_ptr<P> p = std::make_unique<P>();
    std::unique_ptr<DynamicsView> v;
    static constexpr int kBlk = 256, kDelay = 67;
    std::vector<float> line = std::vector<float> (kDelay, 0.0f);
    int lineAt = 0;
    double gain = 1.0;
    uint64_t pos = 0;
    juce::Random noise { 7 }, miss { 11 };

    Plucks()
    {
        p->setRateAndBufferSizeDetails (scopetest::kSR, kBlk);
        p->prepareToPlay (scopetest::kSR, kBlk);
        p->setTestPreActive (true);
        v = std::make_unique<DynamicsView> (*p);
        v->setSize (1000, 600);
        v->setVisible (true);
        v->setLagSamples (kDelay, true);
    }

    void play (double seconds, int missOneIn, double gapMs)
    {
        const double sr = scopetest::kSR, pi = juce::MathConstants<double>::pi;
        const double aA = std::exp (-1.0 / (3.0e-3 * sr)), aR = std::exp (-1.0 / (4.0 * sr));
        const double thr = std::pow (10.0, -19.1 / 20.0), ratio = 3.5;
        const int blocks = (int) (seconds * sr / kBlk);
        for (int b = 0; b < blocks; ++b)
        {
            juce::AudioBuffer<float> pre (2, kBlk), post (2, kBlk);
            for (int i = 0; i < kBlk; ++i)
            {
                const double t  = ((double) (pos + (uint64_t) (b * kBlk + i))) / sr;
                const double ph = std::fmod (t, 0.43);
                const double a  = (0.43 - ph) * 1000.0 < gapMs ? 0.0 : 0.5 * std::exp (-ph / 0.12) + 0.02;
                const float  x  = (float) (a * (std::sin (2 * pi * 196.0 * t) + 0.5 * std::sin (2 * pi * 392.0 * t + 1.0)
                                                + (ph < 0.004 ? 0.6 * (noise.nextFloat() * 2 - 1) : 0.0)));
                const double lvl = std::abs (x);
                const double target = lvl > thr ? std::pow (lvl / thr, 1.0 / ratio - 1.0) : 1.0;
                gain = target < gain ? aA * gain + (1 - aA) * target : aR * gain + (1 - aR) * target;
                const float y = line[(size_t) lineAt];
                line[(size_t) lineAt] = (float) (x * gain);
                lineAt = (lineAt + 1) % kDelay;
                for (int c = 0; c < 2; ++c) { pre.setSample (c, i, x); post.setSample (c, i, y); }
            }
            if (missOneIn > 0 && miss.nextInt (missOneIn) == 0)
            {
                p->setTestPreActive (false);   // Post's block, with no new one from Pre
                juce::MidiBuffer m;
                p->processBlock (post, m);
                p->setTestPreActive (true);
            }
            else
                p->injectProgramBlock (pre, post);
            if ((b + 1) % 3 == 0) drain();
        }
        pos += (uint64_t) (blocks * kBlk);
    }

    void drain()
    {
        CaptureChunk cap;
        const uint64_t before = capPos;
        cap.n = p->readCaptureSince (capPos, cap.pre, cap.post);
        cap.elapsed = capPos - before;
        cap.endPos = capPos;
        if (cap.n > 0) v->update (cap);
    }
    uint64_t capPos = 0;

    std::vector<double> lane() const
    {
        std::vector<double> out;
        const auto t = v->exportTable();
        for (const auto& c : t.columns)
            if (c.name == "Turned down (dB)")
                for (double x : c.values) if (std::isfinite (x)) out.push_back (x);
        return out;
    }
};

double highest (const std::vector<double>& v)
{
    double m = -100.0;
    for (double x : v) m = std::max (m, x);
    return m;
}
} // namespace

TEST_CASE ("Dynamics: a Post block the host ran before Pre's doesn't read as the plugin letting go")
{
    Plucks paired, missing;
    paired.play (8.0, 0, 0.0);
    missing.play (8.0, 8, 0.0);
    const auto lane = missing.lane();
    REQUIRE (lane.size() == 90);
    CHECK (highest (paired.lane()) < -1.0);
    CHECK (highest (lane) < -1.0);
    CHECK (std::abs (missing.v->avgGrForTest() - paired.v->avgGrForTest()) < 0.3f);
}

TEST_CASE ("Dynamics: half of Post's blocks without Pre still read the cut")
{
    Plucks paired, missing;
    paired.play (8.0, 0, 0.0);
    missing.play (8.0, 2, 0.0);
    CHECK (highest (missing.lane()) < -1.0);
    CHECK (std::abs (missing.v->avgGrForTest() - paired.v->avgGrForTest()) < 0.3f);
}

TEST_CASE ("Dynamics: a short silence in Pre keeps the cut, a long one reads 0")
{
    Plucks gaps;
    gaps.play (8.0, 0, 100.0);   // 100 ms of digital silence before each note
    CHECK (highest (gaps.lane()) < -1.0);

    Plucks stops;
    stops.play (4.0, 0, 0.0);
    CHECK (stops.v->cutNowForTest() < -3.0f);
    // The music stops: Pre and Post silent for 2 s.
    for (int b = 0; b < (int) (2.0 * scopetest::kSR / Plucks::kBlk); ++b)
    {
        juce::AudioBuffer<float> silent (2, Plucks::kBlk);
        silent.clear();
        juce::AudioBuffer<float> post (silent);
        stops.p->injectProgramBlock (silent, post);
        if ((b + 1) % 3 == 0) stops.drain();
    }
    CHECK (stops.v->cutNowForTest() == 0.0f);
    CHECK (stops.lane().back() == 0.0);
}

TEST_CASE ("Dynamics: Pre that stops arriving altogether reads as no cut, not held")
{
    Plucks gone;
    gone.play (4.0, 0, 0.0);
    gone.play (1.2, 1, 0.0);   // every Post block without Pre
    CHECK (gone.v->cutNowForTest() == 0.0f);
}

TEST_CASE ("Dynamics: music louder than the scale was set for widens it at once, and the edges say so")
{
    auto p = std::make_unique<P>();
    p->setRateAndBufferSizeDetails (scopetest::kSR, 512);
    p->prepareToPlay (scopetest::kSR, 512);
    p->setTestPreActive (true);
    auto v = std::make_unique<DynamicsView> (*p);
    v->setSize (1000, 600);
    v->setVisible (true);
    v->setLagSamples (0, true);
    uint64_t capPos = 0;
    auto playAt = [&] (float amp, double seconds)
    {
        for (int b = 0; b < (int) (seconds * scopetest::kSR / 512); ++b)
        {
            juce::AudioBuffer<float> pre (2, 512), post (2, 512);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < 512; ++i)
                    pre.setSample (c, i, amp * (float) std::sin (0.05 * (b * 512 + i)));
            post.makeCopyOf (pre);
            p->injectProgramBlock (pre, post);
            CaptureChunk cap;
            const uint64_t before = capPos;
            cap.n = p->readCaptureSince (capPos, cap.pre, cap.post);
            cap.elapsed = capPos - before;
            cap.endPos = capPos;
            if (cap.n > 0) v->update (cap);
        }
    };
    playAt (0.05f, 3.0);                     // a quiet start sets the scale
    const float quietScale = v->waveScaleForTest();
    CHECK (quietScale > 8.0f);
    playAt (0.2f, 2.0);                      // then 12 dB louder
    CHECK (0.2f * v->waveScaleForTest() <= 1.0f);
    CHECK (v->waveScaleForTest() < quietScale);
    const float edgeDb = 20.0f * std::log10 (1.0f / v->waveScaleForTest());
    CHECK (v->edgeLabel() == juce::String (juce::roundToInt (edgeDb)) + " dB");
    CHECK (edgeDb >= 20.0f * std::log10 (0.2f) - 0.01f);   // the top is at or above the loud part's peak
}

TEST_CASE ("Dynamics: a hit just after digital silence is measured, a stretch of Pre missing is not")
{
    // One 30 ms window: 25 ms of zeros, then 5 ms of a hit turned down 6 dB.
    std::vector<float> pre (1440, 0.0f), post (1440, 0.0f);
    for (int i = 1200; i < 1440; ++i)
    {
        pre[(size_t) i]  = 0.5f * (float) std::sin (0.2 * i);
        post[(size_t) i] = 0.5f * pre[(size_t) i];
    }
    const auto hit = scope::analysis::gainReduction (pre.data(), post.data(), 1440, 1440);
    CHECK (hit.audible);
    CHECK (hit.minDb == doctest::Approx (-6.02f).epsilon (0.01));

    // Post a sample early (the lag a sample off): still silence, still measured.
    std::vector<float> early (post.begin() + 1, post.end());
    early.push_back (0.0f);
    CHECK (scope::analysis::gainReduction (pre.data(), early.data(), 1440, 1440).audible);

    // The same, but Post plays through the zeros: Pre was missing there.
    for (int i = 0; i < 1200; ++i) post[(size_t) i] = 0.25f * (float) std::sin (0.2 * i);
    CHECK_FALSE (scope::analysis::gainReduction (pre.data(), post.data(), 1440, 1440).audible);
}
