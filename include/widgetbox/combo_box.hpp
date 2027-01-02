#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/text_field.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class Popup;
class StringListModel;
namespace detail {
class ComboList;
}

/// Which items a ComboBox's list shows for the text typed: every item, the items that start with
/// the text, or the items that contain it (ASCII case-insensitive; an empty text matches every
/// item).
enum class ComboFilter { ShowAll, Prefix, Contains };

/// An editable drop-down (typeName "ComboBox", Role::Dropdown): a TextField with a list of items
/// to choose from, filtered by the text. It is a TextField in every other respect (editing, IME,
/// undo, clipboard); its parts are "selection", "placeholder" and "arrow" (a 10 x 6 chevron
/// stroked 1.5 wide in that part's foreground, built-in textMuted, centred in kArrowWidth of
/// room the text box leaves at the layout's end: TextField::reservedInsets). The cursor is Arrow while a
/// mouse or pen is over that room, IBeam elsewhere.
///
/// The list: a Popup in the window's overlay below the field, as wide as it, holding a ListView
/// (typeName "ComboList", rows "ListRow") of at most kMaxVisibleRows rows' height (it scrolls
/// past that). The list never takes focus: focus stays in the field while it shows, its rows
/// never draw the inactive look, and a press on the field while it shows reaches the field (the
/// popup's passThrough()).
/// - Typing (any edit that changes the text: typed text, deletion, paste, undo) shows the items
///   the filter (setFilter, default Contains) matches and highlights nothing; the list closes
///   when none matches.
/// - Down, Alt+Down, F4 or a click on the arrow open it unfiltered (every item), highlighting
///   currentIndex()'s row, else row 0; Alt+Down, F4 and the arrow close an open list. While it
///   is open, Down with no highlight highlights row 0 and Up with none the last row; otherwise
///   Up and Down move the highlight by one row (clamped), scrolled into view. Alt+Up closes it.
///   With Shift (or Ctrl or Super) Up and Down are left to the field, which bubbles them.
/// - Enter on a highlighted row, a click on a row (released over it) or a tap on one chooses
///   it: the text becomes the item, the list closes, and itemChosen(index) then
///   committed(item text) are emitted (the item's text even when an itemChosen handler set
///   another one). A chosen item does not go through the text gate (setInputFilter,
///   setMaxLength, setValidator): the items are the app's own.
/// - Escape closes the list (the window closes the topmost dismissible popup first, consumed);
///   with the list closed it bubbles (a dialog closes). Keys that belong to an IME composition
///   are left to it.
///
/// Disabled items (setItemEnabled): a match is shown, with WidgetState::Disabled, and told to screen
/// readers, but the user cannot choose it and Up and Down pass over it. Opening highlights the next
/// enabled row when currentIndex()'s is disabled, else the nearest before it, else none. Its text typed
/// by the user is custom text. App code may still set it.
///
/// Read-only (setReadOnly): no user path changes the text. The list never opens (Down, Alt+Down,
/// F4, the arrow, the accessibility Expand and open() do nothing; those keys bubble), a list
/// already open chooses nothing, typing does nothing, and an entry typed before is reverted at
/// its commit. Focus, selection and copy work. setText and setCurrentIndex still apply.
///
/// Committing (TextField::committed): Enter with no highlight (the list closes; `submitted` follows),
/// Tab-away and blur commit the typed text, when it differs from the last commit.
/// Blur commits (and closes the list) from afterLayout() in the same update (focus changes run
/// no user code). A focused ComboBox removed from its window (not destroyed) does not commit:
/// there is no window, and so no afterLayout(), to commit from; the typed text stays in the
/// field. Text set from code (setText, setCurrentIndex) emits nothing and is the new
/// baseline, except as part of the user's edit, in a handler of the field's own `changed` or
/// `rejected` (see "Committing" at TextField).
/// With setCustomTextAllowed(false), committing text that is not an enabled item (exact,
/// case-sensitive) reverts the text to the last commit and emits nothing.
///
/// Lifetime (Dropdown's): the list's popup belongs to the overlay, created on the first open.
/// Destroying the ComboBox removes it (deferred while dispatching); removing it (or destroying
/// the window) leaves the ComboBox usable, and the next open creates a new one. Moving the
/// ComboBox to another window moves the (closed) list with it. Handlers of itemChosen and
/// committed may remove the ComboBox.
class ComboBox : public TextField {
public:
    static constexpr std::size_t kMaxVisibleRows = 10;
    static constexpr float kArrowWidth = 24;

