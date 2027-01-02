#pragma once

/// @file
/// PropertyGrid: an inspector that shows the properties a host describes (property.hpp) as rows
/// of real editors, under collapsible categories, edits every object of a selection at once
/// (mixed values show as such), and turns each editing gesture into one edit transaction.

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/backend.hpp"
#include "widgetbox/property.hpp"
#include "widgetbox/detail/part_ptr.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup editor
/// @{

/// The format an array element's grip drag carries (a value private to the grid). Element rows of
/// the same array accept it.
inline constexpr std::string_view kPropertyElementFormat = "widgetbox/property-element";

class Button;
class FileSystem;
class Label;
class Menu;
class PropertyCategory;
class PropertyGrid;
class PropertyRow;
class ScrollArea;
class TextField;
class UndoCommand;
class UndoStack;
enum class TimerId : std::uint64_t;
namespace detail {
class OwnTextList;
class PropertyEditorAccess;
class PropertyUndoCommand;
struct PropertyElementDesc;
struct PropertyElementDrag;
/// @cond WB_INTERNAL
/// Why a row shows no value, worded when it is shown (propertyErrorText).
struct PropertyError {
    StringId text;
    std::string what{};  ///< an exception's own message
    bool operator==(const PropertyError&) const = default;
};
/// @endcond
}  // namespace detail

/// How an editor talks to its row: the values of the row's property and the edit transaction.
/// Owned by its row (it lives as long as the row; an editor may keep a reference to it until the
/// editor is destroyed).
///
/// Values are read by the grid (when the row is built, by refresh(), and after every edit) and
/// cached here: value(o) answers the last read of object o (std::monostate with 0 objects, when
/// the property has no getter, or when the getter threw or answered another alternative than the
/// type's; the row then shows "Error: <what>" instead of its editor).
///
/// Edits (at most one open per grid):
/// - begin() opens an edit when none is open on this row: an edit open on another row is
///   committed first; then every object's value is read as its snapshot, the edit is marked open,
///   the set's beginEdit runs, then the grid's editBegun (not when beginEdit ended the edit, by
///   setProperties for example, or removed the grid; the session's next preview is then dropped,
///   and the one after it begins a new edit).
/// - preview(v) begins when needed, then sets v on every object (only while the edit is still
///   open: otherwise the value is dropped). previewEach(fn) sets fn(snapshot, object) on each.
///   Only the type's alternative is written.
/// - commit() ends it: the set's endEdit(edit, true), then editEnded(edit, true) (only when
///   editBegun was emitted); cancel() first restores the snapshots (when a value was set; restore
///   errors are swallowed), then endEdit(edit, false) and editEnded(edit, false). Both then refresh
///   every shown row. Both mark the edit closed before any hook runs, so it ends exactly once. A
///   restoring setter that drops the row (setProperties) does not cut a cancel short: every
///   object is restored and endEdit and editEnded run; only the grid's removal stops the hooks.
/// - apply(v) is begin, preview(v) and commit in one.
/// - A setter that throws ends the edit with cancel(), refreshes, and rethrows. The rest of the
///   editor's session is then ignored (preview does nothing) until the editor ends it with
///   commit() or cancel(), which only clear that state; apply() clears it first, and so does
///   begin() while no edit is open (a new gesture: a custom editor may run begin, preview and
///   commit in one handler, whose commit the throw skipped). A beginEdit that
///   throws ends the edit in the same way (without endEdit), so one gesture throws once.
/// - A throwing endEdit still ends the edit: editEnded and the refresh run, then it propagates.
/// - A row destroyed with its edit open (the grid removed or destroyed mid-gesture) calls the set's
///   endEdit(edit, true) once: the values set stay, nothing is restored, no editEnded or refresh
///   follows, its exceptions are swallowed, and meanwhile the grid's setters do nothing and
///   rowFor and category answer null (the grid is being destroyed). Not
///   when the removal was asked from one of that edit's own hooks (beginEdit, a setter, endEdit),
///   after which no further hook runs (the values set are still one undo entry).
/// - Undo (PropertyGrid::setUndoStack): a committed edit in which a value was set pushes one entry
///   after endEdit and before editEnded (also when endEdit threw, and at teardown as above). An
///   undo or redo while the edit is open (the history moved) ends it without restoring and without
///   an entry: endEdit(edit, false) (its errors swallowed), editEnded(edit, false); the rest of the
///   editor's session is then ignored as after a setter error.
/// Read-only rows (readOnly()) never write: every call above does nothing for them.
///
/// Validation (PropertyMeta::validate): every value is asked about before it is set, on every path
/// above (preview, previewEach, apply, and the grid's drop, Paste and Reset to Default), once per
/// value: preview(v) and apply(v) ask about v once whatever the number of objects; previewEach asks
/// once about each value no other object gets (propertyValuesEqual). A refused value is set on no
/// object, and refusal() holds the message until it ends: a later value is accepted, cancel() runs,
/// a validator or setter throws, Escape reaches the row, an undo or redo writes the property, or
/// setProperties or rebuild() refresh the row. apply(v) asks before the edit begins, so a refused
/// apply begins no edit (no hook runs). A refused preview leaves the edit open with the values set
/// so far; commit() then commits them, or, while a refusal shows and nothing was set, ends the edit
/// as cancel() does (endEdit and editEnded with false). Values written by undo and redo, and the
/// restores of a cancel, are not validated. A validator that throws is treated as a throwing
/// setter: the edit ends with cancel() (every object restored), and the rest of the editor's
/// session is ignored; the exception propagates.
class PropertyEditorContext {
public:
    PropertyEditorContext(const PropertyEditorContext&) = delete;
    PropertyEditorContext& operator=(const PropertyEditorContext&) = delete;
    ~PropertyEditorContext();

    const PropertyDesc& desc() const { return *desc_; }
    const std::vector<std::string>& path() const { return path_; }
    /// The number of objects of the grid's PropertySet.
    std::size_t objectCount() const;
    /// The last value read of `object` (monostate when it could not be read, or out of range).
    PropertyValue value(std::size_t object = 0) const;
    /// Whether the objects' values differ (propertyValuesEqual against object 0's).
    bool mixed() const { return mixed_; }
    /// No setter, meta.readOnly, the grid's setReadOnly(true), or 0 objects.
    bool readOnly() const;

    void begin();
    void preview(const PropertyValue& v);
    void previewEach(const std::function<PropertyValue(const PropertyValue& before, std::size_t object)>& fn);
    void commit();
    void cancel();
    void apply(const PropertyValue& v);
    /// Whether this row's edit is open.
    bool editing() const { return open_; }
    /// The message of the refused value the row shows (see Validation above), else nullopt.
    const std::optional<std::string>& refusal() const { return refusal_; }

