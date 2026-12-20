#include "items.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace inventory {

namespace {

struct ItemSpec {
    std::string_view name;
    Kind kind;
    Rarity rarity;
    int level;
    std::array<int, kStats> stats;  // attack, armour, strength, agility, intellect, vitality, crit
    int value, maxStack;
    Restore restore;
    std::string_view flavour;
    std::uint32_t primary, accent;  // 0xRRGGBB
};

using K = Kind;
using R = Rarity;

// Every name and line is made up for this example. The first nine are worn at the start, the
// rest fill the bag (openingInventory places them).
const std::array<ItemSpec, 50> kItems{{
    // Worn.
    {"Warden's Visor", K::Helm, R::Rare, 22, {0, 34, 6, 0, 0, 8, 0}, 120, 1, {},
     "Its slit has watched over three border forts.", 0x9AA4B1, 0x4FA3FF},
    {"Tidecaller Pendant", K::Amulet, R::Epic, 23, {0, 0, 0, 0, 14, 6, 2}, 260, 1, {},
     "Hums like a shell held to the ear.", 0xD9B45A, 0x3FD0C9},
    {"Ashen Brigandine", K::Cuirass, R::Uncommon, 20, {0, 52, 4, 2, 0, 6, 0}, 90, 1, {},
     "Scorched rivets, honest plates.", 0x7A6A5A, 0xB0472F},
    {"Riverstride Greaves", K::Greaves, R::Common, 18, {0, 28, 0, 3, 0, 2, 0}, 35, 1, {},
     "Dry feet, mostly.", 0x6E7B85, 0x8C6A3F},
    {"Gauntlets of the Kiln", K::Gloves, R::Rare, 22, {4, 18, 7, 0, 0, 0, 1}, 115, 1, {},
     "Still warm from the forge that made them.", 0x8A5A3C, 0xFF7A2E},
    {"Duskwalker Boots", K::Boots, R::Uncommon, 19, {0, 16, 0, 6, 0, 0, 0}, 60, 1, {},
     "Soft soles for long evenings.", 0x4E3B2E, 0x6FD36B},
    {"Band of Quiet Stars", K::Ring, R::Rare, 21, {0, 0, 0, 0, 8, 0, 2}, 140, 1, {},
     "Cool to the touch, even at noon.", 0xC8CCD4, 0x7FB8FF},
    {"Ironbark Longsword", K::Sword, R::Rare, 21, {34, 0, 8, 0, 0, 0, 1}, 150, 1, {},
     "Its grip is wrapped in bark that never rots.", 0xC9D1D9, 0x7A5230},
    {"Gildedge Buckler", K::Shield, R::Uncommon, 19, {0, 30, 0, 0, 0, 5, 0}, 70, 1, {},
     "The gilt is mostly dents now.", 0x8C6A3F, 0xE0C068},
    // Weapons.
    {"Starfall Edge", K::Sword, R::Legendary, 30, {52, 0, 12, 0, 0, 0, 6}, 480, 1, {},
     "Forged from the heart of a fallen star, it still remembers the sky.", 0xE6EEF8, 0xFFB347},
    {"Wyrmtooth Cleaver", K::Axe, R::Epic, 27, {46, 0, 14, 0, 0, 0, 2}, 320, 1, {},
     "The edge is a single tooth, set in black iron.", 0xB8B0A0, 0xA43C3C},
    {"Hollowmere Staff", K::Staff, R::Epic, 26, {28, 0, 0, 0, 22, 4, 0}, 300, 1, {},
     "Mist gathers at its head on still mornings.", 0x6B4A2F, 0x9B6BFF},
    {"Thornwhisper Bow", K::Bow, R::Rare, 23, {30, 0, 0, 10, 0, 0, 3}, 160, 1, {},
     "The string sings a note only birds can hear.", 0x7A5A36, 0x6FD36B},
    {"Gutter Shiv", K::Dagger, R::Common, 12, {14, 0, 0, 3, 0, 0, 1}, 12, 1, {},
     "Cheap, quick and easy to lose.", 0x9AA0A6, 0x5A4632},
    {"Militia Hatchet", K::Axe, R::Common, 10, {16, 0, 3, 0, 0, 0, 0}, 10, 1, {},
     "Standard issue. Chops wood and worse.", 0x8F969C, 0x6B4A2F},
    {"Emberline Dagger", K::Dagger, R::Uncommon, 20, {22, 0, 0, 6, 0, 0, 2}, 55, 1, {},
     "A thread of fire runs along the fuller.", 0xB9C2CC, 0xFF7A2E},
    {"Saltmarsh Sabre", K::Sword, R::Uncommon, 18, {26, 0, 5, 2, 0, 0, 0}, 48, 1, {},
     "Curved for the deck of a rolling ship.", 0xAEB8C2, 0x3F7FBF},
    {"Bulwark of Dawn", K::Shield, R::Epic, 26, {0, 58, 6, 0, 0, 12, 0}, 290, 1, {},
     "Sunrise is painted on it, and never fades.", 0xE8D9A8, 0xFFD36B},
    {"Grimoire of Lanterns", K::Tome, R::Rare, 22, {0, 0, 0, 0, 16, 0, 2}, 140, 1, {},
     "Each page glows faintly when read aloud.", 0x5A2F4A, 0xFFD36B},
    {"Pilgrim's Walking Staff", K::Staff, R::Common, 8, {10, 0, 0, 0, 4, 2, 0}, 8, 1, {},
     "Worn smooth by a thousand miles.", 0x8A6A44, 0xA0A0A0},
    {"Duelist's Rapier", K::Sword, R::Rare, 24, {36, 0, 0, 8, 0, 0, 3}, 150, 1, {},
     "Light enough to write your name with.", 0xD9DEE4, 0xC9A54A},
    {"Ashwood Longbow", K::Bow, R::Common, 14, {20, 0, 0, 4, 0, 0, 0}, 14, 1, {},
     "Plain, straight and reliable.", 0x8A6A44, 0xA0A0A0},
    // Armour.
    {"Crown of Cinders", K::Helm, R::Legendary, 30, {0, 46, 10, 0, 8, 14, 2}, 450, 1, {},
     "Its embers have burned since the old kingdom fell.", 0x3A3030, 0xFF5A1F},
    {"Moth-Silk Hood", K::Hood, R::Uncommon, 19, {0, 12, 0, 4, 8, 0, 0}, 50, 1, {},
     "Woven at night, by patient hands.", 0x6A6F8C, 0xC9B6E4},
    {"Lantern-Keeper's Robe", K::Robe, R::Rare, 22, {0, 26, 0, 0, 16, 6, 0}, 130, 1, {},
     "Smells faintly of lamp oil and old books.", 0x3C4A7A, 0xFFD36B},
    {"Scaleguard Cuirass", K::Cuirass, R::Epic, 26, {0, 78, 8, 0, 0, 12, 0}, 310, 1, {},
     "Each scale was shed willingly, or so it is said.", 0x3F6B5A, 0xC9E86B},
    {"Patched Leather Vest", K::Cuirass, R::Common, 9, {0, 20, 0, 2, 0, 1, 0}, 9, 1, {},
     "More patch than vest.", 0x7A5A3C, 0x5A4632},
    {"Frostbitten Mitts", K::Gloves, R::Uncommon, 17, {0, 12, 0, 3, 3, 0, 0}, 40, 1, {},
     "Rimed with a frost that never melts.", 0x9FC4D9, 0xE8F4FF},
    {"Stormrunner Greaves", K::Greaves, R::Epic, 27, {0, 44, 0, 10, 0, 8, 1}, 290, 1, {},
     "They crackle before rain.", 0x5A6E8C, 0x7FD4FF},
    {"Bogtrotter Boots", K::Boots, R::Common, 11, {0, 10, 0, 2, 0, 0, 0}, 8, 1, {},
     "Waterproof, if you are lucky.", 0x5A4A3A, 0x6E7B4A},
    {"Sunwarden Sabatons", K::Boots, R::Rare, 23, {0, 26, 4, 4, 0, 4, 0}, 125, 1, {},
     "They leave warm footprints in the snow.", 0xC9A54A, 0xFFE9A0},
    {"Ironclad Helm", K::Helm, R::Common, 12, {0, 18, 2, 0, 0, 2, 0}, 11, 1, {},
     "Heavy, dented and dependable.", 0x8F969C, 0x5A5F66},
    {"Wolfpelt Gloves", K::Gloves, R::Common, 10, {0, 8, 2, 1, 0, 0, 0}, 7, 1, {},
     "Warm, and only a little itchy.", 0x7A6A5A, 0xBFB4A6},
    // Jewellery.
    {"Ring of the Ninth Tide", K::Ring, R::Legendary, 29, {0, 0, 6, 6, 10, 6, 4}, 420, 1, {},
     "Turn it and you hear the sea come in.", 0xE0C068, 0x3FD0C9},
    {"Copper Signet", K::Ring, R::Common, 8, {0, 0, 2, 0, 0, 1, 0}, 6, 1, {},
     "The crest has worn away.", 0xC07A4A, 0x8C4A2A},
    {"Verdant Loop", K::Ring, R::Uncommon, 18, {0, 0, 0, 4, 0, 4, 0}, 45, 1, {},
     "A sprig of green grows from the band.", 0xB8C0C8, 0x6FD36B},
    {"Choker of Embers", K::Amulet, R::Rare, 22, {4, 0, 6, 0, 0, 0, 3}, 135, 1, {},
     "It glows brighter in a fight.", 0x2E2A2A, 0xFF7A2E},
    {"Bone Charm", K::Amulet, R::Common, 9, {0, 0, 0, 0, 2, 2, 0}, 6, 1, {},
     "Rattles when danger is near. Also when walking.", 0xE8DFC8, 0x8C7A5A},
    // Supplies.
    {"Draught of Mending", K::Potion, R::Common, 1, {}, 5, 20, {180, 0, 0},
     "Restores 180 health.", 0xC8D0D8, 0xE0384A},
    {"Phial of Clear Mind", K::Potion, R::Uncommon, 1, {}, 9, 20, {0, 120, 0},
     "Restores 120 mana.", 0xC8D0D8, 0x3F7FFF},
    {"Elixir of the Long Night", K::Elixir, R::Rare, 1, {}, 40, 5, {300, 200, 0},
     "Restores 300 health and 200 mana.", 0xC8D0D8, 0xB86BFF},
    {"Scroll of Insight", K::Scroll, R::Uncommon, 1, {}, 25, 10, {0, 0, 400},
     "Grants 400 experience.", 0xE8DCB8, 0xB0472F},
    {"Traveller's Bread", K::Bread, R::Common, 1, {}, 2, 20, {60, 0, 0},
     "Restores 60 health.", 0xD9A45A, 0x8C5A2A},
    {"Scroll of Homeward Path", K::Scroll, R::Common, 1, {}, 10, 10, {0, 0, 100},
     "Grants 100 experience.", 0xE8DCB8, 0x3F7FBF},
    // Crafting materials.
    {"Moonstone Shard", K::Gem, R::Rare, 1, {}, 18, 50, {},
     "Used in enchanting.", 0xC9D6FF, 0xFFFFFF},
    {"Raw Silverite Ore", K::Ore, R::Common, 1, {}, 3, 50, {},
     "Used in smithing.", 0x6E6A66, 0xD8E0E8},
    {"Wyrmroot", K::Herb, R::Uncommon, 1, {}, 6, 50, {},
     "Used in alchemy.", 0x4A7A3A, 0xB86BFF},
    {"Glimmer Opal", K::Gem, R::Epic, 1, {}, 80, 50, {},
     "Used in jewelcrafting.", 0xF0E6FF, 0xFF9AD6},
    {"Emberbloom", K::Herb, R::Common, 1, {}, 2, 50, {},
     "Used in alchemy.", 0x5A8A3A, 0xFF7A2E},
    {"Starsteel Nugget", K::Ore, R::Legendary, 1, {}, 200, 20, {},
     "Used in master smithing.", 0x9FB8D9, 0xFFE9A0},
}};

constexpr std::size_t kWornItems = 9;

// The bag at the start: an item name per cell, empty for a free cell (7 free).
constexpr std::array<std::string_view, kBagSlots> kOpeningBag{{
    "Hollowmere Staff", "Draught of Mending", "Starfall Edge", "Moth-Silk Hood", "Copper Signet",
    "Scaleguard Cuirass", "Raw Silverite Ore", "Thornwhisper Bow",
    "Gutter Shiv", "Ring of the Ninth Tide", "Bogtrotter Boots", "Phial of Clear Mind", "Wyrmroot", "",
    "Lantern-Keeper's Robe", "Militia Hatchet",
    "Glimmer Opal", "Saltmarsh Sabre", "Crown of Cinders", "Traveller's Bread", "Frostbitten Mitts",
    "Bulwark of Dawn", "Bone Charm", "Emberline Dagger",
    "Moonstone Shard", "Patched Leather Vest", "Duelist's Rapier", "Choker of Embers", "Stormrunner Greaves",
    "Scroll of Insight", "", "Ironclad Helm",
    "Pilgrim's Walking Staff", "Wolfpelt Gloves", "Emberbloom", "Wyrmtooth Cleaver", "Verdant Loop",
    "Elixir of the Long Night", "Sunwarden Sabatons", "Grimoire of Lanterns",
    "Ashwood Longbow", "Starsteel Nugget", "", "Scroll of Homeward Path", "", "", "", "",
}};

// Stack sizes at the start.
int openingCount(std::string_view name) {
    constexpr std::array<std::pair<std::string_view, int>, 10> kCounts{{
        {"Draught of Mending", 6},  {"Phial of Clear Mind", 3}, {"Elixir of the Long Night", 2},
        {"Scroll of Insight", 2},   {"Traveller's Bread", 8},   {"Moonstone Shard", 12},
        {"Raw Silverite Ore", 20},  {"Wyrmroot", 7},            {"Glimmer Opal", 2},
        {"Emberbloom", 9},
    }};
    for (const auto& [n, c] : kCounts)
        if (n == name) return c;
    return 1;
}

wb::Color rgb(std::uint32_t c) {
    return {static_cast<std::uint8_t>(c >> 16), static_cast<std::uint8_t>(c >> 8), static_cast<std::uint8_t>(c), 255};
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

}  // namespace

Stats& Stats::operator+=(const Stats& o) {
    for (std::size_t i = 0; i < kStats; ++i) v[i] += o.v[i];
    return *this;
}

const char* rarityName(Rarity r) {
    constexpr std::array<const char*, kRarities> k{"Common", "Uncommon", "Rare", "Epic", "Legendary"};
    return k[static_cast<std::size_t>(r)];
}

const char* kindName(Kind k) {
    constexpr std::array<const char*, kKinds> n{
        "Sword",  "Axe",     "Staff", "Bow",    "Dagger", "Shield", "Tome", "Helm",
        "Hood",   "Amulet",  "Cuirass", "Robe", "Gloves", "Greaves", "Boots", "Ring",
        "Potion", "Elixir",  "Scroll", "Food",  "Gem",    "Ore",    "Herb",
    };
    return n[static_cast<std::size_t>(k)];
}

const char* slotName(Slot s) {
    constexpr std::array<const char*, kSlots> n{"Head",  "Neck",   "Chest",  "Legs",      "Hands",
                                                "Feet",  "Ring",   "Ring",   "Main hand", "Off hand"};
    return n[static_cast<std::size_t>(s)];
}

const char* categoryName(Category c) {
    constexpr std::array<const char*, kCategories> n{"All", "Weapons", "Armour", "Jewellery", "Supplies", "Crafting"};
    return n[static_cast<std::size_t>(c)];
}

const char* statName(Stat s) {
    constexpr std::array<const char*, kStats> n{"Attack", "Armour", "Strength", "Agility", "Intellect", "Vitality",
                                                "Critical strike"};
    return n[static_cast<std::size_t>(s)];
}

const char* sortKeyName(SortKey k) {
    constexpr std::array<const char*, kSortKeys> n{"Rarity", "Type", "Name", "Level"};
    return n[static_cast<std::size_t>(k)];
}

wb::Color rarityColor(Rarity r) {
    constexpr std::array<std::uint32_t, kRarities> c{0xC9C2B4, 0x6FD36B, 0x4FA3FF, 0xB86BFF, 0xFF9A2E};
    return rgb(c[static_cast<std::size_t>(r)]);
}

Category categoryOf(Kind k) {
    switch (k) {
    case K::Sword:
    case K::Axe:
    case K::Staff:
    case K::Bow:
    case K::Dagger:
    case K::Shield:
    case K::Tome: return Category::Weapons;
    case K::Helm:
    case K::Hood:
    case K::Cuirass:
    case K::Robe:
    case K::Gloves:
    case K::Greaves:
    case K::Boots: return Category::Armour;
    case K::Amulet:
    case K::Ring: return Category::Jewellery;
    case K::Potion:
    case K::Elixir:
    case K::Scroll:
    case K::Bread: return Category::Supplies;
    case K::Gem:
    case K::Ore:
    case K::Herb: return Category::Crafting;
    }
    return Category::Crafting;
}

bool inCategory(Kind k, Category c) { return c == Category::All || categoryOf(k) == c; }

std::optional<Slot> homeSlot(Kind k) {
    switch (k) {
    case K::Sword:
    case K::Axe:
    case K::Staff:
    case K::Bow:
    case K::Dagger: return Slot::MainHand;
    case K::Shield:
    case K::Tome: return Slot::OffHand;
    case K::Helm:
    case K::Hood: return Slot::Head;
    case K::Amulet: return Slot::Neck;
    case K::Cuirass:
    case K::Robe: return Slot::Chest;
    case K::Gloves: return Slot::Hands;
    case K::Greaves: return Slot::Legs;
    case K::Boots: return Slot::Feet;
    case K::Ring: return Slot::Ring1;
    default: return std::nullopt;
    }
}

bool fits(Kind k, Slot s) {
    const std::optional<Slot> home = homeSlot(k);
    if (!home) return false;
    if (*home == Slot::Ring1) return s == Slot::Ring1 || s == Slot::Ring2;
    return *home == s;
}

bool twoHanded(Kind k) { return k == K::Staff || k == K::Bow; }

bool usable(Kind k) { return categoryOf(k) == Category::Supplies; }

int itemPower(const Item& item) {
    const Stats& s = item.stats;
    return s[Stat::Attack] + s[Stat::Armour] +
           2 * (s[Stat::Strength] + s[Stat::Agility] + s[Stat::Intellect] + s[Stat::Vitality]) + 3 * s[Stat::Crit] +
           item.level;
}

bool matchesSearch(const Item& item, std::string_view query) {
    if (query.empty()) return true;
    const std::string q = lower(query);
    return lower(item.name).find(q) != std::string::npos || lower(kindName(item.kind)).find(q) != std::string::npos;
}

const std::vector<Item>& catalogue() {
    static const std::vector<Item> items = [] {
        std::vector<Item> v;
        v.reserve(kItems.size());
        for (const ItemSpec& s : kItems)
            v.push_back(Item{.name = std::string(s.name),
                             .kind = s.kind,
                             .rarity = s.rarity,
                             .level = s.level,
                             .stats = Stats{s.stats},
                             .value = s.value,
                             .maxStack = s.maxStack,
                             .restore = s.restore,
                             .flavour = std::string(s.flavour),
                             .primary = rgb(s.primary),
                             .accent = rgb(s.accent)});
        return v;
    }();
    return items;
}

std::size_t itemIndex(std::string_view name) {
    const std::vector<Item>& c = catalogue();
    for (std::size_t i = 0; i < c.size(); ++i)
        if (c[i].name == name) return i;
    throw std::out_of_range("no item called '" + std::string(name) + "'");
}

// --- Inventory -----------------------------------------------------------------------------

const std::optional<Entry>& Inventory::at(Loc l) const { return l.isBag() ? bag_.at(l.index) : equip_.at(l.index); }

std::optional<Entry>& Inventory::slot(Loc l) { return l.isBag() ? bag_.at(l.index) : equip_.at(l.index); }

const Item* Inventory::itemAt(Loc l) const {
    const std::optional<Entry>& e = at(l);
    return e ? &catalogue()[e->item] : nullptr;
}

std::optional<std::size_t> Inventory::firstFreeCell() const {
    for (std::size_t i = 0; i < kBagSlots; ++i)
        if (!bag_[i]) return i;
    return std::nullopt;
}

std::optional<Inventory::Plan> Inventory::plan(Loc from, Loc to) const {
    // Worked out on a copy: the move, then the hands rule; refused when either has no room.
    Inventory c = *this;
    const bool inRange = (from.isBag() ? from.index < kBagSlots : from.index < kSlots) &&
                         (to.isBag() ? to.index < kBagSlots : to.index < kSlots);
    if (!inRange || from == to) return std::nullopt;
    std::optional<Entry>& src = c.slot(from);
    if (!src) return std::nullopt;
    const Item& item = catalogue()[src->item];
    if (!to.isBag() && !fits(item.kind, to.slot())) return std::nullopt;
    std::optional<Entry>& dst = c.slot(to);
    Plan p{.landed = to, .displacedHand = std::nullopt, .toFreeCell = false};
    if (dst && dst->item == src->item && item.maxStack > 1 && from.isBag() && to.isBag()) {
        const int n = std::min(item.maxStack - dst->count, src->count);
        if (n > 0) {
            dst->count += n;
            src->count -= n;
            if (src->count == 0) src.reset();
        } else {
            std::swap(src, dst);
        }
    } else if (dst && !from.isBag() && !fits(catalogue()[dst->item].kind, from.slot())) {
        // An equipped item dropped on a bag cell whose item cannot be worn there: it goes to the
        // first free cell instead.
        if (!to.isBag()) return std::nullopt;
        const std::optional<std::size_t> cell = c.firstFreeCell();
        if (!cell) return std::nullopt;
        c.bag_[*cell] = src;
        src.reset();
        p.landed = Loc::bag(*cell);
        p.toFreeCell = true;
    } else {
        std::swap(src, dst);
    }
    // Two hands: a two-handed weapon and an off-hand item cannot both be worn; the one not just
    // placed goes to a free cell.
    std::optional<Entry>& main = c.equip_[static_cast<std::size_t>(Slot::MainHand)];
    std::optional<Entry>& off = c.equip_[static_cast<std::size_t>(Slot::OffHand)];
    if (main && off && twoHanded(catalogue()[main->item].kind)) {
        const Slot displaced = p.landed == Loc::equip(Slot::OffHand) ? Slot::MainHand : Slot::OffHand;
        const std::optional<std::size_t> cell = c.firstFreeCell();
        if (!cell) return std::nullopt;
        std::optional<Entry>& d = c.equip_[static_cast<std::size_t>(displaced)];
        c.bag_[*cell] = d;
        d.reset();
        p.displacedHand = Loc::bag(*cell);
    }
    return p;
}

bool Inventory::canMove(Loc from, Loc to) const { return plan(from, to).has_value(); }

std::optional<Loc> Inventory::move(Loc from, Loc to) {
    const std::optional<Plan> p = plan(from, to);
    if (!p) return std::nullopt;
    // Apply the same steps for real (plan() checked every one).
    std::optional<Entry>& src = slot(from);
    std::optional<Entry>& dst = slot(to);
    const Item& item = catalogue()[src->item];
    if (dst && dst->item == src->item && item.maxStack > 1 && from.isBag() && to.isBag()) {
        const int n = std::min(item.maxStack - dst->count, src->count);
        if (n > 0) {
            dst->count += n;
            src->count -= n;
            if (src->count == 0) src.reset();
        } else {
            std::swap(src, dst);
        }
    } else if (p->toFreeCell) {
        bag_[p->landed.index] = src;
        src.reset();
    } else {
        std::swap(src, dst);
    }
    if (p->displacedHand) {
        const Slot displaced = p->landed == Loc::equip(Slot::OffHand) ? Slot::MainHand : Slot::OffHand;
        std::optional<Entry>& d = equip_[static_cast<std::size_t>(displaced)];
        bag_[p->displacedHand->index] = d;
        d.reset();
    }
    return p->landed;
}

std::optional<Slot> Inventory::equipTarget(Loc from) const {
    if (!from.isBag() || from.index >= kBagSlots) return std::nullopt;
    const Item* item = itemAt(from);
    if (!item) return std::nullopt;
    const std::optional<Slot> home = homeSlot(item->kind);
    if (!home) return std::nullopt;
    if (*home == Slot::Ring1 && equip_[static_cast<std::size_t>(Slot::Ring1)] &&
        !equip_[static_cast<std::size_t>(Slot::Ring2)])
        return Slot::Ring2;
    return home;
}

std::optional<Loc> Inventory::equip(Loc from) {
    const std::optional<Slot> s = equipTarget(from);
    if (!s) return std::nullopt;
    return move(from, Loc::equip(*s));
}

std::optional<Loc> Inventory::unequip(Slot s) {
    const std::optional<std::size_t> cell = firstFreeCell();
    if (!cell || !equip_[static_cast<std::size_t>(s)]) return std::nullopt;
    return move(Loc::equip(s), Loc::bag(*cell));
}

std::optional<Entry> Inventory::take(Loc from) {
    std::optional<Entry>& e = slot(from);
    std::optional<Entry> out = e;
    e.reset();
    return out;
}

std::optional<Restore> Inventory::use(Loc from) {
    std::optional<Entry>& e = slot(from);
    if (!e) return std::nullopt;
    const Item& item = catalogue()[e->item];
    if (!usable(item.kind)) return std::nullopt;
    if (--e->count <= 0) e.reset();
    return item.restore;
}

bool Inventory::put(Entry e, std::optional<std::size_t> cell) {
    if (cell && *cell < kBagSlots && !bag_[*cell]) {
        bag_[*cell] = e;
        return true;
    }
    const std::optional<std::size_t> free = firstFreeCell();
    if (!free) return false;
    bag_[*free] = e;
    return true;
}

bool sortsBefore(const Item& a, const Item& b, SortKey k) {
    const auto rar = [](const Item& i) { return -static_cast<int>(i.rarity); };
    const auto cat = [](const Item& i) { return static_cast<int>(categoryOf(i.kind)); };
    const auto kind = [](const Item& i) { return static_cast<int>(i.kind); };
    switch (k) {
    case SortKey::Rarity:
        return std::tuple(rar(a), cat(a), kind(a), std::string_view(a.name)) <
               std::tuple(rar(b), cat(b), kind(b), std::string_view(b.name));
    case SortKey::Type:
        return std::tuple(cat(a), kind(a), rar(a), std::string_view(a.name)) <
               std::tuple(cat(b), kind(b), rar(b), std::string_view(b.name));
    case SortKey::Name: return std::tuple(std::string_view(a.name), rar(a)) < std::tuple(std::string_view(b.name), rar(b));
    case SortKey::Level:
        return std::tuple(-a.level, rar(a), std::string_view(a.name)) <
               std::tuple(-b.level, rar(b), std::string_view(b.name));
    }
    return false;
}

void Inventory::sort(SortKey k) {
    std::vector<Entry> items;
    for (const std::optional<Entry>& e : bag_)
        if (e) items.push_back(*e);
    std::stable_sort(items.begin(), items.end(), [k](const Entry& a, const Entry& b) {
        return sortsBefore(catalogue()[a.item], catalogue()[b.item], k);
    });
    bag_.fill(std::nullopt);
    for (std::size_t i = 0; i < items.size(); ++i) bag_[i] = items[i];
}

bool Inventory::sortedBy(SortKey k) const {
    bool seenFree = false;
    const Item* previous = nullptr;
    for (const std::optional<Entry>& e : bag_) {
        if (!e) {
            seenFree = true;
            continue;
        }
        if (seenFree) return false;
        const Item& item = catalogue()[e->item];
        if (previous && sortsBefore(item, *previous, k)) return false;
        previous = &item;
    }
    return true;
}

std::size_t Inventory::bagCount() const {
    return static_cast<std::size_t>(std::ranges::count_if(bag_, [](const auto& e) { return e.has_value(); }));
}

std::size_t Inventory::itemTotal() const {
    std::size_t n = 0;
    for (const auto& e : bag_)
        if (e) n += static_cast<std::size_t>(e->count);
    for (const auto& e : equip_)
        if (e) n += static_cast<std::size_t>(e->count);
    return n;
}

Stats Inventory::equippedStats() const {
    Stats s;
    for (const auto& e : equip_)
        if (e) s += catalogue()[e->item].stats;
    return s;
}

int Inventory::gearPower() const {
    int p = 0;
    for (const auto& e : equip_)
        if (e) p += itemPower(catalogue()[e->item]);
    return p;
}

Inventory openingInventory() {
    Inventory inv;
    for (std::size_t i = 0; i < kWornItems; ++i) {
        const Kind k = kItems[i].kind;
        const Slot s = *homeSlot(k);
        inv.put(Entry{i, 1});
        const std::optional<Loc> placed = inv.move(Loc::bag(0), Loc::equip(s));
        if (!placed) throw std::logic_error("the opening equipment does not fit");
    }
    for (std::size_t cell = 0; cell < kBagSlots; ++cell) {
        if (kOpeningBag[cell].empty()) continue;
        inv.put(Entry{itemIndex(kOpeningBag[cell]), openingCount(kOpeningBag[cell])}, cell);
    }
    return inv;
}

// --- Comparison ----------------------------------------------------------------------------

std::vector<StatLine> compare(const Item& item, const Item* worn) {
    std::vector<StatLine> lines;
    for (std::size_t i = 0; i < kStats; ++i) {
        const auto s = static_cast<Stat>(i);
        const int mine = item.stats[s], theirs = worn ? worn->stats[s] : 0;
        if (mine != 0 || theirs != 0) lines.push_back({s, mine, mine - theirs});
    }
    return lines;
}

// --- The character -------------------------------------------------------------------------

const Character& hero() {
    static const Character c{.name = "Seren Ashvale",
                             .calling = "Spellblade",
                             .homeland = "Hollowmere",
                             .level = 24,
                             .base = Stats{{10, 10, 18, 16, 20, 18, 0}},
                             .xp = 18450,
                             .xpToNext = 26000};
    return c;
}

Derived derive(const Character& c, const Stats& worn) {
    Derived d;
    d.total = c.base;
    d.total += worn;
    const Stats& t = d.total;
    d.maxHealth = 400 + 12 * t[Stat::Vitality];
    d.maxMana = 200 + 9 * t[Stat::Intellect];
    d.attackPower = t[Stat::Attack] + 2 * t[Stat::Strength] + t[Stat::Agility];
    d.spellPower = 3 * t[Stat::Intellect] + t[Stat::Attack] / 4;
    d.defence = t[Stat::Armour] + t[Stat::Agility] / 2;
    d.dodgePercent = 3 + t[Stat::Agility] / 6;
    d.critPercent = 5 + t[Stat::Crit] + t[Stat::Agility] / 10;
    return d;
}

void Vitals::clamp(const Derived& d, int xpToNext) {
    health = std::clamp(health, 0, d.maxHealth);
    mana = std::clamp(mana, 0, d.maxMana);
    xp = std::clamp(xp, 0, xpToNext);
}

void Vitals::apply(const Restore& r, const Derived& d, int xpToNext) {
    health += r.health;
    mana += r.mana;
    xp += r.xp;
    clamp(d, xpToNext);
}

Vitals openingVitals(const Derived& d) {
    return {.health = d.maxHealth * 82 / 100, .mana = d.maxMana * 64 / 100, .xp = hero().xp};
}

}  // namespace inventory
