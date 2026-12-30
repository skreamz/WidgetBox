// TextEdit: decorations (highlights, underlines, squiggles, boxes and strikes in prioritised
// layers), their looks, their mapping through edits, their painting and their tooltips.
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "text_edit_detail.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

bool startBefore(const TextDecoration& a, const TextDecoration& b) { return a.range.start < b.range.start; }

}  // namespace

// ---- looks ------------------------------------------------------------------------------------

const TextEdit::Impl::DecorationLook& TextEdit::Impl::decorationLook(const std::string& cls) {
    const Theme& th = self.theme();
    if (decoTheme != &th || decoGeneration != th.generation()) {
        decoLooks.clear();
        decoTheme = &th;
        decoGeneration = th.generation();
    }
    if (const auto it = decoLooks.find(cls); it != decoLooks.end()) return it->second;
    const Style st = th.resolve("TextDecoration", cls, {});
    DecorationLook lk;
    lk.background = st.background;
    lk.foreground = st.foreground;
    lk.border = st.border;
    lk.borderWidth = st.borderWidth;
    lk.radius = st.radius;
    return decoLooks.emplace(cls, lk).first->second;
}

// ---- storage and mapping ----------------------------------------------------------------------

std::size_t TextEdit::Impl::firstStartingAt(const DecorationLayer& layer, std::size_t line) {
    return static_cast<std::size_t>(
        std::partition_point(layer.items.begin(), layer.items.end(),
                             [line](const TextDecoration& d) { return d.range.start.line < line; }) -
        layer.items.begin());
}

bool TextEdit::Impl::anyDecorations() const {
    return std::any_of(decoLayers.begin(), decoLayers.end(), [](const DecorationLayer& l) { return !l.items.empty(); });
}

void TextEdit::Impl::mapDecorations(const TextChange& c) {
    const TextRange& b = c.before;
    const bool sameLines = c.after.end.line - c.after.start.line == b.end.line - b.start.line;
    // A position at or after the change's end, moved with the text.
    auto shift = [&](TextPosition p) -> TextPosition {
        if (p.line == b.end.line) return {c.after.end.line, c.after.end.column + (p.column - b.end.column)};
        return {p.line - b.end.line + c.after.end.line, p.column};
    };
    // A start: an insertion at it moves it; inside a removed range it goes to the change's end
    // (the inserted text is not part of it).
    auto mapStart = [&](TextPosition p) {
        if (p < b.start) return p;
        if (p >= b.end) return shift(p);
        return c.after.end;
    };
    // An end: an insertion at it leaves it; inside a removed range it goes to the change's start.
    auto mapEnd = [&](TextPosition p) {
        if (p <= b.start) return p;
        if (p >= b.end) return shift(p);
        return c.after.start;
    };
    auto mapOne = [&](TextRange& r) {
        ++stats.decorationsMapped;
        TextPosition s0 = mapStart(r.start);
        const TextPosition e0 = mapEnd(r.end);
        // An empty decoration at an insertion point (or one the change's text replaced) stays
        // before the text.
        if (e0 < s0) s0 = e0;
        r = {s0, e0};
    };
    auto spans = [](const TextDecoration& d) { return d.range.end.line != d.range.start.line; };
    for (DecorationLayer& layer : decoLayers) {
        std::vector<TextDecoration>& items = layer.items;
        if (items.empty()) continue;
        const std::size_t lo = firstStartingAt(layer, b.start.line);
        // The multi-line items starting before the change's line may reach into it; their starts
        // do not move, so they keep their places.
        std::size_t m = 0;
        for (; m < layer.multi.size() && layer.multi[m] < lo; ++m) mapOne(items[layer.multi[m]].range);
        // Then the items from the change's line on (without a line-count change, only up to the
        // first one starting after its last line).
        bool unsorted = false;
        std::size_t i = lo;
        for (; i < items.size(); ++i) {
            TextRange& r = items[i].range;
            if (sameLines && r.start.line > b.end.line) break;
            mapOne(r);
            if (i > lo && r.start < items[i - 1].range.start) unsorted = true;
        }
        // Collapsing can put an item before its neighbours (all of them among those just mapped).
        if (unsorted)
            std::stable_sort(items.begin() + static_cast<std::ptrdiff_t>(lo),
                             items.begin() + static_cast<std::ptrdiff_t>(i), startBefore);
        // The multi-line indices again: the earlier ones that still span lines, the mapped
        // window's, and the later ones (unchanged).
        std::vector<std::size_t> next;
        next.reserve(layer.multi.size() + 1);
        for (std::size_t k = 0; k < m; ++k)
            if (spans(items[layer.multi[k]])) next.push_back(layer.multi[k]);
        for (std::size_t j = lo; j < i; ++j)
            if (spans(items[j])) next.push_back(j);
        for (std::size_t k = m; k < layer.multi.size(); ++k)
            if (layer.multi[k] >= i) next.push_back(layer.multi[k]);
        layer.multi = std::move(next);
    }
}

