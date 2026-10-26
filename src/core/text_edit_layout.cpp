// TextEdit: line segments, the row map, the layout cache, measuring, placing and painting.
#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "layout_detail.hpp"
#include "text_edit_detail.hpp"
#include "text_segment.hpp"
#include "widget_text.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace detail {

// ---- RowMap ------------------------------------------------------------------------------------

void RowMap::reset(std::size_t lines, std::uint32_t rowsEach) {
    rows_.assign(lines, rowsEach);
    rebuild();
}

void RowMap::rebuild() {
    const std::size_t n = rows_.size();
    tree_.assign(n + 1, 0);
    total_ = 0;
    for (std::size_t i = 1; i <= n; ++i) {
        tree_[i] += rows_[i - 1];
        total_ += rows_[i - 1];
        const std::size_t parent = i + (i & (~i + 1));
        if (parent <= n) tree_[parent] += tree_[i];
    }
}

void RowMap::setRows(std::size_t line, std::uint32_t rows) {
    if (line >= rows_.size() || rows_[line] == rows) return;
    const std::uint32_t old = rows_[line];
    rows_[line] = rows;
    total_ = total_ - old + rows;
    for (std::size_t i = line + 1; i < tree_.size(); i += i & (~i + 1)) tree_[i] = tree_[i] - old + rows;
}

void RowMap::insertLines(std::size_t at, std::size_t n, std::uint32_t rows) {
    at = std::min(at, rows_.size());
    rows_.insert(rows_.begin() + static_cast<std::ptrdiff_t>(at), n, rows);
    rebuild();
}

void RowMap::eraseLines(std::size_t at, std::size_t n) {
    at = std::min(at, rows_.size());
    n = std::min(n, rows_.size() - at);
    rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(at), rows_.begin() + static_cast<std::ptrdiff_t>(at + n));
    rebuild();
}

std::size_t RowMap::firstRow(std::size_t line) const {
    std::size_t sum = 0;
    for (std::size_t i = std::min(line, rows_.size()); i > 0; i -= i & (~i + 1)) sum += tree_[i];
    return sum;
}

std::pair<std::size_t, std::size_t> RowMap::lineAtRow(std::size_t row) const {
    if (total_ == 0) return {0, 0};
    if (row >= total_) {
        std::size_t last = rows_.size() - 1;
        while (last > 0 && rows_[last] == 0) --last;
        return {last, rows_[last] ? rows_[last] - 1 : 0};
    }
    // The largest prefix of lines whose rows sum to at most `row`.
    std::size_t pos = 0, rem = row;
    std::size_t step = 1;
    while (step * 2 <= rows_.size()) step *= 2;
    for (; step > 0; step /= 2) {
        if (pos + step < tree_.size() && tree_[pos + step] <= rem) {
            pos += step;
            rem -= tree_[pos];
        }
    }
    return {pos, rem};
}

}  // namespace detail

namespace {

using detail::LineLayout;
using detail::Segment;

struct Chunk {
    std::size_t begin, end;
    bool tab;
};

// Cuts s[from, end) into chunks (detail::chunkEnd).
void chunkLine(std::string_view s, std::size_t from, std::vector<Chunk>& out) {
    for (std::size_t pos = from; pos < s.size();) {
        const std::size_t end = detail::chunkEnd(s, pos, TextEdit::kChunkBytes);
        out.push_back({pos, end, s[pos] == '\t'});
        pos = end;
    }
}

std::uint64_t hashBytes(std::string_view s) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (char c : s) {
        h ^= static_cast<unsigned char>(c);
        h *= 0x100000001b3ull;
    }
    return h ^ (static_cast<std::uint64_t>(s.size()) * 0x9E3779B97F4A7C15ull);
}

std::vector<CaretStop> codePointStops(std::string_view s) {
    std::vector<CaretStop> out;
    for (std::size_t i = 0; i < s.size();) {
        out.push_back({static_cast<std::uint32_t>(i), 0});
        detail::decodeUtf8(s, i);
    }
    out.push_back({static_cast<std::uint32_t>(s.size()), 0});
    return out;
}

