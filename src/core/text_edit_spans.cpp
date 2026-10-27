// TextEdit: styled ranges (span classes, layers, their looks and their mapping through edits) and
// the visible lines for lazy producers.
#include <algorithm>
#include <stdexcept>

#include "text_edit_detail.hpp"

namespace wb {

using detail::FamilyRun;
using detail::StyleRun;

// ---- looks ------------------------------------------------------------------------------------

std::uint16_t TextEdit::Impl::internFamily(const std::string& family) {
    if (family.empty()) return 0;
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
    const Style base = th.resolve("TextSpan", "", 0);
    std::vector<SpanLook> next(spanClasses.size());
    bool families = false;
    for (std::size_t cls = 1; cls < spanClasses.size(); ++cls) {
        const Style st = th.resolve("TextSpan", spanClasses[cls], 0);
        SpanLook& lk = next[cls];
        // A field equal to the class-less rule's counts as unset.
        if (st.foreground != base.foreground) lk.foreground = st.foreground;
        if (st.background != base.background) lk.background = st.background;
        if (st.fontFamily != base.fontFamily) lk.family = internFamily(st.fontFamily);
        if (cls < spanOverrides.size() && spanOverrides[cls]) {
            const TextSpanStyle& o = *spanOverrides[cls];
            if (o.foreground) lk.foreground = o.foreground;
            if (o.background) lk.background = o.background;
            if (o.fontFamily) lk.family = internFamily(*o.fontFamily);
        }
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
    for (const SpanLayerId id : layerOrder) {
        const SpanLayer& layer = spanLayers[id];
        if (line >= layer.lines.size()) continue;
        for (const TextSpan& sp : layer.lines[line]) {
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
    // Each span sets its fields over the runs it covers, field by field.
    for (const Ref& r : refs) {
        auto i = static_cast<std::size_t>(std::lower_bound(cuts.begin(), cuts.end(), r.span->begin) - cuts.begin());
        for (; i < runs.size() && runs[i].begin < r.span->end; ++i) {
            if (!familyOnly) {
                if (r.look->foreground) runs[i].foreground = r.look->foreground;
                if (r.look->background) runs[i].background = r.look->background;
            }
            if (r.look->family != 0) runs[i].family = r.look->family;
        }
    }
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
        if (layer.lines.empty() || endLine >= layer.lines.size()) continue;
        std::vector<TextSpan> firstSpans = std::move(layer.lines[at]);
        std::vector<TextSpan> lastSpans;
        if (endLine != at) lastSpans = std::move(layer.lines[endLine]);
        if (added > removed) layer.lines.insert(at + 1, added - removed);
        else if (removed > added) layer.lines.erase(at + 1, removed - added);
        // The change's lines now: inserted lines get none, removed lines' spans are gone.
        for (std::size_t i = at; i <= at + added && i < layer.lines.size(); ++i) layer.lines[i].clear();
        std::vector<TextSpan>& top = layer.lines[at];
        std::vector<TextSpan>& bottom = layer.lines[at + added];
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
        for (const TextSpan& sp : firstSpans) place(sp, at);
        for (const TextSpan& sp : lastSpans) place(sp, endLine);
    }
}

void TextEdit::Impl::clearAllSpans() {
    for (SpanLayer& layer : spanLayers) layer.lines.clear();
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

SpanLayerId TextEdit::spanLayer(std::string_view name, int priority) {
    Impl& d = *impl_;
    auto order = [&d] {
        d.layerOrder.resize(d.spanLayers.size());
        for (std::size_t i = 0; i < d.layerOrder.size(); ++i) d.layerOrder[i] = static_cast<SpanLayerId>(i);
        std::stable_sort(d.layerOrder.begin(), d.layerOrder.end(), [&d](SpanLayerId a, SpanLayerId b) {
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
        return static_cast<SpanLayerId>(i);
    }
    if (d.spanLayers.size() > 0xFFFF) throw std::length_error("TextEdit::spanLayer: more than 65536 layers");
    Impl::SpanLayer& layer = d.spanLayers.emplace_back();
    layer.name.assign(name);
    layer.priority = priority;
    for (Impl::SpanLayer& l : d.spanLayers) l.lines.setCounter(&d.stats.lineEntriesMoved);
    order();
    return static_cast<SpanLayerId>(d.spanLayers.size() - 1);
}

TextEdit& TextEdit::setLineSpans(SpanLayerId layerId, std::size_t line, std::span<const TextSpan> spans) {
    Impl& d = *impl_;
    const std::size_t lines = d.doc->lineCount();
    if (layerId >= d.spanLayers.size() || line >= lines) return *this;
    Impl::SpanLayer& layer = d.spanLayers[layerId];
    if (layer.lines.size() != lines) layer.lines.reset(lines);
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
    layer.lines[line] = std::move(v);
    if (d.anyFamily && d.lineFamilies(line) != before) d.relayoutLine(line);
    invalidatePaint();
    return *this;
}

TextEdit& TextEdit::clearSpans(SpanLayerId layerId, std::size_t firstLine, std::size_t lastLine) {
    Impl& d = *impl_;
    if (layerId >= d.spanLayers.size()) return *this;
    Impl::SpanLayer& layer = d.spanLayers[layerId];
    if (layer.lines.empty()) return *this;
    lastLine = std::min(lastLine, layer.lines.size());
    d.ensureLooks();
    for (std::size_t line = firstLine; line < lastLine; ++line) {
        if (layer.lines[line].empty()) continue;
        std::vector<FamilyRun> before;
        if (d.anyFamily) before = d.lineFamilies(line);
        layer.lines[line].clear();
        if (d.anyFamily && d.lineFamilies(line) != before) d.relayoutLine(line);
    }
    invalidatePaint();
    return *this;
}

std::span<const TextSpan> TextEdit::lineSpans(SpanLayerId layerId, std::size_t line) const {
    const Impl& d = *impl_;
    if (layerId >= d.spanLayers.size()) return {};
    const Impl::SpanLayer& layer = d.spanLayers[layerId];
    if (line >= layer.lines.size()) return {};
    return layer.lines[line];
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

}  // namespace wb
