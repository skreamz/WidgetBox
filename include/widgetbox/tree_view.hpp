#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "widgetbox/item_model.hpp"
#include "widgetbox/item_view.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup editor
/// @{

/// A virtualized tree of a TreeModel's column 0 (text and icon): the shown items (the top-level
/// ones and the children of every shown, expanded item) flattened into rows, depth first. Keys
/// are the model's ids, so the selection survives rows moving. typeName "TreeView",
/// Role::TreeView, rows "TreeRow" (part "branch": the expander); a row's content starts at
/// (depth + 1) * indent inside its padding, and its branch arrow is a 12-unit square at
/// depth * indent there (indent: the effective one, at least kBranchSize). In a right-to-left layout
/// both count from the right, and the arrow of a collapsed item points left. The view
/// keeps its model alive; a model may be shared by several views.
///
/// Expansion is remembered per key, also for items not shown yet: they show expanded when their
/// parent expands. `expanding` is emitted before an item's children are read (so a lazy model
/// fills them in its handler), for every item whose children are read: an expanded item, its
/// remembered-expanded descendants restored with it, and those of children inserted under a
/// shown, expanded parent. A handler that changes what the view has read already, or its shown
/// rows (anything but the item announced and what is new under it), makes it read again. An item
/// already announced is not announced again for that read, except a parent that children were
/// inserted under. An item is never shown expanded without its expanding: when handlers keep
/// adding items under parents already read, the first 4 are announced and the others stay
/// collapsed (`collapsed` follows for one remembered as expanded). `expanded` and `collapsed`
/// follow a change of an item's state (for every item a recursive call changed); an item an
/// expanding handler removes is neither expanded nor announced.
///
/// Costs: expand() reads childCount and child once per child shown (and, depth first, those of
/// the restored descendants), never hasChildren or text; collapse() reads nothing and is
/// O(descendants) (plus a move of the later rows in memory). hasChildren is read when a row is
/// bound and cached until the item changes. A key-to-row map is rebuilt lazily, from the first
/// row a change moved, on the next lookup by key. Each model insert or remove costs O(the
/// parent's shown subtree + the later rows) (no model calls besides the new children's): batch
/// inserts (one signal for n children) when populating a large expanded item.
///
/// Model changes: children inserted under a shown, expanded parent are spliced in place (with
/// their remembered expansion); under a collapsed one only its arrow updates. Removed shown
/// items leave the rows, the selection and the expansion set (a removed current row moves to
/// the row now at its index, past disabled ones, as in a list); the ids of removed items that were
/// not shown are not known to the view. When the model answers TreeModel::hasItem, the view finds them: once per
/// update, from afterLayout() after a childrenRemoved (and after a reset), it drops every key the
/// model no longer has from its expansion set and its selection, shown or not (selectionChanged
/// once when the selection changed), and a running drag of its rows drops them from
/// DraggedItems::keys. For a model that cannot tell (the default), a model that reuses ids may
/// find one remembered as expanded, and keys of unshown items put in the selection with
/// setSelection stay selected after an ancestor's removal.
/// A move (TreeModel::childMoved, emitted by TreeStore::move) keeps the moved item's expansion
/// and selection (its descendants' too) and the current row on the same item: with both places
/// shown the subtree's rows move (depths updated); with only the old place shown they leave the
/// rows (a current row inside moves to the new parent's row when it is shown, else as a
/// removal) and show again, expanded as they were, when their new parent expands; with only the
/// new place shown the subtree is read as for an insert (with its remembered expansion). Both
/// parents' arrows follow. Only childMoved keeps them: a host model that reports a move as a
/// removal then an insertion gets the removal's behaviour (the moved item's expansion and
/// selection are forgotten, a current row inside moves as for a removal).
/// A row holding focus goes with its item while both places are shown; in the other cases the row
/// is parked and the view takes the focus, as when an expanding handler moves the item within a
/// parent whose children are being read.
/// If an expanding handler changes the model while a parent's children are read, they are read
/// again whole (at the root: as a reset). The rows shown before stay, with their selection and
/// current row, unless the handler reordered them, or removed one of them (also to insert it
/// again with the same id): then the selection under the parent is dropped and a current row
/// there moves to the parent.
/// The rows are complete before selectionChanged, currentChanged, expanded and collapsed run
/// for a change, so their handlers see the model's rows and may change the model; one change
/// emits selectionChanged and currentChanged at most once each. Only while an expanding handler
/// runs may the rows under the parent being read be missing. itemChanged rebinds its row.
/// A reset rebuilds from the root (keeping the remembered expansion) and clears the selection
/// and the current row; setModel also forgets the expansion.
///
/// Input (besides ItemView's): Right expands a collapsed parent, else moves to the first child;
/// Left collapses an expanded parent, else moves to the parent (D-pad left and right too). In a
/// right-to-left layout Left and Right change places, so they go the way the tree does. They
/// are declined when they would do nothing (Right on a leaf, Left on a collapsed top-level row),
/// so they bubble (spatial navigation). A press on a branch arrow (a mouse or pen Down, a touch
/// tap's release) toggles it without changing the selection or activating (a double click on
/// the arrow toggles once per press); with Alt it expands or collapses the whole subtree. A
/// double click elsewhere on a parent toggles it (setExpandOnDoubleClick, default true) and
/// emits activated; on a leaf it only emits activated.
///
/// Disabled items (TreeModel::enabled; ItemView, "Disabled rows"): their children have their own state.
/// One still opens and closes, by its branch arrow, by Left and Right when app code made it current, and
/// by a screen reader, but not by a double click. Right goes to the first enabled item inside an expanded
/// one, Left to the nearest enabled item around the current one; without one they are declined.
///
/// Drag and drop (ItemView's; drops on items are on by default): positions name a parent and a
/// child index under it; a drop into a dragged item's own subtree is refused.
class TreeView : public ItemView {
public:
    static constexpr float kBranchSize = 12;

