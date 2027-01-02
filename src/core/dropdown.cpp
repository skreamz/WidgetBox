// Dropdown: a select-only list in a Popup of the window's overlay.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "access_tree_builder.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "type_ahead.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"
#include "layout_detail.hpp"

namespace wb {

namespace {
constexpr std::array<std::string_view, 2> kParts{"arrow", "placeholder"};
constexpr float kArrowWidth = 10, kArrowHeight = 6;
constexpr float kArrowInset = 12;  // from the edge where the layout ends to the arrow
constexpr float kArrowStroke = 1.5f;
constexpr float kListMaxHeight = 320;

// Equal floats by their bits, so a NaN style value still matches itself.
bool sameBits(float a, float b) { return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b); }

// +1 for Down / D-pad down, -1 for Up / D-pad up (presses only), else 0.
int verticalStep(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (!k->down) return 0;
        return k->key == Key::Down ? 1 : k->key == Key::Up ? -1 : 0;
    }
    if (auto* g = std::get_if<GamepadEvent>(&e)) {
        if (!g->down) return 0;
        return g->button == GamepadButton::DPadDown ? 1 : g->button == GamepadButton::DPadUp ? -1 : 0;
    }
    return 0;
}

// Tab, Left/Right and D-pad left/right: they close the list and go on from the Dropdown.
bool leavesList(const Event& e) {
    if (auto* k = std::get_if<KeyEvent>(&e))
        return k->down && (k->key == Key::Tab || k->key == Key::Left || k->key == Key::Right);
    if (auto* g = std::get_if<GamepadEvent>(&e))
        return g->down && (g->button == GamepadButton::DPadLeft || g->button == GamepadButton::DPadRight);
    return false;
}

char typedChar(const Event& e) {
    auto* k = std::get_if<KeyEvent>(&e);
    return k ? detail::typeAheadChar(*k) : char{0};
}

// Home, End, PageUp and PageDown.
bool isJump(const Event& e) {
    auto* k = std::get_if<KeyEvent>(&e);
    return k && k->down &&
           (k->key == Key::Home || k->key == Key::End || k->key == Key::PageUp || k->key == Key::PageDown);
}

// Whether the keys may put focus on a list's entry.
bool takesKeys(const Widget& item) { return item.visible() && item.enabled() && item.isFocusable(); }

// The Dropdown whose list w is in: the anchor of the enclosing Popup.
Dropdown* dropdownOf(const Widget& w) {
    for (const Widget* p = w.parent(); p; p = p->parent())
        if (auto* popup = dynamic_cast<const Popup*>(p)) return dynamic_cast<Dropdown*>(popup->anchor());
    return nullptr;
}
}  // namespace

namespace detail {

// The list's area. It takes the focus itself while no entry can: the keys then stay in the list as
// they do on an entry, and scroll it.
class DropdownList final : public ScrollArea {
public:
    bool focusable() const override {
        const auto& kids = children();
        return std::none_of(kids.begin(), kids.end(), [](const auto& c) { return takesKeys(*c); }) ||
               ScrollArea::focusable();
    }
    bool handleEvent(const Event& e) override {
        if (!hasFocus()) return ScrollArea::handleEvent(e);
        if (leavesList(e)) {
            if (Dropdown* d = dropdownOf(*this)) d->close();
            return false;
        }
        return ScrollArea::handleEvent(e) || verticalStep(e) != 0 || isJump(e) || typedChar(e) != 0;
    }

protected:
    // Named as the Dropdown while it can take the focus, as the popup always is.
    void describeAccessibility(AccessInfo& out) const override {
        ScrollArea::describeAccessibility(out);
        if (!out.name.empty() || !isFocusable()) return;
        if (const Dropdown* d = dropdownOf(*this)) AccessTreeBuilder::nameInto(*d, out.name);
    }
};

// One entry of a Dropdown's list. It holds no pointer to its Dropdown: activation finds it
// through the list popup's anchor, so either may be destroyed first.
class DropdownItem final : public Widget {
public:
    DropdownItem(std::string text, std::size_t index) : text_(std::move(text)), index_(index) {}
    void setChosen(bool on) { setCheckedState(on); }
    void setText(const std::string& text) {
        text_ = text;
        invalidateLayout();
    }
    std::size_t index() const { return index_; }

