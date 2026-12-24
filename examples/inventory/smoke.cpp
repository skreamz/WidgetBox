// The inventory's --exit runs (see main.cpp's header): queued input at even steps of the frames,
// resizes, and the checks after each step and at the end. State checks only, never pixels.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/context.hpp>
#include <widgetbox/scroll_area.hpp>
#include <widgetbox/sdl3.hpp>
#include <widgetbox/theme.hpp>

#include "screen.hpp"

namespace inventory::gui {

// --- Input ---------------------------------------------------------------------------------

void Screen::pointer(wb::PointerAction a, wb::Vec2 p, int button, double dt) {
    // Queued positions are platform logical units: layout units times the UI zoom.
    const float s = ctx_.userScale();
    ctx_.queueEvent(win_.id(), wb::PointerEvent{.action = a, .pos = {p.x * s, p.y * s}, .button = button});
    ctx_.update(dt);
}

void Screen::click(wb::Vec2 p, int button) {
    pointer(wb::PointerAction::Down, p, button);
    pointer(wb::PointerAction::Up, p, button);
}

void Screen::drag(const wb::Widget& from, const wb::Widget& to) {
    const wb::Vec2 a = centreOf(from.bounds()), b = centreOf(to.bounds());
    pointer(wb::PointerAction::Down, a, 0, 0.016);
    constexpr int kSteps = 10;
    for (int i = 1; i <= kSteps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSteps);
        pointer(wb::PointerAction::Move, {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}, 0, 0.016);
    }
    pointer(wb::PointerAction::Up, b, 0, 0.016);
    settle();
}

void Screen::key(wb::Key k, wb::Modifiers mods) {
    ctx_.queueEvent(win_.id(), wb::KeyEvent{k, true, false, mods});
    ctx_.update(0);
    ctx_.queueEvent(win_.id(), wb::KeyEvent{k, false, false, mods});
    ctx_.update(0);
}

void Screen::pad(wb::GamepadButton b) {
    ctx_.queueEvent(win_.id(), wb::GamepadEvent{b, true, 0});
    ctx_.update(0);
    ctx_.queueEvent(win_.id(), wb::GamepadEvent{b, false, 0});
    ctx_.update(0);
}

void Screen::type(std::string text) {
    ctx_.queueEvent(win_.id(), wb::TextInputEvent{std::move(text)});
    ctx_.update(0);
}

void Screen::settle() {
    // Context time only (the effects follow the frames): lets popups and transitions finish.
    ctx_.update(0.3);
}

void Screen::waitForTooltip() {
    // The window's tooltips (hover and focus) show after Window::kTooltipDelay.
    ctx_.update(wb::Window::kTooltipDelay + 0.05);
}

void Screen::resizeWindow(wb::Size s) { win_.setWindowSize(s); }

// --- Checks --------------------------------------------------------------------------------

std::string Screen::checkSheet() const {
    const Derived d = derive(hero(), inv_.equippedStats());
    const auto bar = [](const Meter& m, float value, float max, const char* name) -> std::string {
        if (m.bar->maximum() != max || m.bar->value() != value)
            return std::string("the ") + name + " bar shows " + std::to_string(m.bar->value()) + " of " +
                   std::to_string(m.bar->maximum()) + ", not " + std::to_string(value) + " of " + std::to_string(max);
        return {};
    };
    if (std::string why = bar(health_, static_cast<float>(vitals_.health), static_cast<float>(d.maxHealth), "health");
        !why.empty())
        return why;
    if (std::string why = bar(mana_, static_cast<float>(vitals_.mana), static_cast<float>(d.maxMana), "mana");
        !why.empty())
        return why;
    constexpr std::array<Stat, 4> kAttr{Stat::Strength, Stat::Agility, Stat::Intellect, Stat::Vitality};
    for (std::size_t i = 0; i < kAttr.size(); ++i) {
        const float want = std::min(static_cast<float>(d.total[kAttr[i]]), kAttributeCap);
        if (std::string why = bar(attributes_[i], want, kAttributeCap, statName(kAttr[i])); !why.empty()) return why;
        if (attributes_[i].value->text() != std::to_string(d.total[kAttr[i]]))
            return std::string("the ") + statName(kAttr[i]) + " value reads " + attributes_[i].value->text();
    }
    if (attackPower_->text() != std::to_string(d.attackPower)) return "the attack power reads " + attackPower_->text();
    if (defence_->text() != std::to_string(d.defence)) return "the defence reads " + defence_->text();
    if (goldCounter_->value() != gold_) return "the gold counter is behind";
    return {};
}