// Whether stops measured for other bytes still fit these: from 0 to the end, each on a code-point
// boundary (a cheap guard against a hash collision).
bool stopsFit(const std::vector<CaretStop>& stops, std::string_view bytes) {
    if (stops.empty() || stops.front().byte != 0 || stops.back().byte != bytes.size()) return false;
    for (const CaretStop& st : stops)
        if (st.byte < bytes.size() && (static_cast<unsigned char>(bytes[st.byte]) & 0xC0) == 0x80) return false;
    return true;
}

// The index of the segment holding col: begin <= col < end, or the last one at the line's end.
std::size_t segmentAt(const LineLayout& L, std::size_t col) {
    auto it = std::upper_bound(L.segments.begin(), L.segments.end(), col,
                               [](std::size_t c, const Segment& g) { return c < g.begin; });
    return it == L.segments.begin() ? 0 : static_cast<std::size_t>(it - L.segments.begin()) - 1;
}

// The index of the last stop at or before local byte b.
std::size_t stopIndex(const std::vector<CaretStop>& stops, std::size_t b) {
    auto it = std::upper_bound(stops.begin(), stops.end(), b,
                               [](std::size_t v, const CaretStop& s) { return v < s.byte; });
    return it == stops.begin() ? 0 : static_cast<std::size_t>(it - stops.begin()) - 1;
}

// x of the stop at local byte b (or the last before it) inside g, from g's start.
float localX(const Segment& g, std::size_t b) { return g.stops[stopIndex(g.stops, b)].x; }

}  // namespace

// ---- key, metrics, geometry -------------------------------------------------------------------

float TextEdit::Impl::scale() const {
    const Context* ctx = self.context();
    const Window* w = self.window();
    return ctx && w ? ctx->userScale() * w->dpiScale() : 1.0f;
}

float TextEdit::Impl::lineHeight() const {
    Context* ctx = self.context();
    const float size = self.style().fontSize;
    if (!ctx) return size * 1.2f;
    const float lh = ctx->fonts().metrics(detail::fontFamilyOf(self), size, scale()).lineHeight;
    return lh > 0 && std::isfinite(lh) ? lh : size * 1.2f;
}

Insets TextEdit::Impl::padding() const { return self.style().padding; }

Rect TextEdit::Impl::textBox() const {
    const Rect b = self.bounds().inset(padding());
    return {b.x, b.y, std::max(0.f, b.w), std::max(0.f, b.h)};
}

Vec2 TextEdit::Impl::origin() const {
    const Rect b = textBox();
    const Vec2 off = self.scrollOffset();
    return {b.x - off.x, b.y - off.y};
}

bool TextEdit::Impl::syncKey() {
    Context* ctx = self.context();
    const FontProvider* provider = ctx ? &ctx->fonts() : nullptr;
    const std::uint64_t fonts = provider ? provider->fontsGeneration() : 0;
    const std::string_view family = detail::fontFamilyOf(self);
    const float size = self.style().fontSize, sc = scale();
    if (provider == keyProvider && fonts == keyFonts && family == keyFamily && size == keySize && sc == keyScale &&
        tabWidth == keyTab)
        return false;
    keyProvider = provider;
    keyFonts = fonts;
    keyFamily.assign(family);
    keySize = size;
    keyScale = sc;
    keyTab = tabWidth;
    spaceAdvance = -1;
    dropLayouts();
    maxWidth = 0;
    return true;
}

void TextEdit::Impl::dropLayouts() {
    composeLine.reset();
    layouts.clear();
    layouts.resize(doc->lineCount());
    laidOut = 0;
}

std::pair<std::size_t, std::size_t> TextEdit::Impl::visibleRows(float offY, float boxH) const {
    const float lh = lineHeight();
    const std::size_t total = rows.totalRows();
    if (!(lh > 0) || !(boxH > 0) || total == 0) return {0, 0};
    const float top = std::max(0.f, offY);
    const auto first = std::min(total, static_cast<std::size_t>(std::floor(top / lh)));
    const auto last = std::min(total, static_cast<std::size_t>(std::ceil((top + boxH) / lh)));
    return {first, std::max(first, last)};
}

std::pair<std::size_t, std::size_t> TextEdit::Impl::visibleRows() const {
    return visibleRows(self.scrollOffset().y, textBox().h);
}

