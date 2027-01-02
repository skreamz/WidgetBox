// The PropertyGrid's built-in editors: "bool" (a Checkbox), "int" and "float" (a NumberField,
// scrubbed by the row's DragLabel), "string" (a TextField, or a ComboBox of suggestions), "enum"
// (a Dropdown), "flags" (a Button opening a Popup of Checkboxes), "color" (a ColorButton),
// "vector" (a Row of NumberFields), "path" (a TextField and a button opening a file dialog) and
// "text" (a multi-line TextEdit).
// Each maps its widget's gestures onto the row's PropertyEditorContext.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "popup_focus.hpp"
#include "number_text.hpp"
#include "property_grid_internal.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/path.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/text_edit_hooks.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace wb {

namespace detail {

// What the built-in editors need of a context beyond its public API.
class PropertyEditorAccess {
public:
    // The owed-commit flush (PropertyEditorContext::flush_).
    static void setFlush(PropertyEditorContext& ctx, std::function<void()> fn) { ctx.flush_ = std::move(fn); }
    // begin, previewEach and commit as one edit.
    static void applyEach(PropertyEditorContext& ctx,
                          const std::function<PropertyValue(const PropertyValue&, std::size_t)>& fn) {
        ctx.applyEach(fn);
    }
    // The context's liveness token (false once it is destroyed).
    static std::shared_ptr<bool> token(const PropertyEditorContext& ctx) { return ctx.alive_; }
    // Appends a separator and the row menu's items for ctx's row to `m` ("Copy Value", "Paste
    // Value", "Reset to Default", the array items); `before` runs first in each item's action.
    static void fillRowMenu(PropertyEditorContext& ctx, Menu& m, const std::function<void()>& before) {
        PropertyGrid& g = ctx.grid();
        PropertyRow* r = g.rowFor(ctx.path());
        if (!r || &r->context() != &ctx) return;
        m.addSeparator();
        g.fillRowItems(m, *r, true, before);
    }
};

namespace {

// The row's items follow the editing items in the edit menu of a row's text field, so the row menu is
// reachable from the text and from the Menu key. Each one first runs `commit`, which ends the typed
// entry as a blur would.
void addRowItems(TextField& field, PropertyEditorContext& ctx, const std::function<void()>& commit) {
    field.contextMenuOpening.connect([&ctx, commit, alive = PropertyEditorAccess::token(ctx)](Menu& m) {
        if (*alive) PropertyEditorAccess::fillRowMenu(ctx, m, commit);
    });
}

// The largest integer an Int field sets: 2^53 (NumberField's integer range).
constexpr double kIntLimit = 9007199254740992.0;

// Shown by a text field while the objects' values differ: an em dash.
constexpr const char* kMixedPlaceholder = "\u2014";

// The "string" editor: commits on Enter, Tab-away and blur (apply), reverts on Escape.
class PropertyTextField final : public TextField {
public:
    explicit PropertyTextField(PropertyEditorContext& ctx) : ctx_(ctx) {
        // The grid runs an owed blur commit before another edit begins or the set is replaced.
        // The token keeps a flush that outlives this field from touching it.
        PropertyEditorAccess::setFlush(ctx, [this, alive = alive_] {
            if (*alive) flushOwed();
        });
        onSubmit([this](const std::string&) { commit(); });
        // An edit without the focus (an edit command, a selection dragged out): no blur will follow.
        // Owed from here on, so that a refresh from an app's `changed` handler keeps the text.
        changed.connect([this](const std::string&) {
            if (hasFocus()) return;
            commitOwed_ = true;
            requestAfterLayout();
        });
        blurred.connect([this] {
            if (text() == shown_) return;
            commitOwed_ = true;  // a blur may come from a removal or a hide: commit from afterLayout()
            requestAfterLayout();
        });
        addRowItems(*this, ctx, [this, alive = alive_] {
            if (*alive) commit();
        });
    }

    // Shows a value (or the mixed display), discarding any typed text.
    void show(const std::string& value, bool mixed) {
        setPlaceholder(mixed ? kMixedPlaceholder : "");
        setText(mixed ? std::string() : value);
        shown_ = text();  // as cleaned by setText
        commitOwed_ = false;
    }
    ~PropertyTextField() override { *alive_ = false; }

    // Whether the user is typing: text that differs from the value shown, focused or owed by a blur.
    bool typing() const { return (hasFocus() || commitOwed_) && text() != shown_; }
    bool pending() const { return typing() || composing(); }

