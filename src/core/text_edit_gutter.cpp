// TextEdit: the gutter (line numbers and the host's marker columns), its markers' mapping through
// edits, its painting, presses and tooltips.
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <utility>

#include "icon_paint.hpp"
#include "skin_paint.hpp"
#include "text_edit_detail.hpp"
#include "widget_text.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/text_cache.hpp"

namespace wb {

namespace {

constexpr std::string_view kLineNumbersId = "line-numbers", kFoldingId = "folding";
// styleParts() indices.
constexpr std::size_t kGutterPart = 6, kLineNumberPart = 7, kLineNumberCurrentPart = 8, kFoldMarkerPart = 9;

// A chevron centred in `r`: pointing to the layout's end while folded, down otherwise, in s.foreground; or
// part "fold-marker"'s mark (style s) over the square around it (2a either way round).
void paintChevron(Painter& p, const Widget& w, Rect r, bool toEnd, const Style& s) {
    const float cx = r.x + r.w * 0.5f, cy = r.y + r.h * 0.5f, a = std::min(r.w, r.h) * 0.25f;
    const Color c = s.foreground;
    constexpr auto slot = static_cast<detail::PartSlot>(kFoldMarkerPart + 1);
    const auto shape = [&] {
        if (toEnd) {
            const Vec2 pts[] = {{cx - a * 0.5f, cy - a}, {cx + a * 0.5f, cy}, {cx - a * 0.5f, cy + a}};
            p.strokePolyline(pts, 1.5f, c);
        } else {
            const Vec2 pts[] = {{cx - a, cy - a * 0.5f}, {cx, cy + a * 0.5f}, {cx + a, cy - a * 0.5f}};
            p.strokePolyline(pts, 1.5f, c);
        }
    };
    const Rect box{cx - a, cy - a, 2 * a, 2 * a};
    if (toEnd) detail::paintEndArrow(p, w, slot, box, s, shape);
    else detail::paintMark(p, w, slot, box, s, shape);
}

// Whether a marker entry is on a line before `line` (for partition_point).
template <class E>
bool lineBefore(const E& e, std::size_t line) {
    return e.line < line;
}

}  // namespace

// ---- geometry ---------------------------------------------------------------------------------

float TextEdit::Impl::digitWidth() const {
    Context* ctx = self.context();
    const float size = self.style().fontSize;
    if (!ctx) return 0.6f * size;
    FontProvider& fonts = ctx->fonts();
    const FontKey font = detail::fontKeyOf(self);
    const std::string_view family = font.family;
    const float sc = scale();
    if (digitAdvance < 0 || digitProvider != &fonts || digitFonts != fonts.fontsGeneration() ||
        digitFamily != family || digitWeight != font.weight || digitItalic != font.italic || digitSize != size ||
        digitScale != sc) {
        const float w = ctx->textCache().measure(fonts, "0", font, size, sc, {}).w;
        digitAdvance = std::isfinite(w) && w > 0 ? w : 0.f;
        digitProvider = &fonts;
        digitFonts = fonts.fontsGeneration();
        digitFamily.assign(family);
        digitWeight = font.weight;
        digitItalic = font.italic;
        digitSize = size;
        digitScale = sc;
    }
    return digitAdvance;
}

float TextEdit::Impl::lineNumbersWidth() const {
    if (!lineNumbers) return 0;
    std::size_t digits = 1;
    for (std::size_t n = doc->lineCount(); n >= 10; n /= 10) ++digits;
    const Insets pad = self.partStyle(kGutterPart).padding;
    return pad.left + static_cast<float>(std::max<std::size_t>(digits, 2)) * digitWidth() + pad.right;
}

float TextEdit::Impl::gutterWidth() const {
    float w = lineNumbersWidth();
    for (const Gutter& g : gutters) w += g.width;
    if (foldMarkers && !folds.empty()) w += foldColumnWidth();
    return w;
}

std::vector<TextEdit::Impl::GutterColumn> TextEdit::Impl::gutterColumns() const {
    // The built-in columns first (so they come first among equal orders), then the marker
    // columns in the order added; sorted stably by order.
    struct Item {
        int order;
        GutterColumn col;
    };
    std::vector<Item> items;
    items.reserve(gutters.size() + 2);
    if (lineNumbers) items.push_back({0, {GutterColumn::kLineNumbers, 0, lineNumbersWidth()}});
    if (foldMarkers && !folds.empty()) items.push_back({100, {GutterColumn::kFolding, 0, foldColumnWidth()}});
    for (std::size_t i = 0; i < gutters.size(); ++i) items.push_back({gutters[i].order, {i, 0, gutters[i].width}});
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.order < b.order; });
    std::vector<GutterColumn> out;
    out.reserve(items.size());
    float x = 0;
    for (Item& it : items) {
        it.col.x = x;
        x += it.col.width;
        out.push_back(it.col);
    }
    return out;
}