// ---- measuring a line -------------------------------------------------------------------------

std::vector<CaretStop> TextEdit::Impl::measureStops(std::string_view text) {
    Context* ctx = self.context();
    std::vector<CaretStop> out;
    if (ctx) {
        out = ctx->fonts().caretStops(text, keyFamily, keySize, keyScale);
        ++stats.chunksMeasured;
    }
    // A provider that breaks the contract (no stop at 0 or at the end) falls back to code points.
    if (out.empty() || out.front().byte != 0 || out.back().byte != text.size()) out = codePointStops(text);
    return out;
}

float TextEdit::Impl::spaceWidth() {
    if (spaceAdvance >= 0) return spaceAdvance;
    Context* ctx = self.context();
    float w = 0;
    if (ctx) {
        const auto s = ctx->fonts().caretStops(" ", keyFamily, keySize, keyScale);
        if (!s.empty()) w = s.back().x;
    }
    spaceAdvance = w > 0 && std::isfinite(w) ? w : keySize * 0.5f;
    return spaceAdvance;
}

void TextEdit::Impl::layoutLine(std::size_t line) {
    std::unique_ptr<LineLayout>& slot = layouts[line];
    std::unique_ptr<LineLayout> old = std::move(slot);
    if (old) --laidOut;
    doc->lineText(line, lineBuf);
    stats.textBytesRead += lineBuf.size();
    auto L = std::make_unique<LineLayout>();
    fillLayout(*L, lineBuf, old.get());
    slot = std::move(L);
    ++laidOut;
    ++stats.linesLaidOut;
}

void TextEdit::Impl::fillLayout(LineLayout& out, std::string_view s, LineLayout* old) {
    LineLayout* L = &out;
    std::size_t keep = 0;
    if (old) {
        // Chunks whose bytes (and the bytes deciding where they end: up to the limit's code point,
        // detail::chunkEnd) all come before the edit.
        while (keep < old->segments.size()) {
            const Segment& g = old->segments[keep];
            const bool unchanged = g.tab ? g.begin < old->dirtyFrom : g.begin + kChunkBytes + 4 < old->dirtyFrom;
            if (!unchanged || g.end > s.size()) break;
            ++keep;
        }
        for (std::size_t i = 0; i < keep; ++i) L->segments.push_back(std::move(old->segments[i]));
    }
    // The other old chunks, by their bytes' hash: a chunk whose bytes are unchanged keeps its stops
    // and run wherever it moved to.
    std::unordered_multimap<std::uint64_t, std::size_t> reuse;
    if (old)
        for (std::size_t i = keep; i < old->segments.size(); ++i)
            if (!old->segments[i].tab) reuse.emplace(old->segments[i].hash, i);
    std::vector<Chunk> chunks;
    chunkLine(s, L->segments.empty() ? 0 : L->segments.back().end, chunks);
    for (const Chunk& c : chunks) {
        Segment g;
        g.begin = c.begin;
        g.end = c.end;
        g.tab = c.tab;
        if (!c.tab) {
            const std::string_view bytes = s.substr(c.begin, c.end - c.begin);
            g.hash = hashBytes(bytes);
            bool found = false;
            for (auto [it, end] = reuse.equal_range(g.hash); it != end; ++it) {
                Segment& o = old->segments[it->second];
                if (o.end - o.begin != bytes.size() || !stopsFit(o.stops, bytes)) continue;
                g.stops = std::move(o.stops);
                g.run = std::move(o.run);
                g.atlasGeneration = o.atlasGeneration;
                g.width = o.width;
                reuse.erase(it);
                found = true;
                break;
            }
            if (!found) {
                g.stops = measureStops(bytes);
                float w = 0;
                for (const CaretStop& st : g.stops) w = std::max(w, st.x);
                g.width = w;
            }
        }
        L->segments.push_back(std::move(g));
    }
    // Positions: tabs advance from the row's start.
    float pen = 0;
    for (Segment& g : L->segments) {
        g.x = pen;
        g.row = 0;
        if (g.tab) {
            const float adv = detail::tabAdvance(pen, static_cast<float>(tabWidth) * spaceWidth());
            g.stops = {{0, 0}, {1, adv}};
            g.width = adv;
        }
        pen += g.width;
    }
    L->width = pen;
    L->rows = 1;
    L->lastUsed = stamp;
    maxWidth = std::max(maxWidth, pen);
}

