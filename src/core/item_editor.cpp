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
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>

#include "list_edit.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "popup_focus.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/text_field.hpp"

namespace wb {

using detail::kNotEditable;

namespace {

float positiveOr0(float v) { return std::isfinite(v) && v > 0 ? v : 0.f; }

bool blank(const std::string& s) { return s.find_first_not_of(" \t\r\n") == std::string::npos; }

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
        // A model has no Context: its default refusal comes in English, and is known by that.
        ownRefusal_ = message.empty() || message == kNotEditable;
        if (ownRefusal_) message = stringsOf(*this).get(StringId::ItemNotEditable);
        refused_ = true;
        shownRefusal_ = message;
        OwnText::reclaim(*this, OwnText::Reason);
        OwnText::reason(*this, message);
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
        if (view_) view_->cancelByKey(k);
    }

protected:
    bool skipsTab() const override { return true; }  // the view and its editor are one stop
    void describeAccessibility(AccessInfo& out) const override {
        TextField::describeAccessibility(out);
        if (out.name.empty()) out.name = stringsOf(*this).get(StringId::ItemEditorName);
    }
    void stringsChanged() override {
        TextField::stringsChanged();
        if (!refused_ || !ownRefusal_) return;
        std::string message = stringsOf(*this).get(StringId::ItemNotEditable);
        const std::string before = std::exchange(shownRefusal_, message);
        OwnText::reason(*this, message);  // unless the app gave another since (UiFeedback::Error)
        // The refusal's own tooltip only: the app may show another one here.
        Window* const w = window();
        if (!w || w->tooltipAnchor() != this) return;
        for (const auto& c : w->overlay().children())
            if (c->role() == Role::Tooltip && c->visible() && c->label() == before) {
                w->showTooltip(*this, std::move(message));
                return;
            }
    }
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
    bool ownRefusal_ = false;  // in the library's words
    std::string shownRefusal_;  // what the refusal's tooltip was given
};

}  // namespace detail

// ---- What a subclass answers ----

bool ItemView::canEditItem(ItemKey, std::size_t) const { return false; }

std::optional<std::string> ItemView::commitItemEdit(ItemKey, std::size_t, std::string) { return kNotEditable; }

std::string ItemView::editText(ItemKey, std::size_t) const { return {}; }

std::optional<std::string> ItemView::modelEditText(ItemKey, std::size_t) const { return std::nullopt; }

std::string ItemView::editorName(ItemKey key, std::size_t column, const std::string& text) {
    if (!modelEditText(key, column)) return text;
    const std::optional<std::size_t> row = indexOfKey(key);
    return row && *row < count_ ? itemText(*row) : std::string();
}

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

// ---- Starting ----

bool ItemView::mayEdit(ItemKey key, std::size_t column) const {
    if (!editable_ || hasItemDelegate() || behindModel()) return false;
    const std::optional<std::size_t> index = indexOfKey(key);
    return index && *index < count_ && canEditItem(key, column);  // user code last
}

bool ItemView::columnShown(std::size_t column) const {
    const std::optional<std::size_t> number = editColumnNumber(column);
    return number && editColumnId(*number) == column;
}

bool ItemView::beginEdit(ItemKey key, std::size_t column) {
    const std::optional<std::size_t> id = editColumnId(column);
    return id && openEdit(key, *id);
}

