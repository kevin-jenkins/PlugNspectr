#include "ReferenceSlots.h"

ReferenceSlots::ReferenceSlots (pns::refs::Store& s, pns::refs::Tab t, int firstDash)
    : m_store (s), m_tab (t), m_firstDash (firstDash)
{
    m_storeBtn.getProperties().set (kDashedProperty, true);
    m_storeBtn.setTooltip ("Keep this measurement, dashed, to compare a change against (up to "
                           + juce::String (pns::refs::Store::kMaxSlots) + ")");
    m_storeBtn.onClick = [this] { storeNow(); };
    addAndMakeVisible (m_storeBtn);

    m_slotsBtn.setTooltip ("The stored curves: rename or clear them");
    m_slotsBtn.onClick = [this]
    {
        // The view can go while the menu is open, and a host load can swap
        // the slots under it: a choice then names a slot that isn't there.
        juce::Component::SafePointer<ReferenceSlots> safe (this);
        const auto rev = m_store.revision();
        menu().showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&m_slotsBtn),
                              [safe, rev] (int id)
                              { if (safe != nullptr && id != 0) safe->chooseAt (id, rev); });
    };
    addChildComponent (m_slotsBtn);

    m_editor.setInputRestrictions (pns::refs::Store::kMaxNameLen);
    m_editor.onReturnKey = [this] { endRename (true); };
    m_editor.onEscapeKey = [this] { endRename (false); };
    m_editor.onFocusLost = [this] { endRename (true); };
    addChildComponent (m_editor);
    refresh (false);
}

void ReferenceSlots::storeNow()
{
    if (! capture) return;
    if (auto c = capture())
        m_store.add (m_tab, std::move (*c));
    refresh (m_storeBtn.isEnabled());
}

juce::String ReferenceSlots::slotsText() const
{
    return "Stored " + juce::String ((int) m_cache.size());
}

void ReferenceSlots::refresh (bool canStore)
{
    const auto rev = m_store.revision();
    const bool changed = rev != m_seenRev;
    if (changed) { m_seenRev = rev; m_cache = m_store.slots (m_tab); }
    const int n = (int) m_cache.size();
    m_storeBtn.setEnabled (canStore);
    const bool full = n >= pns::refs::Store::kMaxSlots;
    const bool any  = n > 0;
    const bool layout = m_storeBtn.isVisible() == full || m_slotsBtn.isVisible() != any;
    m_storeBtn.setVisible (! full);
    m_slotsBtn.setVisible (any);
    m_slotsBtn.setButtonText (slotsText());
    // The slots changed under the editor (a clear, a host load): the name
    // typed was for a slot that may not be the one now at its place.
    if (m_renaming >= 0 && changed) endRename (false);
    if (layout) resized();
    if (changed && onChanged) onChanged();
}

int ReferenceSlots::preferredWidth() const
{
    return kStoreW + kGap + kSlotsW;
}

// Right-aligned in the bounds: Stored N, then Store at the far right.
void ReferenceSlots::resized()
{
    auto r = getLocalBounds();
    if (m_storeBtn.isVisible()) { m_storeBtn.setBounds (r.removeFromRight (kStoreW)); r.removeFromRight (kGap); }
    if (m_slotsBtn.isVisible()) m_slotsBtn.setBounds (r.removeFromRight (kSlotsW));
    m_editor.setBounds (m_slotsBtn.getBounds().withLeft (juce::jmax (0, m_slotsBtn.getRight() - kEditW)));
}

std::vector<pns::plot::LegendItem> ReferenceSlots::legend (juce::Colour colour,
                                                           std::function<bool (const pns::refs::Curve&)> shows) const
{
    std::vector<pns::plot::LegendItem> items;
    int i = 0;
    for (const auto& c : m_cache)
    {
        const int dash = dashOf (i++);
        if (! shows || shows (c)) items.push_back ({ c.name, colour, true, dash });
    }
    return items;
}

juce::PopupMenu ReferenceSlots::menu() const
{
    juce::PopupMenu m;
    int i = 0;
    for (const auto& c : m_cache)
    {
        juce::PopupMenu sub;
        sub.addItem (kRename + i, "Rename...");
        sub.addItem (kClear + i, "Clear");
        m.addSubMenu (c.name, sub);
        ++i;
    }
    if (i > 0)
    {
        m.addSeparator();
        m.addItem (kClearAll, i > 1 ? "Clear all" : "Clear");
    }
    return m;
}

void ReferenceSlots::chooseAt (int id, uint32_t rev)
{
    if (m_store.revision() == rev) choose (id);
    else refresh (m_storeBtn.isEnabled());
}

void ReferenceSlots::choose (int id)
{
    if (id == kClearAll)
    {
        endRename (false);
        while (m_store.count (m_tab) > 0) m_store.remove (m_tab, 0);
    }
    else if (id >= kClear && id < kClear + pns::refs::Store::kMaxSlots)
    {
        endRename (false);
        m_store.remove (m_tab, id - kClear);
    }
    else if (id >= kRename && id < kRename + pns::refs::Store::kMaxSlots)
        beginRename (id - kRename);
    refresh (m_storeBtn.isEnabled());
}

// Rename in place: an editor over "Stored N", the name selected. Return or
// leaving keeps it (a blank name is refused, the old one stays); Escape
// doesn't.
void ReferenceSlots::beginRename (int slot)
{
    const auto c = m_store.slot (m_tab, slot);
    if (! c) return;
    m_renaming = slot;
    m_renameRev = m_store.revision();
    m_editor.setText (c->name, false);
    m_editor.selectAll();
    m_editor.setVisible (true);
    resized();
    if (isShowing()) m_editor.grabKeyboardFocus();
}

void ReferenceSlots::endRename (bool keep)
{
    if (m_renaming < 0) return;
    const int slot = std::exchange (m_renaming, -1);   // first: hiding it loses focus, which calls back here
    m_editor.setVisible (false);
    if (keep && m_store.revision() == m_renameRev)   // the same slots it began on
        m_store.rename (m_tab, slot, m_editor.getText());
    refresh (m_storeBtn.isEnabled());
}