Rect TextEdit::Impl::gutterBox() const {
    const Rect box = textBox();
    const float w = gutterWidth();
    return {self.fromRight() ? box.x + box.w : box.x - w, box.y, w, box.h};
}

Rect TextEdit::Impl::columnBox(const GutterColumn& c, Rect gb) const {
    return detail::mirrorIf(self.fromRight(), gb, {gb.x + c.x, gb.y, c.width, gb.h});
}

std::string TextEdit::Impl::columnId(const GutterColumn& c) const {
    if (c.gutter == GutterColumn::kLineNumbers) return std::string(kLineNumbersId);
    if (c.gutter == GutterColumn::kFolding) return std::string(kFoldingId);
    return gutters[c.gutter].id;
}

std::optional<TextEdit::Impl::GutterHit> TextEdit::Impl::gutterAt(Vec2 w) const {
    const Rect gb = gutterBox();
    if (!(gb.w > 0) || !(w.x >= gb.x && w.x < gb.x + gb.w && w.y >= gb.y && w.y < gb.y + gb.h)) return std::nullopt;
    if (rows.totalRows() == 0) return std::nullopt;
    const float lh = lineHeight();
    if (!(lh > 0)) return std::nullopt;
    const Vec2 o = origin();
    const double rowF = std::floor((static_cast<double>(w.y) - o.y) / lh);
    if (!(rowF >= 0) || rowF >= static_cast<double>(rows.totalRows())) return std::nullopt;
    const std::size_t line = rows.lineAtRow(static_cast<std::size_t>(rowF)).first;
    const std::vector<GutterColumn> cols = gutterColumns();
    for (std::size_t i = 0; i < cols.size(); ++i) {
        const GutterColumn& c = cols[i];
        const Rect at = columnBox(c, gb);
        if (!(w.x >= at.x && w.x < at.x + at.w)) continue;
        const auto top = static_cast<float>(static_cast<double>(rows.firstRow(line)) * lh);
        return GutterHit{i, line, {at.x, o.y + top, c.width, lh}};
    }
    return std::nullopt;
}

// ---- markers ----------------------------------------------------------------------------------

TextEdit::Impl::Gutter* TextEdit::Impl::findGutter(std::string_view id) {
    const auto it = std::find_if(gutters.begin(), gutters.end(), [id](const Gutter& g) { return g.id == id; });
    return it == gutters.end() ? nullptr : &*it;
}

const TextEdit::Impl::Gutter* TextEdit::Impl::findGutter(std::string_view id) const {
    const auto it = std::find_if(gutters.begin(), gutters.end(), [id](const Gutter& g) { return g.id == id; });
    return it == gutters.end() ? nullptr : &*it;
}

bool TextEdit::Impl::anyMarkers() const {
    return std::any_of(gutters.begin(), gutters.end(), [](const Gutter& g) { return !g.markers.empty(); });
}

Color TextEdit::Impl::markerColor(const std::string& cls) {
    const Theme& th = self.theme();
    if (markerTheme != &th || markerGeneration != th.generation()) {
        markerLooks.clear();
        markerTheme = &th;
        markerGeneration = th.generation();
    }
    if (const auto it = markerLooks.find(cls); it != markerLooks.end()) return it->second;
    return markerLooks.emplace(cls, th.resolve("GutterMarker", cls, {}).foreground).first->second;
}

