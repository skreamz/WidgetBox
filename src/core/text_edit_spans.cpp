// TextEdit: styled ranges (span classes, layers, their looks and their mapping through edits) and
// the visible lines for lazy producers.
#include <algorithm>
#include <stdexcept>
#include <utility>

#include "text_edit_detail.hpp"

namespace wb::detail {

// ---- span storage -----------------------------------------------------------------------------

namespace {

// The class whose capacity is the smallest at least n (n <= kMaxSpansPerLine).
std::size_t spanClassFor(std::size_t n) {
    return static_cast<std::size_t>(std::lower_bound(kSpanCapacities.begin(), kSpanCapacities.end(), n) -
                                    kSpanCapacities.begin());
}

}  // namespace

void SpanStore::release() {
    lines_.release();
    std::vector<TextSpan>().swap(pool_);
    freeHeads_ = emptyHeads();
    live_ = 0;
}

void SpanStore::freeBlock(SpanRef& r) {
    if (r.capacity == 0) return;
    std::uint32_t& head = freeHeads_[spanClassFor(r.capacity)];
    pool_[r.offset].begin = head;
    head = r.offset;
    live_ -= r.count;
    r = {};
}

SpanStore::SpanRef SpanStore::allocate(std::size_t n) {
    const std::size_t cls = spanClassFor(n);
    const std::uint16_t cap = kSpanCapacities[cls];
    if (std::uint32_t& head = freeHeads_[cls]; head != kNoBlock) {
        const std::uint32_t at = head;
        head = pool_[at].begin;
        return {at, 0, cap};
    }
    const std::size_t size = pool_.size();
    if (size + cap >= kNoBlock) return {};  // (about 50 GB of spans)
    // Explicit growth (not the vector's doubling), so the bytes per line are the same on every
    // standard library.
    if (size + cap > pool_.capacity()) pool_.reserve(std::max<std::size_t>(size + cap, size + size / 8 + 64));
    pool_.resize(size + cap);
    return {static_cast<std::uint32_t>(size), 0, cap};
}

void SpanStore::set(std::size_t i, std::span<const TextSpan> spans) {
    const std::size_t n = std::min(spans.size(), TextEdit::kMaxSpansPerLine);
    SpanRef& r = lines_[i];
    if (n > r.capacity || n == 0) {
        freeBlock(r);
        if (n == 0) return;
        r = allocate(n);
        if (r.capacity == 0) return;
    }
    std::copy_n(spans.begin(), n, pool_.begin() + r.offset);
    live_ = live_ - r.count + n;
    r.count = static_cast<std::uint16_t>(n);
}

void SpanStore::eraseLines(std::size_t at, std::size_t n) {
    at = std::min(at, lines_.size());
    n = std::min(n, lines_.size() - at);
    for (std::size_t i = at; i < at + n; ++i) freeBlock(lines_[i]);
    lines_.erase(at, n);
}

void SpanStore::compactIfSparse() {
    if (live_ == 0) {
        // Every slot is empty (a line without spans holds no block).
        if (pool_.capacity() > 0) {
            std::vector<TextSpan>().swap(pool_);
            freeHeads_ = emptyHeads();
        }
        return;
    }
    const std::size_t unused = pool_.size() - live_;
    if (unused <= pool_.size() / 2 || unused < lines_.size() / 8) return;
    if (compactions_) ++*compactions_;
    std::size_t used = 0;
    for (std::size_t i = 0; i < lines_.size(); ++i)
        if (const std::uint16_t c = lines_[i].count; c > 0) used += kSpanCapacities[spanClassFor(c)];
    std::vector<TextSpan> next;
    next.reserve(used + used / 8);
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        SpanRef& r = lines_[i];
        if (r.count == 0) continue;
        const std::uint16_t cap = kSpanCapacities[spanClassFor(r.count)];
        const auto at = static_cast<std::uint32_t>(next.size());
        const auto from = pool_.begin() + r.offset;
        next.insert(next.end(), from, from + r.count);
        next.resize(at + cap);
        r = {at, r.count, cap};
    }
    pool_ = std::move(next);
    freeHeads_ = emptyHeads();
}

}  // namespace wb::detail

