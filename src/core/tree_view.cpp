// TreeView: an ItemView over a TreeModel's shown items, flattened depth first.
#include "widgetbox/tree_view.hpp"

#include <algorithm>
#include <cmath>

#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"

namespace wb {

namespace {

// How many late items (added by expanding handlers under parents already read) one read
// announces: handlers that keep adding more would otherwise never let it end.
constexpr int kMaxLate = 4;

// A dispatch scope for an entry point that may run user code, so a removal it asks for waits
// until the entry point returned (the caller touches nothing after the scope ends).
struct Scope {
    std::optional<Context::DispatchGuard> guard;
    explicit Scope(const Widget& w) {
        if (Context* c = w.context()) guard.emplace(*c);
    }
};

// A flag set for a scope.
struct FlagScope {
    bool& flag;
    explicit FlagScope(bool& f) : flag(f) { flag = true; }
    ~FlagScope() { flag = false; }
    FlagScope(const FlagScope&) = delete;
    FlagScope& operator=(const FlagScope&) = delete;
};

}  // namespace

TreeView::TreeView() : ItemView("TreeRow") { ItemView::setDropOnItems(true); }

// ---- Model ----

TreeView& TreeView::setModel(std::shared_ptr<TreeModel> model) {
    // Disconnected before the old model may go with the last reference.
    inserted_.disconnect();
    removed_.disconnect();
    moved_.disconnect();
    changed_.disconnect();
    reset_.disconnect();
    model_ = std::move(model);
    // The reads in progress are the old model's: they stop, and its ids may name other items now.
    inserting_.clear();
    opening_.clear();
    vanished_.clear();
    if (model_) {
        watchModel(model_->childrenInserted, model_->childrenRemoved, model_->childMoved, model_->reset);
        inserted_ = model_->childrenInserted.connect([this](ItemKey p, std::size_t f, std::size_t n) {
            const Scope scope(*this);
            if (modelSignalled(ModelSignal::Inserted)) onInserted(p, f, n);
            else changed();  // a read in progress starts again
        });
        removed_ = model_->childrenRemoved.connect([this](ItemKey p, std::size_t f, std::size_t n) {
            const Scope scope(*this);
            if (modelSignalled(ModelSignal::Removed)) onRemoved(p, f, n);
            else changed();  // a read in progress starts again
        });
        moved_ = model_->childMoved.connect([this](ItemKey op, std::size_t oi, ItemKey np, std::size_t ni) {
            const Scope scope(*this);
            if (modelSignalled(ModelSignal::Moved)) onMoved(op, oi, np, ni);
            else changed();  // a read in progress starts again
        });
        changed_ = model_->itemChanged.connect([this](ItemKey k) { onChanged(k); });
        reset_ = model_->reset.connect([this] {
            const Scope scope(*this);
            if (modelSignalled(ModelSignal::Reset)) onReset();
            else changed();  // a read in progress starts again
        });
    } else {
        unwatchModel();
    }
    const Scope scope(*this);
    rebuild(false);
    return *this;
}

void TreeView::requestPrune() {
    if (!model_) return;
    pruneDue_ = true;
    doubtKeptHeights();
    if (window()) requestAfterLayout();  // idempotent: asked again even when already due
}

void TreeView::windowChanged(Window* old) {
    ItemView::windowChanged(old);
    if (pruneDue_ && window()) requestAfterLayout();  // a removal that arrived without a window
}

void TreeView::afterLayout() {
    ItemView::afterLayout();
    if (!pruneDue_ || !window() || removalPendingFor(*this)) return;
    pruneDue_ = false;
    prune();
}

void TreeView::prune() {
    if (!model_) return;
    const Scope scope(*this);
    const Watch w{window(), model_.get()};
    const TreeModel& m = *model_;
    if (m.hasItem(kRootItem) != std::optional<bool>(true)) {  // the model cannot tell
        pruneKeptHeights({});
        return;
    }
    pruneKeptHeights([&](ItemKey k) { return m.hasItem(k) != std::optional<bool>(false); });
    std::vector<ItemKey> gone;
    for (const ItemKey k : expanded_)
        if (m.hasItem(k) == std::optional<bool>(false)) gone.push_back(k);
    for (const ItemKey k : gone) expanded_.erase(k);
    if (!gone.empty()) changed();
    std::vector<ItemKey> missing;
    ItemSelection sel = selection();
    for (const auto& r : selection().ranges())
        for (ItemKey k = r.first;; ++k) {
            if (m.hasItem(k) == std::optional<bool>(false)) {
                sel.remove(k, k);
                missing.push_back(k);
            }
            if (k == r.last) break;
        }
    for (const ItemKey k : draggedKeys())
        if (m.hasItem(k) == std::optional<bool>(false)) missing.push_back(k);
    dragKeysRemoved(missing);
    if (!missing.empty() && sel != selection()) {
        setSelection(std::move(sel));  // selectionChanged once (user code)
        if (lost(w)) return;
    }
}

void TreeView::onReset() {
    requestPrune();
    const Scope scope(*this);
    rebuild(true);
}

void TreeView::resyncRows(bool reset) {
    if (reset) {
        onReset();
        return;
    }
    // Changes were heard out of order or not at all. The ids still name the same items, so what is
    // selected, current and edited stays; indices in the signals' arguments say nothing now.
    requestPrune();
    const Scope scope(*this);
    if (!rebuilding_) rebuild(true, nullptr, true);  // else that read starts again (changed())
}

void TreeView::rebuild(bool keepExpansion, Reading* resumed, bool keepKeys) {
    if (!keepExpansion) expanded_.clear();
    changed();
    const Watch w{window(), model_.get()};
    std::vector<Row> out;
    Reading own;
    Reading& reading = resumed ? *resumed : own;
    if (model_) {
        for (;;) {
            out.clear();
            // The old rows stand as they are while the new ones are read: the model's signals
            // about them only disturb the read.
            const Build b = [&] {
                const FlagScope flag(rebuilding_);
                return build(kRootItem, 0, npos, 0, false, false, out, reading, nullptr, w);
            }();
            if (model_.get() != w.model) return;  // a handler replaced the model (and rebuilt)
            if (b != Build::Restart) break;
        }
    }
    std::erase_if(reading.closed, [&](ItemKey k) { return expanded_.erase(k) == 0; });
    rows_ = std::move(out);
    rowOf_.clear();
    validBelow_ = 0;
    changed();
    // Either may run user code (the signals).
    if (keepKeys) itemsReordered(rows_.size());
    else itemsReset(rows_.size());
    for (const ItemKey k : reading.closed) {
        if (lost(w)) return;
        collapsed.emit(k);  // user code
    }
}

void TreeView::onInserted(ItemKey parent, std::size_t first, std::size_t n) {
    if (n == 0 || !model_) return;
    const Scope scope(*this);
    if (disturbs(parent)) changed();
    if (rebuilding_) return;
    // Under a parent whose inserted children are being read, the rows lack them: the reader
    // reads the parent again whole.
    if (inserting_.contains(parent)) return;
    std::size_t prow = npos;
    std::uint32_t depth = 0;
    if (parent != kRootItem) {
        const auto r = indexOfKey(parent);
        if (!r) return;  // not shown
        prow = *r;
        depth = rows_[prow].depth + 1;
        rows_[prow].kids = Kids::Yes;
        if (!expanded_.contains(parent) || opening_.contains(parent)) {
            refreshBranch(prow);  // collapsed: only the arrow
            return;
        }
        refreshBranch(prow);
    }
    const Watch w{window(), model_.get()};
    const std::shared_ptr<TreeModel> m = model_;
    std::vector<Row> out;
    Reading reading;
    const std::uint64_t epoch = epoch_;
    inserting_.insert(parent);
    const Build b = build(parent, first, first + n, depth, false, false, out, reading, nullptr, w);
    inserting_.erase(parent);
    if (b == Build::Abort || lost(w)) return;
    if (b == Build::Restart || epoch_ != epoch) {
        // User code changed the rows while the new children's subtrees were read: the parent's
        // shown subtree is read again whole.
        if (parent == kRootItem) {
            rebuild(true, &reading);
            return;
        }
        if (indexOfKey(parent) && expanded_.contains(parent)) expandImpl(parent, false, w, &reading);
        return;
    }
    // Nothing changed since: `prow` and `first` hold. Where child `first` starts: an append goes
    // after the parent's subtree.
    const std::size_t total = m->childCount(parent);
    std::size_t at;
    if (first + n >= total) at = parent == kRootItem ? rows_.size() : subtreeEnd(prow);
    else at = childRow(prow, depth, first);
    spliceIn(at, std::move(out));
}

void TreeView::onRemoved(ItemKey parent, std::size_t first, std::size_t n) {
    if (n == 0) return;
    requestPrune();
    const Scope scope(*this);
    // An item being opened that is not shown may be among the removed or below them: the reader
    // starts again and asks the model for it.
    const auto hidden = [this](ItemKey k) { return rebuilding_ || !indexOfKey(k); };
    if (disturbs(parent) || std::ranges::any_of(opening_, hidden)) changed();
    if (rebuilding_) return;
    if (inserting_.contains(parent)) {
        dropChildRows(parent);  // read again whole by the inserter
        return;
    }
    std::size_t prow = npos;
    std::uint32_t depth = 0;
    if (parent != kRootItem) {
        const auto r = indexOfKey(parent);
        if (!r) return;  // not shown: the removed ids cannot be known
        prow = *r;
        depth = rows_[prow].depth + 1;
        if (!expanded_.contains(parent) || opening_.contains(parent)) {
            // Collapsed: whether it still has children is read at its next bind.
            rows_[prow].kids = Kids::Unknown;
            itemsChanged(prow, 1);
            if (opening_.contains(parent)) dropChildRows(parent);  // being read again whole
            return;
        }
    }
    const std::size_t end = parent == kRootItem ? rows_.size() : subtreeEnd(prow);
    const std::size_t a = childRow(prow, depth, first);
    std::size_t b = a;
    for (std::size_t k = 0; k < n && b < end && rows_[b].depth == depth; ++k) b = subtreeEnd(b);
    if (prow != npos && a == prow + 1 && b == end) {
        rows_[prow].kids = Kids::No;  // no child left
        refreshBranch(prow);
    }
    if (b > a) spliceOut(a, b, std::nullopt, true);
}

void TreeView::dropChildRows(ItemKey parent) {
    std::size_t first = 0, last = rows_.size();
    std::optional<std::size_t> currentTo;
    if (parent != kRootItem) {
        const auto r = indexOfKey(parent);
        if (!r) return;
        first = *r + 1;
        last = subtreeEnd(*r);
        currentTo = *r;
    }
    // The announced item's own children disturb no build (a lazy model may refill them).
    spliceOut(first, last, currentTo, false, announced_ != parent);
}

bool TreeView::childrenShown(ItemKey parent, std::size_t& row) const {
    row = npos;
    if (parent == kRootItem) return true;
    const auto r = indexOfKey(parent);
    if (!r) return false;
    row = *r;
    return expanded_.contains(parent) && !opening_.contains(parent);
}

void TreeView::onMoved(ItemKey oldParent, std::size_t oldIndex, ItemKey newParent, std::size_t newIndex) {
    if (!model_) return;
    const Scope scope(*this);
    if (disturbs(oldParent) || disturbs(newParent)) changed();
    if (rebuilding_) return;
    std::size_t oldRow = npos, newRow = npos;
    const bool oldShown = childrenShown(oldParent, oldRow);
    // Children inserted under a parent being read show once its reader is done.
    const bool newShown = childrenShown(newParent, newRow) && !inserting_.contains(newParent);
    // The moved subtree's rows [a, b), when the old place is shown.
    std::size_t a = npos, b = npos;
    if (inserting_.contains(oldParent) || opening_.contains(oldParent)) {
        // The rows under a parent being read lack the items being read, so the index says
        // nothing: the item's own row does, if it has one there.
        if (const auto r = indexOfKey(model_->child(newParent, newIndex))) {
            a = *r;
            b = subtreeEnd(a);
        }
    } else if (oldShown) {
        const std::uint32_t depth = oldRow == npos ? 0 : rows_[oldRow].depth + 1;
        const std::size_t end = oldRow == npos ? rows_.size() : subtreeEnd(oldRow);
        const std::size_t at = childRow(oldRow, depth, oldIndex);
        if (at < end && rows_[at].depth == depth) {
            a = at;
            b = subtreeEnd(at);
        }
    }
    // The old parent's arrow (computed on the rows before the move): a shown parent losing its
    // only shown child has none left; a collapsed one is read again at its next bind.
    if (oldRow != npos) {
        if (!oldShown) rows_[oldRow].kids = Kids::Unknown;
        else if (a == oldRow + 1 && b == subtreeEnd(oldRow) && newParent != oldParent) rows_[oldRow].kids = Kids::No;
        refreshBranch(oldRow);
    }
    if (newRow != npos) {
        rows_[newRow].kids = Kids::Yes;
        refreshBranch(newRow);
    }
    if (a == npos) {
        // The old place is not shown: the item shows as an insertion where it lands.
        if (newShown) onInserted(newParent, newIndex, 1);
        return;
    }
    const std::size_t n = b - a;
    if (!newShown) {
        // Only the old place is shown: the rows leave, nothing is forgotten (expansion and
        // selection stay for when the item shows again). A current row inside moves to the new
        // parent's row when it is shown.
        std::optional<std::size_t> currentTo;
        if (newRow != npos) currentTo = newRow < a ? newRow : newRow - n;
        for (std::size_t i = a; i < b; ++i) rowOf_.erase(rows_[i].key);
        rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(a), rows_.begin() + static_cast<std::ptrdiff_t>(b));
        validBelow_ = std::min(validBelow_, a);
        if (announced_ != oldParent || announced_ != newParent) changed();
        keepRowHeights(a, n);
        itemsRemoved(a, n, {}, currentTo);  // may run user code (the signals)
        return;
    }
    // Both places shown: the subtree's rows move, with their depths, and ItemView finds the
    // current row, the anchor and the presses again by key.
    std::vector<Row> moving(rows_.begin() + static_cast<std::ptrdiff_t>(a), rows_.begin() + static_cast<std::ptrdiff_t>(b));
    rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(a), rows_.begin() + static_cast<std::ptrdiff_t>(b));
    validBelow_ = std::min(validBelow_, a);
    // The new parent's row is outside the moved subtree (move refuses a move into it).
    const std::size_t prow = newRow == npos ? npos : newRow < a ? newRow : newRow - n;
    const std::uint32_t depth = prow == npos ? 0 : rows_[prow].depth + 1;
    const std::int64_t shift = static_cast<std::int64_t>(depth) - static_cast<std::int64_t>(moving.front().depth);
    for (Row& r : moving) r.depth = static_cast<std::uint32_t>(static_cast<std::int64_t>(r.depth) + shift);
    const std::size_t at = childRow(prow, depth, newIndex);
    rows_.insert(rows_.begin() + static_cast<std::ptrdiff_t>(at), moving.begin(), moving.end());
    validBelow_ = std::min(validBelow_, std::min(a, at));
    changed();
    rowsWillMove(a, n);
    itemsReordered(rows_.size());  // may run user code (the signals)
}