bool ItemView::openEdit(ItemKey key, std::size_t column) {
    Window* const win = window();
    if (!win || removalPendingFor(*this) || settingText_) return false;
    Context::DispatchGuard guard(*context());
    if (behindModel()) {
        requestAfterLayout();  // a signal the view missed: it catches up there
        return false;
    }
    FollowedKey target(*this, key);
    const auto may = [&] { return !target.gone && mayEdit(target.key, column); };  // user code
    if (!may() || gone(win)) return false;
    // The field of an edit that this one follows keeps the focus until the new field takes it.
    const TextField* const before = edit_ ? edit_->field : nullptr;
    if (!tryCommit(false)) return false;
    // Whether user code since left things as they were: the view here, no other edit, and the
    // row still there and editable. Otherwise the focus must not stay in the old field.
    const auto start = [&] {
        if (gone(win) || edit_ || !may() || gone(win) || edit_ || behindModel()) return false;
        std::string text = editText(target.key, column);
        if (gone(win) || edit_ || target.gone) return false;
        std::string name = editorName(target.key, column, text);  // user code
        if (gone(win) || edit_ || target.gone) return false;
        if (blank(name)) {
            AccessInfo view;
            describeAccessibilityInto(view);
            // A screen reader needs a name: with none here the field gives a word of the library's.
            name = blank(view.name) ? std::string() : std::move(view.name);
        }
        if (!setCurrent(target.key) || gone(win) || edit_ || target.gone) return false;
        if (behindModel()) return false;  // the key may name another row in the model by now
        const std::optional<std::size_t> index = indexOfKey(target.key);
        if (!index || *index >= count_ || !columnShown(column)) return false;
        // The press that starts an edit does nothing else: no drag, no selection at its release.
        pending_.reset();
        dragPress_.reset();
        touch_.reset();
        touchDrag_.reset();
        lastPress_.reset();
        requestReveal(*index, RevealAlign::Nearest, false);
        reveal_->column = column;
        const auto edit = std::make_shared<Edit>();
        detail::ItemEditor& field = add<detail::ItemEditor>(*this);
        field.setText(std::move(text));
        field.setLabel(std::move(name));  // a name the app sets from editStarted replaces it
        edit->key = target.key;
        edit->column = column;
        edit->number = *editColumnNumber(column);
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
        if (behindModel()) {
            endEdit(false, true);
            return false;
        }
        field.selectAll();
        edit->announced = true;
        noteEditColumn();
        editStarted.emit(edit->key, edit->number, field);
        return edit_ == edit && !edit->gone && !gone(win);
    };
    if (start()) return true;
    if (before && !edit_ && before->hasFocus() && !removalPendingFor(*this)) focus();
    return false;
}

bool ItemView::editCurrent() {
    const std::optional<ItemKey> key = current();
    if (!key || !editable_) return false;
    const FollowedKey row(*this, *key);
    const std::optional<std::size_t> column = editColumn(cur_, std::nullopt);  // user code
    return column && !row.gone && openEdit(row.key, *column);
}

