#pragma once

#include <JuceHeader.h>
#include <optional>
#include "../PnsReferences.h"
#include "Plot.h"

//==============================================================================
// A TEST tab's reference curves (kevin-jenkins/biltroy-bench-backlog#55), the
// one control every tab uses: "+ Store curve" keeps the tab's measurement in
// the next free slot of the processor's store (dashed while it offers; gone
// once the slots are full), and "Stored N" opens the slots' menu: rename or
// clear one, or clear them all. The plot's legend names each slot beside its
// dash pattern. Plain JUCE controls in the window's look.
//
// The tab gives `capture` (its measurement as a curve, or none) and calls
// refresh() as it updates; the slots' order is their dash pattern's.
//==============================================================================
class ReferenceSlots : public juce::Component
{
public:
    // firstDash: slot 0's dash pattern, past any the tab already draws (a
    // dashed "No change" line keeps pattern 0 to itself).
    ReferenceSlots (pns::refs::Store& store, pns::refs::Tab tab, int firstDash = 0);

    std::function<std::optional<pns::refs::Curve>()> capture;   // what Store keeps, if anything
    std::function<void()> onChanged;                              // the slots changed: redraw

    // Sync with the store, and offer Store only when the tab has something
    // to keep (canStore).
    void refresh (bool canStore);
    int  preferredWidth() const;
    void resized() override;

    pns::refs::Store&      store() const noexcept { return m_store; }
    pns::refs::Tab         tab()   const noexcept { return m_tab; }
    // The tab's slots as of the last refresh: a copy, so a paint doesn't
    // take the store's lock or copy its curves.
    const std::vector<pns::refs::Curve>& slots() const noexcept { return m_cache; }
    int dashOf (int slot) const noexcept          { return m_firstDash + slot; }
    bool any() const                              { return m_store.count (m_tab) > 0; }   // the store's, now
    uint32_t revision() const noexcept            { return m_seenRev; }   // slots()'s: moves when they change

    // The legend entries for the slots the tab draws (shows; all if none
    // given), each in its slot's pattern. A slot it can't draw (a damaged
    // or foreign curve) stays in the menu, to be cleared, but isn't named.
    std::vector<pns::plot::LegendItem> legend (juce::Colour colour,
                                               std::function<bool (const pns::refs::Curve&)> shows = {}) const;

    // Menu item ids: rename slot i is kRename + i, clear it kClear + i.
    enum { kRename = 100, kClear = 200, kClearAll = 300 };
    juce::PopupMenu menu() const;
    void choose (int itemId);   // what a menu choice does
    // A menu choice made on the slots as they were at revision `rev`: a
    // clear or rename is dropped if they have changed since (a host load
    // while the menu was open).
    void chooseAt (int itemId, uint32_t rev);
    void beginRename (int slot);

    // Test seams.
    juce::TextButton& storeButtonForTest()  { return m_storeBtn; }
    juce::TextButton& slotsButtonForTest()  { return m_slotsBtn; }
    juce::TextEditor* renameEditorForTest() { return m_renaming >= 0 ? &m_editor : nullptr; }
    void storeForTest() { storeNow(); }

    static constexpr const char* kStoreText = "+ Store curve";
    // Scope's dashed-button flag (scope::ControlsLookAndFeel::kDashed).
    static constexpr const char* kDashedProperty = "scope.dashed";
    static constexpr int kStoreW = 112, kSlotsW = 96, kGap = 10, kEditW = 160;

private:
    void storeNow();
    void endRename (bool keep);
    juce::String slotsText() const;

    pns::refs::Store& m_store;
    pns::refs::Tab    m_tab;
    int               m_firstDash;
    juce::TextButton  m_storeBtn { kStoreText }, m_slotsBtn;
    juce::TextEditor  m_editor;   // shown over "Stored N" while a name is edited
    int m_renaming = -1;
    uint32_t m_renameRev = 0;   // the store's revision when the rename began
    uint32_t m_seenRev = 0xffffffffu;
    std::vector<pns::refs::Curve> m_cache;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ReferenceSlots)
};
