#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <optional>
#include <vector>
#include "PnsState.h"

//==============================================================================
// Reference curves (kevin-jenkins/biltroy-bench-backlog#55): up to kMaxSlots
// named curves per TEST tab, kept by the processor so they outlive the editor
// and are saved with the project. One model for every tab: a curve is its
// name, the settings it was taken with, and named series of floats. Each tab
// turns its own measurement into one and draws it back; the store knows
// nothing of what the series mean.
//
// The store is used from the message thread; the lock only covers a host
// that saves or loads the project from another thread.
//==============================================================================
namespace pns::refs
{
enum class Tab { Eq = 0, Compression, AttackRelease, Distortion, Harmonics, Count };
constexpr int kNumTabs = (int) Tab::Count;

// The key a tab's slots are saved under: never change one.
inline const char* tabKey (Tab t)
{
    switch (t)
    {
        case Tab::Eq:            return "EqCurve";
        case Tab::Compression:   return "Compression";
        case Tab::AttackRelease: return "AttackRelease";
        case Tab::Distortion:    return "Distortion";
        case Tab::Harmonics:     return "Harmonics";
        case Tab::Count:         break;
    }
    return "";
}

struct Curve
{
    juce::String name;
    juce::NamedValueSet settings;                            // what it was taken with
    std::map<juce::String, std::vector<float>> series;

    const std::vector<float>* get (const juce::String& key) const
    {
        const auto it = series.find (key);
        return it == series.end() ? nullptr : &it->second;
    }
};

class Store
{
public:
    static constexpr int kMaxSlots   = 4;
    static constexpr int kMaxNameLen = 32;

    int count (Tab t) const
    {
        const juce::ScopedLock sl (m_lock);
        return (int) m_tabs[(size_t) t].size();
    }
    std::vector<Curve> slots (Tab t) const
    {
        const juce::ScopedLock sl (m_lock);
        return m_tabs[(size_t) t];
    }
    std::optional<Curve> slot (Tab t, int i) const
    {
        const juce::ScopedLock sl (m_lock);
        const auto& v = m_tabs[(size_t) t];
        if (i < 0 || i >= (int) v.size()) return std::nullopt;
        return v[(size_t) i];
    }

    // Adds a curve in the next slot; false (and nothing kept) when the tab's
    // slots are full or the curve has no data. An empty name gets the first
    // free "Curve N". Values are made finite (NaN 0, an infinity the largest
    // float of its sign): the saved form refuses any other, and would drop the
    // whole curve on load. A tab marks what it didn't read in a series of its
    // own, never by a value.
    bool add (Tab t, Curve c)
    {
        if (c.series.empty()) return false;
        for (auto& [key, data] : c.series)
            for (auto& v : data)
                if (! std::isfinite (v))
                    v = std::isnan (v) ? 0.0f : std::copysign (std::numeric_limits<float>::max(), v);
        // Encoded once, here, outside the lock: a save copies the text (a
        // 64k L/R EQ curve is about 1.4 MB of it), never re-encodes it.
        Encoded enc;
        for (const auto& [key, data] : c.series) enc[key] = pns::state::encodeFloats (data);
        {
            const juce::ScopedLock sl (m_lock);
            auto& v = m_tabs[(size_t) t];
            if ((int) v.size() >= kMaxSlots) return false;
            c.name = cleanName (c.name);
            if (c.name.isEmpty()) c.name = freeName (v);
            v.push_back (std::move (c));
            m_enc[(size_t) t].push_back (std::move (enc));
            ++m_rev;
        }
        changed();
        return true;
    }
    // ifRev: act only on the slots as they were at that revision (what the
    // user saw when choosing), checked under the lock, so a host load that
    // has swapped them since can't have its slot i cleared or renamed.
    bool remove (Tab t, int i, std::optional<uint32_t> ifRev = std::nullopt)
    {
        {
            const juce::ScopedLock sl (m_lock);
            auto& v = m_tabs[(size_t) t];
            if (i < 0 || i >= (int) v.size() || (ifRev && *ifRev != m_rev.load())) return false;
            v.erase (v.begin() + i);
            m_enc[(size_t) t].erase (m_enc[(size_t) t].begin() + i);
            ++m_rev;
        }
        changed();
        return true;
    }
    // A blank name is refused: a slot always reads as something.
    bool rename (Tab t, int i, const juce::String& name, std::optional<uint32_t> ifRev = std::nullopt)
    {
        const auto n = cleanName (name);
        {
            const juce::ScopedLock sl (m_lock);
            auto& v = m_tabs[(size_t) t];
            if (i < 0 || i >= (int) v.size() || n.isEmpty() || v[(size_t) i].name == n
                || (ifRev && *ifRev != m_rev.load())) return false;
            v[(size_t) i].name = n;
            ++m_rev;
        }
        changed();
        return true;
    }
    // Every slot of one tab, if they're still as they were at ifRev.
    bool removeAll (Tab t, std::optional<uint32_t> ifRev = std::nullopt)
    {
        {
            const juce::ScopedLock sl (m_lock);
            if (m_tabs[(size_t) t].empty() || (ifRev && *ifRev != m_rev.load())) return false;
            m_tabs[(size_t) t].clear();
            m_enc[(size_t) t].clear();
            ++m_rev;
        }
        changed();
        return true;
    }
    void clear()
    {
        {
            const juce::ScopedLock sl (m_lock);
            for (auto& v : m_tabs) v.clear();
            for (auto& v : m_enc) v.clear();
            ++m_rev;
        }
        changed();
    }