    TreeView();

    /// Shows `model` (null clears), reading the top-level items; forgets the expansion.
    TreeView& setModel(std::shared_ptr<TreeModel> model);
    TreeModel* model() const { return model_.get(); }

    /// Expands the item (recursive: and every descendant with children). An item not shown is
    /// remembered (recursive reads its subtree). From an expanding handler, expanding the item
    /// being read is ignored. While the view is behind its model (ItemView) and the model's hasItem
    /// answers none, the item is only remembered: a recursive call opens no descendants.
    void expand(ItemKey key, bool recursive = false);
    /// Collapses the item (recursive: and every expanded descendant, read from the model). The
    /// shown descendants leave the rows and the selection, and a current row among them moves to
    /// the item.
    void collapse(ItemKey key, bool recursive = false);
    void toggle(ItemKey key);
    bool isExpanded(ItemKey key) const { return expanded_.contains(key); }

    /// The indent per level (default 16; non-finite or negative values count as 0). The
    /// effective indent is at least kBranchSize, so the branch arrow never overlaps the content
    /// (indent() returns the value set).
    TreeView& setIndent(float indent);
    float indent() const { return indent_; }
    /// Whether a double click on an item with children toggles it (default true).
    ///@{
    TreeView& setExpandOnDoubleClick(bool on) {
        expandOnDoubleClick_ = on;
        return *this;
    }
    bool expandOnDoubleClick() const { return expandOnDoubleClick_; }
    ///@}
    /// A shown item's parent (kRootItem for a top-level item) and depth; none when not shown.
    std::optional<ItemKey> parentOf(ItemKey key) const;
    std::optional<std::size_t> depthOf(ItemKey key) const;

    Signal<ItemKey> expanding, expanded, collapsed;