std::string Screen::checkSlots() const {
    for (std::size_t i = 0; i < kBagSlots + kSlots; ++i) {
        const SlotView& s = i < kBagSlots ? *bag_[i] : *equip_[i - kBagSlots];
        const Item* item = inv_.itemAt(s.loc());
        const std::string where = s.loc().isBag() ? "bag cell " + std::to_string(s.index())
                                                  : std::string(slotName(s.loc().slot())) + " slot";
        std::string want = "empty";
        if (item) {
            want = rarityName(item->rarity);
            std::ranges::transform(want, want.begin(), [](char c) { return static_cast<char>(c | 0x20); });
        }
        if (s.tag() != want) return "the " + where + " looks " + s.tag() + ", not " + want;
        if (item && (!s.icon().visible() || s.icon().texture() != art_.icon(inv_.at(s.loc())->item)))
            return "the " + where + " does not show its item's icon";
        if (!item && s.loc().isBag() && s.icon().visible()) return "the empty " + where + " shows an icon";
        const bool dim = s.loc().isBag() && item && !matches(*item);
        if (s.dimmed != dim) return "the " + where + (dim ? " is not dimmed" : " is dimmed");
        const int count = item ? inv_.at(s.loc())->count : 0;
        if ((count > 1) != s.count().visible() || (count > 1 && s.count().text() != std::to_string(count)))
            return "the " + where + "'s count is wrong";
    }
    return {};
}

std::string Screen::checkTip(const SlotView& s) const {
    if (!tipOpen() || win_.tooltipAnchor() != &s) return "the tooltip is not open on the slot";
    const Item& item = *inv_.itemAt(s.loc());
    if (!tipName_ || tipName_->text() != item.name)
        return "the tooltip names '" + (tipName_ ? tipName_->text() : std::string()) + "'";
    if (&s == focus_ && !s.selected()) return "the focused slot whose tooltip shows is not selected";
    if (homeSlot(item.kind)) {
        const std::vector<StatLine> lines = compare(item, comparedWith(s));
        for (std::size_t i = 0; i < tipLines_.size(); ++i) {
            const TipLine& t = tipLines_[i];
            if ((t.row != nullptr) != (i < lines.size())) return "the tooltip shows the wrong number of stat lines";
            if (i >= lines.size()) continue;
            const std::string want = lines[i].delta == 0 ? "="
                                     : (lines[i].delta > 0 ? "+" : "") + std::to_string(lines[i].delta) +
                                           (lines[i].stat == Stat::Crit ? "%" : "");
            const std::string shown = t.delta ? t.delta->text() : std::string();
            if (s.loc().isBag() && shown != want)
                return "the tooltip's " + std::string(statName(lines[i].stat)) + " change reads " + shown + ", not " +
                       want;
        }
    }
    // Clear of the slot, inside the window, every line as wide as its text (checkFit walks it).
    const wb::Rect t = card_->parent()->bounds(), b = s.bounds(), w{0, 0, shell_->bounds().w, shell_->bounds().h};
    if (t.x < b.x + b.w && b.x < t.x + t.w && t.y < b.y + b.h && b.y < t.y + t.h) return "the tooltip covers its slot";
    if (t.x < -0.5f || t.y < -0.5f || t.x + t.w > w.w + 0.5f || t.y + t.h > w.h + 0.5f)
        return "the tooltip leaves the window";
    return {};
}

