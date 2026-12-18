/*
  ==============================================================================
    PnsPeakMarkers.h
    The Tone tab's fluctuation markers: where the plugin changes the sound
    most, from the long-term averages, and how the markers move and fade.

    A bin's score is |Post - Pre| in dB, each clamped to kNoiseFloorDb so a
    floor value can't inflate the gap; bins with both sides under the floor
    are skipped. Five slots:
      0     the best bin up to kLowCeilHz with kLowMinDb or more, picked on
            its own and not spaced against the others;
      1     a boost: the best bin where Pre is under kBoostPreMaxDb and Post
            over kBoostPostMinDb, kBoostMinDb or more apart (the plugin adds
            content there);
      2..4  the best bins from kLowCeilHz up with kHighMinDb or more,
            kMinSpacing apart from each other and from slot 1.
    So a plugin that changes nothing gets no markers (#158).
    Each slot keeps its last bin, even with nothing new picked, while that
    bin still qualifies for the slot: its change at kHoldShare of the slot's
    minimum or more (a marker doesn't blink at the threshold), and for the
    boost, still a boost. A new bin takes the slot only by scoring
    kScoreHysteresis times more. Then of any two slots closer than
    kMinSpacing the weaker is dropped. The upper slots hold as one set, as
    a bin moves between them when others rise and fall: a new bin joins
    when there's room and nothing marked is beside it, and otherwise only by
    beating what it would push out. Spacing is measured where the caller
    places the bins (on screen today, so which bins are marked depends on
    the window's width).

    A marker glides to its new bin (kGlide a frame), fades in over 0.5 s
    and out over 1 s, and is dropped once faded out.
  ==============================================================================
*/

#pragma once
#include <JuceHeader.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <utility>
#include <vector>

namespace pns
{

template <int Bins>
class PeakMarkers
{
public:
    using Spectrum = std::array<float, (size_t) Bins>;
    static constexpr int   kCount = 5;
    static constexpr int   kHighSlots = kCount - 2;
    static constexpr float kNoiseFloorDb = -85.0f;
    static constexpr float kLowCeilHz = 200.0f, kLowMinDb = 2.0f;
    static constexpr float kHighMinDb = 1.0f;   // a change the upper slots mark (#158)
    static constexpr float kBoostPreMaxDb = -80.0f, kBoostPostMinDb = -75.0f, kBoostMinDb = 8.0f;
    static constexpr float kScoreHysteresis = 1.20f;
    static constexpr float kHoldShare = 0.8f;            // of a slot's minimum, to keep a marked bin
    static constexpr float kMinSpacing = 80.0f;          // in the caller's placement (px)
    static constexpr float kFadeInRate = 1.0f / 15.0f;   // 0.5 s at 30 fps
    static constexpr float kFadeOutRate = 1.0f / 30.0f;  // 1 s at 30 fps
    static constexpr float kGlide = 0.05f;               // about 2 s to a new bin

    struct Marker
    {
        int   bin;         // where it is going
        float displayBin;  // where it is drawn, gliding to bin
        float alpha;
        bool  fadingIn;
        float score;       // its |Post - Pre| when picked
        bool  isBoost;     // Post has content where Pre dropped out
    };

    const std::vector<Marker>& markers() const noexcept { return m_markers; }
    std::vector<Marker>& markersForTest() noexcept { return m_markers; }

    void clear()
    {
        m_markers.clear();
        m_top.fill (-1);
    }

    // Pick the slots from the averages, binHz apart, between loHz and hiHz.
    // placeOf(bin) places a bin for spacing; it must rise with the bin.
    // A new bin width (a new sample rate) starts over: a held bin would now
    // be another frequency, maybe off the plot.
    template <typename PlaceOf>
    void pick (const Spectrum& avgPre, const Spectrum& avgPost, float binHz, float loHz, float hiHz, PlaceOf&& placeOf)
    {
        if (binHz != m_binHz) { clear(); m_binHz = binHz; }
        const auto ranked = rank (avgPre, avgPost, binHz, loHz, hiHz);
        Slots s;
        pickLow (ranked, binHz, s, placeOf);
        pickBoost (ranked, avgPre, avgPost, s, placeOf);
        pickHigh (ranked, binHz, hiHz, s, placeOf);
        keepUnlessBeaten (avgPre, avgPost, s, placeOf);
        dropCrowded (s);
        apply (s);
    }

    void glide()
    {
        for (auto& mk : m_markers)
            mk.displayBin += ((float) mk.bin - mk.displayBin) * kGlide;
    }

    void fade()
    {
        for (auto& mk : m_markers)
            mk.alpha = juce::jlimit (0.0f, 1.0f, mk.alpha + (mk.fadingIn ? kFadeInRate : -kFadeOutRate));
        m_markers.erase (std::remove_if (m_markers.begin(), m_markers.end(),
                                         [] (const Marker& mk) { return ! mk.fadingIn && mk.alpha <= 0.0f; }),
                         m_markers.end());
    }

private:
    using Scored = std::pair<float, int>;   // score, bin; best first
    struct Slots
    {
        std::array<int,   kCount> bin   { -1, -1, -1, -1, -1 };
        std::array<float, kCount> score { 0, 0, 0, 0, 0 };
        std::array<float, kCount> place { 0, 0, 0, 0, 0 };
    };

