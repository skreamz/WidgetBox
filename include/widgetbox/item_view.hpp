#pragma once

#include <array>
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

#include "widgetbox/command.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/font.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

/// @addtogroup editor
/// @{

class ItemView;
class TextField;

/// @cond WB_INTERNAL
namespace detail {
class ItemEditor;
class PopupWait;
struct ItemHeights;
}  // namespace detail
/// @endcond

/// One materialised row of an ItemView: a pooled widget the view binds to a row and rebinds as
/// it scrolls. Only the view creates them. typeName is the view's row type ("ListRow",
/// "TreeRow"), Role::ViewItem, part "branch" (the tree's expander). Not focusable; hit-test
/// visible, so it takes hover and clicks bubble from it to the view.
///
/// Without a delegate's content it paints its background, then in its content box (after the
/// view's leading inset, the tree indent) the icon (kIconSize square, tinted with
/// style().foreground when monochrome) and the elided text (a Tile item, itemLayout(): the icon
/// fitted in the top square of its content box and the text centred below). With content (ItemDelegate::create)
/// it paints only its background and places the content in that box with arrangeCached. With
/// cells (setCells: a table row's columns) it paints each text cell in its own box and places
/// each cell widget there with arrangeCached, instead of the text and icon. All of this starts at
/// the left, or in a right-to-left layout at the right, the padding's `left` there too. The
/// view's current row draws its focus ring (style().focusRing, or its focusRingSkin) while the
/// view has focus and its window shows focus (Window::focusVisible). The expander is part
/// "branch"'s mark when it has one.
///
/// The view sets the index, key, depth, the Checked state (selected rows), Widget::setEnabled when the
/// model disables or enables the row (ItemView, "Disabled rows"), and the tag
/// ("inactive" while rowsActive() is false: by default, while the view has no focus within it):
/// the view owns the row's tag, so a tag a delegate or host sets on a ViewItem is overwritten at
/// the next focus change. Its measure is the content's plus the
/// padding and inset ({0, 0} without content): a view sizes its rows itself.
class ViewItem : public Widget {
public:
    /// Only ItemView can make one, so only ItemView can build items.
    class Passkey {
        Passkey() = default;
        friend class ItemView;
    };
    ViewItem(Passkey, std::string_view type);
    ~ViewItem() override;

    /// The row this item shows (Widget::npos while parked).
    std::size_t index() const { return index_; }
    ItemKey key() const { return key_; }
    /// Whether the row this item shows is selected.
    bool isSelected() const { return state().has(WidgetState::Checked); }
    bool isCurrent() const { return current_; }
    /// The nesting depth (0 outside a tree).
    std::size_t depth() const { return depth_; }
    /// A tree row's expander, set by the view: Leaf (no children, no arrow), Collapsed or Expanded. Drawn
    /// with the "branch" part's foreground at the view's branch rect (ItemView::branchRect).
    enum class Branch { Leaf, Collapsed, Expanded };
    Branch branch() const { return branch_; }
    /// How the item lays out its text and icon, set by the view: Row (the icon, then the text, from
    /// the side where the layout starts) or Tile (a grid's cell: the icon fitted, keeping its
    /// aspect, in the top square of the content box, as wide as the cell less its padding, and the
    /// text centred below it on one elided line).
    enum class Layout { Row, Tile };
    Layout itemLayout() const { return itemLayout_; }

    /// Filled by the view from its model before the delegate's bind. They repaint; they do not
    /// lay out (the row's size is the view's).
    ///@{
    ViewItem& setText(std::string text);
    const std::string& text() const { return text_; }
    ViewItem& setIcon(std::optional<Icon> icon);
    const std::optional<Icon>& icon() const { return icon_; }
    ///@}
    /// The direction its text, or its cells' text, reads in, as Label::setTextDirection. A view that shows code
    /// or paths sets LeftToRight as it binds the item. Each binding starts from Auto, the default, so a reused
    /// row keeps nothing of the one it showed before. It repaints when the direction changes.
    ViewItem& setTextDirection(TextDirection d);
    /// The direction set by setTextDirection.
    TextDirection textDirection() const { return direction_; }
    /// The delegate's widget (null without a delegate).
    Widget* content() const { return content_; }

    /// One column of a row with cells (a table's). `x` counts from the row's left edge, or in a
    /// right-to-left layout from its right edge to the cell's right edge, and `w` is the cell's
    /// width, in layout units; the cell's box is the row's height. A text cell shows its icon
    /// and its text, elided and aligned by `align` inside the box less the row's padding, clipped to
    /// the box. A cell with a widget (a child of the row, made by a column's delegate) shows only
    /// the widget, arranged in that inner box; a widget destroyed by user code leaves the cell empty.
    struct Cell {
        std::string text;
        std::optional<Icon> icon;
        float x = 0, w = 0;
        Align align = Align::Start;
        Widget* widget = nullptr;
    };
    /// Replaces the cells (empty: none). A row with cells paints them instead of text() and
    /// icon(). A row delegate's content() takes precedence: with it the cells are neither
    /// painted nor their widgets arranged. Repaints; widgets whose cells moved are arranged in
    /// their new boxes at once (no layout pass).
    ViewItem& setCells(std::vector<Cell> cells);
    std::span<const Cell> cells() const { return cells_; }

