// The inventory's window: building it, and keeping it in step with the inventory (see main.cpp's
// header for the whole example).
#include "screen.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL_stdinc.h>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/context.hpp>
#include <widgetbox/drag_drop.hpp>
#include <widgetbox/effects.hpp>
#include <widgetbox/theme.hpp>

namespace inventory::gui {

namespace {

// The folder of inventory.wbtheme, read in place (WIDGETBOX_THEME_DIR overrides it).
std::string themeDir() {
    if (const char* dir = SDL_getenv("WIDGETBOX_THEME_DIR"); dir && *dir) return dir;
    return WB_INVENTORY_DIR;
}

std::string lowerName(const char* s) {
    std::string out(s);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

// 18450 -> "18,450".
std::string grouped(long long v) {
    std::string digits = std::to_string(v < 0 ? -v : v);
    std::string out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i > 0 && (digits.size() - i) % 3 == 0) out += ',';
        out += digits[i];
    }
    return v < 0 ? "-" + out : out;
}

std::string signedText(int v) { return (v > 0 ? "+" : "") + std::to_string(v); }

constexpr std::string_view kLocFormat = "inventory/loc";

}  // namespace

// --- The generated art ---------------------------------------------------------------------

ArtSet::ArtSet(wb::Context& ctx) : ctx_(ctx) {
    const std::array<std::pair<const char*, art::Image>, 15> named{{
        {"inv/slots", art::slotFrames()},
        {"inv/panel", art::panel()},
        {"inv/tooltip", art::tooltipCard()},
        {"inv/buttons", art::buttons()},
        {"inv/tabs", art::tabs()},
        {"inv/field", art::field()},
        {"inv/bar", art::barTrack()},
        {"inv/fill", art::barFill()},
        {"inv/ring", art::focusRing()},
        {"inv/thumb", art::thumb()},
        {"inv/chevron", art::chevron()},
        {"inv/figure", art::silhouette()},
        {"inv/coin", art::coin()},
        {"inv/crest", art::crest()},
        {"inv/bin", art::binIcon()},
    }};
    for (const auto& [name, im] : named)
        byName_[name] = {make(im), {static_cast<float>(im.w), static_cast<float>(im.h)}};
    for (const Item& item : catalogue()) icons_.push_back(make(art::icon(item)));
    for (std::size_t s = 0; s < kSlots; ++s) glyphs_.push_back(make(art::slotGlyph(static_cast<Slot>(s))));
}

ArtSet::~ArtSet() {
    for (const auto& [name, e] : byName_) ctx_.destroyTexture(e.id);
    for (const wb::TextureId t : icons_) ctx_.destroyTexture(t);
    for (const wb::TextureId t : glyphs_) ctx_.destroyTexture(t);
}

wb::TextureId ArtSet::make(const art::Image& im) {
    const wb::TextureId id = ctx_.createTexture({im.w, im.h, wb::PixelFormat::RGBA8}, im.px);
    if (id == wb::TextureId::Invalid) throw std::runtime_error("cannot create a texture for the inventory's art");
    return id;
}

wb::TextureId ArtSet::id(std::string_view name) const {
    const auto it = byName_.find(name);
    return it == byName_.end() ? wb::TextureId::Invalid : it->second.id;
}

wb::TextureResolver ArtSet::resolver() const {
    // The whole texture at the art's density (the theme's regions and slices are in texels).
    return [this](std::string_view name) -> std::optional<wb::TextureRef> {
        const auto it = byName_.find(name);
        if (it == byName_.end()) return std::nullopt;
        return wb::TextureRef{.texture = it->second.id, .textureSize = it->second.size, .density = kArtDensity};
    };
}

// --- Building ------------------------------------------------------------------------------

Screen::Screen(wb::App& app, const Options& o)
    : app_(app), ctx_(app.context()), win_(app.window()), opts_(o), art_(app.context()) {
    // The art and the resolver before the theme, so its texture() names resolve while it parses.
    ctx_.setTextureResolver(art_.resolver());
    theme_ = &app.loadTheme(themeDir() + "/inventory.wbtheme");
    vitals_ = openingVitals(derive(hero(), inv_.equippedStats()));

    buildCommands();
    // The item cards show for the keyboard and the pad too, as for the pointer's hover.
    win_.setTooltipOnFocus(true);
    shell_ = &win_.root().add<wb::Column>();
    shell_->setPadding({20, 16, 20, 16}).setSpacing(14);
    buildHeader(*shell_);
    body_ = &shell_->add<wb::Row>();
    body_->setSpacing(16);
    body_->layout().stretch = 1;
    body_->layout().preferred.h = 0;  // what the header and the prompt bar leave
    buildSheet();
    buildDoll();
    buildBag(*body_);
    buildPrompts(*shell_);

    compact_ = win_.size().w / ctx_.userScale() < kCompactBelow;
    placeLayout();
    changed(std::nullopt, false);
    conns_.emplace_back(win_.resized.connect([this](wb::Size s) { onResized(s.w / ctx_.userScale()); }));
    conns_.emplace_back(shell_->resized.connect([this](wb::Size s) { onResized(s.w); }));
}

