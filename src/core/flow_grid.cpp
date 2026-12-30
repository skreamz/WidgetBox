#include "widgetbox/flow_grid.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "layout_detail.hpp"
#include "mirror.hpp"

namespace wb {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr int kMaxColumns = 1 << 16;

using detail::alignIn;
using detail::clean;
using detail::cleanInsets;
using detail::Limits;
using detail::limitsOf;
using detail::paramsOf;

struct Item {
    Widget* w;
    int col, row, span;
    Insets m;
    float width, height;  // the child's own size, margins excluded
    float floor;          // a minContent child's min-content width (else 0)
};

struct Plan {
    int columns = 0;
    float colW = 0.f, x0 = 0.f, groupW = 0.f;
    std::vector<Item> items;
    std::vector<float> rowH;  // margins included
};

// Shared by measure() and arrange(): the column count and width for `width` (+inf: unbounded),
// each visible child's cell, its size at that cell's width, and the row heights.
Plan planFlow(const FlowGrid& g, float width) {
    Plan p;
    const float gap = clean(g.spacing());
    // 0 or less: the columns are as wide as the widest child needs (fromContent).
    const bool fromContent = g.minColumnWidth() <= 0.f;
    float minW = std::max(std::isfinite(g.minColumnWidth()) ? g.minColumnWidth() : 0.f, 1.f);
    int spans = 0;
    for (auto& c : g.children()) {
        if (!c->visible()) continue;
        Item it{};
        it.w = c.get();
        it.span = std::clamp(paramsOf(*c).gridColumnSpan, 1, kMaxColumns);
        it.m = cleanInsets(paramsOf(*c).margin);
        spans = std::min(spans + it.span, kMaxColumns);
        const auto n = static_cast<float>(it.span);
        if (fromContent) {
            // Its natural width with its margins, divided across its columns and their gaps.
            const float natural = detail::preferredSize(*it.w, {kInf, kInf}).w + it.m.left + it.m.right;
            minW = std::max(minW, (natural - gap * (n - 1.f)) / n);
        }
        // A minContent child's columns are at least as wide as its min-content size needs, so
        // fewer columns fit instead of it being squeezed.
        it.floor = detail::minContentOf(*it.w, false, {kInf, kInf}, limitsOf(paramsOf(*c)));
        if (it.floor > 0.f) minW = std::max(minW, (it.floor + it.m.left + it.m.right - gap * (n - 1.f)) / n);
        p.items.push_back(it);
    }
    const bool bounded = std::isfinite(width);
    // As many columns as fit at minW, or with no width bound one row of every child.
    int n = bounded ? static_cast<int>(std::min(std::floor((width + gap) / (minW + gap)), static_cast<float>(kMaxColumns)))
                    : spans;
    n = std::max({n, 1, g.minColumns()});
    if (g.maxColumns() > 0) n = std::min(n, g.maxColumns());
    // Rounded down to a multiple of the step; 1 column is always allowed, and the minimum wins.
    if (g.columnStep() > 1) n = std::max({n / g.columnStep() * g.columnStep(), 1, g.minColumns()});
    p.columns = n;
    const float gaps = gap * static_cast<float>(n - 1);
    p.colW = bounded && g.stretchColumns() ? std::max(0.f, (width - gaps) / static_cast<float>(n)) : minW;
    p.groupW = p.colW * static_cast<float>(n) + gaps;
    // A group wider than the grid starts where the grid does.
    if (bounded && !g.stretchColumns()) p.x0 = alignIn(std::max(0.f, width - p.groupW), 0.f, 0.f, 0.f, g.contentAlign()).offset;

    int col = 0, row = 0;
    for (auto& it : p.items) {
        it.span = std::min(it.span, n);
        if (col + it.span > n) { col = 0; ++row; }
        it.col = col;
        it.row = row;
        col += it.span;
        const float cellW = p.colW * static_cast<float>(it.span) + gap * static_cast<float>(it.span - 1);
        const float aw = std::max(0.f, cellW - it.m.left - it.m.right);
        const auto& lp = paramsOf(*it.w);
        const Limits l = limitsOf(lp);
        // Fill and aspect children take the cell's width; others their natural width within it.
        const Align ax = detail::aspectOf(lp) > 0.f ? Align::Fill : lp.crossAlign;
        const float natural = ax == Align::Fill ? aw : detail::preferredSize(*it.w, {aw, kInf}).w;
        // A minContent child keeps its floor even when one column is too narrow, and overflows.
        it.width = std::max(alignIn(aw, natural, l.min.w, l.max.w, ax).size, it.floor);
        it.height = detail::preferredSize(*it.w, {aw, kInf}, it.width).h;
        if (p.rowH.size() <= static_cast<std::size_t>(row)) p.rowH.resize(static_cast<std::size_t>(row) + 1, 0.f);
        auto& rh = p.rowH[static_cast<std::size_t>(row)];
        rh = std::max(rh, it.height + it.m.top + it.m.bottom);
    }
    return p;
}

}  // namespace