detail::LineLayout& TextEdit::Impl::layout(std::size_t line) {
    line = std::min(line, layouts.size() - 1);
    LineLayout* L = layouts[line].get();
    if (!L || L->dirtyFrom != LineLayout::kClean) layoutLine(line);
    L = layouts[line].get();
    L->lastUsed = stamp;
    return *L;
}

void TextEdit::Impl::layoutRows(std::pair<std::size_t, std::size_t> r) {
    if (r.first >= r.second) return;
    const std::size_t firstLine = rows.lineAtRow(r.first).first;
    const std::size_t lastLine = rows.lineAtRow(r.second - 1).first;
    for (std::size_t line = firstLine; line <= lastLine && line < layouts.size(); ++line)
        if (rows.rows(line) > 0) layout(line);
}

void TextEdit::Impl::trimCache() {
    if (laidOut <= kLayoutCacheLines) return;
    // Down to three quarters, least recently used first, never what the current stamp touched.
    std::vector<std::pair<std::uint64_t, std::size_t>> used;
    used.reserve(laidOut);
    for (std::size_t i = 0; i < layouts.size(); ++i)
        if (layouts[i]) used.emplace_back(layouts[i]->lastUsed, i);
    std::sort(used.begin(), used.end());
    const std::size_t target = kLayoutCacheLines * 3 / 4;
    for (const auto& [when, line] : used) {
        if (laidOut <= target || when >= stamp) break;
        layouts[line].reset();
        --laidOut;
    }
}

void TextEdit::Impl::adjustLayouts(const TextChange& c) {
    const std::size_t at = c.before.start.line;
    const std::size_t removed = c.before.end.line - at, added = c.after.end.line - c.after.start.line;
    auto drop = [&](std::size_t i) {
        if (i < layouts.size() && layouts[i]) {
            layouts[i].reset();
            --laidOut;
        }
    };
    if (added > removed) {
        const std::size_t n = added - removed, old = layouts.size();
        rows.insertLines(at + 1, n, 1);
        layouts.resize(old + n);
        std::rotate(layouts.begin() + static_cast<std::ptrdiff_t>(std::min(at + 1, old)),
                    layouts.begin() + static_cast<std::ptrdiff_t>(old), layouts.end());
    } else if (removed > added) {
        const std::size_t n = removed - added;
        rows.eraseLines(at + 1, n);
        for (std::size_t i = at + 1; i < at + 1 + n; ++i) drop(i);
        const std::size_t from = std::min(at + 1, layouts.size()), to = std::min(at + 1 + n, layouts.size());
        layouts.erase(layouts.begin() + static_cast<std::ptrdiff_t>(from),
                      layouts.begin() + static_cast<std::ptrdiff_t>(to));
    }
    for (std::size_t i = at + 1; i <= at + added; ++i) drop(i);
    if (at < layouts.size() && layouts[at])
        layouts[at]->dirtyFrom = std::min(layouts[at]->dirtyFrom, c.before.start.column);
}

void TextEdit::Impl::shape(detail::Segment& g, std::size_t line) {
    Context* ctx = self.context();
    if (!ctx || g.tab) return;
    // Only the segment's bytes (its ends are code-point boundaries).
    lineBuf = doc->text({{line, g.begin}, {line, g.end}});
    stats.textBytesRead += lineBuf.size();
    shapeBytes(g, lineBuf);
}

void TextEdit::Impl::shapeBytes(detail::Segment& g, std::string_view bytes) {
    Context* ctx = self.context();
    if (!ctx || g.tab) return;
    g.atlasGeneration = ctx->fonts().atlasGeneration();
    g.run = ctx->textCache().shape(ctx->fonts(), bytes, keyFamily, keySize, keyScale, {});
    ++stats.segmentsShaped;
}

// ---- the composition as shown ----------------------------------------------------------------

std::size_t TextEdit::Impl::composeLineIndex() const { return sels[primary].range().start.line; }

