// The inventory example's core (examples/inventory/items.cpp): the catalogue, the placement rules,
// sorting and filtering, the comparison and the character's figures.
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "items.hpp"

using namespace inventory;

namespace {

std::size_t cellOf(const Inventory& inv, std::string_view name) {
    for (std::size_t i = 0; i < kBagSlots; ++i)
        if (const Item* it = inv.itemAt(Loc::bag(i)); it && it->name == name) return i;
    FAIL("no '" << std::string(name) << "' in the bag");
    return 0;
}

}  // namespace

TEST_CASE("inventory: the catalogue is well formed") {
    const std::vector<Item>& c = catalogue();
    REQUIRE(c.size() >= kOpeningBagItems + 9);
    std::set<std::string> names;
    for (const Item& it : c) {
        CHECK(names.insert(it.name).second);
        CHECK_FALSE(it.flavour.empty());
        CHECK(it.value > 0);
        CHECK(it.maxStack >= 1);
        const bool gear = homeSlot(it.kind).has_value();
        // Gear has stats and never stacks; supplies and materials stack and have none.
        CHECK(gear == (it.maxStack == 1));
        CHECK(gear == (it.stats != Stats{}));
        if (usable(it.kind)) CHECK((it.restore.health > 0 || it.restore.mana > 0 || it.restore.xp > 0));
    }
    CHECK(itemIndex("Starfall Edge") < c.size());
    CHECK_THROWS_AS(itemIndex("No Such Thing"), std::out_of_range);
}

TEST_CASE("inventory: the opening state is mostly full with every rarity") {
    const Inventory inv = openingInventory();
    CHECK(inv.bagCount() == kOpeningBagItems);
    CHECK(inv.bagCount() * 4 >= kBagSlots * 3);
    std::array<int, kRarities> rarities{};
    for (std::size_t i = 0; i < kBagSlots; ++i)
        if (const Item* it = inv.itemAt(Loc::bag(i))) ++rarities[static_cast<std::size_t>(it->rarity)];
    for (int n : rarities) CHECK(n > 0);
    for (std::size_t s = 0; s < kSlots; ++s) CHECK((inv.equipped(static_cast<Slot>(s)) == nullptr) == (static_cast<Slot>(s) == Slot::Ring2));
    CHECK(inv.itemAt(Loc::bag(cellOf(inv, kTooltipItem)))->rarity == Rarity::Legendary);
}

TEST_CASE("inventory: equipment slots take only what fits") {
    CHECK(fits(Kind::Ring, Slot::Ring1));
    CHECK(fits(Kind::Ring, Slot::Ring2));
    CHECK_FALSE(fits(Kind::Ring, Slot::Neck));
    CHECK(fits(Kind::Hood, Slot::Head));
    CHECK_FALSE(fits(Kind::Potion, Slot::MainHand));
    CHECK_FALSE(homeSlot(Kind::Ore));

    Inventory inv = openingInventory();
    const std::size_t potion = cellOf(inv, "Draught of Mending");
    CHECK_FALSE(inv.canMove(Loc::bag(potion), Loc::equip(Slot::MainHand)));
    CHECK_FALSE(inv.move(Loc::bag(potion), Loc::equip(Slot::MainHand)));
    // An equipped item onto a bag cell whose item cannot be worn there lands in a free cell.
    const Item* helm = inv.equipped(Slot::Head);
    const std::optional<Loc> landed = inv.move(Loc::equip(Slot::Head), Loc::bag(potion));
    REQUIRE(landed);
    CHECK(landed->isBag());
    CHECK(landed->index != potion);
    CHECK(inv.itemAt(*landed) == helm);
    CHECK(inv.itemAt(Loc::bag(potion))->name == "Draught of Mending");
}