FlowGrid& FlowGrid::setMinColumnWidth(float w) {
    if (w == minColumnWidth_) return *this;
    minColumnWidth_ = w;
    invalidateLayout();
    return *this;
}

FlowGrid& FlowGrid::setColumnLimits(int minColumns, int maxColumns) {
    const int lo = std::max(minColumns, 1);
    int hi = std::max(maxColumns, 0);
    if (hi > 0) hi = std::max(hi, lo);
    if (lo == minColumns_ && hi == maxColumns_) return *this;
    minColumns_ = lo;
    maxColumns_ = hi;
    invalidateLayout();
    return *this;
}

FlowGrid& FlowGrid::setStretchColumns(bool on) {
    if (on == stretchColumns_) return *this;
    stretchColumns_ = on;
    invalidateLayout();
    return *this;
}

FlowGrid& FlowGrid::setContentAlign(Align a) {
    if (a == contentAlign_) return *this;
    contentAlign_ = a;
    invalidateLayout();
    return *this;
}

FlowGrid& FlowGrid::setSpacing(float s) {
    if (s == spacing_) return *this;
    spacing_ = s;
    invalidateLayout();
    return *this;
}

FlowGrid& FlowGrid::setColumnStep(int step) {
    const int st = std::max(step, 1);
    if (st == columnStep_) return *this;
    columnStep_ = st;
    invalidateLayout();
    return *this;
}

// measure() and the arrange() that follows each plan the rows. The second plan is cheap: every
// child's measure it asks for was cached by the first (measureCached), so no plan cache is kept.
Size FlowGrid::measure(Size available) {
    const float width = std::isfinite(available.w) ? std::max(available.w, 0.f) : kInf;
    const Plan p = planFlow(*this, width);
    if (p.items.empty()) return {};
    float h = clean(spacing_) * static_cast<float>(p.rowH.size() - 1);
    for (float v : p.rowH) h += v;
    return {p.groupW, h};
}

void FlowGrid::arrange(Rect rect) {
    const Rect box{std::isfinite(rect.x) ? rect.x : 0.f, std::isfinite(rect.y) ? rect.y : 0.f, clean(rect.w), clean(rect.h)};
    Widget::arrange(box);
    // Right to left it works on the box reflected about x = 0, so a centred group starts on a whole
    // unit there too.
    const bool mirror = detail::rtl(*this);
    const Rect r = detail::mirrorIf(mirror, {}, box);
    const Plan p = planFlow(*this, r.w);
    columns_ = p.columns;
    const float gap = clean(spacing_);
    // A centred or end-aligned group starts on a whole layout unit (never before the grid does).
    const float left = p.x0 > 0.f ? std::max(r.x, std::floor(r.x + p.x0)) : r.x;
    std::vector<float> rowY(p.rowH.size(), r.y);
    for (std::size_t i = 1; i < rowY.size(); ++i) rowY[i] = rowY[i - 1] + p.rowH[i - 1] + gap;
    for (const auto& it : p.items) {
        const auto& lp = paramsOf(*it.w);
        const float cellW = p.colW * static_cast<float>(it.span) + gap * static_cast<float>(it.span - 1);
        const float x = left + (p.colW + gap) * static_cast<float>(it.col);
        const auto row = static_cast<std::size_t>(it.row);
        const Rect slot{x + it.m.left, rowY[row] + it.m.top, std::max(0.f, cellW - it.m.left - it.m.right),
                        std::max(0.f, p.rowH[row] - it.m.top - it.m.bottom)};
        const Align a = lp.crossAlign;
        if (detail::aspectOf(lp) > 0.f) {
            it.w->arrangeCached(detail::mirrorIf(mirror, {}, detail::fitAspect(slot, lp, a, a)));
            continue;
        }
        const Limits l = limitsOf(lp);
        const detail::Placed px = alignIn(slot.w, it.width, it.width, it.width, a);
        const detail::Placed py = alignIn(slot.h, it.height, l.min.h, l.max.h, a);
        it.w->arrangeCached(detail::mirrorIf(mirror, {}, {slot.x + px.offset, slot.y + py.offset, px.size, py.size}));
    }
}

}  // namespace wb
