// The inventory's own widgets: an item slot (a bag cell, an equipment slot or the salvage bin)
// and the grid that lays the bag's slots out in as many whole columns as fit.
#pragma once

#include <cstddef>
#include <functional>
#include <string_view>

#include <widgetbox/layout.hpp>
#include <widgetbox/widget.hpp>
#include <widgetbox/widgets.hpp>

#include "items.hpp"

namespace inventory {

// A square slot. The theme draws its frame (Slot.<rarity>, Slot.empty, Slot.bin, with :hover and
// :checked rows of the generated frame atlas, and a glow per rarity); the item's icon is an Image
// child (so it takes its own effects: the shine, the dimming) and a stack shows its count in a
// Label at the bottom right. Focusable, a button for screen readers.
//
// Input: a press focuses it; a double click, a right click, Enter, Space or the pad's A run the
// primary action (onAction); a single click does not. The screen follows the hover through the
// slot's hoverChanged signal.
class SlotView : public wb::Widget {
public:
    enum class Place : std::uint8_t { Bag, Equip, Bin };
    SlotView(Place place, std::size_t index, float size);

    Place place() const { return place_; }
    std::size_t index() const { return index_; }
    Loc loc() const { return place_ == Place::Equip ? Loc::equip(static_cast<Slot>(index_)) : Loc::bag(index_); }
    wb::Image& icon() { return *icon_; }
    const wb::Image& icon() const { return *icon_; }
    wb::Label& count() { return *count_; }
    const wb::Label& count() const { return *count_; }
    // The selected look (the :checked frame): the slot whose tooltip shows, or a drop target.
    void setSelected(bool on) { setCheckedState(on); }
    bool selected() const { return state().has(wb::WidgetState::Checked); }
    // Whether the slot is dimmed by the bag's filter (set by the screen, with its opacity).
    bool dimmed = false;

    std::function<void(SlotView&)> onAction;

    wb::Size measure(wb::Size) override { return {size_, size_}; }
    void arrange(wb::Rect r) override;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override;
    std::string_view typeName() const override { return "Slot"; }

protected:
    void activate() override;

private:
    Place place_;
    std::size_t index_;
    float size_;
    wb::Image* icon_ = nullptr;
    wb::Label* count_ = nullptr;
    bool pointerPress_ = false, doublePress_ = false;
};

// The bag's cells: as many whole columns of `cell` squares as fit (between minColumns and
// maxColumns), `gap` apart, centred with equal margins left and right of at least `margin` (the
// vertical scrollbar fits in it).
class SlotGrid : public wb::Widget {
public:
    SlotGrid(float cell, float gap, float margin, int minColumns, int maxColumns)
        : cell_(cell), gap_(gap), margin_(margin), min_(minColumns), max_(maxColumns) {
        setHitTestVisible(false);
    }
    int columnsFor(float width) const;
    int columns() const { return columns_; }
    float cell() const { return cell_; }
    wb::Size measure(wb::Size available) override;
    void arrange(wb::Rect r) override;
    std::string_view typeName() const override { return "SlotGrid"; }

private:
    float cell_, gap_, margin_;
    int min_, max_;
    int columns_ = 0;
};

}  // namespace inventory
