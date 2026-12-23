#include "widgetbox/flow_grid.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "layout_detail.hpp"

namespace wb {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr int kMaxColumns = 1 << 16;

// NaN, infinite and negative values all become 0.
float clean(float v) { return std::isfinite(v) && v > 0.f ? v : 0.f; }
float cleanMax(float v) { return std::isnan(v) ? kInf : std::max(v, 0.f); }
float clampTo(float v, float lo, float hi) { return std::min(std::max(v, lo), hi); }
Insets cleanInsets(Insets i) { return {clean(i.left), clean(i.top), clean(i.right), clean(i.bottom)}; }

// Read-only access: the non-const Widget::layout() would invalidate layout mid-arrange.
const LayoutParams& paramsOf(const Widget& w) { return w.layout(); }

struct Range { float lo, hi; };
Range widthLimits(const LayoutParams& lp) {
    const float lo = clean(lp.minSize.w);
    return {lo, std::max(cleanMax(lp.maxSize.w), lo)};
}
Range heightLimits(const LayoutParams& lp) {
    const float lo = clean(lp.minSize.h);
    return {lo, std::max(cleanMax(lp.maxSize.h), lo)};
}

// Where a size sits in `avail` under `a` (Fill and Start: at the start).
float offsetIn(float avail, float size, Align a) {
    if (a == Align::Center) return (avail - size) * 0.5f;
    if (a == Align::End) return avail - size;
    return 0.f;
}

struct Item {
    Widget* w;
    int col, row, span;
    Insets m;
    float width, height;  // the child's own size, margins excluded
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
    const float minW = std::max(std::isfinite(g.minColumnWidth()) ? g.minColumnWidth() : 0.f, 1.f);
    int spans = 0;
    for (auto& c : g.children()) {
        if (!c->visible()) continue;
        Item it{};
        it.w = c.get();
        it.span = std::clamp(paramsOf(*c).gridColumnSpan, 1, kMaxColumns);
        it.m = cleanInsets(paramsOf(*c).margin);
        spans = std::min(spans + it.span, kMaxColumns);
        p.items.push_back(it);
    }
    const bool bounded = std::isfinite(width);
    // As many columns as fit at minW, or with no width bound one row of every child.
    int n = bounded ? static_cast<int>(std::min(std::floor((width + gap) / (minW + gap)), static_cast<float>(kMaxColumns)))
                    : spans;
    n = std::max({n, 1, g.minColumns()});
    if (g.maxColumns() > 0) n = std::min(n, g.maxColumns());
    p.columns = n;
    const float gaps = gap * static_cast<float>(n - 1);
    p.colW = bounded && g.stretchColumns() ? std::max(0.f, (width - gaps) / static_cast<float>(n)) : minW;
    p.groupW = p.colW * static_cast<float>(n) + gaps;
    // A group wider than the grid starts at its left edge.
    if (bounded && !g.stretchColumns()) p.x0 = offsetIn(std::max(0.f, width - p.groupW), 0.f, g.contentAlign());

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
        const Range lw = widthLimits(lp);
        // Fill and aspect children take the cell's width; others their natural width within it.
        it.width = lp.crossAlign == Align::Fill || detail::aspectOf(lp) > 0.f
                       ? clampTo(aw, lw.lo, lw.hi)
                       : clampTo(std::min(detail::preferredSize(*it.w, {aw, kInf}).w, aw), lw.lo, lw.hi);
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

Size FlowGrid::measure(Size available) {
    const float width = std::isfinite(available.w) ? std::max(available.w, 0.f) : kInf;
    const Plan p = planFlow(*this, width);
    if (p.items.empty()) return {};
    float h = clean(spacing_) * static_cast<float>(p.rowH.size() - 1);
    for (float v : p.rowH) h += v;
    return {p.groupW, h};
}

void FlowGrid::arrange(Rect rect) {
    const Rect r{std::isfinite(rect.x) ? rect.x : 0.f, std::isfinite(rect.y) ? rect.y : 0.f, clean(rect.w), clean(rect.h)};
    Widget::arrange(r);
    const Plan p = planFlow(*this, r.w);
    columns_ = p.columns;
    const float gap = clean(spacing_);
    std::vector<float> rowY(p.rowH.size(), r.y);
    for (std::size_t i = 1; i < rowY.size(); ++i) rowY[i] = rowY[i - 1] + p.rowH[i - 1] + gap;
    for (const auto& it : p.items) {
        const auto& lp = paramsOf(*it.w);
        const float cellW = p.colW * static_cast<float>(it.span) + gap * static_cast<float>(it.span - 1);
        const float x = r.x + p.x0 + (p.colW + gap) * static_cast<float>(it.col);
        const auto row = static_cast<std::size_t>(it.row);
        const Rect slot{x + it.m.left, rowY[row] + it.m.top, std::max(0.f, cellW - it.m.left - it.m.right),
                        std::max(0.f, p.rowH[row] - it.m.top - it.m.bottom)};
        const Align a = lp.crossAlign;
        if (detail::aspectOf(lp) > 0.f) {
            it.w->arrangeCached(detail::fitAspect(slot, lp, a, a));
            continue;
        }
        const Range lh = heightLimits(lp);
        const float h = a == Align::Fill ? clampTo(slot.h, lh.lo, lh.hi) : clampTo(std::min(it.height, slot.h), lh.lo, lh.hi);
        it.w->arrangeCached({slot.x + offsetIn(slot.w, it.width, a), slot.y + offsetIn(slot.h, h, a), it.width, h});
    }
}

}  // namespace wb