    bool handleEvent(const Event& e) override {
        if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && k->key == Key::Escape && !composing()) {
            if (ctx_.refusal()) {  // the row's: it shows the value again, over text typed since
                setText(shown_);
                return false;
            }
            if (text() != shown_) {
                setText(shown_);
                return true;
            }
        }
        return TextField::handleEvent(e);
    }

protected:
    void afterLayout() override {
        TextField::afterLayout();
        if (removalPendingFor(*this)) return;  // by a handler of `committed`
        flushOwed();
    }
    void focusChanged(bool gained) override {
        TextField::focusChanged(gained);
        if (gained) commitOwed_ = false;  // back (from a popup anchored here): the entry goes on
    }
    // SetText commits as Enter does, after the handlers of `committed`, which may tidy the text.
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override {
        const std::shared_ptr<bool> alive = alive_;
        if (!TextField::performAccessibilityAction(action, args)) return false;
        if (action == AccessAction::SetText && *alive && !removalPendingFor(*this)) commit();  // last: user code
        return true;
    }

private:
    void flushOwed() {
        if (!commitOwed_ || internalFocusHeld()) return;  // in its menu, as while it has the focus
        commit();
    }

    void commit() {
        commitOwed_ = false;
        if (text() == shown_ || !visible() || !enabled()) return;
        std::string t = text();
        shown_ = t;
        ctx_.apply(PropertyValue(std::move(t)));
    }

    PropertyEditorContext& ctx_;
    std::string shown_;
    bool commitOwed_ = false;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

// The "text" editor: a multi-line TextEdit (wrapping, 1 to 8 rows, Tab leaves it) that commits
// on blur and on Primary+Enter (its plug-in consumes the key) and restores on Escape. Enter
// inserts a line break, and its own Primary+Z undoes inside the text.
class PropertyTextEditor final : public TextEdit {
public:
    explicit PropertyTextEditor(PropertyEditorContext& ctx) : ctx_(ctx) {
        setWrapMode(WrapMode::Viewport);
        setHeightInLines(1, 8);
        setTabMovesFocus(true);
        // The grid runs an owed blur commit before another edit begins or the set is replaced.
        // The token keeps a flush that outlives this editor from touching it.
        PropertyEditorAccess::setFlush(ctx, [this, alive = alive_] {
            if (*alive) flushOwed();
        });
        addPlugin(std::make_shared<CommitKey>());
        // An edit without the focus (a selection dragged out): no blur will follow.
        edited.connect([this] {
            if (focusInside_) return;
            commitOwed_ = true;
            requestAfterLayout();
        });
        // The row's items follow the editing items, so the row menu is reachable from the text
        // and from the Menu key; each one first commits the typed text (as a blur would).
        contextMenuOpening.connect([this, ctxAlive = PropertyEditorAccess::token(ctx)](Menu& m, TextPosition) {
            if (!*ctxAlive) return;
            PropertyEditorAccess::fillRowMenu(ctx_, m, [this, alive = alive_] {
                if (*alive) commit();
            });
        });
    }
    ~PropertyTextEditor() override { *alive_ = false; }

    // Shows a value (or the mixed display), discarding any typed text. The same value shown
    // again keeps the text, its selections and its undo history.
    void show(const std::string& value, bool mixed) {
        commitOwed_ = false;
        if (shownValue_ && *shownValue_ == value && shownMixed_ == mixed && text() == shown_) return;
        setPlaceholder(mixed ? kMixedPlaceholder : "");
        setText(mixed ? std::string() : value);
        shown_ = text();  // as the document stores it
        shownValue_ = value;
        shownMixed_ = mixed;
    }

    // Whether the user is typing: text that differs from the value shown, with focus inside this
    // editor (its find bar too) or owed by a blur (also while a popup anchored here holds focus).
    bool typing() const { return (focusInside_ || commitOwed_) && text() != shown_; }
    bool pending() const { return typing() || composing(); }

    bool handleEvent(const Event& e) override {
        // Escape from the find bar is the TextEdit's (it closes the bar).
        if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && k->key == Key::Escape && hasFocus() &&
                                                  !composing()) {
            if (ctx_.refusal()) {  // the row's: it shows the value again, over text typed since
                setText(shown_);
                return false;
            }
            if (text() != shown_) {
                setText(shown_);
                return true;
            }
        }
        return TextEdit::handleEvent(e);
    }

protected:
    void afterLayout() override {
        const std::shared_ptr<bool> alive = alive_;
        TextEdit::afterLayout();
        if (*alive && !removalPendingFor(*this)) flushOwed();
    }

    // SetText commits as Primary+Enter does, after the handlers of `edited`, which may tidy the text.
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override {
        const std::shared_ptr<bool> alive = alive_;
        if (!TextEdit::performAccessibilityAction(action, args)) return false;
        if (action == AccessAction::SetText && *alive && !removalPendingFor(*this)) commit();  // last: user code
        return true;
    }