void TreeView::onChanged(ItemKey key) {
    const auto r = indexOfKey(key);
    if (!r) {
        forgetKeptHeight(key);
        return;
    }
    rows_[*r].kids = Kids::Unknown;
    rowHeightsChanged(*r, 1);
    itemsChanged(*r, 1);
}

// ---- Rows ----

ItemKey TreeView::keyAt(std::size_t index) const { return index < rows_.size() ? rows_[index].key : kRootItem; }

std::size_t TreeView::depthAt(std::size_t index) const { return index < rows_.size() ? rows_[index].depth : 0; }

std::optional<std::size_t> TreeView::indexOfKey(ItemKey key) const {
    auto valid = [&](std::size_t i) { return i < rows_.size() && rows_[i].key == key; };
    if (auto it = rowOf_.find(key); it != rowOf_.end() && it->second < validBelow_ && valid(it->second))
        return it->second;
    if (validBelow_ < rows_.size()) {
        // The rows from the first one a change moved are mapped again (once per batch).
        for (std::size_t i = validBelow_; i < rows_.size(); ++i) rowOf_[rows_[i].key] = i;
        validBelow_ = rows_.size();
        if (auto it = rowOf_.find(key); it != rowOf_.end() && valid(it->second)) return it->second;
    }
    return std::nullopt;
}