void TextEdit::Impl::clearAllDecorations() {
    for (DecorationLayer& layer : decoLayers) {
        layer.items.clear();
        layer.multi.clear();
    }
}

// ---- painting ---------------------------------------------------------------------------------

void TextEdit::Impl::collectDecorations(std::size_t firstLine, std::size_t lastLine, std::vector<ShownLayer>& out) {
    out.clear();
    for (const std::uint16_t index : decoOrder) {
        const DecorationLayer& layer = decoLayers[index];
        if (layer.items.empty()) continue;
        ShownLayer& sl = out.emplace_back();
        const std::size_t lo = firstStartingAt(layer, firstLine);
        for (std::size_t k = 0; k < layer.multi.size() && layer.multi[k] < lo; ++k) {
            const TextDecoration& d = layer.items[layer.multi[k]];
            if (d.range.end.line >= firstLine) sl.multi.push_back({&d, &decorationLook(d.cls)});
        }
        for (std::size_t i = lo; i < layer.items.size(); ++i) {
            const TextDecoration& d = layer.items[i];
            if (d.range.start.line > lastLine) break;
            if (d.range.end.line != d.range.start.line) {
                sl.multi.push_back({&d, &decorationLook(d.cls)});
                continue;
            }
            sl.single.push_back({&d, &decorationLook(d.cls)});
            sl.maxLength = std::max(sl.maxLength, d.range.end.column - d.range.start.column);
        }
    }
}