    void focusWithinChanged(bool inside) override {
        TextEdit::focusWithinChanged(inside);
        focusInside_ = inside;
        if (inside) {  // back (from a popup anchored here): the gesture goes on
            commitOwed_ = false;
            wait_.stop();
            return;
        }
        if (text() == shown_) return;
        // Focus left the editor (and its find bar), maybe by a removal or a hide: commit from
        // afterLayout(), unless it went to a popup anchored here (see flushOwed). Moving into the
        // find bar is no blur.
        commitOwed_ = true;
        requestAfterLayout();
    }

private:
    // Primary+Enter commits (consumed even when nothing changed: it never inserts a break).
    class CommitKey final : public TextEditPlugin {
    public:
        bool keyDown(TextEdit& te, const KeyEvent& k) override {
            const bool primary = k.mods.primary && !k.mods.alt;
            if (!k.down || k.key != Key::Enter || !primary || te.composing()) return false;
            static_cast<PropertyTextEditor&>(te).commit();
            return true;
        }
    };

    void flushOwed() {
        if (!commitOwed_) return;
        // Focus in a popup anchored at this editor (its context menu, a popup opened through
        // openPopupAt) is still the same gesture: the commit stays owed until the
        // focus goes elsewhere. Returning here clears it (focusWithinChanged).
        if (wait_.waits(*this, [this] { requestAfterLayout(); })) return;
        commit();
    }

    void commit() {
        commitOwed_ = false;
        wait_.stop();
        if (text() == shown_ || !visible() || !enabled() || readOnly()) return;
        std::string t = text();
        shown_ = t;
        // The refresh after the edit finds this value shown and keeps the caret, the selections
        // and the undo history (a setter that changes the value shows its value instead).
        shownValue_ = t;
        shownMixed_ = false;
        setPlaceholder("");  // every object gets the text: no longer mixed
        ctx_.apply(PropertyValue(std::move(t)));
    }

    PropertyEditorContext& ctx_;
    std::string shown_;
    std::optional<std::string> shownValue_;  // the value show() last set (none before the first)
    bool shownMixed_ = false;
    bool commitOwed_ = false;
    bool focusInside_ = false;
    detail::PopupWait wait_;  // the popup holding focus while the commit is owed
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

PropertyEditorFactory boolEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        auto& cb = parent.add<Checkbox>("");
        cb.layout().crossAlign = Align::Start;
        cb.onToggle([&ctx](bool on) { ctx.apply(PropertyValue(on)); });
        return cb;
    };
    f.refresh = [](Widget& editor, PropertyEditorContext& ctx) {
        auto* cb = dynamic_cast<Checkbox*>(&editor);
        if (!cb) return;
        if (ctx.mixed()) {
            cb->setIndeterminate(true);
            return;
        }
        const PropertyValue v = ctx.value();
        const bool* b = std::get_if<bool>(&v);
        cb->setChecked(b && *b);
    };
    return f;
}