    Size measure(Size) override {
        const Insets pad = style().padding;
        const Size t = detail::measureText(*this, text_, {});
        return {t.w + pad.left + pad.right, t.h + pad.top + pad.bottom};
    }
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "DropdownItem"; }

    // In the list:
    // - Up/Down and the D-pad move focus to the previous or next item; Home/End to the first or
    //   last; PageUp/PageDown by a viewport of items. Hidden and disabled items are skipped. All
    //   are consumed, also at the ends, where they show this item again when it was scrolled away.
    // - Letters and digits are type-ahead (Dropdown::typeAhead), consumed also without a match.
    // - Tab, Left/Right and D-pad left/right close the list (focus returns to the Dropdown) and
    //   are not consumed, so the built-in navigation moves on from the Dropdown.
    bool handleEvent(const Event& e) override {
        if (leavesList(e)) {
            if (Dropdown* d = dropdownOf(*this)) d->close();
            return false;
        }
        if (const char c = typedChar(e)) {
            if (Dropdown* d = dropdownOf(*this)) d->typeAhead(c, index_);
            return true;
        }
        Widget* list = parent();
        const int step = verticalStep(e);
        std::optional<int> jump = jumpOf(e);
        if (step == 0 && !jump) return false;
        if (!list) return true;
        const auto kids = list->children();
        const auto n = static_cast<int>(kids.size());
        int i = 0;
        while (i < n && kids[static_cast<std::size_t>(i)].get() != this) ++i;
        const int target = std::clamp(step != 0 ? i + step : i + *jump, 0, n - 1);
        const auto stay = [this] {
            if (hasFocus()) detail::scrollIntoViewInstant(*this);
            return true;
        };
        if (target == i) return stay();
        // Hidden and disabled items are skipped: the first available item at or past the
        // target (moving away from this one), else the available one nearest before it.
        auto available = [&](int k) { return takesKeys(*kids[static_cast<std::size_t>(k)]); };
        const int dir = target > i ? 1 : -1;
        int pick = -1;
        for (int k = target; k >= 0 && k < n && pick < 0; k += dir)
            if (available(k)) pick = k;
        for (int k = target - dir; k != i && pick < 0; k -= dir)
            if (available(k)) pick = k;
        if (pick < 0) return stay();
        Widget* next = kids[static_cast<std::size_t>(pick)].get();
        next->focus();  // focus handlers are user code: read nothing from kids after this
        if (next->hasFocus()) detail::scrollIntoViewInstant(*next);
        return true;
    }

protected:
    void activate() override {
        if (Dropdown* d = dropdownOf(*this)) d->choose(index_);
    }
    void paintContent(Painter& p) override {
        paintText(p, *this, text_, detail::paddedBox(*this, style().padding), style().foreground, {});
    }
    // A list item named by its text, selected (not checked) while it is the Dropdown's
    // selection; Activate chooses it, as Enter does (Widget's default runs activate()).
    void describeAccessibility(AccessInfo& out) const override {
        Widget::describeAccessibility(out);
        out.role = AccessRole::ListItem;
        if (out.name.empty()) out.name = text_;
        out.states.selectable = true;
        out.states.selected = out.states.checked;
        out.states.checked = false;
        if (enabled()) return;
        out.actions.remove(AccessAction::Activate);  // as a disabled tab and a ComboBox's disabled row
        out.actions.remove(AccessAction::Focus);
    }

private:
    // The index offset for Home/End (to the ends) and PageUp/PageDown (a viewport of items).
    std::optional<int> jumpOf(const Event& e) const {
        auto* k = std::get_if<KeyEvent>(&e);
        if (!k || !k->down) return std::nullopt;
        constexpr int kFar = 1 << 30;
        switch (k->key) {
        case Key::Home: return -kFar;
        case Key::End: return kFar;
        case Key::PageUp: return -perPage();
        case Key::PageDown: return perPage();
        default: return std::nullopt;
        }
    }
    // How many items of this height fit in the list's viewport (at least 1).
    int perPage() const {
        const Widget* list = parent();
        const float h = bounds().h;
        if (!list || !(h > 0)) return 1;
        return std::max(1, static_cast<int>(list->bounds().h / h));
    }