std::pair<std::size_t, std::size_t> TextEdit::Impl::composeSpan() const {
    const TextRange r = sels[primary].range();
    return {r.start.column, r.end.line == r.start.line ? r.end.column : r.start.column};
}

detail::LineLayout& TextEdit::Impl::composeLayout() {
    if (!composeLine) {
        const std::size_t line = composeLineIndex();
        const auto [a, b] = composeSpan();
        doc->lineText(line, lineBuf);
        stats.textBytesRead += lineBuf.size();
        composeText.assign(lineBuf, 0, a);
        composeText += preedit;
        composeText.append(lineBuf, std::min(b, lineBuf.size()));
        composeLine = std::make_unique<LineLayout>();
        fillLayout(*composeLine, composeText, nullptr);
    }
    composeLine->lastUsed = stamp;
    return *composeLine;
}

detail::LineLayout& TextEdit::Impl::shown(std::size_t line) {
    return composeOn(line) ? composeLayout() : layout(line);
}

std::size_t TextEdit::Impl::shownColumn(std::size_t line, std::size_t col) const {
    if (!composeOn(line)) return col;
    const auto [a, b] = composeSpan();
    if (col <= a) return col;
    if (col < b) return a;
    return col - (b - a) + preedit.size();
}

std::size_t TextEdit::Impl::caretLine(std::size_t i) const {
    return i == primary && !preedit.empty() ? composeLineIndex() : sels[i].caret.line;
}

float TextEdit::Impl::caretX(std::size_t i) {
    if (i == primary && !preedit.empty()) return xOf(composeLayout(), composeSpan().first + preeditCursor);
    const TextPosition c = sels[i].caret;
    return xOf(shown(c.line), shownColumn(c.line, c.column));
}

// ---- caret stops of a line --------------------------------------------------------------------

std::size_t TextEdit::Impl::lineLength(const detail::LineLayout& L) {
    return L.segments.empty() ? 0 : L.segments.back().end;
}

std::size_t TextEdit::Impl::snapColumn(const detail::LineLayout& L, std::size_t col) {
    if (L.segments.empty()) return 0;
    col = std::min(col, lineLength(L));
    const Segment& g = L.segments[segmentAt(L, col)];
    return g.begin + g.stops[stopIndex(g.stops, col - g.begin)].byte;
}

std::optional<std::size_t> TextEdit::Impl::nextStop(const detail::LineLayout& L, std::size_t col) {
    if (col >= lineLength(L)) return std::nullopt;
    const Segment& g = L.segments[segmentAt(L, col)];
    const std::size_t i = stopIndex(g.stops, col - g.begin);
    return g.begin + g.stops[std::min(i + 1, g.stops.size() - 1)].byte;
}

std::optional<std::size_t> TextEdit::Impl::prevStop(const detail::LineLayout& L, std::size_t col) {
    if (col == 0 || L.segments.empty()) return std::nullopt;
    col = std::min(col, lineLength(L));
    const Segment& g = L.segments[segmentAt(L, col - 1)];
    const std::size_t local = col - g.begin;
    // The last stop strictly before `local`.
    auto it = std::lower_bound(g.stops.begin(), g.stops.end(), local,
                               [](const CaretStop& s, std::size_t v) { return s.byte < v; });
    if (it == g.stops.begin()) return g.begin;
    return g.begin + std::prev(it)->byte;
}

float TextEdit::Impl::xOf(const detail::LineLayout& L, std::size_t col) {
    if (L.segments.empty()) return 0;
    col = std::min(col, lineLength(L));
    const Segment& g = L.segments[segmentAt(L, col)];
    return g.x + localX(g, col - g.begin);
}

std::size_t TextEdit::Impl::stopAtX(const detail::LineLayout& L, std::uint32_t row, float x) {
    std::size_t best = 0;
    float bestD = std::numeric_limits<float>::infinity();
    for (const Segment& g : L.segments) {
        if (g.row != row) continue;
        // Skip a segment whose span is farther than the best stop found so far.
        const float gap = x < g.x ? g.x - x : x > g.x + g.width ? x - (g.x + g.width) : 0.f;
        if (gap > bestD) continue;
        for (const CaretStop& s : g.stops) {
            const float d = std::abs(g.x + s.x - x);
            if (d < bestD) {
                bestD = d;
                best = g.begin + s.byte;
            }
        }
    }
    return best;
}