    std::string_view typeName() const override { return type_; }
    Role role() const override { return Role::ViewItem; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    void paint(Painter& p) override;
    Rect inkBounds() const override;

protected:
    void paintContent(Painter& p) override;
    std::span<const std::string_view> styleParts() const override;
    /// Focus leaving a row that kept its old content for focus (stale, or out of range) asks
    /// the view to bind or park it.
    void focusWithinChanged(bool inside) override;

private:
    friend class ItemView;
    /// setCells that leaves the cells it replaced in `cells`, so that a binding reuses their strings.
    void swapCells(std::vector<Cell>& cells);
    /// The current row's ring: current, the view focused, focus visible, a visible ring style.
    bool ringShows() const;
    /// r, worked out left to right inside the row rect `row`, where it stands in the row's layout. All
    /// that the row draws or places, and all that hits a part of it, goes through here, but for cells.
    Rect placed(Rect row, Rect r) const;
    /// The content box after the view's leading inset, and the same before it is reflected.
    Rect innerBox(Rect r) const;
    Rect innerFromLeft(Rect r) const;
    /// A tile's content box.
    Rect tileBox(Rect r) const;
    /// Whether the cells go from the right: as in the view, whose columns they are, also in a row with a
    /// direction of its own.
    bool cellsFromRight() const;
    /// Cell i's box in window units for the row rect r, and that box less the padding.
    Rect cellBox(Rect r, const Cell& c) const;
    Rect cellInner(Rect r, const Cell& c) const;
    /// Arranges the cells' widgets for the row rect r.
    void arrangeCells(Rect r);
    /// Where the text goes for the row rect r: after the icon (Row), below the square (Tile).
    Rect textBox(Rect r) const;
    /// Paints the icon and text as a tile (Layout::Tile).
    void paintTile(Painter& p);
    /// ItemView::tooltipAt: the elided text under p (window units) and its box, as painted.
    std::optional<TooltipSpot> elidedTextAt(Vec2 p) const;
    /// The row's height that fits its delegate's content (its tallest cell widget), for a row
    /// `rowWidth` wide; none without one that shows. User code: the content's measure.
    std::optional<float> contentHeight(float rowWidth);
    /// Whether `text` on one line is wider than `width` (paintText elides it then); memoised.
    bool textElided(std::size_t cell, const std::string& text, float width) const;

    std::string type_;
    ItemView* view_ = nullptr;  ///< cleared by ~ItemView (the items outlive it on that path)
    std::size_t index_ = npos;
    ItemKey key_ = 0;
    std::size_t depth_ = 0;
    Branch branch_ = Branch::Leaf;
    Layout itemLayout_ = Layout::Row;
    TextDirection direction_ = TextDirection::Auto;
    bool binding_ = false;  ///< ItemView::bindOne repaints for a changed direction
    bool current_ = false;
    bool fromRight_ = false;  ///< laid out from right to left by the last arrange
    bool stale_ = false;  ///< bound, but its row changed: bind again
    bool off_ = false;    ///< its row is disabled, as the model answered last
    bool askEnabled_ = false;  ///< the row changed: that answer is asked for again
    bool keyDropped_ = false;  ///< shiftKeys dropped key_: the next itemsReordered parks a pinned item
    std::string text_;
    std::optional<Icon> icon_;
    Widget* content_ = nullptr;
    ScopedConnection contentGone_;
    std::vector<Cell> cells_;
    std::vector<ScopedConnection> cellGone_;  ///< clears a cell's widget when user code destroys it
    /// elidedTextAt's last measurement (pointer Moves inside one cell ask again and again): kept
    /// while the cell, text, width, font and the window's layoutEpoch() are the same.
    struct ElideMemo {
        std::size_t cell = npos;  ///< the cell's index, or npos for the row's text
        std::string text;
        float width = -1;
        float fontSize = 0;
        std::string family;
        std::uint64_t epoch = 0;
        bool elided = false;
        int weight = 400;
        bool italic = false;
        float letterSpacing = 0;
    };
    mutable std::optional<ElideMemo> elideMemo_;
};

/// Custom row content. `create` runs once per pooled item, adds the content to it
/// (item.add<T>(...)) and returns it; `bind` runs on every bind, after the item's text() and
/// icon() were filled from the model. Both are user code, run from the view's afterLayout() or
/// event handlers, never from a layout pass. The item's tag belongs to the view (see ViewItem):
/// tag the content, not the item.
///
/// Right to left the content gets the reflected box, past the padding and the indent at the right. A
/// layout (a Row, a Column) or another widget of the library mirrors its own inside. A widget of the
/// app's that paints or hit-tests parts itself works each part's rectangle out as for left to right
/// and passes it once through Widget::mirrored(Rect), which leaves it alone left to right; one that
/// does not is placed right and looks as it does left to right.
struct ItemDelegate {
    std::function<Widget&(ViewItem& item)> create;
    std::function<void(ViewItem& item, Widget& content)> bind;
};

/// Where a view's rows have their heights from (ListView, TreeView and TableView: setRowSizing).
enum class RowSizing : std::uint8_t {
    Uniform,   ///< rowHeight(), or the app's answers (setRowHeights)
    Measured,  ///< each row's delegate content is measured (see ItemView, "Measured rows")
};

/// The base of the virtualized data views (ListView, TreeView, TableBody, GridView): a
/// ScrollArea whose rows are pooled ViewItem widgets. Only the rows in the viewport plus
/// kOverscan on each side are materialised; scrolling rebinds them to other rows. All rows have
/// one height (rowHeight()), unless the app gives each row its own (ListView, TreeView and
/// TableView: setRowHeights, see "Rows of different heights"), the view measures them
/// (setRowSizing, see "Measured rows") or a subclass places its items otherwise (itemBox: a grid).
///
/// Binding (user code: the model and the delegate) never runs in measure or arrange. arrange
/// places the items already bound to rows in range at their itemBox, puts the others outside
/// the viewport, and when a row in range has no item (or a stale one) asks for afterLayout().
/// afterLayout() emits ScrollArea's scrolled first, then binds the missing rows (reusing items
/// that left the range, then parked ones, then creating items), parks the unused items, and
/// places the bound ones at once, so they show in the same update. A row that becomes visible
/// on a scroll (wheel, keys, fling, setScrollOffset) or a resize shows in that update.
///
/// Pool rules: a parked item is hidden (so Tab, spatial navigation and hit-testing never reach
/// its content) and arranged 1 unit above the viewport; parking and unparking happen only in
/// afterLayout() or handlers. An item whose subtree holds the window's focus or a pointer
/// capture keeps its row while it does (placed outside the viewport while that row is out of
/// range), and stays with that row's data through a move or a reorder: it takes the row's new
/// index with its content untouched, or is parked when the row is gone. Parked items beyond
/// twice the rows needed are removed.
///
/// Delegate content (and any widgets rows hold: itemsHoldWidgets) follows row order among the
/// view's children (bound rows by index, then the parked items), so Tab walks a delegate's
/// fields row by row.
///
/// Precision: rows are placed at index * rowHeight() in float layout units, exact for the 100000
/// rows the views are built for; past about 4 x 10^5 rows of 20 units (2^23 units) positions
/// lose sub-unit precision (very large row counts are out of scope). Rows of different heights
/// are summed in double and placed relative to the view, but the scroll offset is a float, so the
/// same limit holds for how finely such a list scrolls.
///
/// Rows of different heights (setRowHeights of ListView, TreeView and TableView; off by default).
/// The app's function gives the height of a row, in layout units, for its key.
/// - It is asked once for every row, after the next layout and before that update paints, and the
///   answers are remembered. It is asked again for rows whose data changed (rowsChanged,
///   itemChanged), for rows that are new, and for all of them after a model reset, a model signal
///   the view missed, refreshRowHeights and another setRowHeights. A removal, a move, a sort and a
///   tree's collapse and expansion ask for no row whose height is known: heights stay with their
///   rows. (A tree forgets those of collapsed items when items were removed and the model does not
///   answer TreeModel::hasItem.) Until a new row's height is known it has rowHeight(), and a
///   changed row the one it had.
/// - An answer that is not finite, not positive or above 1,000,000 counts as rowHeight(), and
///   follows it.
/// - The first visible row stays where it is when the rows above it change (their heights,
///   inserts, removals, moves): the offset moves with them in the same update, without an
///   animation, and scrolled is emitted. itemRect, indexAt and clicks go by the new places as soon
///   as the model has changed. When that row is removed, a row inserted in its place before the
///   next layout takes over (a block that is removed and inserted again row for row; in a sorted
///   table, a new row that the sort puts there), else the next row starts the view. When it is
///   moved, or a sorted table's change moves it among the other rows, the next visible row that
///   kept its order stays in place. When there is no such row (the model was cleared and filled
///   again) the offset stays. A view at the top (offset 0) stays there. A sort by the user or the
///   app, a reset and setScrollOffset keep the offset.
/// - PageDown goes to the last row that fits in the view wholly together with the current one, at
///   least one row on; PageUp does the same upwards. rowHeight() stays the uniform height, which
///   setVisibleRows counts in.
/// - scrollToIndex and setScrollOffset asked for before the heights are known are carried out
///   with the real ones.
/// - The function is user code, run from afterLayout() only: never in a layout, while the view is
///   behind its model, or in the middle of a change. It should only answer. If it changes the
///   model, its answer still goes to the row it was asked for (changes it makes to that row do not
///   ask again) and the others are asked for as they are then. If it removes the view or calls
///   setRowHeights, its answer is dropped and it is not called again. If it throws, that row
///   counts as rowHeight() until it changes, the exception comes out of Context::update(), and the
///   rows after it are asked for in the next update.
///
/// Measured rows (setRowSizing(RowSizing::Measured) of ListView, TreeView and TableView; off by
/// default). Each row is as high as its delegate's content, whose measure gets the row's inner
/// width and an unbounded height, plus the row's padding. A table row without a row delegate takes
/// its tallest delegate cell, each measured at its column's width; its text cells do not count.
/// - A row without delegate content, or with a height that is not finite, not positive or above
///   1,000,000, has rowHeight().
/// - Only bound rows are measured. A height is remembered, for the row wherever it moves, until its
///   data, its content, the width, the theme, the font or the scale changes. A row not measured
///   yet has an estimate, its last height or rowHeight(), so the content size and the scroll bar's
///   thumb change while the user scrolls to new rows. After a model reset the rows' old heights are
///   their estimates (by key, else by place), so a reset with the same data shows the same rows.
///   Other data keeps wrong ones for the rows not shown yet: the offset is kept, and the content
///   size is right once they were.
/// - Corrections move no row the user was looking at. The first of these that applies decides:
///   a pending scrollToIndex, which keeps its target until that row and those that show with it
///   are measured (a scroll by the user drops it); then the bottom, where a view stays that was at
///   the very bottom of content taller than itself (a scroll up ends that, and so do rows added
///   below); then the first visible row that already showed before the update, which stays. Rows
///   the model changes keep the view in place as described above.
/// - Heights settle within one Context::update(), which measures a limited number of times. What is
///   left then (content whose height never settles, rows so much lower than their estimate that
///   many more fit) waits for the next update, which is asked for.
/// - The content's measure is run from layouts, as for any widget. It should only measure. If it
///   throws, its row has rowHeight() until it changes.
/// - setRowHeights ends the measuring, and the measuring ends setRowHeights.
///
/// Model changes (the protected items* calls, made by a subclass's model handlers) keep books
/// and ask for a layout; rows rebind in the next afterLayout(). The view is a single focusable
/// widget (one Tab stop) whatever its rows hold. Item views are always focusable, so
/// ScrollArea::setKeyboardScroll has no effect on them (the view's keys move the current row
/// and reveal it).
///
/// Selection and the current row (SelectionMode, default Single). selection() holds keys; the
/// current row is one row (or none) that the keyboard moves, and the anchor is where a Shift
/// range starts (the last row a plain or Primary click, a plain key move or setCurrent made
/// current). Primary is Ctrl, or Cmd with Context::appleModifiers().
/// - Press focus: the press, tap and long-press paths below focus the view only when
///   focusOnPress() is true (the default); a view that returns false selects without taking
///   focus, so focus stays where it was (a ComboBox's list keeps it in the field).
/// - Mouse and pen: a Down on a row focuses the view and selects. Plain: that row only, except
///   that a plain Down on a row of a multi-row selection keeps the selection until the release
///   (then that row only). Primary toggles the row (Multi). Shift selects the range from the
///   anchor (Multi; with Primary it is added). In Single mode every click selects its row only;
///   in NoSelection mode clicks only move the current row. A secondary-button Down selects an
///   unselected row (that row only) and keeps a selection holding it; the context menu opens
///   after it (Widget::setContextMenu). A primary Down with clicks == 2 activates the row.
/// - Touch: a tap selects on its release, as a plain click; a pan (ScrollArea) selects nothing,
///   and neither does the tap that stops a fling. A tap whose Down had clicks == 2 activates.
/// - Keys, while the view itself has focus: Up/Down (and the D-pad) move the current row (from
///   no current row: the first), Home/End, PageUp/PageDown by max(1, floor(viewport / row
///   height) - 1) rows (rows of different heights: see below); plain moves select the row, Shift
///   extends from the anchor (Multi), Primary moves the current row only (Multi). Up/Down are
///   consumed whenever the view has rows. Space selects the current row, Primary+Space toggles it
///   (Multi), Primary+A selects every row (Multi). Enter and gamepad A emit activated for the
///   current row. The Menu key and Shift+F10 open the context menu at the current row's bottom-left
///   (bottom-right in a right-to-left layout, clamped into the viewport); with no current row the
///   view declines them (the window opens the menu below the view). Letters and digits without Ctrl,
///   Alt or Super are type-ahead: keys typed within kTypeAheadSeconds form a prefix and the next row
///   (wrapping) whose column-0 text starts with it, ASCII case-insensitively, becomes current and
///   selected; repeating one letter cycles through its matches (it reads the model's text per row:
///   O(rows) per key at worst). Every keyboard move reveals the current row. Other keys go to
///   ScrollArea.
/// - Model changes: list keys (keysShiftWithRows) shift with inserts and removes, as do the
///   current row and the anchor; removed keys leave the selection (stable keys: the removed rows'
///   keys a subclass passes). A removed current row moves to the row now at its index, else the
///   last row, and past disabled ones ("Disabled rows"); a tree's collapse moves it to the
///   collapsed item. A reset clears the selection and the current row. A reorder (itemsReordered: a
///   sort, a tree move) keeps the selection and finds the current row, the anchor and a pending
///   press again by their keys, so they stay on the same data; it emits currentChanged only when
///   the current key changed. Rows a list's model moves (ListModel::rowsMoved) keep all of these
///   too; their keys change with their places, so both signals can follow.
///
/// Signals, emitted from event handlers, the model's handlers or the setters (never from
/// layout): selectionChanged when selection() changed (a list's keys shifting by an insert,
/// remove or move included); currentChanged(current()) when current() changed or the current
/// row was removed, with std::nullopt when the current row goes away (a reset, the last row
/// removed, setModel(nullptr)); activated(key) on a double click, a double tap, Enter or
/// gamepad A.
///
/// Looks: selected rows have the Checked state; every row has the tag "inactive" while
/// rowsActive() is false (by default: focus is neither on the view nor inside it; "" otherwise);
/// the current row draws the focus ring while the view has focus and focus is visible.
///
/// Disabled rows (ListModel::enabled, TreeModel::enabled; StringListModel and TreeStore have
/// setEnabled): drawn with WidgetState::Disabled, a delegate's widgets with them, and told to screen
/// readers. Only the user is barred: app code may still select one or make it current, and one that is
/// selected or current when it is disabled stays so. An app's own command for the current row or the
/// selection (a Delete key) should ask itemEnabled first.
/// - When the current row is removed, the nearest enabled row past it becomes current, else the nearest
///   before it, else, with none enabled, the row that took its place. Closing a tree item over the
///   current row, or moving that row into a closed one, makes the closed item current, disabled or not.
/// - The user cannot select, toggle, activate, edit or drag one, nor drop onto it (between rows still
///   works). A click on one focuses the view and changes nothing else; a secondary press or a touch hold
///   opens the context menu as on the space below the rows, and leaves the current row as it was. From
///   the keyboard the menu opens at the current row, which may be a disabled one. Its tooltip shows, and
///   the wheel, a pan and a tree's branch arrow work on it.
/// - Keys that move the current row land on the nearest enabled row past the place they go to, else on
///   the nearest before it, else nowhere. Type-ahead passes over disabled rows. Space, Enter and gamepad
///   A do nothing on a disabled current row, and are used up.
/// - Shift ranges and Select All leave disabled rows out, also of selection()'s ranges. Select All with
///   no enabled row changes nothing. A drag of the selection leaves its disabled rows behind.
/// - A row disabled while it is pressed is not selected, activated or dragged by that press. The next
///   update cancels an edit open in it, and a running drag that carries it. A focus inside its delegate's
///   content goes to the view. An open context menu stays.
/// - The model is asked when a row is shown, when it says that the row changed (rowsChanged,
///   itemChanged), and when the user does something with one: for Select All, a Shift range (each key
///   that extends it) and a search past disabled rows once per row, never for scrolling over rows that
///   are shown already. When the current row is removed it is asked from within the model's signal
///   (rowsRemoved; childrenRemoved or childMoved), and has to answer for the rows as they are then.
///
/// Drag and drop (drag_drop.hpp; both off by default).
/// - Source (setDragEnabled): a mouse or pen primary press on a selected row (selected before
///   the press or by it; any row in NoSelection mode) that moves more than kDragThreshold, or a
///   touch press held kLongPressSeconds within kLongPressSlop and then moved past it (an
///   unselected row is selected first, as a click would; a quicker swipe pans), drags the
///   selected keys that have a row, in view order (in NoSelection mode the pressed row's). The
///   data holds kItemsFormat (DraggedItems{this, keys}) and kTextFormat (their column-0 texts,
///   one per line, itemText); the options' label is the first text plus " (+N)" for N more rows.
///   dragStarting(keys, data, options) runs before the drag starts (user code: it may add
///   formats, change the label, the allowed actions or set finished). If the rows change while
///   the texts are read or in dragStarting, or a handler turns dragging off or removes the view,
///   no drag starts and the press goes on as a plain press. The drag takes the pointer: the
///   view forgets the press itself (no Cancel reaches it: the row holds the capture), so the
///   release does not collapse the selection, a touch press is no tap, and a grid's marquee of
///   that pointer ends. A press on a tree's branch arrow never drags. A press on a row of a
///   drag-enabled view is the view's to drag: a drag-source ancestor does not take it (a touch
///   Down stays unconsumed, so an enclosing ScrollArea still pans a quick swipe).
///   While the drag runs the view keeps its DraggedItems keys on the same data: a list, grid or
///   table shifts them with rows inserted or removed before them and with moves (a removed row's
///   key leaves; a sort changes no key), a tree drops the keys of items removed from the model (not of
///   rows a collapse hides; an item removed while hidden under a collapsed parent is not
///   noticed), and a model reset cancels the drag. Targets see the keys as of their hook.
/// - Target (setDropEnabled): the view answers dragOver itself (its DropHandler is then not asked;
///   with drops disabled the DropHandler answers, and hears leave and drop only when its over
///   accepted). The position (dropIndicator) is read from the rows, by the pointer's height (a point
///   beside a row is on it): the top quarter of a row is Between, before it; the bottom quarter
///   Between, after it; the middle half OnItem when setDropOnItems(true) (default for TreeView and
///   GridView), else the upper and lower halves split between before and after; past the last row
///   Between at the end (index count()). A tree reports the parent and the child index (after an
///   expanded parent's row: its first child; past the last row: the end of the top level) and
///   refuses a drop of its own items (or those of another TreeView of the same model) into a dragged
///   item's subtree, itself included; a grid uses the left and right quarters (halves) of a cell,
///   and a place after the last cell is Between at the end; a table's index is a view index
///   (keyOfIndex maps it to a model row). The drop filter (user code) answers the action for the
///   event and position (Ignore refuses); the default accepts only this view's own items
///   (DragEvent::source is this view and the data holds DraggedItems naming it) as a Move, except
///   that a sorted table refuses its own items at Between positions (the sort would put them back).
///   An accepted position shows as the indicator (part "dropIndicator": a line borderWidth thick in
///   its skin or background between rows or cells, the item's outline in its border colour on an
///   item, over its skin when it has one),
///   drawn over the rows and cleared when the drag leaves, is cancelled or drops. When the rows
///   change or scroll under a drag at rest, it moves to where the drop would go now, or is hidden
///   when that place is refused (without asking the filter again). The drop reads the
///   position and the refusal again at the release (the rows may have changed since the last Move; a
///   place that is gone or refused now refuses the drop, without asking the filter again) and emits
///   dropped(event, position, action) from the drop hook; the host changes the model (with
///   StringListModel::moveRows or TreeStore::moveItems, which take the dragged keys and the
///   position's index and keep the selection and a tree's expansion).
/// - Animation triggers: rows (and the TableView cell widgets bound with them) play a theme's
///   on-appear only as part of their view appearing, never when the view creates, re-shows or
///   recycles one for another row (scrolling does not replay it); rows the view parks or removes
///   play no on-disappear.
///
/// Editing in place (setEditable; off by default). The user changes a row's text in a TextField
/// placed over it, one at a time. The model decides (ListModel::canEdit, TreeModel::canEdit) and
/// writes (commitEdit); StringListModel and TreeStore accept any text. A row with a delegate's
/// content is not edited this way.
/// - Starting: F2 on the current row (while the view itself has focus, and only when no binding
///   takes the key, so an app's Command on F2 wins), beginEdit() from code, and with
///   setEditOnDoubleClick(true) a double click or double tap, which then does not activate the row
///   (nor toggle a tree's); on a row that cannot be edited it does what it always does. The row is
///   revealed and becomes current, the text is selected, and editStarted follows. A disabled row
///   cannot be edited, by beginEdit either.
/// - Ending: Enter commits and Escape cancels; focus then returns to the view. Tab and Shift+Tab
///   commit and edit the next or previous editable row; after the last one the view has the focus.
///   Focus that goes elsewhere commits, after the next layout. Text left as it was ends the edit as
///   cancelled, without asking the model. editEnded(key, column, committed) follows once.
/// - A refusal (commitEdit returns a message) on Enter or Tab keeps the editor open, marks it invalid
///   (Widget::setInvalidReason), shows the message in a tooltip and emits UiFeedback::Error; the
///   next change of the text clears it. When focus went elsewhere, a refusal cancels the edit.
/// - Up, Down, PageUp and PageDown do nothing in the editor. While an input method composes, its
///   keys neither commit, cancel nor move on.
/// - While it is open the edit stays with its row's data: it scrolls with the row and follows
///   moves, sorts, and rows inserted or removed above it. A change of the row keeps what the user
///   typed. When the row leaves the view (removed, a collapsed parent) or the model is reset or
///   replaced, the edit is cancelled.
/// - An edit starts from the text the row shows, or from the model's editText where that differs.
/// - When commitEdit resets a TreeModel, Tab still goes on to the next item, whose key lasts. In a
///   list or table a reset may make every row another, so Tab ends there: emit rowsChanged.
/// - In a table the user edits one cell. F2 takes the first visible column of the current row that
///   can be edited, a double click the cell under the pointer. Tab goes to the row's next visible
///   editable cell, then to the rows after it. The cell is scrolled into view sideways too. The
///   edit stays with its column through moves, resizes and TableView::restoreLayoutState, and is
///   cancelled when the column is hidden or replaced. A column with a delegate is not edited.
/// - Assistive technology edits a row (a table's cell) with AccessAction::SetText: the text goes to
///   commitEdit with no editor and no edit signal. If that cell is open in the editor and the model
///   took the text, the open edit is cancelled. AccessAction::Edit opens the editor there instead,
///   as beginEdit does.
/// - commitEdit and the handlers may change the model or remove the view. While commitEdit runs,
///   beginEdit and commitEditor return false; start another edit from editEnded.
/// - A handler of a model signal (rows inserted, removed or moved, reset) that runs before the
///   view's own, such as one connected before setModel, or one of another view on the same model,
///   finds the view behind its model: its keys still name the old rows. Until the view has applied
///   the change, beginEdit returns false and changes nothing, and commitEditor returns false and
///   commits after the next layout, into the row the edit belongs to by then (it is cancelled when
///   that row is gone). From the view's own signals (selectionChanged, currentChanged) both work.
///   An update made meanwhile binds no rows (those shown keep their text), and typing to select,
///   dragging and activating a row (but for a tree, whose keys stay right) do nothing.
/// - A handler that throws may keep such a signal, or a list model's rowsChanged, from the view. The
///   view then lays out again and reads its rows from the model in the next update. (A tree is not
///   told of a missed itemChanged: that row keeps its text until it is bound again.)
/// - Focus in a popup anchored at the editor (a context menu) keeps the edit open; it commits when
///   the focus goes anywhere but back to the editor, whether the popup closes or stays open.
/// - In a dismissible Popup, Escape, Back and gamepad B first cancel the edit, then close the popup.
/// - The editor is a TextField with the tag "item-editor". Tab never stops at it separately.
/// - Screen readers read the editor as named by the row's text when the edit started (a table's
///   cell: its column's title, else the row's text); without one, by the view's accessible name,
///   else "Text". A name set from editStarted replaces it for that edit.
///
/// Subclassing: the protected interface is for the built-in views (ListView, TreeView, GridView
/// and TableBody). Subclassing ItemView is possible but not covered by the 1.0 compatibility
/// promise: its protected members may change in a minor release.
class ItemView : public ScrollArea {
public:
    static constexpr std::size_t kOverscan = 2;
    static constexpr float kIconSize = 16;
    static constexpr double kTypeAheadSeconds = 1.0;

