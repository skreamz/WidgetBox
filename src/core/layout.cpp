#include "widgetbox/layout.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

#include "layout_detail.hpp"
#include "mirror.hpp"
#include "widgetbox/context.hpp"

namespace wb {

namespace {

constexpr float kInf = std::numeric_limits<float>::infinity();

using detail::alignIn;
using detail::clampTo;
using detail::clean;
using detail::cleanInsets;
using detail::cleanMax;
using detail::Limits;
using detail::limitsOf;
using detail::minContentOf;
using detail::paramsOf;
using detail::Placed;

// An available size: NaN and any infinity mean unbounded (+inf); negatives become 0.
float availOf(float v) { return std::isfinite(v) ? std::max(v, 0.f) : kInf; }
// Available size minus padding, clamped at 0; unbounded stays unbounded.
float availInner(float v, float pad) { return std::isfinite(v) ? std::max(0.f, v - pad) : kInf; }
Rect cleanRect(Rect r) {
    return {std::isfinite(r.x) ? r.x : 0.f, std::isfinite(r.y) ? r.y : 0.f, clean(r.w), clean(r.h)};
}

Size clampSize(Size p, const Limits& l) {
    return {clampTo(clean(p.w), l.min.w, l.max.w), clampTo(clean(p.h), l.min.h, l.max.h)};
}

// The largest box with `ratio` (width over height, > 0) inside `room`, where an infinite axis
// does not bound it; nullopt when neither axis does.
std::optional<Size> fitRatio(Size room, float ratio) {
    const bool boundedW = std::isfinite(room.w), boundedH = std::isfinite(room.h);
    if (!boundedW && !boundedH) return std::nullopt;
    if (boundedH && (!boundedW || room.h * ratio <= room.w)) return Size{room.h * ratio, room.h};
    return Size{room.w, room.w / ratio};
}

// The measured size, clamped. A child never gets more room than its own maximum (so wrapping
// honours maxSize). With an aspect ratio: the measured width (the height if the width is 0) and
// the height the ratio gives it, shrunk with the ratio kept to the largest box inside that room
// when it overflows the room on either axis.
Size measuredOf(Widget& c, Size avail, const Limits& l) {
    const Size room{std::min(avail.w, l.max.w), std::min(avail.h, l.max.h)};
    const float ratio = detail::aspectOf(paramsOf(c));
    if (ratio <= 0.f) return clampSize(c.measureCached(room), l);
    const Size m = c.measureCached(room);
    const float mw = clean(m.w), mh = clean(m.h);
    Size natural = mw > 0.f ? Size{mw, mw / ratio} : Size{mh * ratio, mh};
    // Only a bounded axis can overflow, so fitRatio has a box here.
    if (natural.w > room.w || natural.h > room.h) natural = fitRatio(room, ratio).value_or(natural);
    return clampSize(natural, l);
}

// Both preferred axes set: no measure. One set: measured with that axis's available size equal
// to the preference, which then overrides the measured value on that axis.
Size preferredOf(Widget& c, Size avail, const Limits& l, const PreferredSize& pr) {
    if (pr.w && pr.h) return clampSize({*pr.w, *pr.h}, l);
    // With an aspect ratio, one preferred axis (within its limits) gives the other.
    if (const float ratio = detail::aspectOf(paramsOf(c)); ratio > 0.f && (pr.w || pr.h)) {
        if (pr.w) {
            const float w = clampTo(clean(*pr.w), l.min.w, l.max.w);
            return clampSize({w, w / ratio}, l);
        }
        const float h = clampTo(clean(*pr.h), l.min.h, l.max.h);
        return clampSize({h * ratio, h}, l);
    }
    if (!pr.w && !pr.h) return measuredOf(c, avail, l);
    Size room{std::min(avail.w, l.max.w), std::min(avail.h, l.max.h)};
    if (pr.w) room.w = clean(*pr.w);
    if (pr.h) room.h = clean(*pr.h);
    Size p = c.measureCached(room);
    if (pr.w) p.w = *pr.w;
    if (pr.h) p.h = *pr.h;
    return clampSize(p, l);
}

Size preferredOf(Widget& c, Size avail, const Limits& l) {
    return preferredOf(c, avail, l, paramsOf(c).preferred);
}

struct BoxItem {
    Widget* w;
    float pref, lo, hi, size, cross, crossLo, crossHi, stretch, lead, trail, crossLead, crossTrail;
    // An aspect child's main size at which its ratio box fills the cross room: stretch space
    // beyond it goes to the other stretch children first (infinite without a ratio).
    float fill = kInf;
};

std::vector<BoxItem> gatherBox(Widget& self, bool vertical, Size avail) {
    std::vector<BoxItem> items;
    for (auto& c : self.children()) {
        if (!c->visible()) continue;
        const auto& lp = paramsOf(*c);
        Limits l = limitsOf(lp);
        Insets m = cleanInsets(lp.margin);
        // Measure within the cross extent left after the child's cross margins.
        Size ca = avail;
        if (vertical && std::isfinite(ca.w)) ca.w = std::max(0.f, ca.w - m.left - m.right);
        if (!vertical && std::isfinite(ca.h)) ca.h = std::max(0.f, ca.h - m.top - m.bottom);
        Size p = preferredOf(*c, ca, l);
        BoxItem it{};
        it.w = c.get();
        it.stretch = clean(lp.stretch);
        if (vertical) {
            it.pref = p.h; it.lo = l.min.h; it.hi = l.max.h;
            it.cross = p.w; it.crossLo = l.min.w; it.crossHi = l.max.w;
            it.lead = m.top; it.trail = m.bottom; it.crossLead = m.left; it.crossTrail = m.right;
        } else {
            it.pref = p.w; it.lo = l.min.w; it.hi = l.max.w;
            it.cross = p.h; it.crossLo = l.min.h; it.crossHi = l.max.h;
            it.lead = m.left; it.trail = m.right; it.crossLead = m.top; it.crossTrail = m.bottom;
        }
        // A minContent child shrinks no further than its min-content size.
        it.lo = std::max(it.lo, minContentOf(*c, vertical, ca, l));
        it.pref = std::max(it.pref, it.lo);
        if (const float ratio = detail::aspectOf(lp); ratio > 0.f) {
            const float crossRoom = std::min(vertical ? ca.w : ca.h, it.crossHi);
            if (std::isfinite(crossRoom))
                it.fill = std::max({it.lo, it.pref, vertical ? crossRoom / ratio : crossRoom * ratio});
        }
        it.size = it.pref;
        items.push_back(it);
    }
    return items;
}

void distribute(std::vector<BoxItem>& items, float free) {
    if (free > 0) {
        // Shares `amount` among the stretch items below `limit`, by weight, again and again as
        // items reach it; returns what no item could take.
        const auto share = [&](float amount, auto limit) {
            for (std::size_t round = 0; round <= items.size() && amount > 0; ++round) {
                float total = 0;
                for (const auto& it : items)
                    if (it.stretch > 0 && it.size < limit(it)) total += it.stretch;
                if (total <= 0) break;
                float used = 0;
                for (auto& it : items) {
                    if (!(it.stretch > 0 && it.size < limit(it))) continue;
                    const float grown = std::min(limit(it), it.size + amount * it.stretch / total);
                    used += grown - it.size;
                    it.size = grown;
                }
                amount -= used;
                if (used <= 0) break;
            }
            return amount;
        };
        // An item stops at its max size and, with an aspect ratio, where its box fills the cross
        // room (`fill`), so the other stretch items take the rest. What none of them can take
        // goes to the aspect items after all, up to their max (the box is centred in its slot).
        const float left = share(free, [](const BoxItem& it) { return std::min(it.hi, it.fill); });
        share(left, [](const BoxItem& it) { return it.hi; });
    } else if (free < 0) {
        float deficit = -free, room = 0;
        for (auto& it : items) room += std::max(0.f, it.pref - it.lo);
        if (room <= 0) return;
        for (auto& it : items) {
            float share = std::max(0.f, it.pref - it.lo);
            it.size = it.pref - std::min(share, deficit * share / room);
        }
    }
}

// Shared by measure() and arrange(): height-for-width. Resolves each item's main size with
// distribute() (preferred sizes when the main axis is unbounded), then re-measures every Row child
// without a preferred height at that main size and the cross space to get its cross size.
std::vector<BoxItem> resolveBox(Widget& self, bool vertical, Size inner, float gap) {
    auto items = gatherBox(self, vertical, inner);
    float innerMain = vertical ? inner.h : inner.w;
    float innerCross = vertical ? inner.w : inner.h;
    if (items.empty()) return items;
    if (std::isfinite(innerMain)) {
        float used = gap * static_cast<float>(items.size() - 1);
        for (auto& it : items) used += it.pref + it.lead + it.trail;
        distribute(items, innerMain - used);
    }
    // A Column's children were already measured at the full cross width, so only a Row needs this.
    // A preferred width does not apply here: the height is measured at the resolved width.
    if (!vertical) {
        for (auto& it : items) {
            const auto& lp = paramsOf(*it.w);
            if (lp.preferred.h) continue;
            float crossAvail = std::isfinite(innerCross) ? std::max(0.f, innerCross - it.crossLead - it.crossTrail) : kInf;
            if (const float ratio = detail::aspectOf(lp); ratio > 0.f) {
                // The resolved width gives the height, within the cross room and the limits.
                it.cross = clampTo(std::min(it.size / ratio, crossAvail), it.crossLo, it.crossHi);
                continue;
            }
            it.cross = measuredOf(*it.w, {it.size, crossAvail}, limitsOf(lp)).h;
        }
    }
    return items;
}

}  // namespace

namespace detail {

Size measureBoxChildren(Widget& self, bool vertical, Size inner, float spacing) {
    const float gap = clean(spacing);
    auto items = resolveBox(self, vertical, {availOf(inner.w), availOf(inner.h)}, gap);
    float main = 0, cross = 0;
    for (auto& it : items) {
        main += it.pref + it.lead + it.trail;
        cross = std::max(cross, it.cross + it.crossLead + it.crossTrail);
    }
    if (!items.empty()) main += gap * static_cast<float>(items.size() - 1);
    return vertical ? Size{cross, main} : Size{main, cross};
}

void arrangeBoxChildren(Widget& self, bool vertical, Rect room, float spacing, MainAlign align) {
    // Right to left it works on the room reflected about x = 0, so what is centred starts on a whole
    // unit there too. A room without an end has no right side to start from.
    const bool mirror = std::isfinite(room.w) && rtl(self);
    const Rect inner = mirrorIf(mirror, {}, room);
    const float gap = clean(spacing);
    auto items = resolveBox(self, vertical, {inner.w, inner.h}, gap);
    if (items.empty()) return;
    float innerCross = vertical ? inner.w : inner.h;

    // What the sizes, margins and gaps leave over: none when the children overflow.
    float free = (vertical ? inner.h : inner.w) - gap * static_cast<float>(items.size() - 1);
    for (const auto& it : items) free -= it.size + it.lead + it.trail;
    // The float error of those sums: a residue below it is no free space, and a position that
    // close under a whole unit counts as on it.
    constexpr float kSlack = 0.01f;
    free = std::isfinite(free) && free >= kSlack ? free : 0.f;

    // Center starts the whole group on a whole unit (never before the leading edge), End where
    // it ends at the trailing edge; the children then follow at the exact spacing.
    const float origin = vertical ? inner.y : inner.x;
    const float trailing = origin + (vertical ? inner.h : inner.w);
    float pos = origin;
    if (free > 0.f && align == MainAlign::Center) pos = std::max(origin, std::floor(origin + free * 0.5f + kSlack));
    const bool toEnd = free > 0.f && align == MainAlign::End;
    if (toEnd) pos = origin + free;
    const bool between = free > 0.f && align == MainAlign::SpaceBetween;
    float previousEnd = origin;  // where the child before stops, with its margin and the gap
    for (std::size_t i = 0; i < items.size(); ++i) {
        auto& it = items[i];
        const auto& lp = paramsOf(*it.w);
        float crossAvail = std::max(0.f, innerCross - it.crossLead - it.crossTrail);
        float crossStart = (vertical ? inner.x : inner.y) + it.crossLead;
        pos += it.lead;
        // SpaceBetween: the children between take their share of the free space and are floored
        // to a whole unit, but neither into the child before nor (a position just under a whole
        // unit) past what leaves the ones after it their room. Its last child, and End's, is placed
        // back from the trailing edge, so no rounding is left there.
        float at = pos;
        const bool last = i + 1 == items.size();
        if (last && (toEnd || (between && i > 0))) {
            at = trailing - it.trail - it.size;
        } else if (between && i > 0) {
            const float share = free * static_cast<float>(i) / static_cast<float>(items.size() - 1);
            at = std::max(std::min(std::floor(pos + share + kSlack), pos + free), previousEnd + it.lead);
        }
        Rect out;
        if (aspectOf(lp) > 0.f) {
            // The whole slot, then the ratio's box in it: crossAlign across, centred along.
            // fitAspect applies the limits itself, so it.cross, crossLo and crossHi go unused.
            const Rect slot = vertical ? Rect{crossStart, at, crossAvail, it.size} : Rect{at, crossStart, it.size, crossAvail};
            out = vertical ? fitAspect(slot, lp, lp.crossAlign, Align::Center) : fitAspect(slot, lp, Align::Center, lp.crossAlign);
        } else {
            Placed c = alignIn(crossAvail, it.cross, it.crossLo, it.crossHi, lp.crossAlign);
            float crossPos = crossStart + c.offset;
            out = vertical ? Rect{crossPos, at, c.size, it.size} : Rect{at, crossPos, it.size, c.size};
        }
        it.w->arrangeCached(mirrorIf(mirror, {}, out));
        previousEnd = at + it.size + it.trail + gap;
        pos += it.size + it.trail + gap;
    }
}

}  // namespace detail

Size BoxLayout::measure(Size available) {
    Insets pad = cleanInsets(padding_);
    const Size content = detail::measureBoxChildren(
        *this, vertical_,
        {availInner(available.w, pad.left + pad.right), availInner(available.h, pad.top + pad.bottom)}, spacing_);
    return {content.w + pad.left + pad.right, content.h + pad.top + pad.bottom};
}

void BoxLayout::arrange(Rect rect) {
    Rect r = cleanRect(rect);
    Widget::arrange(r);
    // Reflected rather than inset by the exchanged sides: the same, but for a padding too wide for r.
    const Rect inner = detail::mirrorIf(detail::rtl(*this), r, r.inset(cleanInsets(padding_)));
    detail::arrangeBoxChildren(*this, vertical_, inner, spacing_, mainAlign_);
}

namespace {

struct Cell {
    Widget* w;
    int col, row, colSpan, rowSpan;
    Size pref, floor;  // floor: a minContent cell's min-content size (else 0)
    Limits lim;
    Insets m;
};

struct GridMetrics {
    std::vector<Cell> cells;
    std::vector<float> colContent, rowContent, weight, rowWeight;
    // The largest floor (margins included) among each track's minContent cells spanning only it.
    std::vector<float> colFloor, rowFloor;
    int ncols = 0, nrows = 0;
};

// The sizes of the stretch tracks (weight > 0) sharing `share` by weight, each at least its
// floor: a track whose share falls below its floor takes the floor, and the others share the
// rest, again until none does. Content tracks (weight 0) keep 0 here.
std::vector<float> shareTracks(float share, const std::vector<float>& weight, const std::vector<float>& floor) {
    std::vector<float> size(weight.size(), 0.f);
    std::vector<bool> fixed(weight.size(), false);
    for (std::size_t round = 0; round <= weight.size(); ++round) {
        float total = 0, rest = share;
        for (std::size_t i = 0; i < weight.size(); ++i) {
            if (!(weight[i] > 0)) continue;
            if (fixed[i]) rest -= floor[i];
            else total += weight[i];
        }
        rest = std::max(0.f, rest);
        bool again = false;
        for (std::size_t i = 0; i < weight.size(); ++i) {
            if (!(weight[i] > 0) || fixed[i]) continue;
            size[i] = rest * weight[i] / total;
            if (size[i] < floor[i]) {
                size[i] = floor[i];
                fixed[i] = true;
                again = true;
            }
        }
        if (!again || total <= 0) break;
    }
    for (std::size_t i = 0; i < weight.size(); ++i)
        if (weight[i] > 0 && fixed[i]) size[i] = floor[i];
    return size;
}

GridMetrics gatherGrid(Widget& self, const std::vector<float>& columns, const std::vector<float>& rows,
                       Size avail) {
    GridMetrics g;
    for (auto& c : self.children()) {
        if (!c->visible()) continue;
        const auto& lp = paramsOf(*c);
        Cell cell{};
        cell.w = c.get();
        cell.col = std::clamp(lp.gridColumn, 0, 1 << 16);
        cell.row = std::clamp(lp.gridRow, 0, 1 << 16);
        cell.colSpan = std::clamp(lp.gridColumnSpan, 1, 1 << 16);
        cell.rowSpan = std::clamp(lp.gridRowSpan, 1, 1 << 16);
        cell.lim = limitsOf(lp);
        cell.pref = preferredOf(*c, avail, cell.lim);
        cell.m = cleanInsets(lp.margin);
        // A minContent cell's track shrinks no further than its min-content size.
        cell.floor = {minContentOf(*c, false, avail, cell.lim), minContentOf(*c, true, avail, cell.lim)};
        cell.pref = {std::max(cell.pref.w, cell.floor.w), std::max(cell.pref.h, cell.floor.h)};
        g.ncols = std::max(g.ncols, cell.col + cell.colSpan);
        g.nrows = std::max(g.nrows, cell.row + cell.rowSpan);
        g.cells.push_back(cell);
    }
    g.ncols = std::max(g.ncols, static_cast<int>(std::min<std::size_t>(columns.size(), 1 << 16)));
    g.nrows = std::max(g.nrows, static_cast<int>(std::min<std::size_t>(rows.size(), 1 << 16)));
    g.colContent.assign(static_cast<std::size_t>(g.ncols), 0.f);
    g.rowContent.assign(static_cast<std::size_t>(g.nrows), 0.f);
    g.weight.assign(static_cast<std::size_t>(g.ncols), 1.f);
    for (std::size_t i = 0; i < g.weight.size() && i < columns.size(); ++i) g.weight[i] = clean(columns[i]);
    g.rowWeight.assign(static_cast<std::size_t>(g.nrows), 0.f);  // rows default to content-sized
    for (std::size_t i = 0; i < g.rowWeight.size() && i < rows.size(); ++i) g.rowWeight[i] = clean(rows[i]);
    g.colFloor.assign(static_cast<std::size_t>(g.ncols), 0.f);
    g.rowFloor.assign(static_cast<std::size_t>(g.nrows), 0.f);
    for (auto& c : g.cells) {
        if (c.colSpan == 1) {
            const auto i = static_cast<std::size_t>(c.col);
            g.colContent[i] = std::max(g.colContent[i], c.pref.w + c.m.left + c.m.right);
            if (c.floor.w > 0) g.colFloor[i] = std::max(g.colFloor[i], c.floor.w + c.m.left + c.m.right);
        }
    }
    // The rows are sized by measureGridRows, once the column widths are known.
    return g;
}

// The column widths at `width` (NaN or infinite: unbounded): content columns (weight 0) at
// their content, stretch columns sharing what is left by weight (shareTracks). Unbounded, every
// column is at its content.
std::vector<float> columnWidths(const GridMetrics& g, float width, float gx) {
    std::vector<float> colW = g.colContent;
    if (!std::isfinite(width)) return colW;
    float fixed = 0, totalWeight = 0;
    for (std::size_t i = 0; i < g.colContent.size(); ++i) {
        if (g.weight[i] > 0) totalWeight += g.weight[i];
        else fixed += g.colContent[i];
    }
    if (totalWeight <= 0) return colW;
    const float share = std::max(0.f, width - fixed - gx * static_cast<float>(std::max(0, g.ncols - 1)));
    const std::vector<float> stretchW = shareTracks(share, g.weight, g.colFloor);
    for (std::size_t i = 0; i < colW.size(); ++i)
        if (g.weight[i] > 0) colW[i] = stretchW[i];
    return colW;
}

// Height for width: re-measures each cell's height (and a minContent cell's height floor) at the
// width it gets in its spanned columns `colW`, then sizes the content rows and row floors from
// those heights. An aspect cell's height is the ratio's at its width, capped at the columns.
void measureGridRows(GridMetrics& g, const std::vector<float>& colW, float gx, float availH) {
    std::fill(g.rowContent.begin(), g.rowContent.end(), 0.f);
    std::fill(g.rowFloor.begin(), g.rowFloor.end(), 0.f);
    for (auto& c : g.cells) {
        float cw = gx * static_cast<float>(c.colSpan - 1);
        for (int i = c.col; i < c.col + c.colSpan; ++i) cw += colW[static_cast<std::size_t>(i)];
        const float aw = std::max(0.f, cw - c.m.left - c.m.right);
        const auto& lp = paramsOf(*c.w);
        // A Fill cell spanning rows sizes no row and is stretched to its rows: its height is
        // never read, so it is not measured again.
        if (c.rowSpan > 1 && lp.crossAlign == Align::Fill && detail::aspectOf(lp) <= 0.f) continue;
        if (const float ratio = detail::aspectOf(lp); ratio > 0.f) {
            if (!lp.preferred.h) {
                const float w = clampTo(std::min(c.pref.w, aw), c.lim.min.w, c.lim.max.w);
                c.pref.h = std::max(clampTo(w / ratio, c.lim.min.h, c.lim.max.h), c.floor.h);
            }
        } else {
            // The width arrange gives the cell, as a preference: the height is measured at it.
            const float w = alignIn(aw, c.pref.w, c.lim.min.w, c.lim.max.w, lp.crossAlign).size;
            PreferredSize pr = lp.preferred;
            pr.w = w;
            c.floor.h = minContentOf(*c.w, true, {w, availH}, c.lim);
            c.pref.h = std::max(preferredOf(*c.w, {w, availH}, c.lim, pr).h, c.floor.h);
        }
        if (c.rowSpan == 1) {
            const auto i = static_cast<std::size_t>(c.row);
            g.rowContent[i] = std::max(g.rowContent[i], c.pref.h + c.m.top + c.m.bottom);
            if (c.floor.h > 0) g.rowFloor[i] = std::max(g.rowFloor[i], c.floor.h + c.m.top + c.m.bottom);
        }
    }
}

}  // namespace

Size Grid::measure(Size available) {
    const Size avail{availOf(available.w), availOf(available.h)};
    auto g = gatherGrid(*this, columns_, rows_, avail);
    float w = 0, h = 0;
    for (float v : g.colContent) w += v;
    if (g.ncols > 1) w += clean(spacing_.x) * static_cast<float>(g.ncols - 1);
    // The heights are those the cells take at the column widths an arrange at the reported width
    // gives (a parent that places the Grid at it, such as a Canvas, needs no more), or at the
    // available width when that is narrower (a parent that fills it). A wider arrange gives
    // wider columns, which need no more height.
    measureGridRows(g, columnWidths(g, std::min(w, avail.w), clean(spacing_.x)), clean(spacing_.x), avail.h);
    for (float v : g.rowContent) h += v;
    if (g.nrows > 1) h += clean(spacing_.y) * static_cast<float>(g.nrows - 1);
    return {w, h};
}

void Grid::arrange(Rect rect) {
    Rect r = cleanRect(rect);
    Widget::arrange(r);
    auto g = gatherGrid(*this, columns_, rows_, {r.w, r.h});
    if (g.cells.empty()) return;
    const bool mirror = detail::rtl(*this);  // each cell's child is reflected in r
    float gx = clean(spacing_.x), gy = clean(spacing_.y);
    const std::vector<float> colW = columnWidths(g, r.w, gx);
    measureGridRows(g, colW, gx, r.h);
    std::vector<float> colX(colW.size() + 1), rowY(g.rowContent.size() + 1);
    colX[0] = r.x;
    for (std::size_t i = 0; i < colW.size(); ++i) colX[i + 1] = colX[i] + colW[i] + gx;
    // Rows with weight > 0 share the height left after the content rows and spacing.
    float fixedH = 0, totalRowWeight = 0;
    for (std::size_t i = 0; i < g.rowContent.size(); ++i) {
        if (g.rowWeight[i] > 0) totalRowWeight += g.rowWeight[i];
        else fixedH += g.rowContent[i];
    }
    const float shareH = std::max(0.f, r.h - fixedH - gy * static_cast<float>(std::max(0, g.nrows - 1)));
    const std::vector<float> stretchH = totalRowWeight > 0 ? shareTracks(shareH, g.rowWeight, g.rowFloor) : std::vector<float>{};
    rowY[0] = r.y;
    for (std::size_t i = 0; i < g.rowContent.size(); ++i) {
        const float h = g.rowWeight[i] > 0 ? stretchH[i] : g.rowContent[i];
        rowY[i + 1] = rowY[i] + h + gy;
    }
    for (auto& c : g.cells) {
        auto c0 = static_cast<std::size_t>(c.col), c1 = static_cast<std::size_t>(c.col + c.colSpan);
        auto r0 = static_cast<std::size_t>(c.row), r1 = static_cast<std::size_t>(c.row + c.rowSpan);
        float cw = colX[c1] - gx - colX[c0], ch = rowY[r1] - gy - rowY[r0];
        float aw = std::max(0.f, cw - c.m.left - c.m.right), ah = std::max(0.f, ch - c.m.top - c.m.bottom);
        Align a = paramsOf(*c.w).crossAlign;
        if (detail::aspectOf(paramsOf(*c.w)) > 0.f) {
            const Rect slot{colX[c0] + c.m.left, rowY[r0] + c.m.top, aw, ah};
            c.w->arrangeCached(detail::mirrorIf(mirror, r, detail::fitAspect(slot, paramsOf(*c.w), a, a)));
            continue;
        }
        Placed px = alignIn(aw, c.pref.w, c.lim.min.w, c.lim.max.w, a);
        Placed py = alignIn(ah, c.pref.h, c.lim.min.h, c.lim.max.h, a);
        c.w->arrangeCached(detail::mirrorIf(
            mirror, r, {colX[c0] + c.m.left + px.offset, rowY[r0] + c.m.top + py.offset, px.size, py.size}));
    }
}

Size Canvas::measure(Size available) {
    Size avail{availOf(available.w), availOf(available.h)};
    float w = 0, h = 0;
    for (auto& c : children()) {
        if (!c->visible()) continue;
        const auto& lp = paramsOf(*c);
        Size p = preferredOf(*c, avail, limitsOf(lp));
        w = std::max(w, p.w + clean(lp.offsets.left));
        h = std::max(h, p.h + clean(lp.offsets.top));
    }
    return {w, h};
}

Canvas& Canvas::setSafeArea(bool on) {
    if (on == safeArea_) return *this;
    safeArea_ = on;
    invalidateLayout();
    return *this;
}

Canvas& Canvas::setMirrored(bool on) {
    if (on == mirrorsPlaces_) return *this;
    mirrorsPlaces_ = on;
    invalidateLayout();
    return *this;
}

void Canvas::arrange(Rect rect) {
    Rect r = cleanRect(rect);
    Widget::arrange(r);
    const bool mirror = mirrorsPlaces_ && detail::rtl(*this);
    Rect area = r;
    if (safeArea_ && window()) {
        // The safe rect is in window layout units; the children are placed in this frame.
        const Rect safe = window()->safeRect();
        const auto tl = mapFromWindow({safe.x, safe.y});
        const auto br = mapFromWindow({safe.x + safe.w, safe.y + safe.h});
        if (tl && br) {
            const Rect s = cleanRect({tl->x, tl->y, br->x - tl->x, br->y - tl->y});
            const Rect cut = r.intersect(s);
            area = cut.w > 0.f && cut.h > 0.f ? cut : detail::mirrorIf(mirror, r, {r.x, r.y, 0.f, 0.f});
        }
    }
    for (auto& c : children())
        if (c->visible()) detail::arrangeCanvasChild(*c, area, mirror);
}

namespace detail {

void arrangeCanvasChild(Widget& c, Rect rect, bool mirror) {
    const Rect r = cleanRect(rect);
    auto f = [](float v) { return std::isfinite(v) ? v : 0.f; };
    const auto& lp = paramsOf(c);
    Limits l = limitsOf(lp);
    Size p = preferredOf(c, {r.w, r.h}, l);
    float x0 = r.w * f(lp.anchors.left) + f(lp.offsets.left);
    float y0 = r.h * f(lp.anchors.top) + f(lp.offsets.top);
    float x1 = r.w * f(lp.anchors.right) + f(lp.offsets.right);
    float y1 = r.h * f(lp.anchors.bottom) + f(lp.offsets.bottom);
    // Point anchors (no span, including the default) use the measured size.
    if (x1 <= x0) x1 = x0 + p.w;
    if (y1 <= y0) y1 = y0 + p.h;
    float w = clampTo(x1 - x0, l.min.w, l.max.w), h = clampTo(y1 - y0, l.min.h, l.max.h);
    // Huge finite anchors or offsets can still overflow to inf (or inf - inf = NaN).
    Rect box = cleanRect({r.x + x0, r.y + y0, w, h});
    if (aspectOf(lp) > 0.f) box = cleanRect(fitAspect(box, lp, lp.crossAlign, lp.crossAlign));
    c.arrangeCached(cleanRect(mirrorIf(mirror, r, box)));
}

float aspectOf(const LayoutParams& lp) {
    return std::isfinite(lp.aspectRatio) && lp.aspectRatio > 0.f ? lp.aspectRatio : 0.f;
}

Rect fitAspect(Rect slot, const LayoutParams& lp, Align alignX, Align alignY) {
    const float ratio = aspectOf(lp);
    if (ratio <= 0.f) return slot;
    const Limits l = limitsOf(lp);
    const float sw = clean(slot.w), sh = clean(slot.h);
    // Both axes of the room are finite, so fitRatio always has a box.
    const Size box = clampSize(fitRatio({std::min(sw, l.max.w), std::min(sh, l.max.h)}, ratio).value_or(Size{}), l);
    auto place = [](float avail, float size, Align a) {
        if (a == Align::Start) return 0.f;
        if (a == Align::End) return avail - size;
        return (avail - size) * 0.5f;
    };
    return {slot.x + place(sw, box.w, alignX), slot.y + place(sh, box.h, alignY), box.w, box.h};
}

float minContentOf(Widget& c, bool vertical, Size avail, const Limits& l) {
    const auto& lp = paramsOf(c);
    if (!lp.minContent) return 0.f;
    const Size room = vertical ? Size{std::min(avail.w, l.max.w), 0.f} : Size{0.f, std::min(avail.h, l.max.h)};
    const Size m = c.measureCached(room);
    Size natural{clean(m.w), clean(m.h)};
    if (const float ratio = detail::aspectOf(lp); ratio > 0.f)
        natural = natural.w > 0.f ? Size{natural.w, natural.w / ratio} : Size{natural.h * ratio, natural.h};
    return vertical ? clampTo(natural.h, l.min.h, l.max.h) : clampTo(natural.w, l.min.w, l.max.w);
}

Size preferredSize(Widget& c, Size available, std::optional<float> fixedWidth) {
    const Size avail{availOf(available.w), availOf(available.h)};
    const Limits l = limitsOf(paramsOf(c));
    if (!fixedWidth) return preferredOf(c, avail, l);
    PreferredSize pr = paramsOf(c).preferred;
    pr.w = clean(*fixedWidth);
    return preferredOf(c, avail, l, pr);
}

}  // namespace detail

}  // namespace wb
