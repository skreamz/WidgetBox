// TextEdit: line chunks and segments, wrapping, the row map and its estimates, scroll anchoring,
// the layout cache, measuring, placing and painting.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "layout_detail.hpp"
#include "skin_paint.hpp"
#include "text_edit_detail.hpp"
#include "text_segment.hpp"
#include "widget_text.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace detail {

// ---- RowMap ------------------------------------------------------------------------------------

void RowMap::reset(std::size_t lines, std::uint32_t rowsEach) {
    rows_.assign(lines, rowsEach);
    total_ = lines * rowsEach;
    stale_ = true;
}

void RowMap::assign(std::vector<std::uint32_t> rows) {
    total_ = 0;
    for (std::uint32_t r : rows) total_ += r;
    rows_.assign(std::move(rows));
    stale_ = true;
}

void RowMap::sync() const {
    if (!stale_) return;
    stale_ = false;
    const std::size_t n = rows_.size();
    if (counter_) *counter_ += n;
    dead_ = deadRows_ = 0;
    tree_.assign(n + 1, 0);
    for (std::size_t i = 1; i <= n; ++i) {
        tree_[i] += rows_[i - 1];
        const std::size_t parent = i + (i & (~i + 1));
        if (parent <= n) tree_[parent] += tree_[i];
    }
}

std::size_t RowMap::prefix(std::size_t k) const {
    std::size_t sum = 0;
    for (std::size_t i = k; i > 0; i -= i & (~i + 1)) sum += tree_[i];
    return sum;
}

void RowMap::add(std::size_t k, std::int64_t delta) {
    for (std::size_t i = k + 1; i < tree_.size(); i += i & (~i + 1))
        tree_[i] = static_cast<std::size_t>(static_cast<std::int64_t>(tree_[i]) + delta);
}

void RowMap::setRows(std::size_t line, std::uint32_t rows) {
    if (line >= rows_.size() || rows_[line] == rows) return;
    const std::uint32_t old = rows_[line];
    rows_[line] = rows;
    total_ = total_ - old + rows;
    if (stale_) return;
    add(dead_ + line, static_cast<std::int64_t>(rows) - old);
}

void RowMap::insertLines(std::size_t at, std::size_t n, std::uint32_t rows) {
    const bool atEnd = at >= rows_.size();
    rows_.insert(at, n, rows);
    total_ += n * rows;
    if (stale_ || !atEnd) {
        stale_ = true;
        return;
    }
    // Appended: each new entry k (1-based) sums its own rows and the entries (k - lowbit(k), k).
    for (std::size_t j = 0; j < n; ++j) {
        const std::size_t k = tree_.size();
        tree_.push_back(rows + prefix(k - 1) - prefix(k - (k & (~k + 1))));
    }
}

void RowMap::eraseLines(std::size_t at, std::size_t n) {
    at = std::min(at, rows_.size());
    n = std::min(n, rows_.size() - at);
    if (n == 0) return;
    std::size_t erased = 0;
    for (std::size_t i = at; i < at + n; ++i) erased += rows_[i];
    total_ -= erased;
    const bool front = !stale_ && at <= kFrontErase && dead_ + n <= rows_.size() - n;
    if (front) {
        // The at lines before the range take the entries of the last at erased or kept lines
        // ahead of them; the n entries at the front become dead (they still hold the rows of the
        // first n lines).
        for (std::size_t i = at; i-- > 0;)
            add(dead_ + n + i, static_cast<std::int64_t>(rows_[i]) - rows_[n + i]);
        for (std::size_t i = 0; i < n; ++i) deadRows_ += rows_[i];
        dead_ += n;
    } else {
        stale_ = true;
    }
    rows_.erase(at, n);
}

std::size_t RowMap::firstRow(std::size_t line) const {
    sync();
    return prefix(dead_ + std::min(line, rows_.size())) - deadRows_;
}

std::pair<std::size_t, std::size_t> RowMap::lineAtRow(std::size_t row) const {
    if (total_ == 0) return {0, 0};
    sync();
    if (row >= total_) {
        std::size_t last = rows_.size() - 1;
        while (last > 0 && rows_[last] == 0) --last;
        return {last, rows_[last] ? rows_[last] - 1 : 0};
    }
    // The largest prefix of entries (the dead ones, then lines) whose rows sum to at most `row`
    // past the dead rows.
    std::size_t pos = 0, rem = row + deadRows_;
    std::size_t step = 1;
    while (step * 2 < tree_.size()) step *= 2;
    for (; step > 0; step /= 2) {
        if (pos + step < tree_.size() && tree_[pos + step] <= rem) {
            pos += step;
            rem -= tree_[pos];
        }
    }
    return {pos - dead_, rem};
}

}  // namespace detail