    std::string text_;
    std::size_t index_;
};

}  // namespace detail

Dropdown::Dropdown(std::vector<std::string> items) : items_(std::move(items)) {}

// Runs inside Widget::teardown's dispatch scope, so the removal is deferred.
Dropdown::~Dropdown() {
    if (!popup_) return;
    popupGone_.disconnect();
    std::exchange(popup_, nullptr)->remove(Transition::Immediate);
}

Dropdown& Dropdown::setItems(std::vector<std::string> items) {
    detail::OwnText::appSet(*this, detail::OwnText::Text);
    // Closing runs focus handlers, which may remove this Dropdown: the removal waits for this
    // scope (also when called outside dispatch).
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    discardList();
    items_ = std::move(items);
    disabled_.clear();
    selected_.reset();
    measured_.valid = false;
    invalidateLayout();
    return *this;
}

void Dropdown::setOwnItem(std::size_t index, const std::string& text) {
    if (detail::OwnText::isAppSet(*this, detail::OwnText::Text) || index >= items_.size() || items_[index] == text)
        return;
    items_[index] = text;
    if (auto* item = dynamic_cast<detail::DropdownItem*>(listItem(index)); item && item->index() == index)
        item->setText(text);
    measured_.valid = false;
    invalidateLayout();
}

Dropdown& Dropdown::setSelected(std::optional<std::size_t> index) {
    selected_ = index && *index < items_.size() ? index : std::nullopt;
    syncChecked();
    invalidatePaint();
    return *this;
}

Dropdown& Dropdown::setItemEnabled(std::size_t index, bool on) {
    if (index >= items_.size() || itemEnabled(index) == on) return *this;
    if (disabled_.empty()) disabled_.resize(items_.size());
    disabled_[index] = !on;
    auto* item = dynamic_cast<detail::DropdownItem*>(listItem(index));
    if (!item || item->index() != index) return *this;
    // Focus handlers run below and may remove this Dropdown: the removal waits for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const bool waits = on && listArea()->hasFocus();  // the area has it while no entry can
    const bool loses = !on && item->hasFocus();
    item->setEnabled(on);
    Window* const win = window();
    if (waits || (loses && win && !win->focusedWidget())) focusList(index);
    return *this;
}

bool Dropdown::itemEnabled(std::size_t index) const {
    return index < items_.size() && (index >= disabled_.size() || !disabled_[index]);
}

std::string_view Dropdown::selectedText() const {
    return selected_ ? std::string_view{items_[*selected_]} : std::string_view{};
}

Dropdown& Dropdown::setPlaceholder(std::string text) {
    placeholder_ = std::move(text);
    measured_.valid = false;
    invalidateLayout();
    return *this;
}

bool Dropdown::isOpen() const { return popup_ && popup_->isOpen(); }

Widget* Dropdown::listArea() const {
    if (!popup_ || popup_->children().empty()) return nullptr;
    return popup_->children().front().get();
}

Widget* Dropdown::listItem(std::size_t i) const {
    Widget* area = listArea();
    if (!area || i >= area->children().size()) return nullptr;
    return area->children()[i].get();
}

void Dropdown::buildList(Window& win) {
    auto& p = win.overlay().add<Popup>();
    p.setMatchAnchorWidth(true);
    p.layout().maxSize.h = kListMaxHeight;
    auto& area = p.add<detail::DropdownList>();
    for (std::size_t i = 0; i < items_.size(); ++i) {
        auto& item = area.add<detail::DropdownItem>(items_[i], i);
        item.setChosen(i == selected_);
        item.setEnabled(itemEnabled(i));
    }
    popup_ = &p;
    popupGone_ = p.destroyed.connect([this] { popup_ = nullptr; });
}

