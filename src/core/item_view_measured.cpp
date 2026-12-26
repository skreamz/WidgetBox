// Rows measured from their content (setRowSizing): how an ItemView learns the height of each row it
// has bound, and what stays in place when a guess is corrected.
//
// Heights live in the same books as the app's (row_heights.hpp, item_view_heights.cpp). A row is
// measured where its content can change height: at the start of each arrange, so a content that
// invalidated its layout or a new width settles in that very layout, and in afterLayout() after rows
// were bound, before they are painted. Widget::measureCached makes a content that did not change
// cost nothing. Measuring calls the content's measure(), which may be the app's: it may throw,
// change the model, remove the view or end the measuring.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

#include "layout_detail.hpp"
#include "row_heights.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_view.hpp"

namespace wb {

namespace {

using detail::ItemHeights;
constexpr std::size_t kNone = ItemHeights::kNone;
constexpr double kEdge = ItemHeights::kEdge;
constexpr float kInf = std::numeric_limits<float>::infinity();
// How often one hook binds rows that corrections brought into view, and one arrange measures again
// because an Auto gutter's room changed. What is left waits for the next layout.
constexpr int kPasses = 6;

}  // namespace

// ---- The mode ----

void ItemView::setRowSizing(RowSizing sizing) {
    if (sizing == rowSizing()) return;
    setRowHeights({});  // the first visible row stays, at uniform heights
    if (sizing != RowSizing::Measured) return;
    auto h = std::make_shared<ItemHeights>();
    h->measure = std::make_unique<ItemHeights::Measure>();
    h->uniform = rh_;
    h->index.reset(count_, rh_);
    h->rows.resize(count_);
    for (std::size_t i = 0; i < count_; ++i) {
        h->rows[i].key = keyAt(i);
        h->rows[i].due = false;
    }
    heights_ = std::move(h);
    invalidateLayout();
}

RowSizing ItemView::rowSizing() const { return measuresRows() ? RowSizing::Measured : RowSizing::Uniform; }

bool ItemView::measuresRows() const { return heights_ && heights_->measure; }

void ItemView::rowWidths(std::vector<std::pair<std::uint64_t, float>>& out) const {
    out.emplace_back(0, heights_->measure->rowWidth);
}

void ItemView::measuredReset() {
    ItemHeights& h = *heights_;
    ++h.measure->changes;
    const bool forget = std::exchange(h.measure->otherModel, false);
    const std::vector<ItemHeights::Row> old = std::exchange(h.rows, {});
    // The keys first: a sorted table resets its rows in the model's order, and sorts them next.
    const detail::KeyPlaces places(old);
    std::vector<float> heights(count_, h.uniform);
    h.rows.resize(count_);
    for (std::size_t i = 0; i < count_; ++i) {
        ItemHeights::Row& r = h.rows[i];
        r.key = keyAt(i);
        r.due = false;
        if (forget) continue;
        std::size_t from = places.find(r.key);
        if (from == kNone && i < old.size()) from = i;
        if (from == kNone) continue;
        r.plain = old[from].plain;
        heights[i] = h.index.height(from);
    }
    h.index.assign(std::move(heights));
    h.due = 0;
}

// ---- Measuring ----

std::optional<float> ViewItem::contentHeight(float rowWidth) {
    const Rect row{0, 0, rowWidth, 0};
    const Insets pad = style().padding;
    if (content_) {
        if (!content_->visible()) return std::nullopt;
        return content_->measureCached({innerBox(row).w, kInf}).h + pad.top + pad.bottom;
    }
    std::optional<float> tallest;  // a cell without a finite height counts for nothing
    for (std::size_t i = 0; i < cells_.size(); ++i) {  // user code may drop a cell's widget
        const Cell& c = cells_[i];
        if (!c.widget || !c.widget->visible()) continue;
        const float h = c.widget->measureCached({cellInner(row, c).w, kInf}).h;
        if (std::isfinite(h)) tallest = std::max(tallest.value_or(h), h);
    }
    if (!tallest) return std::nullopt;
    return *tallest + pad.top + pad.bottom;
}

bool ItemView::measureRows() {
    const std::shared_ptr<ItemHeights> h = heights_;  // user code may end the measuring
    ItemHeights::Measure& m = *h->measure;
    if (m.busy || !(m.rowWidth > 0) || behindModel() || readingRows()) return false;
    struct Busy {
        bool& b;
        explicit Busy(bool& f) : b(f) { b = true; }
        ~Busy() { b = false; }
    } const busy(m.busy);
    const std::uint64_t gen = gen_;
    bool changed = false;
    for (std::size_t k = 0; k < pool_.size(); ++k) {
        ViewItem& it = *pool_[k];
        const std::size_t i = it.index_;
        // A stale row holds another row's content, or its old one, until it is bound. A pinned one
        // keeps it, so that is what must fit.
        if (i >= count_ || removalPendingFor(it) || (it.stale_ && !pinned(it))) continue;
        if (h->rows[i].failed && h->rows[i].measuredIn == m.gen) continue;
        std::optional<float> height;
        try {
            height = it.contentHeight(m.rowWidth);  // user code
        } catch (...) {
            // It counts as rowHeight() until the row changes, so that the view goes on.
            if (heights_ == h && it.view_ == this && it.index_ < count_) {
                rowMeasured(it.index_, std::nullopt);
                h->rows[it.index_].failed = true;
            }
            invalidateLayout();
            throw;
        }
        if (heights_ != h || interrupted(gen) || behindModel()) {
            invalidateLayout();  // the rows are others now: the next layout measures them
            return changed;
        }
        if (rowMeasured(i, height)) changed = true;
    }
    return changed;
}

bool ItemView::rowMeasured(std::size_t i, std::optional<float> height) {
    ItemHeights& h = *heights_;
    ItemHeights::Measure& m = *h.measure;
    ItemHeights::Row& r = h.rows[i];
    const bool again = std::exchange(r.measuredIn, m.gen) == m.gen;
    r.failed = false;
    r.plain = !height || !std::isfinite(*height) || !(*height > 0) || *height > ItemHeights::kMaxHeight;
    const float to = r.plain ? h.uniform : *height;
    if (to == h.index.height(i)) return false;
    if (again) ++m.changes;  // the content itself changed
    heightsWillChange();
    h.index.set(i, to);
    return true;
}

// ---- What stays in place ----

void ItemView::beginMeasuring() {
    ItemHeights::Measure& m = *heights_->measure;
    const Context* c = context();
    const std::uint64_t step = c ? c->layoutStep_ : 0;
    if (step == m.step) return;
    m.step = step;
    m.before = m.stamp;
    m.bottom = m.bottomNow;
    m.top = m.topNow;
    // A thumb dragged to an end of its track asks for that end, wherever it turns out to be.
    if (const int end = thumbDragEnd(); end != 0) {
        const float y = pendingScrollOffset().y;
        if (end < 0 && !(y > 0)) m.top = true;
        if (end > 0 && y >= contentSize().h - contentViewportSize().h) m.bottom = true;
    }
    m.askedNow = false;
    m.held.reset();
    dropDoneReveal();
}

void ItemView::dropDoneReveal() {
    if (reveal_ && reveal_->done) reveal_.reset();
    if (!reveal_ || !reveal_->moving || scrollAnimating()) return;
    // Its animation is over. Short of the end something else stopped it (a press): it is over too.
    reveal_->moving = false;
    if (scrollOffset() != clampOffset(reveal_->heading)) reveal_.reset();
}

void ItemView::scrollAnimationRanOut() {
    if (reveal_) requestAfterLayout();  // checkReveal() or settleReveal()
}

void ItemView::heightsWillChange() {
    if (!measuresRows()) {
        takeAnchor();
        return;
    }
    beginMeasuring();
    ItemHeights& h = *heights_;
    ItemHeights::Measure& m = *h.measure;
    if (!h.anchor) holdShownRow();
    m.changed = true;
    if (m.stick || !m.bottom) return;
    // Whether the view is still at the bottom: a scroll up or rows added below it end that.
    const double at = h.anchorOffset() + static_cast<double>(pendingScrollOffset().y) - h.anchor->seen;
    const double view = static_cast<double>(contentViewportSize().h), total = h.index.total();
    m.stick = total > view && at >= total - view - kEdge - std::abs(at) * 1e-6;  // a float offset
}

void ItemView::holdShownRow() {
    ItemHeights& h = *heights_;
    ItemHeights::Measure& m = *h.measure;
    const float offset = pendingScrollOffset().y;
    if (m.held && !offsetPending() && static_cast<double>(offset) == m.held->seen) {
        h.anchor = m.held;  // the row an earlier correction of this update kept
        return;
    }
    const double at = static_cast<double>(offset);
    h.anchor = ItemHeights::Anchor{kNone, at, at, at};
    const bool asked = m.asked || m.askedNow;
    if (!(at > 0) && (m.top || asked)) return;  // the top stays the top
    const double view = static_cast<double>(contentViewportSize().h);
    const double y = std::clamp(at, 0.0, std::max(0.0, h.index.total() - view));
    for (std::size_t i = h.index.indexAt(y + kEdge); i < h.index.size(); ++i) {
        const double top = h.index.offset(i);
        if (top >= y + view - kEdge) break;
        if (!h.shownBefore(h.rows[i])) continue;
        h.anchor->row = i;
        h.anchor->into = at - top;  // negative: the row starts inside the view
        return;
    }
    if (!asked) h.anchorTo(at);
}

// ---- Layout ----

bool ItemView::keepsGutterRoom(Size viewport) const {
    return measuresRows() && heights_->measure->room && heights_->measure->roomFor == viewport;
}

void ItemView::measureForArrange(Rect r) {
    const std::shared_ptr<ItemHeights> h = heights_;
    ItemHeights::Measure& m = *h->measure;
    beginMeasuring();
    if (std::exchange(m.asked, false)) m.askedNow = true;
    useRowHeight();
    // The changes of the model come first: the corrections are to what they left.
    if (h->anchor) {
        applyAnchor();
        h->anchor.reset();
    }
    const bool gutter = scrollbarGutter() == ScrollbarGutter::Auto;
    const Size size{r.w, r.h};
    if (gutter && (m.roomFor != size || m.roomChanges != m.changes)) {
        m.room = m.roomTried = false;
        m.roomFor = size;
        m.roomChanges = m.changes;
    }
    bool changed = false;
    for (int pass = 0; pass < kPasses; ++pass) {
        const Rect v = contentViewportIn(r);
        if (gutter && v.w < r.w) m.room = true;
        if (pass == 0 && m.askedNow && offsetPending()) {
            // An offset past the end asks for the end, wherever that turns out to be.
            const double view = static_cast<double>(v.h), total = h->index.total();
            if (total > view && static_cast<double>(pendingScrollOffset().y) >= total - view) m.bottom = true;
        }
        placeColumns(v.w);
        m.rowWidth = scrollsHorizontally() ? std::max(contentExtent({v.w, kInf}).w, v.w) : v.w;
        m.scratch.clear();
        rowWidths(m.scratch);
        const std::uint64_t epoch = window() ? window()->layoutEpoch() : 0;
        if (m.scratch != m.widths || epoch != m.epoch) {
            std::swap(m.scratch, m.widths);
            m.epoch = epoch;
            ++m.gen;
        }
        const bool again = measureRows();  // user code
        changed = changed || again;
        if (heights_ != h || !gutter) break;  // only an Auto gutter's room follows heights
        const bool back = m.room && !m.roomTried && h->index.total() <= static_cast<double>(v.h) && allMeasured();
        if (back) {
            m.room = false;
            m.roomTried = true;
        }
        if (!again && !back) break;
    }
    // The content's height may be the view's own: what is around it is laid out again.
    if (changed) invalidateLayout();
}

bool ItemView::allMeasured() const {
    const ItemHeights& h = *heights_;
    return std::all_of(h.rows.begin(), h.rows.end(),
                       [&](const ItemHeights::Row& r) { return r.measuredIn == h.measure->gen; });
}

bool ItemView::revealRow(Rect r) {
    ItemHeights& h = *heights_;
    if (!reveal_ || reveal_->index >= count_) return false;
    const Rect v = contentViewportIn(r);
    if ((scrollsHorizontally() && !(v.w > 0)) || (scrollsVertically() && !(v.h > 0))) return false;
    Reveal& rv = *reveal_;
    const bool under = rv.started && scrollAnimating(), starts = rv.animate && !rv.started;
    // Nearest is one of the ends, found from where the view was when it was asked: later passes
    // keep to it.
    RevealAlign align = rv.side.value_or(rv.align);
    if (align == RevealAlign::Nearest || under || starts) keepPlace(r);
    const Size ext = contentExtent({v.w, kInf});
    const auto to = [&](RevealAlign a) { return revealOffsetOf(rv, v, ext, a); };
    Vec2 off = to(align);
    if (align == RevealAlign::Nearest) {
        const float from = std::clamp(pendingScrollOffset().y, 0.f, std::max(0.f, ext.h - v.h));
        if (off.y == from && off.x == std::clamp(pendingScrollOffset().x, 0.f, std::max(0.f, ext.w - v.w))) {
            rv.placed = true;
            return true;  // it shows: the rows stay as they are
        }
        if (off.y != from) rv.side = off.y < from ? RevealAlign::Start : RevealAlign::End;
    }
    if (rv.side == RevealAlign::End && h.index.height(rv.index) > v.h) off = to(RevealAlign::Start);
    h.anchor.reset();
    h.measure->held.reset();
    if (under) {
        bendScrollAnimation(off);
    } else if (starts) {
        setArrangeReveal(off);
    } else {
        setArrangeOffset(off);
    }
    rv.started = rv.placed = true;
    rv.heading = off;
    return true;
}

void ItemView::keepPlace(Rect r) {
    ItemHeights& h = *heights_;
    ItemHeights::Measure& m = *h.measure;
    if (!m.stick) {
        if (h.anchor) applyAnchor();
        return;
    }
    h.anchor.reset();
    m.held.reset();
    const Vec2 now = pendingScrollOffset();
    const float end = std::max(0.f, static_cast<float>(h.index.total()) - contentViewportIn(r).h);
    shiftArrangeOffset({now.x, end}, {0, end - now.y});
}

void ItemView::rowsArranged() {
    ItemHeights& h = *heights_;
    ItemHeights::Measure& m = *h.measure;
    const Size view = contentViewportSize(), content = contentSize();
    const float y = scrollOffset().y, end = std::max(0.f, content.h - view.h);
    if (h.anchor) {
        // For the next correction in this update, unless something else moved the view.
        h.anchor->seen = static_cast<double>(y);
        if (std::abs(static_cast<double>(std::min(static_cast<float>(h.anchor->at), end)) - static_cast<double>(y)) < kEdge)
            m.held = h.anchor;
        h.anchor.reset();
    }
    m.stick = false;
    m.topNow = !(y > 0);
    m.bottomNow = content.h > view.h && y >= end;
    rebaseThumbDrag(std::exchange(m.changed, false));
    if (reveal_) reveal_->moving = reveal_->started && scrollAnimating();
    noteShownRows();
    checkReveal();
}

void ItemView::noteShownRows() {
    ItemHeights& h = *heights_;
    ItemHeights::Measure& m = *h.measure;
    ++m.stamp;
    const double from = static_cast<double>(scrollOffset().y) + kEdge;
    const double to = from + static_cast<double>(contentViewportSize().h) - 2 * kEdge;
    for (const ViewItem* it : pool_) {
        if (it->index_ >= count_ || !it->visible()) continue;
        const double top = h.index.offset(it->index_);
        if (top >= to || top + static_cast<double>(h.index.height(it->index_)) <= from) continue;
        ItemHeights::Row& r = h.rows[it->index_];
        if (r.seen == m.before) r.was = m.before;
        r.seen = m.stamp;
    }
}

void ItemView::checkReveal() {
    if (!reveal_ || !reveal_->placed || reveal_->index >= count_ || scrollAnimating()) return;
    const ItemHeights& h = *heights_;
    const auto measured = [&](std::size_t i) { return h.rows[i].measuredIn == h.measure->gen; };
    if (!measured(reveal_->index)) return;
    // The rows that show with it move it until they are measured too.
    const auto [first, last] = visibleRange(contentBoxNow(), bounds());
    for (std::size_t i = first; i < std::min(last, count_); ++i)
        if (!measured(i)) return;
    reveal_->done = true;
}

bool ItemView::rangeBound() const {
    std::size_t ready = 0;
    for (const ViewItem* it : pool_)
        if (it->index_ < count_ && it->index_ >= range_.first && it->index_ < range_.second &&
            (!it->stale_ || pinned(*it)))
            ++ready;
    return ready >= range_.second - range_.first;
}

void ItemView::measureBoundRows() {
    const auto ended = [&] { return !window() || removalPendingFor(*this) || !measuresRows() || behindModel(); };
    for (int pass = 0; pass < kPasses; ++pass) {
        if (ended() || !(bounds().w > 0) || !(bounds().h > 0)) return;
        const bool changed = measureRows();  // user code
        if (ended()) return;
        if (!changed) {
            noteShownRows();
            checkReveal();
            return;
        }
        // Placed again at once, so that this update binds and shows the rows where they belong.
        invalidateLayout();
        arrange(bounds());  // user code: the contents are measured again if they asked for it
        if (ended() || rangeBound()) return;
        bindRows();  // user code
    }
}

}  // namespace wb