    // Bumped on every change: a view redraws when it moves.
    uint32_t revision() const noexcept { return m_rev.load(); }
    // Set by the processor: the host learns the project changed.
    std::function<void()> onChanged;

    //==========================================================================
    // Saved: <References><Tab key=".."><Curve name=".."><Settings ../>
    // <Series key=".." data=".."/></Curve></Tab></References>. A damaged
    // curve (no series, a series that doesn't decode) is left out; the rest
    // load.
    juce::ValueTree toTree() const
    {
        juce::ValueTree root ("References");
        const juce::ScopedLock sl (m_lock);
        // Tabs whose old frozen curve hasn't come in yet (the editor not
        // opened since a version-1 load): it still can, after this save.
        juce::StringArray pending;
        for (int t = 0; t < kNumTabs; ++t)
            if (m_legacy[(size_t) t]) pending.add (tabKey ((Tab) t));
        if (! pending.isEmpty()) root.setProperty ("legacy", pending.joinIntoString (","), nullptr);
        for (int t = 0; t < kNumTabs; ++t)
        {
            if (m_tabs[(size_t) t].empty()) continue;
            juce::ValueTree tab ("Tab");
            tab.setProperty ("key", tabKey ((Tab) t), nullptr);
            for (size_t i = 0; i < m_tabs[(size_t) t].size(); ++i)
            {
                const auto& c = m_tabs[(size_t) t][i];
                juce::ValueTree cv ("Curve");
                cv.setProperty ("name", c.name, nullptr);
                juce::ValueTree st ("Settings");
                for (const auto& s : c.settings) st.setProperty (s.name, s.value, nullptr);
                cv.appendChild (st, nullptr);
                for (const auto& [key, text] : m_enc[(size_t) t][i])
                {
                    juce::ValueTree sv ("Series");
                    sv.setProperty ("key", key, nullptr);
                    sv.setProperty ("data", text, nullptr);   // shared, not copied
                    cv.appendChild (sv, nullptr);
                }
                tab.appendChild (cv, nullptr);
            }
            root.appendChild (tab, nullptr);
        }
        return root;
    }