// A NumberField of a built-in editor: while its row shows a refusal, Escape (outside a session)
// goes to the row, which shows the value again, even over text typed since.
class PropertyNumberField final : public NumberField {
public:
    explicit PropertyNumberField(PropertyEditorContext& ctx) : ctx_(ctx) {
        addRowItems(*this, ctx, [this, alive = alive_] {
            if (*alive) detail::NumberText::commit(*this);
        });
    }
    ~PropertyNumberField() override { *alive_ = false; }
    // Whether its session runs, or its text is not the value's.
    bool pending() const {
        return editing() || composing() || detail::NumberText::entry(*this);
    }
    bool handleEvent(const Event& e) override {
        if (auto* k = std::get_if<KeyEvent>(&e);
            k && k->down && k->key == Key::Escape && !composing() && !editing() && ctx_.refusal()) {
            NumberField::handleEvent(e);  // drops text typed since (its own Escape)
            return false;
        }
        return NumberField::handleEvent(e);
    }

private:
    const PropertyEditorContext& ctx_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

PropertyEditorFactory numberEditor(bool integer) {
    PropertyEditorFactory f;
    f.create = [integer](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        auto& nf = parent.add<PropertyNumberField>(ctx);
        nf.setInteger(integer);
        nf.onEditBegun([&ctx] { ctx.begin(); });
        nf.onValueChanged([&ctx, integer](double v) {
            if (integer)
                ctx.preview(PropertyValue(static_cast<std::int64_t>(std::llround(std::clamp(v, -kIntLimit, kIntLimit)))));
            else ctx.preview(PropertyValue(v));
        });
        nf.onEditEnded([&ctx](bool committed) {
            if (committed) ctx.commit();
            else ctx.cancel();
        });
        return nf;
    };
    f.refresh = [integer](Widget& editor, PropertyEditorContext& ctx) {
        auto* nf = dynamic_cast<NumberField*>(&editor);
        if (!nf) return;
        // The meta may have changed (a reused row): re-apply all of it.
        const PropertyMeta& m = ctx.desc().meta;
        nf->setInteger(integer);
        nf->setRange(m.minimum, m.maximum);
        nf->setStep(m.step);
        nf->setDragSpeed(m.dragSpeed);
        if (!integer) nf->setDecimals(m.decimals);
        if (nf->editing()) return;  // its session shows its own values
        const PropertyValue v = ctx.value();
        double d = std::numeric_limits<double>::quiet_NaN();
        if (const auto* i = std::get_if<std::int64_t>(&v)) d = static_cast<double>(*i);
        else if (const auto* x = std::get_if<double>(&v)) d = *x;
        const bool mixed = ctx.mixed() || ctx.objectCount() == 0 || !std::isfinite(d);
        // Text typed over the mixed dash is an entry (the shown text is empty): kept as typed,
        // even when it equals object 0's value, so it still commits to every object.
        if (mixed && nf->mixed() && !nf->text().empty()) return;
        nf->setValue(d);  // a non-finite value is not shown; a typed entry is kept
        nf->setMixed(mixed);
    };
    return f;
}

// The ComboBox form of "string" (meta.suggestions): a chosen item or committed text applies;
// Escape reverts typed text while the list is closed.
class PropertyComboBox final : public ComboBox {
public:
    explicit PropertyComboBox(PropertyEditorContext& ctx) : ctx_(ctx) {
        setItems(ctx.desc().meta.suggestions);
        PropertyEditorAccess::setFlush(ctx, [this, alive = alive_] {
            if (*alive) flushOwed();
        });
        onCommit([this](const std::string& t) {
            owed_ = false;
            if (t == shown_) return;
            shown_ = t;
            ctx_.apply(PropertyValue(t));
        });
        // ComboBox commits a blur's text, and an edit's without the focus, from afterLayout(); until
        // then it is owed.
        changed.connect([this](const std::string&) { owed_ = !hasFocus() && text() != shown_; });
        blurred.connect([this] { owed_ = text() != shown_; });
        focused.connect([this] { owed_ = false; });  // back (from its menu): the entry goes on
        addRowItems(*this, ctx, [this, alive = alive_] {
            if (!*alive) return;
            close();
            commitNow();
        });
    }
    ~PropertyComboBox() override { *alive_ = false; }

    // Shows a value (or the mixed display), discarding any typed text.
    void show(const std::string& value, bool mixed) {
        setPlaceholder(mixed ? kMixedPlaceholder : "");
        setText(mixed ? std::string() : value);  // also the commit baseline
        shown_ = text();
        owed_ = false;
    }
    bool typing() const { return (hasFocus() || owed_) && text() != shown_; }
    bool pending() const { return typing() || composing(); }

    bool handleEvent(const Event& e) override {
        if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && k->key == Key::Escape && !composing() &&
                                                  !isOpen()) {
            if (ctx_.refusal()) {  // the row's: it shows the value again, over text typed since
                setText(shown_);
                return false;
            }
            if (text() != shown_) {
                setText(shown_);
                return true;
            }
        }
        return ComboBox::handleEvent(e);
    }

private:
    // The grid runs a blur's commit before another edit begins or the set is replaced.
    void flushOwed() {
        if (!owed_ || internalFocusHeld()) return;
        commitNow();
    }
    void commitNow() {
        owed_ = false;
        if (text() == shown_ || !visible() || !enabled()) return;
        std::string t = text();
        setText(t);  // the baseline: ComboBox's own blur commit then finds nothing to commit
        shown_ = t;
        ctx_.apply(PropertyValue(std::move(t)));
    }

    PropertyEditorContext& ctx_;
    std::string shown_;
    bool owed_ = false;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

bool sameItems(const std::vector<EnumItem>& a, const std::vector<EnumItem>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const EnumItem& x, const EnumItem& y) { return x.name == y.name && x.value == y.value; });
}

std::vector<std::string> itemNames(const std::vector<EnumItem>& items) {
    std::vector<std::string> out;
    out.reserve(items.size());
    for (const EnumItem& i : items) out.push_back(i.name);
    return out;
}

// The "enum" editor: a Dropdown of the items' names; choosing one applies its value.
class PropertyEnumDropdown final : public Dropdown {
public:
    explicit PropertyEnumDropdown(PropertyEditorContext& ctx)
        : Dropdown(itemNames(ctx.desc().meta.enumItems)), items_(ctx.desc().meta.enumItems) {
        onChange([this, &ctx](std::size_t i) {
            if (i < items_.size()) ctx.apply(PropertyValue(items_[i].value));
        });
    }
    const std::vector<EnumItem>& enumItems() const { return items_; }