TEST_CASE("inventory: moves swap, equip and unequip without losing items") {
    Inventory inv = openingInventory();
    const std::size_t total = inv.itemTotal();
    const std::size_t sword = cellOf(inv, "Starfall Edge");
    const Item* worn = inv.equipped(Slot::MainHand);
    REQUIRE(inv.equip(Loc::bag(sword)) == Loc::equip(Slot::MainHand));
    CHECK(inv.equipped(Slot::MainHand)->name == "Starfall Edge");
    CHECK(inv.itemAt(Loc::bag(sword)) == worn);
    // A ring goes to the free ring slot first.
    const std::size_t ring = cellOf(inv, "Verdant Loop");
    CHECK(inv.equipTarget(Loc::bag(ring)) == Slot::Ring2);
    REQUIRE(inv.equip(Loc::bag(ring)));
    CHECK(inv.equipped(Slot::Ring2)->name == "Verdant Loop");
    CHECK_FALSE(inv.itemAt(Loc::bag(ring)));
    // Taken off to the first free cell.
    const std::optional<std::size_t> free = inv.firstFreeCell();
    REQUIRE(free);
    CHECK(inv.unequip(Slot::Ring2) == Loc::bag(*free));
    CHECK(inv.itemTotal() == total);
    // Two bag cells swap.
    const Item* a = inv.itemAt(Loc::bag(0));
    const Item* b = inv.itemAt(Loc::bag(1));
    REQUIRE(inv.move(Loc::bag(0), Loc::bag(1)));
    CHECK(inv.itemAt(Loc::bag(0)) == b);
    CHECK(inv.itemAt(Loc::bag(1)) == a);
    CHECK_FALSE(inv.move(Loc::bag(1), Loc::bag(1)));
    CHECK(inv.itemTotal() == total);
}

TEST_CASE("inventory: two-handed weapons and off-hand items exclude each other") {
    Inventory inv = openingInventory();
    const std::size_t total = inv.itemTotal();
    const Item* buckler = inv.equipped(Slot::OffHand);
    REQUIRE(buckler);
    const std::size_t staff = cellOf(inv, "Hollowmere Staff");
    REQUIRE(twoHanded(inv.itemAt(Loc::bag(staff))->kind));
    REQUIRE(inv.equip(Loc::bag(staff)));
    CHECK(inv.equipped(Slot::MainHand)->name == "Hollowmere Staff");
    CHECK_FALSE(inv.equipped(Slot::OffHand));
    CHECK(inv.itemTotal() == total);
    // An off-hand item now sends the two-hander to the bag.
    const std::size_t tome = cellOf(inv, "Grimoire of Lanterns");
    REQUIRE(inv.equip(Loc::bag(tome)));
    CHECK(inv.equipped(Slot::OffHand)->name == "Grimoire of Lanterns");
    CHECK_FALSE(inv.equipped(Slot::MainHand));
    CHECK(inv.itemTotal() == total);

    // With the bag full, the staff has nowhere to send the off-hand item: refused whole.
    Inventory full = openingInventory();
    while (full.firstFreeCell()) full.put(Entry{itemIndex("Emberbloom"), 1});
    const Inventory before = full;
    CHECK_FALSE(full.equip(Loc::bag(cellOf(full, "Hollowmere Staff"))));
    for (std::size_t i = 0; i < kBagSlots; ++i) CHECK(full.at(Loc::bag(i)) == before.at(Loc::bag(i)));
    CHECK(full.equipped(Slot::OffHand) == buckler);
    CHECK_FALSE(full.unequip(Slot::Head));
}

TEST_CASE("inventory: stacks merge up to their size, take and use remove them") {
    Inventory inv;
    const std::size_t bread = itemIndex("Traveller's Bread");
    REQUIRE(inv.put(Entry{bread, 15}));
    REQUIRE(inv.put(Entry{bread, 8}));
    REQUIRE(inv.move(Loc::bag(1), Loc::bag(0)) == Loc::bag(0));
    CHECK(inv.at(Loc::bag(0))->count == 20);
    CHECK(inv.at(Loc::bag(1))->count == 3);
    const std::optional<Restore> r = inv.use(Loc::bag(1));
    REQUIRE(r);
    CHECK(r->health == 60);
    CHECK(inv.at(Loc::bag(1))->count == 2);
    CHECK_FALSE(inv.use(Loc::bag(5)));
    const std::optional<Entry> taken = inv.take(Loc::bag(1));
    REQUIRE(taken);
    CHECK(taken->count == 2);
    CHECK_FALSE(inv.at(Loc::bag(1)));
    CHECK_FALSE(inv.take(Loc::bag(1)));
    Inventory gear = openingInventory();
    CHECK_FALSE(gear.use(Loc::bag(cellOf(gear, "Starfall Edge"))));
}

