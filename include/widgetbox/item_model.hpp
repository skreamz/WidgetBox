#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/signal.hpp"

namespace wb {

/// @addtogroup editor
/// @{

/// Names an item: the model row for a ListModel (keys shift on insert and remove), the host's
/// stable id for a TreeModel. kRootItem is the invisible root of a tree, never a real item.
using ItemKey = std::uint64_t;
inline constexpr ItemKey kRootItem = 0;

/// A flat, indexable model. Hosts derive from it and are held by std::shared_ptr by views. The
/// model emits its signals after the change was made.
class ListModel {
public:
    virtual ~ListModel() = default;

    virtual std::size_t rowCount() const = 0;
    virtual std::string text(std::size_t row, std::size_t column) const;
    /// text(row, column) assigned to `out`. The views read the rows they show through it, and so
    /// does a view's accessibility description, on every repaint while a screen reader is active:
    /// an override that assigns (out.assign) keeps out's capacity, so scrolling and an unchanged
    /// row allocate nothing. It must answer what text does. Default: out = text(row, column), which
    /// allocates for a text longer than a short string; a subclass of StringListModel or TreeStore
    /// gets that too, unless it overrides this.
    virtual void textInto(std::size_t row, std::size_t column, std::string& out) const;
    virtual std::optional<Icon> icon(std::size_t row, std::size_t column) const;
    /// Whether the user may edit the text of this cell in place (ItemView::setEditable). Default
    /// false. Views ask it when an edit is about to start, not during layout.
    virtual bool canEdit(std::size_t row, std::size_t column) const;
    /// The text an edit of this cell starts from, for a model that shows more than the user may
    /// change ("Play  (Button)", where the name is "Play"); commitEdit is given the edited one.
    /// Default: none, which is text(row, column). Views ask it when an edit starts and, for cells
    /// that canEdit allows, on every repaint while a screen reader is active: each answer longer
    /// than a short string allocates there, unlike textInto's.
    virtual std::optional<std::string> editText(std::size_t row, std::size_t column) const;
    /// The user's new text for a cell. Accept it by storing it, emitting the usual change signal
    /// (rowsChanged) and returning std::nullopt; refuse it by returning a message for the user,
    /// changing nothing. Default: refuses with "This item cannot be edited."; for that text,
    /// or an empty message, a view shows StringId::ItemNotEditable of its Context::strings.
    virtual std::optional<std::string> commitEdit(std::size_t row, std::size_t column, std::string text);
    /// Whether the user can select, activate, edit and drag this row (default true); ItemView, "Disabled
    /// rows", says what a view does with one that is disabled. Emit rowsChanged when an answer changes.
    /// It should only answer: views ask it when they show a row and when the user does something with
    /// one, and for every row of the range in Select All and in each Shift+click or Shift+arrow, so it
    /// has to be cheap. A view that lost its current row asks from within rowsRemoved: answer for the
    /// rows as they are after the change.
    virtual bool enabled(std::size_t row) const;

    Signal<std::size_t, std::size_t> rowsInserted;  ///< first, count
    Signal<std::size_t, std::size_t> rowsRemoved;   ///< first, count
    Signal<std::size_t, std::size_t> rowsChanged;   ///< first, count
    Signal<> reset;                                 ///< everything may have changed
    /// first, count, to: the rows [first, first + count) moved as a block, and the first of them
    /// is now row `to` (counted after they left their old place, as TreeModel::childMoved counts).
    /// Emitted once, after the move. The views keep the selection, the current row and focus on
    /// the same data. A model that never emits it reports a move as rowsRemoved and rowsInserted
    /// (the moved rows are then new rows) or as reset.
    Signal<std::size_t, std::size_t, std::size_t> rowsMoved;
};

/// A list of strings (column 0).
class StringListModel : public ListModel {
public:
    StringListModel() = default;
    explicit StringListModel(std::vector<std::string> rows);