    void show(const PropertyEditorContext& ctx) {
        const PropertyValue v = ctx.value();
        const auto* n = std::get_if<std::int64_t>(&v);
        if (ctx.mixed() || !n) {
            setSelected(std::nullopt);
            setPlaceholder(ctx.mixed() ? kMixedPlaceholder : "");
            return;
        }
        std::optional<std::size_t> found;
        for (std::size_t i = 0; i < items_.size() && !found; ++i)
            if (items_[i].value == *n) found = i;
        setSelected(found);
        setPlaceholder(found ? "" : "(" + std::to_string(*n) + ")");
    }

private:
    std::vector<EnumItem> items_;
};

// The "flags" editor: a Button naming the set items that opens a Popup of Checkboxes, one per
// item. The popup lives in the window's overlay and goes with the button (Dropdown's pattern).
class PropertyFlagsButton final : public Button {
public:
    explicit PropertyFlagsButton(PropertyEditorContext& ctx)
        : Button(""), ctx_(ctx), items_(ctx.desc().meta.enumItems) {
        layout().crossAlign = Align::Start;
        onClick([this] { openList(); });
    }
    // Runs inside Widget::teardown's dispatch scope, so the removal is deferred.
    ~PropertyFlagsButton() override {
        if (!popup_) return;
        popupGone_.disconnect();
        std::exchange(popup_, nullptr)->remove(Transition::Immediate);
    }
    const std::vector<EnumItem>& enumItems() const { return items_; }
    Popup* popup() const { return popup_; }

    void show() {
        const PropertyValue v = ctx_.value();
        const auto* n = std::get_if<std::int64_t>(&v);
        none_ = n && !ctx_.mixed() && *n == 0;
        if (none_) OwnText::ruledText(static_cast<Button&>(*this), noneText());
        else if (ctx_.mixed()) setText(kMixedPlaceholder);
        else if (!n) setText("");
        else setText(namesOf(*n));
        syncBoxes();
    }
    // The one text of the library here, in a new language; an app's text stays until the next show().
    void refreshText() {
        if (none_) OwnText::text(static_cast<Button&>(*this), noneText());
    }

protected:
    // The button is named after its row, so what it shows is its value; not a mixed row's dash.
    void describeAccessibility(AccessInfo& out) const override {
        Button::describeAccessibility(out);
        if (!ctx_.mixed()) out.value = text();
    }
    // Moves the (closed) popup into the new window's overlay.
    void windowChanged(Window* /*old*/) override {
        Window* win = window();
        if (!popup_ || !win || popup_->window() == win) return;
        if (!popup_->moveTo(win->overlay())) {  // the popup is being removed: forget it
            popupGone_.disconnect();
            boxes_.clear();
            std::exchange(popup_, nullptr)->remove(Transition::Immediate);
        }
    }

private:
    const std::string& noneText() const { return stringsOf(*this).get(StringId::PropertyNone); }
    // The set items' names joined by ", ", bits no item names as one number after them; v is not 0.
    std::string namesOf(std::int64_t v) const {
        std::string out;
        std::int64_t rest = v;
        for (const EnumItem& i : items_) {
            if (i.value == 0 || (v & i.value) != i.value) continue;
            if (!out.empty()) out += ", ";
            out += i.name;
            rest &= ~i.value;
        }
        if (rest != 0) {
            if (!out.empty()) out += ", ";
            out += std::to_string(rest);
        }
        return out;
    }

    void openList() {
        Window* win = window();
        if (!win || items_.empty() || !enabled()) return;
        if (!popup_) build(*win);
        syncBoxes();
        popup_->open(*this, Placement::Below);
    }

    void build(Window& win) {
        auto& p = win.overlay().add<Popup>();
        auto& col = p.add<Column>();
        for (std::size_t i = 0; i < items_.size(); ++i) {
            auto& cb = col.add<Checkbox>(items_[i].name);
            cb.onToggle([this, i](bool on) { toggle(i, on); });
            boxes_.push_back(&cb);
        }
        popup_ = &p;
        popupGone_ = p.destroyed.connect([this] {
            popup_ = nullptr;
            boxes_.clear();
        });
    }

    // Sets or clears item i's bits on every object, the other bits as they were per object.
    void toggle(std::size_t i, bool on) {
        if (i >= items_.size()) return;
        const std::int64_t bits = items_[i].value;
        PropertyEditorAccess::applyEach(ctx_, [bits, on](const PropertyValue& before, std::size_t) {
            const auto* v = std::get_if<std::int64_t>(&before);
            if (!v) return before;
            return PropertyValue(on ? (*v | bits) : (*v & ~bits));
        });
    }

