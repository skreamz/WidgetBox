// ItemView's editing in place: one TextField over a row's text, opened by F2, a double click or
// beginEdit and ended by its keys, by focus leaving it, or by its row going away.
//
// User code runs from here in many places (the model, the edit signals, focus handlers), and any
// of it may change the rows, end the edit, start another one or remove the view. So every entry
// point holds a dispatch scope (removals wait, the view and the field stay alive), and after
// user code looks again at edit_, at the followed key and at whether the view is going.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "block_move.hpp"
#include "list_edit.hpp"
#include "popup_focus.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"

namespace wb {

using detail::kNotEditable;

namespace {

float positiveOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

}  // namespace

namespace detail {

// The field. It reports to its view until the edit ends (detach); it is then only waiting to be
// removed.
class ItemEditor final : public TextField {
public:
    explicit ItemEditor(ItemView& view) : view_(&view) {
        setVisible(false, Transition::Immediate);  // shown by beginEdit, without an appear animation
        setTag("item-editor");
        changed.connect([this](const std::string&) { clearRefusal(); });
        submitted.connect([this](const std::string&) {
            if (view_) view_->commitEditor();
        });
    }
    ~ItemEditor() override {
        if (view_) view_->editorDestroyed();
    }

    void detach() noexcept { view_ = nullptr; }

    // Shows why the model refused the text, until the next change of it.
    void refuse(std::string message) {
        if (message.empty()) message = kNotEditable;
        refused_ = true;
        setInvalidReason(message);
        if (Window* w = window()) w->showTooltip(*this, std::move(message));
    }

    bool handleEvent(const Event& e) override {
        const auto* k = std::get_if<KeyEvent>(&e);
        if (!k || !k->down || !view_) return TextField::handleEvent(e);
        const bool command = k->mods.ctrl || k->mods.alt || k->mods.super;
        const bool tab = k->key == Key::Tab && !command;
        switch (k->key) {
        case Key::Tab:
            if (!tab) return TextField::handleEvent(e);
            break;
        case Key::Escape:
        case Key::Up:
        case Key::Down:
        case Key::PageUp:
        case Key::PageDown: break;
        default: return TextField::handleEvent(e);
        }
        if (k->key == Key::Escape) {
            dismiss(k);
            return true;
        }
        if (composing()) return true;  // the input method's
        dismissTouchSelection(*k);
        if (tab) view_->tabFromEditor(k->mods.shift);
        return true;  // Up, Down and the page keys neither leave the field nor scroll the view
    }

    // Escape, or (in a popup) Back or a gamepad's B (no key): one step out of the edit.
    void dismiss(const KeyEvent* k) {
        if (composing()) return;                     // the input method's
        if (k && dismissTouchSelection(*k)) return;  // hides the touch edit bar first
        if (view_) view_->cancelEditor();
    }

protected:
    bool skipsTab() const override { return true; }  // the view and its editor are one stop
    void focusChanged(bool gained) override {
        TextField::focusChanged(gained);
        if (view_) view_->editorFocusChanged(gained);
    }

private:
    void clearRefusal() {
        if (!std::exchange(refused_, false)) return;
        setInvalidReason({});
        if (Window* w = window(); w && w->tooltipAnchor() == this) w->hideTooltip();
    }