namespace {

using detail::Chunk;
using detail::LineLayout;
using detail::Segment;

constexpr float kNoWrap = std::numeric_limits<float>::infinity();
// Slack for float sums when deciding whether a row overflows its width.
constexpr float kFitSlack = 0.01f;

// Sets a flag for a scope.
struct ScopedFlag {
    bool& flag;
    bool old;
    ScopedFlag(bool& f, bool v) : flag(f), old(f) { flag = v; }
    ~ScopedFlag() { flag = old; }
    ScopedFlag(const ScopedFlag&) = delete;
    ScopedFlag& operator=(const ScopedFlag&) = delete;
};

struct Piece {
    std::size_t begin, end;
    bool tab;
    bool midCharacter;  // it starts inside a character
};

// Cuts s[from, end) into chunks (detail::chunkEnd), also at every edge of a family run, moved
// forward to the end of a character it falls inside (a character keeps the family it starts in, so
// a caret never stops inside it). `midCharacter`: `from` is inside one.
void chunkLine(std::string_view s, std::size_t from, bool midCharacter, std::span<const detail::FamilyRun> fams,
               std::vector<Piece>& out) {
    // The first family run ending after pos (fams is sorted and disjoint).
    std::size_t fi = 0;
    for (std::size_t pos = from; pos < s.size();) {
        while (fi < fams.size() && fams[fi].end <= pos) ++fi;
        bool splits = false;
        std::size_t end = detail::chunkEnd(s, pos, TextEdit::kChunkBytes, &splits);
        if (fi < fams.size()) {
            std::size_t edge = std::max<std::size_t>(fams[fi].begin > pos ? fams[fi].begin : fams[fi].end, pos + 1);
            // Reads no further than the code point at the chunk's own end (fillLayout's reuse
            // margin, kChunkBytes + 4).
            detail::CharacterStarts starts(s.substr(0, end + 4), pos);
            while (edge < end && ((static_cast<unsigned char>(s[edge]) & 0xC0) == 0x80 || !starts.at(edge))) ++edge;
            if (edge < end) {
                end = edge;
                splits = false;
            }
        }
        out.push_back({pos, end, s[pos] == '\t', midCharacter});
        midCharacter = splits;
        pos = end;
    }
}

// The family of the run holding byte b (0: none).
std::uint16_t familyAt(std::span<const detail::FamilyRun> fams, std::size_t b) {
    const auto it = std::upper_bound(fams.begin(), fams.end(), b,
                                     [](std::size_t v, const detail::FamilyRun& r) { return v < r.end; });
    return it != fams.end() && it->begin <= b ? it->family : 0;
}

std::uint64_t hashBytes(std::string_view s, std::uint16_t family = 0) {
    std::uint64_t h = 0xcbf29ce484222325ull ^ (std::uint64_t{family} * 0xD6E8FEB86659FD93ull);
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

// Sets a chunk's flags (kBreak of stop 0 is the chunk before's to tell: breakAfter) and breaks, from the
// whole line `s` and the state it is entered with. `breaks` is scratch.
void classify(Chunk& c, std::string_view s, const detail::LineBreakState& entry, const WordBreaker* words,
              std::vector<std::uint32_t>& breaks) {
    c.entry = c.exit = entry;
    breaks.clear();
    detail::lineBreaks(s, c.begin, c.end, c.exit, words, breaks);
    c.breakAfter = !breaks.empty() && breaks.back() == c.end;
    if (c.tab) return;
    const std::string_view bytes = s.substr(c.begin, c.end - c.begin);
    detail::CharacterStarts starts(bytes);
    c.flags.assign(c.stops.size(), 0);
    std::size_t b = 0;
    for (std::size_t k = 0; k + 1 < c.stops.size(); ++k) {
        const std::size_t at = std::min<std::size_t>(c.stops[k].byte, bytes.size());
        const std::size_t end = std::max<std::size_t>(c.stops[k + 1].byte, at);
        unsigned f = detail::isBlank(bytes.substr(at, end - at)) ? Chunk::kBlank : 0u;
        if (k > 0 && !starts.at(at)) {
            f |= Chunk::kJoined;
        } else if (k > 0) {
            while (b < breaks.size() && breaks[b] < c.begin + at) ++b;
            if (b < breaks.size() && breaks[b] == c.begin + at) f |= Chunk::kBreak;
        }
        c.flags[k] = static_cast<std::uint8_t>(f);
    }
}

// A segment's stops: those of its chunk from `first` to `last`.
const CaretStop* stopsOf(const LineLayout& L, const Segment& g) { return L.chunks[g.chunk].stops.data() + g.first; }
std::size_t stopCount(const Segment& g) { return g.last - g.first + 1; }

// The index (in the segment) of the last stop at or before local byte b.
std::size_t stopIndex(const LineLayout& L, const Segment& g, std::size_t b) {
    const CaretStop* s = stopsOf(L, g);
    const CaretStop* e = s + stopCount(g);
    const std::size_t target = b + s[0].byte;
    const CaretStop* it =
        std::upper_bound(s, e, target, [](std::size_t v, const CaretStop& c) { return v < c.byte; });
    return it == s ? 0 : static_cast<std::size_t>(it - s) - 1;
}

// The line column and the row x (from the segment's x) of the segment's i-th stop.
std::size_t stopByte(const LineLayout& L, const Segment& g, std::size_t i) {
    const CaretStop* s = stopsOf(L, g);
    return g.begin + (s[i].byte - s[0].byte);
}
float stopX(const LineLayout& L, const Segment& g, std::size_t i) { return stopsOf(L, g)[i].x - g.base; }

// x of the stop at local byte b (or the last before it) inside g, from g's start.
float localX(const LineLayout& L, const Segment& g, std::size_t b) { return stopX(L, g, stopIndex(L, g, b)); }

// The index of the segment holding col: begin <= col < end, or the last one at the line's end.
// `trailing`: at a row break, the segment ending there on the earlier row.
std::size_t segmentAt(const LineLayout& L, std::size_t col, bool trailing = false) {
    auto it = std::upper_bound(L.segments.begin(), L.segments.end(), col,
                               [](std::size_t c, const Segment& g) { return c < g.begin; });
    std::size_t i = it == L.segments.begin() ? 0 : static_cast<std::size_t>(it - L.segments.begin()) - 1;
    if (trailing && i > 0 && L.segments[i].begin == col && L.segments[i - 1].row != L.segments[i].row) --i;
    return i;
}

// The segments [first, last) on row r.
std::pair<std::size_t, std::size_t> rowSegments(const LineLayout& L, std::uint32_t r) {
    const auto b = L.segments.begin(), e = L.segments.end();
    const auto lo = std::lower_bound(b, e, r, [](const Segment& g, std::uint32_t v) { return g.row < v; });
    const auto hi = std::upper_bound(lo, e, r, [](std::uint32_t v, const Segment& g) { return v < g.row; });
    return {static_cast<std::size_t>(lo - b), static_cast<std::size_t>(hi - b)};
}

// The segments of row r in view between x offX and offX + w (from the rows' origin), [lo, hi),
// and inside the first and last of them the columns whose clusters reach into view, [c0, c1)
// (by every stop, so right-to-left runs count too). nullopt when no segment is in view.
struct RowInView {
    std::size_t lo = 0, hi = 0, c0 = 0, c1 = 0;
};
std::optional<RowInView> rowInView(const LineLayout& L, std::uint32_t r, float offX, float w) {
    const auto [lo, hi] = rowSegments(L, r);
    const auto segFirst = L.segments.begin() + static_cast<std::ptrdiff_t>(lo);
    const auto segLast = L.segments.begin() + static_cast<std::ptrdiff_t>(hi);
    const auto vis0 = std::partition_point(segFirst, segLast, [&](const Segment& g) { return g.x + g.width < offX; });
    const auto vis1 = std::partition_point(vis0, segLast, [&](const Segment& g) { return g.x <= offX + w; });
    if (vis0 == vis1) return std::nullopt;
    RowInView out;
    out.lo = static_cast<std::size_t>(vis0 - L.segments.begin());
    out.hi = static_cast<std::size_t>(vis1 - L.segments.begin());
    auto inView = [&](const Segment& g, bool wantFirst) {
        const std::size_t n = stopCount(g);
        std::size_t col = wantFirst ? g.end : g.begin;
        for (std::size_t i = 0; i < n; ++i) {
            const float xa = g.x + stopX(L, g, i), xb = i + 1 < n ? g.x + stopX(L, g, i + 1) : xa;
            if (std::max(xa, xb) < offX || std::min(xa, xb) > offX + w) continue;
            if (wantFirst) col = std::min(col, stopByte(L, g, i));
            else col = std::max(col, stopByte(L, g, i + 1 < n ? i + 1 : i));
        }
        return col;
    };
    out.c0 = inView(L.segments[out.lo], true);
    out.c1 = inView(L.segments[out.hi - 1], false);
    return out;
}

std::uint64_t runKey(std::uint64_t hash, std::uint32_t a, std::uint32_t b) {
    return hash ^ (std::uint64_t{a} * 0x9E3779B97F4A7C15ull) ^ (std::uint64_t{b} * 0xC2B2AE3D27D4EB4Full);
}

// The shaped runs of L's segments, for its next layout.
void saveRuns(const LineLayout& L, detail::RunCache& out, std::size_t from = 0) {
    for (std::size_t i = from; i < L.segments.size(); ++i) {
        const Segment& g = L.segments[i];
        if (!g.run || g.tab) continue;
        const Chunk& c = L.chunks[g.chunk];
        detail::SavedRun r{c.hash, c.stops[g.first].byte, c.stops[g.last].byte, g.run, g.atlasGeneration};
        out.emplace(runKey(r.hash, r.a, r.b), std::move(r));
    }
}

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
    float lh = ctx->fonts().metricsFor(detail::fontKeyOf(self), size, scale()).lineHeight;
    if (!(lh > 0) || !std::isfinite(lh)) lh = size * 1.2f;
    // Style::lineHeight scales the row pitch, in whole physical px as the shaped rows are.
    const float mult = self.style().lineHeight, sc = scale();
    if (mult > 0 && std::isfinite(mult)) {
        const float px = std::round(std::clamp(lh * mult * sc, 1.f, 1048576.f));
        if (std::isfinite(px) && sc > 0) lh = px / sc;
    }
    return lh;
}

Insets TextEdit::Impl::padding() const {
    Insets pad = self.style().padding;
    pad.left += gutterWidth();  // the gutter sits between the left padding and the text
    return pad;
}

Rect TextEdit::Impl::textBox() const {
    // The content viewport: a scrollbar gutter's room is not text.
    const Rect b = self.contentViewport().inset(padding());
    return {b.x, b.y, std::max(0.f, b.w), std::max(0.f, b.h)};
}

Vec2 TextEdit::Impl::origin() const {
    const Rect b = textBox();
    const Vec2 off = self.placementOffset();  // a bounce's overscroll included
    return {b.x - off.x, b.y - off.y};
}

bool TextEdit::Impl::syncKey() {
    Context* ctx = self.context();
    const FontProvider* provider = ctx ? &ctx->fonts() : nullptr;
    const std::uint64_t fonts = provider ? provider->fontsGeneration() : 0;
    const std::uint64_t words = provider ? provider->wordBreakerGeneration() : 0;
    const FontKey font = detail::fontKeyOf(self);
    const std::string_view family = font.family;
    const float size = self.style().fontSize, sc = scale();
    const float spacing = std::isfinite(self.style().letterSpacing) ? self.style().letterSpacing : 0.f;
    const float pitch = self.style().lineHeight > 0 && std::isfinite(self.style().lineHeight) ? self.style().lineHeight
                                                                                              : 0.f;
    // A span class's family changed (the theme, an override or a layer's priority).
    const bool looksChanged = refreshLooks();
    const bool familiesChanged = std::exchange(familiesStale, false) || looksChanged;
    if (provider == keyProvider && fonts == keyFonts && words == keyWords && family == keyFamily &&
        font.weight == keyWeight &&
        font.italic == keyItalic && spacing == keySpacing && pitch == keyLineHeight && size == keySize &&
        sc == keyScale && tabWidth == keyTab && !familiesChanged)
        return false;
    captureAnchor();  // before the rows change
    keyProvider = provider;
    keyFonts = fonts;
    keyWords = words;
    keyFamily.assign(family);
    keyWeight = font.weight;
    keyItalic = font.italic;
    keySpacing = spacing;
    keyLineHeight = pitch;
    keySize = size;
    keyScale = sc;
    keyTab = tabWidth;
    spaceAdvance = -1;
    dropLayouts();
    maxWidth = 0;
    if (wrapOn) estimateAll();
    // Seen first outside a layout (paint, a query, placeContent): the next update arranges the
    // new rows and refines them.
    if (!arranging) {
        self.invalidateLayout();
        rowsPending = true;  // inside ScrollArea::arrange (placeContent): a second round
        self.requestAfterLayout();
    }
    return true;
}

void TextEdit::Impl::dropLayouts() {
    ++viewGen;  // every position may have moved (a font, tab width or wrapping change)
    composeLine.reset();
    layouts.reset(doc->lineCount());
    laidOut = 0;
}

std::pair<std::size_t, std::size_t> TextEdit::Impl::visibleRows(float offY, float boxH) const {
    const float lh = lineHeight();
    const std::size_t total = rows.totalRows();
    if (!(lh > 0) || !(boxH > 0) || total == 0) return {0, 0};
    const double top = std::max(0.f, offY);
    const auto first = std::min(total, static_cast<std::size_t>(std::floor(top / lh)));
    const auto last = std::min(total, static_cast<std::size_t>(std::ceil((top + boxH) / lh)));
    return {first, std::max(first, last)};
}

std::pair<std::size_t, std::size_t> TextEdit::Impl::visibleRows() const {
    return visibleRows(self.scrollOffset().y, textBox().h);
}

// ---- measuring a line -------------------------------------------------------------------------

const std::string& TextEdit::Impl::familyName(std::uint16_t family) const {
    if (family > 0 && family < spanFamilies.size() && !spanFamilies[family].family.empty())
        return spanFamilies[family].family;
    return keyFamily;
}

FontKey TextEdit::Impl::keyFont(std::uint16_t family) const {
    if (family == 0 || family >= spanFamilies.size()) return {keyFamily, keyWeight, keyItalic};
    const SpanFace& f = spanFamilies[family];
    return {familyName(family), f.weight ? std::clamp(*f.weight, 100, 900) : keyWeight, f.italic.value_or(keyItalic)};
}

TextOptions TextEdit::Impl::pitchOptions() const {
    TextOptions o;
    o.lineHeight = keyLineHeight;
    return o;
}

TextOptions TextEdit::Impl::keyOptions() const {
    TextOptions o;
    o.letterSpacing = keySpacing;
    o.lineHeight = keyLineHeight;
    return o;
}

std::vector<CaretStop> TextEdit::Impl::measureStops(std::string_view text, std::uint16_t family) {
    Context* ctx = self.context();
    std::vector<CaretStop> out;
    if (ctx) {
        out = ctx->fonts().caretStopsFor(text, keyFont(family), keySize, keyScale, keyOptions());
        ++stats.chunksMeasured;
    }
    // A provider that breaks the contract (no stop at 0 or at the end) falls back to code points.
    if (out.empty() || out.front().byte != 0 || out.back().byte != text.size()) out = codePointStops(text);
    return out;
}

std::vector<std::size_t> TextEdit::Impl::gateStops(std::string_view text) {
    Context* ctx = self.context();
    const FontKey font = detail::fontKeyOf(self);
    TextOptions o;
    o.letterSpacing = std::isfinite(self.style().letterSpacing) ? self.style().letterSpacing : 0.f;
    std::vector<std::size_t> out;
    std::size_t at = 0;
    while (true) {
        const std::size_t brk = text.find('\n', at);
        const std::string_view line = text.substr(at, brk == std::string_view::npos ? std::string_view::npos : brk - at);
        std::vector<CaretStop> st = ctx ? ctx->fonts().caretStopsFor(line, font, self.style().fontSize, scale(), o)
                                        : codePointStops(line);
        if (st.empty() || st.front().byte != 0 || st.back().byte != line.size()) st = codePointStops(line);
        for (const CaretStop& c : st) out.push_back(at + c.byte);
        if (brk == std::string_view::npos) break;
        at = brk + 1;  // the break is a cluster of its own: its end is the next line's first stop
    }
    return out;
}

std::size_t TextEdit::Impl::documentClusters() {
    Context* ctx = self.context();
    const FontProvider* provider = ctx ? &ctx->fonts() : nullptr;
    const std::uint64_t fonts = provider ? provider->fontsGeneration() : 0;
    if (clusterDoc == doc->id() && clusterRevision == doc->revision() && clusterProvider == provider &&
        clusterFonts == fonts)
        return clusterTotal;
    std::size_t total = doc->lineCount() - 1;  // the line breaks
    std::string line;
    for (std::size_t l = 0; l < doc->lineCount(); ++l) {
        doc->lineText(l, line);
        total += gateStops(line).size() - 1;
    }
    clusterDoc = doc->id();
    clusterRevision = doc->revision();
    clusterProvider = provider;
    clusterFonts = fonts;
    clusterTotal = total;
    return total;
}

float TextEdit::Impl::spaceWidth() {
    if (spaceAdvance >= 0) return spaceAdvance;
    Context* ctx = self.context();
    float w = 0;
    if (ctx) {
        const auto s = ctx->fonts().caretStopsFor(" ", keyFont(), keySize, keyScale, {});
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
    fillLayout(*L, lineBuf, old.get(), lineFamilies(line));
    slot = std::move(L);
    ++laidOut;
    ++stats.linesLaidOut;
}

void TextEdit::Impl::fillLayout(LineLayout& L, std::string_view s, LineLayout* old,
                                std::span<const detail::FamilyRun> fams) {
    detail::RunCache runs;
    std::size_t keep = 0;
    if (old) {
        // Chunks whose bytes (and the bytes deciding where they end: up to the limit's code point,
        // detail::chunkEnd, and those deciding their breaks: up to their reach) all come before the edit.
        while (keep < old->chunks.size()) {
            const Chunk& c = old->chunks[keep];
            const bool unchanged = c.tab ? c.begin < old->dirtyFrom : c.begin + kChunkBytes + 4 < old->dirtyFrom;
            if (!unchanged || c.end + c.reach() > old->dirtyFrom || c.end > s.size()) break;
            if (!c.tab && c.family != familyAt(fams, c.begin)) break;
            ++keep;
        }
        // The segments built from the kept chunks alone stay: wrapped, the rows whose wrapping
        // read only kept bytes (greedy wrapping from the line's start places them the same);
        // unwrapped, the kept chunks' segments on the one row.
        std::size_t keepSegs = 0;
        const float width = wrapWidth();
        if (keep > 0 && old->wrapWidth == width) {
            const std::size_t rebuilt =
                keep < old->chunks.size() ? old->chunks[keep].begin : old->chunks[keep - 1].end;
            const auto& segs = old->segments;
            if (std::isfinite(width)) {
                const auto r =
                    std::upper_bound(old->rowInfo.begin(), old->rowInfo.end(), rebuilt,
                                     [](std::size_t v, const LineLayout::RowInfo& i) { return v < i.scanEnd; });
                const auto kept = static_cast<std::uint32_t>(r - old->rowInfo.begin());
                keepSegs = static_cast<std::size_t>(
                    std::lower_bound(segs.begin(), segs.end(), kept,
                                     [](const Segment& g, std::uint32_t v) { return g.row < v; }) -
                    segs.begin());
                L.rowInfo = std::move(old->rowInfo);
                L.rowInfo.resize(kept);
            } else {
                keepSegs = static_cast<std::size_t>(
                    std::lower_bound(segs.begin(), segs.end(), keep,
                                     [](const Segment& g, std::size_t v) { return g.chunk < v; }) -
                    segs.begin());
            }
        }
        saveRuns(*old, runs, keepSegs);
        L.segments = std::move(old->segments);
        L.segments.erase(L.segments.begin() + static_cast<std::ptrdiff_t>(keepSegs), L.segments.end());
        for (std::size_t i = 0; i < keep; ++i) L.chunks.push_back(std::move(old->chunks[i]));
    }
    // The other old chunks, by their bytes' hash: a chunk whose bytes are unchanged keeps its stops
    // wherever it moved to (and its segments' runs, through `runs`).
    std::unordered_multimap<std::uint64_t, std::size_t> reuse;
    if (old)
        for (std::size_t i = keep; i < old->chunks.size(); ++i)
            if (!old->chunks[i].tab) reuse.emplace(old->chunks[i].hash, i);
    std::vector<Piece> pieces;
    const bool midCharacter = old && keep < old->chunks.size() && old->chunks[keep].midCharacter;
    chunkLine(s, L.chunks.empty() ? 0 : L.chunks.back().end, midCharacter, fams, pieces);
    // The old chunk that each new one is (kNone: none), and what the last one was: the chunks after an
    // edit mostly follow each other as they did.
    constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
    std::vector<std::size_t> was(pieces.size(), kNone);
    std::vector<bool> taken(old ? old->chunks.size() : 0, false);
    std::size_t next = keep;
    const auto fits = [&](std::size_t i, const Chunk& c, std::string_view bytes) {
        const Chunk& o = old->chunks[i];
        return !taken[i] && !o.tab && o.hash == c.hash && o.family == c.family && o.end - o.begin == bytes.size() &&
               stopsFit(o.stops, bytes);
    };
    for (std::size_t pi = 0; pi < pieces.size(); ++pi) {
        const Piece& p = pieces[pi];
        const std::size_t follows = std::exchange(next, kNone);
        Chunk c;
        c.begin = p.begin;
        c.end = p.end;
        c.tab = p.tab;
        c.midCharacter = p.midCharacter;
        if (p.tab) {
            c.stops = {{0, 0}, {1, 0}};  // placed by wrapLayout
            c.flags = {Chunk::kBlank, 0};
            if (follows < taken.size() && old->chunks[follows].tab) was[pi] = follows;
        } else {
            const std::string_view bytes = s.substr(p.begin, p.end - p.begin);
            c.family = familyAt(fams, p.begin);
            c.hash = hashBytes(bytes, c.family);
            if (follows < taken.size() && fits(follows, c, bytes)) was[pi] = follows;
            for (auto [it, end] = reuse.equal_range(c.hash); it != end && was[pi] == kNone;) {
                if (fits(it->second, c, bytes)) was[pi] = it->second;
                if (taken[it->second] || was[pi] != kNone) it = reuse.erase(it);
                else ++it;
            }
            if (was[pi] != kNone) {
                Chunk& o = old->chunks[was[pi]];
                taken[was[pi]] = true;
                c.stops = std::move(o.stops);
                c.flags = std::move(o.flags);
                c.width = o.width;
                c.minX = o.minX;
            } else {
                c.stops = measureStops(bytes, c.family);
                float w = 0, m = c.stops.empty() ? 0.f : c.stops[0].x;
                for (const CaretStop& st : c.stops) {
                    w = std::max(w, st.x);
                    m = std::min(m, st.x);
                }
                c.width = w;
                c.minX = m;
            }
        }
        if (was[pi] != kNone) next = was[pi] + 1;
        L.chunks.push_back(std::move(c));
    }
    // How many bytes after each of these chunks are the same as before, by the chunks that follow it.
    // The line's end counts as more of the same.
    std::vector<bool> same(pieces.size(), false);
    std::size_t ahead = kNone;
    for (std::size_t pi = pieces.size(), after = old ? old->chunks.size() : 0; pi-- > 0;) {
        const Piece& p = pieces[pi];
        if (!old) break;
        if (p.tab && was[pi] == kNone && after != kNone && after > keep && old->chunks[after - 1].tab)
            was[pi] = after - 1;
        if (was[pi] == kNone || after != was[pi] + 1) ahead = 0;
        after = was[pi];
        if (after == kNone) continue;
        same[pi] = ahead >= old->chunks[after].reach();
        if (ahead != kNone) ahead += p.end - p.begin;
    }
    // The breaks, chunk by chunk: each is entered as the one before it was left.
    const WordBreaker* words = self.context() ? detail::wordBreakerOf(self.context()->fonts()) : nullptr;
    std::vector<std::uint32_t> breaks;
    for (std::size_t i = keep; i < L.chunks.size(); ++i) {
        Chunk& c = L.chunks[i];
        const detail::LineBreakState entry = i > 0 ? L.chunks[i - 1].exit : detail::LineBreakState{};
        if (same[i - keep] && old->chunks[was[i - keep]].entry == entry) {
            const Chunk& o = old->chunks[was[i - keep]];
            c.entry = o.entry;
            c.exit = o.exit;
            c.breakAfter = o.breakAfter;
        } else {
            classify(c, s, entry, words, breaks);
        }
        unsigned f = c.flags[0] & Chunk::kBlank;
        if (c.midCharacter) f |= Chunk::kJoined;
        else if (i > 0 && L.chunks[i - 1].breakAfter) f |= Chunk::kBreak;
        c.flags[0] = static_cast<std::uint8_t>(f);
    }
    wrapLayout(L, wrapWidth(), &runs);
    L.lastUsed = stamp;
}

void TextEdit::Impl::wrapLayout(LineLayout& L, float width, const detail::RunCache* runs) {
    const std::size_t nc = L.chunks.size();
    const float tabStep = static_cast<float>(tabWidth) * spaceWidth();
    const bool wraps = std::isfinite(width);
    // A stop: chunk ci's stop si (never a chunk's last stop: that is the next chunk's first).
    struct Pos {
        std::size_t ci = 0, si = 0;
        bool operator==(const Pos&) const = default;
    };
    // Where the row starting at `start` ends: at the last break opportunity before the first
    // non-blank cluster that overflows the width, else before that cluster's character; a row keeps at
    // least one character, and blanks hang past the edge. `scanEnd` is the end of the bytes it read; a
    // row that read to the line's end gets SIZE_MAX, so it is never kept (text added after it
    // may continue it).
    constexpr std::size_t kToLineEnd = std::numeric_limits<std::size_t>::max();
    std::size_t scanEnd = kToLineEnd;
    // Each chunk is measured alone, so its stops end without the letter spacing after its last
    // cluster: where a whole non-tab chunk is followed on the same row by another chunk (a family
    // span's edge, a long line's cut, a tab), the spacing goes between them, as one run would
    // place it (none after a tab, which ends at its stop). A chunk without width (a direction mark on
    // its own) is not seen: the ones around it are joined.
    const float joinGap = keySpacing;
    const auto hasWidth = [](const Chunk& c, std::size_t first) {
        if (c.tab) return true;
        for (std::size_t k = first + 1; k < c.stops.size(); ++k)
            if (c.stops[k].x != c.stops[k - 1].x) return true;
        return false;
    };
    auto scanRow = [&](Pos start) -> Pos {
        scanEnd = kToLineEnd;
        if (!wraps) return {nc, 0};
        float pen = 0;
        bool join = false;  // the previous chunk on this row is a whole non-tab chunk
        std::optional<Pos> opp, character;  // the last places to end the row: a break, any character
        for (std::size_t ci = start.ci; ci < nc; ++ci) {
            const Chunk& c = L.chunks[ci];
            if (hasWidth(c, ci == start.ci ? start.si : 0)) {
                if (join) pen += joinGap;
                join = !c.tab;
            }
            if (c.tab) {
                if (!(Pos{ci, 0} == start)) {
                    character = Pos{ci, 0};
                    if (c.flags[0] & Chunk::kBreak) opp = character;
                }
                pen += detail::tabAdvance(pen, tabStep);
                continue;
            }
            const std::size_t k0 = ci == start.ci ? start.si : 0;
            const float pen0 = pen;
            float lo = c.stops[k0].x, hi = lo;
            for (std::size_t k = k0; k + 1 < c.stops.size(); ++k) {
                const Pos pos{ci, k};
                const bool atStart = pos == start;
                if (!atStart && (c.flags[k] & Chunk::kBreak)) opp = pos;
                if (!atStart && !(c.flags[k] & Chunk::kJoined)) character = pos;
                lo = std::min(lo, c.stops[k + 1].x);
                hi = std::max(hi, c.stops[k + 1].x);
                // What has no width makes nothing too wide: it stays with what it follows.
                const bool wide = !(c.flags[k] & Chunk::kBlank) && c.stops[k + 1].x != c.stops[k].x;
                if (character && wide && pen0 + (hi - lo) > width + kFitSlack) {
                    scanEnd = c.begin + c.stops[k + 1].byte;
                    return opp ? *opp : *character;
                }
            }
            pen = pen0 + (hi - lo);
        }
        return {nc, 0};
    };
    // Continue after the kept prefix: wrapped, with the row after its last row; unwrapped, on the
    // one row after its last segment.
    Pos start{};
    std::uint32_t row = 0;
    float pen0 = 0, widest = 0;
    bool join0 = false;  // unwrapped: the kept prefix ends a whole non-tab chunk
    if (!L.segments.empty()) {
        const Segment& g = L.segments.back();
        start = g.last + 1 < L.chunks[g.chunk].stops.size() ? Pos{g.chunk, g.last} : Pos{g.chunk + std::size_t{1}, 0};
        if (wraps) {
            row = static_cast<std::uint32_t>(L.rowInfo.size());
            widest = L.rowInfo.empty() ? 0.f : L.rowInfo.back().widest;
        } else {
            // What has no width goes on from the last segment that has some.
            auto wide = L.segments.rbegin();
            while (wide != L.segments.rend() && !wide->tab && !hasWidth(L.chunks[wide->chunk], wide->first)) ++wide;
            if (wide != L.segments.rend()) {
                pen0 = wide->x + wide->width;
                join0 = !wide->tab && wide->last + 1 == L.chunks[wide->chunk].stops.size();
            }
            L.rowInfo.clear();
        }
    } else {
        L.rowInfo.clear();
    }
    for (bool firstRow = true; start.ci < nc || (firstRow && !wraps && !L.segments.empty()); ++row) {
        const Pos end = scanRow(start);
        float pen = firstRow ? pen0 : 0.f;
        bool join = firstRow && join0;
        firstRow = false;
        for (std::size_t ci = start.ci; ci < nc && (ci < end.ci || (ci == end.ci && end.si > 0)); ++ci) {
            Chunk& c = L.chunks[ci];
            std::size_t first = ci == start.ci ? start.si : 0;
            std::size_t last = ci == end.ci ? end.si : c.stops.size() - 1;
            if (hasWidth(c, first)) {
                if (join && first == 0) {
                    pen += joinGap;
                    // What has no width stands where the next box begins.
                    for (auto it = L.segments.rbegin(); it != L.segments.rend() && it->row == row; ++it) {
                        if (it->tab || hasWidth(L.chunks[it->chunk], it->first)) break;
                        it->x = pen;
                    }
                }
                join = !c.tab && last + 1 == c.stops.size();
            }
            float lo = 0, hi = 0;
            if (c.tab) {
                // A tab advances to the next tab stop after the pen, from the row's start.
                const float adv = detail::tabAdvance(pen, tabStep);
                c.stops = {{0, 0}, {1, adv}};
                c.width = adv;
                first = 0;
                last = 1;
                hi = adv;
            } else if (first == 0 && last + 1 == c.stops.size()) {
                lo = c.minX;  // a whole chunk: its measured extent
                hi = c.width;
            } else {
                lo = hi = c.stops[first].x;
                for (std::size_t k = first + 1; k <= last; ++k) {
                    lo = std::min(lo, c.stops[k].x);
                    hi = std::max(hi, c.stops[k].x);
                }
            }
            Segment g;
            g.begin = c.begin + c.stops[first].byte;
            g.end = c.begin + c.stops[last].byte;
            g.x = pen;
            g.row = row;
            g.chunk = static_cast<std::uint32_t>(ci);
            g.first = static_cast<std::uint32_t>(first);
            g.last = static_cast<std::uint32_t>(last);
            g.base = lo;
            g.width = hi - lo;
            g.tab = c.tab;
            if (runs && !c.tab) {
                const std::uint32_t a = c.stops[first].byte, b = c.stops[last].byte;
                for (auto [it, e] = runs->equal_range(runKey(c.hash, a, b)); it != e; ++it) {
                    if (it->second.hash != c.hash || it->second.a != a || it->second.b != b) continue;
                    g.run = it->second.run;
                    g.atlasGeneration = it->second.atlasGeneration;
                    break;
                }
            }
            pen += g.width;
            L.segments.push_back(std::move(g));
            ++stats.segmentsBuilt;
        }
        widest = std::max(widest, pen);
        // Kept nondecreasing (a running maximum), so a prefix of rows is found by binary search.
        L.rowInfo.push_back({std::max(scanEnd, L.rowInfo.empty() ? std::size_t{0} : L.rowInfo.back().scanEnd), widest});
        start = end;
    }
    L.rows = static_cast<std::uint32_t>(std::max<std::size_t>(1, L.rowInfo.size()));
    L.width = widest;
    L.wrapWidth = width;
    if (wraps) ++stats.wrapLinesMeasured;
    else maxWidth = std::max(maxWidth, widest);
}

void TextEdit::Impl::rewrap(LineLayout& L, float width) {
    detail::RunCache runs;
    saveRuns(L, runs);
    L.segments.clear();
    L.rowInfo.clear();
    wrapLayout(L, std::isnan(width) ? wrapWidth() : width, &runs);
}

detail::LineLayout& TextEdit::Impl::layout(std::size_t line) {
    line = std::min(line, layouts.size() - 1);
    LineLayout* L = layouts[line].get();
    if (!L || L->dirtyFrom != LineLayout::kClean) layoutLine(line);
    L = layouts[line].get();
    // A folded start line wraps short of the edge, keeping room for its box.
    if (const float w = lineWrapWidth(line); L->wrapWidth != w) rewrap(*L, w);
    // Unwrapped, the box counts in the content's width.
    if (!wrapOn && foldedStart(line)) maxWidth = std::max(maxWidth, L->width + foldExtent());
    L->lastUsed = stamp;
    return *L;
}

void TextEdit::Impl::layoutRows(std::pair<std::size_t, std::size_t> r) {
    if (r.first >= r.second) return;
    const std::size_t firstLine = rows.lineAtRow(r.first).first;
    const std::size_t lastLine = rows.lineAtRow(r.second - 1).first;
    for (std::size_t line = firstLine; line <= lastLine && line < layouts.size(); ++line) {
        if (rows.rows(line) == 0) continue;
        // The rows stay as the map has them here (placeContent): a difference is settled by
        // the next arrange.
        if (shown(line).rows != rows.rows(line)) rowsPending = true;
    }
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
    // The per-line tables are gap buffers: the changes of one applyEdits, emitted from the last to
    // the first, move each entry about twice in all.
    if (added > removed) {
        const std::size_t n = added - removed;
        rows.insertLines(at + 1, n, 1);
        estimated.insert(at + 1, n, 0);
        if (!lineBytes.empty()) lineBytes.insert(at + 1, n, 0);
        layouts.insert(at + 1, n);
    } else if (removed > added) {
        const std::size_t n = removed - added;
        rows.eraseLines(at + 1, n);
        const std::size_t ef = std::min(at + 1, estimated.size()), et = std::min(at + 1 + n, estimated.size());
        for (std::size_t i = ef; i < et; ++i) estimatedCount -= estimated[i];
        estimated.erase(ef, et - ef);
        if (!lineBytes.empty()) lineBytes.erase(at + 1, n);
        for (std::size_t i = at + 1; i < at + 1 + n; ++i) drop(i);
        layouts.erase(at + 1, n);
    }
    // The changed lines' lengths, for their estimates.
    if (!lineBytes.empty()) {
        for (std::size_t i = at; i <= at + added && i < lineBytes.size(); ++i) {
            lineBytes[i] = static_cast<std::uint32_t>(
                std::min<std::size_t>(doc->lineLength(i), std::numeric_limits<std::uint32_t>::max()));
            ++stats.lineLengthsRead;
        }
    }
    for (std::size_t i = at + 1; i <= at + added; ++i) drop(i);
    if (at < layouts.size() && layouts[at])
        layouts[at]->dirtyFrom = std::min(layouts[at]->dirtyFrom, c.before.start.column);
    // Wrapped: the changed lines' rows are estimates until measured (the first keeps its count,
    // the others get the byte estimate).
    if (wrapOn) {
        for (std::size_t i = at; i <= at + added && i < estimated.size(); ++i) {
            if (i > at && rows.rows(i) > 0) rows.setRows(i, estimateRows(i));
            if (!estimated[i]) {
                estimated[i] = 1;
                ++estimatedCount;
            }
        }
    }
}

void TextEdit::Impl::shape(detail::Segment& g, std::size_t line, std::uint16_t family) {
    Context* ctx = self.context();
    if (!ctx || g.tab) return;
    // Only the segment's bytes (its ends are code-point boundaries).
    lineBuf = doc->text({{line, g.begin}, {line, g.end}});
    stats.textBytesRead += lineBuf.size();
    shapeBytes(g, lineBuf, family);
}

void TextEdit::Impl::shapeBytes(detail::Segment& g, std::string_view bytes, std::uint16_t family) {
    Context* ctx = self.context();
    if (!ctx || g.tab) return;
    g.atlasGeneration = ctx->fonts().atlasGeneration();
    g.run = ctx->textCache().shape(ctx->fonts(), bytes, keyFont(family), keySize, keyScale, keyOptions());
    ++stats.segmentsShaped;
}

// ---- rows: estimates, refinement, anchoring ---------------------------------------------------

float TextEdit::Impl::wrapWidth() const { return wrapOn && std::isfinite(keyWrap) ? keyWrap : kNoWrap; }

void TextEdit::Impl::readLineBytes() {
    const std::size_t n = doc->lineCount();
    std::vector<std::uint32_t> v(n);
    for (std::size_t i = 0; i < n; ++i)
        v[i] = static_cast<std::uint32_t>(
            std::min<std::size_t>(doc->lineLength(i), std::numeric_limits<std::uint32_t>::max()));
    stats.lineLengthsRead += n;
    lineBytes.assign(std::move(v));
}

std::uint32_t TextEdit::Impl::estimateRows(std::size_t line) {
    std::size_t bytes = 0;
    if (line < lineBytes.size()) {
        bytes = lineBytes[line];
    } else {
        bytes = doc->lineLength(line);
        ++stats.lineLengthsRead;
    }
    const double most = std::min<double>(static_cast<double>(bytes) + 1, std::numeric_limits<std::uint32_t>::max());
    if (!(keyWrap > 0)) return static_cast<std::uint32_t>(most);
    const double est =
        std::ceil(static_cast<double>(bytes) * 0.6 * static_cast<double>(self.style().fontSize) / keyWrap);
    return static_cast<std::uint32_t>(std::clamp(std::isfinite(est) ? est : most, 1.0, most));
}

void TextEdit::Impl::estimateAll() {
    const std::size_t n = doc->lineCount();
    if (lineBytes.size() != n) readLineBytes();
    std::vector<std::uint32_t> v(n);
    estimated.assign(n, 1);
    estimatedCount = n;
    for (std::size_t i = 0; i < n; ++i) {
        if (i < rows.lineCount() && rows.rows(i) == 0) {
            estimated[i] = 0;  // hidden lines stay hidden
            --estimatedCount;
            continue;
        }
        v[i] = estimateRows(i);
    }
    rows.assign(std::move(v));
    refineNext = 0;
    rowsChanged = true;
}

void TextEdit::Impl::unwrapAll() {
    const std::size_t n = doc->lineCount();
    std::vector<std::uint32_t> v(n, 1);
    for (std::size_t i = 0; i < n && i < rows.lineCount(); ++i)
        if (rows.rows(i) == 0) v[i] = 0;
    rows.assign(std::move(v));
    estimated.assign(n, 0);
    estimatedCount = 0;
    lineBytes.clear();
    cancelRefine();
    rowsChanged = true;
}

void TextEdit::Impl::setLineRows(std::size_t line, std::uint32_t n) {
    if (line >= rows.lineCount()) return;
    if (line < estimated.size() && estimated[line]) {
        estimated[line] = 0;
        --estimatedCount;
    }
    const std::uint32_t old = rows.rows(line);
    if (old == 0 || old == n) return;
    captureAnchor();
    rows.setRows(line, n);
    rowsChanged = true;
    if (!arranging) self.invalidateLayout();
}

detail::LineLayout& TextEdit::Impl::measured(std::size_t line) {
    LineLayout& L = shown(line);
    setLineRows(line, L.rows);
    return L;
}

void TextEdit::Impl::measureRows(std::pair<std::size_t, std::size_t> r) {
    if (r.first >= r.second) return;
    const std::size_t firstLine = rows.lineAtRow(r.first).first;
    const std::size_t lastLine = rows.lineAtRow(r.second - 1).first;
    for (std::size_t line = firstLine; line <= lastLine && line < layouts.size(); ++line)
        if (rows.rows(line) > 0) measured(line);
}

void TextEdit::Impl::refineBatch() {
    if (!wrapOn || estimatedCount == 0) return;
    syncKey();
    if (layouts.size() != doc->lineCount()) dropLayouts();
    const std::size_t n = std::min(estimated.size(), rows.lineCount());
    std::size_t done = 0;
    for (std::size_t scanned = 0; done < kWrapBatchLines && estimatedCount > 0 && scanned < n; ++scanned) {
        if (refineNext >= n) refineNext = 0;
        const std::size_t line = refineNext++;
        if (!estimated[line]) continue;
        std::uint32_t r = 1;
        if (composeOn(line)) {
            r = composeLayout().rows;
        } else if (line < layouts.size() && layouts[line] && layouts[line]->dirtyFrom == LineLayout::kClean) {
            r = layout(line).rows;
        } else {
            // Stops only: measured and wrapped, never shaped, not kept.
            doc->lineText(line, lineBuf);
            stats.textBytesRead += lineBuf.size();
            LineLayout tmp;
            fillLayout(tmp, lineBuf, nullptr, lineFamilies(line));
            if (const float w = lineWrapWidth(line); tmp.wrapWidth != w) rewrap(tmp, w);
            r = tmp.rows;
        }
        setLineRows(line, r);
        ++done;
    }
}

void TextEdit::Impl::armRefine() {
    Context* ctx = self.context();
    if (!ctx || refineTimer != TimerId::Invalid) return;
    // Cancelled when wrapping stops and in the destructor; the token covers a timer left in a
    // context the editor was taken out of.
    std::weak_ptr<int> token = alive;
    refineTimer = ctx->addTimer(0, [this, token] {
        if (token.expired()) return;
        refineTimer = TimerId::Invalid;
        refineBatch();
        self.invalidateLayout();
    });
}

void TextEdit::Impl::cancelRefine() {
    if (refineTimer == TimerId::Invalid) return;
    if (Context* c = self.context()) c->cancelTimer(refineTimer);
    refineTimer = TimerId::Invalid;
}

void TextEdit::Impl::captureAnchor() {
    if (anchor || !placed) return;
    const float lh = lineHeight();
    if (!(lh > 0)) return;
    const float pending = self.pendingScrollOffset().y;
    const float most = std::max(0.f, self.contentSize().h - self.contentViewportSize().h);
    const float y = std::clamp(std::isfinite(pending) ? pending : 0.f, 0.f, most);
    Anchor a;
    a.baseY = std::isfinite(pending) ? pending : 0.f;
    if (rows.totalRows() == 0) {
        a.dy = y;
        anchor = a;
        return;
    }
    // The first row partly in view (a thousandth of a row absorbs float noise in the offset).
    const double top = y;
    const std::size_t row = std::min(rows.totalRows() - 1, static_cast<std::size_t>(std::floor(top / lh + 1e-3)));
    const auto [line, sub] = rows.lineAtRow(row);
    // The row's first column when its line is laid out as the map counts it; else the line's top.
    std::size_t col = 0, r = 0;
    if (sub > 0 && !composeOn(line) && line < layouts.size() && layouts[line] && layouts[line]->rows > sub) {
        col = rowStartCol(*layouts[line], static_cast<std::uint32_t>(sub));
        r = sub;
    }
    a.pos = {line, col};
    a.dy = static_cast<float>(static_cast<double>(y) - static_cast<double>(rows.firstRow(line) + r) * lh);
    anchor = a;
}

float TextEdit::Impl::resolveAnchor() {
    const Anchor a = *anchor;
    const float lh = lineHeight();
    const TextPosition p = doc->clamp(a.pos);
    const LineLayout& L = measured(p.line);
    const std::uint32_t r = p.column == 0 ? 0 : rowIn(L, snapColumn(L, shownColumn(p.line, p.column)));
    const double top = static_cast<double>(rows.firstRow(p.line) + r) * lh;
    return static_cast<float>(top + a.dy + (self.pendingScrollOffset().y - a.baseY));
}

Vec2 TextEdit::Impl::revealOffset(const Reveal& rv, Vec2 off, float vw, float vh) {
    const Insets pad = padding();
    const float lh = lineHeight();
    std::size_t line = 0, col = 0;
    bool trail = rv.trailing;
    if (rv.preedit && !preedit.empty()) {
        line = composeLineIndex();
        col = composeSpan().first + preeditCursor;
        trail = false;
    } else {
        const TextPosition p = doc->clamp(rv.pos);
        line = p.line;
        col = shownColumn(line, p.column);
    }
    const LineLayout& L = measured(line);
    col = snapColumn(L, col);
    const float x = xOf(L, col, trail);
    const auto y = static_cast<float>(static_cast<double>(rows.firstRow(line) + rowIn(L, col, trail)) * lh);
    // Measured from an offset inside the content: a pending request to follow the tail (FLT_MAX)
    // would swallow the target's position in float rounding.
    const float contentH = static_cast<float>(static_cast<double>(rows.totalRows()) * lh) + pad.top + pad.bottom;
    off.y = std::clamp(std::isfinite(off.y) ? off.y : 0.f, 0.f, std::max(0.f, contentH - vh));
    // And across: an app's setScrollOffset far past the right edge in the same frame.
    const float contentW = maxWidth + kCaretWidth + pad.left + pad.right;
    off.x = std::clamp(std::isfinite(off.x) ? off.x : 0.f, 0.f, std::max(0.f, contentW - vw));
    // The caret's box grown by the padding, as the viewport shows it at `off`, against the viewport.
    if (self.scrollsHorizontally())
        off.x = detail::revealAxis(off.x, 0, vw, x - off.x, kCaretWidth + pad.left + pad.right, rv.align);
    if (self.scrollsVertically())
        off.y = detail::revealAxis(off.y, 0, vh, y - off.y, lh + pad.top + pad.bottom, rv.align);
    return off;
}

void TextEdit::Impl::revealInstant(TextPosition p) {
    reveal = Reveal{doc->clamp(p), false, false, RevealAlign::Nearest, false};
    self.invalidateLayout();
}

void TextEdit::Impl::revealCaret() {
    reveal = Reveal{sels[primary].caret, trailing[primary] != 0, !preedit.empty()};
    self.invalidateLayout();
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
    } else if (composeLine->wrapWidth != wrapWidth()) {
        rewrap(*composeLine);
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
    return xOf(shown(c.line), shownColumn(c.line, c.column), trailing[i] != 0);
}

std::size_t TextEdit::Impl::caretRow(std::size_t i) {
    const std::size_t line = caretLine(i);
    const std::size_t first = rows.firstRow(line);
    // A one-row line needs no layout.
    if (rows.rows(line) <= 1 && !composeOn(line)) return first;
    if (i == primary && !preedit.empty()) return first + rowIn(composeLayout(), composeSpan().first + preeditCursor);
    const TextPosition c = sels[i].caret;
    return first + rowIn(shown(line), shownColumn(line, c.column), trailing[i] != 0);
}

// ---- caret stops of a line --------------------------------------------------------------------

std::size_t TextEdit::Impl::lineLength(const detail::LineLayout& L) {
    return L.segments.empty() ? 0 : L.segments.back().end;
}

std::size_t TextEdit::Impl::snapColumn(const detail::LineLayout& L, std::size_t col) {
    if (L.segments.empty()) return 0;
    col = std::min(col, lineLength(L));
    const Segment& g = L.segments[segmentAt(L, col)];
    return stopByte(L, g, stopIndex(L, g, col - g.begin));
}

std::optional<std::size_t> TextEdit::Impl::nextStop(const detail::LineLayout& L, std::size_t col) {
    if (col >= lineLength(L)) return std::nullopt;
    const Segment& g = L.segments[segmentAt(L, col)];
    const std::size_t i = stopIndex(L, g, col - g.begin);
    return stopByte(L, g, std::min(i + 1, stopCount(g) - 1));
}

std::optional<std::size_t> TextEdit::Impl::prevStop(const detail::LineLayout& L, std::size_t col) {
    if (col == 0 || L.segments.empty()) return std::nullopt;
    col = std::min(col, lineLength(L));
    const Segment& g = L.segments[segmentAt(L, col - 1)];
    const CaretStop* s = stopsOf(L, g);
    const std::size_t target = col - g.begin + s[0].byte;
    // The last stop strictly before col.
    const CaretStop* it = std::lower_bound(s, s + stopCount(g), target,
                                           [](const CaretStop& c, std::size_t v) { return c.byte < v; });
    if (it == s) return g.begin;
    return g.begin + (std::prev(it)->byte - s[0].byte);
}

float TextEdit::Impl::xOf(const detail::LineLayout& L, std::size_t col, bool trailing) {
    if (L.segments.empty()) return 0;
    col = std::min(col, lineLength(L));
    const Segment& g = L.segments[segmentAt(L, col, trailing)];
    return g.x + localX(L, g, col - g.begin);
}

std::size_t TextEdit::Impl::stopAtX(const detail::LineLayout& L, std::uint32_t row, float x) {
    const auto [lo, hi] = rowSegments(L, row);
    std::size_t best = lo < hi ? L.segments[lo].begin : 0;
    float bestD = std::numeric_limits<float>::infinity();
    for (std::size_t i = lo; i < hi; ++i) {
        const Segment& g = L.segments[i];
        // Skip a segment whose span is farther than the best stop found so far.
        const float gap = x < g.x ? g.x - x : x > g.x + g.width ? x - (g.x + g.width) : 0.f;
        if (gap > bestD) continue;
        for (std::size_t k = 0; k < stopCount(g); ++k) {
            const float d = std::abs(g.x + stopX(L, g, k) - x);
            if (d < bestD) {
                bestD = d;
                best = stopByte(L, g, k);
            }
        }
    }
    return best;
}

std::uint32_t TextEdit::Impl::rowIn(const detail::LineLayout& L, std::size_t col, bool trailing) {
    if (L.segments.empty()) return 0;
    return L.segments[segmentAt(L, std::min(col, lineLength(L)), trailing)].row;
}

std::size_t TextEdit::Impl::rowStartCol(const detail::LineLayout& L, std::uint32_t row) {
    const auto [lo, hi] = rowSegments(L, row);
    return lo < hi ? L.segments[lo].begin : row == 0 ? 0 : lineLength(L);
}

std::size_t TextEdit::Impl::rowEndCol(const detail::LineLayout& L, std::uint32_t row) {
    const auto [lo, hi] = rowSegments(L, row);
    return lo < hi ? L.segments[hi - 1].end : row == 0 ? 0 : lineLength(L);
}

float TextEdit::Impl::rowWidth(const detail::LineLayout& L, std::uint32_t row) {
    const auto [lo, hi] = rowSegments(L, row);
    return lo < hi ? L.segments[hi - 1].x + L.segments[hi - 1].width : 0.f;
}

bool TextEdit::Impl::rowBreakAt(const detail::LineLayout& L, std::size_t col) {
    if (L.segments.empty()) return false;
    const std::size_t i = segmentAt(L, col);
    return i > 0 && L.segments[i].begin == col && L.segments[i - 1].row != L.segments[i].row;
}

bool TextEdit::Impl::blankAt(const detail::LineLayout& L, std::size_t col) {
    if (col >= lineLength(L)) return false;
    const Segment& g = L.segments[segmentAt(L, col)];
    const std::size_t k = g.first + stopIndex(L, g, col - g.begin);
    return (L.chunks[g.chunk].flags[k] & Chunk::kBlank) != 0;
}

std::size_t TextEdit::Impl::rowOf(TextPosition p) {
    const std::size_t first = rows.firstRow(p.line);
    // A one-row line needs no layout (an off-screen position lays nothing out).
    if (rows.rows(p.line) <= 1) return first;
    return first + rowIn(layout(p.line), p.column);
}

TextPosition TextEdit::Impl::snap(TextPosition p) {
    p = doc->clamp(p);
    return {p.line, snapColumn(layout(p.line), p.column)};
}

TextEdit::Impl::RowPoint TextEdit::Impl::rowPointAt(Vec2 w) {
    const Rect box = textBox();
    const Vec2 o = origin();
    const float lh = lineHeight();
    const float x = std::clamp(std::isfinite(w.x) ? w.x : box.x, box.x, box.x + box.w);
    const float y = std::clamp(std::isfinite(w.y) ? w.y : box.y, box.y, box.y + box.h);
    const double rowF = lh > 0 ? std::floor((static_cast<double>(y) - o.y) / lh) : 0.0;
    const std::size_t row = std::min(rows.totalRows() - 1, static_cast<std::size_t>(std::max(0.0, rowF)));
    const auto [line, sub] = rows.lineAtRow(row);
    const LineLayout& L = layout(line);
    return {line, static_cast<std::uint32_t>(std::min<std::size_t>(sub, L.rows - 1)), x - o.x};
}

TextPosition TextEdit::Impl::positionAt(Vec2 w, bool* trailingOut) {
    syncKey();
    if (trailingOut) *trailingOut = false;
    if (rows.totalRows() == 0 || layouts.empty()) return {};
    const RowPoint rp = rowPointAt(w);
    const LineLayout& L = layout(rp.line);
    const std::size_t col = stopAtX(L, rp.sub, rp.x);
    if (trailingOut) *trailingOut = rp.sub + 1 < L.rows && col == rowEndCol(L, rp.sub) && rowBreakAt(L, col);
    return {rp.line, col};
}

std::optional<Rect> TextEdit::Impl::rectAt(TextPosition p, bool trail) {
    syncKey();
    if (layouts.empty()) return std::nullopt;
    p = doc->clamp(p);
    const auto [first, last] = visibleRows();
    // Only a line whose rows meet the viewport is laid out.
    const std::size_t lineRow = rows.firstRow(p.line), n = rows.rows(p.line);
    if (n == 0 || lineRow + n <= first || lineRow >= last) return std::nullopt;
    const LineLayout& L = layout(p.line);
    p.column = snapColumn(L, p.column);
    // A trailing caret at a row break is drawn at the end of the earlier row.
    trail = trail && rowBreakAt(L, p.column);
    const std::size_t row = lineRow + rowIn(L, p.column, trail);
    if (row < first || row >= last) return std::nullopt;
    const Vec2 o = origin();
    const float lh = lineHeight();
    const float y = o.y + static_cast<float>(static_cast<double>(row) * lh);
    if (trail) return Rect{o.x + xOf(L, p.column, true), y, kCaretWidth, lh};
    const float x0 = xOf(L, p.column);
    if (const auto next = nextStop(L, p.column)) {
        const float x1 = xOf(L, *next, true);
        return Rect{o.x + std::min(x0, x1), y, std::abs(x1 - x0), lh};
    }
    return Rect{o.x + x0, y, kCaretWidth, lh};
}

std::pair<std::size_t, std::size_t> TextEdit::Impl::columnsInView(std::size_t line, const LineLayout& L,
                                                                  std::uint32_t sub) {
    if (composeOn(line)) return {0, std::numeric_limits<std::size_t>::max()};
    const Rect box = textBox();
    if (const std::optional<RowInView> v = rowInView(L, sub, self.scrollOffset().x, box.w)) return {v->c0, v->c1};
    const std::size_t end = rowEndCol(L, sub);
    return {end, end};
}

void TextEdit::Impl::columnRects(const LineLayout& L, std::uint32_t sub, std::size_t from, std::size_t to, float y,
                                 std::vector<Rect>& out, bool lineBreak) {
    out.clear();
    if (sub >= L.rows) return;
    const Vec2 o = origin();
    const float lh = lineHeight();
    const std::size_t len = lineLength(L);
    if (lineBreak && sub + 1 == L.rows) out.push_back({o.x + rowWidth(L, sub), y, spaceWidth(), lh});
    if (lineBreak && from >= to) {
        // Only the line break (the range starts at the line's end, or the line is blank).
    } else if (from >= to) {
        if (from >= len) {
            // The line's end: a 4-unit box after its last row's text.
            if (sub + 1 == L.rows) out.push_back({o.x + xOf(L, len, true), y, 4, lh});
            return;
        }
        from = snapColumn(L, from);
        to = nextStop(L, from).value_or(len);
    }
    const auto [lo, hi] = rowSegments(L, sub);
    for (std::size_t i = lo; i < hi; ++i) {
        const Segment& g = L.segments[i];
        if (g.end <= from || g.begin >= to) continue;
        const float xa = g.x + localX(L, g, std::max(from, g.begin) - g.begin);
        const float xb = g.x + localX(L, g, std::min(to, g.end) - g.begin);
        if (xa != xb) out.push_back({o.x + std::min(xa, xb), y, std::abs(xb - xa), lh});
    }
    // Touching rects join.
    std::sort(out.begin(), out.end(), [](const Rect& a, const Rect& b) { return a.x < b.x; });
    std::size_t n = 0;
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (n > 0 && out[i].x <= out[n - 1].x + out[n - 1].w + 0.01f) {
            Rect& m = out[n - 1];
            m.w = std::max(m.x + m.w, out[i].x + out[i].w) - m.x;
            continue;
        }
        out[n++] = out[i];
    }
    out.resize(n);
}

// ---- measure, arrange, place --------------------------------------------------------------------

void TextEdit::Impl::prepareArrange(Rect r) {
    flushSels();
    ScopedFlag inArrange(arranging, true);  // before syncKey: a key change here is arranged now
    syncKey();
    if (layouts.size() != doc->lineCount()) dropLayouts();
    ++stamp;
    const Insets pad = padding();
    const float lh = lineHeight();
    // The content viewport: the wrap width and the reveals leave a scrollbar gutter's room alone.
    const Size cv = self.contentViewportFor({r.w, r.h});
    const float vw = cv.w, vh = cv.h;
    const float boxW = std::max(0.f, vw - pad.left - pad.right), boxH = std::max(0.f, vh - pad.top - pad.bottom);
    bool changed = false;
    // Wrapping turned on or off, or a new width: every count becomes an estimate (or 1).
    const bool wantWrap = wrap == WrapMode::Viewport;
    if (wantWrap != wrapOn || (wantWrap && boxW != keyWrap)) {
        captureAnchor();
        wrapOn = wantWrap;
        keyWrap = wantWrap ? boxW : kUnset;
        if (wantWrap) estimateAll();
        else unwrapAll();
        if (!wantWrap) maxWidth = 0;  // measured again as lines are laid out unwrapped
        changed = true;
    }
    // The visible lines measured exactly (at most three passes: measuring can change which lines
    // are visible), the anchor put back, then any reveal.
    // A view without a height cannot place a reveal: it waits for an arrange that can.
    const std::optional<Reveal> rv = vh > 0 ? std::exchange(reveal, std::nullopt) : std::nullopt;
    Vec2 off = self.pendingScrollOffset();
    Vec2 anchored = off;  // the offset before the reveal (an animated reveal starts there)
    for (int pass = 0; pass < 3; ++pass) {
        rowsChanged = false;
        Vec2 o = self.pendingScrollOffset();
        if (anchor) o.y = resolveAnchor();
        anchored = o;
        if (rv) o = revealOffset(*rv, o, vw, vh);
        const float contentH = static_cast<float>(static_cast<double>(rows.totalRows()) * lh) + pad.top + pad.bottom;
        const float y = std::clamp(std::isfinite(o.y) ? o.y : 0.f, 0.f, std::max(0.f, contentH - vh));
        measureRows(visibleRows(y, boxH));
        off = o;
        changed = changed || rowsChanged;
        if (!rowsChanged) break;
    }
    if (rv && rv->animate) {
        // revealPosition: animated by ScrollArea::arrange under smooth scrolling.
        if (anchor) self.setArrangeOffset(anchored);
        self.setArrangeReveal(off);
    } else {
        if (rv) self.stopScrollAnimation();  // a caret reveal wins over a running animation
        if (anchor || rv) self.setArrangeOffset(off);
    }
    anchor.reset();
    placed = true;
    if (wrapOn && estimatedCount > 0) armRefine();
    // measure() follows the row count when the height is not fixed in lines.
    if (changed && (maxLines == 0 || maxLines > minLines)) {
        measureStale = true;
        self.requestAfterLayout();
    }
}

void TextEdit::Impl::paint(Painter& p) {
    flushSels();
    Context* ctx = self.context();
    const Rect box = textBox();
    if (!ctx || !(box.h > 0) || layouts.empty()) return;
    syncKey();
    if (layouts.size() != doc->lineCount()) dropLayouts();
    // A gutter as wide as the editor leaves the text box no width: the gutter alone.
    if (!(box.w > 0)) {
        const auto [first, last] = visibleRows();
        paintGutter(p, first, last);
        return;
    }
    ++stamp;
    const float s = p.scale();
    const float lh = lineHeight();
    const Vec2 o = origin();
    const Vec2 off = self.scrollOffset();
    const Color fg = self.style().foreground;
    // The boxes of parts "selection" (slot 2), "current-line" (4), "find-match" (5) and
    // "find-current" (6): each rect a skin or a fill.
    const Style& selSt = self.partStyle(1);
    const Color hint = self.partStyle(2).foreground;
    const Style& curSt = self.partStyle(3);
    const Style& matchSt = self.partStyle(4);
    const Style& currentSt = self.partStyle(5);
    auto partBox = [&](detail::PartSlot slot, Rect r, const Style& st) {
        detail::PartEffects fx(p, self, slot, r, st);
        detail::paintSkinOrFill(p, self, slot, r, st, 0);
    };
    const bool isFocused = self.hasFocus();
    auto rowY = [&](std::size_t row) { return o.y + static_cast<float>(static_cast<double>(row) * lh); };
    p.pushClip(box);
    if (doc->length() == 0 && !placeholder.empty() && hint.a > 0) {
        const auto run = ctx->textCache().shape(ctx->fonts(), placeholder, keyFont(), keySize, keyScale, keyOptions());
        p.glyphRun(*run, o, hint);
    }
    const auto [first, last] = visibleRows();
    const bool composing = !preedit.empty();
    // The selections whose lines meet the visible rows, [selLo, selHi) (sels is sorted and never
    // overlaps): painting never visits the others, however many there are.
    std::size_t selLo = 0, selHi = 0;
    if (first < last) {
        const std::size_t firstLine = rows.lineAtRow(first).first, lastLine = rows.lineAtRow(last - 1).first;
        selLo = static_cast<std::size_t>(
            std::partition_point(sels.begin(), sels.end(),
                                 [&](const TextSelection& x) { return x.range().end.line < firstLine; }) -
            sels.begin());
        selHi = static_cast<std::size_t>(
            std::partition_point(sels.begin() + static_cast<std::ptrdiff_t>(selLo), sels.end(),
                                 [&](const TextSelection& x) { return x.range().start.line <= lastLine; }) -
            sels.begin());
    }
    // Whether selection i's caret line has a row in view (only then is it laid out for its row).
    auto caretLineShown = [&](std::size_t i) {
        const std::size_t line = caretLine(i), top = rows.firstRow(line);
        const std::size_t n = std::max<std::size_t>(rows.rows(line), composeOn(line) ? composeLayout().rows : 0);
        return n > 0 && top < last && top + n > first;
    };
    // The current line: the row of each caret with an empty selection.
    std::vector<std::size_t>& current = paintCurrent;
    current.clear();
    if (isFocused && detail::boxShows(curSt))
        for (std::size_t i = selLo; i < selHi; ++i)
            if (sels[i].empty() && caretLineShown(i)) current.push_back(caretRow(i));
    std::vector<Rect>& rects = paintRects;
    std::vector<Color>& glyphColors = paintGlyphColors;
    rects.clear();
    // The columns [from, to) (as shown) of a row as rects, per segment from its stops.
    auto spanRects = [&](const LineLayout& L, std::size_t lo, std::size_t hi, std::size_t from, std::size_t to,
                         float y) {
        for (std::size_t i = lo; i < hi; ++i) {
            const Segment& g = L.segments[i];
            if (g.end <= from || g.begin >= to) continue;
            const float xa = g.x + localX(L, g, std::max(from, g.begin) - g.begin);
            const float xb = g.x + localX(L, g, std::min(to, g.end) - g.begin);
            if (xa != xb) rects.push_back({o.x + std::min(xa, xb), y, std::abs(xb - xa), lh});
        }
    };
    // The find matches (all on one line each), the current one painted last in its own colour.
    flushFind();
    const std::vector<TextRange>& ms = find.matches;
    const std::optional<std::size_t> currentIndex = ms.empty() ? std::nullopt : currentMatch();
    auto paintMatches = [&](std::size_t line, std::size_t sub, LineLayout& L, float y) {
        if (ms.empty() || sub >= L.rows) return;
        const auto r32 = static_cast<std::uint32_t>(sub);
        auto [lo, hi] = rowSegments(L, r32);
        auto a = std::lower_bound(ms.begin(), ms.end(), TextPosition{line, 0},
                                  [](const TextRange& m, TextPosition q) { return m.start < q; });
        auto b = std::lower_bound(a, ms.end(), TextPosition{line + 1, 0},
                                  [](const TextRange& m, TextPosition q) { return m.start < q; });
        // Only the matches meeting this row's segments in view (the composing line's columns
        // move: all of them).
        if (!composeOn(line)) {
            const std::optional<RowInView> v = rowInView(L, r32, off.x, box.w);
            if (!v) return;
            lo = v->lo;
            hi = v->hi;
            a = std::partition_point(a, b, [&](const TextRange& m) { return m.end.column <= v->c0; });
            b = std::partition_point(a, b, [&](const TextRange& m) { return m.start.column < v->c1; });
        }
        std::optional<TextRange> cur;
        for (auto it = a; it != b; ++it) {
            if (currentIndex && static_cast<std::size_t>(it - ms.begin()) == *currentIndex) {
                cur = *it;
                continue;
            }
            if (!detail::boxShows(matchSt)) continue;
            ++stats.matchesPainted;
            rects.clear();
            spanRects(L, lo, hi, shownColumn(line, it->start.column), shownColumn(line, it->end.column), y);
            for (const Rect& r : rects) partBox(5, r, matchSt);
        }
        if (cur && detail::boxShows(currentSt)) {
            ++stats.matchesPainted;
            rects.clear();
            spanRects(L, lo, hi, shownColumn(line, cur->start.column), shownColumn(line, cur->end.column), y);
            for (const Rect& r : rects) partBox(6, r, currentSt);
        }
    };
    // The spans' looks of each line in view, resolved once per paint (lines ascending; the
    // composing line has none: its columns move).
    std::vector<std::pair<std::size_t, std::vector<detail::StyleRun>>> styled;
    const std::vector<detail::StyleRun> unstyled;
    auto stylesOf = [&](std::size_t line) -> const std::vector<detail::StyleRun>& {
        if (spanLayers.empty()) return unstyled;
        auto it = std::lower_bound(styled.begin(), styled.end(), line,
                                   [](const auto& e, std::size_t v) { return e.first < v; });
        if (it != styled.end() && it->first == line) return it->second;
        it = styled.emplace(it, line, std::vector<detail::StyleRun>{});
        if (!composeOn(line)) resolveSpans(line, it->second, false);
        return it->second;
    };
    const bool spanForegrounds = self.enabled();
    // The decorations meeting the lines in view, with their looks.
    std::vector<ShownLayer> decos;
    std::vector<Rect> decoRects;
    if (first < last && anyDecorations())
        collectDecorations(rows.lineAtRow(first).first, rows.lineAtRow(last - 1).first, decos);
    // Every row's backgrounds first: the current line, the Highlight decorations, the span
    // backgrounds, the find matches, then the selections.
    for (std::size_t row = first; row < last; ++row) {
        const auto [line, sub] = rows.lineAtRow(row);
        LineLayout& L = shown(line);
        const float y = rowY(row);
        if (std::find(current.begin(), current.end(), row) != current.end()) partBox(4, {box.x, y, box.w, lh}, curSt);
        if (!decos.empty() && sub < L.rows) {
            const auto r32 = static_cast<std::uint32_t>(sub);
            paintDecorations(p, decos, DecorationKind::Highlight, line, L, r32, y, columnsInView(line, L, r32),
                             decoRects);
        }
        if (sub < L.rows) {
            const auto [lo, hi] = rowSegments(L, static_cast<std::uint32_t>(sub));
            const std::vector<detail::StyleRun>& looks = stylesOf(line);
            for (std::size_t k = 0; k < looks.size(); ++k) {
                const std::optional<Color> bg = looks[k].background;
                if (!bg || bg->a == 0) continue;
                // Touching runs with the same background (their foregrounds differ) fill as one.
                const std::uint32_t from = looks[k].begin;
                while (k + 1 < looks.size() && looks[k + 1].begin == looks[k].end && looks[k + 1].background == bg) ++k;
                rects.clear();
                spanRects(L, lo, hi, from, looks[k].end, y);
                for (const Rect& r : rects) p.fillRect(r, *bg);
            }
        }
        paintMatches(line, sub, L, y);
        if (!detail::boxShows(selSt) || sub >= L.rows) continue;
        const auto r32 = static_cast<std::uint32_t>(sub);
        const auto [lo, hi] = rowSegments(L, r32);
        // The selections, per segment of the row from its stops, merged where they touch.
        for (std::size_t si = selLo; si < selHi; ++si) {
            // While composing, the preedit takes the primary selection's place.
            if (composing && si == primary) continue;
            const TextRange r = sels[si].range();
            if (r.empty() || line < r.start.line || line > r.end.line) continue;
            const std::size_t from = r.start.line == line ? shownColumn(line, r.start.column) : 0;
            const std::size_t to = r.end.line == line ? shownColumn(line, r.end.column) : lineLength(L);
            rects.clear();
            spanRects(L, lo, hi, from, to, y);
            // A selected line break: one space advance past the end of the line's last row.
            if (r.end.line > line && sub + 1 == L.rows) rects.push_back({o.x + rowWidth(L, r32), y, spaceWidth(), lh});
            std::sort(rects.begin(), rects.end(), [](const Rect& a, const Rect& b) { return a.x < b.x; });
            for (std::size_t i = 0; i < rects.size(); ++i) {
                Rect m = rects[i];
                while (i + 1 < rects.size() && rects[i + 1].x <= m.x + m.w + 0.01f) {
                    m.w = std::max(m.x + m.w, rects[i + 1].x + rects[i + 1].w) - m.x;
                    ++i;
                }
                partBox(2, m, selSt);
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
            if (sub >= L.rows) continue;
            const float y = rowY(row);
            const auto [lo, hi] = rowSegments(L, static_cast<std::uint32_t>(sub));
            const std::vector<detail::StyleRun>& looks = stylesOf(line);
            for (std::size_t i = lo; i < hi; ++i) {
                Segment& g = L.segments[i];
                if (g.tab) continue;
                if (g.x > off.x + box.w || g.x + g.width < off.x) continue;
                const std::uint16_t family = L.chunks[g.chunk].family;
                if (!g.run || g.atlasGeneration != atlas) {
                    if (composed) shapeBytes(g, std::string_view(composeText).substr(g.begin, g.end - g.begin), family);
                    else shape(g, line, family);
                }
                if (!g.run) continue;
                // The span foregrounds meeting the segment colour its glyphs, by cluster byte.
                auto sr = std::partition_point(looks.begin(), looks.end(),
                                               [&](const detail::StyleRun& r) { return r.end <= g.begin; });
                bool coloured = false;
                for (auto it = sr; spanForegrounds && it != looks.end() && it->begin < g.end && !coloured; ++it)
                    coloured = it->foreground.has_value();
                const GlyphRun& run = *g.run;
                if (!coloured || run.clusters.size() != run.dst.size()) {
                    p.glyphRun(run, {o.x + g.x, y}, fg);
                    continue;
                }
                glyphColors.assign(run.dst.size(), fg);
                for (std::size_t k = 0; k < run.dst.size(); ++k) {
                    const std::size_t col = g.begin + run.clusters[k];
                    const auto at = std::partition_point(sr, looks.end(),
                                                         [&](const detail::StyleRun& r) { return r.end <= col; });
                    if (at != looks.end() && at->begin <= col && at->foreground) glyphColors[k] = *at->foreground;
                }
                p.glyphRun(run, {o.x + g.x, y}, std::span<const Color>(glyphColors));
            }
            // The preedit's underline on this row: 1 unit (at least 1 px) along the row's bottom,
            // snapped like the caret.
            if (composed && s > 0) {
                const std::size_t a = composeSpan().first, b = a + preedit.size();
                float xa = std::numeric_limits<float>::infinity(), xb = -xa;
                for (std::size_t i = lo; i < hi; ++i) {
                    const Segment& g = L.segments[i];
                    if (g.end <= a || g.begin >= b) continue;
                    const float u0 = g.x + localX(L, g, std::max(a, g.begin) - g.begin);
                    const float u1 = g.x + localX(L, g, std::min(b, g.end) - g.begin);
                    xa = std::min({xa, u0, u1});
                    xb = std::max({xb, u0, u1});
                }
                const float ox = std::round(o.x * s);
                const float x0 = ox + std::round(xa * s), x1 = ox + std::round(xb * s);
                const float h = std::max(1.f, std::round(kCaretWidth * s));
                const float uy = std::round((y + lh) * s) - h;
                if (x1 > x0) p.fillRect({x0 / s, uy / s, (x1 - x0) / s, h / s}, fg);
            }
        }
    }
    // Then the decorations drawn over the text, row by row: Box, Underline, Squiggle, Strike.
    if (!decos.empty()) {
        for (std::size_t row = first; row < last; ++row) {
            const auto [line, sub] = rows.lineAtRow(row);
            const LineLayout& L = shown(line);
            if (sub >= L.rows) continue;
            const auto r32 = static_cast<std::uint32_t>(sub);
            const std::pair<std::size_t, std::size_t> cols = columnsInView(line, L, r32);
            for (const DecorationKind kind :
                 {DecorationKind::Box, DecorationKind::Underline, DecorationKind::Squiggle, DecorationKind::Strike})
                paintDecorations(p, decos, kind, line, L, r32, rowY(row), cols, decoRects);
        }
    }
    // The boxes after folded lines.
    paintFoldBoxes(p, first, last);
    // The carets, snapped to physical pixels as Painter::glyphRun places glyphs.
    if (isFocused && caretOn && fg.a > 0 && s > 0) {
        for (std::size_t i = selLo; i < selHi; ++i) {
            // The primary caret shows inside the preedit while composing.
            if (!caretLineShown(i)) continue;
            const std::size_t row = caretRow(i);
            if (row < first || row >= last) continue;
            const float x = caretX(i);
            const float px = std::round(o.x * s) + std::round(x * s);
            const float py = std::round(rowY(row) * s);
            const float w = std::max(1.f, std::round(kCaretWidth * s));
            const float h = std::max(1.f, std::round(lh * s));
            p.fillRect({px / s, py / s, w / s, h / s}, fg);
        }
    }
    // The drop caret of a text drag over the editor: the caret's look, shown without focus.
    if (dropAt && fg.a > 0 && s > 0) {
        if (const std::optional<Rect> r = rectAt(*dropAt)) {
            const float px = std::round(r->x * s);
            const float py = std::round(r->y * s);
            const float w = std::max(1.f, std::round(kCaretWidth * s));
            const float h = std::max(1.f, std::round(lh * s));
            p.fillRect({px / s, py / s, w / s, h / s}, fg);
        }
    }
    p.popClip();
    paintGutter(p, first, last);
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
            static_cast<float>(static_cast<double>(d.rows.totalRows()) * d.lineHeight()) + pad.top + pad.bottom};
}

void TextEdit::placeContent(Rect contentBox) {
    Impl& d = *impl_;
    d.syncKey();
    if (d.layouts.size() != d.doc->lineCount()) d.dropLayouts();
    ++d.stamp;
    const Rect v = bounds();
    const Insets pad = d.padding();
    const float boxH = std::max(0.f, contentViewportSize().h - pad.top - pad.bottom);
    // Lays out the visible lines; a line whose rows differ from the map's (an estimate met by a
    // scroll) is measured by a second layout round.
    d.layoutRows(d.visibleRows(v.y - contentBox.y, boxH));
    if (d.rowsPending) requestAfterLayout();
    // visibleLinesChanged is owed (emitted after the layout pass).
    if (d.visibleForce || d.visibleLines() != d.visibleReported) requestAfterLayout();
    // A line wider than the content measured: the content grows in a second layout round.
    if (!d.wrapOn && d.maxWidth + kCaretWidth + pad.left + pad.right > contentBox.w + 0.01f) {
        d.widthGrew = true;
        requestAfterLayout();
    }
    // The find bar: over the viewport's top-right corner, not scrolled.
    if (TextFindBar* bar = d.find.bar; bar && bar->visible()) {
        constexpr float kInf = std::numeric_limits<float>::infinity();
        const float avail = std::max(0.f, v.w - 2 * kFindBarMargin);
        const float w = std::min(avail, std::max(kFindBarWidth, bar->measureCached({avail, kInf}).w));
        const float h = bar->measureCached({w, kInf}).h;
        bar->arrangeCached({v.x + v.w - kFindBarMargin - w, v.y + kFindBarMargin, w, h});
    }
    // viewChanged and the tracked popups' re-placement are owed when the text may have moved; the
    // context menu is built after the first layout in a window.
    d.checkView();
    // The touch selection follows the text (its handles and bar are placed from afterLayout).
    if (d.viewOwed || !d.menu || !contextMenu() || d.hoverDue || d.hoverEndOwed || (d.touchSel && d.touchSel->active()))
        requestAfterLayout();
}

void TextEdit::afterLayout() {
    Impl& d = *impl_;
    const bool grew = std::exchange(d.widthGrew, false);
    const bool pending = std::exchange(d.rowsPending, false);
    const bool stale = std::exchange(d.measureStale, false);
    const bool foldsOwed = std::exchange(d.foldsPending, false);
    if (grew || pending || stale) invalidateLayout();
    // The visible lines are reported after ScrollArea's scrolled, unless its handler removed
    // this editor.
    const std::pair<std::size_t, std::size_t> vis = d.visibleLines();
    const bool report = std::exchange(d.visibleForce, false) || vis != d.visibleReported;
    d.visibleReported = vis;
    const std::weak_ptr<int> token = d.alive;
    ScrollArea::afterLayout();
    // A selection or an edit unfolded a region: foldsChanged after visibleLinesChanged, also
    // when its handler throws (then before the exception propagates).
    try {
        if (report && !token.expired()) visibleLinesChanged.emit(vis.first, vis.second);
    } catch (...) {
        if (foldsOwed && !token.expired()) foldsChanged.emit();
        if (!token.expired()) requestAfterLayout();  // the popups' part below is still owed
        throw;
    }
    if (foldsOwed && !token.expired()) foldsChanged.emit();
    // The tracked popups, the hover and viewChanged (text_edit_popups.cpp).
    if (!token.expired()) d.popupsAfterLayout(token);
    // The touch selection follows the text; a selection the handles no longer fit (collapsed or
    // split by an edit from elsewhere, a host's public cut) hides them.
    if (token.expired() || !d.touchSel) return;
    d.flushSels();
    if (d.touchSel->handlesShown() && !d.holdDrag && (d.sels.size() != 1 || d.sels[d.primary].empty()))
        d.hideTouch();
    d.touchSel->relayout();
}

void TextEdit::paintContent(Painter& p) { impl_->paint(p); }

TextPosition TextEdit::positionAt(Vec2 windowPoint) const { return impl_->positionAt(windowPoint); }

std::optional<Rect> TextEdit::rectAt(TextPosition p, bool trailing) const { return impl_->rectAt(p, trailing); }

std::optional<TextInputArea> TextEdit::textInputArea() const {
    Impl& d = *impl_;
    d.flushSels();
    d.syncKey();
    if (d.layouts.size() != d.doc->lineCount()) d.dropLayouts();
    if (d.layouts.empty()) return std::nullopt;
    const Rect box = d.textBox();
    const Vec2 o = d.origin();
    const float lh = d.lineHeight();
    const std::size_t row = d.caretRow(d.primary);
    const float x = d.caretX(d.primary);
    return TextInputArea{{box.x, o.y + static_cast<float>(static_cast<double>(row) * lh), box.w, lh}, o.x + x - box.x};
}

float TextEdit::lineHeight() const { return impl_->lineHeight(); }

}  // namespace wb