    /// NoSelection clears the selection; Single keeps one key (the current row's when it is
    /// selected, else the first).
    ItemView& setSelectionMode(SelectionMode mode);
    SelectionMode selectionMode() const { return mode_; }
    const ItemSelection& selection() const { return selection_; }
    /// Replaces the selection (ignored in NoSelection mode; Single keeps its first key). Keys
    /// are not checked against the model.
    ItemView& setSelection(ItemSelection s);
    ItemView& clearSelection();
    bool isSelected(ItemKey key) const;
    /// The current row's key and index (none while there is no current row).
    std::optional<ItemKey> current() const;
    std::optional<std::size_t> currentIndex() const;
    /// Makes the row current and the anchor (no selection change, no scroll: see scrollToIndex).
    /// False when the key has no row.
    bool setCurrent(ItemKey key);

    /// Connects fn to selectionChanged.
    ItemView& onSelectionChanged(std::function<void()> fn) {
        selectionChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to currentChanged.
    ItemView& onCurrentChanged(std::function<void(std::optional<ItemKey>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to activated.
    ItemView& onActivated(std::function<void(ItemKey)> fn) {
        activated.connect(std::move(fn));
        return *this;
    }

    Signal<> selectionChanged;
    Signal<std::optional<ItemKey>> currentChanged;
    Signal<ItemKey> activated;

    /// Drag and drop (see above). setDropEnabled(false) clears a shown indicator.
    ///@{
    ItemView& setDragEnabled(bool on);
    bool dragEnabled() const { return dragEnabled_; }
    ItemView& setDropEnabled(bool on);
    bool dropEnabled() const { return dropEnabled_; }
    ItemView& setDropOnItems(bool on);
    bool dropOnItems() const { return dropOnItems_; }
    ///@}
    /// Null restores the default filter.
    ItemView& setDropFilter(std::function<DropAction(const DragEvent&, const DropPosition&)> filter);
    /// Where an accepted drag would drop now (none while no drag over this view is accepted).
    std::optional<DropPosition> dropIndicator() const;
    /// Connects fn to dragStarting.
    ItemView& onDragStarting(std::function<void(const std::vector<ItemKey>&, DragData&, DragOptions&)> fn) {
        dragStarting.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to dropped.
    ItemView& onDropped(std::function<void(const DragEvent&, const DropPosition&, DropAction)> fn) {
        dropped.connect(std::move(fn));
        return *this;
    }

    Signal<const std::vector<ItemKey>&, DragData&, DragOptions&> dragStarting;
    Signal<const DragEvent&, const DropPosition&, DropAction> dropped;

    /// Editing in place (see above). Whether the user and beginEdit may edit rows (default
    /// false); turning it off cancels an open edit. The editor has a name for screen readers (see
    /// above): give the view one too (setAccessibleName), for rows without text.
    ///@{
    ItemView& setEditable(bool on);
    bool editable() const { return editable_; }
    ///@}
    /// Whether a double click on an editable row edits it instead of activating it (default
    /// false). It needs setEditable(true) too.
    ///@{
    ItemView& setEditOnDoubleClick(bool on) {
        editOnDoubleClick_ = on;
        return *this;
    }
    bool editOnDoubleClick() const { return editOnDoubleClick_; }
    ///@}
    /// Opens the editor on a row's text and scrolls the row into view without animation. Lists,
    /// trees and grids edit `column` 0 only; a table's column is its display index. An edit already open is
    /// committed first; when the model refuses that, it stays open and nothing else happens. False
    /// when no edit was started: the view is not editable, not in a window or cannot take focus,
    /// the key has no row, the row has a delegate's content, the model says no, or the view is
    /// behind its model (see above).
    bool beginEdit(ItemKey key, std::size_t column = 0);
    /// Ends the open edit as Enter does. False when the model refused the text and the editor
    /// stays open, while commitEdit is running, and while the view is behind its model (the commit
    /// then follows after the next layout); true otherwise, also with no edit open.
    bool commitEditor();
    /// Ends the open edit as Escape does; nothing without one.
    void cancelEditor();
    /// Whether an edit is open.
    bool editing() const;

    /// An edit opened: the row's key, the column and the editor, which already has focus with all
    /// its text selected. Connect here to add a validator, a filter or a length limit, or to
    /// change the selection. The field lives as long as the edit: do not keep it.
    Signal<ItemKey, std::size_t, TextField&> editStarted;
    /// An edit ended: the row's key now (the last one it had when the row is gone), the column, and
    /// whether the model took the text. Once for each editStarted, unless the view goes first.
    Signal<ItemKey, std::size_t, bool> editEnded;

    ~ItemView() override;

    /// The rows, as of the model's last signal.
    std::size_t count() const { return count_; }
    /// The key of the row at a view index (none past count()). Runs no user code. Hosts map view
    /// indices to keys with it (a sorted table's drop index).
    std::optional<ItemKey> keyOfIndex(std::size_t index) const;
    /// Whether the user can use the row at a view index ("Disabled rows" above): asks the model (user
    /// code). False past count(). While the view is behind its model it answers as the row is shown,
    /// and true for a row that is not.
    bool itemEnabled(std::size_t index) const;
    /// A fixed row height (0, the default: derived from the row style). Non-finite or negative
    /// values count as 0.
    ItemView& setRowHeight(float h);
    /// The effective uniform row height: the fixed one, else the row style's font line height (at
    /// least kIconSize) plus its vertical padding. With setRowHeights, the height of a row whose
    /// own is not known or not usable.
    float rowHeight() const;
    /// The rows the view's natural height shows (0, the default: the content's measure, every
    /// row). With rows > 0 its measure is that many rows at the current row height (so it grows
    /// with the font scale), fractions included, whatever the row count, plus the room a
    /// scrollbar gutter keeps below them (a horizontally scrolling view's Stable or
    /// StableBothEdges gutter; Auto's when the content is wider). The rows are measured at the
    /// width less the room kept beside them, under Auto when the content has more rows than
    /// shown (the view will scroll), so a GridView's columns match its layout. A GridView's rows
    /// are rows of cells with the spacing between them and its padding (GridView), and a
    /// TableView's include its header (TableView::setVisibleRows). The measure is not capped at
    /// the available height. A layout can still give the view more or less room; with
    /// LayoutParams::minContent the rows are its minimum. Non-finite or negative values count
    /// as 0.
    ///@{
    ItemView& setVisibleRows(float rows);
    float visibleRows() const { return visibleRows_; }
    ///@}
    /// Replaces the delegate: the pooled items are removed and created again. When a row's
    /// content holds focus, the view takes it first (its focused and blurred handlers run).
    ItemView& setDelegate(ItemDelegate d);

    /// Window layout units at the current offset, as of the last layout.
    Rect itemRect(std::size_t index) const;
    /// The row under a window point inside the viewport, as of the last layout.
    std::optional<std::size_t> indexAt(Vec2 point) const;
    /// Reveals the row, placed by `align` (RevealAlign; Nearest is the least scroll), at the next
    /// layout that can: the request waits through layouts where the viewport is empty along an
    /// axis that scrolls or the row does not exist yet (index >= count()), so a reveal asked for
    /// before the window has a size, or before the model has the row, is carried out once it
    /// can be. A reorder before then (a sort) reveals the same row's data at its new index. A
    /// user scroll (wheel, keys, a pan, ScrollArea::autoScroll), setScrollOffset, a model reset
    /// and another scrollToIndex drop the request. Under ScrollArea::setSmoothScrolling the
    /// scroll animates (the keyboard's PageUp, PageDown, Home and End too; the arrows stay
    /// instant). With measured rows (RowSizing::Measured) the request lasts until the heights
    /// around the row are known. While the scroll animates or a measured request lasts, it follows
    /// the row through inserts, removals, moves and sorts; it ends, and its animation stops, when
    /// the row is removed or a reset leaves the model without the row's key.
    ItemView& scrollToIndex(std::size_t index, RevealAlign align = RevealAlign::Nearest);
    /// The item bound to that row, when it is materialised (else null).
    ViewItem* itemAt(std::size_t index) const;

    bool focusable() const override { return true; }
    Size measure(Size available) override;
    void arrange(Rect r) override;
    bool handleEvent(const Event& e) override;
    /// The full text of the materialised row under the point (a table row: of the text cell under
    /// it) when that text is drawn elided, anchored at the row (the cell) clipped to the
    /// viewport; nullopt where the text fits, for a row with a delegate's content and for a
    /// cell holding a widget.
    std::optional<TooltipSpot> tooltipAt(Vec2 point) const override;

protected:
    /// `itemType` is the typeName of the rows it makes (ViewItem), which theme rules match.
    explicit ItemView(std::string_view itemType);

    /// The app's Edit menu (Window::performEdit): SelectAll in SelectionMode::Multi, while there are
    /// rows, as Primary+A does. The view has no other edit action; a row's editor is a text field and
    /// answers for itself.
    ///@{
    bool performEditAction(EditAction action) override;
    bool canPerformEditAction(EditAction action) const override;
    ///@}
    /// A touch hold opening the context menu: the row under the point is selected as a secondary
    /// press selects it (focus first).
    void touchContextPress(Vec2 point) override;

    /// True when a model insert or remove at view index i shifts the keys at and after i (lists,
    /// grids, an unsorted table): itemsInserted and itemsRemoved shift the selection's keys and
    /// the recorded current, anchor and press keys with the rows. False (default): keys are
    /// stable ids, or move independently of the rows (a sorted table books them with shiftKeys).
    virtual bool keysShiftWithRows() const { return false; }
    /// True when rows a..b have the keys keyAt(a)..keyAt(b): a Shift range is one
    /// add(keyAt(a), keyAt(b)). False (default): each row's key is added (O(n log n)).
    virtual bool contiguousKeys() const { return false; }
    /// Whether rows hold widgets (a row delegate's content, a table's cell widgets): bound rows
    /// are then kept in row order among the children after each bind, so Tab walks them row by
    /// row. Default: a row delegate is set. Runs no user code.
    virtual bool itemsHoldWidgets() const { return static_cast<bool>(delegate_.create); }
    /// Whether a row delegate (setDelegate with a create) is set.
    bool hasItemDelegate() const { return static_cast<bool>(delegate_.create); }
    /// A subclass's keys, offered first (the view has focus, key-down): the tree's Left/Right.
    virtual bool handleItemKey(const KeyEvent& /*k*/) { return false; }
    /// A double click or double tap on a row. Default: emits activated(keyAt(index)).
    virtual void itemDoubleClicked(std::size_t index);
    /// Called on the selecting event (a primary-button mouse or pen Down on a row, a touch
    /// tap's release), after the view took focus (when focusOnPress()) and before the selection
    /// changes. True skips the selection and the double-click activation (a tree's branch
    /// arrow). Default false.
    /// For a disabled row it is called only for a press on the branch arrow, its answer unused.
    virtual bool handleItemPress(std::size_t /*index*/, const PointerEvent& /*e*/) { return false; }
    /// The row's column-0 text, for type-ahead (user code: the model). Default "".
    virtual std::string itemText(std::size_t /*index*/) { return {}; }
    /// itemText(index) assigned to `out`, for the accessibility description (every repaint while
    /// a screen reader is active): the built-in views read the model's textInto, keeping out's
    /// capacity. Default: out = itemText(index).
    virtual void itemTextInto(std::size_t index, std::string& out) { out = itemText(index); }
    /// Editing in place. `column` is the subclass's lasting name of a column, which an open edit
    /// keeps while columns move (editColumnId): by default the number beginEdit was given.
    ///@{
    /// The name of the column that beginEdit and the edit signals call `number`; none when it is
    /// not shown. Runs no user code. Default: the number.
    virtual std::optional<std::size_t> editColumnId(std::size_t number) const { return number; }
    /// The number of a column now, none when it is gone. Runs no user code. Default: the name.
    virtual std::optional<std::size_t> editColumnNumber(std::size_t column) const { return column; }
    /// Whether the cell may be edited (user code: the model). Asked for keys that have a row, never
    /// with a row delegate set; an accessibility description asks too. False for a disabled row (the
    /// built-in views ask the model's enabled first). Default false.
    virtual bool canEditItem(ItemKey key, std::size_t column) const;
    /// Gives the model the user's text: std::nullopt when it took it, else its message (user
    /// code). It must keep the model alive while it runs. Default: refuses.
    virtual std::optional<std::string> commitItemEdit(ItemKey key, std::size_t column, std::string text);
    /// The text an edit starts from (user code: the model). Default "". The built-in views give
    /// modelEditText, else the text shown.
    virtual std::string editText(ItemKey key, std::size_t column) const;
    /// The model's own text for an edit (ListModel::editText), none where the text shown is edited
    /// (user code). An accessibility description asks too, for cells that canEditItem. Default none.
    virtual std::optional<std::string> modelEditText(ItemKey key, std::size_t column) const;
    /// For a view whose keys are lasting ids: its model, null without one. Tab then goes on to the
    /// next item although commitEdit reset that model. Runs no user code. Default null: after a
    /// reset a key may name another row.
    virtual std::shared_ptr<const void> keysOutliveReset() const { return nullptr; }
    /// The editor's name for screen readers, asked when an edit starts with editText's answer in
    /// `text` (user code: the model). For a blank one the view uses its own name. Default: the
    /// row's text, which is `text` unless modelEditText gives another.
    virtual std::string editorName(ItemKey key, std::size_t column, const std::string& text);
    /// The box of the text the editor covers, in window layout units at the current offset. The
    /// view widens it by the editor's side padding, so the text stays where it was, and makes it
    /// tall enough for a line, within the row. Runs no user code (asked during layout). Default:
    /// the row's text, without its icon and indent (a tile's caption).
    virtual Rect editorBox(std::size_t index, std::size_t column) const;
    /// Where a column's cells are in a row: their x from the edge where the row starts (the left, or
    /// right to left the right) and their width. The editor stays inside, and an edit that starts
    /// scrolls the cell into view sideways too. None (the default): the whole row. Runs no user code
    /// (asked during layout).
    virtual std::optional<std::pair<float, float>> editorSpan(std::size_t /*column*/) const { return std::nullopt; }
    /// The cell Tab goes to from this one (Shift+Tab: backwards), none past the last. Asked before
    /// the commit; the view keeps the key on its row through it. Default: the next row, in view
    /// order, whose canEditItem(key, column) is true.
    virtual std::optional<std::pair<ItemKey, std::size_t>> nextEditable(ItemKey key, std::size_t column,
                                                                        bool backwards) const;
    /// The column F2 (no point) or a double click at a window point edits in row `index`; none
    /// when there is nothing to edit there. Default 0.
    virtual std::optional<std::size_t> editColumn(std::size_t index, std::optional<Vec2> point) const;
    /// The open edit's key and column, and its field (none and null without an edit).
    std::optional<std::pair<ItemKey, std::size_t>> editedCell() const;
    TextField* editorField() const;
    /// For a view whose columns change. Before columns go: remembers the open edit's column number
    /// for editEnded. After a change: an edit whose column is no longer shown is over (editing() is
    /// false); cancelEditor, or else the next layout, ends it. Neither runs user code.
    void noteEditColumn() noexcept;
    void checkEditColumn();
    /// Gives the model `text` for a cell without an editor (AccessAction::SetText), as the editor's
    /// one-line field would hold it (line breaks and tabs become spaces): false when the
    /// cell cannot be edited now or the model refused, while another text is being given to the
    /// model, and while the view is behind it. An edit open on the same cell is cancelled when the
    /// model took the text. No other edit signal is emitted. User code.
    bool setItemText(ItemKey key, std::size_t column, const std::string& text);
    /// Whether an edit of the cell could start now (user code: canEditItem).
    bool mayEdit(ItemKey key, std::size_t column) const;
    /// For an accessibility description that has the shown text in out.name: when an edit could
    /// start, offers SetText and Edit, and sets out.editText where SetText replaces another text
    /// (user code).
    void describeEditable(ItemKey key, std::size_t column, AccessInfo& out) const;
    ///@}
    /// Whether the rows look active (false tags every row "inactive"). Default: focus is on the
    /// view or inside it. Asked when a row is created and when focus enters or leaves the view;
    /// a subclass whose answer changes otherwise must not rely on it being asked again. It must
    /// run no user code and must not throw.
    virtual bool rowsActive() const { return focusWithin_; }

    virtual ItemKey keyAt(std::size_t index) const = 0;
    virtual std::optional<std::size_t> indexOfKey(ItemKey key) const = 0;
    /// Whether the user can use the row with this key (user code: the model). Asked for keys that have a
    /// row, never while the view is behind its model. Default true.
    virtual bool keyEnabled(ItemKey /*key*/) const { return true; }
    /// itemEnabled as the row is shown: asks the model (user code) only for a row that is not shown, or
    /// that changed since. For what runs every frame, as an accessibility description.
    bool shownEnabled(std::size_t index) const;
    /// Where a key that goes to row `from` lands: the nearest enabled row at or past it (towards the
    /// end when `forward`), else the nearest before it, else none; also none when user code changed the
    /// rows meanwhile. With a `stride` (a grid's columns) each way first looks at every stride-th row,
    /// the same column, then at all of them. User code: itemEnabled.
    std::optional<std::size_t> nearestEnabled(std::size_t from, bool forward, std::size_t stride = 1) const;
    /// Fills the item's text and icon from the model (user code). Called only from afterLayout()
    /// or handlers, with the item's index, key and depth already set.
    virtual void bindItem(ViewItem& item, std::size_t index) = 0;
    /// For bindItem: read(out) reads the row's text into a string the view keeps (user code; as
    /// ListModel::textInto), and the item shows it. Allocates nothing once the strings have grown.
    template <class Read>
    void bindText(ViewItem& item, Read&& read) {
        std::string text = std::exchange(boundText_, {});  // held across the read, which may bind too
        read(text);
        showText(item, text);
        boundText_ = std::move(text);
    }
    /// ViewItem::setText, keeping the capacity of the item's string.
    static void showText(ViewItem& item, std::string_view text);
    /// ViewItem::setCells, trading the cells for the ones the item had.
    static void showCells(ViewItem& item, std::vector<ViewItem::Cell>& cells) { item.swapCells(cells); }
    /// The nesting depth of a row (a tree's; 0 by default). Runs no user code.
    virtual std::size_t depthAt(std::size_t /*index*/) const { return 0; }
    /// The space before a row's content inside its padding, at the side where the row starts (a tree's
    /// indent; 0 by default).
    virtual float leadingInset(const ViewItem& /*item*/) const { return 0; }
    /// Where a row's expander is drawn and pressed, in window units (a tree's; empty by default). An
    /// override works it out left to right and gives it through placedInRow. Runs no user code.
    virtual Rect branchRect(const ViewItem& /*item*/) const { return {}; }
    /// Sets a row's expander (repaints on a change).
    static void setItemBranch(ViewItem& item, ViewItem::Branch b);
    /// Sets an item's layout (repaints on a change). Runs no user code.
    static void setItemLayout(ViewItem& item, ViewItem::Layout layout);
    /// Moves a row's cells to new x and w (cell i takes xs[i], ws[i], for the cells both
    /// cover), keeping their content. Runs no user code: a subclass's placeContent calls it
    /// when its column geometry changed. Repaints and arranges the cells' widgets at once when
    /// anything moved; returns whether it did.
    static bool setItemCellGeometry(ViewItem& item, std::span<const float> xs, std::span<const float> ws);

    /// The model signals a view follows. After any but Changed a key may name another row.
    enum class ModelSignal : std::uint8_t { Inserted, Removed, Moved, Reset, Changed };
    /// One change of a model whose rows are the view's keys, with the signal's arguments as they
    /// came (first and n of a Reset are 0).
    struct RowChange {
        ModelSignal kind;       ///< what happened
        std::size_t first;      ///< the first row
        std::size_t n;          ///< how many rows
        std::size_t to;         ///< of a Moved: where the block starts now
        std::size_t outer = 0;  ///< the view's own: earlier emissions unheard when this one was heard
    };
    /// Following a model. A subclass calls watchModel when it connects its slots, before
    /// itemsReset (unwatchModel without a model), and each slot does nothing but pass its signal
    /// on, once per emission:
    /// - keys that are the model's rows: rowsSignalled, which calls applyRowChange. rowsChanged is
    ///   watched and passed on too.
    /// - stable ids: modelSignalled, and the slot applies the change itself when that is true.
    ///
    /// A handler that runs before the view's slot may change the model again; the view then hears
    /// the later change first. Such a change is kept until the earlier ones were heard, and all are
    /// applied in the order the model made them, with one selectionChanged and one currentChanged.
    /// A Reset among them replaces them. When a signal ended without reaching the view (a handler
    /// before it threw), the view asks for a layout as the emission ends, and calls resyncRows at
    /// the next signal it hears or after that layout; it does so when the rows do not add up to
    /// modelRowCount() too. A count that is off after an ordinary change is looked at before the
    /// next layout: a model may signal several changes after making them all.
    ///@{
    template <class... I, class... R, class... M, class... S>
    void watchModel(const Signal<I...>& inserted, const Signal<R...>& removed, const Signal<M...>& moved,
                    const Signal<S...>& reset) {
        watchEmissions({detail::SignalProbe::emissions(inserted), detail::SignalProbe::emissions(removed),
                        detail::SignalProbe::emissions(moved), detail::SignalProbe::emissions(reset), nullptr});
    }
    void watchModel(const ListModel& m) {
        watchEmissions({detail::SignalProbe::emissions(m.rowsInserted), detail::SignalProbe::emissions(m.rowsRemoved),
                        detail::SignalProbe::emissions(m.rowsMoved), detail::SignalProbe::emissions(m.reset),
                        detail::SignalProbe::emissions(m.rowsChanged)});
    }
    void unwatchModel() { watchEmissions({}); }
    /// May run user code, and may leave the view removed: a slot does nothing after it.
    void rowsSignalled(ModelSignal s, std::size_t first = 0, std::size_t n = 0, std::size_t to = 0);
    /// False when the change came out of order or after a missed one: the view reads its rows again
    /// (resyncRows, now or later), and the slot must not apply it.
    bool modelSignalled(ModelSignal s);
    /// Applies one change of the rows; the default makes the items* call for it. With `more`,
    /// further changes follow at once: the model already has them all, so this one must neither
    /// read rows nor run user code (a sorted view books the keys, and sorts at the last one).
    virtual void applyRowChange(const RowChange& c, bool more);
    /// Takes the rows from the model as they are now. `reset`: the model's reset was among what the
    /// view did not follow, so keys may name other data. Default: applyRowChange with a Reset.
    virtual void resyncRows(bool reset);
    /// The model's rows, for a view that passes on rowsSignalled (user code). Default: not known.
    virtual std::optional<std::size_t> modelRowCount() const { return std::nullopt; }
    /// Whether the model has changes of rows the view has not applied: a key or an index may then
    /// name another row in the model, so the model is not read or written through one. The view
    /// binds no rows (bindItem) and does not call itemText or itemTextInto meanwhile; it binds what
    /// it owes once it has caught up.
    bool behindModel() const;
    /// For stable ids: the subclass has read rows from the model while behind it, so the changes to
    /// come are in them already. The view reads all rows again once it has heard them.
    void rowsReadWhileBehind() { resync_ = Resync::Rows; }
    ///@}

    /// Bookkeeping for a model change, made by a subclass's model handlers after the model
    /// changed: shifts the bound items, marks changed ones stale, and asks for a layout. Rows
    /// are bound again in the next afterLayout().
    void itemsInserted(std::size_t first, std::size_t n);
    void itemsRemoved(std::size_t first, std::size_t n);
    /// For stable-id keys (a tree): as above, and the removed rows' keys `removedKeys` leave the
    /// selection (one selectionChanged with the current-row move). A removed current row moves
    /// to `currentTo` when given (an index after the removal: a collapsed parent), disabled or not,
    /// else as above: to the nearest enabled row (user code: keyEnabled).
    void itemsRemoved(std::size_t first, std::size_t n, std::span<const ItemKey> removedKeys,
                      std::optional<std::size_t> currentTo = std::nullopt);
    void itemsChanged(std::size_t first, std::size_t n);
    /// Rows moved as a block (ListModel::rowsMoved's arguments, clamped to the rows), for keys
    /// that are row indices: moveKeys, then itemsReordered.
    void itemsMoved(std::size_t first, std::size_t n, std::size_t to);
    void itemsReset(std::size_t newCount);
    /// Books a shift of the keys themselves (keys that are model rows, shown in another order):
    /// delta > 0: keys >= first move up by delta (a model insert); delta < 0: keys in
    /// [first, first - delta) are dropped and later keys move down by -delta (a model remove).
    /// Applies to the selection, the recorded current, anchor, press and reveal keys and the bound
    /// items' keys. Books only: the following itemsInserted, itemsRemoved or itemsReordered
    /// announces (at most one selectionChanged and one currentChanged); a dropped current key
    /// moves the current row as a removal does (from the row now at its old index, clamped, to the
    /// nearest enabled one).
    void shiftKeys(ItemKey first, std::int64_t delta);
    /// Books a move of the keys themselves (keys that are model rows): the keys
    /// [first, first + count) become [to, to + count), `to` counted after they left, and the
    /// others close the gap (ItemSelection::moveKeys). Applies to the selection, the recorded
    /// current, anchor, press and reveal keys, the bound items' keys and an active drag's keys.
    /// No key is dropped. Books only: the following itemsReordered finds the rows by their new
    /// keys and announces. Runs no user code.
    void moveKeys(ItemKey first, std::uint64_t count, ItemKey to);
    /// The rows were reordered (and their number is now newCount); the keys name the same data.
    /// The selection is kept (as shiftKeys left it); the current row, the anchor and the pending
    /// and touch presses and a pending scrollToIndex are found again by their keys (indexOfKey;
    /// a reveal whose key went keeps its index). A bound item holding focus or a pointer capture
    /// takes the index of its key and keeps its content; when the key has no row it is unbound,
    /// and parked as a removed row's item is (after an itemsReset not laid out yet, whose keys
    /// may name other data, it keeps its index). The other bound items keep their index, or take
    /// one such an item left, so no two are on one index; those past newCount are unbound, the
    /// others take their row's key and rebind in the next afterLayout(). Emits
    /// currentChanged only when the current key changed. O(bound items) plus the subclass's
    /// indexOfKey lookups.
    void itemsReordered(std::size_t newCount);
    /// Makes several of the calls above one change: while a hold lives, itemsInserted,
    /// itemsRemoved, itemsReordered and itemsReset keep their books but emit nothing, and
    /// announce() then emits at most one selectionChanged and one currentChanged for all of
    /// them. Hold it only while no user code can run, and end with announce(): a hold that dies
    /// without it (an exception) leaves its changes to the next announcement. itemsReset may
    /// still cancel a running drag of the view's rows, which runs user code: do not call it under
    /// a hold.
    class AnnounceHold {
    public:
        /// Starts holding back `v`'s signals.
        explicit AnnounceHold(ItemView& v) : view_(&v) { ++v.holds_; }
        ~AnnounceHold() {
            if (view_) --view_->holds_;
        }
        AnnounceHold(const AnnounceHold&) = delete;
        AnnounceHold& operator=(const AnnounceHold&) = delete;
        /// Ends the hold and emits (user code).
        void announce();

    private:
        ItemView* view_;
    };

    /// Rows of different heights (see the class comment), for the views that offer them. An empty
    /// function makes the rows uniform again.
    ///@{
    void setRowHeights(std::function<float(ItemKey)> height);
    /// Asks for every row's height again; nothing while the rows are uniform.
    void refreshRowHeights();
    /// Whether the view measures each row's content (see the class comment). Measured ends
    /// setRowHeights; Uniform ends Measured only.
    void setRowSizing(RowSizing sizing);
    RowSizing rowSizing() const;
    ///@}
    /// The content size for a viewport. Default {viewport.w, count() * h}, where h is the row
    /// height cached by the last measure or arrange (rowHeight() as it was then; 0 before the
    /// first one), so it resolves no style per call. With setRowHeights the height is the rows' sum.
    virtual Size contentExtent(Size viewport) const;
    /// The content height that shows `rows` rows (setVisibleRows, rows > 0) for a content width,
    /// after a measure (it reads the cached row height). Default rows * rowHeight().
    virtual float visibleRowsExtent(float rows, float width) const;
    /// A row's rect in the content box (default: a full-width row), worked out left to right in every
    /// layout: the view reflects it in the content box (placedItem) for a right-to-left one.
    virtual Rect itemBox(std::size_t index, Rect contentBox) const;
    /// r, worked out left to right inside `box` (the content box, a row), where it stands in this view's
    /// layout, as of the last arrange. An override of dropPlaceAt gives its lines through it.
    Rect placed(Rect box, Rect r) const;
    /// The same for a part of an item, inside its bounds.
    static Rect placedInRow(const ViewItem& item, Rect r);
    /// The rows that meet the viewport, half-open, before the overscan.
    virtual std::pair<std::size_t, std::size_t> visibleRange(Rect contentBox, Rect viewport) const;

    /// A keyboard move to `index`: current, then the selection by the modifiers; reveals it
    /// (animated under smooth scrolling when `animate`: the page keys, Home and End).
    void moveCurrent(std::size_t index, bool shift, bool primary, bool animate = false);
    /// Marks a keyboard or gamepad input being handled (ItemView's and subclasses' handleEvent):
    /// the first moveCurrent it reaches that changes the current item emits UiFeedback::FocusMove
    /// with this view, once the move is announced. Pointer and programmatic moves emit none.
    struct KeyMove {
        ItemView& view;  ///< the view whose next moveCurrent is a key or button move
        /// Sets the flag; the destructor clears it.
        explicit KeyMove(ItemView& v) : view(v) { view.keyMove_ = true; }
        ~KeyMove() { view.keyMove_ = false; }
        KeyMove(const KeyMove&) = delete;
        KeyMove& operator=(const KeyMove&) = delete;
    };
    /// scrollToIndex's request; `animate` false keeps it instant whatever smooth scrolling says
    /// (the view's own reveals: a current row kept in view).
    void requestReveal(std::size_t index, RevealAlign align, bool animate);

    Size measureContent(Size available) override;
    void placeContent(Rect contentBox) override;
    bool translatesOnScroll() const override { return false; }
    /// A user scroll (wheel, keys, a pan, autoScroll) drops a pending scrollToIndex.
    void userScrolled() override;
    /// setScrollOffset drops a pending scrollToIndex.
    void dropPendingReveals() override { endReveal(); }
    /// setScrollOffset: that offset stays, not the first visible row (setRowHeights, RowSizing).
    void offsetRequested() override;
    void afterLayout() override;
    void focusChanged(bool gained) override;
    void focusWithinChanged(bool inside) override;
    void captureDropped(PointerType type, std::uint64_t pointerId) override;

    /// Drag and drop. The view's drop hooks (see the class comment).
    DropAction dragOver(const DragEvent& e) override;
    void dragLeave() override;
    bool drop(const DragEvent& e, DropAction action) override;
    /// A drop position and where its indicator goes, in window layout units at the current
    /// offset: the item's rect (OnItem), or a line: h == 0 a horizontal one at y from x to
    /// x + w, w == 0 a vertical one at x from y to y + h.
    struct DropPlace {
        DropPosition position;
        Rect box;
    };
    /// Which side of a row a point is on (Before, On: the middle, After), for rows stacked
    /// vertically; index count() is past the last row.
    enum class DropSide { Before, On, After };
    /// A row index and the side of that row a point is on (dropHitAt).
    struct DropHit {
        std::size_t index;
        DropSide side;
    };
    /// The row and side under a window point inside the viewport (none outside it), from the
    /// rows' itemBox and dropOnItems(). Runs no user code.
    std::optional<DropHit> dropHitAt(Vec2 point) const;
    /// The drop place under a window point (none: not a place). Default: a list's (dropHitAt; a
    /// line across the content box). Runs no user code.
    virtual std::optional<DropPlace> dropPlaceAt(Vec2 point) const;
    /// Bumped by every bookkeeping change (the rows, their keys) and pool reset: a subclass
    /// memoises row reads by it. Runs no user code.
    std::uint64_t rowsGeneration() const { return gen_; }
    /// Asked before the filter, and again (with dropPlaceAt) at the drop: true refuses the drop
    /// (a tree's own subtree). Default false. Runs no user code.
    virtual bool refusesDrop(const DragEvent& /*e*/, const DropPosition& /*position*/) const { return false; }
    /// Whether a drop filter is set (setDropFilter); without one the default filter answers.
    bool hasDropFilter() const { return static_cast<bool>(dropFilter_); }
    /// Called when a drag of this view's rows took pointer p, after the view forgot its presses
    /// of that pointer (a grid ends its marquee). Runs no user code.
    virtual void itemDragStarted(const PointerEvent& /*p*/) {}
    /// A view with stable keys (keysShiftWithRows() false) reports the keys its model removed
    /// here, so an active drag of its rows drops them from its DraggedItems (row-number keys
    /// follow itemsInserted, itemsRemoved, shiftKeys and moveKeys on their own). Runs no user code.
    void dragKeysRemoved(std::span<const ItemKey> removed);
    /// The keys of an active drag of this view's rows (empty without one), in drag order.
    std::vector<ItemKey> draggedKeys();
    /// {"thumb", "dropIndicator", "track"}. A subclass with more parts keeps "dropIndicator" and
    /// "track" among them.
    std::span<const std::string_view> styleParts() const override;
    /// ScrollArea's scrollbars, then the drop indicator.
    void paintOverChildren(Painter& p) override;

    /// Accessibility (accessibility.hpp). The view: ScrollArea's description (its role() mapped:
    /// List, Tree, Grid, Table; ScrollForward and ScrollBackward while it can page that way) plus
    /// rowCount = count(). Its rows are accessibility parts identified by absolute row index, so a
    /// row keeps its node id while the view scrolls, and the bound ViewItems are not nodes
    /// (accessibilityHidesChildren). With accessibilityCells() == c, every row takes c + 1 parts:
    /// part r * (c + 1) is row r, part r * (c + 1) + 1 + k its cell k (whose parent part is the
    /// row); without cells, part r is row r. The limit is every row's parts; the parts in the tree
    /// are the realised rows' (the bound range of the last layout, overscan included). Any other
    /// row is described on demand from the model (itemText), never by binding a widget. A part's
    /// rect is the row's (the cell's) clipped to the view's bounds: empty out of view.
    void describeAccessibility(AccessInfo& out) const override;
    int accessibilityPartCount() const override;
    int accessibilityPartLimit() const override;
    int accessibilityFirstPart() const override;
    int accessibilityPartParent(int index) const override;
    void describeAccessibilityPart(int index, AccessInfo& out) const override;
    Rect accessibilityPartRect(int index) const override;
    /// Not on a scroll bar (the mouse and the pen), nor on a tree row's arrow.
    bool accessibilityPartTakesPress(int index, Vec2 p, PointerType type) const override;
    bool performAccessibilityPartAction(int index, AccessAction action, const AccessArgs& args) override;
    bool accessibilityHidesChildren() const override { return true; }
    /// A bound row's delegate widgets stay reachable: a row delegate's content() under its row
    /// part, a column delegate's cell widget under its cell part (with its own description and
    /// actions). The ViewItems themselves are walked through, never nodes. An open edit's field is
    /// under its row's part.
    int accessibilityPartOfChild(const Widget& descendant) const override;
    /// The cells per row (a table's visible columns). Default 0: rows have no cell parts.
    virtual std::size_t accessibilityCells() const { return 0; }
    /// Row `index` (< count()). Default: ListItem, named by itemText (user code: the model),
    /// rowIndex, selectable (unless NoSelection), selected = isSelected, focused = the current row,
    /// disabled = the view or the row is; while neither is, the actions Activate (emits activated
    /// for the row, as Enter does for the current one) and Focus (setCurrent), and in a view
    /// without cells SetText (setItemText) and Edit (beginEdit) when the row can be edited in
    /// place, both of column 0. Rows have no ScrollForward or ScrollBackward, so a screen reader's
    /// scroll gesture on a row reaches the view, which pages. An override calls the base first.
    virtual void describeAccessibilityRow(std::size_t index, AccessInfo& out) const;
    virtual bool performAccessibilityRowAction(std::size_t index, AccessAction action, const AccessArgs& args);
    /// Cell `cell` (< accessibilityCells()) of row `index`, and its rect in window layout units
    /// at the current offset (unclipped). Defaults: nothing, and the row's rect.
    virtual void describeAccessibilityCell(std::size_t /*index*/, std::size_t /*cell*/, AccessInfo& /*out*/) const {}
    virtual Rect accessibilityCellRect(std::size_t index, std::size_t /*cell*/) const { return itemRect(index); }
    /// An action on that cell. Default: none (false).
    virtual bool performAccessibilityCellAction(std::size_t /*index*/, std::size_t /*cell*/, AccessAction /*action*/,
                                                const AccessArgs& /*args*/) {
        return false;
    }

    /// @cond WB_INTERNAL
    std::uint64_t accessibilityPartsChange() const override { return partsChange_; }
    std::shared_ptr<detail::AccessPartTarget> accessibilityPartTarget(int index) override;
    int accessibilityPartOfTarget(const detail::AccessPartTarget& target) const override;
    /// For a view whose columns change: the lasting name of the column of cell `cell`, and the cell
    /// that column has now (none: not shown). Default: the cell's number. Run no user code.
    virtual std::optional<std::size_t> accessibilityCellColumn(std::size_t cell) const { return cell; }
    virtual std::optional<std::size_t> accessibilityColumnCell(std::size_t column) const { return column; }
    /// The cells' columns changed (their number, order or visibility).
    void accessibilityColumnsChanged() noexcept { ++partsChange_; }
    /// @endcond

private:
    friend class ViewItem;
    /// @cond WB_INTERNAL
    friend class detail::GestureArena;  // the row drags (gesture.hpp, rule 7)
    friend class detail::ItemEditor;    // the editor reports its keys, focus and destruction
    friend class Window;                // editCurrent (F2, once no binding took it), pressTarget
    friend class TableBody;             // these three: the books of rows of different heights
    friend class TableView;
    friend class TreeView;
    /// @endcond
    /// Whether a touch press of this pointer on a row may still start a row drag
    /// (setDragEnabled): before its first Move past the slop. No side effect. (A mouse or pen
    /// press on a row is consumed, so no recogniser above the view tracks it.)
    bool rowDragPending(PointerType type, std::uint64_t id) const;
    /// Forgets that pending row drag (a handler hold took the finger). No user code.
    void dropTouchDrag(PointerType type, std::uint64_t id);
    /// That pointer's press is over, or another's now: no tap, no release that selects, no row drag
    /// comes of it. No user code.
    void forgetPress(PointerType type, std::uint64_t id) override;
    /// Whether this Move (view frame) of a pending touch row drag starts the drag: past
    /// kLongPressSlop after the long-press delay, on the pressed row. The test handleEvent's
    /// start makes; no side effect (gesture.hpp rule 7: the row drag takes the Move's turn).
    bool rowDragWouldStart(const PointerEvent& p) const;
    /// The item bound to `index` (stale or not), or null.
    ViewItem* boundAt(std::size_t index) const;
    /// Whether the window's focus is the item or inside it.
    bool focusWithin(const ViewItem& item) const;
    /// Whether the item must keep its row: focus or a pointer capture inside it.
    bool pinned(const ViewItem& item) const;
    /// The content box at the current offset, as of the last layout.
    Rect contentBoxNow() const;
    /// Where item `index` stands for a content box: itemBox, reflected in a right-to-left layout.
    /// Everything that places an item or finds one goes through here.
    Rect placedItem(std::size_t index, Rect contentBox) const;
    /// The rows to materialise: visibleRange plus the overscan, clamped to count().
    std::pair<std::size_t, std::size_t> wantedRange(Rect contentBox) const;
    /// The rows bound by the last layout (range_), clamped to count().
    std::pair<std::size_t, std::size_t> realisedRows() const;
    /// The accessibility parts per row: 1 + accessibilityCells().
    std::size_t partsPerRow() const { return 1 + accessibilityCells(); }
    /// Where items out of range wait, `h` high (0: the uniform height): 1 unit above the viewport.
    Rect outsideRect(float h = 0) const;
    /// Binds the missing rows, parks the rest, trims the pool, places the items.
    void bindRows();
    void bindOne(ViewItem& item, std::size_t index);
    /// Shows the row as disabled or not. May run user code: a focus or a capture inside goes.
    static void setRowOff(ViewItem& item, bool off);
    /// Asks the model about the changed rows that keep their item for a focus or a press, which are not
    /// bound again until those go: disabling one ends both. False when user code changed the rows or
    /// removed the view.
    bool askPinnedRows();
    /// For something the user does with a row: itemEnabled, and false when that (user code) changed the
    /// rows or removed the view.
    bool usable(std::size_t index) const;
    /// From afterLayout: cancels the edit in a row that was disabled, and a running drag that carries
    /// one (user code).
    void letGoOfDisabled();
    /// Whether p is on the row's branch arrow. No user code.
    bool onBranch(std::size_t index, Vec2 p) const;
    /// refusesDrop, and a drop onto a disabled row.
    bool dropRefused(const DragEvent& e, const DropPosition& position) const;
    /// What a press on `hit` goes to: hit while it is enabled; for anything in a disabled row the row's
    /// view, if that is enabled; else null. No user code.
    static Widget* pressTarget(Widget* hit);
    ViewItem& createItem();
    void unbind(ViewItem& item);
    /// Puts each pinned item on the index its key has among `newCount` rows (unbound when it has
    /// none) and gives an item that was there an index a pinned one left.
    void followPinned(std::size_t newCount);
    /// Puts the bound items in row order among the children, parked ones after (delegates only).
    void orderItems(std::vector<ViewItem*>& order);
    /// Whether user code removed this view or changed the books since `gen`.
    bool interrupted(std::uint64_t gen) const;
    void forget(ViewItem& item);  ///< from ~ViewItem

    // ---- Editing in place (item_editor.cpp) ----
    /// A key user code may move meanwhile: the calls that book key changes keep it on its row's
    /// data, and set `gone` when the row went. Registered in followed_ for a scope.
    struct FollowedKey {
        FollowedKey(ItemView& v, ItemKey k) : view(v), key(k) { v.followed_.push_back(this); }
        ~FollowedKey() { view.followed_.pop_back(); }
        FollowedKey(const FollowedKey&) = delete;
        FollowedKey& operator=(const FollowedKey&) = delete;
        ItemView& view;
        ItemKey key;
        bool gone = false;
    };
    /// The open edit. Shared, so code that ran user code can tell whether it is still the one.
    struct Edit {
        ItemKey key = 0;
        std::size_t column = 0;               ///< its lasting name (editColumnId)
        std::size_t number = 0;               ///< its number, as last noted
        std::string shown;                    ///< the text it started from, as the field holds it
        detail::ItemEditor* field = nullptr;  ///< null once user code destroyed it
        bool announced = false;   ///< editStarted was emitted: editEnded is owed
        bool owed = false;        ///< focus left: commit after the next layout
        bool retry = false;       ///< a commit came while behind the model: again after the layout
        bool gone = false;        ///< its row went, or it was cancelled during commitItemEdit
        bool committing = false;  ///< inside commitItemEdit: nothing else ends it
        /// An owed commit, while a popup at the field has the focus.
        std::unique_ptr<detail::PopupWait> wait;
    };
    /// Applies fn(key, gone) to the key of the open edit, of every FollowedKey and of every queued
    /// accessibility action, when its row is not gone.
    template <class Fn>
    void eachFollowed(Fn&& fn) {
        if (edit_ && !edit_->gone) fn(edit_->key, edit_->gone);
        for (FollowedKey* f : followed_)
            if (!f->gone) fn(f->key, f->gone);
        for (const std::weak_ptr<detail::AccessPartTarget>& w : targets_)
            if (const std::shared_ptr<detail::AccessPartTarget> t = w.lock(); t && !t->gone) fn(t->key, t->gone);
    }
    /// The followed keys' part of shiftKeys and itemsInserted or itemsRemoved.
    void shiftFollowed(ItemKey first, std::uint64_t n, bool inserted);
    /// Marks the followed keys that have no row (followCheck_).
    void checkFollowed();
    /// beginEdit for a column's lasting name.
    bool openEdit(ItemKey key, std::size_t column);
    /// Whether the column of that name is shown (no user code).
    bool columnShown(std::size_t column) const;
    /// Commits the open edit. False when it stays open. `refocus` as endEdit's. The caller holds a
    /// dispatch scope.
    bool tryCommit(bool refocus);
    /// Closes the open edit and emits editEnded. With `refocus`, a focus in the field goes to the
    /// view and the row becomes current. The caller holds a dispatch scope.
    void endEdit(bool committed, bool refocus);
    /// From afterLayout: the commit a lost focus or commitEditor owes, or the end of an edit whose
    /// row or field went.
    void flushEdit();
    /// Places the field over its text (no user code).
    void placeEditor();
    /// Keeps the field above the rows made since it opened (no user code).
    void raiseEditor();
    /// Whether the point is on the open edit's field.
    bool overEditor(Vec2 point) const;
    /// F2: edits the current row. False when it did not.
    bool editCurrent();
    /// A double click: edits the row when setEditOnDoubleClick says so and it can, else
    /// itemDoubleClicked.
    void rowDoubleClicked(std::size_t index, Vec2 point);
    /// A key or button that would close the popup the view is in, with the focus in the field: the
    /// edit is dismissed first (Window::routeKeyboard). False when no edit takes it.
    bool dismissEditor(const Event& e);
    /// cancelEditor() for a key's press, or (null) a gamepad's: the key's repeats go nowhere until it
    /// is released.
    void cancelByKey(const KeyEvent* key);
    /// Tab in the field: commits, then edits the next or previous cell.
    void tabFromEditor(bool backwards);
    /// The field got or lost the focus, or is being destroyed (no user code, must not throw).
    void editorFocusChanged(bool gained) noexcept;
    void editorDestroyed() noexcept;
    /// ~ItemView: the field, destroyed after it, no longer reports to it.
    void releaseEditor() noexcept;

    bool editable_ = false, editOnDoubleClick_ = false;
    bool settingText_ = false;  ///< inside setItemText's commitItemEdit: no edit starts or commits
    std::shared_ptr<Edit> edit_;
    std::vector<FollowedKey*> followed_;  ///< innermost last
    std::vector<std::weak_ptr<detail::AccessPartTarget>> targets_;  ///< of queued accessibility actions and
                                                                  ///< of AccessBindings
    std::size_t targetsSweep_ = 16;  ///< the size at which targets_ drops the released ones
    std::uint64_t partsChange_ = 0;  ///< bumped when an index or a cell may name another row or column
    /// Rows changed: the next announce outside a hold looks whether the followed keys have a row
    /// and ends the edit of one that has none.
    bool followCheck_ = false;
    bool askHeld_ = false;  ///< rows changed while an edit was open or a drag ran (letGoOfDisabled)

    // ---- Rows of different heights (item_view_heights.cpp) ----
    // For the views that keep their own rows (the tree and the table). None but the last runs user
    // code, and all do nothing while the rows are uniform.
    /// The data of the rows [first, first + n) changed: their heights are asked for again.
    void rowHeightsChanged(std::size_t first, std::size_t n);
    /// The rows [first, first + n) are what the itemsReordered that follows moves, if any.
    void rowsWillMove(std::size_t first, std::size_t n);
    /// The same for the rows whose keys are in [first, first + n), for a sort that may move them;
    /// `changed`: their data did, so their heights are asked for again.
    void keysWillMove(ItemKey first, std::uint64_t n, bool changed);
    /// The itemsReordered that follows only applies the order the rows have, and a sort is still to
    /// come: the rows named for it stay named.
    void sortStaysOwed();
    /// The rows are about to be sorted afresh: the scroll offset stays, not the first visible row.
    void keepScrollOffset();
    /// The rows [first, first + n) are about to leave (an itemsRemoved follows) while the model
    /// keeps their items: their heights are remembered for when they show again.
    void keepRowHeights(std::size_t first, std::size_t n);
    /// The data of an item that has no row changed: forgets its remembered height.
    void forgetKeptHeight(ItemKey key);
    /// Items were removed from the model: remembered heights are not used until pruneKeptHeights.
    void doubtKeptHeights();
    /// Whether the view is reading its rows from the model, those shown standing for the old ones:
    /// their heights are not asked for meanwhile.
    virtual bool readingRows() const { return false; }
    /// Forgets the remembered heights of the items that `has` says are gone (user code: the
    /// model), or all of them without `has`.
    void pruneKeptHeights(const std::function<bool(ItemKey)>& has);

    /// Row `index`'s height: its own, or the uniform one of the last layout.
    float heightOf(std::size_t index) const;
    /// rh_ is rowHeight() from here on, for the plain rows too.
    void useRowHeight();
    /// The row PageDown (or PageUp) goes to from the current one, with rows of different heights.
    std::size_t pageTarget(bool down) const;
    /// The row at a window y, with rows of different heights; none above or below them all.
    std::optional<std::size_t> rowAtHeight(float y, Rect contentBox) const;
    /// Every change of the heights starts here: takes the first visible row, as of the last
    /// layout, as what stays in place, unless there is something already.
    void takeAnchor();
    /// Moves the offset the next arrange applies to where the anchor is now.
    void applyAnchor();
    /// The scroll offset the next arrange will apply for the anchor (there must be one).
    float anchoredOffset() const;
    /// After that arrange: the anchor has done its work once every height is known.
    void settleAnchor();
    /// The books' part of itemsInserted, itemsRemoved, itemsReordered and itemsReset: called where
    /// count_ changes, with the keys (keyAt) already the new ones. No user code.
    void heightsInserted(std::size_t first, std::size_t n);
    void heightsRemoved(std::size_t first, std::size_t n);
    void heightsReordered();
    void heightsReset();
    /// The answer for row i (none: it threw).
    void answerHeight(std::size_t i, std::optional<float> height);
    /// From afterLayout: asks for the due heights (user code) and places the rows again, so they
    /// are bound where they belong in this update.
    void askHeights();

    // ---- Rows measured from their content (item_view_measured.cpp) ----
    bool measuresRows() const;
    /// heightsReset in such a view: the old heights stay as estimates, for the row with the same
    /// key, or else at the same index, until the rows are measured again.
    void measuredReset();
    /// Lays out what the rows' cells are placed by, for a content viewport this wide (a table's
    /// columns), before the rows are measured in an arrange. No user code of its own.
    virtual void placeColumns(float /*viewportWidth*/) {}
    /// What the rows' heights depend on besides their contents: by default the row's width.
    virtual void rowWidths(std::vector<std::pair<std::uint64_t, float>>& out) const;
    /// Measures every bound row at the width of the layout and books the heights that differ
    /// (whether any did). User code: the contents' measure.
    bool measureRows();
    bool rowMeasured(std::size_t i, std::optional<float> height);
    /// From arrange, before anything is placed: applies the model's changes to the offset, then
    /// measures. User code.
    void measureForArrange(Rect r);
    /// From afterLayout: measures the rows just bound and binds the ones that brings into view.
    /// User code.
    void measureBoundRows();
    /// Whether no row counts with an estimate.
    bool allMeasured() const;
    /// Whether every row in range has an item with its content.
    bool rangeBound() const;
    /// The first use of the measuring books in an update: how the view was before it.
    void beginMeasuring();
    /// Comes before every change of a height that no change of the model makes: takes what stays
    /// in place.
    void heightsWillChange();
    /// Takes the first visible row that showed before this update as what stays.
    void holdShownRow();
    /// The offset the next arrange applies: at the bottom, or where the anchor is now.
    void keepPlace(Rect r);
    /// The same for a pending scrollToIndex, kept until its row is measured. False without one
    /// that can be carried out.
    bool revealRow(Rect r);
    /// After the arrange: notes where the view is, for the corrections to come.
    void rowsArranged();
    void noteShownRows();
    /// Marks the pending reveal done once the rows around it are measured.
    void checkReveal();
    void dropDoneReveal();
    /// A last step that did not move the view asks for no layout, which a pending reveal needs.
    void scrollAnimationRanOut() override;
    bool keepsGutterRoom(Size viewport) const override;

    std::shared_ptr<detail::ItemHeights> heights_;  ///< null: uniform rows, and nothing per row

    // ---- Following the model (item_view_model.cpp) ----
    using Emissions = std::array<std::shared_ptr<detail::EmissionCounts>, 5>;
    static constexpr std::size_t kStructural = 4;  ///< the first ones of ModelSignal: all but Changed
    /// What the view has to read again: every row's text, or the rows themselves.
    enum class Resync : std::uint8_t { Nothing, Texts, Rows };
    void watchEmissions(Emissions e);
    /// The emissions of the first `signals` signals the view has not heard.
    std::size_t unheard(std::size_t signals) const;
    /// Whether an emission ended without reaching the view.
    bool missedSignal() const;
    /// Notes those emissions.
    void noteMissed();
    /// An emission of a watched signal ended (detail::EmissionWatch).
    void emissionEnded() noexcept;
    /// Behind the model, with keys that are its rows: they may name others there.
    bool keysBehind() const { return emissions_[kStructural] && behindModel(); }
    /// Books that the slot for `s` runs; the emissions still unheard, all earlier ones.
    std::size_t hear(ModelSignal s);
    /// Applies the kept changes, or reads the model again, once nothing is unheard (user code).
    void catchUp();
    void resyncNow();
    /// The rows after a change of `count` rows; none when it does not fit them.
    static std::optional<std::size_t> countAfter(std::size_t count, const RowChange& c);
    std::array<detail::EmissionWatch, 5> emissions_;  ///< by ModelSignal (empty: not watched)
    std::array<std::uint64_t, 5> heard_{};   ///< of emissions_, how many the view has heard
    std::vector<RowChange> kept_;            ///< heard before an earlier one, in the model's order
    Resync resync_ = Resync::Nothing;
    bool resetHeard_ = false;  ///< a Reset is among what resyncRows is owed for
    bool countOff_ = false;    ///< count_ was not the model's after the last change
    bool bindOwed_ = false;    ///< bindRows was put off while behind the model

    /// Selection and current-row helpers. The row looks of the bound items follow the books.
    void syncRow(ViewItem& item) const;
    void syncRows() const;
    /// Records the keys of the current row, the anchor and the presses from their indices.
    void recordKeys();
    /// Syncs the row looks and records the keys (recordKeys), then, under a dispatch scope, emits
    /// selectionChanged when `selectionChanged_`, and currentChanged when current() differs from
    /// the value last announced (or `currentMoved`: the current row was removed).
    /// Under an AnnounceHold it only notes both flags. After the signals, an edit whose row went
    /// ends (user code).
    void announce(bool selectionChanged_, bool currentMoved = false);
    /// For announce(), after a removal took the current row: moves it to the nearest enabled row at or
    /// past its place, else before it, else leaves it (user code: the model).
    void leaveDisabled();
    /// announce's signals.
    void emitChanges(bool selChanged, bool currentMoved);
    /// Whether user code removed the view (or took it out of its window) since `win`.
    bool gone(const Window* win) const;
    /// The selection as `rows` [a, b] (in either order), replacing or added. Both return whether
    /// the selection changed. Disabled rows are left out (each row is asked); without one it costs a
    /// list O(log ranges) more and no copy of the selection.
    bool selectRows(std::size_t a, std::size_t b, bool add);
    bool selectOnly(std::size_t index);
    /// Whether one range of the selection holds every key in [a, b].
    bool covers(ItemKey a, ItemKey b) const;
    /// Mouse, pen and touch selection on `index` (the selecting event).
    void pointerSelect(std::size_t index, const PointerEvent& e);
    bool handleItemPointer(const Event& e, const PointerEvent& p);
    /// A context press on row `index` (a secondary press's Down, a touch hold's
    /// touchContextPress): an unselected row becomes the selection, a selected one keeps it; the
    /// row becomes current and the anchor.
    void contextSelect(std::size_t index);
    bool handleKeyDown(const KeyEvent& k);
    bool typeAhead(char c);
    void activateCurrent();
    /// UiFeedback::Activate (this view), then `activated` (key).
    void emitActivated(ItemKey key);

    SelectionMode mode_ = SelectionMode::Single;
    bool keyMove_ = false;  ///< set by KeyMove, taken by the first moveCurrent
    ItemSelection selection_;
    std::size_t cur_ = npos;  ///< the current row's index
    std::size_t anchor_ = npos;
    /// Their keys, recorded whenever an index is set (every such change ends in announce), so a
    /// reorder finds them again.
    ItemKey curKey_ = 0;
    ItemKey anchorKey_ = 0;
    /// shiftKeys' books, consumed by the next itemsInserted, itemsRemoved or itemsReordered.
    bool keysSelChanged_ = false;  ///< the selection's keys shifted
    bool curKeyDropped_ = false;   ///< the current key was removed
    bool anchorKeyDropped_ = false;
    /// itemsReset ran since the last bind or reorder: the items' keys may name other data.
    bool rowsReset_ = false;
    std::optional<ItemKey> announcedCurrent_;  ///< the key currentChanged last reported
    int holds_ = 0;  ///< the live AnnounceHolds, and what they keep back
    bool heldSelChanged_ = false, heldCurrentMoved_ = false;
    /// The current row, or the anchor, was removed and stands at the row that took its place: the next
    /// announce() that knows the model's rows moves it on to an enabled one (leaveDisabled).
    bool curLost_ = false, anchorLost_ = false;
    bool focusWithin_ = false;
    /// A plain press on a row of a multi-row selection, applied at its release.
    struct PendingPress {
        PointerType type;
        std::uint64_t id;
        std::size_t index;
        ItemKey key;
    };
    std::optional<PendingPress> pending_;
    /// A touch Down on a row, a tap if it is released without a pan.
    struct TouchPress {
        std::uint64_t id;
        std::size_t index;
        int clicks;  ///< counted on this row (countPress)
        ItemKey key;
    };
    std::optional<TouchPress> touch_;
    /// A mouse or pen primary press on a selected row that may start a drag (setDragEnabled).
    struct DragPress {
        PointerType type;
        std::uint64_t id;
        Vec2 pos;
        ItemKey key;
    };
    std::optional<DragPress> dragPress_;
    /// A touch press's start, for the long press that drags (setDragEnabled).
    struct TouchDrag {
        std::uint64_t id;
        Vec2 pos;
        double time;
    };
    std::optional<TouchDrag> touchDrag_;
    bool dragEnabled_ = false, dropEnabled_ = false, dropOnItems_ = false;
    std::function<DropAction(const DragEvent&, const DropPosition&)> dropFilter_;
    /// The shown indicator; its box relative to the content box's top-left.
    std::optional<DropPlace> indicator_;
    /// The last dragOver made this view the target through its DropHandler (drops disabled):
    /// only then do dragLeave and drop go to the handler.
    bool handlerTarget_ = false;
    /// The last dragOver took the drag, and it has not left since: the indicator follows the rows.
    bool dropAccepted_ = false;
    void setIndicator(std::optional<DropPlace> place);
    void endDropLine();
    /// From afterLayout: a drag at rest over rows that moved shows where it would drop now, and
    /// nothing while that place is refused. Runs no user code.
    void renewDropLine();
    /// The keys a drag from row `pressed` carries, in view order, disabled rows included. Runs no user code.
    std::vector<ItemKey> draggedKeys(std::size_t pressed) const;
    /// Starts a drag of the selection from row `index` for pointer p (user code: itemText,
    /// dragStarting). True when the drag started.
    bool beginItemDrag(const PointerEvent& p, std::size_t index);
    /// The DraggedItems of an active drag of this view's rows (Widget::sourceDragData), or null.
    DraggedItems* activeDraggedItems();
    /// Shifts the keys of an active drag of this view's rows as shiftKeys shifts the selection:
    /// keys at or after `first` move by delta, and a negative delta drops [first, first - delta).
    void dragKeysShifted(ItemKey first, std::int64_t delta);
    /// The row of the last primary press on a row and its click count on that row.
    struct LastPress {
        ItemKey key;
        int clicks;
    };
    std::optional<LastPress> lastPress_;
    /// The click count of a primary press on `index` given the window's count `clicks`: 1 unless
    /// the previous press hit the same row, then the window's count capped at that press's + 1.
    int countPress(std::size_t index, int clicks);
    std::string typed_;
    double typedAt_ = 0;

    std::string itemType_;
    std::vector<ViewItem*> pool_;  ///< every item, bound or parked
    std::size_t count_ = 0;
    float fixedRowHeight_ = 0;
    float rh_ = 0;  ///< the uniform row height of the last measure or arrange
    float visibleRows_ = 0;     ///< setVisibleRows (0: the content's measure)
    float measuredWidth_ = 0;   ///< the content width measureContent last sized the rows for
    ItemDelegate delegate_;
    std::pair<std::size_t, std::size_t> range_{0, 0};  ///< the last placeContent's wantedRange
    /// scrollToIndex's request: the row's index and, when it had a row then, its key, which a
    /// reorder follows (itemsReordered) and shiftKeys shifts; and where the row goes. Kept until
    /// an arrange can carry it out (a viewport with a size, the row in the model).
    struct Reveal {
        std::size_t index;
        std::optional<ItemKey> key;
        RevealAlign align = RevealAlign::Nearest;
        bool animate = false;  ///< smooth scrolling may animate it
        std::optional<std::size_t> column{};  ///< of an edit: its cell is revealed, not the whole row
        // Once an arrange began it. A view that measures its rows places it again until the heights
        // are known, every other one while its animation runs:
        std::optional<RevealAlign> side{};  ///< Nearest: the end it came to
        bool started = false;               ///< an arrange placed it, or started the animation
        bool placed = false;                ///< an arrange has carried it out: it follows its row now
        bool moving = false;                ///< its animation ran after the last arrange, toward `heading`
        Vec2 heading{};
        bool done = false;                  ///< carried out; only this update still keeps to it
        // Of a view that knows its heights, what `heading` was worked out from:
        std::array<Rect, 2> place{};  ///< the row in the content, and the viewport's and the content's size
        std::uint64_t gen = 0;        ///< gen_ at the last arrange that placed it
    };
    std::optional<Reveal> reveal_;
    /// The box to reveal, in a content box: the row's or, for an edit, its cell's. In x as itemBox, not
    /// reflected.
    Rect revealBox(const Reveal& rv, Rect contentBox) const;
    /// From arrange, in a view that knows its rows' heights: puts the reveal's row in its place, or
    /// bends the animation under way there. False without one that can be carried out.
    bool revealKnownRow(Rect r);
    /// From afterLayout: drops a reveal whose animation is over, which has nothing left to follow.
    void settleReveal();
    /// The offset that shows the reveal's row in the viewport v, for a content of size ext.
    Vec2 revealOffsetOf(const Reveal& rv, Rect v, Size ext, RevealAlign alignY) const;
    /// Records the reveal's key from its index (inserts and removes keep the index).
    void recordRevealKey();
    /// Drops the pending reveal. One that is under way (Reveal::placed) takes its animation along,
    /// so that nothing of it moves the view later. Runs no user code.
    void endReveal();
    std::uint64_t gen_ = 0;  ///< bumped by every bookkeeping change and pool reset
    bool binding_ = false;
    std::string boundText_;  ///< bindText's
    /// The lists a pass of bindRows works with, kept from one to the next. A pass takes them, so one
    /// that user code cuts short or that runs inside another only makes new ones.
    struct BindLists;
    std::shared_ptr<BindLists> bindLists_;
};

/// @}

}  // namespace wb