    std::vector<Marker>     m_markers;
    std::array<int, kCount> m_top { -1, -1, -1, -1, -1 };   // the slots' bins at the last pick
    float                   m_binHz = 0.0f;                  // the bin width they were picked at

    // The least change slot i marks.
    static constexpr float minScore (int slot)
    {
        return slot == 0 ? kLowMinDb : slot == 1 ? kBoostMinDb : kHighMinDb;
    }

    // A slot's last bin, still worth holding there.
    static bool stillQualifies (int slot, const Spectrum& avgPre, const Spectrum& avgPost, int k)
    {
        if (score (avgPre, avgPost, k) < kHoldShare * minScore (slot)) return false;
        return slot != 1 || isBoost (avgPre, avgPost, k);
    }

    static bool isBoost (const Spectrum& avgPre, const Spectrum& avgPost, int k)
    {
        return magToDb (avgPre[(size_t) k]) < kBoostPreMaxDb && magToDb (avgPost[(size_t) k]) > kBoostPostMinDb;
    }

    static float magToDb (float mag) { return 20.0f * std::log10 (juce::jmax (mag, 1.0e-6f)); }

    static float score (const Spectrum& avgPre, const Spectrum& avgPost, int k)
    {
        const float postDb = juce::jmax (magToDb (avgPost[(size_t) k]), kNoiseFloorDb);
        const float preDb  = juce::jmax (magToDb (avgPre [(size_t) k]), kNoiseFloorDb);
        return std::abs (postDb - preDb);
    }

    static std::vector<Scored> rank (const Spectrum& avgPre, const Spectrum& avgPost, float binHz, float loHz, float hiHz)
    {
        std::vector<Scored> ranked;
        ranked.reserve ((size_t) Bins);
        for (int k = 1; k < Bins; ++k)
        {
            const float freq = (float) k * binHz;
            if (freq < loHz || freq > hiHz) continue;
            if (magToDb (avgPost[(size_t) k]) < kNoiseFloorDb && magToDb (avgPre[(size_t) k]) < kNoiseFloorDb) continue;
            ranked.push_back ({ score (avgPre, avgPost, k), k });
        }
        std::sort (ranked.begin(), ranked.end(), [] (const Scored& a, const Scored& b) { return a.first > b.first; });
        return ranked;
    }

    template <typename PlaceOf>
    static void pickLow (const std::vector<Scored>& ranked, float binHz, Slots& s, PlaceOf& placeOf)
    {
        for (auto& [sc, k] : ranked)
        {
            if (sc < kLowMinDb) break;
            if ((float) k * binHz <= kLowCeilHz) { set (s, 0, k, sc, placeOf (k)); return; }
        }
    }

    template <typename PlaceOf>
    static void pickBoost (const std::vector<Scored>& ranked, const Spectrum& avgPre, const Spectrum& avgPost,
                           Slots& s, PlaceOf& placeOf)
    {
        for (auto& [sc, k] : ranked)
        {
            if (sc < kBoostMinDb) break;
            if (isBoost (avgPre, avgPost, k))
            {
                set (s, 1, k, sc, placeOf (k));
                return;
            }
        }
    }

    template <typename PlaceOf>
    static void pickHigh (const std::vector<Scored>& ranked, float binHz, float hiHz, Slots& s, PlaceOf& placeOf)
    {
        const float boostPlace = s.bin[1] >= 0 ? s.place[1] : -1.0e9f;
        int picked = 0;
        for (auto& [sc, k] : ranked)
        {
            if (picked >= kHighSlots || sc < kHighMinDb) break;
            const float freq = (float) k * binHz;
            if (freq < kLowCeilHz || freq > hiHz) continue;
            const float x = placeOf (k);
            bool tooClose = std::abs (x - boostPlace) < kMinSpacing;
            for (int i = 0; ! tooClose && i < picked; ++i)
                tooClose = std::abs (x - s.place[(size_t) (2 + i)]) < kMinSpacing;
            if (! tooClose) set (s, 2 + picked++, k, sc, x);
        }
    }

    // A slot's last bin stays while it still qualifies, unless a new bin
    // scores kScoreHysteresis times more. The low and boost slots by slot;
    // the upper slots as one set, since a bin moves between them as others
    // rise and fall.
    template <typename PlaceOf>
    void keepUnlessBeaten (const Spectrum& avgPre, const Spectrum& avgPost, Slots& s, PlaceOf& placeOf) const
    {
        for (int i = 0; i < 2; ++i)
            keepSingle (i, avgPre, avgPost, s, placeOf);
        keepHigh (avgPre, avgPost, s, placeOf);
    }

