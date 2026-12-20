// The inventory's GPU-free core: the invented item catalogue (a fixed table of fantasy items), the
// bag and the equipment with their placement rules, the character's stats, the comparison a
// tooltip shows, sorting and filtering. Nothing here draws or reads a file;
// tests/examples/inventory checks it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/color.hpp>

namespace inventory {

// --- Items ---------------------------------------------------------------------------------

enum class Rarity : std::uint8_t { Common, Uncommon, Rare, Epic, Legendary };
inline constexpr std::size_t kRarities = 5;

// What an item is: its icon's shape, where it can be worn and its category.
enum class Kind : std::uint8_t {
    Sword, Axe, Staff, Bow, Dagger,  // main hand (Staff and Bow take both hands)
    Shield, Tome,                    // off hand
    Helm, Hood, Amulet, Cuirass, Robe, Gloves, Greaves, Boots, Ring,
    Potion, Elixir, Scroll, Bread,   // supplies: used up
    Gem, Ore, Herb,                  // crafting materials
};
inline constexpr std::size_t kKinds = 23;

// The paper-doll's slots, in the order the doll lays them out: the left column, the right
// column, then the weapons under the figure.
enum class Slot : std::uint8_t { Head, Neck, Chest, Legs, Hands, Feet, Ring1, Ring2, MainHand, OffHand };
inline constexpr std::size_t kSlots = 10;

// The bag's category tabs, in tab order.
enum class Category : std::uint8_t { All, Weapons, Armour, Jewellery, Supplies, Crafting };
inline constexpr std::size_t kCategories = 6;

enum class Stat : std::uint8_t { Attack, Armour, Strength, Agility, Intellect, Vitality, Crit };
inline constexpr std::size_t kStats = 7;

struct Stats {
    std::array<int, kStats> v{};
    int operator[](Stat s) const { return v[static_cast<std::size_t>(s)]; }
    int& operator[](Stat s) { return v[static_cast<std::size_t>(s)]; }
    Stats& operator+=(const Stats& o);
    friend bool operator==(const Stats&, const Stats&) = default;
};

// What using a supply restores.
struct Restore {
    int health = 0, mana = 0, xp = 0;
};

struct Item {
    std::string name;
    Kind kind = Kind::Sword;
    Rarity rarity = Rarity::Common;
    int level = 1;
    Stats stats;
    int value = 0;     // salvage value per unit, in gold
    int maxStack = 1;  // more than 1: a stackable supply or material
    Restore restore;
    std::string flavour;
    // The icon's colours: its main material and its accent (a gem, a trim, the liquid).
    wb::Color primary, accent;
};

const char* rarityName(Rarity r);
const char* kindName(Kind k);
const char* slotName(Slot s);
const char* categoryName(Category c);
const char* statName(Stat s);
// The rarity's colour (names, glows); the theme's rarity tags use the same values.
wb::Color rarityColor(Rarity r);

Category categoryOf(Kind k);
bool inCategory(Kind k, Category c);
// Whether an item of this kind can be worn in the slot (a ring in either ring slot).
bool fits(Kind k, Slot s);
// The slot an item of this kind is worn in first (Ring1 for rings); nullopt for supplies and
// materials.
std::optional<Slot> homeSlot(Kind k);
bool twoHanded(Kind k);
bool usable(Kind k);
// A single number for an item's strength: its stats weighted (attack and armour count fully,
// attributes twice, crit three times) plus its level.
int itemPower(const Item& item);
// Case-insensitive (ASCII) search: the query is found in the item's name or its kind's name.
// An empty query matches everything.
bool matchesSearch(const Item& item, std::string_view query);

// The whole catalogue: every item is invented for this example.
const std::vector<Item>& catalogue();
// The index of the item called `name`; throws std::out_of_range when there is none.
std::size_t itemIndex(std::string_view name);

// --- The bag and the equipment -------------------------------------------------------------

inline constexpr std::size_t kBagSlots = 48;

// A stack in a bag cell or an equipment slot: the catalogue index and how many.
struct Entry {
    std::size_t item = 0;
    int count = 1;
    friend bool operator==(const Entry&, const Entry&) = default;
};

// A place an item can be: a bag cell or an equipment slot.
struct Loc {
    enum class Area : std::uint8_t { Bag, Equip };
    Area area = Area::Bag;
    std::size_t index = 0;
    static Loc bag(std::size_t i) { return {Area::Bag, i}; }
    static Loc equip(Slot s) { return {Area::Equip, static_cast<std::size_t>(s)}; }
    bool isBag() const { return area == Area::Bag; }
    Slot slot() const { return static_cast<Slot>(index); }
    friend bool operator==(const Loc&, const Loc&) = default;
};

enum class SortKey : std::uint8_t { Rarity, Type, Name, Level };
inline constexpr std::size_t kSortKeys = 4;
const char* sortKeyName(SortKey k);

// The bag (kBagSlots cells) and the ten equipment slots, with the rules for moving items between
// them. Every change goes through move, equip, unequip, take or use, so an item is never copied
// or lost: a refused change leaves everything as it was.
class Inventory {
public:
    Inventory() = default;

