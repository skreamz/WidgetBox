#include <doctest/doctest.h>

#include "core/screens/inventory_screen.hpp"
#include "core/screens/pause_menu.hpp"
#include "game_fixture.hpp"

using namespace game;
using game::test::GameFixture;
using wb::GamepadButton;

namespace {

// The HUD, then the inventory by the pad's Back (View).
InventoryScreen& openInventory(GameFixture& f) {
    f.toHud();
    f.press(GamepadButton::Back);
    REQUIRE(f.ui.top() == ScreenId::Inventory);
    REQUIRE(f.ui.inventory());
    return *f.ui.inventory();
}

}  // namespace

TEST_CASE("pad pick-up and drop moves an item") {
    GameFixture f;
    InventoryScreen& inv = openInventory(f);
    CHECK(inv.bag().hasFocus());
    REQUIRE(inv.itemAt(0) == 0);  // the sword
    REQUIRE(inv.itemAt(4) == Inventory::kEmpty);
    inv.bag().setCurrent(0);
    f.step(0);
    f.press(GamepadButton::A);
    CHECK(inv.held() == 0);
    // Four cells right: slot 4, empty.
    for (int i = 0; i < 4; ++i) f.press(GamepadButton::DPadRight);
    REQUIRE(inv.bag().current() == std::optional<wb::ItemKey>{4});
    f.press(GamepadButton::A);
    CHECK(inv.held() == -1);
    CHECK(inv.itemAt(4) == 0);
    CHECK(inv.itemAt(0) == Inventory::kEmpty);
    // The state outlives the screen: B pops, and the HUD's inventory reopens as it was.
    f.press(GamepadButton::B);
    REQUIRE(f.ui.top() == ScreenId::Hud);
    CHECK(f.ui.inventory() == nullptr);
    f.press(GamepadButton::Back);
    REQUIRE(f.ui.inventory());
    CHECK(f.ui.inventory()->itemAt(4) == 0);
}

TEST_CASE("dropping onto an occupied slot swaps") {
    GameFixture f;
    InventoryScreen& inv = openInventory(f);
    REQUIRE(inv.itemAt(0) == 0);
    REQUIRE(inv.itemAt(1) == 1);
    CHECK(inv.move(0, 1));
    CHECK(inv.itemAt(0) == 1);
    CHECK(inv.itemAt(1) == 0);
    // Through the pad: pick up slot 1, drop on slot 0.
    inv.activateSlot(1);
    inv.activateSlot(0);
    CHECK(inv.itemAt(0) == 0);
    CHECK(inv.itemAt(1) == 1);
    CHECK_FALSE(inv.move(4, 0));  // nothing to move
    CHECK_FALSE(inv.move(0, 0));
}

TEST_CASE("equip slots accept only matching kinds") {
    GameFixture f;
    InventoryScreen& inv = openInventory(f);
    const int weapon = Inventory::kBagSlots, shield = Inventory::kBagSlots + 1;
    CHECK_FALSE(inv.move(0, shield));  // a sword into the shield slot
    CHECK(inv.itemAt(shield) == Inventory::kEmpty);
    CHECK(inv.itemAt(0) == 0);
    CHECK(inv.move(0, weapon));
    CHECK(inv.itemAt(weapon) == 0);
    CHECK_FALSE(inv.move(1, weapon));  // a shield into the weapon slot
    CHECK(inv.move(1, shield));
    // A swap that would put the bow (bag) into the weapon slot is fine; one that would put the
    // potion there is not.
    CHECK(inv.move(weapon, 8));  // the sword to the bow's slot: the bow goes to the weapon slot
    CHECK(inv.itemAt(weapon) == 6);
    CHECK(inv.itemAt(8) == 0);
    CHECK_FALSE(inv.move(weapon, 2));  // the potion cannot come back into the weapon slot
    // The pad: holding the gem, A on the shield slot is refused and the gem stays held.
    inv.equipSlot(1).focus();
    inv.activateSlot(3);
    REQUIRE(inv.held() == 3);
    f.press(GamepadButton::A);
    CHECK(inv.held() == 3);
    CHECK(inv.itemAt(3) == 3);
}

TEST_CASE("the bin dissolves the held item away") {
    GameFixture f;
    InventoryScreen& inv = openInventory(f);
    inv.activateSlot(4 + 1);  // the key
    REQUIRE(inv.held() == 5);
    inv.bin().focus();
    f.step(0);
    f.press(GamepadButton::A);
    CHECK(inv.held() == -1);
    f.run(0.8);
    CHECK(inv.itemAt(5) == Inventory::kEmpty);
}

TEST_CASE("pause opens the inventory") {
    GameFixture f;
    f.toHud();
    f.press(GamepadButton::Start);
    REQUIRE(f.ui.pause());
    CHECK(f.ui.pause()->inventory().enabled());
    f.ui.pause()->inventory().clicked.emit();
    f.run(0.5);
    CHECK(f.ui.top() == ScreenId::Inventory);
    f.press(GamepadButton::B);
    CHECK(f.ui.top() == ScreenId::Pause);
}