std::string Screen::checkOpening() const {
    if (inv_.bagCount() != kOpeningBagItems) return "the bag holds " + std::to_string(inv_.bagCount()) + " items";
    std::array<bool, kRarities> seen{};
    for (std::size_t i = 0; i < kBagSlots; ++i)
        if (const Item* it = inv_.itemAt(Loc::bag(i))) seen[static_cast<std::size_t>(it->rarity)] = true;
    if (!std::ranges::all_of(seen, [](bool b) { return b; })) return "the bag lacks a rarity";
    for (std::size_t s = 0; s < kSlots; ++s)
        if ((inv_.equipped(static_cast<Slot>(s)) == nullptr) != (static_cast<Slot>(s) == Slot::Ring2))
            return std::string("the ") + slotName(static_cast<Slot>(s)) + " slot is wrong at the start";
    // At the default size the whole bag shows without scrolling, and no panel is empty.
    if (std::abs(shell_->bounds().w - kWindowSize.w) < 1 &&
        bagScroll_->contentSize().h > bagScroll_->viewportSize().h + 0.5f)
        return "the bag scrolls at the default size (" + std::to_string(static_cast<int>(bagScroll_->contentSize().h)) +
               " in " + std::to_string(static_cast<int>(bagScroll_->viewportSize().h)) + ")";
    if (const bool want = opts_.tooltip || opts_.pad; want != tipOpen())
        return want ? "the flag's tooltip is not open" : "a tooltip shows at the start";
    if (opts_.tooltip) {
        if (std::string why = checkTip(*bag_[cellOf(kTooltipItem)]); !why.empty()) return why;
        // The comparison: Starfall Edge against the worn Ironbark Longsword.
        if (comparedWith(*bag_[cellOf(kTooltipItem)]) != inv_.equipped(Slot::MainHand))
            return "the tooltip does not compare with the worn sword";
    }
    if (opts_.pad) {
        if (ctx_.inputFamily() != wb::InputFamily::Xbox) return "the pad's family is not in use";
        for (const wb::ButtonPrompt* p : prompts_)
            if (p->shownFamily() != wb::InputFamily::Xbox || !(p->bounds().w > 0))
                return "a button prompt does not show the pad's button";
        if (std::string why = checkTip(*bag_[cellOf("Wyrmtooth Cleaver")]); !why.empty()) return why;
    } else {
        for (const wb::ButtonPrompt* p : prompts_)
            if (p->shownFamily() != wb::InputFamily::KeyboardMouse || !(p->bounds().w > 0))
                return "a button prompt does not show its key";
    }
    if (gold_ != 1284 || salvaged_ != 0) return "the purse is wrong at the start";
    if (std::string why = checkSheet(); !why.empty()) return why;
    return checkSlots();
}

std::string Screen::checkLayout() const {
    const float width = shell_->bounds().w;
    if (compact_ != (width < kCompactBelow))
        return std::string(compact_ ? "the compact" : "the wide") + " layout shows at width " +
               std::to_string(static_cast<int>(width));
    if (sheetPanel_->visible() == compact_) return "the sheet panel shows wrongly";
    if (sheetBox_->parent() != (compact_ ? static_cast<wb::Widget*>(dollColumn_) : sheetScroll_))
        return "the character sheet is in the wrong place";
    return checkFit();
}