void TextEdit::Impl::mapMarkers(const TextChange& c) {
    const std::size_t first = c.before.start.line, last = c.before.end.line;
    const auto delta = static_cast<std::ptrdiff_t>(c.after.end.line) - static_cast<std::ptrdiff_t>(last);
    // Line breaks inserted at a line's start (Enter there) move the whole line down: its marker
    // goes with it, as an IDE's breakpoint does.
    const bool splitAtStart = c.before.empty() && c.before.start.column == 0 && delta > 0;
    for (Gutter& g : gutters) {
        std::vector<GutterEntry>& v = g.markers;
        if (v.empty()) continue;
        // The change's first line keeps its marker (unless split at its start); those of its other
        // (removed) lines go, except that the last line's (whose tail joins the first line) takes
        // the first line's place when it has none (Enter then Backspace at a line's start).
        const auto lo = static_cast<std::size_t>(
            std::partition_point(v.begin(), v.end(), [first, splitAtStart](const GutterEntry& e) {
                return splitAtStart ? e.line < first : e.line <= first;
            }) -
            v.begin());
        std::size_t hi = lo;
        // (A split at a line's start removes nothing: its own marker moves below.)
        for (; !splitAtStart && hi < v.size() && v[hi].line <= last; ++hi) ++stats.markersMapped;
        std::size_t from = lo;
        const bool firstMarked = lo > 0 && v[lo - 1].line == first;
        if (!splitAtStart && !firstMarked && last > first && hi > lo && v[hi - 1].line == last) {
            v[hi - 1].line = first;
            // It becomes the range's first (never swapped with itself); the rest are erased.
            if (hi - 1 != lo) std::swap(v[lo], v[hi - 1]);
            from = lo + 1;
        }
        v.erase(v.begin() + static_cast<std::ptrdiff_t>(from), v.begin() + static_cast<std::ptrdiff_t>(hi));
        const auto at = v.begin() + static_cast<std::ptrdiff_t>(from);
        // Later markers move with their lines (only when the line count changed).
        if (delta == 0) continue;
        for (auto it = at; it != v.end(); ++it) {
            ++stats.markersMapped;
            it->line = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(it->line) + delta);
        }
    }
}

void TextEdit::Impl::clearAllMarkers() {
    for (Gutter& g : gutters) g.markers.clear();
}

// ---- pointer ----------------------------------------------------------------------------------

void TextEdit::Impl::pressGutter(const GutterHit& hit, const PointerEvent& p) {
    const GutterColumn col = gutterColumns()[hit.column];
    if (col.gutter == GutterColumn::kLineNumbers && p.button == 0) {
        // The line with its line break, extended by lines as after a triple click (Shift: from the
        // primary selection's anchor).
        dragBase.clear();
        dragBaseTrailing.clear();
        dragColumn = false;
        dragUnit = 2;
        if (p.mods.shift) dragOrigin = {sels[primary].anchor, sels[primary].anchor};
        else dragOrigin = lineAt(hit.line);
        dragTo({hit.line, 0}, detail::kBefore, {hit.line, 0});
        reveal.reset();
        dragging = true;
        dragType = p.type;
        dragId = p.pointerId;
        dragPos = p.pos;
    }
    // A primary press on a fold arrow toggles its region.
    if (col.gutter == GutterColumn::kFolding && p.button == 0 && self.toggleFold(hit.line)) foldsInput = true;
    gutterPress = GutterPress{columnId(col), hit.line, p};
}

std::optional<TooltipSpot> TextEdit::Impl::gutterTooltipAt(Vec2 w) const {
    if (!anyMarkers()) return std::nullopt;
    const std::optional<GutterHit> hit = gutterAt(w);
    if (!hit || !hit->cell.contains(w)) return std::nullopt;
    const GutterColumn col = gutterColumns()[hit->column];
    if (col.gutter == GutterColumn::kLineNumbers || col.gutter == GutterColumn::kFolding) return std::nullopt;
    const std::vector<GutterEntry>& v = gutters[col.gutter].markers;
    const auto it = std::partition_point(v.begin(), v.end(), [&](const GutterEntry& e) { return lineBefore(e, hit->line); });
    if (it == v.end() || it->line != hit->line || it->marker.tooltip.empty()) return std::nullopt;
    return TooltipSpot{it->marker.tooltip, hit->cell.intersect(gutterBox())};
}