std::size_t TreeView::subtreeEnd(std::size_t row) const {
    const std::uint32_t d = rows_[row].depth;
    std::size_t i = row + 1;
    while (i < rows_.size() && rows_[i].depth > d) ++i;
    return i;
}

std::size_t TreeView::childRow(std::size_t parentRow, std::uint32_t childDepth, std::size_t childIndex) const {
    const std::size_t begin = parentRow == npos ? 0 : parentRow + 1;
    const std::size_t end = parentRow == npos ? rows_.size() : subtreeEnd(parentRow);
    std::size_t seen = 0;
    for (std::size_t i = begin; i < end; ++i) {
        if (rows_[i].depth != childDepth) continue;
        if (seen == childIndex) return i;
        ++seen;
    }
    return end;
}

void TreeView::spliceIn(std::size_t at, std::vector<Row>&& rows) {
    if (rows.empty()) return;
    at = std::min(at, rows_.size());
    const std::size_t n = rows.size();
    rows_.insert(rows_.begin() + static_cast<std::ptrdiff_t>(at), rows.begin(), rows.end());
    validBelow_ = std::min(validBelow_, at);
    changed();
    itemsInserted(at, n);
}

void TreeView::spliceOut(std::size_t first, std::size_t last, std::optional<std::size_t> currentTo, bool forget,
                         bool disturbs) {
    if (first >= last) return;
    std::vector<ItemKey> keys;
    keys.reserve(last - first);
    for (std::size_t i = first; i < last; ++i) {
        keys.push_back(rows_[i].key);
        rowOf_.erase(rows_[i].key);
        if (forget) {
            expanded_.erase(rows_[i].key);
            if (opening_.contains(rows_[i].key)) vanished_.insert(rows_[i].key);
        }
    }
    rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(first), rows_.begin() + static_cast<std::ptrdiff_t>(last));
    validBelow_ = std::min(validBelow_, first);
    if (disturbs) changed();
    if (!forget) keepRowHeights(first, last - first);
    if (forget) dragKeysRemoved(keys);  // gone from the model (a collapse keeps them)
    itemsRemoved(first, last - first, keys, currentTo);  // may run user code (the signals)
}