std::size_t TextEdit::Impl::rowOf(TextPosition p) { return rows.firstRow(p.line); }

TextPosition TextEdit::Impl::snap(TextPosition p) {
    p = doc->clamp(p);
    return {p.line, snapColumn(layout(p.line), p.column)};
}

TextPosition TextEdit::Impl::positionAt(Vec2 w) {
    syncKey();
    if (rows.totalRows() == 0 || layouts.empty()) return {};
    const Rect box = textBox();
    const Vec2 o = origin();
    const float lh = lineHeight();
    const float x = std::clamp(std::isfinite(w.x) ? w.x : box.x, box.x, box.x + box.w);
    const float y = std::clamp(std::isfinite(w.y) ? w.y : box.y, box.y, box.y + box.h);
    const float rowF = lh > 0 ? std::floor((y - o.y) / lh) : 0.f;
    const std::size_t row = std::min(rows.totalRows() - 1, static_cast<std::size_t>(std::max(0.f, rowF)));
    const auto [line, sub] = rows.lineAtRow(row);
    const LineLayout& L = layout(line);
    return {line, stopAtX(L, static_cast<std::uint32_t>(sub), x - o.x)};
}

std::optional<Rect> TextEdit::Impl::rectAt(TextPosition p) {
    syncKey();
    if (layouts.empty()) return std::nullopt;
    // The row needs only the line: an off-screen position lays nothing out.
    p = doc->clamp(p);
    const std::size_t row = rowOf(p);
    const auto [first, last] = visibleRows();
    if (row < first || row >= last) return std::nullopt;
    const LineLayout& L = layout(p.line);
    p.column = snapColumn(L, p.column);
    const Vec2 o = origin();
    const float lh = lineHeight();
    const float y = o.y + static_cast<float>(row) * lh;
    const float x0 = xOf(L, p.column);
    if (const auto next = nextStop(L, p.column)) {
        const float x1 = xOf(L, *next);
        return Rect{o.x + std::min(x0, x1), y, std::abs(x1 - x0), lh};
    }
    return Rect{o.x + x0, y, kCaretWidth, lh};
}

// ---- measure, arrange, place --------------------------------------------------------------------

void TextEdit::Impl::prepareArrange(Rect r) {
    syncKey();
    if (layouts.size() != doc->lineCount()) dropLayouts();
    ++stamp;
    const Insets pad = padding();
    const float lh = lineHeight();
    const float vw = std::max(0.f, std::isfinite(r.w) ? r.w : 0.f), vh = std::max(0.f, std::isfinite(r.h) ? r.h : 0.f);
    const float boxH = std::max(0.f, vh - pad.top - pad.bottom);
    Vec2 off = self.pendingScrollOffset();
    bool moved = false;
    if (reveal) {
        const TextPosition p = snap(*reveal);
        reveal.reset();
        const float x = xOf(layout(p.line), p.column);
        const float y = static_cast<float>(rowOf(p)) * lh;
        // The caret's box grown by the padding, in content units, against the viewport.
        if (self.scrollsHorizontally())
            off.x = detail::revealAxis(x, kCaretWidth + pad.left + pad.right, 0, vw, off.x);
        if (self.scrollsVertically()) off.y = detail::revealAxis(y, lh + pad.top + pad.bottom, 0, vh, off.y);
        moved = true;
    }
    // The rows the viewport will show (the offset clamped as ScrollArea::arrange will).
    const float contentH = static_cast<float>(rows.totalRows()) * lh + pad.top + pad.bottom;
    const float y = std::clamp(std::isfinite(off.y) ? off.y : 0.f, 0.f, std::max(0.f, contentH - vh));
    layoutRows(visibleRows(y, boxH));
    if (moved) self.setArrangeOffset(off);
}

