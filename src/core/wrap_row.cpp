#include "widgetbox/wrap_row.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <utility>

#include "layout_detail.hpp"
#include "mirror.hpp"

namespace wb {

namespace {

using detail::BoxItem;
using detail::clean;
using detail::cleanInsets;

constexpr float kInf = std::numeric_limits<float>::infinity();

// The visible children of `row`, each measured at `width` less its margins (+inf: unbounded). The
// height is unbounded in measure() and arrange() alike, so both get the same lines.
void gather(const WrapRow& row, float width, std::vector<BoxItem>& items) {
    items.clear();
    for (const auto& c : row.children()) {
        if (!c->visible()) continue;
        const Insets m = cleanInsets(detail::paramsOf(*c).margin);
        items.push_back(detail::boxItem(*c, false, {std::max(0.f, width - m.left - m.right), kInf}));
    }
}

// Breaks the items into lines at `width`, gives each item its final size and calls
// line(items, height) for each line.
template <class Line>
void eachLine(std::span<BoxItem> items, float width, float gap, Line&& line) {
    for (std::size_t first = 0; first < items.size();) {
        const auto outer = [](const BoxItem& it) { return it.lead + it.pref + it.trail; };
        float used = outer(items[first]);
        std::size_t end = first + 1;
        for (; end < items.size(); ++end) {
            const float with = used + gap + outer(items[end]);
            if (with > width + detail::kLayoutSlack) break;
            used = with;
        }
        const std::span<BoxItem> on = items.subspan(first, end - first);
        // A line that only the float error makes too long is not shrunk: a text would wrap.
        const float free = width - used;
        if (std::isfinite(free) && (free > 0.f || free < -detail::kLayoutSlack)) detail::distributeBox(on, free);
        detail::measureRowHeights(on, kInf);
        float height = 0;
        for (const BoxItem& it : on) height = std::max(height, it.crossLead + it.cross + it.crossTrail);
        line(on, height);
        first = end;
    }
}

}  // namespace

WrapRow::WrapRow() { setHitTestVisible(false); }
WrapRow::~WrapRow() = default;

WrapRow& WrapRow::setSpacing(float s) {
    if (s == spacing_) return *this;
    spacing_ = s;
    invalidateLayout();
    return *this;
}

WrapRow& WrapRow::setLineSpacing(float s) {
    if (s == lineSpacing_) return *this;
    lineSpacing_ = s;
    invalidateLayout();
    return *this;
}

WrapRow& WrapRow::setPadding(Insets p) {
    if (p == padding_) return *this;
    padding_ = p;
    invalidateLayout();
    return *this;
}

WrapRow& WrapRow::setMainAlign(MainAlign a) {
    if (a == mainAlign_) return *this;
    mainAlign_ = a;
    invalidateLayout();
    return *this;
}

Size WrapRow::measure(Size available) {
    const Insets pad = cleanInsets(padding_);
    const float width = detail::availInner(available.w, pad.left + pad.right);
    const float gap = clean(spacing_), lineGap = clean(lineSpacing());
    // Taken out of the member while children run, so nothing they call can change it.
    std::vector<BoxItem> items = std::move(items_);
    gather(*this, width, items);
    Size content{};
    bool first = true;
    eachLine(items, width, gap, [&](std::span<const BoxItem> line, float height) {
        float w = gap * static_cast<float>(line.size() - 1);
        // Without the room a stretch took. A child cut down to the width counts as it is, but at a
        // width of 0, which asks for the min-content size, in full.
        for (const BoxItem& it : line) w += it.lead + (width > 0.f ? std::min(it.pref, it.size) : it.pref) + it.trail;
        content.w = std::max(content.w, w);
        content.h += first ? height : lineGap + height;
        first = false;
    });
    items_ = std::move(items);
    return {content.w + pad.left + pad.right, content.h + pad.top + pad.bottom};
}

void WrapRow::arrange(Rect rect) {
    const Rect r = detail::cleanRect(rect);
    Widget::arrange(r);
    // Reflected rather than inset by the exchanged sides, as in BoxLayout.
    const Rect inner = detail::mirrorIf(detail::rtl(*this), r, r.inset(cleanInsets(padding_)));
    const float gap = clean(spacing_), lineGap = clean(lineSpacing());
    std::vector<BoxItem> items = std::move(items_);
    gather(*this, inner.w, items);
    int lines = 0;
    float y = inner.y;
    eachLine(items, inner.w, gap, [&](std::span<BoxItem> line, float height) {
        detail::arrangeBoxItems(*this, line, false, {inner.x, y, inner.w, height}, gap, mainAlign_);
        y += height + lineGap;
        ++lines;
    });
    lineCount_ = lines;
    items_ = std::move(items);
}

}  // namespace wb