    /// The list's items and the starting text, which is the first commit baseline.
    explicit ComboBox(std::vector<std::string> items = {}, std::string text = {});
    ~ComboBox() override;

    /// Replaces the items, all enabled, emitting nothing. An open list is filtered again (closed when nothing
    /// is left to show); its highlight stays on the same item when it is still shown.
    ComboBox& setItems(std::vector<std::string> items);
    const std::vector<std::string>& items() const { return items_; }
    /// Whether the user can choose item `index` (default true); ignored outside items(). An open list
    /// follows at once: a highlight on an item that is disabled moves on. Emits nothing.
    ComboBox& setItemEnabled(std::size_t index, bool on);
    /// False for an index outside items().
    bool itemEnabled(std::size_t index) const;
    /// An open list showing typed matches is filtered again.
    ComboBox& setFilter(ComboFilter f);
    ComboFilter filter() const { return filter_; }
    /// Whether a commit may leave text that is not an item (default true).
    ComboBox& setCustomTextAllowed(bool on);
    bool customTextAllowed() const { return customText_; }
    /// The index of the first item equal to the text (exact, case-sensitive), else nullopt.
    std::optional<std::size_t> currentIndex() const;
    /// Sets the text to that item's (nullopt, or an index outside items(), clears it). Emits
    /// nothing; the text is the new commit baseline, as setText's is.
    ComboBox& setCurrentIndex(std::optional<std::size_t> index);

    /// Opens the list unfiltered, highlighting currentIndex()'s row, else row 0. A no-op without a
    /// window, without items, or while disabled.
    void open();
    /// Closes the list. A no-op unless open.
    void close();
    bool isOpen() const;
    /// The item indices the open list shows, in row order (empty while closed).
    std::vector<std::size_t> shownItems() const;
    /// The highlighted row's item index (none while closed or with nothing highlighted).
    std::optional<std::size_t> highlighted() const;