Screen::~Screen() {
    conns_.clear();
    // The slots outlive this screen, and their tooltip factories reach it.
    win_.hideTooltip();
    for (SlotView* s : bag_) s->setTooltipContent({});
    for (SlotView* s : equip_) s->setTooltipContent({});
    for (const char* id : {"inventory.primary", "inventory.salvage", "inventory.sort", "inventory.prev",
                           "inventory.next"})
        ctx_.commands().remove(id);
    // The resolver captures art_, which goes after this body.
    ctx_.setTextureResolver({});
}

void Screen::buildCommands() {
    wb::CommandRegistry& r = ctx_.commands();
    primary_ = &r.add("inventory.primary", "Equip", wb::Shortcut{wb::Key::Enter});
    primary_->setGamepadButton(wb::GamepadButton::A).onTriggered([this] {
        if (focus_) primaryAction(*focus_);
    });
    salvageCmd_ = &r.add("inventory.salvage", "Salvage", wb::Shortcut{wb::Key::Delete});
    salvageCmd_->setGamepadButton(wb::GamepadButton::X).onTriggered([this] {
        if (focus_ && focus_->place() != SlotView::Place::Bin) salvage(focus_->loc());
    });
    sortCmd_ = &r.add("inventory.sort", "Sort", wb::Shortcut{wb::Key::R});
    sortCmd_->setGamepadButton(wb::GamepadButton::Y).onTriggered([this] {
        const std::size_t next = sortKey_ ? (static_cast<std::size_t>(*sortKey_) + 1) % kSortKeys : 0;
        sortBag(static_cast<SortKey>(next));
    });
    prevCmd_ = &r.add("inventory.prev", "Previous category", wb::Shortcut{wb::Key::Q});
    prevCmd_->setGamepadButton(wb::GamepadButton::LeftShoulder).onTriggered([this] {
        setCategory(static_cast<Category>((static_cast<std::size_t>(category_) + kCategories - 1) % kCategories));
    });
    nextCmd_ = &r.add("inventory.next", "Next category", wb::Shortcut{wb::Key::E});
    nextCmd_->setGamepadButton(wb::GamepadButton::RightShoulder).onTriggered([this] {
        setCategory(static_cast<Category>((static_cast<std::size_t>(category_) + 1) % kCategories));
    });
}

wb::Label& Screen::section(wb::Widget& parent, std::string text) {
    auto& l = parent.add<wb::Label>(std::move(text));
    l.setTag("section");
    return l;
}

Screen::Meter Screen::meter(wb::Widget& parent, std::string name, std::string tag) {
    auto& box = parent.add<wb::Column>();
    box.setSpacing(4);
    auto& row = box.add<wb::Row>();
    row.setSpacing(8);
    row.add<wb::Label>(name).setTag("meter-name");
    row.add<wb::Spacer>();
    Meter m;
    m.value = &row.add<wb::Label>("");
    m.value->setTag("meter-value");
    m.bar = &box.add<wb::ValueBar>();
    m.bar->setTag(std::move(tag));
    m.bar->setLabel(std::move(name));
    m.bar->layout().preferred.h = 16;
    return m;
}

void Screen::buildHeader(wb::Widget& parent) {
    auto& head = parent.add<wb::Row>();
    head.setSpacing(14);
    auto& crest = head.add<wb::Image>(art_.id("inv/crest"), wb::Size{48, 48});
    crest.setTag("pixel");
    crest.layout().crossAlign = wb::Align::Center;
    auto& titles = head.add<wb::Column>();
    titles.setSpacing(2);
    titles.layout().crossAlign = wb::Align::Center;
    heroName_ = &titles.add<wb::Label>(hero().name);
    heroName_->setTag("h1");
    heroLine_ = &titles.add<wb::Label>("");
    heroLine_->setTag("muted");
    head.add<wb::Spacer>();
    auto& purse = head.add<wb::Row>();
    purse.setSpacing(8);
    purse.layout().crossAlign = wb::Align::Center;
    auto& coin = purse.add<wb::Image>(art_.id("inv/coin"), wb::Size{24, 24});
    coin.setTag("pixel");
    coin.layout().crossAlign = wb::Align::Center;
    goldCounter_ = &purse.add<wb::Counter>(gold_);
    goldCounter_->setTag("gold");
    goldCounter_->setGrouping(true).setReserveDigits(5).setSuffix(" gold");
    goldCounter_->setLabel("Gold");
    goldCounter_->layout().crossAlign = wb::Align::Center;
}