std::string Screen::checkFit() const {
    const wb::Rect window{0, 0, shell_->bounds().w, shell_->bounds().h};
    std::string why;
    std::vector<std::pair<wb::Widget*, bool>> stack{{shell_, false}};
    if (tipOpen()) stack.emplace_back(card_->parent(), false);
    while (!stack.empty() && why.empty()) {
        const auto [w, scrolled] = stack.back();
        stack.pop_back();
        if (!w->visible()) continue;
        const wb::Rect b = w->bounds();
        if (!scrolled && b.w > 0 &&
            (b.x < window.x - 0.5f || b.x + b.w > window.w + 0.5f || b.y + b.h > window.h + 0.5f))
            why = std::string(w->typeName()) + " '" + w->tag() + "' leaves the window";
        if (const auto* sa = dynamic_cast<const wb::ScrollArea*>(w);
            sa && sa->scrollsHorizontally() && sa->contentSize().w > sa->viewportSize().w + 0.5f)
            why = std::string(sa->typeName()) + " scrolls sideways";
        if (const auto* l = dynamic_cast<const wb::Label*>(w); l && !l->wrap() && !l->text().empty()) {
            const wb::Style& s = l->style();
            const float need = l->measureText(l->text()).w + s.padding.left + s.padding.right;
            if (b.w + 0.5f < need)
                why = "the label '" + l->text() + "' is " + std::to_string(static_cast<int>(b.w)) + " wide, not " +
                      std::to_string(static_cast<int>(std::ceil(need)));
        }
        constexpr float inf = std::numeric_limits<float>::infinity();
        if (dynamic_cast<wb::ButtonPrompt*>(w) || dynamic_cast<wb::Dropdown*>(w) || dynamic_cast<wb::Counter*>(w)) {
            const wb::Size need = w->measure({inf, inf});
            if (b.w + 0.5f < need.w)
                why = std::string(w->typeName()) + " is " +
                      std::to_string(static_cast<int>(b.w)) + " wide, not " + std::to_string(static_cast<int>(need.w));
        }
        const bool scrolls = scrolled || dynamic_cast<const wb::ScrollArea*>(w) != nullptr;
        for (const auto& c : w->children()) stack.emplace_back(c.get(), scrolls);
    }
    if (!why.empty()) return why;

    // Every tab as wide as its text: no eliding, no overflow chevron.
    if (tabs_->overflowing()) return "the category tabs overflow";
    const wb::Style tab = tabs_->resolveStyle("TabBar", tabs_->tag(), {}, "tab");
    for (std::size_t i = 0; i < tabs_->count(); ++i) {
        const float need =
            tabs_->measureText(tabs_->tab(i).text, {.style = &tab}).w + tab.padding.left + tab.padding.right;
        if (tabs_->tabRect(i).w + 0.5f < need)
            return "the " + tabs_->tab(i).text + " tab is cut (" + std::to_string(tabs_->tabRect(i).w) + " of " +
                   std::to_string(need) + ", bar " + std::to_string(tabs_->bounds().w) + ")";
    }
    // The bag grid: equal margins left and right of a full row, clear of the scrollbar.
    const wb::Rect view = bagScroll_->bounds();
    const wb::Rect first = bag_[0]->bounds(), last = bag_[static_cast<std::size_t>(grid_->columns() - 1)]->bounds();
    const float left = first.x - view.x, right = view.x + view.w - (last.x + last.w);
    if (std::abs(left - right) > 1.5f)
        return "the bag's margins are " + std::to_string(static_cast<int>(left)) + " and " +
               std::to_string(static_cast<int>(right));
    // The bag, the sheet and the paper-doll keep the bar's room on both sides: their content sits
    // between the two, clear of the bar.
    for (const wb::ScrollArea* sa : {bagScroll_, sheetScroll_, dollScroll_}) {
        if (!sa->parent()->visible() || sa->children().empty()) continue;
        const wb::Rect b = sa->bounds(), cv = sa->contentViewport();
        const wb::Rect content = sa->children().front()->bounds();
        const char* name = sa == bagScroll_ ? "the bag" : sa == sheetScroll_ ? "the sheet" : "the paper-doll";
        if (sa->scrollbarGutter() != wb::ScrollbarGutter::StableBothEdges ||
            std::abs(cv.x - b.x - wb::ScrollArea::kGutterSize) > 0.5f ||
            std::abs(b.x + b.w - (cv.x + cv.w) - wb::ScrollArea::kGutterSize) > 0.5f)
            return std::string(name) + " does not keep the bar's room on both sides";
        if (content.x < cv.x - 0.5f || content.x + content.w > cv.x + cv.w + 0.5f)
            return std::string(name) + " runs under its scrollbar";
    }
    // The paper-doll: every slot inside its panel; no empty band under a panel's content.
    for (const wb::ScrollArea* sa : {sheetScroll_, dollScroll_}) {
        if (!sa->parent()->visible() || sa->children().empty() ||
            sa->contentSize().h > sa->viewportSize().h + 0.5f)
            continue;
        const wb::Widget& column = *sa->children().front();
        float bottom = column.bounds().y;
        for (const auto& c : column.children())
            if (c->visible() && c->bounds().h > 0 && !dynamic_cast<const wb::Spacer*>(c.get()))
                bottom = std::max(bottom, c->bounds().y + c->bounds().h);
        const float gap = sa->bounds().y + sa->bounds().h - bottom;
        if (gap > 48) return std::string(sa == sheetScroll_ ? "the sheet" : "the paper-doll") + " leaves " + std::to_string(static_cast<int>(gap)) +
                             " empty at its bottom";
    }
    return {};
}