void TextEdit::Impl::paintDecorations(Painter& p, std::span<const ShownLayer> shownLayers, DecorationKind kind,
                                      std::size_t line, const detail::LineLayout& L, std::uint32_t sub, float y,
                                      std::span<const std::pair<std::size_t, std::size_t>> cols,
                                      std::vector<Rect>& scratch) {
    if (sub >= L.rows) return;
    const float s = p.scale();
    if (!(s > 0)) return;
    // Multi-line Highlight, Box and Underline cover the line breaks they continue past, as the
    // selection does.
    const bool breaks =
        kind == DecorationKind::Highlight || kind == DecorationKind::Box || kind == DecorationKind::Underline;
    auto paintOne = [&](const ShownDecoration& sd) {
        const TextDecoration& d = *sd.d;
        if (d.kind != kind) return;
        const TextRange& r = d.range;
        if (line < r.start.line || line > r.end.line) return;
        const DecorationLook& lk = *sd.look;
        const Color c = kind == DecorationKind::Highlight ? lk.background
                        : kind == DecorationKind::Box     ? lk.border
                                                          : lk.foreground;
        if (c.a == 0) return;
        std::size_t from = 0, to = 0;
        const bool lineBreak = breaks && r.end.line > line;
        if (r.empty()) {
            from = to = shownColumn(line, r.start.column);
        } else {
            from = r.start.line == line ? shownColumn(line, r.start.column) : 0;
            to = r.end.line == line ? shownColumn(line, r.end.column) : lineLength(L);
            if (from >= to && !lineBreak) return;  // none of the range's text is on this line
        }
        // Only those meeting the row's columns in view (the line break and an empty range's
        // cluster sit at their ends).
        const auto meets =
            std::partition_point(cols.begin(), cols.end(), [&](const auto& range) { return range.second < from; });
        if (meets == cols.end() || to < meets->first) return;
        ++stats.decorationsPainted;
        columnRects(L, sub, from, to, y, scratch, lineBreak);
        for (const Rect& b : scratch) {
            switch (kind) {
                case DecorationKind::Highlight:
                    p.fillRect(b, c);
                    break;
                case DecorationKind::Underline:
                case DecorationKind::Strike: {
                    // 1 unit (at least 1 px), snapped to physical pixels like the preedit's underline.
                    const float h = std::max(1.f, std::round(s));
                    const float yy = kind == DecorationKind::Underline ? std::round((b.y + b.h) * s) - h
                                                                       : std::round((b.y + b.h * 0.5f) * s - h * 0.5f);
                    p.fillRect({b.x, yy / s, b.w, h / s}, c);
                    break;
                }
                case DecorationKind::Squiggle: {
                    // A zigzag of period 4 and amplitude 1.5 along the row's bottom (its lower peaks
                    // half the stroke above it), stroked 1 unit wide.
                    constexpr float kHalf = 2, kAmplitude = 1.5f;
                    const float low = b.y + b.h - 0.5f, high = low - 2 * kAmplitude;
                    if (L.mixed()) {
                        // Only what is in view, with its peaks at fixed places on the row, or they would jump as
                        // it scrolls. Counted from the peak before the box, in doubles: far along a long row a
                        // float no longer counts in ones.
                        const Rect view = textBox();
                        const float left = std::max(b.x, view.x - 2 * kHalf);
                        const float right = std::min(b.x + b.w, view.x + view.w + 2 * kHalf);
                        if (!(left < right)) break;
                        const double along = double{left} - double{rowX(L, sub)};
                        const double first = std::floor(along / kHalf), lead = along / kHalf - first;
                        const bool even = std::fmod(first, 2.0) == 0;
                        const auto peak = [&](std::size_t k) { return (k % 2 == 0) == even ? low : high; };
                        const auto between = [&](std::size_t k, double part) {  // from peak k towards the next
                            return peak(k) + (peak(k + 1) - peak(k)) * static_cast<float>(part);
                        };
                        // The box's end, in peaks from the first, and the last peak before it.
                        const double run = lead + (double{right} - double{left}) / kHalf;
                        const auto last = static_cast<std::size_t>(std::max(0.0, std::ceil(run) - 1));
                        std::vector<Vec2> pts;
                        pts.reserve(last + 2);
                        pts.push_back({left, between(0, lead)});
                        for (std::size_t k = 1; k <= last; ++k)
                            pts.push_back({static_cast<float>(left + (static_cast<double>(k) - lead) * kHalf), peak(k)});
                        pts.push_back({right, between(last, run - static_cast<double>(last))});
                        p.strokePolyline(pts, 1, c);
                        break;
                    }
                    const auto n = static_cast<std::size_t>(std::floor(b.w / kHalf));
                    std::vector<Vec2> pts;
                    pts.reserve(n + 2);
                    for (std::size_t k = 0; k <= n; ++k)
                        pts.push_back({b.x + static_cast<float>(k) * kHalf, k % 2 == 0 ? low : high});
                    const float rest = b.w - static_cast<float>(n) * kHalf;
                    if (rest > 1e-3f) {
                        const float y0 = n % 2 == 0 ? low : high, y1 = n % 2 == 0 ? high : low;
                        pts.push_back({b.x + b.w, y0 + (y1 - y0) * (rest / kHalf)});
                    }
                    p.strokePolyline(pts, 1, c);
                    break;
                }
                case DecorationKind::Box:
                    p.strokeRoundedRect(b, lk.radius, std::max(lk.borderWidth, 1.f), c);
                    break;
            }
        }
    };
    for (const ShownLayer& sl : shownLayers) {
        for (const ShownDecoration& sd : sl.multi) paintOne(sd);
        // The single-line ones on this line that can reach the columns in view: starting at most
        // the longest one's length before them, and not after them. (The composing line's
        // columns move: its view is every column, so all of its own.)
        const bool composed = composeOn(line);
        auto next = sl.single.begin();  // the first not yet looked at: one may meet several ranges in view
        for (const auto& [first, last] : cols) {
            const std::size_t c0 = first > sl.maxLength ? first - sl.maxLength : 0;
            auto it = std::partition_point(next, sl.single.end(), [&](const ShownDecoration& sd) {
                return sd.d->range.start < TextPosition{line, c0};
            });
            for (; it != sl.single.end() && it->d->range.start.line == line; ++it) {
                if (!composed && it->d->range.start.column > last) break;
                paintOne(*it);
            }
            next = it;
        }
    }
}