    ItemView* view_;
    bool refused_ = false;
};

}  // namespace detail

// ---- What a subclass answers ----

bool ItemView::canEditItem(ItemKey, std::size_t) const { return false; }

std::optional<std::string> ItemView::commitItemEdit(ItemKey, std::size_t, std::string) { return kNotEditable; }

std::string ItemView::editText(ItemKey, std::size_t) const { return {}; }

std::optional<std::size_t> ItemView::editColumn(std::size_t, std::optional<Vec2>) const { return 0; }

Rect ItemView::editorBox(std::size_t index, std::size_t) const {
    const Rect row = itemRect(index);
    // A row without an item is out of view: where exactly the text would be does not matter.
    const ViewItem* item = boundAt(index);
    return item ? item->textBox(row) : row;
}

std::optional<std::pair<ItemKey, std::size_t>> ItemView::nextEditable(ItemKey key, std::size_t column,
                                                                      bool backwards) const {
    const std::optional<std::size_t> from = indexOfKey(key);
    if (!from) return std::nullopt;
    // canEditItem is user code: count() is read afresh each time.
    for (std::size_t i = *from; backwards ? i > 0 : i + 1 < count();) {
        i = backwards ? i - 1 : i + 1;
        if (i >= count()) return std::nullopt;
        const ItemKey k = keyAt(i);
        if (canEditItem(k, column)) return std::pair{k, column};
    }
    return std::nullopt;
}

// ---- State ----

ItemView& ItemView::setEditable(bool on) {
    editable_ = on;
    if (!on) cancelEditor();  // user code
    return *this;
}

bool ItemView::editing() const { return edit_ && !edit_->gone; }

std::optional<std::pair<ItemKey, std::size_t>> ItemView::editedCell() const {
    if (!editing()) return std::nullopt;
    return std::pair{edit_->key, edit_->column};
}

TextField* ItemView::editorField() const { return editing() ? edit_->field : nullptr; }

bool ItemView::overEditor(Vec2 point) const {
    const TextField* field = editorField();
    return field && field->bounds().contains(point);
}

// ---- Following the model ----

void ItemView::watchEmissions(Emissions e) {
    // Emissions under way do not reach slots connected now, and the view reads the rows as they
    // are: they count as handled.
    for (std::size_t i = 0; i < e.size(); ++i) handled_[i] = e[i] ? e[i]->started : 0;
    emissions_ = std::move(e);
    early_.clear();
    followHeld_ = false;
}

std::size_t ItemView::unhandledSignals() const {
    std::size_t n = 0;
    for (std::size_t i = 0; i < emissions_.size(); ++i)
        if (const auto& e = emissions_[i]; e && e->depth > 0) n += static_cast<std::size_t>(e->started - handled_[i]);
    return n;
}

void ItemView::dropMissedSignals() {
    bool missed = false;
    for (std::size_t i = 0; i < emissions_.size(); ++i) {
        const auto& e = emissions_[i];
        if (!e || e->started - handled_[i] <= static_cast<std::uint64_t>(e->depth)) continue;
        missed = true;
        if (e->depth == 0) handled_[i] = e->started;
    }
    if (!missed) return;
    early_.clear();
    eachFollowed([](ItemKey&, bool& gone) { gone = true; });
    requestAfterLayout();  // the edit ends there
}

void ItemView::modelSignalled(ModelSignal s) {
    dropMissedSignals();
    const auto i = static_cast<std::size_t>(s);
    if (emissions_[i] && handled_[i] < emissions_[i]->started) ++handled_[i];
    // At once, before a subclass reads the new rows: that may run user code.
    if (s == ModelSignal::Reset) eachFollowed([](ItemKey&, bool& gone) { gone = true; });
}

void ItemView::rowsSignalled(ModelSignal s, std::size_t first, std::size_t n, std::size_t to) {
    modelSignalled(s);
    followHeld_ = false;
    const std::size_t outer = unhandledSignals();
    if (outer == 0 && early_.empty()) return;  // in order: the items* call moves the keys
    // The emissions still to come are a stack, and this one was its top. So the changes heard
    // while this one was still to come (their `outer` is above this one's) were made after it.
    const auto later = std::find_if(early_.begin(), early_.end(), [&](const RowChange& c) { return c.outer > outer; });
    for (auto it = later; it != early_.end(); ++it) it->outer = outer;
    early_.insert(later, RowChange{s, first, n, to, outer});
    followHeld_ = true;
    if (outer > 0) return;
    for (const RowChange& c : early_) moveFollowed(c.kind, c.first, c.n, c.to);
    early_.clear();
    followCheck_ = true;
    requestAfterLayout();  // the items* call may find nothing to do, and so not look
}

void ItemView::followChange(ModelSignal kind, ItemKey first, std::uint64_t n, ItemKey to) {
    if (!std::exchange(followHeld_, false)) moveFollowed(kind, first, n, to);
}

void ItemView::moveFollowed(ModelSignal kind, ItemKey first, std::uint64_t n, ItemKey to) {
    if (kind != ModelSignal::Reset && n == 0) return;
    eachFollowed([&](ItemKey& k, bool& gone) {
        switch (kind) {
        case ModelSignal::Reset: gone = true; break;
        case ModelSignal::Moved: k = detail::BlockMove(first, n, to)(k); break;
        case ModelSignal::Inserted:
            if (k < first) break;
            if (std::numeric_limits<ItemKey>::max() - k < n) gone = true;
            else k += n;
            break;
        case ModelSignal::Removed:
            if (k < first) break;
            if (k - first < n) gone = true;
            else k -= n;
            break;
        }
    });
}

// ---- Starting ----

bool ItemView::mayEdit(const FollowedKey& key, std::size_t column) const {
    if (!editable_ || hasItemDelegate() || key.gone || behindModel()) return false;
    const std::optional<std::size_t> index = indexOfKey(key.key);
    return index && *index < count_ && canEditItem(key.key, column);  // user code last
}

bool ItemView::beginEdit(ItemKey key, std::size_t column) {
    Window* const win = window();
    if (!win || removalPendingFor(*this)) return false;
    Context::DispatchGuard guard(*context());
    dropMissedSignals();
    FollowedKey target(*this, key);
    if (!mayEdit(target, column) || gone(win)) return false;
    // The field of an edit that this one follows keeps the focus until the new field takes it.
    const TextField* const before = edit_ ? edit_->field : nullptr;
    if (!tryCommit(false)) return false;
    // Whether user code since left things as they were: the view here, no other edit, and the
    // row still there and editable. Otherwise the focus must not stay in the old field.
    const auto start = [&] {
        if (gone(win) || edit_ || !mayEdit(target, column) || gone(win) || edit_) return false;
        std::string text = editText(target.key, column);
        if (gone(win) || edit_ || target.gone) return false;
        if (!setCurrent(target.key) || gone(win) || edit_ || target.gone) return false;
        const std::optional<std::size_t> index = indexOfKey(target.key);
        if (!index || *index >= count_) return false;
        // The press that starts an edit does nothing else: no drag, no selection at its release.
        pending_.reset();
        dragPress_.reset();
        touch_.reset();
        touchDrag_.reset();
        lastPress_.reset();
        requestReveal(*index, RevealAlign::Nearest, false);
        const auto edit = std::make_shared<Edit>();
        detail::ItemEditor& field = add<detail::ItemEditor>(*this);
        field.setText(std::move(text));
        edit->key = target.key;
        edit->column = column;
        edit->shown = field.text();
        edit->field = &field;
        edit_ = edit;
        field.setVisible(true, Transition::Immediate);
        field.focus();  // user code: blurred and focused handlers
        if (edit_ != edit) return false;
        if (gone(win) || edit->gone || !field.hasFocus()) {
            endEdit(false, false);  // not announced: silent
            return false;
        }
        field.selectAll();
        edit->announced = true;
        editStarted.emit(edit->key, column, field);
        return edit_ == edit && !edit->gone && !gone(win);
    };
    if (start()) return true;
    if (before && !edit_ && before->hasFocus() && !removalPendingFor(*this)) focus();
    return false;
}

bool ItemView::editCurrent() {
    const std::optional<ItemKey> key = current();
    if (!key || !editable_) return false;
    const std::optional<std::size_t> column = editColumn(cur_, std::nullopt);
    return column && beginEdit(*key, *column);
}

void ItemView::rowDoubleClicked(std::size_t index, Vec2 point) {
    if (editable_ && editOnDoubleClick_) {
        if (const std::optional<std::size_t> column = editColumn(index, point)) {
            Window* const win = window();
            const std::uint64_t gen = gen_;
            const FollowedKey key(*this, keyAt(index));
            const bool can = mayEdit(key, *column);  // user code
            if (gone(win) || gen != gen_) return;
            if (can) {
                beginEdit(key.key, *column);
                return;
            }
        }
    }
    itemDoubleClicked(index);
}

// ---- Ending ----

bool ItemView::tryCommit(bool refocus) {
    const std::shared_ptr<Edit> edit = edit_;
    if (!edit) return true;
    if (edit->committing) return false;
    dropMissedSignals();
    if (behindModel()) {
        // The key may name another row in the model: again once the view has caught up.
        edit->retry = true;
        requestAfterLayout();
        return false;
    }
    edit->retry = false;
    if (edit->gone || !edit->field || edit->field->text() == edit->shown) {
        endEdit(false, refocus);
        return true;
    }
    std::optional<std::string> refusal;
    {
        struct Committing {
            bool& on;
            explicit Committing(bool& b) : on(b) { on = true; }
            ~Committing() { on = false; }
        } committing(edit->committing);
        // Nothing ends the edit in here: what would is noted in `gone`.
        refusal = commitItemEdit(edit->key, edit->column, edit->field->text());  // user code
    }
    if (!refusal) {
        endEdit(true, refocus);
        return true;
    }
    // Refused. Without its row, its field or the focus there is nothing to keep open.
    const bool left = edit->owed && !(edit->field && detail::popupHoldingFocus(*edit->field));
    if (edit->gone || left || !edit->field || removalPendingFor(*this)) {
        endEdit(false, refocus);
        return true;
    }
    edit->field->refuse(std::move(*refusal));
    if (Context* c = context()) c->emitFeedback(UiFeedback::Error, edit->field);  // user code, last
    return false;
}

void ItemView::endEdit(bool committed, bool refocus) {
    const std::shared_ptr<Edit> edit = std::exchange(edit_, nullptr);
    if (!edit) return;
    FollowedKey key(*this, edit->key);
    key.gone = edit->gone;
    if (detail::ItemEditor* const field = std::exchange(edit->field, nullptr)) {
        field->detach();
        // A popup anchored at the field closes with it and has nowhere to return the focus to.
        const bool toView = (refocus && field->hasFocus()) || detail::popupHoldingFocus(*field);
        if (toView && !removalPendingFor(*this)) {
            focus();  // user code
            if (refocus && !key.gone && !edit_ && !removalPendingFor(*this)) setCurrent(key.key);  // user code
        }
        field->remove(Transition::Immediate);  // waits for the caller's dispatch scope
    }
    if (edit->announced && !removalPendingFor(*this)) editEnded.emit(key.key, edit->column, committed);
}

bool ItemView::commitEditor() {
    if (!edit_) return true;
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    return tryCommit(true);
}

void ItemView::cancelEditor() {
    if (!edit_) return;
    if (edit_->committing) {
        edit_->gone = true;  // ended when commitItemEdit returns
        return;
    }
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    endEdit(false, true);
}

void ItemView::tabFromEditor(bool backwards) {
    const std::shared_ptr<Edit> edit = edit_;
    if (!edit || edit->committing || !edit->field) return;
    Context::DispatchGuard guard(*context());
    if (behindModel()) {
        tryCommit(false);  // commits later; the next cell cannot be told now
        return;
    }
    const TextField* const field = edit->field;
    // Asked before the commit, which may sort the row elsewhere: Tab goes to the row the user
    // sees next.
    const auto next = nextEditable(edit->key, edit->column, backwards);  // user code
    if (edit_ != edit || removalPendingFor(*this)) return;
    FollowedKey target(*this, next ? next->first : ItemKey{});
    target.gone = !next;
    if (!tryCommit(false)) return;
    // A handler that opened another edit or moved the focus wins.
    if (edit_ || removalPendingFor(*this) || !field->hasFocus()) return;
    if (!target.gone && beginEdit(target.key, next->second)) return;
    if (!edit_ && !removalPendingFor(*this) && field->hasFocus()) focus();
}

bool ItemView::dismissEditor(const Event& e) {
    if (!editing() || edit_->committing || !edit_->field || !edit_->field->hasFocus()) return false;
    edit_->field->dismiss(std::get_if<KeyEvent>(&e));
    return true;
}

void ItemView::editorFocusChanged(bool gained) noexcept {
    if (!edit_) return;
    edit_->owed = !gained;
    edit_->held.disconnect();
    if (gained) return;
    try {
        // The focus may leave because the view is being removed or hidden: the commit waits.
        requestAfterLayout();
    } catch (...) {
        // Out of memory: the commit waits for the next layout that asks for afterLayout().
    }
}

void ItemView::editorDestroyed() noexcept {
    if (!edit_) return;
    edit_->field = nullptr;
    edit_->gone = true;
    try {
        requestAfterLayout();  // editEnded follows there
    } catch (...) {
    }
}

void ItemView::releaseEditor() noexcept {
    if (edit_ && edit_->field) edit_->field->detach();
    edit_.reset();
}

void ItemView::flushEdit() {
    if (!edit_ || edit_->committing) return;
    dropMissedSignals();
    if (behindModel()) return;
    if (std::exchange(followCheck_, false)) checkFollowed();
    const std::shared_ptr<Edit> edit = edit_;
    if (edit->field && !edit->gone && !edit->owed && !edit->retry) return;
    Context::DispatchGuard guard(*context());
    if (edit->gone || !edit->field) {
        endEdit(false, true);
        return;
    }
    const bool retry = edit->retry;
    if (Popup* p = retry ? nullptr : detail::popupHoldingFocus(*edit->field)) {
        // Still the same edit: focus returning to the field drops the commit.
        edit->held = p->closed.connect([this] { requestAfterLayout(); });
        return;
    }
    try {
        tryCommit(retry);
    } catch (...) {
        // Without the focus nothing would commit or cancel it any more.
        if (edit_ == edit && edit->owed) endEdit(false, false);
        throw;
    }
}

void ItemView::checkFollowed() {
    eachFollowed([&](ItemKey& k, bool& gone) {
        const std::optional<std::size_t> i = indexOfKey(k);
        gone = !i || *i >= count_;
    });
}

// ---- Geometry ----

void ItemView::placeEditor() {
    if (!edit_ || !edit_->field) return;
    const std::optional<std::size_t> index = indexOfKey(edit_->key);
    if (edit_->gone || !index || *index >= count_) {
        edit_->field->arrangeCached(outsideRect());
        return;
    }
    const Rect row = itemRect(*index);
    const Rect text = editorBox(*index, edit_->column);
    const Insets pad = edit_->field->style().padding;
    const float x0 = std::max(row.x, text.x - positiveOr0(pad.left));
    const float x1 = std::min(row.x + row.w, text.x + text.w + positiveOr0(pad.right));
    const float line = edit_->field->measureCached({std::max(0.f, x1 - x0), row.h}).h;
    const float h = std::min(std::max(text.h, positiveOr0(line)), row.h);
    const float y = std::max(row.y, std::min(text.y + (text.h - h) * 0.5f, row.y + row.h - h));
    edit_->field->arrangeCached({x0, y, std::max(0.f, x1 - x0), h});
}

void ItemView::raiseEditor() {
    if (!edit_ || !edit_->field || !window() || removalPendingFor(*this)) return;
    const auto kids = children();
    if (kids.back().get() != edit_->field) edit_->field->moveTo(*this, kids.size() - 1);
}

}  // namespace wb