    PropertyGrid& grid() const { return *grid_; }

private:
    friend class PropertyGrid;
    friend class PropertyRow;
    /// @cond WB_INTERNAL
    friend class detail::PropertyEditorAccess;
    /// @endcond

    PropertyEditorContext(PropertyGrid& grid, std::vector<std::string> path, std::shared_ptr<const PropertyDesc> desc);

    /// begin() with this label. Returns whether the edit is open.
    bool beginWith(std::string label);
    /// apply() with this edit label.
    void applyWith(const PropertyValue& v, std::string label);
    /// begin, previewEach(fn) and commit in one (a flag toggled on every object).
    void applyEach(const std::function<PropertyValue(const PropertyValue& before, std::size_t object)>& fn);
    /// Sets value(o) on every object o; a throwing setter cancels the edit and rethrows. The
    /// values are validated first unless `checked` (the caller asked already).
    void write(const std::function<PropertyValue(std::size_t)>& value, bool checked = false);
    /// Asks meta.validate about each distinct value (of the type's alternative) and sets or
    /// clears the refusal. Whether every one was accepted; false when user code removed the row
    /// or the grid meanwhile. A throwing validator propagates.
    bool accepts(const std::vector<PropertyValue>& values);
    /// Sets the refusal and shows it in the row (no user code).
    void setRefusal(std::optional<std::string> message);
    /// Ends the open edit after a validator or setter threw, then rethrows `error`.
    [[noreturn]] void fail(std::exception_ptr error, const std::shared_ptr<bool>& self);
    /// How an edit ends: committed (an undo entry), cancelled (restored), or by a history move
    /// (nothing restored, no entry, no refresh: the history's writer refreshes).
    enum class End : std::uint8_t { Commit, Cancel, History };
    /// How commit() ends the open edit: cancelled when a value was refused and none was set.
    End commitEnd() const { return refusal_ && !setRan_ ? End::Cancel : End::Commit; }
    /// Closes the open edit: restores (when cancelled), endEdit, the undo entry (committed),
    /// editEnded, then refreshes.
    void finish(End how);
    /// Ends the open edit because the undo history moved (see above).
    void endForHistory();
    /// Whether the grid, the context (self: its token) or its row went away during user code. Static:
    /// in no window the context may be deleted already.
    static bool lost(const PropertyEditorContext* c, const std::shared_ptr<bool>& self);
    /// The row's label (the edit labels are "Edit <label>", ...).
    std::string label() const;

    PropertyGrid* grid_;
    std::shared_ptr<bool> gridAlive_;
    std::vector<std::string> path_;
    std::shared_ptr<const PropertyDesc> desc_;
    /// The cached values (one per object), the read error and whether they differ.
    std::vector<PropertyValue> values_;
    std::optional<detail::PropertyError> error_;
    bool mixed_ = false;
    /// The refused value's message, while shown.
    std::optional<std::string> refusal_;
    /// The open edit.
    bool open_ = false;
    bool setRan_ = false;
    bool begunEmitted_ = false;
    bool detached_ = false;  ///< a setter threw: the rest of the editor's session is ignored
    bool closedInBegin_ = false;  ///< the edit begun ended inside beginEdit: drop the next value
    bool orphaned_ = false;  ///< the row left the grid (its removal may be pending)
    PropertyEdit edit_{};
    std::vector<PropertyValue> before_;
    /// The last value set on each object during the open edit (monostate: none).
    std::vector<PropertyValue> after_;
    /// A built-in text editor's commit owed by a blur (run before another edit begins and before
    /// the rows are laid out again: see PropertyGrid "refresh").
    std::function<void()> flush_;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

/// A property editor: `create` adds the editor under `parent` (parent.add<T>(...)) and returns
/// it; `refresh` updates it from ctx after the values changed outside its own edit (it may be
/// empty). The editor drives ctx (begin, preview, commit, cancel, apply). Both may find the
/// descriptor's meta changed since the last call (the grid reuses rows across setProperties).
struct PropertyEditorFactory {
    std::function<Widget&(Widget& parent, PropertyEditorContext& ctx)> create;
    std::function<void(Widget& editor, PropertyEditorContext& ctx)> refresh{};
};

/// One property in a PropertyGrid (built only by the grid): the name in the grid's name column
/// (indented by PropertyGrid::kIndent per depth, plus kIndent for the arrow of an Object or Array
/// row), then the editor in the value column. typeName "PropertyRow", Role::PropertyRow, parts
/// "arrow" (the expand chevron), "grip" and "insert". Its tooltip is meta.tooltip. Focusable only
/// when expandable (a Tab stop: Left and Right collapse and expand, Enter and Space toggle; a click
/// on the arrow toggles). In a right-to-left layout the name column is at the right, the closed arrow
/// points left, and Left expands and Right collapses. A press within PropertyGrid::kDividerZone of
/// the name column's inner edge drags it (the cursor there is ResizeH), and a double click there
/// resets it.
///
/// Drops onto the field: while a drag is over the row (or its editor) and the row is writable,
/// meta.acceptDrop (user code) is asked for a value of the property's type; when it answers one,
/// the row accepts the drag with Link when the source allows it, else Copy, else Move, and is
/// tagged "drop" until the drag leaves it, ends or is refused (a tag the host gave the row returns
/// afterwards; a widget has one tag). The drop applies that value to
/// every object as one edit labelled "Drop on <label>". With meta.acceptDrop set, the text
/// fields and editors inside the row's editor take no text drops of their own
/// (TextField::setDropEnabled(false)), so every drag over the editor is the row's; without it they
/// take text drops as usual. A setProperties that keeps the row and its editor but sets or clears
/// meta.acceptDrop turns them off or back on.
///
/// Array elements: the element rows of an array with PropertyArray::move (in a grid that may edit
/// its structure) show a grip (part "grip") before their name: dragging it past kDragThreshold
/// starts a drag (kPropertyElementFormat, DropAction::Move only, labelled with the element's name).
/// Over an element row of the same array the drag shows an insertion line (part "insert",
/// 2 units) above the row (the pointer in its upper half) or below it and its shown children
/// (none where the drop would leave the element in place), and the drop moves the element there (PropertyGrid::moveElement, one Move edit). One handler serves both drops: an
/// element drag goes to the element logic, every other drag to meta.acceptDrop.
///
/// A refused edit (PropertyGrid, "Refusing an edit") shows its message in a Label tagged
/// property-error under the value column, the row growing to hold it (wrapped at the column's
/// width). Escape reaching the row while the refusal shows (a key its editor did not consume)
/// ends the refusal and shows the property's value in the editor again; it is consumed.
class PropertyRow : public Widget {
public:
    /// Only PropertyGrid can make one, so only PropertyGrid can build rows.
    class Passkey {
        Passkey() = default;
        friend class PropertyGrid;
    };
    PropertyRow(Passkey, PropertyGrid& grid, std::vector<std::string> path, std::shared_ptr<const PropertyDesc> desc,
                std::size_t depth);
    ~PropertyRow() override;