void Screen::buildSheet() {
    sheetPanel_ = &body_->add<wb::Panel>();
    sheetPanel_->setTag("frame");
    sheetPanel_->layout().preferred.w = 340;
    sheetPanel_->layout().minSize.w = 340;
    sheetScroll_ = &sheetPanel_->add<wb::ScrollArea>();
    sheetScroll_->setDirections(false, true);
    // The meters stay clear of the bar, with even margins.
    sheetScroll_->setScrollbarGutter(wb::ScrollbarGutter::StableBothEdges);
    sheetScroll_->setAccessibleName("Character");
    sheetScroll_->layout().stretch = 1;
    sheetScroll_->layout().preferred.h = 0;
    sheetBox_ = &sheetScroll_->add<wb::Column>();
    sheetBox_->setSpacing(10);
    sheetBox_->layout().stretch = 1;

    section(*sheetBox_, "CHARACTER");
    health_ = meter(*sheetBox_, "Health", "health");
    mana_ = meter(*sheetBox_, "Mana", "mana");
    xp_ = meter(*sheetBox_, "Experience", "xp");
    xpToGo_ = &sheetBox_->add<wb::Label>("");
    xpToGo_->setTag("small");
    sheetBox_->add<wb::Spacer>();
    section(*sheetBox_, "ATTRIBUTES");
    constexpr std::array<const char*, 4> kAttr{"Strength", "Agility", "Intellect", "Vitality"};
    for (std::size_t i = 0; i < kAttr.size(); ++i) attributes_[i] = meter(*sheetBox_, kAttr[i], "attribute");
    sheetBox_->add<wb::Spacer>();
    section(*sheetBox_, "COMBAT");
    for (auto [name, label] : std::array<std::pair<const char*, wb::Label**>, 6>{
             {{"Attack power", &attackPower_}, {"Spell power", &spellPower_}, {"Defence", &defence_},
              {"Critical chance", &crit_}, {"Dodge chance", &dodge_}, {"Gear power", &gearPower_}}}) {
        auto& row = sheetBox_->add<wb::Row>();
        row.setSpacing(8);
        row.add<wb::Label>(name).setTag("stat-name");
        row.add<wb::Spacer>();
        *label = &row.add<wb::Label>("");
        (*label)->setTag("stat-value");
    }
}

SlotView& Screen::makeSlot(wb::Widget& parent, SlotView::Place place, std::size_t index) {
    auto& s = parent.add<SlotView>(place, index, kSlot);
    // The primary action: a double click, a right click (or a touch long press), and Enter, Space
    // or the pad's A (`activated`). A single click only focuses the slot (setActivateOnClick).
    s.setActivateOnClick(false);
    conns_.emplace_back(s.doubleClicked.connect([this, &s](wb::Vec2) { primaryAction(s); }));
    conns_.emplace_back(s.secondaryClicked.connect([this, &s](wb::Vec2) { primaryAction(s); }));
    conns_.emplace_back(s.activated.connect([this, &s] { primaryAction(s); }));
    // The item card: the slot's tooltip content, shown by the window on a hover and on keyboard or
    // pad focus (Window::setTooltipOnFocus).
    if (place != SlotView::Place::Bin) s.setTooltipContent([this, &s] { return makeTip(s); });
    conns_.emplace_back(s.focused.connect([this, &s] { setFocusSlot(&s); }));
    conns_.emplace_back(s.blurred.connect([this, &s] {
        if (focus_ == &s) setFocusSlot(nullptr);
    }));
    wireDrag(s);
    return s;
}

void Screen::buildDoll() {
    dollPanel_ = &body_->add<wb::Panel>();
    dollPanel_->setTag("frame");
    dollPanel_->layout().preferred.w = 380;
    dollPanel_->layout().minSize.w = 380;
    dollScroll_ = &dollPanel_->add<wb::ScrollArea>();
    dollScroll_->setDirections(false, true);
    // The slots stay clear of the bar, with even margins.
    dollScroll_->setScrollbarGutter(wb::ScrollbarGutter::StableBothEdges);
    dollScroll_->setAccessibleName("Equipment");
    dollScroll_->layout().stretch = 1;
    dollScroll_->layout().preferred.h = 0;
    dollColumn_ = &dollScroll_->add<wb::Column>();
    dollColumn_->setSpacing(12).setPadding({kGlowRoom, 0, kGlowRoom, 0});
    dollColumn_->layout().stretch = 1;

    auto& head = dollColumn_->add<wb::Row>();
    head.setSpacing(8);
    section(head, "EQUIPMENT");
    head.add<wb::Spacer>();
    auto& level = head.add<wb::Label>("Level " + std::to_string(hero().level));
    level.setTag("badge");
    level.layout().crossAlign = wb::Align::Center;

    auto& doll = dollColumn_->add<wb::Row>();
    doll.setSpacing(10);
    doll.layout().stretch = 1;
    doll.layout().minSize.h = 4 * kSlot + 3 * 10;
    const auto column = [&](std::array<Slot, 4> slots) {
        auto& col = doll.add<wb::Column>();
        col.setFocusGroup(wb::FocusGroup{});
        for (std::size_t i = 0; i < slots.size(); ++i) {
            if (i > 0) {
                auto& gap = col.add<wb::Spacer>();
                gap.layout().minSize.h = 12;
                gap.layout().maxSize.h = 28;
            }
            equip_[static_cast<std::size_t>(slots[i])] =
                &makeSlot(col, SlotView::Place::Equip, static_cast<std::size_t>(slots[i]));
        }
    };
    column({Slot::Head, Slot::Neck, Slot::Chest, Slot::Legs});
    figure_ = &doll.add<wb::Image>(art_.id("inv/figure"), wb::Size{120, 240});
    figure_->setTag("figure");
    figure_->setFit(wb::ImageFit::Contain);
    figure_->layout().stretch = 1;
    figure_->layout().preferred.h = 0;
    column({Slot::Hands, Slot::Feet, Slot::Ring1, Slot::Ring2});

    auto& weapons = dollColumn_->add<wb::Row>();
    weapons.setSpacing(16);
    weapons.add<wb::Spacer>();
    equip_[static_cast<std::size_t>(Slot::MainHand)] = &makeSlot(weapons, SlotView::Place::Equip,
                                                                 static_cast<std::size_t>(Slot::MainHand));
    equip_[static_cast<std::size_t>(Slot::OffHand)] = &makeSlot(weapons, SlotView::Place::Equip,
                                                                static_cast<std::size_t>(Slot::OffHand));
    weapons.add<wb::Spacer>();

    // What the worn items add, stat by stat.
    section(*dollColumn_, "FROM GEAR");
    auto& grid = dollColumn_->add<wb::Grid>();
    grid.setColumns({1, 1}).setSpacing({24, 6});
    for (std::size_t i = 0; i < kStats; ++i) {
        auto& cell = grid.add<wb::Row>();
        cell.setSpacing(8);
        cell.layout().gridColumn = static_cast<int>(i % 2);
        cell.layout().gridRow = static_cast<int>(i / 2);
        cell.add<wb::Label>(i == static_cast<std::size_t>(Stat::Crit) ? "Critical" : statName(static_cast<Stat>(i)))
            .setTag("stat-name");
        cell.add<wb::Spacer>();
        gearStats_[i] = &cell.add<wb::Label>("");
        gearStats_[i]->setTag("stat-value");
    }
}