namespace wb {

using detail::FamilyRun;
using detail::StyleRun;

// ---- looks ------------------------------------------------------------------------------------

std::uint16_t TextEdit::Impl::internFamily(const SpanFace& family) const {
    if (family == SpanFace{}) return 0;
    for (std::size_t i = 1; i < spanFamilies.size(); ++i)
        if (spanFamilies[i] == family) return static_cast<std::uint16_t>(i);
    // Families come from theme rules and overrides (a handful); past the id space they paint in
    // the TextEdit's own.
    if (spanFamilies.size() > 0xFFFF) return 0;
    spanFamilies.push_back(family);
    return static_cast<std::uint16_t>(spanFamilies.size() - 1);
}

bool TextEdit::Impl::refreshLooks() {
    const Theme& th = self.theme();
    if (looksValid && lookTheme == &th && lookGeneration == th.generation() && spanLooks.size() == spanClasses.size())
        return false;
    const Style base = th.resolve("TextSpan", "", {});
    std::vector<SpanLook> next(spanClasses.size());
    bool families = false;
    for (std::size_t cls = 1; cls < spanClasses.size(); ++cls) {
        const Style st = th.resolve("TextSpan", spanClasses[cls], {});
        SpanLook& lk = next[cls];
        // A field equal to the class-less rule's counts as unset.
        if (st.foreground != base.foreground) lk.foreground = st.foreground;
        if (st.background != base.background) lk.background = st.background;
        SpanFace face;
        if (st.fontFamily != base.fontFamily) face.family = st.fontFamily;
        if (st.fontWeight != base.fontWeight) face.weight = st.fontWeight;
        if (st.fontItalic != base.fontItalic) face.italic = st.fontItalic;
        if (cls < spanOverrides.size() && spanOverrides[cls]) {
            const TextSpanStyle& o = *spanOverrides[cls];
            if (o.foreground) lk.foreground = o.foreground;
            if (o.background) lk.background = o.background;
            if (o.fontFamily) face.family = *o.fontFamily;
            if (o.fontWeight) face.weight = *o.fontWeight;
            if (o.fontItalic) face.italic = *o.fontItalic;
        }
        lk.family = internFamily(face);
        families = families || lk.family != 0;
    }
    // Only a class that existed before can have been laid out with another family.
    bool changed = false;
    for (std::size_t i = 0; i < std::min(next.size(), spanLooks.size()); ++i)
        changed = changed || next[i].family != spanLooks[i].family;
    spanLooks = std::move(next);
    anyFamily = families;
    lookTheme = &th;
    lookGeneration = th.generation();
    looksValid = true;
    return changed;
}

void TextEdit::Impl::ensureLooks() {
    if (refreshLooks()) {
        familiesStale = true;  // the next syncKey drops every layout
        self.invalidateLayout();
    }
}

void TextEdit::Impl::resolveSpans(std::size_t line, std::vector<StyleRun>& out, bool familyOnly) const {
    out.clear();
    struct Ref {
        const TextSpan* span;
        const SpanLook* look;
    };
    std::vector<Ref> refs;
    std::vector<std::uint32_t> cuts;
    // In ascending precedence: the later a span here, the more it wins.
    for (const std::uint16_t index : layerOrder) {
        const SpanLayer& layer = spanLayers[index];
        if (line >= layer.spans.size()) continue;
        for (const TextSpan& sp : layer.spans.line(line)) {
            if (sp.cls >= spanLooks.size()) continue;
            const SpanLook& lk = spanLooks[sp.cls];
            const bool used = familyOnly ? lk.family != 0 : (lk.foreground || lk.background || lk.family != 0);
            if (!used) continue;
            refs.push_back({&sp, &lk});
            cuts.push_back(sp.begin);
            cuts.push_back(sp.end);
        }
    }
    if (refs.empty()) return;
    std::sort(cuts.begin(), cuts.end());
    cuts.erase(std::unique(cuts.begin(), cuts.end()), cuts.end());
    std::vector<StyleRun> runs(cuts.size() - 1);
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        runs[i].begin = cuts[i];
        runs[i].end = cuts[i + 1];
    }
    // Each span sets its fields over the runs it covers, field by field; the face's family, weight
    // and italic each count as a field of their own.
    std::vector<SpanFace> faces(runs.size());
    for (const Ref& r : refs) {
        auto i = static_cast<std::size_t>(std::lower_bound(cuts.begin(), cuts.end(), r.span->begin) - cuts.begin());
        for (; i < runs.size() && runs[i].begin < r.span->end; ++i) {
            if (!familyOnly) {
                if (r.look->foreground) runs[i].foreground = r.look->foreground;
                if (r.look->background) runs[i].background = r.look->background;
            }
            if (r.look->family == 0 || r.look->family >= spanFamilies.size()) continue;
            const SpanFace& f = spanFamilies[r.look->family];
            if (!f.family.empty()) faces[i].family = f.family;
            if (f.weight) faces[i].weight = f.weight;
            if (f.italic) faces[i].italic = f.italic;
        }
    }
    for (std::size_t i = 0; i < runs.size(); ++i) runs[i].family = internFamily(faces[i]);
    // Runs that set nothing go; touching runs with the same look join.
    for (StyleRun& r : runs) {
        if (!r.foreground && !r.background && r.family == 0) continue;
        if (!out.empty()) {
            StyleRun& prev = out.back();
            if (prev.end == r.begin && prev.foreground == r.foreground && prev.background == r.background &&
                prev.family == r.family) {
                prev.end = r.end;
                continue;
            }
        }
        out.push_back(r);
    }
}