    const std::vector<std::string>& path() const { return ctx_.path(); }
    const PropertyDesc& desc() const { return ctx_.desc(); }
    std::size_t depth() const { return depth_; }
    /// The value column's editor (null when the row has none: an Object or Array row, or no
    /// factory for its key).
    Widget* editor() const { return editor_; }
    /// The name: a DragLabel scrubbing the row's NumberField for Int and Float, else a Label.
    Label* nameLabel() const { return name_; }
    PropertyEditorContext& context() { return ctx_; }
    /// An Object or Array row above the depth limit.
    bool expandable() const;
    /// The stored expansion (a search filter shows rows expanded without changing it).
    bool expanded() const;
    /// Stores the expansion and shows or hides the children.
    void setExpanded(bool on);
    /// The element grip's bounds (window units), when this row is an element of an array whose
    /// elements the user may move; else nullopt.
    std::optional<Rect> grip() const;

    /// Widget::setTooltip, returning this type for fluent chains.
    PropertyRow& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    PropertyRow& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    PropertyRow& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return expandable(); }
    PlatformBackend::Cursor cursor() const override;
    std::string_view typeName() const override { return "PropertyRow"; }
    Role role() const override { return Role::PropertyRow; }

protected:
    /// Accessibility: a Row named by the property's label, valued by what the value column shows
    /// (the editor's accessible value, else its name: a TextField's text, a Dropdown's choice, a
    /// ColorButton's hex, the flags Button's text; an error, an array's count or the note
    /// label's text). readOnly and mixed from context(); an expandable row has Expand while
    /// collapsed and Collapse while expanded, as the arrow keys do.
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    bool claimsPointerAt(Vec2 p, PointerType type) const override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;
    DropAction dragOver(const DragEvent& e) override;
    void dragLeave() override;
    bool drop(const DragEvent& e, DropAction action) override;

private:
    friend class PropertyGrid;
    friend class PropertyEditorContext;

    /// Ends the drop feedback: the tag and the value acceptDrop answered.
    void clearDrop();

    /// r, worked out left to right, where the row shows it (window units).
    Rect placed(Rect r) const;
    /// How far x (window units) is from the row's side where the layout starts.
    float fromStart(float x) const;
    /// Takes the direction in force, after the row moved from `before`. The next move of a divider's
    /// drag puts it under the pointer, also when the side it counts from is another one now, or moved.
    void followStart(Rect before);
    /// Where the name starts, from the row's starting edge: the padding, the indent and the arrow.
    float nameStart() const;
    /// The x of the name column's inner edge (window units).
    float dividerX() const;
    bool nearDivider(float x) const;
    Rect arrowRect() const;
    /// The widget shown in the value column: the error label, the editor, an array's count bar
    /// or the note label.
    Widget* valueWidget() const;
    /// This row's array (an element row's parent row), else null.
    PropertyRow* arrayRow() const;
    /// The element drag this row would take (same grid and array, an element row), else null.
    const detail::PropertyElementDrag* elementDrag(const DragEvent& e) const;
    /// The insertion index (0 .. size) of an element drag over this element row: before it in the
    /// row's upper half, else after it.
    std::size_t insertionIndex(const DragEvent& e) const;
    /// Ends the insertion line this row asked for.
    void clearInsertLine();

    PropertyGrid* grid_;
    std::size_t depth_;
    PropertyEditorContext ctx_;
    std::string editorKey_;
    // The parts: null once the app removed one.
    detail::PartPtr<Label> name_;
    detail::PartPtr<Widget> editor_;
    detail::PartPtr<Label> note_;  ///< "No editor for '<key>'", or the depth limit's ellipsis
    std::function<std::string(const Strings&)> noteText_;  ///< words note_ (empty: the ellipsis)
    std::unique_ptr<detail::OwnTextList> editorNames_;     ///< the names given to the editor's parts
    detail::PartPtr<Label> error_;  ///< "Error: <what>"
    detail::PartPtr<Label> refusal_;  ///< a refused edit's message, under the value column
    std::string markedReason_;  ///< the refusal message last given the editor as invalid reason
    /// Array rows: the count ("N elements") and the "+" button, in a Row.
    detail::PartPtr<Widget> bar_;
    detail::PartPtr<Label> count_;
    detail::PartPtr<Button> plus_;
    /// Array rows: each object's size as last read for the count, and the sizes and elements the
    /// element rows were built from (when expanded or searched).
    std::vector<std::size_t> sizes_;
    std::vector<std::size_t> builtSizes_;
    /// sizes_ were read by the running refresh or build (the other one reads them no more).
    bool sizesFresh_ = false;
    std::vector<std::shared_ptr<detail::PropertyElementDesc>> elems_;
    /// An array element's index.
    std::optional<std::size_t> elementIndex_;
    /// An element row's array row (its parent row, an Array), set by each reconcile.
    PropertyRow* arrayRow_ = nullptr;
    std::shared_ptr<const PropertyEditorFactory> factory_;
    /// Object rows: the children read when the row was expanded (or searched).
    std::shared_ptr<const std::vector<PropertyDesc>> kids_;
    bool kidsRead_ = false;
    std::optional<detail::PropertyError> kidsError_;
    bool shownExpanded_ = false;
    /// The value acceptDrop answered for the drag over the row, and the tag the row had before
    /// the drop highlight replaced it.
    std::optional<PropertyValue> dropValue_;
    std::string hostTag_;
    bool dropTagged_ = false;
    /// The divider drag.
    struct Drag {
        PointerType type;
        std::uint64_t id;
        float startX;
        float startFraction;
        float hold;  ///< how far past the divider it was pressed, towards the end
    };
    std::optional<Drag> drag_;
    bool hoverDivider_ = false;
    bool fromRight_ = false;  ///< laid out right to left, as of the last arrange
    /// A press on the grip, until it moves past kDragThreshold (the element drag starts) or ends.
    struct GripPress {
        PointerType type;
        std::uint64_t id;
        Vec2 start;
    };
    std::optional<GripPress> gripPress_;
    ScopedConnection gone_;  ///< tells the grid that the row is gone (PropertyGrid::forget)
};

