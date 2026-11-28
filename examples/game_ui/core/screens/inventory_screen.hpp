#pragma once

#include <array>
#include <memory>
#include <string_view>

#include "core/textures.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace game {

// What the player carries: slots 0..23 are the bag, 24..27 the equip slots (weapon, shield, charm,
// pouch). A slot holds an item index of game/items (0 sword, 1 shield, 2 potion, 3 gem, 4 key,
// 5 scroll, 6 bow, 7 coin) or -1. GameUi owns it, so it outlives the screen that shows it; quit
// to menu resets it.
struct Inventory {
    static constexpr int kBagSlots = 24, kEquipSlots = 4, kSlots = kBagSlots + kEquipSlots;
    static constexpr int kEmpty = -1;

    Inventory() { reset(); }
    // The starting bag: one of each item and a second potion; the equip slots empty.
    void reset();
    int at(int slot) const { return valid(slot) ? slots[static_cast<std::size_t>(slot)] : kEmpty; }
    // Whether `slot` can hold `item`: any bag slot holds anything; an equip slot only its kinds
    // (weapon: sword, bow; shield: shield; charm: gem, coin; pouch: potion, scroll).
    static bool accepts(int slot, int item);
    static bool valid(int slot) { return slot >= 0 && slot < kSlots; }
    // Moves the item at `from` to `to`, swapping with what is there. Refused (false) for an empty
    // or invalid `from`, from == to, and when either item would land in an equip slot that does
    // not accept it.
    bool move(int from, int to);
    // Empties the slot (the bin). False when it was empty.
    bool discard(int slot);

    std::array<int, kSlots> slots{};
};

class InventoryGridModel;
class SlotTile;

// The inventory screen: a GridView of the 24 bag slots (item icons from game/items), the four
// equip slots and a bin beside it, and a detail panel naming the item under the focus.
//
// The pad picks up and drops: A on a slot holding an item picks it up (the theme's .held Outline
// on its icon), A on another slot drops it there (move), A on the bin discards it (the icon plays
// the theme's dissolve-out first), and A on the held slot again puts it back. The mouse drags a
// bag item onto another bag slot or an equip slot; both paths end in move(). B pops the screen.
class InventoryScreen : public wb::Panel {
public:
    InventoryScreen(Inventory& items, const GameTextures& textures);
    ~InventoryScreen() override;

    bool move(int fromSlot, int toSlot);
    int itemAt(int slot) const { return items_.at(slot); }
    // The pad path: A on `slot` (picks up, drops or puts back).
    void activateSlot(int slot);
    // A on the bin: discards the held item after its dissolve. False with nothing held.
    bool discardHeld();
    // The slot whose item is picked up, or -1.
    int held() const { return held_; }

    wb::GridView& bag() { return *bag_; }
    wb::Widget& equipSlot(int i);
    wb::Widget& bin();
    wb::Label& detail() { return *detail_; }

    static std::string_view itemName(int item);

private:
    friend class SlotTile;
    void setHeld(int slot);
    // Ends the pending dissolve at once: its item is discarded.
    void finishDissolve();
    void refreshSlot(int slot);
    void showDetail(int slot);
    SlotTile* tileOf(int slot) const;
    int slotOfDrag(const wb::DragEvent& e) const;

    Inventory& items_;
    const GameTextures& textures_;
    std::shared_ptr<InventoryGridModel> model_;
    wb::GridView* bag_ = nullptr;
    std::array<SlotTile*, Inventory::kEquipSlots> equip_{};
    SlotTile* bin_ = nullptr;
    wb::Label* detail_ = nullptr;
    int held_ = -1;
    int dissolving_ = -1;
    wb::ScopedAnimation dissolve_;
};

}  // namespace game