    // Each box: checked when every object has its bits, indeterminate when only some do.
    void syncBoxes() {
        const std::size_t n = ctx_.objectCount();
        for (std::size_t i = 0; i < boxes_.size() && i < items_.size(); ++i) {
            const std::int64_t bits = items_[i].value;
            std::size_t have = 0, read = 0;
            for (std::size_t o = 0; o < n; ++o) {
                const PropertyValue v = ctx_.value(o);
                const auto* x = std::get_if<std::int64_t>(&v);
                if (!x) continue;
                ++read;
                have += (*x & bits) == bits;
            }
            boxes_[i]->setChecked(read > 0 && have == read);
            if (have > 0 && have < read) boxes_[i]->setIndeterminate(true);
        }
    }

    PropertyEditorContext& ctx_;
    std::vector<EnumItem> items_;
    bool none_ = false;  // the text is "(none)"
    Popup* popup_ = nullptr;
    std::vector<Checkbox*> boxes_;
    ScopedConnection popupGone_;
};

// Applies the number meta (range, step, drag speed, decimals) to a field.
void applyNumberMeta(NumberField& nf, const PropertyMeta& m) {
    nf.setRange(m.minimum, m.maximum);
    nf.setStep(m.step);
    nf.setDragSpeed(m.dragSpeed);
    nf.setDecimals(m.decimals);
}

// The "vector" editor: one NumberField per component; a component's session sets only that
// component on every object.
class PropertyVectorEditor final : public Row {
public:
    PropertyVectorEditor(PropertyEditorContext& ctx, std::size_t count) : ctx_(ctx) {
        setSpacing(4);
        for (std::size_t i = 0; i < count; ++i) addField(i);
    }
    std::size_t count() const { return fields_.size(); }
    bool busy() const {
        return std::any_of(fields_.begin(), fields_.end(), [](const NumberField* f) { return f->editing(); });
    }

    void show() {
        const PropertyMeta& m = ctx_.desc().meta;
        const std::size_t n = ctx_.objectCount();
        const PropertyValue first = ctx_.value();
        const auto* v0 = std::get_if<PropertyVector>(&first);
        for (std::size_t i = 0; i < fields_.size(); ++i) {
            NumberField& nf = *fields_[i];
            nf.setPrefix(m.componentLabels[i]);
            applyNumberMeta(nf, m);
            if (nf.editing()) continue;  // its session shows its own value
            const bool has = v0 && i < v0->size;
            const double d = has ? v0->v[i] : std::numeric_limits<double>::quiet_NaN();
            // Mixed per component: an object whose component differs (NaN equals NaN) or is missing.
            bool mixed = !has;
            for (std::size_t o = 1; o < n && !mixed; ++o) {
                const PropertyValue v = ctx_.value(o);
                const auto* vo = std::get_if<PropertyVector>(&v);
                mixed = !vo || i >= vo->size || !(vo->v[i] == d || (std::isnan(vo->v[i]) && std::isnan(d)));
            }
            mixed = mixed || n == 0 || !std::isfinite(d);
            // Text typed over the mixed dash stays an entry (see numberEditor).
            if (mixed && nf.mixed() && !nf.text().empty()) continue;
            nf.setValue(d);
            nf.setMixed(mixed);
        }
    }

private:
    void addField(std::size_t i) {
        auto& nf = add<PropertyNumberField>(ctx_);
        nf.layout().stretch = 1;
        nf.layout().preferred.w = 0;  // the fields share the width
        nf.onEditBegun([this] { ctx_.begin(); });
        nf.onValueChanged([this, i](double x) {
            ctx_.previewEach([i, x](const PropertyValue& before, std::size_t) {
                const auto* pv = std::get_if<PropertyVector>(&before);
                if (!pv || i >= pv->size) return before;
                PropertyVector out = *pv;
                out.v[i] = x;
                return PropertyValue(out);
            });
        });
        nf.onEditEnded([this](bool committed) {
            if (committed) ctx_.commit();
            else ctx_.cancel();
        });
        fields_.push_back(&nf);
    }

    PropertyEditorContext& ctx_;
    std::vector<NumberField*> fields_;
};

// The component count a vector editor is built with: object 0's (3 when it has none).
std::size_t vectorCount(const PropertyEditorContext& ctx) {
    const PropertyValue v = ctx.value();
    const auto* pv = std::get_if<PropertyVector>(&v);
    return pv && pv->size >= 2 && pv->size <= 4 ? pv->size : 3;
}