/// A category header in a PropertyGrid (built only by the grid): the arrow (part "arrow") and the
/// name. typeName "PropertyCategory", Role::PropertyCategory, focusable. A click, Enter or Space
/// toggles it, Left collapses and Right expands it (the other way round in a right-to-left layout).
class PropertyCategory : public Widget {
public:
    /// Only PropertyGrid can make one, so only PropertyGrid can build categories.
    class Passkey {
        Passkey() = default;
        friend class PropertyGrid;
    };
    PropertyCategory(Passkey, PropertyGrid& grid, std::string name);

    const std::string& name() const { return name_; }
    /// The stored expansion (a search filter shows a collapsed category's matches).
    ///@{
    bool expanded() const;
    void setExpanded(bool on);
    ///@}

    Size measure(Size available) override;
    bool handleEvent(const Event& e) override;
    bool focusable() const override { return true; }
    std::string_view typeName() const override { return "PropertyCategory"; }
    Role role() const override { return Role::PropertyCategory; }

protected:
    /// Accessibility: a TreeItem named name(), expandable, expanded(); Activate toggles (as a
    /// click), Expand while collapsed and Collapse while expanded (as the arrow keys).
    void describeAccessibility(AccessInfo& out) const override;
    bool performAccessibilityAction(AccessAction action, const AccessArgs& args) override;
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    void activate() override { setExpanded(!expanded()); }

private:
    friend class PropertyGrid;
    PropertyGrid* grid_;
    std::string name_;
    bool shownExpanded_ = true;
    ScopedConnection gone_;  ///< as PropertyRow's
};