ViewItem::Branch TreeView::branchOf(const Row& r) const {
    if (r.kids != Kids::Yes) return ViewItem::Branch::Leaf;
    return expanded_.contains(r.key) ? ViewItem::Branch::Expanded : ViewItem::Branch::Collapsed;
}

void TreeView::refreshBranch(std::size_t row) {
    if (row >= rows_.size()) return;
    ViewItem* it = itemAt(row);
    if (!it) return;
    if (rows_[row].kids == Kids::Unknown) itemsChanged(row, 1);  // read at the rebind
    else setItemBranch(*it, branchOf(rows_[row]));
}

std::optional<ItemKey> TreeView::parentOf(ItemKey key) const {
    const auto r = indexOfKey(key);
    if (!r) return std::nullopt;
    const std::uint32_t d = rows_[*r].depth;
    if (d == 0) return kRootItem;
    for (std::size_t i = *r; i-- > 0;)
        if (rows_[i].depth == d - 1) return rows_[i].key;
    return kRootItem;
}

std::optional<std::size_t> TreeView::depthOf(ItemKey key) const {
    const auto r = indexOfKey(key);
    if (!r) return std::nullopt;
    return rows_[*r].depth;
}

// ---- Building ----

bool TreeView::lost(const Watch& w) const {
    return window() != w.win || removalPendingFor(*this) || model_.get() != w.model;
}

bool TreeView::announce(ItemKey key, const Watch& w) {
    const std::optional<ItemKey> saved = announced_;
    announced_ = key;
    expanding.emit(key);  // user code (the view stays alive: removals are deferred)
    announced_ = saved;
    return !lost(w);
}

bool TreeView::disturbs(ItemKey parent) {
    if (announced_ == parent) return false;
    if (!reads_) return true;
    for (ActiveRead* r = reads_; r; r = r->outer) {
        for (; r->mapped < r->out.size(); ++r->mapped) r->reached.insert(r->out[r->mapped].key);
        if (parent == r->parent || r->reached.contains(parent)) return true;
    }
    return false;
}

TreeView::Build TreeView::build(ItemKey parent, std::size_t first, std::size_t last, std::uint32_t depth,
                                bool recursive, bool announceParent, std::vector<Row>& out, Reading& reading,
                                std::size_t* parentCount, const Watch& w) {
    const std::shared_ptr<TreeModel> m = model_;
    if (!m) return Build::Abort;
    const std::uint64_t epoch = epoch_;
    const ActiveRead active(*this, parent, out);
    reading.opened.clear();
    reading.closed.clear();
    reading.known.insert(reading.found.begin(), reading.found.end());
    reading.found.clear();
    if (announceParent && reading.announced.insert(parent).second) {
        if (!announce(parent, w)) return Build::Abort;
        if (epoch_ != epoch) return Build::Restart;
    }
    struct Frame {
        std::vector<ItemKey> kids;
        std::size_t next;
        std::uint32_t depth;
        bool again;  ///< an earlier try read these children too
    };
    std::vector<Frame> stack;
    // Reads the keys of p's children [from, to). No user code runs between them, so they are one
    // state of the model.
    const auto push = [&](ItemKey p, std::size_t from, std::size_t to, std::uint32_t d, bool whole) {
        Frame f{{}, 0, d, whole && !reading.parents.insert(p).second};
        f.kids.reserve(to - from);
        for (std::size_t i = from; i < to; ++i) f.kids.push_back(m->child(p, i));
        if (whole && !f.again) reading.found.insert(reading.found.end(), f.kids.begin(), f.kids.end());
        stack.push_back(std::move(f));
    };
    const bool whole = last == npos;
    if (whole) {
        last = m->childCount(parent);
        if (parentCount) *parentCount = last;
    }
    push(parent, first, last, depth, whole);
    while (!stack.empty()) {
        Frame& f = stack.back();
        if (f.next >= f.kids.size()) {
            stack.pop_back();
            continue;
        }
        const ItemKey c = f.kids[f.next++];
        const std::uint32_t d = f.depth;  // f dies with a push
        out.push_back({c, d, Kids::Unknown});
        const bool remembered = expanded_.contains(c);
        if (!remembered && !recursive) continue;
        if (!remembered && !m->hasChildren(c)) {
            out.back().kids = Kids::No;
            continue;
        }
        const std::size_t at = out.size() - 1;
        if (!reading.announced.contains(c)) {
            if (f.again && !reading.known.contains(c)) {
                if (reading.late >= kMaxLate) {
                    // Never shown open without its expanding: it stays collapsed.
                    if (remembered) reading.closed.push_back(c);
                    continue;
                }
                ++reading.late;
            }
            reading.announced.insert(c);
            if (!announce(c, w)) return Build::Abort;
            if (epoch_ != epoch) return Build::Restart;
        }
        const std::size_t n = m->childCount(c);
        out[at].kids = n > 0 ? Kids::Yes : Kids::No;
        if (!remembered && n > 0) reading.opened.push_back(c);
        push(c, 0, n, d + 1, true);
    }
    return Build::Done;
}

