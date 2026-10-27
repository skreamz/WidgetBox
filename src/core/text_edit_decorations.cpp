// TextEdit: decorations (highlights, underlines, squiggles, boxes and strikes in prioritised
// layers), their looks, their mapping through edits, their painting and their tooltips.
#include <algorithm>
#include <cmath>
#include <stdexcept>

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
    const Style st = th.resolve("TextDecoration", cls, 0);
    DecorationLook lk;
    lk.background = st.background;
    lk.foreground = st.foreground;
    lk.border = st.border;
    lk.borderWidth = st.borderWidth;
    lk.radius = st.radius;
    return decoLooks.emplace(cls, lk).first->second;
}

// ---- storage and mapping ----------------------------------------------------------------------

std::size_t TextEdit::Impl::firstDecorationFrom(const DecorationLayer& layer, std::size_t line) {
    const std::size_t from = line > layer.maxLines ? line - layer.maxLines : 0;
    return static_cast<std::size_t>(
        std::partition_point(layer.items.begin(), layer.items.end(),
                             [from](const TextDecoration& d) { return d.range.start.line < from; }) -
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
    for (DecorationLayer& layer : decoLayers) {
        std::vector<TextDecoration>& items = layer.items;
        if (items.empty()) continue;
        const std::size_t lo = firstDecorationFrom(layer, b.start.line);
        bool unsorted = false;
        std::size_t i = lo;
        for (; i < items.size(); ++i) {
            TextRange& r = items[i].range;
            // Without a line-count change nothing after the change's last line moves.
            if (sameLines && r.start.line > b.end.line) break;
            ++stats.decorationsMapped;
            TextPosition s0 = mapStart(r.start);
            const TextPosition e0 = mapEnd(r.end);
            // An empty decoration at an insertion point (or one the change's text replaced) stays
            // before the text.
            if (e0 < s0) s0 = e0;
            r = {s0, e0};
            layer.maxLines = std::max(layer.maxLines, e0.line - s0.line);
            if (i > lo && r.start < items[i - 1].range.start) unsorted = true;
        }
        // Collapsing can put an item before its neighbours (all of them among those just mapped).
        if (unsorted)
            std::stable_sort(items.begin() + static_cast<std::ptrdiff_t>(lo),
                             items.begin() + static_cast<std::ptrdiff_t>(i), startBefore);
    }
}

void TextEdit::Impl::clearAllDecorations() {
    for (DecorationLayer& layer : decoLayers) {
        layer.items.clear();
        layer.maxLines = 0;
    }
}

// ---- painting ---------------------------------------------------------------------------------

void TextEdit::Impl::collectDecorations(std::size_t firstLine, std::size_t lastLine, std::vector<ShownDecoration>& out) {
    out.clear();
    for (const DecorationLayerId id : decoOrder) {
        const DecorationLayer& layer = decoLayers[id];
        for (std::size_t i = firstDecorationFrom(layer, firstLine); i < layer.items.size(); ++i) {
            const TextDecoration& d = layer.items[i];
            if (d.range.start.line > lastLine) break;
            if (d.range.end.line < firstLine) continue;
            out.push_back({&d, &decorationLook(d.cls)});
        }
    }
}

void TextEdit::Impl::paintDecorations(Painter& p, std::span<const ShownDecoration> shownDecos, DecorationKind kind,
                                      std::size_t line, const detail::LineLayout& L, std::uint32_t sub, float y,
                                      std::vector<Rect>& scratch) {
    if (sub >= L.rows) return;
    const float s = p.scale();
    if (!(s > 0)) return;
    for (const ShownDecoration& sd : shownDecos) {
        const TextDecoration& d = *sd.d;
        if (d.kind != kind) continue;
        const TextRange& r = d.range;
        if (line < r.start.line || line > r.end.line) continue;
        const DecorationLook& lk = *sd.look;
        const Color c = kind == DecorationKind::Highlight ? lk.background
                        : kind == DecorationKind::Box     ? lk.border
                                                          : lk.foreground;
        if (c.a == 0) continue;
        std::size_t from = 0, to = 0;
        if (r.empty()) {
            from = to = shownColumn(line, r.start.column);
        } else {
            from = r.start.line == line ? shownColumn(line, r.start.column) : 0;
            to = r.end.line == line ? shownColumn(line, r.end.column) : lineLength(L);
            if (from >= to) continue;  // none of the range's text is on this line
        }
        columnRects(L, sub, from, to, y, scratch);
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
    }
}

// ---- public API -------------------------------------------------------------------------------

DecorationLayerId TextEdit::decorationLayer(std::string_view name, int priority) {
    Impl& d = *impl_;
    auto order = [&d] {
        d.decoOrder.resize(d.decoLayers.size());
        for (std::size_t i = 0; i < d.decoOrder.size(); ++i) d.decoOrder[i] = static_cast<DecorationLayerId>(i);
        std::stable_sort(d.decoOrder.begin(), d.decoOrder.end(), [&d](DecorationLayerId a, DecorationLayerId b) {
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
        return static_cast<DecorationLayerId>(i);
    }
    if (d.decoLayers.size() > 0xFFFF) throw std::length_error("TextEdit::decorationLayer: more than 65536 layers");
    Impl::DecorationLayer& layer = d.decoLayers.emplace_back();
    layer.name.assign(name);
    layer.priority = priority;
    order();
    return static_cast<DecorationLayerId>(d.decoLayers.size() - 1);
}

TextEdit& TextEdit::setDecorations(DecorationLayerId layerId, std::vector<TextDecoration> decorations) {
    Impl& d = *impl_;
    if (layerId >= d.decoLayers.size()) return *this;
    const TextDocument& doc = *d.doc;
    // An end clamped to the document and moved forward to a code-point boundary.
    auto clampUp = [&doc](TextPosition p) {
        if (p.line >= doc.lineCount()) return doc.endPosition();
        const std::size_t len = doc.lineLength(p.line);
        std::size_t col = std::min(p.column, len);
        while (col < len && doc.clamp({p.line, col}).column != col) ++col;
        return TextPosition{p.line, col};
    };
    std::size_t maxLines = 0;
    for (TextDecoration& x : decorations) {
        TextRange& r = x.range;
        if (r.end < r.start) std::swap(r.start, r.end);
        r.start = doc.clamp(r.start);
        r.end = clampUp(r.end);
        maxLines = std::max(maxLines, r.end.line - r.start.line);
    }
    std::stable_sort(decorations.begin(), decorations.end(), startBefore);
    Impl::DecorationLayer& layer = d.decoLayers[layerId];
    layer.items = std::move(decorations);
    layer.maxLines = maxLines;
    invalidatePaint();
    return *this;
}

std::span<const TextDecoration> TextEdit::decorations(DecorationLayerId layerId) const {
    const Impl& d = *impl_;
    if (layerId >= d.decoLayers.size()) return {};
    return d.decoLayers[layerId].items;
}

std::vector<const TextDecoration*> TextEdit::decorationsAt(TextPosition p) const {
    const Impl& d = *impl_;
    std::vector<const TextDecoration*> out;
    for (auto it = d.decoOrder.rbegin(); it != d.decoOrder.rend(); ++it) {
        const Impl::DecorationLayer& layer = d.decoLayers[*it];
        for (std::size_t i = Impl::firstDecorationFrom(layer, p.line); i < layer.items.size(); ++i) {
            const TextRange& r = layer.items[i].range;
            if (p < r.start) break;
            if (p < r.end || (r.empty() && r.start == p)) out.push_back(&layer.items[i]);
        }
    }
    return out;
}

std::optional<TooltipSpot> TextEdit::tooltipAt(Vec2 w) const {
    Impl& d = *impl_;
    if (!d.anyDecorations()) return std::nullopt;
    d.syncKey();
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
    const std::size_t nearest = Impl::stopAtX(L, sub32, w.x - o.x);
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
