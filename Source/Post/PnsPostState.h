/*
  ==============================================================================
    PnsPostState.h  —  the part of Post's saved state the processor keeps
    for the editor: the editor's tree (tab, tone, view options, frozen
    curves), which the processor does not look into, and a count of host
    loads, so a project saved or reopened with the editor closed keeps them
    and a stale editor never overwrites a load. Also the saved keys the
    processor's own settings are read back from.

    PnsState.h has the versioning rules.
  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>
#include "Engines/PnsThdn.h"
#include "Engines/PnsSweep.h"

#include <atomic>
#include <utility>

namespace pns
{
    class PostUiState
    {
    public:
        juce::ValueTree get() const
        {
            juce::ScopedLock sl (m_lock);
            return m_tree.createCopy();
        }

        void set (const juce::ValueTree& ui)
        {
            auto copy = ui.createCopy();
            juce::ScopedLock sl (m_lock);
            m_tree = std::move (copy);
        }

        // Moves on each host load.
        int generation() const { return m_gen.load(); }

        // The editor's push: refused (false) if a host load came in since the
        // editor last applied state (generation `gen`), so a stale editor
        // never overwrites it; also false when nothing changed.
        bool setFromEditor (const juce::ValueTree& ui, int gen)
        {
            auto copy = ui.createCopy();
            juce::ScopedLock sl (m_lock);
            if (gen != m_gen.load() || m_tree.isEquivalentTo (copy)) return false;
            m_tree = std::move (copy);
            return true;
        }

        // A host load: the saved <UI> child (invalid: none) becomes the tree
        // under a new generation. withGeneration(gen) runs under the same lock,
        // so whatever it loads for that generation lands together with the
        // tree, and an editor push can't land between them.
        template <typename F>
        void load (const juce::ValueTree& ui, F&& withGeneration)
        {
            auto copy = (ui.isValid() ? ui : juce::ValueTree ("UI")).createCopy();
            juce::ScopedLock sl (m_lock);
            const int gen = m_gen.load() + 1;
            withGeneration (gen);
            m_tree = std::move (copy);
            m_gen = gen;
        }

    private:
        mutable juce::CriticalSection m_lock;
        juce::ValueTree               m_tree { "UI" };
        std::atomic<int>              m_gen { 0 };
    };

    namespace postState
    {
        // The project's THD+N band; one saved before projects kept it, or one this build
        // doesn't know, is the default (not whatever the instance had: a
        // preset recall into a live instance must not carry it over).
        inline int thdnBand (const juce::var& key)
        {
            int band = 0;
            for (int b = 0; b < analysis::kNumThdnBands; ++b)
                if (key.toString() == analysis::kThdnBands[b].key) band = b;
            return band;
        }

        // The same for the sweep's length (saved once its length could be chosen).
        inline int sweepLength (const juce::var& key)
        {
            int length = sweep::kDefaultLength;
            for (int i = 0; i < sweep::kNumLengths; ++i)
                if (key.toString() == sweep::kLengths[i].key) length = i;
            return length;
        }
    }
}
