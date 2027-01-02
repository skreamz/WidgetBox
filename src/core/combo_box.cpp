// ComboBox: an editable TextField with a filtered list in a Popup that never takes focus.
#include "widgetbox/combo_box.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>

#include "mirror.hpp"
#include "skin_paint.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/popup.hpp"

namespace wb {

namespace {
constexpr std::array<std::string_view, 3> kParts{"selection", "placeholder", "arrow"};
constexpr float kChevronWidth = 10, kChevronHeight = 6;
constexpr float kChevronStroke = 1.5f;

char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lowered(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = lowerAscii(c);
    return out;
}
}  // namespace

namespace detail {

// A ComboBox's list: a ListView that never takes focus (not focusable, no focus on a press) and
// whose rows always look active. It holds no pointer to its ComboBox: a choice finds it through
// the popup's anchor, so either may be destroyed first. A mouse or pen press highlights its row
// and the release over that row chooses it; a tap chooses its row.
class ComboList final : public ListView {
public:
    std::string_view typeName() const override { return "ComboList"; }
    bool focusable() const override { return false; }
    bool focusOnPress() const override { return false; }

    // Highlights a row (the selection and the current row) and reveals it.
    void highlight(std::size_t row) { moveCurrent(row, false, false); }

    // Which rows are disabled; empty: none. Before the model's reset binds the rows.
    void setDisabledRows(std::vector<bool> rows) { disabledRows_ = std::move(rows); }
    void setRowEnabled(std::size_t row, bool on) {
        if (row >= disabledRows_.size()) disabledRows_.resize(row + 1);
        disabledRows_[row] = !on;
        if (ViewItem* item = itemAt(row)) item->setEnabled(on);
        invalidatePaint();  // a row out of view: its accessibility description
    }
    bool rowEnabled(std::size_t row) const { return row >= disabledRows_.size() || !disabledRows_[row]; }