    std::size_t rowCount() const override { return rows_.size(); }
    std::string text(std::size_t row, std::size_t column) const override;
    /// In a subclass this is `out = text(row, column)`, the subclass's own text, so that overriding
    /// text alone is enough. So text must not call it, and an override of it that adds to the
    /// stored text must not start from it: read the row with at() or StringListModel::text.
    void textInto(std::size_t row, std::size_t column, std::string& out) const override;
    /// True for column 0 of every row (a view still has to opt in: ItemView::setEditable).
    bool canEdit(std::size_t row, std::size_t column) const override;
    /// set(row, text), which emits rowsChanged. Accepts any text, empty included.
    std::optional<std::string> commitEdit(std::size_t row, std::size_t column, std::string text) override;
    /// As setEnabled left it; true for every other row.
    bool enabled(std::size_t row) const override;

    void setRows(std::vector<std::string> rows);  ///< emits reset; every row is enabled again
    /// Whether the user can use the row (default true). It stays with the row's text through insert,
    /// remove, move and set. Emits rowsChanged when it changes. Throws std::out_of_range for a row that
    /// does not exist.
    void setEnabled(std::size_t row, bool on);
    /// Inserts before `row`; a row past the end appends (as remove clamps).
    void insert(std::size_t row, std::string text);
    /// Removes up to `count` rows from `row`, clamped to the rows that exist. Nothing to remove
    /// (count 0 or row past the end) emits nothing.
    void remove(std::size_t row, std::size_t count = 1);
    /// Moves up to `count` rows from `first`, keeping their order, so that the first of them ends
    /// at row `to`, counted after they left their old place. `count` is clamped to the rows that
    /// exist and `to` to the rows left. Emits rowsMoved once, after the move; nothing to move
    /// (count 0 or first past the end) or `to == first` emits nothing.
    void move(std::size_t first, std::size_t count, std::size_t to);
    /// Moves any set of rows together to one place, in list order, as a drop does: `rows` are the
    /// dragged keys (DraggedItems::keys) and `gap` is DropPosition::index, the row they go before,
    /// both counted before anything moves. The order of `rows` does not matter; repeats and rows
    /// that do not exist are ignored; a gap past the end appends. A sorted table's drop index is a
    /// view index: map it with ItemView::keyOfIndex first.
    ///
    /// Emits rowsMoved once per block of neighbours, each after its own move(), and nothing for a
    /// block that is already in place. If a handler inserts, removes, moves or resets rows meanwhile
    /// the rows still to move may be others by then, so it stops there; the moves made stand, as
    /// they do when a handler throws. A handler may also destroy the model.
    ///
    /// Each block costs a move of the rows between and an update of every view of the model, and in
    /// a sorted TableView a sort as well. That is little for the few blocks a user picks. In a list
    /// of 100 000 rows, thousands of scattered ones can take seconds, and in a sorted table a
    /// hundred already do. For those, setRows with the new order is faster, but resets the views.
    void moveRows(std::span<const ItemKey> rows, std::size_t gap);
    /// Throws std::out_of_range for a row that does not exist (there is nothing to clamp to).
    void set(std::size_t row, std::string text);
    /// Throws std::out_of_range for a row that does not exist.
    const std::string& at(std::size_t row) const;

private:
    std::vector<std::string> rows_;
    std::vector<bool> disabled_;  ///< per row; empty until one is disabled
    /// Counts the changes that give rows new numbers. Shared with a running moveRows, which reads it
    /// after each step.
    std::shared_ptr<std::uint64_t> renumbered_ = std::make_shared<std::uint64_t>(0);
};

/// A hierarchical model. Item keys are stable ids; kRootItem names the invisible root whose
/// children are the top-level items. Signals are emitted after the change.
class TreeModel {
public:
    virtual ~TreeModel() = default;