// --- The runs ------------------------------------------------------------------------------

std::vector<Step> Screen::tour() {
    std::vector<Step> s;
    s.push_back({"drag to the main hand", [this] {
                     const std::size_t cell = cellOf(kTooltipItem);
                     const Item* worn = inv_.equipped(Slot::MainHand);
                     drag(*bag_[cell], *equip_[static_cast<std::size_t>(Slot::MainHand)]);
                     const Item* now = inv_.equipped(Slot::MainHand);
                     if (!now || now->name != kTooltipItem) return std::string("the sword did not reach the main hand");
                     if (inv_.itemAt(Loc::bag(cell)) != worn) return std::string("the worn sword did not swap into its cell");
                     if (std::ranges::find(shines_, equip_[static_cast<std::size_t>(Slot::MainHand)], &Shine::slot) ==
                         shines_.end())
                         return std::string("the landed item does not shine");
                     if (std::string why = checkSheet(); !why.empty()) return why;
                     return checkSlots();
                 }});
    s.push_back({"drag the helm to the bag", [this] {
                     const Item* helm = inv_.equipped(Slot::Head);
                     const std::size_t free = *inv_.firstFreeCell();
                     drag(*equip_[static_cast<std::size_t>(Slot::Head)], *bag_[free]);
                     if (inv_.equipped(Slot::Head) || inv_.itemAt(Loc::bag(free)) != helm)
                         return std::string("the helm did not move to the free cell");
                     if (equip_[static_cast<std::size_t>(Slot::Head)]->icon().texture() != art_.glyph(Slot::Head))
                         return std::string("the empty head slot does not show its outline");
                     if (std::string why = checkSheet(); !why.empty()) return why;
                     return checkSlots();
                 }});
    s.push_back({"drag to the bin", [this] {
                     const std::size_t cell = cellOf("Copper Signet");
                     const std::size_t before = inv_.itemTotal();
                     const std::int64_t gold = gold_;
                     drag(*bag_[cell], *bin_);
                     if (inv_.itemAt(Loc::bag(cell))) return std::string("the ring is still in the bag");
                     if (inv_.itemTotal() + 1 != before || salvaged_ != 1) return std::string("the salvage lost count");
                     if (gold_ != gold + catalogue()[itemIndex("Copper Signet")].value)
                         return std::string("the salvage paid the wrong gold");
                     if (!dissolve_) return std::string("the bin does not dissolve the item");
                     return checkSheet();
                 }});
    s.push_back({"keyboard", [this] {
                     click(*bag_[0]);
                     if (focus_ != bag_[0]) return std::string("a click did not focus the cell");
                     if (inv_.itemAt(Loc::bag(0))->name != "Hollowmere Staff")
                         return std::string("a single click acted on the item");
                     key(wb::Key::Right);
                     key(wb::Key::Down);
                     const std::size_t below = 1 + static_cast<std::size_t>(grid_->columns());
                     if (focus_ != bag_[below]) return std::string("Right and Down did not move along the bag");
                     waitForTooltip();
                     if (std::string why = checkTip(*bag_[below]); !why.empty())
                         return "the tooltip did not follow the keyboard: " + why;
                     const Item* ring = inv_.itemAt(Loc::bag(below));
                     if (!ring || ring->kind != Kind::Ring) return std::string("the cell below is not the ring");
                     key(wb::Key::Enter);
                     if (inv_.equipped(Slot::Ring2) != ring || inv_.itemAt(Loc::bag(below)))
                         return std::string("Enter did not wear the ring in the free ring slot");
                     return checkSlots();
                 }});
    s.push_back({"gamepad", [this] {
                     if (dissolve_) return std::string("the bin's dissolve did not end");
                     if (bin_->icon().texture() != art_.id("inv/bin")) return std::string("the bin did not go back to its brazier");
                     pad(wb::GamepadButton::DPadLeft);
                     const std::size_t cell = static_cast<std::size_t>(grid_->columns());
                     if (focus_ != bag_[cell]) return std::string("D-pad left did not move to the next cell");
                     if (ctx_.inputFamily() == wb::InputFamily::KeyboardMouse || prompts_[0]->shownFamily() != ctx_.inputFamily())
                         return std::string("the prompts did not switch to the pad");
                     waitForTooltip();
                     if (std::string why = checkTip(*bag_[cell]); !why.empty()) return "the pad's card: " + why;
                     const Item* shiv = inv_.itemAt(Loc::bag(cell));
                     const Item* sword = inv_.equipped(Slot::MainHand);
                     pad(wb::GamepadButton::A);
                     if (inv_.equipped(Slot::MainHand) != shiv || inv_.itemAt(Loc::bag(cell)) != sword)
                         return std::string("A did not equip the dagger");
                     // The open card now shows the sword that came back to the cell (refreshTooltip).
                     if (std::string why = checkTip(*bag_[cell]); !why.empty()) return "after A, the card: " + why;
                     if (primary_->label() != "Equip") return std::string("the prompt does not read Equip");
                     pad(wb::GamepadButton::A);
                     if (inv_.equipped(Slot::MainHand) != sword) return std::string("A did not equip the sword back");
                     const std::int64_t gold = gold_;
                     pad(wb::GamepadButton::X);
                     if (inv_.itemAt(Loc::bag(cell)) || gold_ != gold + shiv->value)
                         return std::string("X did not salvage the dagger");
                     return checkSlots();
                 }});
    s.push_back({"category tabs", [this] {
                     click(centreOf(tabs_->tabRect(1)));
                     if (category_ != Category::Weapons) return std::string("a click on Weapons did not filter");
                     if (std::string why = checkSlots(); !why.empty()) return why;
                     pad(wb::GamepadButton::RightShoulder);
                     if (category_ != Category::Armour || tabs_->current() != std::optional<std::size_t>(2))
                         return std::string("RB did not move to Armour");
                     if (std::string why = checkSlots(); !why.empty()) return why;
                     pad(wb::GamepadButton::LeftShoulder);
                     pad(wb::GamepadButton::LeftShoulder);
                     if (category_ != Category::All) return std::string("LB did not go back to All");
                     return checkLayout();
                 }});
    s.push_back({"search", [this] {
                     click(*search_);
                     if (search_->textInputOptions().kind != wb::TextInputKind::Search)
                         return std::string("the search field does not ask for a search keyboard");
                     type("ring");
                     if (query_ != "ring") return "the search reads '" + query_ + "'";
                     std::size_t hits = 0;
                     for (std::size_t i = 0; i < kBagSlots; ++i)
                         if (const Item* it = inv_.itemAt(Loc::bag(i)); it && matchesSearch(*it, "ring")) ++hits;
                     if (hits == 0) return std::string("nothing matches 'ring'");
                     if (matchCount_->text().rfind(std::to_string(hits) + " of ", 0) != 0)
                         return "the match count reads '" + matchCount_->text() + "'";
                     if (std::string why = checkSlots(); !why.empty()) return why;
                     for (int i = 0; i < 4; ++i) key(wb::Key::Backspace);
                     if (!query_.empty()) return std::string("Backspace did not clear the search");
                     return checkSlots();
                 }});
    s.push_back({"sort", [this] {
                     click(*bag_[0]);
                     const std::size_t total = inv_.itemTotal();
                     pad(wb::GamepadButton::Y);
                     if (!inv_.sortedBy(SortKey::Rarity) || sort_->selected() != std::optional<std::size_t>(0))
                         return std::string("Y did not sort by rarity");
                     click(*sort_);
                     settle();
                     key(wb::Key::Down);  // into the open list, at the selected entry
                     key(wb::Key::Down);
                     key(wb::Key::Down);
                     key(wb::Key::Enter);
                     settle();
                     if (!inv_.sortedBy(SortKey::Name) || sort_->selected() != std::optional<std::size_t>(2))
                         return std::string("the sort list did not sort by name");
                     if (inv_.itemTotal() != total) return std::string("sorting lost items");
                     return checkSlots();
                 }});
    s.push_back({"use a potion", [this] {
                     const std::size_t cell = cellOf("Draught of Mending");
                     const int count = inv_.at(Loc::bag(cell))->count, health = vitals_.health;
                     const int maxHealth = derive(hero(), inv_.equippedStats()).maxHealth;
                     click(centreOf(bag_[cell]->bounds()), 2);
                     if (inv_.at(Loc::bag(cell))->count != count - 1) return std::string("a right click did not use the potion");
                     if (vitals_.health != std::min(health + 180, maxHealth)) return std::string("the potion did not heal");
                     return checkSheet();
                 }});
    s.push_back({"double click a potion", [this] {
                     // The second click of a double click uses one; neither click acts on its own.
                     const std::size_t cell = cellOf("Draught of Mending");
                     const int count = inv_.at(Loc::bag(cell))->count;
                     click(*bag_[cell]);
                     click(*bag_[cell]);
                     if (inv_.at(Loc::bag(cell))->count != count - 1)
                         return std::string("a double click did not use exactly one potion");
                     return checkSheet();
                 }});
    s.push_back({"hover tooltip", [this] {
                     const std::size_t cell = cellOf("Scaleguard Cuirass");
                     pointer(wb::PointerAction::Move, centreOf(bag_[cell]->bounds()));
                     waitForTooltip();
                     if (std::string why = checkTip(*bag_[cell]); !why.empty()) return why;
                     const wb::Label* armour = tipLines_[0].delta;
                     if (!armour || armour->text() != "+26")
                         return "the armour change reads " + (armour ? armour->text() : std::string());
                     if (std::string why = checkFit(); !why.empty()) return why;
                     pointer(wb::PointerAction::Move, centreOf(heroName_->bounds()));
                     settle();
                     if (tipOpen()) return std::string("the tooltip stayed open off the slot");
                     resizeWindow({1000, 720});
                     return std::string();
                 }});
    s.push_back({"compact layout", [this] {
                     if (!compact_) return std::string("a 1000 wide window is not compact");
                     if (std::string why = checkLayout(); !why.empty()) return why;
                     resizeWindow(kWindowSize);
                     return std::string();
                 }});
    s.push_back({"wide again", [this] {
                     if (compact_) return std::string("the layout did not go back to wide");
                     return checkLayout();
                 }});
    return s;
}