std::vector<FamilyRun> TextEdit::Impl::lineFamilies(std::size_t line) const {
    std::vector<FamilyRun> out;
    if (!anyFamily) return out;
    std::vector<StyleRun> runs;
    resolveSpans(line, runs, true);
    for (const StyleRun& r : runs) out.push_back({r.begin, r.end, r.family});
    return out;
}

void TextEdit::Impl::relayoutLine(std::size_t line) {
    ++viewGen;  // the line's clusters may move (another family)
    if (line < layouts.size() && layouts[line]) layouts[line]->dirtyFrom = 0;
    // Wrapped: its rows are an estimate until measured again (shown, or by the refine timer).
    if (wrapOn && line < estimated.size() && !estimated[line] && rows.rows(line) > 0) {
        estimated[line] = 1;
        ++estimatedCount;
    }
    self.invalidateLayout();
}

// ---- mapping ----------------------------------------------------------------------------------

void TextEdit::Impl::mapSpans(const TextChange& c) {
    const TextRange& b = c.before;
    const std::size_t at = b.start.line, endLine = b.end.line;
    const std::size_t removed = endLine - at, added = c.after.end.line - c.after.start.line;
    // A position on the change's last line after it, moved with the text.
    auto shifted = [&](TextPosition p) {
        return TextPosition{c.after.end.line, c.after.end.column + (p.column - b.end.column)};
    };
    // A span's start: an insertion at it moves it; inside a removed range it goes to the change's
    // end (the inserted text is not part of it).
    auto mapBegin = [&](TextPosition p) {
        if (p < b.start) return p;
        if (p >= b.end) return shifted(p);
        return c.after.end;
    };
    // A span's end: an insertion at it leaves it; inside a removed range it goes to the start.
    auto mapEnd = [&](TextPosition p) {
        if (p <= b.start) return p;
        if (p >= b.end) return shifted(p);
        return c.after.start;
    };
    for (SpanLayer& layer : spanLayers) {
        detail::SpanStore& store = layer.spans;
        if (store.empty() || endLine >= store.size()) continue;
        const auto onFirst = store.line(at);
        spanScratchFirst.assign(onFirst.begin(), onFirst.end());
        spanScratchLast.clear();
        if (endLine != at) {
            const auto onLast = store.line(endLine);
            spanScratchLast.assign(onLast.begin(), onLast.end());
        }
        // The change's lines now: inserted lines get none, removed lines' spans are gone (line at
        // keeps its block for its new spans).
        for (std::size_t i = at + 1; i <= endLine; ++i) store.clearLine(i);
        if (added > removed) store.insertLines(at + 1, added - removed);
        else if (removed > added) store.eraseLines(at + 1, removed - added);
        spanScratchTop.clear();
        spanScratchBottom.clear();
        std::vector<TextSpan>& top = spanScratchTop;
        std::vector<TextSpan>& bottom = added == 0 ? spanScratchTop : spanScratchBottom;
        auto place = [&](const TextSpan& sp, std::size_t line) {
            const TextPosition s0 = mapBegin({line, sp.begin}), e0 = mapEnd({line, sp.end});
            ++stats.spansMapped;
            if (!(s0 < e0)) return;
            if (s0.line == e0.line) {
                (s0.line == at ? top : bottom)
                    .push_back({static_cast<std::uint32_t>(s0.column), static_cast<std::uint32_t>(e0.column), sp.cls});
                return;
            }
            // Across a line break the change inserted: cut in two, without the inserted text.
            if (s0.column < b.start.column)
                top.push_back({static_cast<std::uint32_t>(s0.column), static_cast<std::uint32_t>(b.start.column), sp.cls});
            if (c.after.end.column < e0.column)
                bottom.push_back(
                    {static_cast<std::uint32_t>(c.after.end.column), static_cast<std::uint32_t>(e0.column), sp.cls});
        };
        for (const TextSpan& sp : spanScratchFirst) place(sp, at);
        for (const TextSpan& sp : spanScratchLast) place(sp, endLine);
        // (A join past kMaxSpansPerLine keeps the first ones.)
        store.set(at, spanScratchTop);
        if (added > 0) store.set(at + added, spanScratchBottom);
        store.compactIfSparse();
    }
}