void Screen::buildBag(wb::Widget& parent) {
    bagPanel_ = &parent.add<wb::Panel>();
    bagPanel_->setTag("frame");
    bagPanel_->setSpacing(10);
    bagPanel_->layout().stretch = 1;
    bagPanel_->layout().preferred.w = 0;  // what the other panels leave

    auto& head = bagPanel_->add<wb::Row>();
    head.setSpacing(8);
    section(head, "BAG");
    head.add<wb::Spacer>();
    capacity_ = &head.add<wb::Label>("");
    capacity_->setTag("badge");
    capacity_->layout().crossAlign = wb::Align::Center;

    tabs_ = &bagPanel_->add<wb::TabBar>();
    tabs_->setMovable(false);
    tabs_->setAccessibleName("Categories");
    for (std::size_t c = 0; c < kCategories; ++c) tabs_->addTab({.text = categoryName(static_cast<Category>(c))});
    conns_.emplace_back(tabs_->currentChanged.connect([this](std::optional<std::size_t> i) {
        if (i) setCategory(static_cast<Category>(*i));
    }));

    auto& tools = bagPanel_->add<wb::Row>();
    tools.setSpacing(10);
    search_ = &tools.add<wb::TextField>();
    search_->setPlaceholder("Search items");
    search_->setAccessibleName("Search items");
    search_->setInputKind(wb::TextInputKind::Search);  // a phone shows its search keyboard
    search_->layout().stretch = 1;
    conns_.emplace_back(search_->changed.connect([this](const std::string& t) {
        query_ = t;
        refreshSlots();
        refreshCounts();
        refreshSelection();
    }));
    std::vector<std::string> keys;
    for (std::size_t k = 0; k < kSortKeys; ++k) keys.emplace_back(sortKeyName(static_cast<SortKey>(k)));
    sort_ = &tools.add<wb::Dropdown>(std::move(keys));
    sort_->setPlaceholder("Sort by");
    sort_->setAccessibleName("Sort by");
    sort_->layout().preferred.w = 150;
    sort_->onChange([this](std::size_t i) { sortBag(static_cast<SortKey>(i)); });

    bagScroll_ = &bagPanel_->add<wb::ScrollArea>();
    bagScroll_->setDirections(false, true);
    bagScroll_->setScrollbarGutter(wb::ScrollbarGutter::StableBothEdges);  // even margins clear of the bar
    bagScroll_->setAccessibleName("Bag");
    bagScroll_->layout().stretch = 1;
    bagScroll_->layout().preferred.h = 0;
    // As many whole columns of slots as fit (4 to 8), centred, with room for the glows.
    grid_ = &bagScroll_->add<wb::FlowGrid>();
    grid_->setMinColumnWidth(kSlot)
        .setColumnLimits(4, 8)
        .setStretchColumns(false)
        .setContentAlign(wb::Align::Center)
        .setSpacing(kGap);
    grid_->layout().margin = {kGlowRoom, kGridMargin, kGlowRoom, kGridMargin};
    grid_->setFocusGroup(wb::FocusGroup{});
    for (std::size_t i = 0; i < kBagSlots; ++i) bag_[i] = &makeSlot(*grid_, SlotView::Place::Bag, i);

    auto& foot = bagPanel_->add<wb::Row>();
    foot.setSpacing(12);
    bin_ = &makeSlot(foot, SlotView::Place::Bin, 0);
    auto& binText = foot.add<wb::Column>();
    binText.setSpacing(2);
    binText.layout().crossAlign = wb::Align::Center;
    binText.add<wb::Label>("Salvage").setTag("strong");
    binHint_ = &binText.add<wb::Label>("Drop an item here for its gold");
    binHint_->setTag("small");
    foot.add<wb::Spacer>();
    matchCount_ = &foot.add<wb::Label>("");
    matchCount_->setTag("muted");
    matchCount_->layout().crossAlign = wb::Align::Center;
}