// ---- public API -------------------------------------------------------------------------------

namespace {
// Layer ids are the index plus one, so Invalid (0) names no layer (it maps to SIZE_MAX).
std::size_t decorationLayerIndex(DecorationLayerId id) { return static_cast<std::size_t>(std::to_underlying(id)) - 1; }
DecorationLayerId decorationLayerIdAt(std::size_t index) { return static_cast<DecorationLayerId>(index + 1); }
}  // namespace

DecorationLayerId TextEdit::decorationLayer(std::string_view name, int priority) {
    Impl& d = *impl_;
    auto order = [&d] {
        d.decoOrder.resize(d.decoLayers.size());
        for (std::size_t i = 0; i < d.decoOrder.size(); ++i) d.decoOrder[i] = static_cast<std::uint16_t>(i);
        std::stable_sort(d.decoOrder.begin(), d.decoOrder.end(), [&d](std::uint16_t a, std::uint16_t b) {
            return d.decoLayers[a].priority < d.decoLayers[b].priority;
        });
    };
    for (std::size_t i = 0; i < d.decoLayers.size(); ++i) {
        Impl::DecorationLayer& layer = d.decoLayers[i];
        if (layer.name != name) continue;
        if (layer.priority != priority) {
            layer.priority = priority;
            order();
            invalidatePaint();
        }
        return decorationLayerIdAt(i);
    }
    if (d.decoLayers.size() >= 0xFFFF) throw std::length_error("TextEdit::decorationLayer: more than 65535 layers");
    Impl::DecorationLayer& layer = d.decoLayers.emplace_back();
    layer.name.assign(name);
    layer.priority = priority;
    order();
    return decorationLayerIdAt(d.decoLayers.size() - 1);
}

TextEdit& TextEdit::setDecorations(DecorationLayerId layerId, std::vector<TextDecoration> decorations) {
    Impl& d = *impl_;
    const std::size_t index = decorationLayerIndex(layerId);
    if (index >= d.decoLayers.size()) return *this;
    const TextDocument& doc = *d.doc;
    // An end clamped to the document and moved forward to a code-point boundary.
    auto clampUp = [&doc](TextPosition p) {
        if (p.line >= doc.lineCount()) return doc.endPosition();
        const std::size_t len = doc.lineLength(p.line);
        std::size_t col = std::min(p.column, len);
        while (col < len && doc.clamp({p.line, col}).column != col) ++col;
        return TextPosition{p.line, col};
    };
    for (TextDecoration& x : decorations) {
        TextRange& r = x.range;
        if (r.end < r.start) std::swap(r.start, r.end);
        r.start = doc.clamp(r.start);
        r.end = clampUp(r.end);
    }
    std::stable_sort(decorations.begin(), decorations.end(), startBefore);
    Impl::DecorationLayer& layer = d.decoLayers[index];
    layer.items = std::move(decorations);
    layer.multi.clear();
    for (std::size_t i = 0; i < layer.items.size(); ++i)
        if (layer.items[i].range.end.line != layer.items[i].range.start.line) layer.multi.push_back(i);
    // A decoration tooltip shown for this editor may no longer be true.
    tooltipSpotsChanged();
    invalidatePaint();
    return *this;
}

std::span<const TextDecoration> TextEdit::decorations(DecorationLayerId layerId) const {
    const Impl& d = *impl_;
    const std::size_t index = decorationLayerIndex(layerId);
    if (index >= d.decoLayers.size()) return {};
    return d.decoLayers[index].items;
}