void TextEdit::Impl::clearAllSpans() {
    for (SpanLayer& layer : spanLayers) layer.spans.release();
    ++spanGeneration;
}

// ---- public API -------------------------------------------------------------------------------

std::uint16_t TextEdit::spanClass(std::string_view name) {
    Impl& d = *impl_;
    if (name.empty()) return 0;
    const std::string key(name);
    if (const auto it = d.classIds.find(key); it != d.classIds.end()) return it->second;
    if (d.spanClasses.size() > 0xFFFF) throw std::length_error("TextEdit::spanClass: more than 65535 classes");
    const auto id = static_cast<std::uint16_t>(d.spanClasses.size());
    d.spanClasses.push_back(key);
    d.spanOverrides.emplace_back();
    d.classIds.emplace(key, id);
    d.looksValid = false;
    return id;
}

std::string_view TextEdit::spanClassName(std::uint16_t cls) const {
    const Impl& d = *impl_;
    return cls < d.spanClasses.size() ? std::string_view(d.spanClasses[cls]) : std::string_view{};
}

namespace {
// Layer ids are the index plus one, so Invalid (0) names no layer (it maps to SIZE_MAX).
std::size_t spanLayerIndex(SpanLayerId id) { return static_cast<std::size_t>(std::to_underlying(id)) - 1; }
SpanLayerId spanLayerIdAt(std::size_t index) { return static_cast<SpanLayerId>(index + 1); }
}  // namespace

SpanLayerId TextEdit::spanLayer(std::string_view name, int priority) {
    Impl& d = *impl_;
    auto order = [&d] {
        d.layerOrder.resize(d.spanLayers.size());
        for (std::size_t i = 0; i < d.layerOrder.size(); ++i) d.layerOrder[i] = static_cast<std::uint16_t>(i);
        std::stable_sort(d.layerOrder.begin(), d.layerOrder.end(), [&d](std::uint16_t a, std::uint16_t b) {
            return d.spanLayers[a].priority < d.spanLayers[b].priority;
        });
    };
    for (std::size_t i = 0; i < d.spanLayers.size(); ++i) {
        Impl::SpanLayer& layer = d.spanLayers[i];
        if (layer.name != name) continue;
        if (layer.priority != priority) {
            layer.priority = priority;
            order();
            d.ensureLooks();
            if (d.anyFamily) {
                d.familiesStale = true;  // which family wins may have changed
                invalidateLayout();
            }
            invalidatePaint();
        }
        return spanLayerIdAt(i);
    }
    if (d.spanLayers.size() >= 0xFFFF) throw std::length_error("TextEdit::spanLayer: more than 65535 layers");
    Impl::SpanLayer& layer = d.spanLayers.emplace_back();
    layer.name.assign(name);
    layer.priority = priority;
    for (Impl::SpanLayer& l : d.spanLayers) l.spans.setCounters(&d.stats.lineEntriesMoved, &d.stats.spanCompactions);
    order();
    return spanLayerIdAt(d.spanLayers.size() - 1);
}