    bool handleEvent(const Event& e) override {
        auto* p = std::get_if<PointerEvent>(&e);
        if (!p || !press_ || press_->type != p->type || press_->id != p->pointerId) return ListView::handleEvent(e);
        if (p->action == PointerAction::Cancel) {
            press_.reset();
            return ListView::handleEvent(e);
        }
        if (p->action != PointerAction::Up || p->button != 0) return ListView::handleEvent(e);
        const Press pr = *std::exchange(press_, std::nullopt);
        const bool over = captureWithin(*p) && indexAt(p->pos) == pr.row;
        const bool used = ListView::handleEvent(e);
        if (!over) return used;
        if (ComboBox* c = owner()) c->chooseRow(pr.row);  // user code: last
        return true;
    }

protected:
    bool rowsActive() const override { return true; }
    void bindItem(ViewItem& item, std::size_t index) override {
        item.setEnabled(rowEnabled(index));
        ListView::bindItem(item, index);
    }
    void describeAccessibilityRow(std::size_t index, AccessInfo& out) const override {
        ListView::describeAccessibilityRow(index, out);
        if (rowEnabled(index)) return;
        out.states.disabled = true;
        out.states.focused = false;  // the view's current row stays behind when nothing is highlighted
        out.actions = {};
    }
    bool performAccessibilityRowAction(std::size_t index, AccessAction action, const AccessArgs& args) override {
        if (!rowEnabled(index)) return false;
        if (action != AccessAction::Activate) return ListView::performAccessibilityRowAction(index, action, args);
        // As a click; the view's own way would only emit activated.
        ComboBox* const c = owner();
        if (!enabled() || !c || c->readOnly()) return false;
        c->chooseRow(index);  // last: user code
        return true;
    }
    bool handleItemPress(std::size_t index, const PointerEvent& e) override {
        if (e.type == PointerType::Touch) {  // a tap's release
            if (ComboBox* c = owner()) c->chooseRow(index);  // user code
            return true;
        }
        if (e.button == 0) press_ = Press{e.type, e.pointerId, index};
        return false;  // the press highlights the row
    }

private:
    struct Press {
        PointerType type;
        std::uint64_t id;
        std::size_t row;
    };
    ComboBox* owner() const {
        for (const Widget* w = parent(); w; w = w->parent())
            if (auto* p = dynamic_cast<const Popup*>(w)) return dynamic_cast<ComboBox*>(p->anchor());
        return nullptr;
    }
    std::optional<Press> press_;
    std::vector<bool> disabledRows_;
};

}  // namespace detail

ComboBox::ComboBox(std::vector<std::string> items, std::string text)
    : TextField(std::move(text)), items_(std::move(items)) {}

// Runs inside Widget::teardown's dispatch scope, so the removal is deferred.
ComboBox::~ComboBox() { dropList(); }

void ComboBox::dropList() {
    if (!popup_) return;
    popupGone_.disconnect();
    std::exchange(popup_, nullptr)->remove(Transition::Immediate);
}

detail::ComboList* ComboBox::list() const {
    if (!popup_ || popup_->children().empty()) return nullptr;
    return dynamic_cast<detail::ComboList*>(popup_->children().front().get());
}

ComboBox& ComboBox::setItems(std::vector<std::string> items) {
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const std::optional<std::size_t> keep = highlighted();
    const std::optional<std::string> keepText = keep ? std::optional<std::string>(items_[*keep]) : std::nullopt;
    items_ = std::move(items);
    disabled_.clear();
    if (!isOpen()) return *this;
    std::vector<std::size_t> rows = matches(filtered_);
    if (rows.empty()) {
        close();
        return *this;
    }
    showRows(rows, filtered_);
    if (keepText)
        for (std::size_t r = 0; r < rows.size(); ++r)
            if (items_[rows[r]] == *keepText) {
                highlightRow(r);
                break;
            }
    return *this;
}

ComboBox& ComboBox::setItemEnabled(std::size_t index, bool on) {
    if (index >= items_.size() || itemEnabled(index) == on) return *this;
    if (disabled_.empty()) disabled_.resize(items_.size());
    disabled_[index] = !on;
    detail::ComboList* const l = isOpen() ? list() : nullptr;
    const auto at = std::find(shown_.begin(), shown_.end(), index);
    if (!l || at == shown_.end()) return *this;
    const auto row = static_cast<std::size_t>(at - shown_.begin());
    const bool lit = highlightedRow() == row;
    l->setRowEnabled(row, on);
    if (!on && lit) {
        l->clearSelection();
        highlightNear(row);
    }
    return *this;
}

bool ComboBox::itemEnabled(std::size_t index) const {
    return index < items_.size() && (index >= disabled_.size() || !disabled_[index]);
}

ComboBox& ComboBox::setFilter(ComboFilter f) {
    filter_ = f;
    if (isOpen() && filtered_) refilter();
    return *this;
}

ComboBox& ComboBox::setCustomTextAllowed(bool on) {
    customText_ = on;
    return *this;
}

std::optional<std::size_t> ComboBox::currentIndex() const {
    for (std::size_t i = 0; i < items_.size(); ++i)
        if (items_[i] == text()) return i;
    return std::nullopt;
}

bool ComboBox::namesEnabledItem() const {
    for (std::size_t i = 0; i < items_.size(); ++i)
        if (items_[i] == text() && itemEnabled(i)) return true;
    return false;
}

ComboBox& ComboBox::setCurrentIndex(std::optional<std::size_t> index) {
    const bool valid = index && *index < items_.size();
    return setText(valid ? items_[*index] : std::string());
}

ComboBox& ComboBox::setText(std::string text) {
    TextField::setText(std::move(text));
    if (isOpen() && filtered_) refilter();
    return *this;
}

bool ComboBox::isOpen() const { return popup_ && popup_->isOpen(); }

std::vector<std::size_t> ComboBox::shownItems() const { return isOpen() ? shown_ : std::vector<std::size_t>{}; }

std::optional<std::size_t> ComboBox::highlightedRow() const {
    if (!isOpen()) return std::nullopt;
    detail::ComboList* l = list();
    if (!l) return std::nullopt;
    const std::optional<std::size_t> c = l->currentIndex();
    if (!c || *c >= shown_.size() || !l->isSelected(*c)) return std::nullopt;
    return c;
}

std::optional<std::size_t> ComboBox::highlighted() const {
    const std::optional<std::size_t> r = highlightedRow();
    if (!r) return std::nullopt;
    return shown_[*r];
}

void ComboBox::highlightRow(std::size_t row) {
    if (detail::ComboList* l = list()) l->highlight(row);
}

std::optional<std::size_t> ComboBox::enabledRow(std::size_t from, bool down) const {
    for (std::size_t r = from; r < shown_.size(); down ? ++r : --r)  // past 0 it wraps to a huge one
        if (itemEnabled(shown_[r])) return r;
    return std::nullopt;
}

void ComboBox::highlightNear(std::size_t row) {
    std::optional<std::size_t> to = enabledRow(row, true);
    if (!to) to = enabledRow(row, false);
    if (to) highlightRow(*to);
}

std::vector<std::size_t> ComboBox::matches(bool filtered) const {
    std::vector<std::size_t> out;
    const std::string needle = lowered(text());
    for (std::size_t i = 0; i < items_.size(); ++i) {
        bool ok = true;
        if (filtered && filter_ != ComboFilter::ShowAll && !needle.empty()) {
            const std::string hay = lowered(items_[i]);
            ok = filter_ == ComboFilter::Prefix ? hay.starts_with(needle) : hay.find(needle) != std::string::npos;
        }
        if (ok) out.push_back(i);
    }
    return out;
}

void ComboBox::buildList(Window& win) {
    auto& p = win.overlay().add<Popup>();
    p.setMatchAnchorWidth(true);
    p.setPassThrough(this);
    model_ = std::make_shared<StringListModel>();
    p.add<detail::ComboList>().setModel(model_);
    popup_ = &p;
    popupGone_ = p.destroyed.connect([this] { popup_ = nullptr; });
}

void ComboBox::showRows(std::vector<std::size_t> rows, bool filtered) {
    Window* win = window();
    if (!win || !enabled() || readOnly() || rows.empty()) return;  // read-only: never opens
    // A list whose ListView was removed from outside is rebuilt.
    if (popup_ && !list()) dropList();
    if (!popup_) buildList(*win);
    detail::ComboList* l = list();
    std::vector<std::string> texts;
    texts.reserve(rows.size());
    for (const std::size_t i : rows) texts.push_back(items_[i]);
    std::vector<bool> off;
    if (!disabled_.empty())
        for (const std::size_t i : rows) off.push_back(!itemEnabled(i));
    l->setDisabledRows(std::move(off));
    shown_ = std::move(rows);
    filtered_ = filtered;
    model_->setRows(std::move(texts));  // a reset: no highlight
    l->layout().maxSize.h = static_cast<float>(kMaxVisibleRows) * l->rowHeight();
    if (!popup_->isOpen()) popup_->open(*this, Placement::Below);
}

void ComboBox::open() {
    if (!window() || items_.empty() || !enabled()) return;
    const std::optional<std::size_t> current = currentIndex();
    showRows(matches(false), false);
    if (!isOpen()) return;  // refused: the window or this ComboBox is being torn down
    highlightNear(current.value_or(0));
}

void ComboBox::close() {
    if (isOpen()) popup_->close();
}

void ComboBox::toggle() {
    if (isOpen()) close();
    else open();
}

void ComboBox::refilter() {
    std::vector<std::size_t> rows = matches(true);
    if (rows.empty()) {
        close();
        return;
    }
    showRows(std::move(rows), true);
}

void ComboBox::moveHighlight(bool down) {
    if (shown_.empty()) return;
    const std::optional<std::size_t> cur = highlightedRow();
    const std::size_t none = down ? 0 : shown_.size() - 1;
    std::optional<std::size_t> to = enabledRow(!cur ? none : down ? *cur + 1 : *cur - 1, down);
    if (!to) to = cur;  // at the end: shows the row again when it was scrolled away
    if (to) highlightRow(*to);
}

void ComboBox::chooseRow(std::size_t row) {
    if (row >= shown_.size() || readOnly()) return;
    const std::size_t index = shown_[row];
    if (!itemEnabled(index)) return;
    // Handlers below may remove this ComboBox: the removal waits for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Activate, this);  // a user pick (setCurrentIndex emits nothing)
        // A handler may have changed the items or the shown rows.
        if (row >= shown_.size() || shown_[row] != index || !itemEnabled(index) || readOnly()) return;
    }
    const EmitScope scope(*this, false);  // a commit of its own, also when a changed handler causes it
    TextField::setText(items_[index]);
    // Read before itemChosen's handlers run: they may set another text.
    const std::string chosen = text();
    close();
    itemChosen.emit(index);
    committed.emit(chosen);
}