void Screen::buildPrompts(wb::Widget& parent) {
    promptBar_ = &parent.add<wb::Panel>();
    promptBar_->setTag("prompts");
    auto& row = promptBar_->add<wb::Row>();
    row.setSpacing(28);
    for (wb::Command* c : {primary_, salvageCmd_, sortCmd_}) {
        auto& p = row.add<wb::ButtonPrompt>(*c);
        p.layout().crossAlign = wb::Align::Center;
        prompts_.push_back(&p);
    }
    auto& cats = row.add<wb::Row>();
    cats.setSpacing(4);
    cats.layout().crossAlign = wb::Align::Center;
    auto& lb = cats.add<wb::ButtonPrompt>(wb::GamepadButton::LeftShoulder);
    lb.setKey(wb::Shortcut{wb::Key::Q});
    auto& rb = cats.add<wb::ButtonPrompt>(wb::GamepadButton::RightShoulder, "Category");
    rb.setKey(wb::Shortcut{wb::Key::E});
    prompts_.push_back(&lb);
    prompts_.push_back(&rb);
    row.add<wb::Spacer>();
    dragHint_ = &row.add<wb::Label>("Drag items between the bag, the equipment and the salvage bin");
    dragHint_->setTag("small");
    dragHint_->layout().crossAlign = wb::Align::Center;
}

// --- State ---------------------------------------------------------------------------------

SlotView& Screen::viewOf(Loc l) const { return l.isBag() ? *bag_.at(l.index) : *equip_.at(l.index); }

bool Screen::matches(const Item& item) const {
    return inCategory(item.kind, category_) && matchesSearch(item, query_);
}

void Screen::primaryAction(SlotView& s) {
    if (s.place() == SlotView::Place::Bin) return;
    const Loc l = s.loc();
    const Item* item = inv_.itemAt(l);
    if (!item) return;
    if (!l.isBag()) {
        changed(inv_.unequip(l.slot()));
    } else if (usable(item->kind)) {
        if (const std::optional<Restore> r = inv_.use(l)) {
            ++used_;
            vitals_.apply(*r, derive(hero(), inv_.equippedStats()), hero().xpToNext);
            changed();
        }
    } else if (inv_.equipTarget(l)) {
        changed(inv_.equip(l));
    }
}

bool Screen::salvage(Loc from) {
    const std::optional<Entry> e = inv_.take(from);
    if (!e) return false;
    gold_ += static_cast<std::int64_t>(catalogue()[e->item].value) * e->count;
    salvaged_ += static_cast<std::size_t>(e->count);
    goldCounter_->setValue(gold_);
    startDissolve(e->item);
    changed();
    return true;
}

void Screen::setCategory(Category c) {
    category_ = c;
    if (tabs_->current() != std::optional<std::size_t>(static_cast<std::size_t>(c)))
        tabs_->setCurrent(static_cast<std::size_t>(c));
    refreshSlots();
    refreshCounts();
    refreshSelection();
}

void Screen::sortBag(SortKey k) {
    sortKey_ = k;
    inv_.sort(k);
    sort_->setSelected(static_cast<std::size_t>(k));
    changed();
}

void Screen::changed(std::optional<Loc> landed, bool animateBars) {
    refreshSlots();
    refreshSheet(animateBars);
    refreshCounts();
    if (landed) startShine(viewOf(*landed));
    // An open card is rebuilt from the new inventory, keeping why it shows (a hover, the focus or
    // a flag); a slot left empty has no card, so its card hides.
    win_.refreshTooltip();
    refreshSelection();
}

void Screen::refreshSlot(SlotView& s) {
    const auto setTag = [](wb::Widget& w, const std::string& t) {
        if (w.tag() != t) w.setTag(t);
    };
    if (s.place() == SlotView::Place::Bin) {
        const bool burning = dissolve_.has_value();
        s.icon().setTexture(burning ? art_.icon(dissolving_) : art_.id("inv/bin"), {48, 48});
        s.icon().setVisible(true, wb::Transition::Immediate);
        setTag(s, "bin");
        s.setAccessibleName("Salvage bin");
        applyIconFx(s);
        return;
    }
    const Loc l = s.loc();
    const std::optional<Entry>& e = inv_.at(l);
    if (e) {
        const Item& item = catalogue()[e->item];
        s.icon().setTexture(art_.icon(e->item), {48, 48});
        s.icon().setVisible(true, wb::Transition::Immediate);
        setTag(s, lowerName(rarityName(item.rarity)));
        const bool stack = e->count > 1;
        if (stack) s.count().setText(std::to_string(e->count));
        if (s.count().visible() != stack) s.count().setVisible(stack, wb::Transition::Immediate);
        std::string name = item.name + ", " + rarityName(item.rarity) + " " + kindName(item.kind);
        if (stack) name += ", " + std::to_string(e->count);
        if (!l.isBag()) name = std::string(slotName(l.slot())) + ": " + name;
        s.setAccessibleName(std::move(name));
        // The card's short text: what screen readers read as the slot's description. (Not the
        // slot's tooltip text: changing that would hide the card, which refreshTooltip rebuilds.)
        s.setAccessibleDescription(item.flavour);
    } else {
        if (l.isBag()) {
            s.icon().setVisible(false, wb::Transition::Immediate);
            s.setAccessibleName("Empty bag cell " + std::to_string(l.index + 1));
        } else {
            s.icon().setTexture(art_.glyph(l.slot()), {48, 48});
            s.icon().setVisible(true, wb::Transition::Immediate);
            s.setAccessibleName(std::string(slotName(l.slot())) + ": empty");
        }
        setTag(s, "empty");
        s.setAccessibleDescription({});
        if (s.count().visible()) s.count().setVisible(false, wb::Transition::Immediate);
    }
    // The bag's filter dims what does not match: faded, without its glow, the icon grey.
    const bool dim = l.isBag() && e && !matches(catalogue()[e->item]);
    if (dim != s.dimmed) {
        s.dimmed = dim;
        s.setOpacity(dim ? 0.38f : 1.f);
        s.setEffects(dim ? std::optional<wb::Effects>(wb::Effects{}) : std::nullopt);
    }
    applyIconFx(s);
}