void ItemView::rowDoubleClicked(std::size_t index, Vec2 point) {
    if (!usable(index)) return;  // disabled by a handler of the press
    if (editable_ && editOnDoubleClick_) {
        if (const std::optional<std::size_t> column = editColumn(index, point)) {
            Window* const win = window();
            const std::uint64_t gen = gen_;
            const FollowedKey key(*this, keyAt(index));
            const bool can = mayEdit(key.key, *column);  // user code
            if (gone(win) || gen != gen_) return;
            if (can) {
                openEdit(key.key, *column);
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
    if (edit->committing || settingText_) return false;
    if (behindModel()) {
        // The key may name another row in the model: again once the view has caught up.
        edit->retry = true;
        requestAfterLayout();
        return false;
    }
    edit->retry = false;
    bool drop = edit->gone || !edit->field || edit->field->text() == edit->shown;
    if (!drop) {
        // A row disabled since the last update takes no text any more.
        drop = !keyEnabled(edit->key);  // user code
        if (edit_ != edit) return true;
        drop = drop || edit->gone || !edit->field;
    }
    if (drop) {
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
    if (edit->announced && !removalPendingFor(*this))
        editEnded.emit(key.key, editColumnNumber(edit->column).value_or(edit->number), committed);
}

void ItemView::noteEditColumn() noexcept {
    if (edit_) edit_->number = editColumnNumber(edit_->column).value_or(edit_->number);
}

void ItemView::checkEditColumn() {
    if (!edit_ || edit_->gone || columnShown(edit_->column)) return;
    edit_->gone = true;
    requestAfterLayout();
}

bool ItemView::setItemText(ItemKey key, std::size_t column, const std::string& text) {
    if (settingText_ || (edit_ && edit_->committing)) return false;
    // The view outlives a removal that user code asks for.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const FollowedKey target(*this, key);
    if (!mayEdit(target.key, column) || target.gone || behindModel() || removalPendingFor(*this)) return false;
    std::optional<std::string> refusal;
    {
        struct Setting {
            bool& on;
            explicit Setting(bool& b) : on(b) { on = true; }
            ~Setting() { on = false; }
        } setting(settingText_);
        refusal = commitItemEdit(target.key, column, detail::singleLineText(text));  // user code
    }
    if (edit_) requestAfterLayout();  // a commit that came due meanwhile
    if (refusal) return false;
    if (editing() && !target.gone && edit_->key == target.key && edit_->column == column &&
        !removalPendingFor(*this))
        cancelEditor();  // user code
    return true;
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

void ItemView::cancelByKey(const KeyEvent* key) {
    // Held on, it is not for what is behind the edit.
    if (key) context()->swallowRepeats(key->key);
    cancelEditor();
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
    const std::shared_ptr<const void> ids = keysOutliveReset();
    if (!tryCommit(false)) return;
    if (next && ids && keysOutliveReset() == ids) {
        // A reset during the commit marked it gone, but the key names the same item still, if the
        // view has it (openEdit looks).
        target.key = next->first;
        target.gone = false;
    }
    // A handler that opened another edit or moved the focus wins.
    if (edit_ || removalPendingFor(*this) || !field->hasFocus()) return;
    if (!target.gone && openEdit(target.key, next->second)) return;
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
    if (edit_->wait) edit_->wait->stop();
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
    if (!edit_ || edit_->committing || settingText_) return;
    const std::shared_ptr<Edit> edit = edit_;
    if (edit->field && !edit->gone && !edit->owed && !edit->retry) return;
    Context::DispatchGuard guard(*context());
    if (edit->gone || !edit->field) {
        endEdit(false, true);
        return;
    }
    const bool retry = edit->retry;
    // Still the same edit: focus returning to the field drops the commit.
    if (!retry) {
        if (!edit->wait) edit->wait = std::make_unique<detail::PopupWait>();
        if (edit->wait->waits(*edit->field, [this] { requestAfterLayout(); })) return;
    }
    try {
        tryCommit(retry);
    } catch (...) {
        // Without the focus nothing would commit or cancel it any more.
        if (edit_ == edit && edit->owed) endEdit(false, false);
        throw;
    }
}

// ---- Geometry ----

void ItemView::placeEditor() {
    if (!edit_ || !edit_->field) return;
    const std::optional<std::size_t> index = indexOfKey(edit_->key);
    if (edit_->gone || !index || *index >= count_) {
        edit_->field->arrangeCached(outsideRect());
        return;
    }
    Rect row = itemRect(*index);
    if (const auto span = editorSpan(edit_->column))
        row = placed(row, {row.x + span->first, row.y, span->second, row.h});
    const Rect text = editorBox(*index, edit_->column);
    const Insets pad = detail::sided(edit_->field->style().padding, fromRight());
    const float x0 = std::max(row.x, text.x - positiveOr0(pad.left));
    const float x1 = std::min(row.x + row.w, text.x + text.w + positiveOr0(pad.right));
    const float line = edit_->field->measureCached({std::max(0.f, x1 - x0), row.h}).h;
    const float h = std::min(std::max(text.h, positiveOr0(line)), row.h);
    const float y = std::max(row.y, std::min(text.y + (text.h - h) * 0.5f, row.y + row.h - h));
    // A cell with no room for a field gives it no width, at the side where its text starts.
    const float x = fromRight() ? std::min(x0, x1) : x0;
    edit_->field->arrangeCached({x, y, std::max(0.f, x1 - x0), h});
}

void ItemView::raiseEditor() {
    if (!edit_ || !edit_->field || !window() || removalPendingFor(*this)) return;
    const auto kids = children();
    if (kids.back().get() != edit_->field) edit_->field->moveTo(*this, kids.size() - 1);
}

}  // namespace wb