std::vector<Step> Screen::padRun() {
    std::vector<Step> s;
    s.push_back({"pad navigation", [this] {
                     const std::size_t from = cellOf("Wyrmtooth Cleaver");
                     pad(wb::GamepadButton::DPadRight);
                     if (focus_ != bag_[from + 1]) return std::string("D-pad right did not move the cursor");
                     waitForTooltip();
                     if (std::string why = checkTip(*bag_[from + 1]); !why.empty()) return why;
                     const Item* ring = inv_.itemAt(Loc::bag(from + 1));
                     pad(wb::GamepadButton::A);
                     if (inv_.equipped(Slot::Ring2) != ring) return std::string("A did not wear the ring");
                     pad(wb::GamepadButton::RightShoulder);
                     if (category_ != Category::Weapons) return std::string("RB did not filter to weapons");
                     pad(wb::GamepadButton::Y);
                     if (!inv_.sortedBy(SortKey::Rarity)) return std::string("Y did not sort");
                     if (std::string why = checkSlots(); !why.empty()) return why;
                     return checkLayout();
                 }});
    return s;
}

std::vector<Step> Screen::script() {
    std::vector<Step> s;
    s.push_back({"opening", [this] {
                     if (std::string why = checkOpening(); !why.empty()) return why;
                     return checkLayout();
                 }});
    if (opts_.sweep) {
        wb::Size previous = kWindowSize;
        for (const wb::Size size : kSweep) {
            s.push_back({"size " + std::to_string(static_cast<int>(size.w)), [this, previous, size] {
                             if (std::string why = checkLayout(); !why.empty())
                                 return "at width " + std::to_string(static_cast<int>(previous.w)) + ": " + why;
                             resizeWindow(size);
                             return std::string();
                         }});
            previous = size;
        }
        s.push_back({"swept", [this] { return checkLayout(); }});
        return s;
    }
    if (opts_.pad) {
        for (Step& st : padRun()) s.push_back(std::move(st));
    } else if (!opts_.tooltip) {
        for (Step& st : tour()) s.push_back(std::move(st));
        return s;
    }
    // --tooltip and --pad: the card also fits a compact window.
    s.push_back({"resize", [this] {
                     resizeWindow({980, 700});
                     return std::string();
                 }});
    s.push_back({"compact", [this] {
                     if (!compact_) return std::string("a 980 wide window is not compact");
                     if (opts_.tooltip) {
                         if (std::string why = checkTip(*bag_[cellOf(kTooltipItem)]); !why.empty()) return why;
                     }
                     if (std::string why = checkLayout(); !why.empty()) return why;
                     resizeWindow(kWindowSize);
                     return std::string();
                 }});
    s.push_back({"wide", [this] {
                     // Back across the breakpoint: the tooltip stays open on its slot here too.
                     if (opts_.tooltip) {
                         if (std::string why = checkTip(*bag_[cellOf(kTooltipItem)]); !why.empty()) return why;
                     }
                     return checkLayout();
                 }});
    return s;
}

std::string Screen::checkEnd() const {
    if (!theme_->ok()) return "the theme file did not parse";
    if (!theme_->diagnostics().empty()) return "the theme file has diagnostics: " + theme_->diagnostics().front().format();
    if (inv_.itemTotal() + salvaged_ + used_ != openingTotal_) return "items were lost or copied";
    // The effects ran on the frames' clock and have all ended.
    if (fxRunning()) return "an effect is still running after the run";
    const double steps = fxTime_ / kFrameStep;
    if (std::abs(steps - std::round(steps)) > 1e-6) return "the effects did not step per frame";
    if (shell_->isTicking()) return "the real-time tick handler runs in a --frames run";
    if (std::string why = checkSheet(); !why.empty()) return why;
    if (std::string why = checkSlots(); !why.empty()) return why;
    return checkLayout();
}

}  // namespace inventory::gui