// ---- Expanding and collapsing ----

void TreeView::expand(ItemKey key, bool recursive) {
    if (!model_ || key == kRootItem) return;
    const Scope scope(*this);
    expandImpl(key, recursive, Watch{window(), model_.get()});
}

void TreeView::collapse(ItemKey key, bool recursive) {
    if (!model_ || key == kRootItem) return;
    const Scope scope(*this);
    collapseImpl(key, recursive, Watch{window(), model_.get()});
}

void TreeView::toggle(ItemKey key) {
    if (isExpanded(key)) collapse(key);
    else expand(key);
}

void TreeView::expandImpl(ItemKey key, bool recursive, const Watch& w, Reading* reread) {
    if (opening_.contains(key)) return;  // from its own expanding handler
    const bool was = expanded_.contains(key);
    if (was && !recursive && !reread) return;
    Reading own;
    Reading& reading = reread ? *reread : own;
    std::vector<ItemKey>& opened = reading.opened;  // what this call expands
    std::vector<ItemKey>& closed = reading.closed;  // and what it had to leave collapsed
    // Nothing is shown of the new rows a rebuild is reading: it reads them again.
    const auto shownAt = [&] { return rebuilding_ ? std::nullopt : indexOfKey(key); };
    std::optional<AnnounceHold> hold;
    // Behind the model the item may be gone from it. Its children read now have the changes the
    // view still is to hear of.
    bool unsure = false;
    if (behindModel()) {
        const std::optional<bool> has = model_->hasItem(key);
        if (has == std::optional<bool>(false)) return;
        unsure = !has;
        rowsReadWhileBehind();
    }
    if (unsure || (!recursive && !shownAt())) {
        // Not shown (or not to be read now): remembered, read when it shows.
        opened.push_back(key);
        expanded_.insert(key);
        changed();
    } else {
        opening_.insert(key);
        std::vector<Row> out;
        std::size_t count = 0;
        Build b = Build::Done;
        // Every try but the last announced an item for the first time, and only so many late ones
        // are announced (kMaxLate).
        for (;;) {
            out.clear();
            const auto row = shownAt();
            const std::uint32_t depth = row ? rows_[*row].depth + 1 : 0;
            b = build(key, 0, npos, depth, recursive, true, out, reading, &count, w);
            if (b != Build::Restart || vanished_.contains(key)) break;
            // A reset in the handler names no removed item: ask, before its children are read.
            if (model_->hasItem(key) == std::optional<bool>(false)) {
                vanished_.insert(key);
                break;
            }
        }
        opening_.erase(key);
        const bool removed = vanished_.erase(key) > 0;
        if (b == Build::Abort || lost(w)) return;
        // An expanding handler removed the item (nothing is expanded, nothing announced), or
        // collapsed one that is only read again.
        if (removed || (reread && !expanded_.contains(key))) return;
        // No user code from here until every row is in place: then the signals.
        hold.emplace(*this);
        if (!expanded_.contains(key)) opened.insert(opened.begin(), key);
        expanded_.insert(opened.begin(), opened.end());
        std::erase_if(closed, [&](ItemKey k) { return expanded_.erase(k) == 0; });
        changed();
        if (const auto row = shownAt()) {
            const std::size_t r = *row;
            rows_[r].kids = count > 0 ? Kids::Yes : Kids::No;
            refreshBranch(r);
            const std::size_t end = subtreeEnd(r);
            // The rows shown already (a recursive call on an expanded item, or a second read)
            // are mostly a subsequence of the new ones: the others go in as runs, in order.
            std::size_t old = r + 1;
            std::vector<std::pair<std::size_t, std::size_t>> runs;  // (offset in out, length)
            for (std::size_t i = 0; i < out.size(); ++i) {
                if (old < end && rows_[old].key == out[i].key && rows_[old].depth == out[i].depth) {
                    if (out[i].kids != Kids::Unknown) {
                        rows_[old].kids = out[i].kids;
                        refreshBranch(old);
                    }
                    ++old;
                    continue;
                }
                if (!runs.empty() && runs.back().first + runs.back().second == i) ++runs.back().second;
                else runs.emplace_back(i, 1);
            }
            if (old != end) {
                // Not a subsequence (the model changed during the read): replace them.
                spliceOut(r + 1, end, r, false);
                spliceIn(r + 1, std::move(out));
            } else {
                for (const auto& [offset, length] : runs) {
                    const auto from = out.begin() + static_cast<std::ptrdiff_t>(offset);
                    spliceIn(r + 1 + offset, std::vector<Row>(from, from + static_cast<std::ptrdiff_t>(length)));
                }
            }
            for (const ItemKey k : closed)
                if (const auto c = indexOfKey(k)) {
                    rows_[*c].kids = Kids::Unknown;
                    refreshBranch(*c);
                }
        }
    }
    if (hold) {
        hold->announce();  // user code
        if (lost(w)) return;
    }
    for (const ItemKey k : opened) {
        expanded.emit(k);  // user code
        if (lost(w)) return;
    }
    for (const ItemKey k : closed) {
        collapsed.emit(k);  // user code
        if (lost(w)) return;
    }
}