    /// TextField::setText, returning this type: emits nothing, and the text is the new commit
    /// baseline, unless a handler of the field's own `changed` or `rejected` sets it as part of the
    /// user's edit (it then commits with it). An open list showing typed matches is filtered again.
    /// It hides TextField::setText, which is not virtual: call it through a ComboBox (a call
    /// through a TextField& does not filter the list again).
    ComboBox& setText(std::string text);
    /// TextField's selection helpers, returning this type for fluent chains.
    ///@{
    ComboBox& setSelection(std::size_t anchor, std::size_t caret) {
        TextField::setSelection(anchor, caret);
        return *this;
    }
    ComboBox& selectAll() { TextField::selectAll(); return *this; }
    ///@}
    /// TextField::setPlaceholder, returning this type.
    ComboBox& setPlaceholder(std::string text) { TextField::setPlaceholder(std::move(text)); return *this; }
    /// Widget::setTooltip, returning this type for fluent chains.
    ComboBox& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    ComboBox& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    ComboBox& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// Connects fn to TextField::changed.
    ComboBox& onChange(std::function<void(const std::string&)> fn) {
        changed.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to TextField::submitted.
    ComboBox& onSubmit(std::function<void(const std::string&)> fn) {
        submitted.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to itemChosen.
    ComboBox& onItemChosen(std::function<void(std::size_t)> fn) {
        itemChosen.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to TextField::committed: an item chosen, or typed text committed by Enter, Tab-away or
    /// blur when it differs from the last commit.
    ComboBox& onCommit(std::function<void(const std::string&)> fn) {
        committed.connect(std::move(fn));
        return *this;
    }

    bool handleEvent(const Event& e) override;
    /// Arrow while a mouse or pen hovers the arrow part, else IBeam.
    PlatformBackend::Cursor cursor() const override;
    std::string_view typeName() const override { return "ComboBox"; }
    Role role() const override { return Role::Dropdown; }

    /// An item was chosen from the list (its index in items()); committed follows.
    Signal<std::size_t> itemChosen;

protected:
    void paintContent(Painter& p) override;
    void focusChanged(bool gained) override;
    std::span<const std::string_view> styleParts() const override;
    Insets reservedInsets() const override { return {0, 0, kArrowWidth, 0}; }
    /// Moves the (closed) list popup into the new window's overlay.
    void windowChanged(Window* old) override;
    /// AccessRole ComboBox (the TextField's description otherwise); expandable, expanded while
    /// isOpen(). Expand (while closed) calls open(), Collapse (while open) close(); SetText enters
    /// the text as a paste and commits it as Enter with no highlight does (the list closes), but
    /// does not submit: `submitted` is not emitted.
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    /// @cond WB_INTERNAL
    void internalCommandEdited() override;
    /// @endcond

private:
    /// @cond WB_INTERNAL
    friend class detail::ComboList;
    /// @endcond

    /// A pointer press on the arrow.
    struct ArrowPress {
        PointerType type;
        std::uint64_t id;
    };

    /// @cond WB_INTERNAL
    /// Closes the list, then commits the typed text or reverts it.
    void internalCommitText() override;
    /// @endcond
    bool handleKey(const KeyEvent& k);
    /// The arrow's room: from the text box to the field's edge where the layout ends.
    bool onArrow(Vec2 point) const;
    /// Closes an open list, else opens it unfiltered.
    void toggle();
    /// The item indices matching the text under the filter (every item when unfiltered).
    std::vector<std::size_t> matches(bool filtered) const;
    /// Shows `rows` (item indices, not empty) in the list, opening it when closed.
    void showRows(std::vector<std::size_t> rows, bool filtered);
    /// Filters the list again for the text (typing): opens it, or closes it when nothing matches.
    void refilter();
    /// The highlighted row (none while closed or with nothing highlighted).
    std::optional<std::size_t> highlightedRow() const;
    void highlightRow(std::size_t row);
    /// The first enabled row at or after `from` (before, unless `down`).
    std::optional<std::size_t> enabledRow(std::size_t from, bool down) const;
    /// Highlights row `row`, else the next enabled one, else the nearest before it, else nothing.
    void highlightNear(std::size_t row);
    /// Moves the highlight to the next enabled row, or the previous (see the class comment).
    void moveHighlight(bool down);
    /// Whether the text is that of an enabled item.
    bool namesEnabledItem() const;
    /// A row was chosen (Enter, a click, a tap).
    void chooseRow(std::size_t row);
    void buildList(Window& win);
    /// Removes the popup without closing it first (it is closed or going away).
    void dropList();
    detail::ComboList* list() const;

    std::vector<std::string> items_;
    std::vector<bool> disabled_;  ///< per item; empty until one is disabled
    ComboFilter filter_ = ComboFilter::Contains;
    bool customText_ = true;
    /// What the open list shows (item indices), and whether it is filtered by the text.
    std::vector<std::size_t> shown_;
    bool filtered_ = false;
    std::optional<ArrowPress> arrowPress_;
    bool arrowHover_ = false;  ///< a mouse or pen is over the arrow part (cursor())
    /// The list, in the overlay; nulled by popupGone_ when it is destroyed.
    Popup* popup_ = nullptr;
    ScopedConnection popupGone_;
    std::shared_ptr<StringListModel> model_;
};

/// @}

}  // namespace wb