/// The inspector (typeName "PropertyGrid", Role::PropertyGrid): a search TextField (placeholder
/// "Search", TextInputKind::Search; setSearchVisible, default shown) above a ScrollArea of category headers and rows.
/// The library's texts quoted here and the menus' are the English of Context::strings; they follow
/// it while the grid shows. An undo entry keeps the name it was made with.
///
/// Rows: setProperties(set) shows set.properties. Categories (meta.category) are listed in the
/// order they first appear, the properties without one above every header; setCategoriesShown(
/// false) lists every property flat, in declaration order. Each row shows its name and the editor
/// of its key (PropertyDesc::editor, else the type's; a key with no editor shows
/// "No editor for '<key>'" in a Label tagged property-note). The built-in editors:
/// - "bool" a Checkbox; "int" and "float" a NumberField (the meta's range, step, drag speed and,
///   for "float", decimals) scrubbed by the row's DragLabel;
/// - "string" a TextField (commits on Enter, Tab-away and blur; Escape reverts the typed text),
///   or with meta.suggestions a ComboBox of them (a chosen item or committed text applies). An edit
///   that no blur follows applies too: a screen reader's SetText at once, and one without the focus,
///   such as text dragged out, in the same update;
/// - "enum" a Dropdown of meta.enumItems' names (choosing one applies its value); a value no
///   item has shows "(<value>)" as its placeholder, with nothing selected;
/// - "flags" a Button showing the set items' names joined by ", " ("(none)" for 0) that opens a
///   Popup of Checkboxes, one per item: toggling one sets or clears that item's bits on every
///   object (the other bits stay per object), as one edit; a box is indeterminate when only
///   some objects have its bits;
/// - "color" a ColorButton (meta.alpha, meta.hdr): its popup's session is one edit (Escape
///   restores every object);
/// - "vector" a Row of one NumberField per component, prefixed by meta.componentLabels; a
///   component's session sets only that component on every object, and each field is mixed on
///   its own;
/// - "path" a TextField (as "string") and a "..." Button (U+2026) that opens openFileDialog on
///   fileSystem() (hidden without one) in meta.pathMode (OpenMultiple as Open) with
///   meta.fileFilters, starting in the value's folder when the value is an absolute path; an
///   accepted dialog applies its first path;
/// - "text" a multi-line TextEdit for String values (PropertyDesc::editor = "text", or
///   PropertyClass's editor("text")): wrapping at the column's width (WrapMode::Viewport), as
///   tall as its text from 1 to 8 rows (setHeightInLines(1, 8)), then scrolling; Tab and
///   Shift+Tab leave it (setTabMovesFocus). Enter inserts a line break. It commits the text
///   (apply, one edit "Edit <label>", one UndoStack entry) on blur and on Primary+Enter, when the
///   text differs from the value shown, and after an edit that no blur follows (as "string").
///   Blur means focus leaving the editor, its find bar and the popups anchored at it (its context
///   menu, popups opened through openPopupAt): while such a popup holds focus the gesture goes
///   on, and the commit runs when the focus goes anywhere but back to the editor. Escape with
///   changed text restores the value (consumed), otherwise it bubbles. Its own Primary+Z undoes
///   inside the text while it is focused; a commit keeps the caret, the selections and that
///   history. Its context menu (a context click on the text, or the Menu key) holds the
///   TextEdit's editing items, a separator, then the row menu's items ("Copy Value", "Paste
///   Value", "Reset to Default", the array items), each of which first commits the typed text.
///   Read-only rows make it read-only as well as disabled.
/// A reused row re-applies the meta to its editor; an enum or flags editor whose items changed, a
/// vector editor whose component count changed and a string editor whose suggestions appeared or
/// went are built again by the same built-in (focus inside the old editor moves to the new one).
/// Object, Array and Custom rows have no built-in editor (their key, when set, puts one in the
/// value column). With several objects a row whose values differ shows the editor's mixed state
/// (NumberField's dash, Checkbox's indeterminate box, an empty TextField or "text" editor with an
/// em dash as placeholder, a Dropdown with nothing selected and the em dash, the flags Button's
/// em dash, ColorButton's hatch). A NumberField holds finite values only, so a non-finite Int or
/// Float value (NaN, infinity) shows the same empty display with the dash even when every object
/// agrees (context().mixed() is false then). Read-only rows disable their editor.
/// A getter that throws (or answers another alternative) shows "Error: <what>" in a Label tagged
/// property-error until a later read succeeds.
///
/// setProperties reconciles: a row whose path, type and editor key are unchanged keeps its widgets
/// (its editor is refreshed), so focus, the scroll offset and typed text survive a selection
/// change between objects of the same type; an open edit is committed first. Expansion is
/// remembered by path and category collapse by name, across setProperties. Object rows read
/// children() only when expanded (or searched); rows at depth kMaxDepth - 1 (top-level rows have
/// depth 0) are not expandable and show an ellipsis (U+2026) tagged property-note.
///
/// Arrays (PropertyArray): an Array row's value column shows "N elements" ("1 element"; an em dash
/// for N when the objects' sizes differ) in a Label tagged property-note, and with
/// PropertyArray::insert a "+" Button that appends one element to every object (each at its own
/// end). Every shown Array row reads its size per object for the count (with the values); elements
/// are read only while it is expanded (or searched). Expanded, the element rows follow (label: the
/// element descriptor's label, else "Element <index>"; path: the array's plus the decimal index),
/// kArrayPage at a time: a "Show 100 more" Button below them adds a page. While the objects' sizes
/// differ no element shows, only a note row "Arrays differ in size" (a Label tagged property-note).
/// A search explores only an array's first page. A throw from children(), size or element shows
/// "Error: <what>" in that Object or Array row's value column (tagged property-error), with no
/// children, until a later read succeeds (sizes are read again by refresh(); children and elements
/// by rebuild(), a collapse and expand, or, for elements, a change of the array's size). After every
/// edit (and refresh()) the grid compares the shown arrays' sizes with those their element rows were
/// built from and builds the rows of those that changed again (a size is read once per object per
/// refresh or build). Pages past an array's end are forgotten: one that shrinks and grows again
/// shows its first page.
///
/// Structural edits (insertElement, removeElement, moveElement, the "+" button, the row menu, the
/// grip drag): an owed text commit runs and an open edit is committed first; then each object's
/// size is read (the operation is refused unless every object has the same size, except for
/// "+"), the set's beginEdit(edit) runs with an edit of kind Insert, Remove or Move labelled
/// "Add <label> Element", "Remove <label> Element" or "Move <label> Element" (the array's label),
/// then editBegun, then PropertyArray::save for every object (with save and restore), the
/// operation on every object, save again for every object (the undo entry's snapshots after),
/// endEdit(edit, true), the undo entry, editEnded, and the array's rows are built
/// again (every shown row is refreshed). The stored expansion (and paging) of the elements follows
/// them: indices shift by one past an insert or remove (a removed element's is dropped), and a move
/// carries its element's to the new index, the others between shifting by one. A save that throws
/// ends the edit in the same way before any operation runs (nothing changed); one that throws
/// after the operations ends it as a throwing operation does (every object restored). An operation that
/// throws restores every object (restore of the snapshots, when the array has save and restore;
/// otherwise the objects already changed stay changed), ends the edit with endEdit(edit, false) and
/// editEnded(edit, false), rebuilds, then propagates. A hook that removes the grid ends it: no
/// further hook runs. With save and restore, an operation (or the save after it) that removed the
/// grid still leaves one undo entry, as a value edit does; that entry saves the objects' state
/// after the edit at its first undo. A structural edit is refused while one runs, and for a
/// read-only grid,
/// array (meta.readOnly) or a set of 0 objects.
///
/// The name column is nameFraction() of the rows' width (default 0.4, clamped to [0.15, 0.85],
/// never under kMinNameWidth). Dragging its edge in any row changes it and emits
/// nameFractionChanged; a double click there resets 0.4.
///
/// Search: a non-empty filter (ASCII case-insensitive substring of the labels) shows the matching
/// rows with their ancestors (and their categories) expanded, without changing the stored
/// expansion, which returns when the filter clears. Search explores at most kSearchNodeLimit
/// (4096) properties per change of the filter: past it, top-level properties still match by
/// label, but nothing below them is explored (it counts as not matching). It reads
/// each object's children() at most once while the filter is non-empty (setProperties and rebuild
/// read them again). A language change matches the library's own labels ("Element <index>") again.
/// While an edit is open or a row holds typed text it leaves the rows as they are, until the next
/// change of the filter or of the rows.
///
/// refresh() re-reads every shown row's values and updates their editors, except an editor being
/// edited (its edit is open, its session runs, or a text field or "text" editor holds typed text
/// that is focused or owed by its blur: that commit runs before another edit begins and before
/// the rows are laid out again: setProperties, rebuild, an expansion or collapse, a category
/// toggle, the filter, setCategoriesShown, "Show 100 more" and the structural edits);
/// rebuild() also re-reads children. setRefreshInterval(s) refreshes every s seconds (0: off).
///
/// The row menu (a context click, the Menu key): Copy (the value's text form, propertyValueToText,
/// to the platform clipboard), Paste (propertyValueFromText of the clipboard as one edit labelled
/// "Paste <label>"; disabled when the text does not read, or for a Vector whose component count
/// differs from the row's), Reset to Default (with meta.defaultValue; "Reset <label>"). On the
/// text of a built-in editor (TextField, NumberField, ComboBox, "text") these items follow the
/// field's editing items, and each first commits the typed text. Over a TextField in an editor of
/// your own, the field's edit menu opens in place of the row menu, unless TextField::setEditMenu is
/// false.
///
/// Per-property editors: PropertyDesc::editorFactory, when set (with a create), builds that row's
/// editor in place of its key's (PropertyDesc::editor) and of its type's, also for array elements
/// and children, and for Object, Array and Custom rows (in the value column, as a key does). A
/// row keeps its editor across setProperties while its factory is the same object; another
/// factory (or none) builds the editor again. A factory's create that throws is handled as a
/// key's (below), and is not run again for the row until the descriptor's factory changes.
///
/// Refusing an edit: PropertyMeta::validate is asked about every value before it is set, on every
/// path (Enter, blur, a scrub or stepper, a pick, a toggle, a drop, Paste, Reset to Default; see
/// PropertyEditorContext, Validation). A refused value is set on no object, and the edit stays
/// open: the editor keeps what the user entered and its focus, and shows the refusal until a
/// value is accepted, the edit is cancelled (cancel(), as Escape during a scrub or in the colour
/// popup does), Escape reaches the row (the property's value shows again; the built-in editors
/// let Escape through to the row while it shows, even over text typed since), an undo or redo
/// writes the property, or setProperties or rebuild() refresh the row. While it shows:
/// - the editor's text fields (the editor itself when it is a TextField, NumberField or
///   ComboBox; a "path" editor's field; every field of a "vector" editor; every TextField inside
///   a custom editor) get the message as Widget::setInvalidReason: WidgetState::Invalid
///   (`:invalid`) and their accessible description;
/// - an editor with no text field (a Checkbox, Dropdown, ColorButton, the flags Button, the
///   "text" editor, a custom widget) gets it as its own Widget::setInvalidReason; the built-in
///   themes give every built-in editor a danger border (a Checkbox's on its indicator), and a
///   custom editor's type needs its own `:invalid` theme rule to show the state;
/// - a widget that already holds another writer's invalid reason (a DateField's "Not a date")
///   keeps it: the grid neither overwrites it nor, when the refusal ends, clears it;
/// - the message shows under the row (see PropertyRow);
/// - the grid does not refresh the editor (factory.refresh), so what was refused stays shown.
/// The grid moves focus into an editor only when it builds a built-in editor again because its
/// shape changed and focus was inside the old one: to the new editor's first focusable widget.
/// It never focuses a custom editor; one that is a composite focuses its own part (a DateField,
/// whose focus() does nothing, through textField().focus()).
///
/// Custom editors: setEditor(key, factory) adds an editor key or replaces a built-in one; an empty
/// factory.create removes a custom key and restores a built-in one. Rows built afterwards use it:
/// the next time the rows are laid out again (rebuild(), setProperties, an expansion, the filter
/// or setCategoriesShown) every row whose key's factory changed is built again. A
/// factory's create that throws leaves the row with the "Error: <what>" note (tagged
/// property-error); the exception propagates once the rows are built. That factory is not run again
/// for the row until the key's factory changes (setEditor), so a host recovers by registering a
/// working factory and rebuilding.
///
/// Undo: setUndoStack(stack) (null, the default: none) makes each committed edit one UndoStack
/// entry labelled with the edit's label. A value edit holds every object's value before and after
/// and the property's setter; a structural edit holds every object's PropertyArray::save snapshots
/// before and after, restore, and the operation. An array without save and restore pushes nothing
/// (the host's endEdit may push its own), nor does a cancelled edit, one in which no value was set,
/// or one with no object both read at its start and set (a getter that threw). A setter that ends
/// its own edit (setProperties) or removes the grid still leaves an entry for the values written.
/// Undoing or redoing an entry writes the values (or restores the snapshots) of every object of
/// the edit, whichever objects the grid shows now (so a descriptor's get and set must bind the
/// objects they were made for, as PropertyClass::bind does, not index a live selection); a
/// structural entry also moves the stored element expansion back (or forward again) while the grid
/// still shows the set the entry was made on. Then, when the grid still exists and shows the property's
/// row, it refreshes it (rebuilds the array's rows for a structural entry; errors show in the
/// rows). Entries work after the grid is gone. A setter or restore that throws there does not stop
/// the others: every object is written, the grid refreshed, then the first error propagates out of
/// UndoStack::undo()/redo(), whose index stays unchanged. When the stack moves through its history
/// (undo, redo, clear: UndoStack::historyRevision() changes) while an edit is open, the edit ends
/// without restoring and without an entry (endEdit(edit, false), whose errors are swallowed, then
/// editEnded(edit, false)), the rest of that gesture is ignored, and the rows refresh: the history
/// wins. Pushes, merges, macros and limit drops (the grid's or the host's, from a hook or
/// elsewhere) leave an open edit alone. A destroyed stack is dropped (undoStack() answers null).
///
/// Host code (getters, setters, children(), the edit hooks, editor factories, acceptDrop) may
/// throw, re-enter the grid or remove it: the grid stays consistent, an open edit ends exactly
/// once, and nothing runs after the grid was removed. editBegun and editEnded are emitted from handlers and from
/// public calls that end an edit (setProperties, rebuild).
class PropertyGrid : public Widget {
public:
    static constexpr float kIndent = 12, kDividerZone = 3, kMinNameWidth = 60;
    static constexpr int kMaxDepth = 32;
    /// Array elements shown per page.
    static constexpr std::size_t kArrayPage = 100;