void TreeView::collapseImpl(ItemKey key, bool recursive, const Watch& w) {
    std::vector<ItemKey> closed;
    const bool was = expanded_.erase(key) > 0;
    if (was) closed.push_back(key);
    auto row = indexOfKey(key);
    // An item that may be gone from the model is not read there.
    const bool readable = !behindModel() || model_->hasItem(key) == std::optional<bool>(true);
    if (recursive && !expanded_.empty()) {
        // The shown descendants first (no model reads), then the hidden ones from the model.
        if (row && was)
            for (std::size_t i = *row + 1, end = subtreeEnd(*row); i < end; ++i)
                if (expanded_.erase(rows_[i].key) > 0) closed.push_back(rows_[i].key);
        const std::shared_ptr<TreeModel> m = model_;
        std::vector<ItemKey> stack{key};
        while (readable && !stack.empty() && !expanded_.empty()) {
            const ItemKey k = stack.back();
            stack.pop_back();
            const std::size_t n = m->childCount(k);
            for (std::size_t i = 0; i < n && !expanded_.empty(); ++i) {
                const ItemKey c = m->child(k, i);
                if (expanded_.erase(c) > 0) closed.push_back(c);
                stack.push_back(c);
            }
        }
        row = indexOfKey(key);  // after the model reads
    }
    if (closed.empty()) return;
    changed();
    if (row) {
        refreshBranch(*row);
        if (was) {
            const std::size_t end = subtreeEnd(*row);
            if (end > *row + 1) spliceOut(*row + 1, end, *row, false);
            if (lost(w)) return;
        }
    }
    for (const ItemKey k : closed) {
        collapsed.emit(k);
        if (lost(w)) return;
    }
}

TreeView& TreeView::setIndent(float indent) {
    indent = std::isfinite(indent) && indent > 0 ? indent : 0.f;
    if (indent == indent_) return *this;
    indent_ = indent;
    for (const auto& c : children()) c->invalidateLayout();  // the rows' content moves
    invalidateLayout();
    return *this;
}

// ---- Rows and their looks ----

void TreeView::bindItem(ViewItem& item, std::size_t index) {
    if (!model_ || index >= rows_.size()) {
        item.setText({});
        item.setIcon(std::nullopt);
        setItemBranch(item, ViewItem::Branch::Leaf);
        return;
    }
    // Held across the calls: a handler they run may replace the model.
    const std::shared_ptr<TreeModel> m = model_;
    const ItemKey key = rows_[index].key;
    const std::uint64_t epoch = epoch_;
    bindText(item, [&](std::string& out) { m->textInto(key, 0, out); });
    item.setIcon(m->icon(key, 0));
    auto same = [&] { return epoch_ == epoch && model_ == m && index < rows_.size() && rows_[index].key == key; };
    if (!same()) return;  // ItemView binds the row again
    if (rows_[index].kids == Kids::Unknown) {
        const bool has = m->hasChildren(key);
        if (!same()) return;
        rows_[index].kids = has ? Kids::Yes : Kids::No;
    }
    setItemBranch(item, branchOf(rows_[index]));
}

bool TreeView::rowHasChildren(std::size_t index) const {
    if (index >= rows_.size()) return false;
    if (rows_[index].kids != Kids::Unknown || behindModel()) return rows_[index].kids == Kids::Yes;
    const std::shared_ptr<TreeModel> m = model_;
    return m && m->hasChildren(rows_[index].key);
}

void TreeView::describeAccessibilityRow(std::size_t index, AccessInfo& out) const {
    ItemView::describeAccessibilityRow(index, out);
    out.role = AccessRole::TreeItem;
    out.level = static_cast<int>(std::min<std::size_t>(depthAt(index), 1u << 30)) + 1;
    if (index >= rows_.size()) return;
    const ItemKey key = rows_[index].key;
    const bool hasKids = rowHasChildren(index);
    const bool open = hasKids && isExpanded(key);
    out.states.expandable = hasKids;
    out.states.expanded = open;
    if (!enabled() || !hasKids) return;
    out.actions.add(open ? AccessAction::Collapse : AccessAction::Expand);
}

bool TreeView::performAccessibilityRowAction(std::size_t index, AccessAction action, const AccessArgs& args) {
    if (action != AccessAction::Expand && action != AccessAction::Collapse)
        return ItemView::performAccessibilityRowAction(index, action, args);
    if (!enabled() || index >= rows_.size()) return false;
    const ItemKey key = rows_[index].key;
    if (action == AccessAction::Collapse) {
        if (!isExpanded(key)) return false;
        collapse(key);
        return true;
    }
    if (isExpanded(key) || !rowHasChildren(index)) return false;
    expand(key);
    return true;
}

std::string TreeView::itemText(std::size_t index) {
    const std::shared_ptr<TreeModel> m = model_;
    return m && index < rows_.size() ? m->text(rows_[index].key, 0) : std::string();
}

void TreeView::itemTextInto(std::size_t index, std::string& out) {
    const std::shared_ptr<TreeModel> m = model_;
    if (m && index < rows_.size()) m->textInto(rows_[index].key, 0, out);
    else out.clear();
}

bool TreeView::canEditItem(ItemKey key, std::size_t column) const {
    const std::shared_ptr<TreeModel> m = model_;
    return m && column == 0 && key != kRootItem && m->enabled(key) && m->canEdit(key, 0);
}

bool TreeView::keyEnabled(ItemKey key) const {
    const std::shared_ptr<TreeModel> m = model_;
    return !m || key == kRootItem || m->enabled(key);
}