// The "path" editor: the text (as "string") and a browse button opening a file dialog.
class PropertyPathEditor final : public Row {
public:
    explicit PropertyPathEditor(PropertyEditorContext& ctx) : ctx_(ctx) {
        setSpacing(4);
        field_ = &add<PropertyTextField>(ctx);
        field_->setTextDirection(TextDirection::LeftToRight);  // a path, whatever its folders are called
        field_->layout().stretch = 1;
        field_->layout().preferred.w = 0;
        browse_ = &add<Button>("\u2026");
        browse_->onClick([this] { browse(); });
        browse_->setVisible(ctx.grid().fileSystem() != nullptr, Transition::Immediate);
    }
    ~PropertyPathEditor() override { *alive_ = false; }
    PropertyTextField& field() { return *field_; }
    void setBrowsable(bool on) {
        browse_->setVisible(on, Transition::Immediate);
        invalidateLayout();
    }

private:
    void browse() {
        const std::shared_ptr<FileSystem> fs = ctx_.grid().fileSystem();
        Window* win = window();
        if (!fs || !win || ctx_.readOnly()) return;
        const PropertyMeta& m = ctx_.desc().meta;
        FileDialogOptions o;
        o.mode = m.pathMode == FileDialogMode::OpenMultiple ? FileDialogMode::Open : m.pathMode;
        o.filters = m.fileFilters;
        // The value's folder, when the value is an absolute path (a relative one cannot be listed).
        const PropertyValue v = ctx_.value();
        const auto* s = std::get_if<std::string>(&v);
        const PathStyle style = fs->pathStyle();
        if (s && !ctx_.mixed() && isAbsolutePath(*s, style)) o.startDirectory = parentPath(*s, style);
        // The dialog answers later: the row (and this editor) may be gone by then.
        openFileDialog(*win, fs, std::move(o),
                       [this, alive = alive_, ctxAlive = PropertyEditorAccess::token(ctx_)](const FileDialogResult& r) {
                           if (!*alive || !*ctxAlive || !r.accepted || r.paths.empty()) return;
                           ctx_.apply(PropertyValue(r.paths.front()));
                       });
    }

    PropertyEditorContext& ctx_;
    PropertyTextField* field_ = nullptr;
    Button* browse_ = nullptr;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

// Shows a string value in a text editor unless the user is typing in it.
void showText(PropertyTextField& tf, const PropertyEditorContext& ctx) {
    if (tf.typing()) return;  // what the user is typing stays
    const PropertyValue v = ctx.value();
    const auto* s = std::get_if<std::string>(&v);
    tf.show(s ? *s : std::string(), ctx.mixed());
}

PropertyEditorFactory stringEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        if (!ctx.desc().meta.suggestions.empty()) return parent.add<PropertyComboBox>(ctx);
        return parent.add<PropertyTextField>(ctx);
    };
    f.refresh = [](Widget& editor, PropertyEditorContext& ctx) {
        if (auto* tf = dynamic_cast<PropertyTextField*>(&editor)) {
            showText(*tf, ctx);
            return;
        }
        auto* cb = dynamic_cast<PropertyComboBox*>(&editor);
        if (!cb) return;
        if (cb->items() != ctx.desc().meta.suggestions) cb->setItems(ctx.desc().meta.suggestions);
        if (cb->typing()) return;
        const PropertyValue v = ctx.value();
        const auto* s = std::get_if<std::string>(&v);
        cb->show(s ? *s : std::string(), ctx.mixed());
    };
    return f;
}

PropertyEditorFactory textEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        return parent.add<PropertyTextEditor>(ctx);
    };
    f.refresh = [](Widget& editor, PropertyEditorContext& ctx) {
        auto* te = dynamic_cast<PropertyTextEditor*>(&editor);
        if (!te) return;
        te->setReadOnly(ctx.readOnly());
        if (te->typing()) return;  // what the user is typing stays
        const PropertyValue v = ctx.value();
        const auto* s = std::get_if<std::string>(&v);
        te->show(s ? *s : std::string(), ctx.mixed());
    };
    return f;
}

PropertyEditorFactory enumEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        return parent.add<PropertyEnumDropdown>(ctx);
    };
    f.refresh = [](Widget& editor, PropertyEditorContext& ctx) {
        if (auto* dd = dynamic_cast<PropertyEnumDropdown*>(&editor)) dd->show(ctx);
    };
    return f;
}

PropertyEditorFactory flagsEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        return parent.add<PropertyFlagsButton>(ctx);
    };
    f.refresh = [](Widget& editor, PropertyEditorContext&) {
        if (auto* b = dynamic_cast<PropertyFlagsButton*>(&editor)) b->show();
    };
    return f;
}