    /// Connects fn to expanding.
    TreeView& onExpanding(std::function<void(ItemKey)> fn) {
        expanding.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to expanded.
    TreeView& onExpanded(std::function<void(ItemKey)> fn) {
        expanded.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to collapsed.
    TreeView& onCollapsed(std::function<void(ItemKey)> fn) {
        collapsed.connect(std::move(fn));
        return *this;
    }

    std::string_view typeName() const override { return "TreeView"; }
    Role role() const override { return Role::TreeView; }
    bool handleEvent(const Event& e) override;

    /// Widget::setTooltip, returning this type for fluent chains.
    TreeView& setTooltip(std::string text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltip(RichText), returning this type for fluent chains.
    TreeView& setTooltip(RichText text) { Widget::setTooltip(std::move(text)); return *this; }
    /// Widget::setTooltipContent, returning this type for fluent chains.
    TreeView& setTooltipContent(std::function<std::unique_ptr<Widget>()> make) {
        Widget::setTooltipContent(std::move(make));
        return *this;
    }
    /// Connects fn to scrolled.
    TreeView& onScrolled(std::function<void(Vec2)> fn) {
        scrolled.connect(std::move(fn));
        return *this;
    }
    /// ItemView's setters and helpers, returning this type for fluent chains.
    ///@{
    TreeView& setSelectionMode(SelectionMode mode) { ItemView::setSelectionMode(mode); return *this; }
    TreeView& setSelection(ItemSelection s) { ItemView::setSelection(std::move(s)); return *this; }
    TreeView& clearSelection() { ItemView::clearSelection(); return *this; }
    TreeView& setRowHeight(float h) { ItemView::setRowHeight(h); return *this; }
    TreeView& setDelegate(ItemDelegate d) { ItemView::setDelegate(std::move(d)); return *this; }
    TreeView& setVisibleRows(float rows) { ItemView::setVisibleRows(rows); return *this; }
    TreeView& setEditable(bool on) { ItemView::setEditable(on); return *this; }
    TreeView& setEditOnDoubleClick(bool on) { ItemView::setEditOnDoubleClick(on); return *this; }
    TreeView& scrollToIndex(std::size_t index, RevealAlign align = RevealAlign::Nearest) {
        ItemView::scrollToIndex(index, align);
        return *this;
    }
    ///@}
    /// Gives each row a height of its own, in layout units, by its key (the item's id).
    /// An empty function: uniform rows again (rowHeight()). The function is asked once per row,
    /// from afterLayout, and again for rows that changed; ItemView's class comment has the rules,
    /// under "Rows of different heights".
    TreeView& setRowHeights(std::function<float(ItemKey)> height) {
        ItemView::setRowHeights(std::move(height));
        return *this;
    }
    /// Asks the setRowHeights function for every row again, after something but the rows' data
    /// changed their heights (a font size, a density setting).
    TreeView& refreshRowHeights() {
        ItemView::refreshRowHeights();
        return *this;
    }
    /// Measured makes each row as high as its delegate's content needs at the view's width.
    /// A row without such content has rowHeight(). ItemView's class comment has the rules, under
    /// "Measured rows". It and setRowHeights exclude each other: the last one set wins. Uniform (the
    /// default) ends Measured, not setRowHeights.
    ///@{
    TreeView& setRowSizing(RowSizing sizing) {
        ItemView::setRowSizing(sizing);
        return *this;
    }
    RowSizing rowSizing() const { return ItemView::rowSizing(); }
    ///@}
    /// ScrollArea's setters, returning this type (setKeyboardScroll has no effect on item views).
    ///@{
    TreeView& setKeyboardScroll(KeyboardScroll mode) {
        ScrollArea::setKeyboardScroll(mode);
        return *this;
    }
    TreeView& setDirections(bool horizontal, bool vertical) {
        ScrollArea::setDirections(horizontal, vertical);
        return *this;
    }
    TreeView& setScrollbarGutter(ScrollbarGutter gutter) {
        ScrollArea::setScrollbarGutter(gutter);
        return *this;
    }
    ///@}
    /// Connects fn to selectionChanged.
    TreeView& onSelectionChanged(std::function<void()> fn) {
        selectionChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to currentChanged.
    TreeView& onCurrentChanged(std::function<void(std::optional<ItemKey>)> fn) {
        currentChanged.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to activated.
    TreeView& onActivated(std::function<void(ItemKey)> fn) {
        activated.connect(std::move(fn));
        return *this;
    }
    /// ItemView's drag and drop setters and helpers, returning this type for fluent chains.
    ///@{
    TreeView& setDragEnabled(bool on) { ItemView::setDragEnabled(on); return *this; }
    TreeView& setDropEnabled(bool on) { ItemView::setDropEnabled(on); return *this; }
    TreeView& setDropOnItems(bool on) { ItemView::setDropOnItems(on); return *this; }
    TreeView& setDropFilter(std::function<DropAction(const DragEvent&, const DropPosition&)> filter) {
        ItemView::setDropFilter(std::move(filter));
        return *this;
    }
    ///@}
    /// Connects fn to dragStarting.
    TreeView& onDragStarting(std::function<void(const std::vector<ItemKey>&, DragData&, DragOptions&)> fn) {
        dragStarting.connect(std::move(fn));
        return *this;
    }
    /// Connects fn to dropped.
    TreeView& onDropped(std::function<void(const DragEvent&, const DropPosition&, DropAction)> fn) {
        dropped.connect(std::move(fn));
        return *this;
    }

protected:
    ItemKey keyAt(std::size_t index) const override;
    std::optional<std::size_t> indexOfKey(ItemKey key) const override;
    void bindItem(ViewItem& item, std::size_t index) override;
    std::size_t depthAt(std::size_t index) const override;
    float leadingInset(const ViewItem& item) const override;
    Rect branchRect(const ViewItem& item) const override;
    void afterLayout() override;
    void windowChanged(Window* old) override;
    bool handleItemKey(const KeyEvent& k) override;
    bool handleItemPress(std::size_t index, const PointerEvent& e) override;
    void itemDoubleClicked(std::size_t index) override;
    std::string itemText(std::size_t index) override;
    void itemTextInto(std::size_t index, std::string& out) override;
    void resyncRows(bool reset) override;
    /// Editing in place: the model's canEdit, commitEdit and text for column 0; no other column.
    ///@{
    bool canEditItem(ItemKey key, std::size_t column) const override;
    bool keyEnabled(ItemKey key) const override;  ///< TreeModel::enabled
    std::optional<std::string> commitItemEdit(ItemKey key, std::size_t column, std::string text) override;
    std::string editText(ItemKey key, std::size_t column) const override;
    std::optional<std::string> modelEditText(ItemKey key, std::size_t column) const override;
    std::shared_ptr<const void> keysOutliveReset() const override;
    ///@}
    /// Accessibility: a row is a TreeItem with level depth + 1, expandable when it has children
    /// (read from the model, as a bind does, when not known yet) and expanded; while enabled(),
    /// Expand on a collapsed parent and Collapse on an expanded one, which run expand(key) and
    /// collapse(key) as a press on the branch arrow does.
    void describeAccessibilityRow(std::size_t index, AccessInfo& out) const override;
    bool performAccessibilityRowAction(std::size_t index, AccessAction action, const AccessArgs& args) override;
    /// Parents and child indices (ItemView's drag and drop): the line is indented to the depth
    /// of the place.
    std::optional<DropPlace> dropPlaceAt(Vec2 point) const override;
    /// A drop of this tree's items (or of another TreeView's over the same model) into a
    /// dragged item or its subtree.
    bool refusesDrop(const DragEvent& e, const DropPosition& position) const override;

private:
    bool readingRows() const override { return rebuilding_; }
    enum class Kids : std::uint8_t { Unknown, No, Yes };
    struct Row {
        ItemKey key;
        std::uint32_t depth;
        Kids kids;  ///< hasChildren, read at bind (or known from a childCount) and cached
    };
    enum class Build { Done, Restart, Abort };
    /// A dispatch scope's view of whether user code removed the view or replaced the model.
    struct Watch {
        Window* win;
        const TreeModel* model;
    };

    bool lost(const Watch& w) const;
    /// Emits expanding(key) with `key` as the announced item (its own children signals do not
    /// disturb a build). False when the view went or the model was replaced.
    bool announce(ItemKey key, const Watch& w);
    /// What the tries of one read share (a disturbed try is followed by another).
    struct Reading {
        std::unordered_set<ItemKey> announced;  ///< emitted expanding: not again for this read
        std::unordered_set<ItemKey> parents;    ///< those whose children a try read
        /// The children `parents` had when first read (`found`: in the current try). An item
        /// that came under one of them later is late.
        std::unordered_set<ItemKey> known;
        std::vector<ItemKey> found;
        int late = 0;                 ///< late items announced
        std::vector<ItemKey> opened;  ///< the last try's: items to expand
        std::vector<ItemKey> closed;  ///< and remembered ones too late to announce: to collapse
    };
    /// A try of a read in progress, innermost first in reads_.
    struct ActiveRead {
        ActiveRead(TreeView& v, ItemKey p, const std::vector<Row>& rows)
            : view(v), outer(v.reads_), parent(p), out(rows) {
            v.reads_ = this;
        }
        ~ActiveRead() { view.reads_ = outer; }
        ActiveRead(const ActiveRead&) = delete;
        ActiveRead& operator=(const ActiveRead&) = delete;
        TreeView& view;
        ActiveRead* outer;
        ItemKey parent;
        const std::vector<Row>& out;           ///< the rows read so far
        std::unordered_set<ItemKey> reached;   ///< the keys of the first `mapped` of them
        std::size_t mapped = 0;
    };
    /// Whether a change of parent's children disturbs the reads in progress. Not when the item
    /// is being announced (a lazy model fills it), nor when no read has reached it yet (such a
    /// model gives a new folder a first child): the new children are read in their turn.
    bool disturbs(ItemKey parent);
    /// Appends the rows of parent's children [first, last) (last npos: childCount, read after
    /// announcing the parent when `announceParent`) at `depth`, depth first with the children of
    /// every expanded child (recursive: every child with children, the ones not expanded yet
    /// listed in reading.opened). parentCount receives the parent's child count when it was read.
    /// Restart when user code changed the rows or the model elsewhere meanwhile; each such try
    /// announced an item for the first time in `reading`. Changes no expansion and no row.
    Build build(ItemKey parent, std::size_t first, std::size_t last, std::uint32_t depth, bool recursive,
                bool announceParent, std::vector<Row>& out, Reading& reading, std::size_t* parentCount,
                const Watch& w);
    /// `reread`: reads the children of an expanded item again (unless a handler collapses it
    /// meanwhile), going on with that reading. The rows are complete before any signal but expanding.
    void expandImpl(ItemKey key, bool recursive, const Watch& w, Reading* reread = nullptr);
    void collapseImpl(ItemKey key, bool recursive, const Watch& w);
    /// The end of row's subtree (the first later row at its depth or above).
    std::size_t subtreeEnd(std::size_t row) const;
    /// The row where parent's child `childIndex` starts (its subtree's end past the last child).
    std::size_t childRow(std::size_t parentRow, std::uint32_t childDepth, std::size_t childIndex) const;
    /// Inserts rows at `at` and tells ItemView.
    void spliceIn(std::size_t at, std::vector<Row>&& rows);
    /// Removes rows [first, last), dropping their keys from the map (and, with `forget`, from
    /// the expansion set) and the selection. May run user code (ItemView's signals).
    /// `disturbs` false: builds in progress go on (they read these rows' items after this).
    void spliceOut(std::size_t first, std::size_t last, std::optional<std::size_t> currentTo, bool forget,
                   bool disturbs = true);
    /// The rows under a parent whose children are being read, when one of them left it: which one
    /// is not known from its index (the rows lack the items being read), and it may show again
    /// elsewhere at once, so all go before that. A key has one row at a time. The reader shows
    /// the children again. May run user code.
    void dropChildRows(ItemKey parent);
    void refreshBranch(std::size_t row);
    ViewItem::Branch branchOf(const Row& r) const;
    /// Whether row `index` has children: its cached kids, else the model's hasChildren (user
    /// code), not cached.
    bool rowHasChildren(std::size_t index) const;
    /// With `keepKeys` the selection, the current row and an open edit stay with their items.
    void rebuild(bool keepExpansion, Reading* resumed = nullptr, bool keepKeys = false);
    void changed() { ++epoch_; }
    float effectiveIndent() const { return indent_ > kBranchSize ? indent_ : kBranchSize; }
    /// The arrow key or D-pad button for right or left on the current row: towards the end of the layout
    /// it expands, else goes to the first child, and towards the start it collapses, else goes to the
    /// parent. False without a current row, or with nothing to do.
    bool arrow(bool right);

    void onInserted(ItemKey parent, std::size_t first, std::size_t n);
    void onRemoved(ItemKey parent, std::size_t first, std::size_t n);
    void onMoved(ItemKey oldParent, std::size_t oldIndex, ItemKey newParent, std::size_t newIndex);
    /// Whether `parent`'s children are shown (the root, or a shown, expanded item not being read);
    /// its row in `row` (npos for the root).
    bool childrenShown(ItemKey parent, std::size_t& row) const;
    void onChanged(ItemKey key);
    void onReset();
    /// Asks for the pruning at the next afterLayout (no user code).
    void requestPrune();
    /// Drops the keys the model no longer has (hasItem) from the expansion set, the selection and
    /// a running drag. User code (selectionChanged).
    void prune();

    std::shared_ptr<TreeModel> model_;
    bool pruneDue_ = false;
    ScopedConnection inserted_, removed_, moved_, changed_, reset_;
    std::vector<Row> rows_;
    std::unordered_set<ItemKey> expanded_;
    /// key -> row, valid for rows below validBelow_ (entries of later rows may be stale).
    mutable std::unordered_map<ItemKey, std::size_t> rowOf_;
    mutable std::size_t validBelow_ = 0;
    std::unordered_set<ItemKey> opening_;  ///< items whose expand() is reading their children
    /// Parents whose inserted children's subtrees are being read (kRootItem included).
    std::unordered_set<ItemKey> inserting_;
    bool rebuilding_ = false;  ///< rebuild is reading every row again: the old ones stand still
    std::unordered_set<ItemKey> vanished_;  ///< opening_ items the model removed meanwhile
    ActiveRead* reads_ = nullptr;           ///< the tries of reads in progress
    std::optional<ItemKey> announced_;     ///< the item whose expanding is being emitted
    std::uint64_t epoch_ = 0;              ///< bumped by every change of the rows or the model
    /// Drop lookups, memoised by ItemView::rowsGeneration (no user code): the parent and child
    /// index of the last row asked (a nearby row of the same parent is found from it), the
    /// top-level count, and the dragged rows' merged subtree spans, sorted (per drag: its data,
    /// keys and generation).
    struct PlaceMemo {
        std::uint64_t gen;
        std::size_t row;
        ItemKey parent;
        std::size_t index;
    };
    mutable std::optional<PlaceMemo> placeMemo_;
    mutable std::optional<std::pair<std::uint64_t, std::size_t>> topMemo_;
    struct RefuseMemo {
        const DragData* data;
        std::vector<ItemKey> keys;
        std::uint64_t gen;
        std::vector<std::pair<std::size_t, std::size_t>> spans;  ///< [first row, subtree end)
    };
    mutable std::optional<RefuseMemo> refuseMemo_;
    mutable std::size_t dropRowReads_ = 0;  ///< rows read by the drop lookups (tests)
    friend struct TestAccess;
    /// The parent and child index of the shown row.
    std::pair<ItemKey, std::size_t> parentAndIndex(std::size_t row) const;
    std::size_t topLevelCount() const;
    float indent_ = 16;
    bool expandOnDoubleClick_ = true;
};

/// @}

}  // namespace wb