    PropertyGrid();
    ~PropertyGrid() override;

    /// The objects and properties the grid shows (see Rows in the class description). Setting
    /// them commits an open edit first.
    ///@{
    PropertyGrid& setProperties(PropertySet set);
    const PropertySet& properties() const;
    ///@}
    /// Re-reads every shown row's values.
    void refresh();
    /// Commits an open edit, re-reads children and rebuilds the rows (reusing what it can).
    void rebuild();
    /// Seconds between automatic refreshes (0, the default: none). Non-finite or negative: 0.
    PropertyGrid& setRefreshInterval(double seconds);
    /// A read-only grid disables its editors and refuses structural edits (default false).
    ///@{
    PropertyGrid& setReadOnly(bool on);
    bool readOnly() const { return readOnly_; }
    ///@}
    /// The stack committed edits are pushed to (null: none). It may be destroyed first.
    PropertyGrid& setUndoStack(UndoStack* stack);
    UndoStack* undoStack() const { return undoStack_; }
    /// Clamped to [0.15, 0.85]; emits nothing.
    PropertyGrid& setNameFraction(float f);
    float nameFraction() const { return nameFraction_; }
    /// Whether properties are listed under category headers (default true); false lists them
    /// flat, in declaration order.
    ///@{
    PropertyGrid& setCategoriesShown(bool on);
    bool categoriesShown() const { return categoriesShown_; }
    ///@}
    /// Shows or hides the search field (default shown).
    PropertyGrid& setSearchVisible(bool on);
    /// Sets the filter (and the search field's text).
    PropertyGrid& setFilterText(std::string text);
    const std::string& filterText() const { return filter_; }

    /// The built, shown row of `path` (property ids from the top level down, as a vector or a
    /// braced list: rowFor({"light", "color"})), else null.
    PropertyRow* rowFor(std::span<const std::string> path) const;
    PropertyRow* rowFor(std::initializer_list<std::string> path) const {
        return rowFor(std::span<const std::string>(path.begin(), path.size()));
    }
    /// The shown header of the category `name`, else null.
    PropertyCategory* category(std::string_view name) const;
    /// Whether an edit is open.
    bool editing() const { return openEdit_ != nullptr; }

    /// Structural edits of the array whose row is built at arrayPath (one edit on every object; see
    /// above): a default element inserted at `index` (index == size appends), the element at
    /// `index` removed, the element at `from` moved to end at `to` (PropertyArray::move). False,
    /// changing nothing, when the grid shows no such Array row, the operation is not offered, the
    /// objects' sizes differ, an index is out of range (or from == to), a structural edit is
    /// running, or the grid, the array or the set is read-only; true once the operation ran.
    bool insertElement(std::span<const std::string> arrayPath, std::size_t index);
    bool removeElement(std::span<const std::string> arrayPath, std::size_t index);
    bool moveElement(std::span<const std::string> arrayPath, std::size_t from, std::size_t to);
    /// The same with the path as a braced list ({"tags"}).
    bool insertElement(std::initializer_list<std::string> arrayPath, std::size_t index) {
        return insertElement(std::span<const std::string>(arrayPath.begin(), arrayPath.size()), index);
    }
    bool removeElement(std::initializer_list<std::string> arrayPath, std::size_t index) {
        return removeElement(std::span<const std::string>(arrayPath.begin(), arrayPath.size()), index);
    }
    bool moveElement(std::initializer_list<std::string> arrayPath, std::size_t from, std::size_t to) {
        return moveElement(std::span<const std::string>(arrayPath.begin(), arrayPath.size()), from, to);
    }