// ---- painting ---------------------------------------------------------------------------------

void TextEdit::Impl::paintGutter(Painter& p, std::size_t first, std::size_t last) {
    Context* ctx = self.context();
    const Rect gb = gutterBox();
    if (!ctx || !(gb.w > 0) || !(gb.h > 0)) return;
    const float lh = lineHeight();
    const Vec2 o = origin();
    p.pushClip(gb);
    {
        // Part "gutter"'s box (slot 7): its skin or background.
        const Style& gs = self.partStyle(kGutterPart);
        constexpr auto slot = static_cast<detail::PartSlot>(kGutterPart + 1);
        detail::PartEffects fx(p, self, slot, gb, gs);
        detail::paintSkinOrFill(p, self, slot, gb, gs, 0);
    }
    if (first >= last) {
        p.popClip();
        return;
    }
    const std::size_t firstLine = rows.lineAtRow(first).first, lastLine = rows.lineAtRow(last - 1).first;
    // A line's first row in view: its top (nullopt when its first row is not in [first, last)).
    auto lineTop = [&](std::size_t line) -> std::optional<float> {
        if (rows.rows(line) == 0) return std::nullopt;
        const std::size_t row = rows.firstRow(line);
        if (row < first || row >= last) return std::nullopt;
        return o.y + static_cast<float>(static_cast<double>(row) * lh);
    };
    TextCache& cache = ctx->textCache();
    FontProvider& fonts = ctx->fonts();
    for (const GutterColumn& col : gutterColumns()) {
        const Rect at = columnBox(col, gb);
        const float x = at.x;
        if (col.gutter == GutterColumn::kLineNumbers) {
            const Color plain = self.partStyle(kLineNumberPart).foreground;
            const Color current = self.partStyle(kLineNumberCurrentPart).foreground;
            // The numbers end at the text's side.
            const float inner = x + col.width - self.partStyle(kGutterPart).padding.right;
            // The lines in view holding a caret (sels is sorted and never overlaps).
            std::vector<std::size_t> carets;
            auto it = std::partition_point(sels.begin(), sels.end(),
                                           [&](const TextSelection& s) { return s.range().end.line < firstLine; });
            for (; it != sels.end() && it->range().start.line <= lastLine; ++it) carets.push_back(it->caret.line);
            std::string num;
            for (std::size_t line = firstLine; line <= lastLine; ++line) {
                const std::optional<float> y = lineTop(line);
                if (!y) continue;
                const Color c = std::find(carets.begin(), carets.end(), line) != carets.end() ? current : plain;
                if (c.a == 0) continue;
                num = std::to_string(line + 1);
                const auto run = cache.shape(fonts, num, keyFont(), keySize, keyScale, pitchOptions());
                const Rect number{inner - run->size.w, *y, run->size.w, lh};
                p.glyphRun(*run, {detail::mirrorIf(self.fromRight(), at, number).x, *y}, c);
            }
            continue;
        }
        if (col.gutter == GutterColumn::kFolding) {
            // An arrow on each region's start line: down while unfolded, to the layout's end while folded.
            const Style& fm = self.partStyle(kFoldMarkerPart);
            if (fm.foreground.a == 0 && !fm.mark && !fm.markFrom) continue;
            for (std::size_t i = foldsFrom(firstLine); i < folds.size() && folds[i].startLine <= lastLine; ++i)
                if (const std::optional<float> y = lineTop(folds[i].startLine))
                    paintChevron(p, self, {x, *y, col.width, lh}, folded[i] != 0, fm);
            continue;
        }
        if (!(col.width > 0)) continue;
        const std::vector<GutterEntry>& v = gutters[col.gutter].markers;
        auto it = std::partition_point(v.begin(), v.end(), [&](const GutterEntry& e) { return lineBefore(e, firstLine); });
        for (; it != v.end() && it->line <= lastLine; ++it) {
            const std::optional<float> y = lineTop(it->line);
            if (!y) continue;
            const GutterMarker& m = it->marker;
            const Rect cell{x, *y, col.width, lh};
            const Color fg = markerColor(m.cls);
            if (m.icon && m.icon->texture != TextureId::Invalid) {
                const Icon& icon = *m.icon;
                if (!(icon.size.w > 0) || !(icon.size.h > 0)) continue;
                // At its own size, scaled down to fit the cell.
                const float k = std::min({1.f, cell.w / icon.size.w, cell.h / icon.size.h});
                const float w = icon.size.w * k, h = icon.size.h * k;
                const Color tint = icon.monochrome ? fg : Color{255, 255, 255, 255};
                if (tint.a > 0)
                    detail::paintIcon(p, self, icon, {cell.x + (cell.w - w) / 2, cell.y + (cell.h - h) / 2, w, h}, fg);
            } else if (fg.a == 0) {
                continue;
            } else if (!m.text.empty()) {
                const auto run = cache.shape(fonts, m.text, keyFont(), keySize, keyScale, pitchOptions());
                p.glyphRun(*run, {cell.x + (cell.w - run->size.w) / 2, cell.y}, fg);
            } else {
                const float d = 0.6f * std::min(cell.w, cell.h);
                if (d > 0) p.fillRoundedRect({cell.x + (cell.w - d) / 2, cell.y + (cell.h - d) / 2, d, d}, d / 2, fg);
            }
        }
    }
    p.popClip();
}