void Screen::refreshSlots() {
    for (SlotView* s : bag_) refreshSlot(*s);
    for (SlotView* s : equip_) refreshSlot(*s);
    refreshSlot(*bin_);
}

void Screen::refreshSheet(bool animate) {
    const Derived d = derive(hero(), inv_.equippedStats());
    vitals_.clamp(d, hero().xpToNext);
    const auto set = [animate](Meter& m, float value, float max, std::string text) {
        if (m.bar->maximum() != max) m.bar->setRange(0, max);
        if (animate) m.bar->setValue(value);
        else m.bar->setValueImmediate(value);
        m.value->setText(std::move(text));
    };
    set(health_, static_cast<float>(vitals_.health), static_cast<float>(d.maxHealth),
        grouped(vitals_.health) + " / " + grouped(d.maxHealth));
    set(mana_, static_cast<float>(vitals_.mana), static_cast<float>(d.maxMana),
        grouped(vitals_.mana) + " / " + grouped(d.maxMana));
    set(xp_, static_cast<float>(vitals_.xp), static_cast<float>(hero().xpToNext),
        grouped(vitals_.xp) + " / " + grouped(hero().xpToNext));
    constexpr std::array<Stat, 4> kAttr{Stat::Strength, Stat::Agility, Stat::Intellect, Stat::Vitality};
    for (std::size_t i = 0; i < kAttr.size(); ++i) {
        const int v = d.total[kAttr[i]];
        set(attributes_[i], std::min(static_cast<float>(v), kAttributeCap), kAttributeCap, std::to_string(v));
    }
    attackPower_->setText(std::to_string(d.attackPower));
    spellPower_->setText(std::to_string(d.spellPower));
    defence_->setText(std::to_string(d.defence));
    dodge_->setText(std::to_string(d.dodgePercent) + "%");
    xpToGo_->setText(grouped(hero().xpToNext - vitals_.xp) + " to level " + std::to_string(hero().level + 1));
    crit_->setText(std::to_string(d.critPercent) + "%");
    gearPower_->setText(grouped(inv_.gearPower()));
    const Stats worn = inv_.equippedStats();
    for (std::size_t i = 0; i < kStats; ++i) {
        const int v = worn[static_cast<Stat>(i)];
        gearStats_[i]->setText(v == 0 ? "0" : "+" + std::to_string(v) + (i == static_cast<std::size_t>(Stat::Crit) ? "%" : ""));
    }
}

void Screen::refreshCounts() {
    const std::size_t used = inv_.bagCount();
    capacity_->setText(std::to_string(used) + " / " + std::to_string(kBagSlots));
    std::size_t shown = 0;
    for (std::size_t i = 0; i < kBagSlots; ++i)
        if (const Item* it = inv_.itemAt(Loc::bag(i)); it && matches(*it)) ++shown;
    const bool filtered = category_ != Category::All || !query_.empty();
    matchCount_->setText(filtered ? std::to_string(shown) + " of " + std::to_string(used) + " items match"
                                  : std::to_string(used) + " items, " + std::to_string(kBagSlots - used) + " free");
    heroLine_->setText("Level " + std::to_string(hero().level) + " " + hero().calling + " of " + hero().homeland +
                       "  \xC2\xB7  " + std::to_string(salvaged_) + " salvaged");
}

void Screen::refreshPrimaryLabel() {
    // The A / Enter prompt names what it does to the focused item.
    SlotView* s = focus_;
    const Item* item = s && s->place() != SlotView::Place::Bin ? inv_.itemAt(s->loc()) : nullptr;
    std::string label = "Equip";
    bool enabled = item != nullptr;
    if (item) {
        if (!s->loc().isBag()) label = "Unequip";
        else if (usable(item->kind)) label = "Use";
        else if (!homeSlot(item->kind)) enabled = false;
    }
    if (primary_->label() != label) primary_->setLabel(label);
    primary_->setEnabled(enabled);
    salvageCmd_->setEnabled(item != nullptr);
}

// --- The tooltip ---------------------------------------------------------------------------

void Screen::setFocusSlot(SlotView* s) {
    focus_ = s;
    refreshSelection();
}

const Item* Screen::comparedWith(const SlotView& s) const {
    if (s.place() != SlotView::Place::Bag) return nullptr;
    const std::optional<Slot> target = inv_.equipTarget(s.loc());
    return target ? inv_.equipped(*target) : nullptr;
}

void Screen::refreshSelection() {
    for (SlotView* s : bag_) s->setSelected(s == focus_ || s == dropTarget_);
    for (SlotView* s : equip_) s->setSelected(s == focus_ || s == dropTarget_);
    bin_->setSelected(bin_ == dropTarget_);
    refreshPrimaryLabel();
}

