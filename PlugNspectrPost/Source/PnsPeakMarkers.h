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
      2..4  the best bins from kLowCeilHz up, kMinSpacing apart from each
            other and from slot 1.
    Slots 2..4 have no minimum score: some bin is always marked there.
    Each slot keeps its last bin unless the new one scores kScoreHysteresis
    times more; then of any two slots closer than kMinSpacing the weaker is
    dropped. Spacing is measured where the caller places the bins (on screen
    today, so which bins are marked depends on the window's width).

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
    static constexpr float kBoostPreMaxDb = -80.0f, kBoostPostMinDb = -75.0f, kBoostMinDb = 8.0f;
    static constexpr float kScoreHysteresis = 1.20f;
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
    template <typename PlaceOf>
    void pick (const Spectrum& avgPre, const Spectrum& avgPost, float binHz, float loHz, float hiHz, PlaceOf&& placeOf)
    {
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
            if (magToDb (avgPre[(size_t) k]) < kBoostPreMaxDb && magToDb (avgPost[(size_t) k]) > kBoostPostMinDb)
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
            if (picked >= kHighSlots) break;
            const float freq = (float) k * binHz;
            if (freq < kLowCeilHz || freq > hiHz) continue;
            const float x = placeOf (k);
            bool tooClose = std::abs (x - boostPlace) < kMinSpacing;
            for (int i = 0; ! tooClose && i < picked; ++i)
                tooClose = std::abs (x - s.place[(size_t) (2 + i)]) < kMinSpacing;
            if (! tooClose) set (s, 2 + picked++, k, sc, x);
        }
    }

    template <typename PlaceOf>
    void keepUnlessBeaten (const Spectrum& avgPre, const Spectrum& avgPost, Slots& s, PlaceOf& placeOf) const
    {
        for (int i = 0; i < kCount; ++i)
        {
            const int old = m_top[(size_t) i];
            if (s.bin[(size_t) i] < 0 || old < 0 || s.bin[(size_t) i] == old) continue;
            const float oldSc = score (avgPre, avgPost, old);
            if (s.score[(size_t) i] < oldSc * kScoreHysteresis)
                set (s, i, old, oldSc, placeOf (old));
        }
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
