#include "core/screens/inventory_screen.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "core/screens/prompt_bar.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/theme.hpp"

namespace game {

namespace {

constexpr int kBinSlot = -2;
constexpr float kCell = 64, kCellGap = 8;
constexpr float kColumns = 6, kRows = 4;

const char* const kSlotNames[Inventory::kEquipSlots] = {"Weapon", "Shield", "Charm", "Pouch"};

// One item's icon from game/items. Its tag is the theme's hook: "held" (Outline) while picked
// up, "dissolving" (Dissolve, driven by dissolve-out) while it goes to the bin.
class ItemIcon final : public wb::Widget {
public:
    explicit ItemIcon(const GameTextures& textures) : textures_(textures) { setHitTestVisible(false); }
    void setItem(int index) {
        if (index == item_) return;
        item_ = index;
        invalidatePaint();
    }
    int item() const { return item_; }
    wb::Size measure(wb::Size) override { return {44, 44}; }
    std::string_view typeName() const override { return "ItemIcon"; }

protected:
    void paintContent(wb::Painter& p) override {
        if (item_ < 0) return;
        p.image(textures_.items(), bounds(), textures_.itemUv(item_));
    }

private:
    const GameTextures& textures_;
    int item_ = Inventory::kEmpty;
};

}  // namespace

// The bag as a ListModel for the GridView: 24 rows (the cells' SlotTiles draw them). A row's
// text is its item's name, or "Empty": the cells are not drawn from it, but a screen reader
// reads it as the cell's name.
class InventoryGridModel final : public wb::ListModel {
public:
    explicit InventoryGridModel(const Inventory& items) : items_(items) {}
    std::size_t rowCount() const override { return Inventory::kBagSlots; }
    std::string text(std::size_t row, std::size_t) const override {
        const std::string_view name = InventoryScreen::itemName(items_.at(static_cast<int>(row)));
        return name.empty() ? std::string("Empty") : std::string(name);
    }
    void changed(int slot) { rowsChanged.emit(static_cast<std::size_t>(slot), 1); }

private:
    const Inventory& items_;
};

// A slot: a Panel.slot holding the item's icon. Bag cells' tiles are content of the GridView's
// cells (the view is the focus target); the equip slots and the bin are focus targets of their
// own, activated by A, Enter or a click.
class SlotTile final : public wb::Panel {
public:
    SlotTile(InventoryScreen& screen, int slotIndex, bool focusTarget, const char* caption = nullptr)
        : screen_(screen), slot_(slotIndex), focusTarget_(focusTarget) {
        setTag("slot");
        if (caption) {
            auto& l = add<wb::Label>(caption);
            l.layout().crossAlign = wb::Align::Center;
            l.setHitTestVisible(false);
        } else {
            icon_ = &add<ItemIcon>(screen.textures_);
            icon_->layout().crossAlign = wb::Align::Center;
        }
        if (focusTarget_) layout().preferred = wb::Size{kCell, kCell};
    }
    void setSlot(int slotIndex) { slot_ = slotIndex; }
    int slot() const { return slot_; }
    ItemIcon* icon() const { return icon_; }
    void setItem(int index) {
        if (icon_) icon_->setItem(index);
    }
    void setIconTag(std::string_view value) {
        if (icon_ && icon_->tag() != value) icon_->setTag(std::string(value));
    }
    bool focusable() const override { return focusTarget_; }
    void activate() override {
        if (focusTarget_) screen_.activateSlot(slot_);
    }
    bool handleEvent(const wb::Event& e) override {
        const auto* p = std::get_if<wb::PointerEvent>(&e);
        if (!focusTarget_ || !p || p->button != 0) return wb::Panel::handleEvent(e);
        if (p->action == wb::PointerAction::Down) {
            focus();
            return true;
        }
        if (p->action == wb::PointerAction::Up && bounds().contains(p->pos)) {
            screen_.activateSlot(slot_);
            return true;
        }
        return wb::Panel::handleEvent(e);
    }

private:
    InventoryScreen& screen_;
    int slot_;
    bool focusTarget_;
    ItemIcon* icon_ = nullptr;
};

void Inventory::reset() {
    slots.fill(kEmpty);
    // Sword, shield, potion, gem, key, scroll, bow, coin, and a second potion.
    constexpr std::pair<int, int> start[] = {{0, 0}, {1, 1}, {2, 2}, {3, 3}, {5, 4}, {7, 5}, {8, 6}, {10, 7}, {11, 2}};
    for (const auto& [slot, item] : start) slots[static_cast<std::size_t>(slot)] = item;
}

bool Inventory::accepts(int slot, int item) {
    if (item == kEmpty) return true;
    if (slot < kBagSlots) return valid(slot);
    switch (slot - kBagSlots) {
        case 0: return item == 0 || item == 6;  // weapon: sword, bow
        case 1: return item == 1;               // shield
        case 2: return item == 3 || item == 7;  // charm: gem, coin
        case 3: return item == 2 || item == 5;  // pouch: potion, scroll
        default: return false;
    }
}

bool Inventory::move(int from, int to) {
    if (!valid(from) || !valid(to) || from == to) return false;
    const int item = at(from), other = at(to);
    if (item == kEmpty || !accepts(to, item) || !accepts(from, other)) return false;
    slots[static_cast<std::size_t>(to)] = item;
    slots[static_cast<std::size_t>(from)] = other;
    return true;
}

bool Inventory::discard(int slot) {
    if (at(slot) == kEmpty) return false;
    slots[static_cast<std::size_t>(slot)] = kEmpty;
    return true;
}

std::string_view InventoryScreen::itemName(int item) {
    static constexpr std::string_view names[GameTextures::kItems] = {"Sword", "Shield", "Potion", "Gem",
                                                                     "Key",   "Scroll", "Bow",    "Coin"};
    return item >= 0 && item < GameTextures::kItems ? names[item] : std::string_view{};
}

InventoryScreen::InventoryScreen(Inventory& items, const GameTextures& textures)
    : items_(items), textures_(textures), model_(std::make_shared<InventoryGridModel>(items)) {
    setTag("panel");
    setSpacing(12);
    auto& title = add<wb::Label>("Inventory");
    title.setTag("title");
    title.layout().crossAlign = wb::Align::Center;

    auto& body = add<wb::Row>();
    body.setSpacing(16);
    body.layout().stretch = 1;
    body.layout().crossAlign = wb::Align::Center;

    // The bag: 6 x 4 cells of 64 units.
    bag_ = &body.add<wb::GridView>();
    bag_->setCellSize({kCell, kCell}).setCellSpacing(kCellGap);
    bag_->layout().preferred = wb::Size{kColumns * (kCell + kCellGap) - kCellGap + 16, kRows * (kCell + kCellGap) - kCellGap + 16};
    bag_->layout().crossAlign = wb::Align::Start;
    bag_->setSelectionMode(wb::SelectionMode::Single);
    bag_->setAccessibleName("Bag");
    bag_->setDelegate({
        .create = [this](wb::ViewItem& item) -> wb::Widget& { return item.add<SlotTile>(*this, -1, false); },
        .bind =
            [this](wb::ViewItem& item, wb::Widget& content) {
                auto& tile = static_cast<SlotTile&>(content);
                const int slot = static_cast<int>(item.index());
                tile.setSlot(slot);
                tile.setItem(items_.at(slot));
                tile.setIconTag(slot == held_ ? "held" : slot == dissolving_ ? "dissolving" : "");
            },
    });
    bag_->setModel(model_);
    bag_->onActivated([this](wb::ItemKey key) { activateSlot(static_cast<int>(key)); });
    bag_->onCurrentChanged([this](std::optional<wb::ItemKey> key) {
        if (key) showDetail(static_cast<int>(*key));
    });
    // The mouse path: a bag item dragged onto another bag slot.
    bag_->setDragEnabled(true).setDropEnabled(true).setDropOnItems(true);
    bag_->onDropped([this](const wb::DragEvent& e, const wb::DropPosition& at, wb::DropAction) {
        if (at.kind != wb::DropPosition::Kind::OnItem) return;
        const int from = slotOfDrag(e);
        if (from >= 0) move(from, static_cast<int>(at.index));
    });

    // The equip slots and the bin.
    auto& side = body.add<wb::Column>();
    side.setSpacing(8);
    side.layout().crossAlign = wb::Align::Start;
    side.setFocusGroup(wb::FocusGroup{.vertical = wb::FocusWrap::Stop, .remember = true});
    side.add<wb::Label>("Equipped");
    for (int i = 0; i < Inventory::kEquipSlots; ++i) {
        const int slot = Inventory::kBagSlots + i;
        auto& tile = side.add<SlotTile>(*this, slot, true);
        tile.setTooltip(kSlotNames[i]);
        tile.setAccessibleName(kSlotNames[i]);  // focusable and activated: a button to a screen reader
        tile.setAccessibleRole(wb::AccessRole::Button);
        tile.setItem(items_.at(slot));
        tile.focused.connect([this, slot] { showDetail(slot); });
        tile.setDropHandler({
            .over = [this, slot](const wb::DragEvent& e) {
                const int from = slotOfDrag(e);
                return from >= 0 && Inventory::accepts(slot, items_.at(from)) ? wb::DropAction::Move
                                                                               : wb::DropAction::Ignore;
            },
            .drop = [this, slot](const wb::DragEvent& e, wb::DropAction) { return move(slotOfDrag(e), slot); },
        });
        equip_[static_cast<std::size_t>(i)] = &tile;
    }
    bin_ = &side.add<SlotTile>(*this, kBinSlot, true, "Bin");
    bin_->setTooltip("Drop an item here to throw it away");
    bin_->setAccessibleName("Bin");
    bin_->setAccessibleRole(wb::AccessRole::Button);
    bin_->setDropHandler({
        .over = [this](const wb::DragEvent& e) { return slotOfDrag(e) >= 0 ? wb::DropAction::Move : wb::DropAction::Ignore; },
        .drop = [this](const wb::DragEvent& e, wb::DropAction) {
            const int from = slotOfDrag(e);
            if (from < 0) return false;
            setHeld(from);
            return discardHeld();
        },
    });

    auto& info = body.add<wb::Panel>();
    info.setTag("detail");
    info.layout().minSize = {200, 0};
    info.layout().crossAlign = wb::Align::Start;
    detail_ = &info.add<wb::Label>("");
    info.add<wb::Label>("A: pick up / drop");

    addPromptBar(*this);
    showDetail(0);
}

// A dissolve still running when the screen goes completes: the item was binned.
InventoryScreen::~InventoryScreen() {
    if (dissolving_ >= 0) items_.discard(std::exchange(dissolving_, -1));
}

wb::Widget& InventoryScreen::equipSlot(int i) { return *equip_[static_cast<std::size_t>(std::clamp(i, 0, Inventory::kEquipSlots - 1))]; }

wb::Widget& InventoryScreen::bin() { return *bin_; }

// The bag slot a drag of this screen's GridView carries (its first key), or -1.
int InventoryScreen::slotOfDrag(const wb::DragEvent& e) const {
    const auto* items = e.data.value<wb::DraggedItems>(wb::kItemsFormat);
    if (!items || items->view != bag_ || items->keys.empty()) return -1;
    const auto key = items->keys.front();
    return key < static_cast<wb::ItemKey>(Inventory::kBagSlots) ? static_cast<int>(key) : -1;
}

bool InventoryScreen::move(int fromSlot, int toSlot) {
    if (dissolving_ >= 0 && (fromSlot == dissolving_ || toSlot == dissolving_)) return false;
    if (!items_.move(fromSlot, toSlot)) return false;
    if (held_ == fromSlot || held_ == toSlot) setHeld(-1);
    refreshSlot(fromSlot);
    refreshSlot(toSlot);
    showDetail(toSlot);
    return true;
}

void InventoryScreen::activateSlot(int slot) {
    if (slot == kBinSlot) {
        discardHeld();
        return;
    }
    if (!Inventory::valid(slot)) return;
    if (held_ < 0) {
        if (items_.at(slot) != Inventory::kEmpty && slot != dissolving_) setHeld(slot);
        return;
    }
    if (slot == held_) {
        setHeld(-1);  // put back
        return;
    }
    move(held_, slot);  // a refused drop keeps the item held
}

bool InventoryScreen::discardHeld() {
    if (held_ < 0) return false;
    const int slot = held_;
    setHeld(-1);
    SlotTile* tile = tileOf(slot);
    ItemIcon* icon = tile ? tile->icon() : nullptr;
    wb::Context* ctx = context();
    auto anim = icon ? icon->theme().animation("dissolve-out") : nullptr;
    if (!icon || !ctx || !anim) {
        items_.discard(slot);
        refreshSlot(slot);
        return true;
    }
    // One dissolve at a time: a running one ends now (its item goes), so the stopped instance's
    // late callback finds nothing to do.
    finishDissolve();
    dissolving_ = slot;
    tile->setIconTag("dissolving");
    dissolve_ = ctx->animator().start(*icon, std::move(anim), {.onFinish = [this, slot](wb::AnimationEnd) {
        // A Stopped instance (another dissolve displaced it, or the screen is going) calls back
        // in a later update: only the dissolve still pending for this slot may discard.
        if (dissolving_ == slot) finishDissolve();
    }});
    return true;
}

void InventoryScreen::finishDissolve() {
    if (dissolving_ < 0) return;
    const int slot = std::exchange(dissolving_, -1);
    items_.discard(slot);
    if (SlotTile* t = tileOf(slot)) t->setIconTag("");
    refreshSlot(slot);
}

void InventoryScreen::setHeld(int slot) {
    if (slot == held_) return;
    if (SlotTile* old = tileOf(held_)) old->setIconTag("");
    held_ = slot;
    if (SlotTile* now = tileOf(held_)) now->setIconTag("held");
}

SlotTile* InventoryScreen::tileOf(int slot) const {
    if (slot >= Inventory::kBagSlots && slot < Inventory::kSlots)
        return equip_[static_cast<std::size_t>(slot - Inventory::kBagSlots)];
    if (slot < 0 || slot >= Inventory::kBagSlots) return nullptr;
    const wb::ViewItem* item = bag_->itemAt(static_cast<std::size_t>(slot));
    return item ? dynamic_cast<SlotTile*>(item->content()) : nullptr;
}

void InventoryScreen::refreshSlot(int slot) {
    if (SlotTile* t = tileOf(slot)) t->setItem(items_.at(slot));
    if (slot >= 0 && slot < Inventory::kBagSlots) model_->changed(slot);
}

void InventoryScreen::showDetail(int slot) {
    const int item = items_.at(slot);
    std::string text = slot >= Inventory::kBagSlots ? std::string(kSlotNames[slot - Inventory::kBagSlots]) + ": " : std::string();
    text += item == Inventory::kEmpty ? std::string("empty") : std::string(itemName(item));
    detail_->setText(std::move(text));
}

}  // namespace game