    virtual std::size_t childCount(ItemKey parent) const = 0;
    virtual ItemKey child(ItemKey parent, std::size_t index) const = 0;
    virtual bool hasChildren(ItemKey item) const { return childCount(item) > 0; }
    virtual std::string text(ItemKey item, std::size_t column) const;
    /// text(item, column) assigned to `out` (as ListModel::textInto). Default: out = text(...).
    virtual void textInto(ItemKey item, std::size_t column, std::string& out) const;
    virtual std::optional<Icon> icon(ItemKey item, std::size_t column) const;
    /// Whether the user may edit this text in place (as ListModel::canEdit). Default false.
    virtual bool canEdit(ItemKey item, std::size_t column) const;
    /// The text an edit starts from (as ListModel::editText). Default: none, which is
    /// text(item, column). Asked on every repaint while a screen reader is active, where a long
    /// answer allocates.
    virtual std::optional<std::string> editText(ItemKey item, std::size_t column) const;
    /// The user's new text (as ListModel::commitEdit, with itemChanged as the change signal).
    virtual std::optional<std::string> commitEdit(ItemKey item, std::size_t column, std::string text);
    /// Whether the user can select, activate, edit and drag this item (as ListModel::enabled, with
    /// itemChanged as the change signal). A disabled item still opens and closes, and says nothing
    /// about its children. A view may ask from within childrenRemoved: a model that removes several
    /// items before it signals may then be asked about one that is already gone, and has to answer for
    /// it too (any answer does). Default true.
    virtual bool enabled(ItemKey item) const;
    /// Whether the model still has `key` (kRootItem: true). The default cannot tell (nullopt); a
    /// model that answers lets a TreeView drop the keys of removed items it never showed from its
    /// expansion set and selection, and a running drag drop them. Cheap, no side effects (it may
    /// be asked for every remembered key after a removal).
    virtual std::optional<bool> hasItem(ItemKey key) const {
        (void)key;
        return std::nullopt;
    }

    Signal<ItemKey, std::size_t, std::size_t> childrenInserted;  ///< parent, first, count
    Signal<ItemKey, std::size_t, std::size_t> childrenRemoved;   ///< parent, first, count
    /// An item moved with its subtree: old parent, old index, new parent, new index (counted
    /// after the item left its old place). Emitted once, after the move. A view keeps the moved
    /// item's expansion and selection. Models that report a move as childrenRemoved then
    /// childrenInserted still work, but views treat it as a removal (the item's expansion and
    /// selection are forgotten) followed by an insertion.
    Signal<ItemKey, std::size_t, ItemKey, std::size_t> childMoved;
    Signal<ItemKey> itemChanged;
    Signal<> reset;
};

/// A ready-made tree of text items (column 0). Ids start at 1 and are never reused. Lookups are
/// hash-based; indexOf is O(1) amortised (appends keep it valid, an insert or removal re-numbers
/// the later siblings on the next query), and removing a subtree costs its size plus a shift of
/// the removed item's later siblings.
///
/// Re-entrancy: every signal is emitted after its change completed, so handlers see a consistent
/// store and may mutate it (remove the item a childMoved reports, add siblings, move again). A
/// handler that throws leaves the change made (move(): the item at its new place). add() leaves
/// the store unchanged if it throws before its signal; move() allocates before it changes
/// anything, so an allocation failure leaves the item where it was. moveItems() is a move() per
/// item, so its handlers see each item arrive; keys stay valid whatever a handler does, so it goes
/// on after a change (see there).
/// Handler order: handlers run in connection order, and a handler that mutates the store emits
/// the nested signals before later handlers see the first one. A view (TreeView) keeps its rows
/// in step with the signals in the order it receives them, so connect the views to the store
/// before any handler that mutates it from a signal; otherwise a view may get the nested signal
/// (a childrenRemoved at the new place) while its rows still show the old one.
///
/// Unknown keys: add throws std::invalid_argument for an unknown parent (it cannot create the
/// item); remove, setText and setIcon ignore an unknown key and kRootItem (removing something
/// already gone is harmless), and so does setEnabled; move returns false; parentOf and indexOf
/// return nullopt (as they do for kRootItem, which has no parent).
class TreeStore : public TreeModel {
public:
    /// index past the end (the default) appends.
    ItemKey add(ItemKey parent, std::string text, std::optional<Icon> icon = std::nullopt,
                std::size_t index = static_cast<std::size_t>(-1));
    /// Removes the item and its subtree; emits childrenRemoved once.
    void remove(ItemKey item);
    /// Moves the item (with its subtree) under newParent at index (clamped, counted after the
    /// item left its old place). False when newParent is the item or inside it, or either key is
    /// unknown. Emits childMoved once, after the move (nothing when the item is already there).
    bool move(ItemKey item, ItemKey newParent, std::size_t index);
    /// Moves any set of items (with their subtrees) together under newParent, in tree order, as a
    /// drop does: `items` are the dragged keys (DraggedItems::keys) and `index` is
    /// DropPosition::index, the child of newParent they go before, counted before anything moves
    /// (past the end appends). The order of `items` does not matter; repeats, unknown keys and
    /// kRootItem are ignored, and an item inside another listed one stays in it. False, with
    /// nothing moved, when newParent is unknown, or is a listed item or inside one.
    ///
    /// Emits childMoved once per item that changes place, the last item first, each after its own
    /// move(). A handler may change the store: an item it removed, or that move() would refuse by
    /// then, is skipped, and the others still go before the item placed last (before the next one
    /// still there when that is gone). When a handler throws the moves made stand. A handler may
    /// also destroy the store.
    bool moveItems(std::span<const ItemKey> items, ItemKey newParent, std::size_t index);
    void setText(ItemKey item, std::string text);
    void setIcon(ItemKey item, std::optional<Icon> icon);
    /// Whether the user can use the item (default true); its children have their own. Emits itemChanged
    /// when it changes.
    void setEnabled(ItemKey item, bool on);

