// Rows of different heights: how an ItemView keeps each row's height with its row through the
// model's changes, asks the app for the ones it lacks, and holds the first visible row in place.
//
// The books (row_heights.hpp) change where count_ does and never run user code. The app's function
// runs in askHeights() alone, from afterLayout(). A view that measures its rows keeps the same
// books; item_view_measured.cpp has the rest of it.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "row_heights.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_view.hpp"

namespace wb {

namespace {

using detail::ItemHeights;
constexpr std::size_t kNone = ItemHeights::kNone;
constexpr double kEdge = ItemHeights::kEdge;

std::ptrdiff_t at(std::size_t i) { return static_cast<std::ptrdiff_t>(i); }

// Takes the remembered height of an item that shows (again): 0 for a plain row, none if unknown.
std::optional<float> takeKept(ItemHeights& h, ItemKey key) {
    const auto it = h.kept.find(key);
    if (it == h.kept.end()) return std::nullopt;
    const float height = it->second;
    h.kept.erase(it);
    return h.keptInDoubt ? std::nullopt : std::optional<float>{height};
}

// The books of a row new to the view, and its height for now.
std::pair<ItemHeights::Row, float> newRow(ItemHeights& h, ItemKey key) {
    const std::optional<float> height = takeKept(h, key);
    ItemHeights::Row r;
    r.key = key;
    r.due = !height && !h.measure;
    r.plain = !height || *height == 0;
    return {r, r.plain ? h.uniform : *height};
}

}  // namespace

// ---- The app's function ----

void ItemView::setRowHeights(std::function<float(ItemKey)> height) {
    dropDoneReveal();
    if (!height) {
        if (!heights_) return;
        const bool held = heights_->anchor.has_value();
        takeAnchor();
        const std::shared_ptr<ItemHeights> h = std::exchange(heights_, nullptr);
        invalidateLayout();
        const ItemHeights::Anchor a = *h->anchor;
        double y = a.into;
        if (a.row != kNone) {
            const double uniform = static_cast<double>(rowHeight());
            y = static_cast<double>(a.row) * uniform + (a.open ? 0.0 : std::min(a.into, uniform));
        } else if (!held) {
            return;  // the offset is the one it was
        }
        const Vec2 now = pendingScrollOffset();
        requestOffset({now.x, static_cast<float>(y + static_cast<double>(now.y) - a.seen)});
        return;
    }
    // Another object each time: askHeights sees that its function was replaced.
    auto h = std::make_shared<ItemHeights>();
    h->ask = std::make_shared<const std::function<float(ItemKey)>>(std::move(height));
    if (heights_) {
        h->uniform = heights_->uniform;
        h->index = heights_->index;
        h->rows = heights_->rows;
        h->anchor = heights_->anchor;
    } else {
        h->uniform = rh_;
        h->index.reset(count_, rh_);
        h->rows.resize(count_);
        for (std::size_t i = 0; i < count_; ++i) h->rows[i].key = keyAt(i);
    }
    for (ItemHeights::Row& r : h->rows) {
        r.due = true;
        r.asked = false;
        r.measuredIn = 0;
    }
    h->due = h->rows.size();
    heights_ = std::move(h);
    takeAnchor();
    invalidateLayout();
}

void ItemView::refreshRowHeights() {
    if (!heights_) return;
    heights_->kept.clear();
    rowHeightsChanged(0, count_);
    if (heights_->measure) requestAfterLayout();
}

void ItemView::askHeights() {
    if (!heights_ || heights_->due == 0 || heights_->asking || behindModel() || readingRows()) return;
    // Both outlive a call that replaces them.
    const std::shared_ptr<ItemHeights> h = heights_;
    const std::shared_ptr<const std::function<float(ItemKey)>> ask = h->ask;
    struct Asking {
        bool& b;
        explicit Asking(bool& f) : b(f) { b = true; }
        ~Asking() { b = false; }
    } const asking(h->asking);
    // The row asked for, wherever the call moved it.
    const auto asked = [&](std::size_t i) {
        if (i < h->rows.size() && h->rows[i].asked) return i;
        const auto it = std::find_if(h->rows.begin(), h->rows.end(), [](const ItemHeights::Row& r) { return r.asked; });
        return it == h->rows.end() ? kNone : static_cast<std::size_t>(it - h->rows.begin());
    };
    std::size_t next = 0;
    // As many as are due now: a function that keeps changing rows goes on in the next update.
    for (std::size_t left = h->due; left > 0 && h->due > 0; --left) {
        std::size_t i = h->nextDue(next);
        if (i == kNone) i = h->nextDue(0);
        next = i + 1;
        h->rows[i].asked = true;
        std::optional<float> height;
        try {
            height = (*ask)(h->rows[i].key);  // user code
        } catch (...) {
            if (heights_ == h) {
                if (const std::size_t row = asked(i); row != kNone) answerHeight(row, std::nullopt);
                invalidateLayout();  // which asks for the rest
            }
            throw;
        }
        if (heights_ != h) return;
        const std::size_t row = asked(i);
        if (!window() || removalPendingFor(*this)) {
            if (row != kNone) h->rows[row].asked = false;  // still due
            return;
        }
        if (row != kNone) answerHeight(row, height);
        if (behindModel() || readingRows()) break;
    }
    if (h->due > 0) requestAfterLayout();
    // Placed again at once, so that this update binds the rows that show and reports the offset
    // they show at; the layout that follows settles what is around the view.
    if (!h->anchor && !reveal_) return;
    invalidateLayout();
    if (bounds().w > 0 && bounds().h > 0) arrange(bounds());
}

void ItemView::answerHeight(std::size_t i, std::optional<float> height) {
    ItemHeights& h = *heights_;
    ItemHeights::Row& r = h.rows[i];
    r.asked = false;
    if (std::exchange(r.due, false)) --h.due;
    r.plain = !height || !std::isfinite(*height) || !(*height > 0) || *height > ItemHeights::kMaxHeight;
    const float to = r.plain ? h.uniform : *height;
    if (to == h.index.height(i)) return;
    takeAnchor();
    h.index.set(i, to);
}

// ---- Geometry ----

float ItemView::heightOf(std::size_t index) const {
    return heights_ && index < heights_->index.size() ? heights_->index.height(index) : rh_;
}

void ItemView::useRowHeight() {
    rh_ = rowHeight();
    if (!heights_ || heights_->uniform == rh_) return;
    heightsWillChange();
    ItemHeights& h = *heights_;
    h.uniform = rh_;
    std::vector<float> all(h.rows.size());
    for (std::size_t i = 0; i < all.size(); ++i) all[i] = h.rows[i].plain ? rh_ : h.index.height(i);
    h.index.assign(std::move(all));
}

std::optional<std::size_t> ItemView::rowAtHeight(float y, Rect contentBox) const {
    const double into = static_cast<double>(y) - static_cast<double>(contentBox.y);
    if (!(into >= 0)) return std::nullopt;
    const std::size_t i = heights_->index.indexAt(into);
    return i < count_ ? std::optional<std::size_t>{i} : std::nullopt;
}

std::size_t ItemView::pageTarget(bool down) const {
    const detail::RowHeights& index = heights_->index;
    const double view = static_cast<double>(contentViewportSize().h);
    if (down) {
        const std::size_t end = index.indexAt(index.offset(cur_) + view + kEdge);  // rows before it fit
        return std::min(std::max(end, cur_ + 2) - 1, count_ - 1);
    }
    const double top = index.offset(cur_ + 1) - view - kEdge;
    std::size_t first = index.indexAt(top);
    if (index.offset(first) < top) ++first;
    return std::min(first, cur_ - std::min<std::size_t>(cur_, 1));
}

// ---- What stays in place ----

void ItemView::takeAnchor() {
    if (!heights_ || heights_->anchor) return;
    if (heights_->measure) heights_->measure->held.reset();
    const double at = static_cast<double>(pendingScrollOffset().y);
    heights_->anchor = ItemHeights::Anchor{kNone, at, at, at};
    if (!offsetPending()) heights_->anchorTo(at);
}

void ItemView::rowsWillMove(std::size_t first, std::size_t n) {
    if (!heights_) return;
    for (std::size_t i = first; i < first + n && i < heights_->rows.size(); ++i) heights_->rows[i].named = true;
}

void ItemView::keysWillMove(ItemKey first, std::uint64_t n, bool changed) {
    if (!heights_) return;
    for (std::size_t i = 0; i < heights_->rows.size(); ++i) {
        ItemHeights::Row& r = heights_->rows[i];
        if (r.gone || r.key < first || r.key - first >= n) continue;
        r.named = true;
        if (changed) heights_->setDue(i);
    }
    if (heights_->due > 0) requestAfterLayout();
}

void ItemView::sortStaysOwed() {
    if (heights_) heights_->sortOwed = true;
}

void ItemView::keepScrollOffset() {
    if (!heights_) return;
    takeAnchor();
    heights_->holdOffset(static_cast<double>(pendingScrollOffset().y));
    if (!heights_->measure) return;
    // No row that showed is where it was: none stays when heights change.
    heights_->measure->asked = true;
    heights_->measure->before = ++heights_->measure->stamp;
}

void ItemView::offsetRequested() {
    if (!heights_) return;
    heights_->anchor.reset();
    if (!heights_->measure) return;
    heights_->measure->asked = true;
    heights_->measure->held.reset();
}

void ItemView::userScrolled() {
    reveal_.reset();
    if (!heights_ || !heights_->measure) return;
    heights_->measure->asked = heights_->measure->askedNow = false;
}

void ItemView::applyAnchor() {
    ItemHeights& h = *heights_;
    if (h.due > 0) takeAnchor();  // for the changes to come
    if (!h.anchor) return;
    ItemHeights::Anchor& a = *h.anchor;
    const Vec2 now = pendingScrollOffset();
    // Scrolled since: another row may be the first one.
    if (const double moved = static_cast<double>(now.y) - a.seen; moved != 0) {
        // While the offset is what stays, no row can take over before the heights are known.
        if (a.row == kNone && h.due > 0) a.into = std::max(a.into + moved, 0.0);
        else h.anchorTo(h.anchorOffset() + moved);
        a.at += moved;
    } else if (a.open) {
        // Nothing took the place in this update: the row after it starts the view from now on.
        a.open = false;
        a.before = 0;
        a.into = 0;
    }
    const double target = std::max(h.anchorOffset(), 0.0);
    shiftArrangeOffset({now.x, static_cast<float>(target)}, {0, static_cast<float>(target - a.at)});
    // Unclamped: what ScrollArea::arrange takes off it reads as a move, for anchoredOffset.
    a.at = a.seen = target;
}

float ItemView::anchoredOffset() const {
    const ItemHeights& h = *heights_;
    const double moved = static_cast<double>(pendingScrollOffset().y) - h.anchor->seen;
    const float content = static_cast<float>(h.index.total());
    return std::clamp(static_cast<float>(h.anchorOffset() + moved), 0.f,
                      std::max(0.f, content - contentViewportSize().h));
}

void ItemView::settleAnchor() {
    ItemHeights& h = *heights_;
    if (!h.anchor) return;
    if (h.due == 0) {
        h.anchor.reset();
        return;
    }
    // What the arrange made of it; a scroll inside the arrange counts as one after it.
    h.anchor->seen = static_cast<double>(
        std::min(static_cast<float>(h.anchor->at), std::max(0.f, contentSize().h - contentViewportSize().h)));
}

// ---- The books ----

void ItemView::heightsInserted(std::size_t first, std::size_t n) {
    if (!heights_) return;
    takeAnchor();
    ItemHeights& h = *heights_;
    if (h.measure) ++h.measure->changes;
    h.index.insert(first, n, h.uniform);
    h.rows.insert(h.rows.begin() + at(first), n, ItemHeights::Row{});
    for (std::size_t i = first; i < first + n; ++i) {
        const auto [row, height] = newRow(h, keyAt(i));
        h.rows[i] = row;
        if (row.due) ++h.due;
        if (height != h.uniform) h.index.set(i, height);
    }
    if (keysShiftWithRows())
        for (std::size_t i = first + n; i < h.rows.size(); ++i) h.rows[i].key = keyAt(i);
    ItemHeights::Anchor& a = *h.anchor;
    if (a.row == kNone || a.row < first) return;
    if (a.open && a.row == first && n > a.before) {
        a.row += a.before;  // it has the removed anchor's place
        a.open = false;
        a.before = 0;
    } else {
        if (a.open && a.row == first) a.before -= n;
        a.row += n;
    }
}

void ItemView::heightsRemoved(std::size_t first, std::size_t n) {
    if (!heights_) return;
    takeAnchor();
    ItemHeights& h = *heights_;
    if (h.measure) ++h.measure->changes;
    const auto a = h.rows.begin() + at(first), b = a + at(n);
    h.due -= static_cast<std::size_t>(std::count_if(a, b, [](const ItemHeights::Row& r) { return r.due; }));
    h.rows.erase(a, b);
    h.index.remove(first, n);
    if (keysShiftWithRows())
        for (std::size_t i = first; i < h.rows.size(); ++i) h.rows[i].key = keyAt(i);
    ItemHeights::Anchor& held = *h.anchor;
    if (held.row == kNone || held.row < first) return;
    if (held.row > first + n || (held.row == first + n && !held.open)) {
        held.row -= n;
        return;
    }
    // The anchor goes, or more of the rows around its place.
    held.open = true;
    held.before += held.row - first;
    held.row = first;
    if (first >= h.rows.size()) h.holdOffset(static_cast<double>(pendingScrollOffset().y));
}

void ItemView::heightsReordered() {
    if (!heights_) return;
    takeAnchor();
    ItemHeights& h = *heights_;
    const std::vector<ItemHeights::Row> old = std::exchange(h.rows, {});
    const detail::RowHeights was = std::exchange(h.index, {});
    const bool sortOwed = std::exchange(h.sortOwed, false);
    // Where each key was: a table when the keys are row indices (or near), else a map.
    ItemKey top = 0;
    for (const ItemHeights::Row& r : old)
        if (!r.gone) top = std::max(top, r.key);
    std::vector<std::size_t> table;
    std::unordered_map<ItemKey, std::size_t> map;
    const bool dense = top / 4 <= old.size();
    if (dense) table.assign(static_cast<std::size_t>(top) + 1, kNone);
    else map.reserve(old.size());
    for (std::size_t i = 0; i < old.size(); ++i) {
        if (old[i].gone) continue;
        if (dense) table[static_cast<std::size_t>(old[i].key)] = i;
        else map[old[i].key] = i;
    }
    const auto find = [&](ItemKey k) {
        if (dense) return k <= top ? table[static_cast<std::size_t>(k)] : kNone;
        const auto it = map.find(k);
        return it == map.end() ? kNone : it->second;
    };
    std::vector<std::size_t> now(old.size(), kNone);
    std::vector<float> heights(count_);
    h.rows.resize(count_);
    h.due = 0;
    for (std::size_t i = 0; i < count_; ++i) {
        const ItemKey key = keyAt(i);
        if (const std::size_t from = find(key); from != kNone) {
            now[from] = i;
            h.rows[i] = old[from];
            h.rows[i].named = h.rows[i].named && sortOwed;
            heights[i] = was.height(from);
        } else {
            std::tie(h.rows[i], heights[i]) = newRow(h, key);
        }
        if (h.rows[i].due) ++h.due;
    }
    h.reorderAnchor(old, was, now, static_cast<double>(pendingScrollOffset().y),
                    static_cast<double>(contentViewportSize().h));
    h.index.assign(std::move(heights));
}

void ItemView::heightsReset() {
    if (!heights_) return;
    keepScrollOffset();
    ItemHeights& h = *heights_;
    h.kept.clear();
    h.keptInDoubt = false;
    h.index.reset(count_, h.uniform);
    h.rows.assign(count_, ItemHeights::Row{});
    for (std::size_t i = 0; i < count_; ++i) {
        h.rows[i].key = keyAt(i);
        h.rows[i].due = !h.measure;
    }
    h.due = h.measure ? 0 : count_;
    if (h.measure) ++h.measure->changes;
}

void ItemView::rowHeightsChanged(std::size_t first, std::size_t n) {
    if (!heights_) return;
    first = std::min(first, count_);
    n = std::min(n, count_ - first);
    for (std::size_t i = first; i < first + n; ++i) heights_->setDue(i);
    if (heights_->due > 0) requestAfterLayout();
}

void ItemView::keepRowHeights(std::size_t first, std::size_t n) {
    if (!heights_) return;
    ItemHeights& h = *heights_;
    for (std::size_t i = first; i < first + n && i < h.rows.size(); ++i) {
        const ItemHeights::Row& r = h.rows[i];
        if (r.due) h.kept.erase(r.key);
        else h.kept[r.key] = r.plain ? 0.f : h.index.height(i);
    }
}

void ItemView::forgetKeptHeight(ItemKey key) {
    if (heights_) heights_->kept.erase(key);
}

void ItemView::doubtKeptHeights() {
    if (heights_) heights_->keptInDoubt = true;
}

void ItemView::pruneKeptHeights(const std::function<bool(ItemKey)>& has) {
    if (!heights_ || !heights_->keptInDoubt) return;
    const std::shared_ptr<ItemHeights> h = heights_;
    if (has) {
        std::vector<ItemKey> keys;
        keys.reserve(h->kept.size());
        for (const auto& [key, height] : h->kept) keys.push_back(key);
        for (const ItemKey key : keys)
            if (!has(key)) h->kept.erase(key);
    } else {
        h->kept.clear();
    }
    h->keptInDoubt = false;
}

}  // namespace wb