void ComboBox::internalCommitText() {
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    close();
    if (text() == baseline_) return;
    // Dropped: an entry typed before the field became read-only, and custom text that is refused.
    if (readOnly() || (!customText_ && !namesEnabledItem())) TextField::setText(baseline_);
    else emitCommitted();
}

// ---- Input ----

bool ComboBox::onArrow(Vec2 windowPoint) const {
    const Rect b = bounds();
    const Rect c = contentBox();
    const float x0 = detail::rtl(*this) ? b.x : c.x + c.w;  // from the text box to the field's end
    const float x1 = detail::rtl(*this) ? c.x : b.x + b.w;
    return windowPoint.x >= x0 && windowPoint.x < x1 && windowPoint.y >= b.y && windowPoint.y < b.y + b.h;
}

bool ComboBox::handleEvent(const Event& e) {
    // A host may send the event itself, and the handlers may remove this ComboBox.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        const bool touch = p->type == PointerType::Touch;
        // The cursor is an arrow over the arrow part (mouse and pen hover).
        if (!touch && (p->action == PointerAction::Move || p->action == PointerAction::Down ||
                       p->action == PointerAction::Leave)) {
            const bool over = p->action != PointerAction::Leave && onArrow(p->pos);
            if (over != arrowHover_) {
                arrowHover_ = over;
                refreshCursor();
            }
        }
        if (arrowPress_ && arrowPress_->type == p->type && arrowPress_->id == p->pointerId) {
            switch (p->action) {
            case PointerAction::Up: {
                arrowPress_.reset();
                if (touch && holdsCapture(*p) && onArrow(p->pos)) toggle();
                return !touch;
            }
            case PointerAction::Cancel: arrowPress_.reset(); return false;
            case PointerAction::Down:
            case PointerAction::Move: return !touch;
            case PointerAction::Leave: return false;
            }
        }
        if (p->action == PointerAction::Down && p->button == 0 && enabled() && onArrow(p->pos)) {
            dismissTouchSelection();  // a press on the field hides the touch selection
            arrowPress_ = ArrowPress{p->type, p->pointerId};
            if (touch) return false;  // a touch Down is never consumed: the tap toggles at its release
            toggle();
            return true;
        }
        return TextField::handleEvent(e);
    }
    if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && hasFocus() && !composing()) {
        if (dismissTouchSelection(*k)) return true;  // also for a key handled here
        if (handleKey(*k)) return true;
    }
    const bool edits = std::holds_alternative<TextInputEvent>(e) || std::holds_alternative<KeyEvent>(e);
    if (!edits) return TextField::handleEvent(e);
    // Enter edits nothing itself: another text is a handler's.
    if (auto* k = std::get_if<KeyEvent>(&e); k && k->key == Key::Enter) return TextField::handleEvent(e);
    const std::string before = text();
    const bool used = TextField::handleEvent(e);
    // A changed handler that removed this ComboBox leaves it here until the dispatch ends; its
    // destructor then removes any list this opens.
    if (text() != before && hasFocus()) refilter();
    return used;
}