void TextEdit::Impl::paint(Painter& p) {
    Context* ctx = self.context();
    const Rect box = textBox();
    if (!ctx || !(box.w > 0) || !(box.h > 0) || layouts.empty()) return;
    syncKey();
    if (layouts.size() != doc->lineCount()) dropLayouts();
    ++stamp;
    const float s = p.scale();
    const float lh = lineHeight();
    const Vec2 o = origin();
    const Vec2 off = self.scrollOffset();
    const Color fg = self.style().foreground;
    const Color selBg = self.partStyle(1).background;
    const Color hint = self.partStyle(2).foreground;
    const Color curBg = self.partStyle(3).background;
    const bool focused = self.hasFocus();
    p.pushClip(box);
    if (doc->length() == 0 && !placeholder.empty() && hint.a > 0) {
        const auto run = ctx->textCache().shape(ctx->fonts(), placeholder, keyFamily, keySize, keyScale, {});
        p.glyphRun(*run, o, hint);
    }
    const auto [first, last] = visibleRows();
    std::vector<Rect> rects;
    // Every row's backgrounds first: the current line, then the selections.
    const bool composing = !preedit.empty();
    for (std::size_t row = first; row < last; ++row) {
        const auto [line, sub] = rows.lineAtRow(row);
        LineLayout& L = shown(line);
        const float y = o.y + static_cast<float>(row) * lh;
        // The current line: a caret with an empty selection on it.
        if (focused && curBg.a > 0 && sub == 0) {
            const bool current = std::any_of(sels.begin(), sels.end(), [&](const TextSelection& t) {
                return t.empty() && t.caret.line == line;
            });
            if (current) p.fillRect({box.x, y, box.w, lh}, curBg);
        }
        // The selections, per segment from its stops, merged where they touch.
        if (selBg.a > 0) {
            for (std::size_t si = 0; si < sels.size(); ++si) {
                // While composing, the preedit takes the primary selection's place.
                if (composing && si == primary) continue;
                const TextRange r = sels[si].range();
                if (r.empty() || line < r.start.line || line > r.end.line) continue;
                const std::size_t from = r.start.line == line ? shownColumn(line, r.start.column) : 0;
                const std::size_t to = r.end.line == line ? shownColumn(line, r.end.column) : lineLength(L);
                rects.clear();
                for (const Segment& g : L.segments) {
                    if (g.end <= from || g.begin >= to) continue;
                    const float xa = g.x + localX(g, std::max(from, g.begin) - g.begin);
                    const float xb = g.x + localX(g, std::min(to, g.end) - g.begin);
                    if (xa != xb) rects.push_back({o.x + std::min(xa, xb), y, std::abs(xb - xa), lh});
                }
                if (r.end.line > line) rects.push_back({o.x + L.width, y, spaceWidth(), lh});
                std::sort(rects.begin(), rects.end(), [](const Rect& a, const Rect& b) { return a.x < b.x; });
                for (std::size_t i = 0; i < rects.size(); ++i) {
                    Rect m = rects[i];
                    while (i + 1 < rects.size() && rects[i + 1].x <= m.x + m.w + 0.01f) {
                        m.w = std::max(m.x + m.w, rects[i + 1].x + rects[i + 1].w) - m.x;
                        ++i;
                    }
                    p.fillRect(m, selBg);
                }
            }
        }
    }
    // Then every row's glyphs (so no row's background covers another row's overhanging glyphs),
    // the segments in view shaped on first use (and after an atlas eviction).
    if (fg.a > 0) {
        const std::uint64_t atlas = ctx->fonts().atlasGeneration();
        for (std::size_t row = first; row < last; ++row) {
            const auto [line, sub] = rows.lineAtRow(row);
            const bool composed = composeOn(line);
            LineLayout& L = shown(line);
            const float y = o.y + static_cast<float>(row) * lh;
            for (Segment& g : L.segments) {
                if (g.tab || g.row != sub) continue;
                if (g.x > off.x + box.w || g.x + g.width < off.x) continue;
                if (!g.run || g.atlasGeneration != atlas) {
                    if (composed) shapeBytes(g, std::string_view(composeText).substr(g.begin, g.end - g.begin));
                    else shape(g, line);
                }
                if (g.run) p.glyphRun(*g.run, {o.x + g.x, y}, fg);
            }
            // The preedit's underline: 1 unit (at least 1 px) along the row's bottom, snapped like
            // the caret.
            if (composed && sub == 0 && s > 0) {
                const std::size_t a = composeSpan().first;
                const float ox = std::round(o.x * s);
                const float x0 = ox + std::round(xOf(L, a) * s);
                const float x1 = ox + std::round(xOf(L, a + preedit.size()) * s);
                const float h = std::max(1.f, std::round(kCaretWidth * s));
                const float uy = std::round((y + lh) * s) - h;
                if (x1 > x0) p.fillRect({x0 / s, uy / s, (x1 - x0) / s, h / s}, fg);
            }
        }
    }
    // The carets, snapped to physical pixels as Painter::glyphRun places glyphs.
    if (focused && caretOn && fg.a > 0 && s > 0) {
        for (std::size_t i = 0; i < sels.size(); ++i) {
            // The primary caret shows inside the preedit while composing.
            const std::size_t row = rowOf({caretLine(i), 0});
            if (row < first || row >= last) continue;
            const float x = caretX(i);
            const float px = std::round(o.x * s) + std::round(x * s);
            const float py = std::round((o.y + static_cast<float>(row) * lh) * s);
            const float w = std::max(1.f, std::round(kCaretWidth * s));
            const float h = std::max(1.f, std::round(lh * s));
            p.fillRect({px / s, py / s, w / s, h / s}, fg);
        }
    }
    p.popClip();
    trimCache();
}