std::unique_ptr<wb::Widget> Screen::makeTip(const SlotView& s) {
    // An empty slot has no card (null shows nothing), and nor does a slot during a drag: a pointer
    // drag stops hover tooltips, but a sticky drag and a focus tooltip are not stopped by one.
    if (!inv_.itemAt(s.loc()) || ctx_.dragActive()) return nullptr;
    const Loc l = s.loc();
    const Item& item = *inv_.itemAt(l);
    const int count = inv_.at(l)->count;
    const bool gear = homeSlot(item.kind).has_value();
    auto card = std::make_unique<wb::Column>();
    card->setTag("item-tip");
    card->setSpacing(4);
    card->layout().preferred.w = 300;
    const auto label = [](wb::Widget& parent, std::string text, std::string tag) -> wb::Label& {
        auto& line = parent.add<wb::Label>(std::move(text));
        line.setTag(std::move(tag));
        return line;
    };
    tipName_ = &label(*card, item.name, "tip-" + lowerName(rarityName(item.rarity)));
    std::string type = std::string(rarityName(item.rarity)) + " " + kindName(item.kind);
    if (gear) type += std::string("  \xC2\xB7  ") + (twoHanded(item.kind) ? "Both hands" : slotName(*homeSlot(item.kind)));
    else type += std::string("  \xC2\xB7  ") + categoryName(categoryOf(item.kind));
    label(*card, std::move(type), "tip-type");
    auto& levelRow = card->add<wb::Row>();
    levelRow.setSpacing(8);
    label(levelRow,
          gear ? "Item level " + std::to_string(item.level)
               : "Stack of " + std::to_string(count) + " (holds " + std::to_string(item.maxStack) + ")",
          "tip-small");
    if (gear) {
        levelRow.add<wb::Spacer>();
        label(levelRow, "Power " + std::to_string(itemPower(item)), "tip-small");
        card->add<wb::Separator>().layout().margin = {0, 4, 0, 4};
    }
    const Item* worn = comparedWith(s);
    const bool comparing = l.isBag() && gear;
    const std::vector<StatLine> lines = gear ? compare(item, worn) : std::vector<StatLine>{};
    tipLines_ = {};
    for (std::size_t i = 0; i < lines.size() && i < tipLines_.size(); ++i) {
        const StatLine& line = lines[i];
        const char* unit = line.stat == Stat::Crit ? "%" : "";
        TipLine& t = tipLines_[i];
        t.row = &card->add<wb::Row>();
        t.row->setSpacing(8);
        t.text = &label(*t.row, signedText(line.value) + unit + " " + statName(line.stat),
                        line.value == 0 ? "tip-stat-lost" : "tip-stat");
        t.row->add<wb::Spacer>();
        if (comparing)
            t.delta = &label(*t.row, line.delta == 0 ? "=" : signedText(line.delta) + unit,
                             line.delta > 0 ? "tip-up" : line.delta < 0 ? "tip-down" : "tip-same");
    }
    if (gear) {
        std::string versus = !l.isBag() ? std::string("Worn")
                             : worn     ? "Compared with " + worn->name
                                        : std::string("Fills the empty ") + slotName(*inv_.equipTarget(l)) + " slot";
        label(*card, std::move(versus), "tip-small").layout().margin = {0, 4, 0, 0};
    }
    label(*card, item.flavour, "tip-flavour").setWrap(true);
    label(*card, "Salvage value: " + grouped(static_cast<long long>(item.value) * count) + " gold", "tip-value");
    auto& prompts = card->add<wb::Row>();
    prompts.setSpacing(18);
    prompts.layout().margin = {0, 6, 0, 0};
    prompts.add<wb::ButtonPrompt>(*primary_);
    prompts.add<wb::ButtonPrompt>(*salvageCmd_);
    card_ = card.get();
    cardGone_ = card->destroyed.connect([this] {
        card_ = nullptr;
        tipName_ = nullptr;
        tipLines_ = {};
    });
    return card;
}

// --- Drag and drop -------------------------------------------------------------------------

void Screen::wireDrag(SlotView& s) {
    if (s.place() != SlotView::Place::Bin) {
        s.setDragSource([this, &s](wb::DragData& data, wb::DragOptions& o) {
            const std::optional<Entry>& e = inv_.at(s.loc());
            if (!e) return false;
            data.setValue(std::string(kLocFormat), s.loc());
            o.allowed = static_cast<std::uint8_t>(wb::DropAction::Move);
            o.label = catalogue()[e->item].name;
            o.icon = wb::Icon{.texture = art_.icon(e->item), .size = {32, 32}, .monochrome = false};
            o.finished = [this](const wb::DragResult&) {
                dropTarget_ = nullptr;
                refreshSelection();
            };
            return true;
        });
    }
    const auto accepts = [this, &s](const wb::DragEvent& e) -> std::optional<Loc> {
        const Loc* from = e.data.value<Loc>(kLocFormat);
        if (!from) return std::nullopt;
        const bool ok = s.place() == SlotView::Place::Bin ? inv_.itemAt(*from) != nullptr : inv_.canMove(*from, s.loc());
        return ok ? std::optional<Loc>(*from) : std::nullopt;
    };
    s.setDropHandler(wb::DropHandler{
        .over = [this, &s, accepts](const wb::DragEvent& e) {
            const bool ok = accepts(e).has_value();
            if ((dropTarget_ == &s) != ok) {
                dropTarget_ = ok ? &s : (dropTarget_ == &s ? nullptr : dropTarget_);
                refreshSelection();
            }
            return ok ? wb::DropAction::Move : wb::DropAction::Ignore;
        },
        .leave = [this, &s] {
            if (dropTarget_ == &s) {
                dropTarget_ = nullptr;
                refreshSelection();
            }
        },
        .drop = [this, &s, accepts](const wb::DragEvent& e, wb::DropAction) {
            const std::optional<Loc> from = accepts(e);
            dropTarget_ = nullptr;
            if (!from) return false;
            if (s.place() == SlotView::Place::Bin) return salvage(*from);
            const std::optional<Loc> landed = inv_.move(*from, s.loc());
            if (!landed) return false;
            changed(landed);
            return true;
        },
    });
}

