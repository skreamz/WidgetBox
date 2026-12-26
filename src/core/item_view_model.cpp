// How an ItemView follows its model's signals. A handler that runs before the view's slot may
// change the model again, and the view then hears the later change first; one that throws keeps
// the signal from the view. The view applies the changes in the order the model made them, and
// reads the rows again when it missed one.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

#include "block_move.hpp"
#include "row_heights.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_view.hpp"

namespace wb {

void ItemView::watchEmissions(Emissions e) {
    endReveal();  // another model, whose keys name other rows
    if (measuresRows()) heights_->measure->otherModel = true;
    // Emissions under way do not reach slots connected now, and the view reads the rows as they
    // are: they count as heard.
    for (std::size_t i = 0; i < e.size(); ++i) {
        heard_[i] = e[i] ? e[i]->started : 0;
        emissions_[i].attach(
            std::move(e[i]), [](void* v) noexcept { static_cast<ItemView*>(v)->emissionEnded(); }, this);
    }
    kept_.clear();
    resync_ = Resync::Nothing;
    resetHeard_ = countOff_ = false;
}

std::size_t ItemView::unheard(std::size_t signals) const {
    std::uint64_t n = 0;
    for (std::size_t i = 0; i < signals; ++i)
        if (emissions_[i]) n += emissions_[i]->started - heard_[i];
    return static_cast<std::size_t>(n);
}

bool ItemView::behindModel() const {
    return resync_ == Resync::Rows || countOff_ || !kept_.empty() || unheard(kStructural) > 0;
}

bool ItemView::missedSignal() const {
    for (std::size_t i = 0; i < emissions_.size(); ++i)
        if (emissions_[i] && emissions_[i]->started - heard_[i] > static_cast<std::uint64_t>(emissions_[i]->depth))
            return true;
    return false;
}

void ItemView::emissionEnded() noexcept {
    if (missedSignal() && window() && !removalPendingFor(*this)) invalidateLayout();  // afterLayout() catches up
}

void ItemView::noteMissed() {
    bool missed = false;
    for (std::size_t i = 0; i < emissions_.size(); ++i) {
        if (!emissions_[i]) continue;
        const std::uint64_t open = emissions_[i]->started - heard_[i];
        const auto running = static_cast<std::uint64_t>(emissions_[i]->depth);
        if (open <= running) continue;
        heard_[i] += open - running;  // ended without the view
        missed = true;
        resync_ = std::max(resync_, i < kStructural ? Resync::Rows : Resync::Texts);
    }
    if (!missed) return;
    // A change kept for a missed emission has lost its place: the counts do not tell whether the
    // emissions running now are older or newer than it. All the texts are read again anyway.
    if (std::any_of(kept_.begin(), kept_.end(), [](const RowChange& c) { return c.kind != ModelSignal::Changed; }))
        resync_ = Resync::Rows;
    kept_.clear();
}

std::size_t ItemView::hear(ModelSignal s) {
    noteMissed();
    const auto i = static_cast<std::size_t>(s);
    if (emissions_[i] && heard_[i] < emissions_[i]->started) ++heard_[i];
    if (s == ModelSignal::Reset) {
        resetHeard_ = true;
        // At once, before a subclass reads the new rows: that may run user code.
        eachFollowed([](ItemKey&, bool& gone) { gone = true; });
    }
    const std::size_t outer = unheard(emissions_.size());
    // What follows may have nothing to lay out (a change of no rows).
    if (outer == 0 && bindOwed_) requestAfterLayout();
    return outer;
}

void ItemView::resyncNow() {
    kept_.clear();
    resync_ = Resync::Nothing;
    countOff_ = false;
    refreshRowHeights();  // any row may have changed
    resyncRows(std::exchange(resetHeard_, false));  // user code, last
}

bool ItemView::modelSignalled(ModelSignal s) {
    const std::size_t outer = hear(s);
    if (outer == 0 && resync_ != Resync::Rows) {
        resetHeard_ = false;
        return true;
    }
    resync_ = Resync::Rows;
    if (outer == 0) resyncNow();
    return false;
}

void ItemView::rowsSignalled(ModelSignal s, std::size_t first, std::size_t n, std::size_t to) {
    const std::size_t outer = hear(s);
    const RowChange change{s, first, n, to, outer};
    if (outer == 0 && kept_.empty() && resync_ == Resync::Nothing && s != ModelSignal::Reset) {
        // The ordinary case. A model may make several changes and signal them afterwards, so a
        // count that is off is looked at again before the next layout.
        if (s != ModelSignal::Changed) {
            const std::optional<std::size_t> rows = modelRowCount();
            const std::optional<std::size_t> after = countAfter(count_, change);
            countOff_ = rows && after != rows;
            if (countOff_) requestAfterLayout();
        }
        applyRowChange(change, false);  // user code, last
        return;
    }
    if (s == ModelSignal::Reset) resync_ = Resync::Rows;  // it replaces what was kept
    if (resync_ == Resync::Rows) {
        kept_.clear();
    } else {
        // The emissions still to come are a stack, and this one was its top. So the changes heard
        // while this one was still to come (their `outer` is above this one's) were made after it.
        const auto later = std::find_if(kept_.begin(), kept_.end(), [&](const RowChange& c) { return c.outer > outer; });
        for (auto it = later; it != kept_.end(); ++it) it->outer = outer;
        kept_.insert(later, change);
    }
    if (outer == 0) catchUp();
}

std::optional<std::size_t> ItemView::countAfter(std::size_t count, const RowChange& c) {
    switch (c.kind) {
    case ModelSignal::Inserted:
        if (c.first <= count) return count + c.n;
        break;
    case ModelSignal::Removed:
        if (c.first <= count && c.n <= count - c.first) return count - c.n;
        break;
    case ModelSignal::Moved:
        if (c.first <= count && c.n <= count - c.first && c.to <= count - c.n) return count;
        break;
    case ModelSignal::Changed:
    case ModelSignal::Reset: return count;
    }
    return std::nullopt;
}

void ItemView::catchUp() {
    noteMissed();
    if (unheard(emissions_.size()) > 0) return;
    if (countOff_) {
        const std::optional<std::size_t> rows = modelRowCount();
        countOff_ = rows && *rows != count_;
        if (countOff_) resync_ = Resync::Rows;
    }
    if (resync_ != Resync::Rows && !kept_.empty()) {
        std::optional<std::size_t> after = count_;
        for (const RowChange& c : kept_)
            if (after) after = countAfter(*after, c);
        const std::optional<std::size_t> rows = modelRowCount();
        if (!after || (rows && after != rows)) resync_ = Resync::Rows;
    }
    if (resync_ == Resync::Rows) {
        resyncNow();
        return;
    }
    const bool texts = std::exchange(resync_, Resync::Nothing) == Resync::Texts;
    if (kept_.empty() && !texts) return;
    // Removals the handlers ask for wait for the last use of this.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const std::vector<RowChange> changes = std::exchange(kept_, {});
    const RowChange everyText{ModelSignal::Changed, 0, count_, 0};
    if (!changes.empty()) {
        {
            const AnnounceHold hold(*this);  // left to the last one's signals
            if (texts) applyRowChange(everyText, true);
            for (std::size_t i = 0; i + 1 < changes.size(); ++i) applyRowChange(changes[i], true);
        }
        applyRowChange(changes.back(), false);  // user code
        if (!removalPendingFor(*this)) announce(false);  // what is left when that one changed nothing
    } else {
        applyRowChange(everyText, false);  // user code: a sorted view sorts
    }
}

void ItemView::applyRowChange(const RowChange& c, bool /*more*/) {
    switch (c.kind) {
    case ModelSignal::Inserted: itemsInserted(c.first, c.n); break;
    case ModelSignal::Removed: itemsRemoved(c.first, c.n); break;
    case ModelSignal::Moved: itemsMoved(c.first, c.n, c.to); break;
    case ModelSignal::Reset: itemsReset(modelRowCount().value_or(0)); break;
    case ModelSignal::Changed:
        rowHeightsChanged(c.first, c.n);
        itemsChanged(c.first, c.n);
        break;
    }
}

void ItemView::resyncRows(bool /*reset*/) { applyRowChange({ModelSignal::Reset, 0, 0, 0, 0}, false); }

// ---- Keys that user code or an open edit holds ----

void ItemView::shiftFollowed(ItemKey first, std::uint64_t n, bool inserted) {
    eachFollowed([&](ItemKey& k, bool& gone) {
        if (k < first) return;
        if (inserted) {
            if (std::numeric_limits<ItemKey>::max() - k < n) gone = true;
            else k += n;
        } else if (k - first < n) {
            gone = true;
        } else {
            k -= n;
        }
    });
}

void ItemView::checkFollowed() {
    eachFollowed([&](ItemKey& k, bool& gone) {
        const std::optional<std::size_t> i = indexOfKey(k);
        gone = !i || *i >= count_;
    });
}

}  // namespace wb