TEST_CASE("inventory: sorting orders the bag by each key with the free cells last") {
    for (std::size_t k = 0; k < kSortKeys; ++k) {
        Inventory inv = openingInventory();
        const std::size_t total = inv.itemTotal();
        const auto key = static_cast<SortKey>(k);
        CHECK_FALSE(inv.sortedBy(key));
        inv.sort(key);
        CHECK(inv.sortedBy(key));
        CHECK(inv.itemTotal() == total);
        CHECK(inv.firstFreeCell() == kOpeningBagItems);
    }
    Inventory inv = openingInventory();
    inv.sort(SortKey::Rarity);
    CHECK(inv.itemAt(Loc::bag(0))->rarity == Rarity::Legendary);
    inv.sort(SortKey::Name);
    CHECK(inv.itemAt(Loc::bag(0))->name == "Ashwood Longbow");
}

TEST_CASE("inventory: categories and search") {
    const Item& sword = catalogue()[itemIndex("Starfall Edge")];
    CHECK(inCategory(sword.kind, Category::All));
    CHECK(inCategory(sword.kind, Category::Weapons));
    CHECK_FALSE(inCategory(sword.kind, Category::Armour));
    CHECK(categoryOf(Kind::Ring) == Category::Jewellery);
    CHECK(categoryOf(Kind::Herb) == Category::Crafting);
    CHECK(matchesSearch(sword, ""));
    CHECK(matchesSearch(sword, "STAR"));
    CHECK(matchesSearch(sword, "sword"));  // the kind's name
    CHECK_FALSE(matchesSearch(sword, "ring"));
}

TEST_CASE("inventory: the comparison lists the stats either item has") {
    const Item& star = catalogue()[itemIndex("Starfall Edge")];
    const Item& iron = catalogue()[itemIndex("Ironbark Longsword")];
    const std::vector<StatLine> lines = compare(star, &iron);
    REQUIRE(lines.size() == 3);
    CHECK(lines[0].stat == Stat::Attack);
    CHECK(lines[0].value == 52);
    CHECK(lines[0].delta == 18);
    CHECK(lines[1].stat == Stat::Strength);
    CHECK(lines[1].delta == 4);
    CHECK(lines[2].stat == Stat::Crit);
    CHECK(lines[2].delta == 5);
    // Against nothing worn, every stat is a gain; a stat only the worn item has is a loss.
    for (const StatLine& l : compare(star, nullptr)) CHECK(l.delta == l.value);
    const Item& rapier = catalogue()[itemIndex("Duelist's Rapier")];
    const std::vector<StatLine> vs = compare(rapier, &iron);
    const auto strength = std::ranges::find(vs, Stat::Strength, &StatLine::stat);
    REQUIRE(strength != vs.end());
    CHECK(strength->value == 0);
    CHECK(strength->delta == -8);
}

TEST_CASE("inventory: the character's figures follow the worn items") {
    const Inventory inv = openingInventory();
    const Derived d = derive(hero(), inv.equippedStats());
    CHECK(d.total[Stat::Vitality] == hero().base[Stat::Vitality] + inv.equippedStats()[Stat::Vitality]);
    CHECK(d.maxHealth == 400 + 12 * d.total[Stat::Vitality]);
    CHECK(d.attackPower == d.total[Stat::Attack] + 2 * d.total[Stat::Strength] + d.total[Stat::Agility]);
    Vitals v = openingVitals(d);
    CHECK(v.health < d.maxHealth);
    v.apply({.health = 100000, .mana = 5, .xp = 100000}, d, hero().xpToNext);
    CHECK(v.health == d.maxHealth);
    CHECK(v.xp == hero().xpToNext);
    CHECK(itemPower(catalogue()[itemIndex("Starfall Edge")]) > itemPower(catalogue()[itemIndex("Gutter Shiv")]));
}