void Dropdown::discardList() {
    close();  // runs focus handlers, which may remove the list themselves
    if (!popup_) return;
    popupGone_.disconnect();
    std::exchange(popup_, nullptr)->remove(Transition::Immediate);
}

void Dropdown::syncChecked() {
    Widget* area = listArea();
    if (!area) return;
    for (const auto& c : area->children())
        if (auto* item = dynamic_cast<detail::DropdownItem*>(c.get())) item->setChosen(item->index() == selected_);
}

void Dropdown::open() {
    typed_.clear();
    showList(std::nullopt);
}

void Dropdown::showList(std::optional<std::size_t> match) {
    Window* win = window();
    if (!win || items_.empty() || !enabled()) return;
    // A list whose entries were removed from outside is rebuilt.
    if (popup_ && (!listArea() || listArea()->children().size() != items_.size())) {
        popupGone_.disconnect();
        std::exchange(popup_, nullptr)->remove(Transition::Immediate);
    }
    if (!popup_) buildList(*win);
    syncChecked();
    Popup& p = *popup_;
    p.open(*this, Placement::Below);
    if (!p.isOpen()) return;  // refused: the window or this Dropdown is being torn down
    const std::size_t from = match.value_or(selected_.value_or(0));
    const bool takesFocus = match || win->focusVisible();
    Widget* const target = takesFocus ? focusTarget(from) : nullptr;
    auto* area = dynamic_cast<ScrollArea*>(listArea());
    Widget* const shown = target && target != area ? target : listItem(from);
    if (area && shown) area->scrollToChild(*shown);
    if (target) target->focus();  // last: focus handlers are user code
}

Widget* Dropdown::focusTarget(std::size_t from) const {
    Widget* const area = listArea();
    if (!area) return nullptr;
    const auto& kids = area->children();
    for (std::size_t i = from; i < kids.size(); ++i)
        if (takesKeys(*kids[i])) return kids[i].get();
    for (std::size_t i = std::min(from, kids.size()); i-- > 0;)
        if (takesKeys(*kids[i])) return kids[i].get();
    return area;
}

// moveTo closed the list before the move, so the popup moves closed.
void Dropdown::windowChanged(Window* /*old*/) {
    Window* win = window();
    if (!popup_ || !win || popup_->window() == win) return;
    if (!popup_->moveTo(win->overlay())) {  // the list is being removed: forget it
        popupGone_.disconnect();
        std::exchange(popup_, nullptr)->remove(Transition::Immediate);
    }
}

void Dropdown::close() {
    if (isOpen()) popup_->close();
}

void Dropdown::focusList(std::size_t from) {
    Widget* const target = focusTarget(from);
    if (!target) return;
    target->focus();
    if (target != listArea() && target->hasFocus()) detail::scrollIntoViewInstant(*target);
}

bool Dropdown::typeAhead(char c, std::optional<std::size_t> from) {
    const bool shown = isOpen();
    if (!shown) typed_.clear();  // what was typed in the last list, or matched nothing here
    const Context* const ctx = context();
    const std::size_t n = items_.size();
    const auto [prefix, start] = detail::typeAhead(typed_, typedAt_, c, ctx ? ctx->time() : 0,
                                                   ItemView::kTypeAheadSeconds, from.value_or(n), n);
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t i = (start + k) % n;
        if (!detail::typeAheadMatches(items_[i], prefix) || !itemEnabled(i)) continue;
        if (!shown) {
            showList(i);
            return isOpen();
        }
        // The app may have hidden or disabled the entry's widget.
        if (const Widget* item = listItem(i); !item || !takesKeys(*item)) continue;
        focusList(i);
        return true;
    }
    return false;
}

void Dropdown::activate() {
    if (isOpen()) close();
    else open();
}

void Dropdown::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.value = selectedText();
    const bool shown = isOpen();
    out.states.expandable = true;
    out.states.expanded = shown;
    if (!enabled()) return;
    out.actions.add(shown ? AccessAction::Collapse : AccessAction::Expand);
}