// ---- TextEdit overrides -----------------------------------------------------------------------

Size TextEdit::measure(Size available) {
    Impl& d = *impl_;
    const Insets pad = d.padding();
    std::size_t rows = d.rows.totalRows();
    rows = std::max(rows, d.minLines);
    if (d.maxLines > 0) rows = std::min(rows, std::max(d.maxLines, d.minLines));
    const Size m{kMinContentWidth + pad.left + pad.right,
                 static_cast<float>(rows) * d.lineHeight() + pad.top + pad.bottom};
    // std::min keeps m when available is NaN.
    return {std::min(m.w, available.w), std::min(m.h, available.h)};
}

void TextEdit::arrange(Rect r) {
    impl_->prepareArrange(r);
    ScrollArea::arrange(r);
}

Size TextEdit::measureContent(Size) {
    Impl& d = *impl_;
    const Insets pad = d.padding();
    return {d.maxWidth + kCaretWidth + pad.left + pad.right,
            static_cast<float>(d.rows.totalRows()) * d.lineHeight() + pad.top + pad.bottom};
}

void TextEdit::placeContent(Rect contentBox) {
    Impl& d = *impl_;
    d.syncKey();
    if (d.layouts.size() != d.doc->lineCount()) d.dropLayouts();
    ++d.stamp;
    const Rect v = bounds();
    const Insets pad = d.padding();
    const float boxH = std::max(0.f, v.h - pad.top - pad.bottom);
    d.layoutRows(d.visibleRows(v.y - contentBox.y, boxH));
    // A line wider than the content measured: the content grows in a second layout round.
    if (d.wrap == WrapMode::Off && d.maxWidth + kCaretWidth + pad.left + pad.right > contentBox.w + 0.01f) {
        d.widthGrew = true;
        requestAfterLayout();
    }
}

void TextEdit::afterLayout() {
    if (std::exchange(impl_->widthGrew, false)) invalidateLayout();
    ScrollArea::afterLayout();
}

void TextEdit::paintContent(Painter& p) { impl_->paint(p); }

TextPosition TextEdit::positionAt(Vec2 windowPoint) const { return impl_->positionAt(windowPoint); }

std::optional<Rect> TextEdit::rectAt(TextPosition p) const { return impl_->rectAt(p); }

std::optional<TextInputArea> TextEdit::textInputArea() const {
    Impl& d = *impl_;
    d.syncKey();
    if (d.layouts.size() != d.doc->lineCount()) d.dropLayouts();
    if (d.layouts.empty()) return std::nullopt;
    const Rect box = d.textBox();
    const Vec2 o = d.origin();
    const float lh = d.lineHeight();
    const std::size_t row = d.rowOf({d.caretLine(d.primary), 0});
    const float x = d.caretX(d.primary);
    return TextInputArea{{box.x, o.y + static_cast<float>(row) * lh, box.w, lh}, o.x + x - box.x};
}

float TextEdit::lineHeight() const { return impl_->lineHeight(); }

}  // namespace wb