std::optional<std::string> TreeView::commitItemEdit(ItemKey key, std::size_t column, std::string text) {
    const std::shared_ptr<TreeModel> m = model_;  // held: a handler it runs may replace the model
    if (!m || column != 0 || key == kRootItem) return ItemView::commitItemEdit(key, column, std::move(text));
    return m->commitEdit(key, 0, std::move(text));
}

std::optional<std::string> TreeView::modelEditText(ItemKey key, std::size_t column) const {
    const std::shared_ptr<TreeModel> m = model_;
    return m && column == 0 && key != kRootItem ? m->editText(key, 0) : std::nullopt;
}

std::string TreeView::editText(ItemKey key, std::size_t column) const {
    const std::shared_ptr<TreeModel> m = model_;
    if (!m || column != 0 || key == kRootItem) return {};
    if (std::optional<std::string> text = m->editText(key, 0)) return *std::move(text);
    return m->text(key, 0);
}

std::shared_ptr<const void> TreeView::keysOutliveReset() const { return model_; }

float TreeView::leadingInset(const ViewItem& item) const {
    return static_cast<float>(item.depth() + 1) * effectiveIndent();
}

Rect TreeView::branchRect(const ViewItem& item) const {
    const Rect b = item.bounds().inset(item.style().padding);
    const float x = b.x + static_cast<float>(item.depth()) * effectiveIndent();
    return placedInRow(item, {x, b.y + (b.h - kBranchSize) * 0.5f, kBranchSize, kBranchSize});
}

// ---- Input ----

bool TreeView::arrow(bool right) {
    const auto cur = currentIndex();
    if (!cur || *cur >= rows_.size()) return false;
    const std::size_t i = *cur;
    const ItemKey key = rows_[i].key;
    const std::uint32_t d = rows_[i].depth;
    const bool open = expanded_.contains(key);
    if (right != fromRight()) {  // towards the end: into the item
        if (open) {
            // To the first child; an expanded item without children declines (the key bubbles).
            // Past disabled ones to the first enabled item inside.
            if (i + 1 >= rows_.size() || rows_[i + 1].depth != d + 1) return false;
            const std::uint64_t gen = rowsGeneration();
            for (std::size_t j = i + 1; j < rows_.size() && rows_[j].depth > d; ++j) {
                const bool on = itemEnabled(j);  // user code
                if (rowsGeneration() != gen) return true;
                if (!on) continue;
                moveCurrent(j, false, false);
                return true;
            }
            return false;
        }
        if (rows_[i].kids == Kids::Unknown) {
            // An unbound current row (setCurrent off screen): read it now.
            if (behindModel()) return true;  // it may be gone from the model
            const std::shared_ptr<TreeModel> m = model_;
            const Watch w{window(), m.get()};
            const bool has = m && m->hasChildren(key);
            if (lost(w) || i >= rows_.size() || rows_[i].key != key) return true;
            rows_[i].kids = has ? Kids::Yes : Kids::No;
        }
        if (rows_[i].kids != Kids::Yes) return false;  // a leaf: the key bubbles
        expand(key);
        return true;
    }
    if (open && subtreeEnd(i) > i + 1) {
        collapse(key);
        return true;
    }
    // To the parent, or past disabled ones to what is around it. A collapsed top-level row has none:
    // the key bubbles.
    const std::uint64_t gen = rowsGeneration();
    std::uint32_t inside = d;
    for (std::size_t j = i; inside > 0 && j-- > 0;) {
        if (rows_[j].depth != inside - 1) continue;
        --inside;
        const bool on = itemEnabled(j);  // user code
        if (rowsGeneration() != gen) return true;
        if (!on) continue;
        moveCurrent(j, false, false);
        return true;
    }
    return false;
}

bool TreeView::handleItemKey(const KeyEvent& k) {
    if (k.key != Key::Left && k.key != Key::Right) return false;
    if (k.mods.ctrl || k.mods.alt || k.mods.super) return false;
    return arrow(k.key == Key::Right);
}

bool TreeView::handleEvent(const Event& e) {
    if (auto* g = std::get_if<GamepadEvent>(&e); g && g->down && hasInputFocus() &&
        (g->button == GamepadButton::DPadLeft || g->button == GamepadButton::DPadRight)) {
        const KeyMove nav(*this);
        if (arrow(g->button == GamepadButton::DPadRight)) return true;
    }
    return ItemView::handleEvent(e);
}

bool TreeView::handleItemPress(std::size_t index, const PointerEvent& e) {
    if (index >= rows_.size()) return false;
    ViewItem* it = itemAt(index);
    // The arrow shown is the target (its row is bound: it was just pressed).
    if (!it || it->branch() == ViewItem::Branch::Leaf || !branchRect(*it).contains(e.pos)) return false;
    const ItemKey key = rows_[index].key;
    if (isExpanded(key)) collapse(key, e.mods.alt);
    else expand(key, e.mods.alt);
    return true;
}

void TreeView::itemDoubleClicked(std::size_t index) {
    if (index >= rows_.size()) return;
    const ItemKey key = rows_[index].key;
    const Watch w{window(), model_.get()};
    if (expandOnDoubleClick_) {
        bool parent = isExpanded(key) || rows_[index].kids == Kids::Yes;
        if (!parent && rows_[index].kids == Kids::Unknown && model_ && !behindModel()) {
            const std::shared_ptr<TreeModel> m = model_;
            parent = m->hasChildren(key);
            if (lost(w)) return;
        }
        if (parent) {
            toggle(key);
            if (lost(w)) return;
        }
    }
    const Scope scope(*this);
    if (Context* c = context()) c->emitFeedback(UiFeedback::Activate, this);
    activated.emit(key);
}

// ---- Drag and drop (no user code) ----