// ---- public API -------------------------------------------------------------------------------

TextEdit& TextEdit::setLineNumbers(bool on) {
    Impl& d = *impl_;
    if (d.lineNumbers == on) return *this;
    d.lineNumbers = on;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

bool TextEdit::lineNumbers() const { return impl_->lineNumbers; }

TextEdit& TextEdit::addGutter(std::string id, float width, int order) {
    Impl& d = *impl_;
    if (id == kLineNumbersId || id == kFoldingId || d.findGutter(id))
        throw std::invalid_argument("TextEdit::addGutter: the id is taken");
    Impl::Gutter& g = d.gutters.emplace_back();
    g.id = std::move(id);
    g.width = std::isfinite(width) && width > 0 ? width : 0.f;
    g.order = order;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

bool TextEdit::removeGutter(std::string_view id) {
    Impl& d = *impl_;
    const auto it = std::find_if(d.gutters.begin(), d.gutters.end(), [id](const Impl::Gutter& g) { return g.id == id; });
    if (it == d.gutters.end()) return false;
    if (!it->markers.empty()) tooltipSpotsChanged();
    d.gutters.erase(it);
    invalidateLayout();
    invalidatePaint();
    return true;
}

TextEdit& TextEdit::setGutterMarker(std::string_view gutter, std::size_t line, std::optional<GutterMarker> marker) {
    Impl& d = *impl_;
    Impl::Gutter* g = d.findGutter(gutter);
    if (!g || line >= d.doc->lineCount()) return *this;
    std::vector<Impl::GutterEntry>& v = g->markers;
    const auto it = std::partition_point(v.begin(), v.end(), [line](const Impl::GutterEntry& e) { return lineBefore(e, line); });
    const bool here = it != v.end() && it->line == line;
    if (marker) {
        if (here) it->marker = std::move(*marker);
        else v.insert(it, Impl::GutterEntry{line, std::move(*marker)});
    } else if (here) {
        v.erase(it);
    } else {
        return *this;
    }
    // A marker tooltip shown for this editor may no longer be true.
    tooltipSpotsChanged();
    invalidatePaint();
    return *this;
}

TextEdit& TextEdit::clearGutterMarkers(std::string_view gutter) {
    Impl::Gutter* g = impl_->findGutter(gutter);
    if (!g || g->markers.empty()) return *this;
    g->markers.clear();
    tooltipSpotsChanged();
    invalidatePaint();
    return *this;
}

const GutterMarker* TextEdit::gutterMarker(std::string_view gutter, std::size_t line) const {
    const Impl::Gutter* g = impl_->findGutter(gutter);
    if (!g) return nullptr;
    const std::vector<Impl::GutterEntry>& v = g->markers;
    const auto it = std::partition_point(v.begin(), v.end(), [line](const Impl::GutterEntry& e) { return lineBefore(e, line); });
    return it != v.end() && it->line == line ? &it->marker : nullptr;
}

float TextEdit::gutterWidth() const { return impl_->gutterWidth(); }

}  // namespace wb