TextEdit& TextEdit::setLineSpans(SpanLayerId layerId, std::size_t line, std::span<const TextSpan> spans) {
    Impl& d = *impl_;
    const std::size_t lines = d.doc->lineCount();
    const std::size_t index = spanLayerIndex(layerId);
    if (index >= d.spanLayers.size() || line >= lines) return *this;
    Impl::SpanLayer& layer = d.spanLayers[index];
    if (layer.spans.size() != lines) layer.spans.reset(lines);
    const std::size_t len = d.doc->lineLength(line);
    // The next code-point boundary at or after col (col <= len).
    auto up = [&](std::size_t col) {
        for (std::size_t n = col; n < len; ++n)
            if (d.doc->clamp({line, n}).column == n) return n;
        return len;
    };
    std::vector<TextSpan> v;
    v.reserve(spans.size());
    for (const TextSpan& s : spans) {
        if (s.cls == 0 || s.cls >= d.spanClasses.size()) continue;
        const std::size_t b = d.doc->clamp({line, std::min<std::size_t>(s.begin, len)}).column;
        const std::size_t e = up(std::min<std::size_t>(s.end, len));
        if (b >= e) continue;
        v.push_back({static_cast<std::uint32_t>(b), static_cast<std::uint32_t>(e), s.cls});
    }
    std::stable_sort(v.begin(), v.end(), [](const TextSpan& a, const TextSpan& b) { return a.begin < b.begin; });
    d.ensureLooks();
    std::vector<FamilyRun> before;
    if (d.anyFamily) before = d.lineFamilies(line);
    layer.spans.set(line, v);  // the first kMaxSpansPerLine
    layer.spans.compactIfSparse();
    if (d.anyFamily && d.lineFamilies(line) != before) d.relayoutLine(line);
    invalidatePaint();
    return *this;
}

TextEdit& TextEdit::clearSpans(SpanLayerId layerId, std::size_t firstLine, std::size_t lastLine) {
    Impl& d = *impl_;
    const std::size_t index = spanLayerIndex(layerId);
    if (index >= d.spanLayers.size()) return *this;
    Impl::SpanLayer& layer = d.spanLayers[index];
    if (layer.spans.empty()) return *this;
    lastLine = std::min(lastLine, layer.spans.size());
    d.ensureLooks();
    for (std::size_t line = firstLine; line < lastLine; ++line) {
        if (layer.spans.line(line).empty()) continue;
        std::vector<FamilyRun> before;
        if (d.anyFamily) before = d.lineFamilies(line);
        layer.spans.clearLine(line);
        if (d.anyFamily && d.lineFamilies(line) != before) d.relayoutLine(line);
    }
    layer.spans.compactIfSparse();  // once, after the whole range
    invalidatePaint();
    return *this;
}

std::span<const TextSpan> TextEdit::lineSpans(SpanLayerId layerId, std::size_t line) const {
    const Impl& d = *impl_;
    const std::size_t index = spanLayerIndex(layerId);
    if (index >= d.spanLayers.size()) return {};
    const Impl::SpanLayer& layer = d.spanLayers[index];
    if (line >= layer.spans.size()) return {};
    return layer.spans.line(line);
}

TextEdit& TextEdit::setSpanStyle(std::string_view cls, std::optional<TextSpanStyle> style) {
    Impl& d = *impl_;
    const std::uint16_t id = spanClass(cls);
    if (id == 0) return *this;
    d.spanOverrides[id] = std::move(style);
    d.looksValid = false;
    d.ensureLooks();  // a family change lays every line out again
    invalidatePaint();
    return *this;
}

std::pair<std::size_t, std::size_t> TextEdit::visibleLines() const { return impl_->visibleLines(); }

std::uint64_t TextEdit::spanGeneration() const { return impl_->spanGeneration; }

std::size_t TextEdit::spanMemoryBytes() const {
    std::size_t n = 0;
    for (const Impl::SpanLayer& layer : impl_->spanLayers) n += layer.spans.memoryBytes();
    return n;
}

}  // namespace wb