    /// Adds the editor `key`, or replaces the built-in one; an empty factory.create removes a
    /// custom key and restores a built-in one. Existing rows keep their editor until the rows are
    /// laid out again (rebuild(), setProperties, an expansion or filter change).
    PropertyGrid& setEditor(std::string key, PropertyEditorFactory factory);
    /// Whether `key` has an editor (a built-in or a custom one).
    bool hasEditor(std::string_view key) const;
    /// The file system the "path" editors browse (null, the default: their button is hidden).
    PropertyGrid& setFileSystem(std::shared_ptr<FileSystem> fs);
    const std::shared_ptr<FileSystem>& fileSystem() const { return fs_; }
    /// The area that scrolls the rows; not after the app removed it.
    ScrollArea& scrollArea() { return *area_; }

    /// Connects fn to editBegun.
    PropertyGrid& onEditBegun(std::function<void(const PropertyEdit&)> fn) {
        editBegun.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to editEnded.
    PropertyGrid& onEditEnded(std::function<void(const PropertyEdit&, bool)> fn) {
        editEnded.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to nameFractionChanged.
    PropertyGrid& onNameFractionChanged(std::function<void(float)> fn) {
        nameFractionChanged.connect(std::move(fn));
        return *this;
    }
    /// Widget::setTooltip, returning this type for fluent chains.
    PropertyGrid& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    PropertyGrid& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    PropertyGrid& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }

    Size measure(Size available) override;
    void arrange(Rect r) override;
    std::string_view typeName() const override { return "PropertyGrid"; }
    Role role() const override { return Role::PropertyGrid; }

    /// An edit began (after the set's beginEdit).
    Signal<const PropertyEdit&> editBegun;
    /// An edit ended: committed, or cancelled with the values restored (after the set's endEdit).
    Signal<const PropertyEdit&, bool> editEnded;
    /// The user dragged (or double clicked) the name column's edge.
    Signal<float> nameFractionChanged;

protected:
    void afterLayout() override;
    void windowChanged(Window* old) override;
    void stringsChanged() override;
    /// The names here are the English of Context::strings.
    /// Accessibility: a Group named label(), else "Properties"; its scrolling area is named
    /// "Properties" too, and each row's editor is named after the row (a vector's fields after
    /// the row and their component labels) unless the editor names itself.
    void describeAccessibility(AccessInfo& out) const override;

private:
    friend class PropertyEditorContext;
    friend class PropertyRow;
    friend class PropertyCategory;
    /// @cond WB_INTERNAL
    friend class detail::PropertyUndoCommand;
    friend class detail::PropertyEditorAccess;
    /// @endcond

    static constexpr float kDefaultNameFraction = 0.4f;
    static constexpr std::size_t kSearchNodeLimit = 4096;
    using Path = std::vector<std::string>;
    struct Node;

    /// A dispatch scope's view of whether user code removed the grid or replaced the set.
    /// Static: in no window the grid may be gone already, and no member may be called on it.
    static bool lost(const PropertyGrid* grid, const std::shared_ptr<bool>& alive);
    /// The name column's width for rows `width` wide.
    float nameWidth(float width) const;
    /// Drag of the divider: the new fraction (clamped); emits nameFractionChanged on a change.
    void dragNameFraction(float f);
    /// The factory for an editor key (null: none).
    std::shared_ptr<const PropertyEditorFactory> factoryFor(const std::string& key) const;
    /// The factory a row of d uses: d.editorFactory (with a create), else its key's.
    std::shared_ptr<const PropertyEditorFactory> factoryOf(const PropertyDesc& d) const;
    /// Shows the context's refusal in its row (when the row is shown), or ends showing it (no
    /// user code).
    void showRefusal(PropertyEditorContext& c);
    void showRefusal(PropertyRow& row);
    /// Escape on a row with a refusal: ends it and shows the values again. False when the grid
    /// went away.
    bool revertRefusal(PropertyRow& row);
    static std::string editorKeyOf(const PropertyDesc& d);
    std::string labelOf(const PropertyDesc& d) const;
    bool matches(const PropertyDesc& d) const;

    void invalidateRows();
    /// Rebuilds the shown rows from the set, the expansion and the filter, reusing every row whose
    /// path, type and editor key are unchanged (refreshReused: refreshing them too; rereadKids:
    /// reading the children of expanded objects again). False when user code removed the grid or
    /// reconciled again meanwhile.
    bool reconcile(bool rereadKids, bool refreshReused);
    /// Appends the node of `desc` (under `parent`, at `depth`) and those of its shown children.
    /// Under a filter, nothing when neither it nor a descendant matches; returns whether it
    /// appended anything.
    bool collect(const std::shared_ptr<const PropertyDesc>& desc, const Path& parent, std::size_t depth,
                 bool rereadKids, std::vector<Node>& out, std::uint64_t gen);
    /// The row's editor (or note), from `factory` (null: its key's current factory; user code).
    /// Answers the factory's exception.
    std::exception_ptr buildEditor(PropertyRow& row, std::shared_ptr<const PropertyEditorFactory> factory = nullptr);
    /// Reads the row's values into its context. False when the grid went away.
    bool readValues(PropertyRow& row);
    /// Shows the context's values in the row's editor, or its error. False when the grid went away.
    bool showValues(PropertyRow& row);
    /// readValues then showValues, unless the row's edit is open. False when the grid went away.
    bool refreshRow(PropertyRow& row);
    /// Every shown row (refresh() without its scope). False when the grid went away.
    bool refreshAll();
    /// Commits the open edit. False when the grid went away.
    bool commitOpenEdit();
    /// Runs the text commits owed by blurs (every row's but `except`'s). False when the grid went away.
    bool flushOwedCommits(const PropertyEditorContext* except);
    /// Ends an edit whose row is being destroyed (see PropertyEditorContext).
    void endEditAtTeardown(PropertyEditorContext& c);
    /// Drops a row from the bookkeeping and removes it.
    void dropRow(PropertyRow& row);
    void setRowExpanded(const Path& path, bool on);
    void setCategoryExpanded(const std::string& name, bool on);
    bool categoryExpanded(const std::string& name) const;
    void armTimer();
    /// Creates the row menu in the window's overlay (once).
    void ensureMenu();
    void fillMenu(Widget& target);
    /// The row's items (Copy, Paste, Reset to Default, the array items) appended to `m`. With
    /// valueLabels, Copy and Paste read "Copy Value" and "Paste Value". `before` (may be empty)
    /// runs first in every item's action (a "text" editor commits its typed text there).
    void fillRowItems(Menu& m, PropertyRow& row, bool valueLabels,
                      const std::function<void()>& before);
    /// The row `w` is in, or null.
    PropertyRow* rowOf(Widget* w) const;

    // Undo (property_edit.cpp).
    struct Structural;  ///< below (Arrays)
    /// Counts the grid's own commits and pushes, during which stack changes are not history moves.
    struct HistoryQuiet;
    /// Pushes c to the undo stack (none: dropped).
    void pushUndo(std::unique_ptr<UndoCommand> c);
    /// Pushes a value edit's entry.
    void pushValueUndo(const PropertyEdit& edit, std::shared_ptr<const PropertyDesc> desc,
                       std::vector<PropertyValue> before, std::vector<PropertyValue> after);
    /// The stack changed: ends an open edit when its history moved.
    void historyChanged();
    /// An entry is about to write values: ends an open edit (the history wins).
    void endEditForHistory();
    /// An entry wrote the values of `path`: refreshes when its row is shown. For a structural
    /// entry, `op` is the operation the entry's write performed (the rows are rebuilt; the stored
    /// expansion moves first when `remap`: the grid still shows the set the entry was made on).
    void refreshForHistory(const Path& path, const Structural* op, bool remap) noexcept;

    // Arrays (property_arrays.cpp).
    /// The structural operations a structural edit runs.
    struct Structural {
        PropertyEdit::Kind kind;
        bool append = false;  ///< insert at each object's own end (the "+" button)
        std::size_t index = 0;
        std::size_t to = 0;
    };
    bool structuralEdit(const Path& arrayPath, Structural op);
    /// Moves the stored expansion and paging of the array's elements as `op` moves the elements
    /// (an append, or its inverse, moves none).
    void remapStructural(const Path& arrayPath, const Structural& op);
    /// The operation that reverts op (an insert's is a remove at the same index, a move's the move
    /// back).
    static Structural inverse(const Structural& op);
    /// Whether the user may change the structure of the array of `row` (its row).
    bool structureEditable(const PropertyRow& row) const;
    /// collect() for an Array node at out[mark]: its sizes, elements and footer. False when user
    /// code removed the grid or reconciled again meanwhile.
    bool collectArray(const std::shared_ptr<const PropertyDesc>& desc, const Path& path, std::size_t depth,
                      bool rereadKids, std::vector<Node>& out, std::size_t mark, std::uint64_t gen, bool& kidMatch);
    /// Reads an Array row's sizes into it (and its context's error and mixed state). False when the
    /// grid went away.
    bool readSizes(PropertyRow& row);
    /// Builds the "N elements" bar of an Array row (no user code).
    void buildArrayBar(PropertyRow& row);
    /// Shows an Array row's count from its sizes (no user code).
    void showArrayCount(PropertyRow& row);
    /// Shows the row's read error, or its children's: true when one shows (no user code).
    bool showError(PropertyRow& row);
    /// The library's own texts in the grid, its rows and footers, from Context::strings (no user
    /// code).
    void refreshTexts();
    /// refreshTexts, then the filter's matches again (user code), as the elements' labels are among
    /// those texts; not while an edit or typed text is pending.
    void followStrings();
    bool entryPending() const;
    /// Drops a destroyed row or header from the maps.
    void forget(const PropertyRow& row);
    void forget(const PropertyCategory& c);
    void refreshRowTexts(PropertyRow& row);
    void refreshFooterText(const Path& path);
    /// Rebuilds the element rows of the shown arrays whose sizes changed since they were built.
    /// False when the grid went away.
    bool rebuildResizedArrays();
    /// The insertion line of an element drag: asked for by the row at `target`, painted by the row
    /// at `row` (above it or below it).
    struct InsertLine {
        Path target;
        Path row;
        bool above;
    };
    void showInsertLine(const PropertyRow& target, bool above);
    void clearInsertLine(const PropertyRow& target);
    /// Forgets which arrays' sizes the running refresh or build read.
    void clearFreshSizes();
    /// Marks the children read under `path` (itself included) to be read again.
    void invalidateBranch(const Path& path);
    /// Moves the expansion and paging stored under the array `path`'s elements: index k goes to
    /// map(k), or is dropped for nullopt.
    void remapElements(const Path& path, const std::function<std::optional<std::size_t>(std::size_t)>& map);
    /// "Show 100 more" below the array `path`.
    void showMoreElements(const Path& path);
    /// The row menu's array items for `row` appended to `m` (`before` as in fillRowItems).
    void fillArrayMenu(Menu& m, PropertyRow& row, const std::function<void()>& before);
    /// The footer widget of a Node (a note or the "Show 100 more" button).
    Widget& makeFooter(const Node& n, std::size_t index);

    std::shared_ptr<const PropertySet> set_;
    std::map<std::string, std::shared_ptr<const PropertyEditorFactory>, std::less<>> editors_;
    std::shared_ptr<FileSystem> fs_;
    detail::PartPtr<TextField> search_;
    detail::PartPtr<ScrollArea> area_;
    std::shared_ptr<const Strings> textsFrom_;  ///< the strings the shown texts were made from
    std::map<Path, PropertyRow*> rows_;
    std::map<std::string, PropertyCategory*, std::less<>> categories_;
    std::set<Path> expanded_;
    std::set<std::string, std::less<>> collapsed_;
    std::string filter_;
    float nameFraction_ = kDefaultNameFraction;
    bool readOnly_ = false;
    bool categoriesShown_ = true;
    double refreshInterval_ = 0;
    TimerId timer_{};
    Menu* menu_ = nullptr;
    ScopedConnection menuGone_, menuOpen_;
    PropertyEditorContext* openEdit_ = nullptr;
    std::uint64_t generation_ = 0;  ///< incremented by every reconcile
    /// Search: the nodes the running reconcile visited, and the children read this filter session.
    struct KidsRead {
        std::shared_ptr<const std::vector<PropertyDesc>> kids;
        std::vector<std::size_t> sizes;
        std::vector<std::shared_ptr<detail::PropertyElementDesc>> elems;
        std::optional<detail::PropertyError> error;
    };
    std::size_t searchVisited_ = 0;
    std::map<Path, KidsRead> filterKids_;
    /// Arrays: the pages shown per array path (absent: 1), the footers shown, and whether a
    /// structural edit runs.
    std::map<Path, std::size_t> arrayPages_;
    struct FooterWidget {
        Widget* widget;
        int kind;
        ScopedConnection gone;
    };
    std::map<Path, FooterWidget> footers_;
    bool structuralOpen_ = false;
    std::optional<InsertLine> insertLine_;
    /// Removal was asked from a hook of the open edit (its teardown runs no further hook).
    bool removedByHook_ = false;
    /// endEdit runs from a teardown: public calls do nothing.
    bool inTeardownHook_ = false;
    /// Undo: the stack, its connections, its historyRevision() as last seen, and HistoryQuiet's
    /// depth.
    UndoStack* undoStack_ = nullptr;
    ScopedConnection undoChanged_, undoGone_;
    std::uint64_t undoRevision_ = 0;
    int undoQuiet_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

/// @}

}  // namespace wb