    template <typename PlaceOf>
    void keepSingle (int i, const Spectrum& avgPre, const Spectrum& avgPost, Slots& s, PlaceOf& placeOf) const
    {
        const int old = m_top[(size_t) i];
        if (old < 0 || s.bin[(size_t) i] == old || ! stillQualifies (i, avgPre, avgPost, old)) return;
        const float oldSc = score (avgPre, avgPost, old);
        if (s.bin[(size_t) i] < 0 || s.score[(size_t) i] < oldSc * kScoreHysteresis)
            set (s, i, old, oldSc, placeOf (old));
    }

    struct Placed { float score; int bin; float place; };

    // The upper slots: their last bins that still qualify, then each new
    // pick, best first, in a free slot or over what it beats. A bin the low
    // or boost slot holds is marked there, not here too.
    template <typename PlaceOf>
    void keepHigh (const Spectrum& avgPre, const Spectrum& avgPost, Slots& s, PlaceOf& placeOf) const
    {
        std::vector<Placed> high;
        for (int i = 2; i < kCount; ++i)
        {
            const int old = m_top[(size_t) i];
            if (old >= 0 && old != s.bin[0] && old != s.bin[1] && stillQualifies (i, avgPre, avgPost, old))
                high.push_back ({ score (avgPre, avgPost, old), old, placeOf (old) });
        }
        for (int i = 2; i < kCount; ++i)
            if (s.bin[(size_t) i] >= 0 && s.bin[(size_t) i] != s.bin[0] && s.bin[(size_t) i] != s.bin[1])
                admit (high, { s.score[(size_t) i], s.bin[(size_t) i], s.place[(size_t) i] });
        std::sort (high.begin(), high.end(), [] (const Placed& a, const Placed& b) { return a.score > b.score; });
        for (int i = 0; i < kHighSlots; ++i)
        {
            if (i < (int) high.size()) set (s, 2 + i, high[(size_t) i].bin, high[(size_t) i].score, high[(size_t) i].place);
            else s.bin[(size_t) (2 + i)] = -1;
        }
    }

    // A new pick joins the upper set if it's new and has room; next to a
    // marked bin, or with the set full, only by beating what it would push out.
    static void admit (std::vector<Placed>& high, const Placed& f)
    {
        auto same = [&] (const Placed& h) { return h.bin == f.bin; };
        if (std::any_of (high.begin(), high.end(), same)) return;
        auto crowds = [&] (const Placed& h) { return std::abs (h.place - f.place) < kMinSpacing; };
        if (std::any_of (high.begin(), high.end(), crowds))
        {
            const bool beatsAll = std::all_of (high.begin(), high.end(), [&] (const Placed& h)
                                               { return ! crowds (h) || f.score >= h.score * kScoreHysteresis; });
            if (! beatsAll) return;
            high.erase (std::remove_if (high.begin(), high.end(), crowds), high.end());
        }
        if ((int) high.size() < kHighSlots) { high.push_back (f); return; }
        auto weakest = std::min_element (high.begin(), high.end(), [] (const Placed& a, const Placed& b) { return a.score < b.score; });
        if (f.score >= weakest->score * kScoreHysteresis) *weakest = f;
    }

    static void dropCrowded (Slots& s)
    {
        for (int i = 0; i < kCount; ++i)
        {
            if (s.bin[(size_t) i] < 0) continue;
            for (int j = i + 1; j < kCount; ++j)
            {
                if (s.bin[(size_t) j] < 0) continue;
                if (std::abs (s.place[(size_t) i] - s.place[(size_t) j]) < kMinSpacing)
                {
                    if (s.score[(size_t) i] >= s.score[(size_t) j]) s.bin[(size_t) j] = -1;
                    else { s.bin[(size_t) i] = -1; break; }
                }
            }
        }
    }

    // Markers no longer picked fade out; new ones fade in; one picked again
    // stops any fade-out under way, or a current marker vanishes for 5 s.
    void apply (const Slots& s)
    {
        const std::set<int> picked (s.bin.begin(), s.bin.end());
        for (auto& mk : m_markers)
            if (mk.fadingIn && picked.find (mk.bin) == picked.end())
                mk.fadingIn = false;
        std::set<int> shown;
        for (auto& mk : m_markers) shown.insert (mk.bin);
        for (int i = 0; i < kCount; ++i)
        {
            const int  b       = s.bin[(size_t) i];
            const bool isBoost = (i == 1 && b >= 0);
            if (b < 0) continue;
            if (shown.find (b) == shown.end())
                m_markers.push_back ({ b, (float) b, 0.0f, true, s.score[(size_t) i], isBoost });
            else
                for (auto& mk : m_markers)
                    if (mk.bin == b) { mk.score = s.score[(size_t) i]; mk.isBoost = isBoost; mk.fadingIn = true; break; }
        }
        m_top = s.bin;
    }

    static void set (Slots& s, int i, int bin, float sc, float where)
    {
        s.bin[(size_t) i] = bin; s.score[(size_t) i] = sc; s.place[(size_t) i] = where;
    }
};

} // namespace pns