std::pair<ItemKey, std::size_t> TreeView::parentAndIndex(std::size_t row) const {
    const std::uint64_t gen = rowsGeneration();
    const std::uint32_t d = rows_[row].depth;
    if (placeMemo_ && placeMemo_->gen == gen && placeMemo_->row < rows_.size() &&
        rows_[placeMemo_->row].depth == d) {
        // From the memoised row: the same parent while no row between them is shallower.
        const PlaceMemo m = *placeMemo_;
        const std::size_t lo = std::min(row, m.row), hi = std::max(row, m.row);
        std::size_t siblings = 0;
        bool same = true;
        for (std::size_t j = lo + 1; j <= hi; ++j) {
            ++dropRowReads_;
            if (rows_[j].depth < d) {
                same = false;
                break;
            }
            if (rows_[j].depth == d) ++siblings;
        }
        if (same) {
            const std::size_t index = row >= m.row ? m.index + siblings : m.index - siblings;
            placeMemo_ = PlaceMemo{gen, row, m.parent, index};
            return {m.parent, index};
        }
    }
    ItemKey parent = kRootItem;
    std::size_t index = 0;
    for (std::size_t j = row; j-- > 0;) {
        ++dropRowReads_;
        if (rows_[j].depth == d) ++index;
        else if (rows_[j].depth < d) {
            parent = rows_[j].key;
            break;
        }
    }
    placeMemo_ = PlaceMemo{gen, row, parent, index};
    return {parent, index};
}

std::size_t TreeView::topLevelCount() const {
    const std::uint64_t gen = rowsGeneration();
    if (topMemo_ && topMemo_->first == gen) return topMemo_->second;
    std::size_t top = 0;
    for (const Row& r : rows_) {
        ++dropRowReads_;
        if (r.depth == 0) ++top;
    }
    topMemo_ = std::pair{gen, top};
    return top;
}

std::optional<ItemView::DropPlace> TreeView::dropPlaceAt(Vec2 p) const {
    const std::optional<DropHit> hit = dropHitAt(p);
    if (!hit) return std::nullopt;
    const std::size_t n = rows_.size();
    const float indent = effectiveIndent();
    // A line on the top edge of row i (i == n: below the last row), indented to `depth`.
    auto line = [&](std::size_t i, std::uint32_t depth) {
        Rect r;
        if (n == 0) {
            r = itemRect(0);
            r.h = 0;
        } else if (i < n) {
            r = itemRect(i);
        } else {
            r = itemRect(n - 1);
            r.y += r.h;
        }
        const float in = std::min(r.w, static_cast<float>(depth) * indent);
        return placed(r, {r.x + in, r.y, r.w - in, 0});
    };
    DropPlace place;
    if (hit->index >= n) {
        place.position.index = topLevelCount();
        place.box = line(n, 0);
        return place;
    }
    const std::size_t row = hit->index;
    const std::uint32_t d = rows_[row].depth;
    const auto [parent, index] = parentAndIndex(row);
    place.position.parent = parent;
    switch (hit->side) {
    case DropSide::Before:
        place.position.index = index;
        place.box = line(row, d);
        break;
    case DropSide::After:
        if (row + 1 < n && rows_[row + 1].depth > d) {
            // After an expanded parent's row: its first child.
            place.position.parent = rows_[row].key;
            place.position.index = 0;
            place.box = line(row + 1, d + 1);
        } else {
            place.position.index = index + 1;
            place.box = line(row + 1, d);
        }
        break;
    case DropSide::On:
        place.position.kind = DropPosition::Kind::OnItem;
        place.position.index = index;
        place.position.item = rows_[row].key;
        place.box = itemRect(row);
        break;
    }
    return place;
}

bool TreeView::refusesDrop(const DragEvent& e, const DropPosition& position) const {
    const auto* items = e.data.value<DraggedItems>(kItemsFormat);
    if (!items || items->keys.empty() || !e.source) return false;
    // The keys are this model's ids when they come from this tree or another over its model.
    bool mine = items->view == this && e.source == this;
    if (!mine)
        if (const auto* t = dynamic_cast<const TreeView*>(e.source))
            mine = items->view == t && model_ && t->model_ == model_;
    if (!mine) return false;
    const ItemKey target = position.kind == DropPosition::Kind::OnItem ? position.item : position.parent;
    if (target == kRootItem) return false;
    const std::optional<std::size_t> t = indexOfKey(target);
    if (!t) return false;
    // The dragged rows' subtrees, once per drag and row generation: a shown target is inside
    // one exactly when its row is.
    const std::uint64_t gen = rowsGeneration();
    if (!refuseMemo_ || refuseMemo_->data != &e.data || refuseMemo_->gen != gen || refuseMemo_->keys != items->keys) {
        RefuseMemo m{&e.data, items->keys, gen, {}};
        m.spans.reserve(items->keys.size());
        for (ItemKey k : items->keys) {
            const std::optional<std::size_t> r = indexOfKey(k);
            if (!r) continue;
            const std::size_t end = subtreeEnd(*r);
            dropRowReads_ += end - *r;
            m.spans.emplace_back(*r, end);
        }
        std::sort(m.spans.begin(), m.spans.end());
        std::vector<std::pair<std::size_t, std::size_t>> merged;
        for (const auto& sp : m.spans) {
            if (!merged.empty() && sp.first <= merged.back().second)
                merged.back().second = std::max(merged.back().second, sp.second);
            else merged.push_back(sp);
        }
        m.spans = std::move(merged);
        refuseMemo_ = std::move(m);
    }
    const auto& spans = refuseMemo_->spans;
    auto it = std::upper_bound(spans.begin(), spans.end(), *t,
                               [](std::size_t row, const std::pair<std::size_t, std::size_t>& sp) { return row < sp.first; });
    if (it == spans.begin()) return false;
    --it;
    return *t < it->second;
}

}  // namespace wb
