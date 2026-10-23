// Dropdown: a select-only list in a Popup of the window's overlay.
#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>

#include "widget_text.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace {
constexpr std::array<std::string_view, 1> kParts{"arrow"};
constexpr float kArrowWidth = 10, kArrowHeight = 6;
constexpr float kArrowInset = 12;  // from the Dropdown's right edge to the arrow's
constexpr float kArrowStroke = 1.5f;
constexpr float kListMaxHeight = 320;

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
    DropdownItem(std::string text, int index) : text_(std::move(text)), index_(index) {}
    void setChosen(bool on) { setCheckedState(on); }
    int index() const { return index_; }

    Size measure(Size) override {
        const Insets pad = style().padding;
        const Size t = measureText(*this, text_, {});
        return {t.w + pad.left + pad.right, t.h + pad.top + pad.bottom};
    }
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "DropdownItem"; }

    // Up/Down and the D-pad move focus to the previous or next item, and are always consumed.
    bool handleEvent(const Event& e) override {
        const int step = verticalStep(e);
        if (step == 0) return false;
        Widget* list = parent();
        if (!list) return true;
        const auto kids = list->children();
        const auto n = static_cast<int>(kids.size());
        int i = 0;
        while (i < n && kids[static_cast<std::size_t>(i)].get() != this) ++i;
        for (int j = i + step; j >= 0 && j < n; j += step) {
            Widget* next = kids[static_cast<std::size_t>(j)].get();
            if (!next->visible() || !next->enabled() || !next->focusable()) continue;
            next->focus();  // focus handlers are user code: read nothing from kids after this
            if (next->hasFocus()) next->scrollIntoView();
            break;
        }
        return true;
    }

protected:
    void activate() override {
        for (const Widget* w = parent(); w; w = w->parent())
            if (auto* p = dynamic_cast<const Popup*>(w)) {
                if (auto* d = dynamic_cast<Dropdown*>(p->anchor())) d->choose(index_);
                return;
            }
    }
    void paintContent(Painter& p) override {
        paintText(p, *this, text_, bounds().inset(style().padding), style().foreground, {});
    }

private:
    std::string text_;
    int index_;
};

}  // namespace detail

Dropdown::Dropdown(std::vector<std::string> items) : items_(std::move(items)) {}

// Runs inside Widget::teardown's dispatch scope, so the removal is deferred.
Dropdown::~Dropdown() {
    if (!popup_) return;
    popupGone_.disconnect();
    std::exchange(popup_, nullptr)->remove();
}

Dropdown& Dropdown::setItems(std::vector<std::string> items) {
    discardList();
    items_ = std::move(items);
    selected_ = -1;
    invalidateLayout();
    return *this;
}

Dropdown& Dropdown::setSelected(int index) {
    selected_ = index >= 0 && index < static_cast<int>(items_.size()) ? index : -1;
    syncChecked();
    invalidatePaint();
    return *this;
}

std::string_view Dropdown::selectedText() const {
    return selected_ >= 0 ? std::string_view{items_[static_cast<std::size_t>(selected_)]} : std::string_view{};
}

Dropdown& Dropdown::setPlaceholder(std::string text) {
    placeholder_ = std::move(text);
    invalidateLayout();
    return *this;
}

bool Dropdown::isOpen() const { return popup_ && popup_->isOpen(); }

Widget* Dropdown::listArea() const {
    if (!popup_ || popup_->children().empty()) return nullptr;
    return popup_->children().front().get();
}

Widget* Dropdown::listItem(int i) const {
    Widget* area = listArea();
    if (!area || i < 0 || static_cast<std::size_t>(i) >= area->children().size()) return nullptr;
    return area->children()[static_cast<std::size_t>(i)].get();
}

void Dropdown::buildList(Window& win) {
    auto& p = win.overlay().add<Popup>();
    p.setMatchAnchorWidth(true);
    p.layout().maxSize.h = kListMaxHeight;
    auto& area = p.add<ScrollArea>();
    for (std::size_t i = 0; i < items_.size(); ++i)
        area.add<detail::DropdownItem>(items_[i], static_cast<int>(i)).setChosen(static_cast<int>(i) == selected_);
    popup_ = &p;
    popupGone_ = p.destroyed.connect([this] { popup_ = nullptr; });
}

void Dropdown::discardList() {
    close();  // runs focus handlers, which may remove the list themselves
    if (!popup_) return;
    popupGone_.disconnect();
    std::exchange(popup_, nullptr)->remove();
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
        std::exchange(popup_, nullptr)->remove();
    }
    if (!popup_) buildList(*win);
    syncChecked();
    Popup& p = *popup_;
    p.open(*this, Placement::Below);
    if (!p.isOpen()) return;  // refused: the window or this Dropdown is being torn down
    Widget* target = listItem(selected_ >= 0 ? selected_ : 0);
    if (!target) return;
    if (auto* area = dynamic_cast<ScrollArea*>(listArea())) area->scrollToChild(*target);
    if (win->focusVisible()) target->focus();  // last: focus handlers are user code
}

void Dropdown::close() {
    if (isOpen()) popup_->close();
}

void Dropdown::focusList() {
    Widget* target = listItem(selected_ >= 0 ? selected_ : 0);
    if (!target) return;
    target->focus();
    if (target->hasFocus()) target->scrollIntoView();
}

void Dropdown::activate() {
    if (isOpen()) close();
    else open();
}

bool Dropdown::handleEvent(const Event& e) {
    if (!isOpen() || verticalStep(e) == 0) return false;
    focusList();
    return true;
}

void Dropdown::choose(int index) {
    if (index < 0 || index >= static_cast<int>(items_.size())) return;
    // Handlers below may remove this Dropdown: the removal waits for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const bool differs = index != selected_;
    setSelected(index);
    close();
    focus();
    if (differs) changed.emit(index);
}

Size Dropdown::measure(Size) {
    const Insets pad = style().padding;
    // The placeholder counts even when empty, so an empty Dropdown keeps a line's height.
    Size m = detail::measureText(*this, placeholder_, {});
    for (const std::string& s : items_) {
        const Size t = detail::measureText(*this, s, {});
        m = {std::max(m.w, t.w), std::max(m.h, t.h)};
    }
    return {m.w + pad.left + pad.right, m.h + pad.top + pad.bottom};
}

std::span<const std::string_view> Dropdown::styleParts() const { return kParts; }

void Dropdown::paintContent(Painter& p) {
    const Rect content = bounds().inset(style().padding);
    if (selected_ >= 0)
        detail::paintText(p, *this, items_[static_cast<std::size_t>(selected_)], content, style().foreground, {});
    else if (!placeholder_.empty())
        detail::paintText(p, *this, placeholder_, content, theme().tokens().palette.textMuted, {});
    const Rect b = bounds();
    const float right = b.x + b.w - kArrowInset;
    const float cy = content.y + content.h * 0.5f;
    const Vec2 pts[] = {{right - kArrowWidth, cy - kArrowHeight * 0.5f},
                        {right - kArrowWidth * 0.5f, cy + kArrowHeight * 0.5f},
                        {right, cy - kArrowHeight * 0.5f}};
    p.strokePolyline(pts, kArrowStroke, partStyle(0).foreground);
}

}  // namespace wb
