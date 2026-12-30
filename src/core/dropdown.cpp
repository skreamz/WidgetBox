// Dropdown: a select-only list in a Popup of the window's overlay.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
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
}  // namespace

namespace detail {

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
    //   are consumed, also at the ends.
    // - Tab, Left/Right and D-pad left/right close the list (focus returns to the Dropdown) and
    //   are not consumed, so the built-in navigation moves on from the Dropdown.
    bool handleEvent(const Event& e) override {
        if (leavesList(e)) {
            if (Dropdown* d = owner()) d->close();
            return false;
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
        if (target == i) return true;
        // Hidden and disabled items are skipped: the first available item at or past the
        // target (moving away from this one), else the available one nearest before it.
        auto available = [&](int k) {
            const Widget* w = kids[static_cast<std::size_t>(k)].get();
            return w->visible() && w->enabled() && w->isFocusable();
        };
        const int dir = target > i ? 1 : -1;
        int pick = -1;
        for (int k = target; k >= 0 && k < n && pick < 0; k += dir)
            if (available(k)) pick = k;
        for (int k = target - dir; k != i && pick < 0; k -= dir)
            if (available(k)) pick = k;
        if (pick < 0) return true;
        Widget* next = kids[static_cast<std::size_t>(pick)].get();
        next->focus();  // focus handlers are user code: read nothing from kids after this
        if (next->hasFocus()) detail::scrollIntoViewInstant(*next);
        return true;
    }

protected:
    void activate() override {
        if (Dropdown* d = owner()) d->choose(index_);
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
    }

private:
    // The Dropdown whose list this item is in: the anchor of the enclosing Popup.
    Dropdown* owner() const {
        for (const Widget* w = parent(); w; w = w->parent())
            if (auto* p = dynamic_cast<const Popup*>(w)) return dynamic_cast<Dropdown*>(p->anchor());
        return nullptr;
    }
    static bool leavesList(const Event& e) {
        if (auto* k = std::get_if<KeyEvent>(&e))
            return k->down && (k->key == Key::Tab || k->key == Key::Left || k->key == Key::Right);
        if (auto* g = std::get_if<GamepadEvent>(&e))
            return g->down && (g->button == GamepadButton::DPadLeft || g->button == GamepadButton::DPadRight);
        return false;
    }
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
    auto& area = p.add<ScrollArea>();
    for (std::size_t i = 0; i < items_.size(); ++i)
        area.add<detail::DropdownItem>(items_[i], i).setChosen(i == selected_);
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
    Widget* target = listItem(selected_.value_or(0));
    if (!target) return;
    if (auto* area = dynamic_cast<ScrollArea*>(listArea())) area->scrollToChild(*target);
    if (win->focusVisible()) target->focus();  // last: focus handlers are user code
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

void Dropdown::focusList() {
    Widget* target = listItem(selected_.value_or(0));
    if (!target) return;
    target->focus();
    if (target->hasFocus()) detail::scrollIntoViewInstant(*target);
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
    if (!isOpen() || verticalStep(e) == 0) return false;
    focusList();
    return true;
}

void Dropdown::choose(std::size_t index) {
    if (index >= items_.size()) return;
    // Handlers below may remove this Dropdown: the removal waits for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Activate, this);  // a user pick (setSelected emits nothing)
        // A handler may have changed the items (a removal of this Dropdown waits for the guard).
        if (index >= items_.size()) return;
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