    // gen: the processor's state generation this load becomes (see
    // allowLegacy).
    void fromTree (const juce::ValueTree& root, int gen = 0)
    {
        std::array<std::vector<Curve>, kNumTabs> tabs;
        std::array<std::vector<Encoded>, kNumTabs> encs;
        std::array<bool, kNumTabs> legacy {};
        const auto pending = juce::StringArray::fromTokens (root["legacy"].toString(), ",", "");
        for (int t = 0; t < kNumTabs; ++t) legacy[(size_t) t] = pending.contains (tabKey ((Tab) t));
        for (const auto& tab : root)
        {
            if (! tab.hasType ("Tab")) continue;
            int t = -1;
            for (int i = 0; i < kNumTabs; ++i)
                if (tab["key"].toString() == tabKey ((Tab) i)) t = i;
            if (t < 0) continue;   // a tab this build doesn't have
            for (const auto& cv : tab)
            {
                if (! cv.hasType ("Curve") || (int) tabs[(size_t) t].size() >= kMaxSlots) continue;
                Curve c;
                Encoded enc;
                c.name = cleanName (cv["name"].toString());
                bool ok = true;
                for (const auto& child : cv)
                {
                    if (child.hasType ("Settings"))
                        for (int p = 0; p < child.getNumProperties(); ++p)
                            c.settings.set (child.getPropertyName (p), child[child.getPropertyName (p)]);
                    else if (child.hasType ("Series"))
                    {
                        std::vector<float> data;
                        const auto key = child["key"].toString();
                        const auto text = child["data"].toString();
                        ok = ok && key.isNotEmpty() && pns::state::decodeFloats (text, data);
                        if (ok) { c.series[key] = std::move (data); enc[key] = text; }
                    }
                }
                if (! ok || c.series.empty()) continue;
                if (c.name.isEmpty()) c.name = freeName (tabs[(size_t) t]);
                tabs[(size_t) t].push_back (std::move (c));
                encs[(size_t) t].push_back (std::move (enc));
            }
        }
        {
            const juce::ScopedLock sl (m_lock);
            m_tabs = std::move (tabs);
            m_enc  = std::move (encs);
            m_legacy = legacy;
            m_legacyGen = gen;
            ++m_rev;   // a load is not an edit (no onChanged): the host already has this state
        }
    }

    //==========================================================================
    // A project saved before the store (state version 1) kept one frozen
    // curve per tab in the editor's tree. Loading one allows each tab to bring
    // that curve into its first slot, once, when the editor next loads it;
    // until then the permission is saved with the store (fromTree reads it
    // back), so a project saved without the editor opened keeps its curves.
    //
    // The permission belongs to one load, its state generation `gen`: the
    // editor says which load it is applying (beginApply), and only that one
    // may take or close it. A load landing while the editor applies the one
    // before keeps its permission, and never gets the earlier tree's curve.
    void allowLegacy (int gen)
    {
        const juce::ScopedLock sl (m_lock);
        m_legacy.fill (true);
        m_legacyGen = gen;
    }
    void beginApply (int gen)
    {
        const juce::ScopedLock sl (m_lock);
        m_applyGen = gen;
    }
    bool takeLegacy (Tab t)
    {
        const juce::ScopedLock sl (m_lock);
        if (m_applyGen != m_legacyGen) return false;
        const bool was = m_legacy[(size_t) t];
        m_legacy[(size_t) t] = false;
        return was;
    }
    // The editor has loaded every tab of load `gen`: whatever wasn't taken
    // had nothing to bring in, and the permission goes.
    void closeLegacy (int gen)
    {
        const juce::ScopedLock sl (m_lock);
        if (gen == m_legacyGen) m_legacy.fill (false);
    }

    static juce::String cleanName (const juce::String& s)
    {
        return s.removeCharacters ("\r\n\t").trim().substring (0, kMaxNameLen).trim();
    }

private:
    static juce::String freeName (const std::vector<Curve>& v)
    {
        for (int n = 1;; ++n)
        {
            const auto name = "Curve " + juce::String (n);
            bool used = false;
            for (const auto& c : v) used = used || c.name == name;
            if (! used) return name;
        }
    }
    void changed()   // after an edit, outside the lock (the revision moved under it)
    {
        if (onChanged) onChanged();
    }

    using Encoded = std::map<juce::String, juce::String>;   // a curve's series as saved

    juce::CriticalSection m_lock;
    std::array<std::vector<Curve>, kNumTabs> m_tabs;
    std::array<std::vector<Encoded>, kNumTabs> m_enc;   // m_tabs' series, encoded: slot for slot
    std::array<bool, kNumTabs> m_legacy {};
    int m_legacyGen = -1, m_applyGen = 0;   // the load m_legacy belongs to; the load the editor applies
    std::atomic<uint32_t> m_rev { 0 };
};
} // namespace pns::refs