PropertyEditorFactory colorEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        auto& cb = parent.add<ColorButton>();
        cb.layout().crossAlign = Align::Start;
        cb.onEditBegun([&ctx] { ctx.begin(); });
        cb.onColorChanged([&ctx](ColorF c) { ctx.preview(PropertyValue(c)); });
        cb.onEditEnded([&ctx](bool committed) {
            if (committed) ctx.commit();
            else ctx.cancel();
        });
        return cb;
    };
    f.refresh = [](Widget& editor, PropertyEditorContext& ctx) {
        auto* cb = dynamic_cast<ColorButton*>(&editor);
        if (!cb) return;
        const PropertyMeta& m = ctx.desc().meta;
        cb->setAlphaEnabled(m.alpha);
        cb->setHdr(m.hdr);
        if (cb->editing()) return;  // its session shows its own colour
        const PropertyValue v = ctx.value();
        const auto* c = std::get_if<ColorF>(&v);
        if (c) cb->setColor(*c);
        cb->setMixed(ctx.mixed() || ctx.objectCount() == 0 || !c);
    };
    return f;
}

PropertyEditorFactory vectorEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        return parent.add<PropertyVectorEditor>(ctx, vectorCount(ctx));
    };
    f.refresh = [](Widget& editor, PropertyEditorContext&) {
        if (auto* v = dynamic_cast<PropertyVectorEditor*>(&editor)) v->show();
    };
    return f;
}

PropertyEditorFactory pathEditor() {
    PropertyEditorFactory f;
    f.create = [](Widget& parent, PropertyEditorContext& ctx) -> Widget& {
        return parent.add<PropertyPathEditor>(ctx);
    };
    f.refresh = [](Widget& editor, PropertyEditorContext& ctx) {
        auto* p = dynamic_cast<PropertyPathEditor*>(&editor);
        if (!p) return;
        p->setBrowsable(ctx.grid().fileSystem() != nullptr);
        showText(p->field(), ctx);
    };
    return f;
}

}  // namespace

const PropertyEditorTable& builtinPropertyEditors() {
    static const PropertyEditorTable table = [] {
        PropertyEditorTable out;
        const auto add = [&out](const char* key, PropertyEditorFactory f) {
            out.emplace(key, std::make_shared<const PropertyEditorFactory>(std::move(f)));
        };
        add("bool", boolEditor());
        add("int", numberEditor(true));
        add("float", numberEditor(false));
        add("string", stringEditor());
        add("enum", enumEditor());
        add("flags", flagsEditor());
        add("color", colorEditor());
        add("vector", vectorEditor());
        add("path", pathEditor());
        add("text", textEditor());
        return out;
    }();
    return table;
}

bool propertyEditorFits(Widget& editor, const PropertyEditorContext& ctx) {
    const PropertyMeta& m = ctx.desc().meta;
    if (auto* tf = dynamic_cast<PropertyTextField*>(&editor)) return m.suggestions.empty() || tf->typing();
    if (auto* cb = dynamic_cast<PropertyComboBox*>(&editor)) return !m.suggestions.empty() || cb->typing();
    if (auto* dd = dynamic_cast<PropertyEnumDropdown*>(&editor)) return sameItems(dd->enumItems(), m.enumItems);
    if (auto* b = dynamic_cast<PropertyFlagsButton*>(&editor)) return sameItems(b->enumItems(), m.enumItems);
    if (auto* v = dynamic_cast<PropertyVectorEditor*>(&editor)) {
        const PropertyValue first = ctx.value();
        const auto* pv = std::get_if<PropertyVector>(&first);
        return v->busy() || !pv || pv->size < 2 || pv->size > 4 || pv->size == v->count();
    }
    return true;
}

void propertyEditorFileSystemChanged(Widget& editor, bool hasFileSystem) {
    if (auto* p = dynamic_cast<PropertyPathEditor*>(&editor)) p->setBrowsable(hasFileSystem);
}

bool propertyEditorPending(const Widget& editor) {
    if (auto* nf = dynamic_cast<const PropertyNumberField*>(&editor)) return nf->pending();
    if (auto* tf = dynamic_cast<const PropertyTextField*>(&editor)) return tf->pending();
    if (auto* cb = dynamic_cast<const PropertyComboBox*>(&editor)) return cb->pending();
    if (auto* te = dynamic_cast<const PropertyTextEditor*>(&editor)) return te->pending();
    if (auto* c = dynamic_cast<const ColorButton*>(&editor)) return c->editing();
    // A Row of fields (vector, path).
    const auto& parts = editor.children();
    return std::any_of(parts.begin(), parts.end(), [](const auto& c) { return propertyEditorPending(*c); });
}

void propertyEditorStringsChanged(Widget& editor) {
    if (auto* b = dynamic_cast<PropertyFlagsButton*>(&editor)) b->refreshText();
}

void propertyEditorReadOnlyChanged(Widget& editor, bool readOnly) {
    if (auto* te = dynamic_cast<PropertyTextEditor*>(&editor)) te->setReadOnly(readOnly);
}

}  // namespace detail

}  // namespace wb