// --- Effects -------------------------------------------------------------------------------

void Screen::applyIconFx(SlotView& s) {
    std::optional<wb::Effects> fx;
    const auto shine = [](float amount, std::uint8_t alpha) {
        wb::Effects e;
        e.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Shine,
                                  .color = {255, 250, 230, alpha},
                                  .amount = amount,
                                  .angle = 30,
                                  .width = 14,
                                  .speed = 0};
        return e;
    };
    if (s.place() == SlotView::Place::Bin) {
        if (dissolve_) {
            wb::Effects e;
            e.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve,
                                      .color = {255, 140, 50, 255},
                                      .amount = static_cast<float>(*dissolve_ / kDissolveSeconds),
                                      .seed = 7};
            fx = e;
        }
    } else if (const auto it = std::ranges::find(shines_, &s, &Shine::slot); it != shines_.end()) {
        fx = shine(static_cast<float>(it->t / kShineSeconds), 190);
    } else if (s.dimmed) {
        wb::Effects e;
        e.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Desaturate, .amount = 1};
        fx = e;
    } else if (const Item* item = inv_.itemAt(s.loc()); item && item->rarity >= Rarity::Epic) {
        // At rest the rarest items keep a faint glint where a shine would cross them.
        fx = shine(0.3f, 70);
    }
    if (s.icon().effects() != fx.value_or(wb::Effects{})) s.icon().setEffects(fx);
}

void Screen::startShine(SlotView& s) {
    if (const auto it = std::ranges::find(shines_, &s, &Shine::slot); it != shines_.end()) it->t = 0;
    else shines_.push_back({&s, 0});
    applyIconFx(s);
    startDriver();
}

void Screen::startDissolve(std::size_t item) {
    dissolving_ = item;
    dissolve_ = 0;
    refreshSlot(*bin_);
    startDriver();
}

bool Screen::advanceFx(double dt) {
    if (!(dt > 0)) return fxRunning();
    fxTime_ += dt;
    for (Shine& sh : shines_) sh.t += dt;
    std::vector<SlotView*> done;
    for (const Shine& sh : shines_)
        if (sh.t >= kShineSeconds) done.push_back(sh.slot);
    std::erase_if(shines_, [](const Shine& sh) { return sh.t >= kShineSeconds; });
    for (const Shine& sh : shines_) applyIconFx(*sh.slot);
    for (SlotView* s : done) applyIconFx(*s);
    if (dissolve_) {
        *dissolve_ += dt;
        if (*dissolve_ >= kDissolveSeconds) dissolve_.reset();
        refreshSlot(*bin_);
    }
    return fxRunning();
}

void Screen::startDriver() {
    // A --frames run advances per frame instead (frame()).
    if (!opts_.exitAfter) shell_->onTick([this](float dt) { return advanceFx(static_cast<double>(dt)); });
}

void Screen::frame(std::uint64_t f) {
    while (advanced_ < f) {
        if (fxRunning()) advanceFx(kFrameStep);
        ++advanced_;
    }
}

// --- Layout --------------------------------------------------------------------------------

void Screen::onResized(float width) {
    if (!(width > 0)) return;
    const bool want = width < kCompactBelow;
    if (want != compact_) {
        compact_ = want;
        placeLayout();
    }
}

void Screen::placeLayout() {
    const auto show = [](wb::Widget& w, bool on) {
        if (w.visible() != on) w.setVisible(on, wb::Transition::Immediate);
    };
    if (compact_) {
        if (sheetBox_->parent() != dollColumn_) sheetBox_->moveTo(*dollColumn_);
        show(*sheetPanel_, false);
        sheetBox_->setPadding({0, 18, 0, 0});  // the doll's column keeps the glow and scrollbar room
    } else {
        if (sheetBox_->parent() != sheetScroll_) sheetBox_->moveTo(*sheetScroll_);
        show(*sheetPanel_, true);
        sheetBox_->setPadding({});
    }
    show(*dragHint_, !compact_);
}

// --- The flags -----------------------------------------------------------------------------

void Screen::applyFlags() {
    if (opts_.pad) {
        // A pad in use: the prompts show its buttons, and the pad's cursor rests on an item.
        ctx_.setInputFamily(wb::InputFamily::Xbox);
        bag_[cellOf("Wyrmtooth Cleaver")]->focus();
    }
    if (opts_.tooltip) bag_[cellOf(kTooltipItem)]->focus();
    // The flag's card shows at once (focus from code shows no focus tooltip).
    if ((opts_.pad || opts_.tooltip) && focus_) win_.showTooltip(*focus_);
}

std::size_t Screen::cellOf(std::string_view name) const {
    for (std::size_t i = 0; i < kBagSlots; ++i)
        if (const Item* it = inv_.itemAt(Loc::bag(i)); it && it->name == name) return i;
    throw std::logic_error("no '" + std::string(name) + "' in the bag");
}

}  // namespace inventory::gui