std::vector<const TextDecoration*> TextEdit::decorationsAt(TextPosition p) const {
    const Impl& d = *impl_;
    std::vector<const TextDecoration*> out;
    for (auto it = d.decoOrder.rbegin(); it != d.decoOrder.rend(); ++it) {
        const Impl::DecorationLayer& layer = d.decoLayers[*it];
        auto at = [&p](const TextRange& r) { return r.start <= p && (p < r.end || (r.empty() && r.start == p)); };
        const std::size_t lo = Impl::firstStartingAt(layer, p.line);
        for (std::size_t k = 0; k < layer.multi.size() && layer.multi[k] < lo; ++k)
            if (at(layer.items[layer.multi[k]].range)) out.push_back(&layer.items[layer.multi[k]]);
        for (std::size_t i = lo; i < layer.items.size(); ++i) {
            const TextRange& r = layer.items[i].range;
            if (p < r.start) break;
            if (at(r)) out.push_back(&layer.items[i]);
        }
    }
    return out;
}

std::optional<TooltipSpot> TextEdit::tooltipAt(Vec2 w) const {
    Impl& d = *impl_;
    if (!d.anyDecorations() && !d.anyMarkers()) return std::nullopt;
    d.syncKey();
    // Over the gutter: a marker's tooltip, or none.
    if (d.gutterBox().contains(w)) return d.gutterTooltipAt(w);
    if (!d.anyDecorations()) return std::nullopt;
    if (d.layouts.empty() || d.layouts.size() != d.doc->lineCount() || d.rows.totalRows() == 0) return std::nullopt;
    const Rect box = d.textBox();
    if (!box.contains(w)) return std::nullopt;
    // Not through the find bar over the text.
    if (const TextFindBar* bar = d.find.bar; bar && bar->visible() && bar->bounds().contains(w)) return std::nullopt;
    const Vec2 o = d.origin();
    const float lh = d.lineHeight();
    if (!(lh > 0)) return std::nullopt;
    const double rowF = std::floor((static_cast<double>(w.y) - o.y) / lh);
    if (!(rowF >= 0) || rowF >= static_cast<double>(d.rows.totalRows())) return std::nullopt;
    const auto row = static_cast<std::size_t>(rowF);
    const auto [line, sub] = d.rows.lineAtRow(row);
    // The composing line's columns move: no decoration tooltips there.
    if (d.composeOn(line)) return std::nullopt;
    const detail::LineLayout& L = d.layout(line);
    if (sub >= L.rows) return std::nullopt;
    const auto sub32 = static_cast<std::uint32_t>(sub);
    const float y = o.y + static_cast<float>(static_cast<double>(row) * lh);
    // The cluster under the point: the nearest stop's, or the one before it (or the line's end).
    std::vector<Rect> rects;
    const float at = w.x - d.rowX(L, sub32);
    // Beside a row that stands at the right is its line's end.
    const bool beside = d.self.fromRight() && at < 0;
    const std::size_t nearest = L.mixed() ? Impl::clusterAtX(L, sub32, at).value_or(Impl::lineLength(L))
                                : beside  ? Impl::lineLength(L)
                                          : Impl::stopAtX(L, sub32, at);
    std::optional<std::size_t> hit;
    Rect anchor;
    for (const std::optional<std::size_t> col : {std::optional<std::size_t>(nearest), Impl::prevStop(L, nearest)}) {
        if (!col || hit) continue;
        d.columnRects(L, sub32, *col, *col, y, rects);
        for (const Rect& r : rects)
            if (w.x >= r.x && w.x < r.x + r.w) {
                hit = col;
                anchor = r;
            }
    }
    if (!hit) return std::nullopt;
    std::string text;
    for (const TextDecoration* x : decorationsAt({line, *hit})) {
        if (x->tooltip.empty()) continue;
        if (!text.empty()) text += '\n';
        text += x->tooltip;
    }
    if (text.empty()) return std::nullopt;
    return TooltipSpot{std::move(text), anchor.intersect(box)};
}

}  // namespace wb