    bool contains(ItemKey item) const;  ///< false for kRootItem
    /// The item's parent (kRootItem for a top-level item); nullopt for an unknown key or kRootItem.
    std::optional<ItemKey> parentOf(ItemKey item) const;
    /// The item's index among its parent's children; nullopt for an unknown key or kRootItem.
    std::optional<std::size_t> indexOf(ItemKey item) const;
    std::size_t size() const { return nodes_.size() - 1; }  // items, not counting the root

    std::size_t childCount(ItemKey parent) const override;
    ItemKey child(ItemKey parent, std::size_t index) const override;
    std::string text(ItemKey item, std::size_t column) const override;
    /// In a subclass this is `out = text(item, column)`, as StringListModel::textInto, with the
    /// same rule: read the stored text with TreeStore::text.
    void textInto(ItemKey item, std::size_t column, std::string& out) const override;
    std::optional<Icon> icon(ItemKey item, std::size_t column) const override;
    /// True for column 0 of every item (a view still has to opt in: ItemView::setEditable).
    bool canEdit(ItemKey item, std::size_t column) const override;
    /// setText(item, text), which emits itemChanged. Accepts any text, empty included.
    std::optional<std::string> commitEdit(ItemKey item, std::size_t column, std::string text) override;
    /// As setEnabled left it; true for an unknown key.
    bool enabled(ItemKey item) const override;
    /// contains(key) or kRootItem.
    std::optional<bool> hasItem(ItemKey key) const override;

private:
    struct Node {
        ItemKey parent = kRootItem;
        std::string text;
        std::optional<Icon> icon;
        std::vector<ItemKey> children;
        /// This node's index in its parent's children; valid when < the parent's validPrefix.
        mutable std::size_t index = 0;
        /// children[0, validPrefix) have a correct `index`.
        mutable std::size_t validPrefix = 0;
        bool enabled = true;
    };
    friend struct TestAccess;

    void eraseSubtree(ItemKey item);  ///< detaches, then erases the nodes

    /// indexOf for an item known to be in the store (re-indexes its siblings as needed).
    std::size_t indexIn(ItemKey item) const;
    void attach(ItemKey item, ItemKey parent, std::size_t index);
    void detach(ItemKey item);

    std::unordered_map<ItemKey, Node> nodes_{{kRootItem, Node{}}};
    ItemKey next_ = 1;
    mutable std::size_t renumbered_ = 0;  ///< nodes re-indexed by indexIn (tests)
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);  ///< watched by a running moveItems
};

/// @}

}  // namespace wb