void ComboBox::internalCommandEdited() {
    if (hasFocus()) refilter();  // as typing does
}

PlatformBackend::Cursor ComboBox::cursor() const {
    // The pointer may have moved on to another widget since the last Move here (no event says so).
    const bool over = arrowHover_ && state().has(WidgetState::Hovered);
    return over ? PlatformBackend::Cursor::Arrow : TextField::cursor();
}

bool ComboBox::handleKey(const KeyEvent& k) {
    const bool alt = k.mods.alt && !k.mods.ctrl && !k.mods.super;
    const bool plain = !k.mods.alt && !k.mods.ctrl && !k.mods.super && !k.mods.shift;
    switch (k.key) {
    case Key::F4:
        if (!plain || readOnly()) return false;  // read-only: the list never opens, the key bubbles
        toggle();
        return true;
    case Key::Down:
        if (alt) {
            if (readOnly()) return false;
            toggle();
            return true;
        }
        if (!plain) return false;
        if (!isOpen()) {
            open();
            return isOpen();
        }
        moveHighlight(true);
        return true;
    case Key::Up:
        if (alt) {
            if (!isOpen()) return false;
            close();
            return true;
        }
        if (!plain || !isOpen()) return false;
        moveHighlight(false);
        return true;
    case Key::Enter: {
        if (k.repeat) return false;
        if (const std::optional<std::size_t> row = highlightedRow()) {
            chooseRow(*row);
            return true;
        }
        return false;  // TextField commits the text (internalCommitText), then emits submitted
    }
    default: return false;
    }
}