    const std::optional<Entry>& at(Loc l) const;
    const Item* itemAt(Loc l) const;
    const Item* equipped(Slot s) const { return itemAt(Loc::equip(s)); }

    // Whether `from`'s item may go to `to`: a bag cell takes anything; an equipment slot takes
    // what fits it; when `to` holds an item that must come back to `from` (a swap with an
    // equipment slot), that item must fit there too; a two-handed weapon also needs room in the
    // bag for the off-hand item it displaces (and an off-hand item for the two-hander). An
    // occupied bag cell with an item that cannot go to an equipment `from` is still a place:
    // the item then lands in the first free cell.
    bool canMove(Loc from, Loc to) const;
    // Moves the item, swapping with what `to` holds (or merging a stack of the same item, up to
    // its maxStack). Returns where the item landed, or nullopt when refused (nothing changes).
    std::optional<Loc> move(Loc from, Loc to);
    // Where equip() would put a bag item: its slot, the free ring slot for a ring (else Ring1).
    std::optional<Slot> equipTarget(Loc from) const;
    // Equips a bag item (swapping the slot's item into its cell).
    std::optional<Loc> equip(Loc from);
    // Moves an equipped item to the first free bag cell.
    std::optional<Loc> unequip(Slot s);
    // Removes the whole stack and returns it (nullopt from an empty place).
    std::optional<Entry> take(Loc from);
    // Uses one of a usable stack; returns what it restores (nullopt when it cannot be used).
    std::optional<Restore> use(Loc from);
    // Puts an entry into a free bag cell (the first, or `cell` when it is free). False when full.
    bool put(Entry e, std::optional<std::size_t> cell = std::nullopt);

    // Reorders the bag by the key (stable; equal items keep their order) with the free cells
    // last. Equal items are not merged.
    void sort(SortKey k);
    bool sortedBy(SortKey k) const;

    std::size_t bagCount() const;   // occupied cells
    std::size_t itemTotal() const;  // units in the bag and worn, stacks counted in full
    std::optional<std::size_t> firstFreeCell() const;
    Stats equippedStats() const;
    int gearPower() const;

private:
    std::optional<Entry>& slot(Loc l);
    // Whether the move is allowed, and with which side effect on the other hand.
    struct Plan {
        Loc landed;
        std::optional<Loc> displacedHand;  // the other hand's item, moved to a free cell
        bool toFreeCell = false;           // the item lands in the first free cell instead
    };
    std::optional<Plan> plan(Loc from, Loc to) const;

    std::array<std::optional<Entry>, kBagSlots> bag_{};
    std::array<std::optional<Entry>, kSlots> equip_{};
};

// Whether a goes before b in the key's order (the order sort() uses).
bool sortsBefore(const Item& a, const Item& b, SortKey k);

// The opening state: nine of the ten slots worn (the second ring is free) and the bag mostly full
// (kOpeningBagItems items of every rarity, a few cells free).
Inventory openingInventory();
inline constexpr std::size_t kOpeningBagItems = 41;
// The bag item the --tooltip flag shows, and its cell.
inline constexpr std::string_view kTooltipItem = "Starfall Edge";

// --- Comparison ----------------------------------------------------------------------------

// One line of a comparison: the item's value of the stat and the change against what is worn.
struct StatLine {
    Stat stat;
    int value = 0;  // the item's
    int delta = 0;  // item - worn
};

// The stats either item has, in Stat order: each with the item's value and the difference from
// `worn` (null: nothing worn there, so the whole value is a gain).
std::vector<StatLine> compare(const Item& item, const Item* worn);

// --- The character -------------------------------------------------------------------------

struct Character {
    std::string name, calling, homeland;
    int level = 1;
    Stats base;
    int xp = 0, xpToNext = 1;
};
const Character& hero();

// What the sheet shows, from the base and the worn stats.
struct Derived {
    Stats total;
    int maxHealth = 0, maxMana = 0;
    int attackPower = 0, spellPower = 0, defence = 0, critPercent = 0, dodgePercent = 0;
};
Derived derive(const Character& c, const Stats& worn);

// The character's current health, mana and experience: using a supply raises them (capped).
struct Vitals {
    int health = 0, mana = 0, xp = 0;
    void apply(const Restore& r, const Derived& d, int xpToNext);
    // Each capped to its maximum (after the maxima fell: a lighter vitality item came off).
    void clamp(const Derived& d, int xpToNext);
};
Vitals openingVitals(const Derived& d);

}  // namespace inventory