bool Dropdown::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    switch (action) {
    case AccessAction::Expand:
        open();
        return isOpen();
    case AccessAction::Collapse:
        if (!isOpen()) return false;
        close();
        return true;
    default: return Widget::performAccessibilityAction(action, args);
    }
}

bool Dropdown::handleEvent(const Event& e) {
    if (const char c = typedChar(e); c && hasFocus()) return typeAhead(c, selected_) || isOpen();
    if (!isOpen() || verticalStep(e) == 0) return false;
    focusList(selected_.value_or(0));
    return true;
}

void Dropdown::choose(std::size_t index) {
    if (!itemEnabled(index)) return;
    // Handlers below may remove this Dropdown: the removal waits for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Activate, this);  // a user pick (setSelected emits nothing)
        // A handler may have changed the items (a removal of this Dropdown waits for the guard).
        if (!itemEnabled(index)) return;
    }
    const bool differs = index != selected_;
    setSelected(index);
    close();
    focus();
    if (differs) changed.emit(index);
}

Size Dropdown::measure(Size) {
    const Insets pad = style().padding;
    // The text size is kept across layouts (measuring every item is O(items)): it depends only
    // on the texts, the provider and its faces (fontsGeneration: FontSystem::addFont), the font
    // and the scale, and the theme that chose the font.
    Context* ctx = context();
    const Theme& th = theme();
    MeasureCache key{.provider = ctx ? &ctx->fonts() : nullptr,
                     .fontsGeneration = ctx ? ctx->fonts().fontsGeneration() : 0,
                     .theme = &th,
                     .generation = th.generation(),
                     .family = std::string(detail::fontFamilyOf(*this)),
                     .weight = detail::fontKeyOf(*this).weight,
                     .italic = style().fontItalic,
                     .letterSpacing = style().letterSpacing,
                     .fontSize = style().fontSize,
                     .scale = ctx ? ctx->userScale() * window()->dpiScale() : 1.f};
    MeasureCache& c = measured_;
    if (!(c.valid && c.provider == key.provider && c.fontsGeneration == key.fontsGeneration &&
          c.theme == key.theme && c.generation == key.generation && c.family == key.family &&
          c.weight == key.weight && c.italic == key.italic && sameBits(c.letterSpacing, key.letterSpacing) &&
          c.fontSize == key.fontSize && c.scale == key.scale)) {
        // The placeholder counts even when empty, so an empty Dropdown keeps a line's height.
        Size m = detail::measureText(*this, placeholder_, {});
        for (const std::string& s : items_) {
            const Size t = detail::measureText(*this, s, {});
            m = {std::max(m.w, t.w), std::max(m.h, t.h)};
        }
        key.text = m;
        key.valid = true;
        c = std::move(key);
    }
    return {c.text.w + pad.left + pad.right, c.text.h + pad.top + pad.bottom};
}

std::span<const std::string_view> Dropdown::styleParts() const { return kParts; }

void Dropdown::paintContent(Painter& p) {
    const Rect content = detail::paddedBox(*this, style().padding);
    if (selected_)
        detail::paintText(p, *this, items_[*selected_], content, style().foreground, {});
    else if (!placeholder_.empty())
        detail::paintText(p, *this, placeholder_, content, partStyle(1).foreground, {});
    const Rect b = bounds();
    const float right = detail::rtl(*this) ? b.x + kArrowInset + kArrowWidth : b.x + b.w - kArrowInset;
    const float cy = content.y + content.h * 0.5f;
    const Vec2 pts[] = {{right - kArrowWidth, cy - kArrowHeight * 0.5f},
                        {right - kArrowWidth * 0.5f, cy + kArrowHeight * 0.5f},
                        {right, cy - kArrowHeight * 0.5f}};
    // The arrow is part "arrow"'s mark, over the square around the chevron.
    const Style& as = partStyle(0);
    const Rect chevron{right - kArrowWidth, cy - kArrowHeight * 0.5f, kArrowWidth, kArrowHeight};
    detail::paintMark(p, *this, 1, detail::markBox(chevron), as,
                      [&] { p.strokePolyline(pts, kArrowStroke, as.foreground); });
}

}  // namespace wb