void ComboBox::focusChanged(bool gained) {
    TextField::focusChanged(gained);
    if (!gained) oweCommit();  // also without an edit: it closes the list
}

// moveTo closed the list before the move, so the popup moves closed.
void ComboBox::windowChanged(Window* old) {
    TextField::windowChanged(old);
    Window* win = window();
    if (!popup_ || !win || popup_->window() == win) return;
    if (!popup_->moveTo(win->overlay())) dropList();  // the list is being removed: forget it
}

// ---- Looks ----

std::span<const std::string_view> ComboBox::styleParts() const { return kParts; }

void ComboBox::paintContent(Painter& p) {
    TextField::paintContent(p);
    const Rect c = contentBox();
    const float cx = detail::rtl(*this) ? c.x - kArrowWidth * 0.5f : c.x + c.w + kArrowWidth * 0.5f;
    const float cy = c.y + c.h * 0.5f;
    const Vec2 pts[] = {{cx - kChevronWidth * 0.5f, cy - kChevronHeight * 0.5f},
                        {cx, cy + kChevronHeight * 0.5f},
                        {cx + kChevronWidth * 0.5f, cy - kChevronHeight * 0.5f}};
    // The arrow is part "arrow"'s mark, over the square around the chevron.
    const Style& as = partStyle(2);
    const Rect chevron{cx - kChevronWidth * 0.5f, cy - kChevronHeight * 0.5f, kChevronWidth, kChevronHeight};
    detail::paintMark(p, *this, 3, detail::markBox(chevron), as,
                      [&] { p.strokePolyline(pts, kChevronStroke, as.foreground); });
}

// ---- Accessibility ----

void ComboBox::describeAccessibility(AccessInfo& out) const {
    TextField::describeAccessibility(out);
    out.role = AccessRole::ComboBox;
    const bool shown = isOpen();
    out.states.expandable = true;
    out.states.expanded = shown;
    if (enabled() && (shown || !readOnly())) out.actions.add(shown ? AccessAction::Collapse : AccessAction::Expand);
}

bool ComboBox::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    switch (action) {
    case AccessAction::Expand:
        open();
        return isOpen();
    case AccessAction::Collapse:
        if (!isOpen()) return false;
        close();
        return true;
    default: return TextField::performAccessibilityAction(action, args);
    }
}

}  // namespace wb
