// TextEdit: folding regions (their state, the hidden lines' rows, mapping through edits, the
// boxes after folded lines) and indentFoldRegions.
#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "skin_paint.hpp"
#include "text_edit_detail.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/text_cache.hpp"

namespace wb {

namespace {

// styleParts() index of "fold".
constexpr std::size_t kFoldPart = 10;
constexpr std::string_view kEllipsis = "\u2026";

}  // namespace

// ---- indentFoldRegions -------------------------------------------------------------------------

std::vector<FoldRegion> indentFoldRegions(const TextDocument& doc, int tabWidth) {
    const std::size_t tab = static_cast<std::size_t>(std::max(1, tabWidth));
    const std::size_t lines = doc.lineCount();
    // Each line's indentation, or nullopt for a blank line: a window of at most 64 bytes per
    // line, more only while it is blank.
    std::string buf;
    auto indentOf = [&](std::size_t line) -> std::optional<std::size_t> {
        const std::size_t len = doc.lineLength(line);
        std::size_t col = 0;
        for (std::size_t at = 0; at < len;) {
            const std::size_t end = std::min(len, at + 64);
            buf = doc.text({{line, at}, {line, end}});
            for (const char ch : buf) {
                if (ch == ' ') ++col;
                else if (ch == '\t') col += tab;
                else return col;
            }
            if (buf.empty()) break;  // (never: the window holds whole code points of blanks)
            at += buf.size();
        }
        return std::nullopt;
    };
    // Open regions (start line, indentation); a non-blank line closes those at least as deep,
    // each ending at the last non-blank line before it (all of them deeper than its start).
    struct Open {
        std::size_t line, indent;
    };
    std::vector<Open> open;
    std::vector<std::size_t> endOf(lines, 0);  // by start line (0: none, as a region ends after it)
    std::size_t lastNonBlank = 0;
    auto close = [&](std::size_t indent) {
        while (!open.empty() && open.back().indent >= indent) {
            if (lastNonBlank > open.back().line) endOf[open.back().line] = lastNonBlank;
            open.pop_back();
        }
    };
    for (std::size_t line = 0; line < lines; ++line) {
        const std::optional<std::size_t> indent = indentOf(line);
        if (!indent) continue;
        close(*indent);
        open.push_back({line, *indent});
        lastNonBlank = line;
    }
    close(0);
    std::vector<FoldRegion> out;
    for (std::size_t line = 0; line < lines; ++line)
        if (endOf[line] > line) out.push_back({line, endOf[line]});
    return out;
}

// ---- the regions ------------------------------------------------------------------------------

std::size_t TextEdit::Impl::foldsFrom(std::size_t line) const {
    return static_cast<std::size_t>(
        std::partition_point(folds.begin(), folds.end(), [line](const FoldRegion& r) { return r.startLine < line; }) -
        folds.begin());
}

std::size_t TextEdit::Impl::foldIndex(std::size_t line) const {
    const std::size_t i = foldsFrom(line);
    return i < folds.size() && folds[i].startLine == line ? i : kNoFold;
}

void TextEdit::Impl::rebuildFoldParents() {
    foldParent.assign(folds.size(), kNoFold);
    std::vector<std::size_t> stack;
    for (std::size_t i = 0; i < folds.size(); ++i) {
        while (!stack.empty() && folds[stack.back()].endLine < folds[i].startLine) stack.pop_back();
        if (!stack.empty()) foldParent[i] = stack.back();
        stack.push_back(i);
    }
}

void TextEdit::Impl::normalizeFolds(std::vector<LineSpan>* dirty) {
    const std::size_t lines = doc->lineCount();
    std::vector<std::size_t> order(folds.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const FoldRegion &x = folds[a], &y = folds[b];
        return x.startLine != y.startLine ? x.startLine < y.startLine : x.endLine > y.endLine;
    });
    std::vector<FoldRegion> out;
    std::vector<std::uint8_t> outFolded;
    out.reserve(folds.size());
    outFolded.reserve(folds.size());
    std::vector<std::size_t> openEnds;  // the end lines of the kept regions holding the current start
    for (const std::size_t i : order) {
        const FoldRegion r = folds[i];
        bool keep = r.endLine > r.startLine && r.endLine < lines;
        // A second region on a start line (the outermost came first).
        if (keep && !out.empty() && out.back().startLine == r.startLine) keep = false;
        if (keep) {
            while (!openEnds.empty() && openEnds.back() < r.startLine) openEnds.pop_back();
            // Starting inside a kept region and ending after it: crossing.
            if (!openEnds.empty() && r.endLine > openEnds.back()) keep = false;
        }
        if (!keep) {
            if (dirty && folded[i] && r.endLine > r.startLine)
                dirty->push_back({r.startLine + 1, std::min(r.endLine, lines - 1)});
            continue;
        }
        openEnds.push_back(r.endLine);
        out.push_back(r);
        outFolded.push_back(folded[i]);
    }
    folds = std::move(out);
    folded = std::move(outFolded);
    rebuildFoldParents();
}

std::vector<TextEdit::Impl::LineSpan> TextEdit::Impl::hiddenSpans() const {
    std::vector<LineSpan> out;
    for (std::size_t i = 0; i < folds.size(); ++i) {
        if (!folded[i]) continue;
        const FoldRegion& r = folds[i];
        // Inside the previous span (regions nest): hidden already.
        if (!out.empty() && r.startLine <= out.back().second) continue;
        out.push_back({r.startLine + 1, r.endLine});
    }
    return out;
}

void TextEdit::Impl::syncHidden(std::span<const LineSpan> dirty) {
    if (dirty.empty()) return;
    const std::vector<LineSpan> hidden = hiddenSpans();
    const std::size_t lines = rows.lineCount();
    bool changed = false;
    for (const LineSpan& d : dirty) {
        const std::size_t last = std::min(d.second, lines == 0 ? 0 : lines - 1);
        auto k = std::partition_point(hidden.begin(), hidden.end(), [&](const LineSpan& h) { return h.second < d.first; });
        for (std::size_t line = d.first; line <= last && line < lines; ++line) {
            while (k != hidden.end() && k->second < line) ++k;
            const bool hide = k != hidden.end() && k->first <= line;
            const bool isHidden = rows.rows(line) == 0;
            if (hide == isHidden) continue;
            captureAnchor();  // before the first row count changes
            if (hide) {
                rows.setRows(line, 0);
                if (line < estimated.size() && estimated[line]) {
                    estimated[line] = 0;
                    --estimatedCount;
                }
            } else if (wrapOn) {
                // An estimate until measured (when shown, or by the refine timer).
                rows.setRows(line, estimateRows(line));
                if (line < estimated.size() && !estimated[line]) {
                    estimated[line] = 1;
                    ++estimatedCount;
                }
            } else {
                rows.setRows(line, 1);
            }
            changed = true;
        }
    }
    if (!changed) return;
    rowsChanged = true;
    if (!arranging) self.invalidateLayout();
    self.invalidatePaint();
}

std::size_t TextEdit::Impl::outermostHiding(std::size_t line) const {
    std::size_t found = kNoFold;
    const std::size_t from = foldsFrom(line);
    // The regions holding the line below their start: the one starting last before it and its
    // ancestors.
    for (std::size_t i = from > 0 ? from - 1 : kNoFold; i != kNoFold; i = foldParent[i])
        if (folded[i] && folds[i].endLine >= line) found = i;
    return found;
}

void TextEdit::Impl::unfoldHiding(std::size_t line, std::vector<LineSpan>& dirty) {
    const std::size_t from = foldsFrom(line);
    for (std::size_t i = from > 0 ? from - 1 : kNoFold; i != kNoFold; i = foldParent[i]) {
        if (!folded[i] || folds[i].endLine < line) continue;
        folded[i] = 0;
        foldStartChanged(folds[i].startLine);
        dirty.push_back({folds[i].startLine + 1, folds[i].endLine});
    }
}

void TextEdit::Impl::unfoldAtSelections() {
    if (folds.empty()) return;
    std::vector<LineSpan> dirty;
    for (const TextSelection& s : sels) {
        if (lineHidden(s.anchor.line)) unfoldHiding(s.anchor.line, dirty);
        if (lineHidden(s.caret.line)) unfoldHiding(s.caret.line, dirty);
    }
    if (dirty.empty()) return;
    syncHidden(dirty);
    foldsPending = true;
    self.requestAfterLayout();
}

void TextEdit::Impl::evictSelections() {
    flushSels();
    bool moved = false;
    auto out = [&](TextPosition& p) {
        if (!lineHidden(p.line)) return false;
        const std::size_t i = outermostHiding(p.line);
        if (i == kNoFold) return false;
        const std::size_t start = folds[i].startLine;
        p = {start, doc->lineLength(start)};
        return true;
    };
    for (std::size_t i = 0; i < sels.size(); ++i) {
        const bool a = out(sels[i].anchor), c = out(sels[i].caret);
        if (!a && !c) continue;
        sticky[i] = kUnset;
        trailing[i] = endSide(sels[i]);
        moved = true;
    }
    if (!moved) return;
    abandonComposition();
    normalize();
    self.invalidatePaint();
}

TextPosition TextEdit::Impl::outOfFold(TextPosition p, bool forward) const {
    if (folds.empty() || !lineHidden(p.line)) return p;
    const std::size_t i = outermostHiding(p.line);
    if (i == kNoFold) return p;
    const FoldRegion& r = folds[i];
    if (forward && r.endLine + 1 < doc->lineCount()) return {r.endLine + 1, 0};
    return {r.startLine, doc->lineLength(r.startLine)};
}

void TextEdit::Impl::foldAtCaret(bool on) {
    const std::size_t line = sels[primary].caret.line;
    // The innermost region holding the line: the one starting last on or before it, or an
    // ancestor.
    const std::size_t from = foldsFrom(line + 1);
    std::size_t i = from > 0 ? from - 1 : kNoFold;
    while (i != kNoFold && folds[i].endLine < line) i = foldParent[i];
    if (i == kNoFold) return;
    const bool changed = on ? self.fold(folds[i].startLine) : self.unfold(folds[i].startLine);
    if (changed) foldsInput = true;
}

void TextEdit::Impl::clearAllFolds() {
    folds.clear();
    folded.clear();
    foldParent.clear();
}

// ---- mapping ----------------------------------------------------------------------------------

void TextEdit::Impl::mapFolds(const TextChange& c) {
    if (folds.empty()) return;
    // Lines [a, z] were replaced by [a, ae]; later lines move by delta. The rows are already in
    // the new lines' places (adjustLayouts), line a's included.
    const std::size_t a = c.before.start.line, z = c.before.end.line, ae = c.after.end.line;
    const auto delta = static_cast<std::ptrdiff_t>(ae) - static_cast<std::ptrdiff_t>(z);
    auto shift = [delta](std::size_t v) { return static_cast<std::size_t>(static_cast<std::ptrdiff_t>(v) + delta); };
    std::vector<LineSpan> dirty;
    bool structural = false, unfolded = false;
    // The end of a region the change starts in or before (a <= end): moved with the lines after
    // the change, or within the replaced lines kept at most at the inserted text's last line.
    auto mapEnd = [&](std::size_t e) {
        if (z <= e) return shift(e);
        if (ae < e) structural = true;
        return std::min(e, ae);
    };
    auto unfold = [&](std::size_t i) {
        if (!folded[i]) return;
        folded[i] = 0;
        unfolded = true;
        foldStartChanged(folds[i].startLine);
        dirty.push_back({folds[i].startLine + 1, folds[i].endLine});
    };
    // Its start line removed: dropped (normalizeFolds), its lines shown.
    auto drop = [&](std::size_t i) {
        FoldRegion& r = folds[i];
        if (folded[i]) {
            folded[i] = 0;
            unfolded = true;
            dirty.push_back({a, mapEnd(r.endLine)});
        }
        r.endLine = r.startLine;
        structural = true;
    };
    const std::size_t from = foldsFrom(a);
    // The regions holding line a below their start (their hidden lines are touched): only when
    // the line count changes (their ends move) or line a is hidden (some are folded).
    if (from > 0 && (delta != 0 || lineHidden(a))) {
        for (std::size_t i = from - 1; i != kNoFold; i = foldParent[i]) {
            ++stats.foldsMapped;
            FoldRegion& r = folds[i];
            if (r.endLine < a) continue;  // an ancestor may still hold it
            r.endLine = mapEnd(r.endLine);
            unfold(i);
        }
    }
    for (std::size_t i = from; i < folds.size(); ++i) {
        FoldRegion& r = folds[i];
        const std::size_t s = r.startLine;
        // Wholly before the start line's text: after the change's lines, or ending at the start
        // line's column 0 with the text after the change starting a line (Enter at its start, a
        // line removed above it).
        const bool before = s > z || (c.before.end == TextPosition{s, 0} && c.after.end.column == 0);
        if (before) {
            if (s > z && delta == 0) break;  // the line count is kept: nothing later moves
            ++stats.foldsMapped;
            if (delta == 0) continue;
            if (s > a && s <= z) structural = true;  // it moved into the change's lines
            r.startLine = shift(s);
            r.endLine = shift(r.endLine);
            continue;
        }
        ++stats.foldsMapped;
        if (s == a) {
            // The whole start line with its line break removed: dropped.
            if (c.before.start.column == 0 && z > s) {
                drop(i);
                continue;
            }
            // Within the start line, keeping the line count: unchanged. Otherwise the change
            // touches its line break (or inserts one) or its hidden lines.
            if (z == s && delta == 0) continue;
            r.endLine = mapEnd(r.endLine);
            unfold(i);
            if (r.endLine <= s) structural = true;
            continue;
        }
        drop(i);
    }
    if (structural) normalizeFolds(&dirty);
    // The replaced lines' row entries moved down with the lines inserted after line a (some may be
    // a hidden line's 0): the lines a + 1 .. ae get the rows the regions now say.
    if (ae > a) dirty.push_back({a + 1, ae});
    syncHidden(dirty);
    if (unfolded) {
        foldsPending = true;
        self.requestAfterLayout();
    }
}

// ---- the boxes after folded lines -------------------------------------------------------------

float TextEdit::Impl::foldColumnWidth() const { return lineHeight(); }

float TextEdit::Impl::foldBoxWidth() const {
    const Style& st = self.partStyle(kFoldPart);
    float tw = 0;
    if (Context* ctx = self.context())
        tw = ctx->textCache().measure(ctx->fonts(), kEllipsis, keyFont(), keySize, keyScale, {}).w;
    return st.padding.left + tw + st.padding.right;
}

float TextEdit::Impl::foldExtent() { return spaceWidth() + foldBoxWidth(); }

bool TextEdit::Impl::foldedStart(std::size_t line) const {
    if (folds.empty()) return false;
    const std::size_t i = foldIndex(line);
    return i != kNoFold && folded[i] != 0;
}

float TextEdit::Impl::lineWrapWidth(std::size_t line) {
    const float w = wrapWidth();
    if (!std::isfinite(w) || !foldedStart(line)) return w;
    // (At least half the width: a box wider than that may still be clipped.)
    return std::max(w - foldExtent(), w * 0.5f);
}

void TextEdit::Impl::foldStartChanged(std::size_t line) {
    if (wrapOn && line < estimated.size() && rows.rows(line) > 0 && !estimated[line]) {
        estimated[line] = 1;
        ++estimatedCount;
    }
    if (!arranging) self.invalidateLayout();
}

Rect TextEdit::Impl::foldBox(std::size_t line) {
    const detail::LineLayout& L = shown(line);
    const std::uint32_t sub = L.rows > 0 ? L.rows - 1 : 0;
    const Vec2 o = origin();
    const float lh = lineHeight();
    const auto row = static_cast<double>(rows.firstRow(line) + sub);
    const float w = foldBoxWidth();
    return {afterRow(L, sub, spaceWidth(), w), o.y + static_cast<float>(row * lh), w, lh};
}

std::optional<std::size_t> TextEdit::Impl::foldBoxAt(Vec2 w) {
    if (std::find(folded.begin(), folded.end(), 1) == folded.end()) return std::nullopt;
    syncKey();
    if (layouts.size() != doc->lineCount()) dropLayouts();
    if (rows.totalRows() == 0 || layouts.empty() || !textBox().contains(w)) return std::nullopt;
    const std::size_t line = rowPointAt(w).line;
    const std::size_t i = foldIndex(line);
    if (i == kNoFold || !folded[i]) return std::nullopt;
    if (!foldBox(line).contains(w)) return std::nullopt;
    return line;
}

void TextEdit::Impl::paintFoldBoxes(Painter& p, std::size_t first, std::size_t last) {
    Context* ctx = self.context();
    if (!ctx || folds.empty() || first >= last) return;
    const Style& st = self.partStyle(kFoldPart);
    if (!detail::boxShows(st) && st.foreground.a == 0) return;
    const std::size_t firstLine = rows.lineAtRow(first).first, lastLine = rows.lineAtRow(last - 1).first;
    for (std::size_t i = foldsFrom(firstLine); i < folds.size() && folds[i].startLine <= lastLine; ++i) {
        const std::size_t line = folds[i].startLine;
        if (!folded[i] || lineHidden(line)) continue;
        // Its row (the line's last) in view.
        const std::size_t row = rows.firstRow(line) + shown(line).rows - 1;
        if (row < first || row >= last) continue;
        const Rect r = foldBox(line);
        {
            // Part "fold"'s box (slot 11): its skin or background, under the ellipsis.
            constexpr auto slot = static_cast<detail::PartSlot>(kFoldPart + 1);
            detail::PartEffects fx(p, self, slot, r, st);
            detail::paintSkinOrFill(p, self, slot, r, st, st.radius);
        }
        if (st.foreground.a > 0) {
            const auto run = ctx->textCache().shape(ctx->fonts(), kEllipsis, keyFont(), keySize, keyScale, pitchOptions());
            p.glyphRun(*run, {r.x + st.padding.left, r.y}, st.foreground);
        }
    }
}

// ---- public API -------------------------------------------------------------------------------

TextEdit& TextEdit::setFoldRegions(std::vector<FoldRegion> regions) {
    Impl& d = *impl_;
    std::vector<Impl::LineSpan> dirty = d.hiddenSpans();
    std::vector<std::size_t> wasFolded;
    for (std::size_t i = 0; i < d.folds.size(); ++i)
        if (d.folded[i]) wasFolded.push_back(d.folds[i].startLine);  // ascending
    const bool hadRegions = !d.folds.empty();
    d.folds = std::move(regions);
    d.folded.assign(d.folds.size(), 0);
    for (std::size_t i = 0; i < d.folds.size(); ++i)
        d.folded[i] = std::binary_search(wasFolded.begin(), wasFolded.end(), d.folds[i].startLine) ? 1 : 0;
    d.normalizeFolds(nullptr);
    // The start lines folded before or now keep room for the box, or no longer do.
    for (const std::size_t line : wasFolded) d.foldStartChanged(line);
    for (std::size_t i = 0; i < d.folds.size(); ++i)
        if (d.folded[i]) d.foldStartChanged(d.folds[i].startLine);
    const std::vector<Impl::LineSpan> now = d.hiddenSpans();
    dirty.insert(dirty.end(), now.begin(), now.end());
    d.syncHidden(dirty);
    d.evictSelections();
    // The folding column comes or goes.
    if (hadRegions != !d.folds.empty()) invalidateLayout();
    invalidatePaint();
    return *this;
}

std::span<const FoldRegion> TextEdit::foldRegions() const { return impl_->folds; }

bool TextEdit::fold(std::size_t startLine) {
    Impl& d = *impl_;
    const std::size_t i = d.foldIndex(startLine);
    if (i == Impl::kNoFold || d.folded[i]) return false;
    d.folded[i] = 1;
    d.foldStartChanged(startLine);
    const Impl::LineSpan span{startLine + 1, d.folds[i].endLine};
    d.syncHidden({&span, 1});
    d.evictSelections();
    invalidatePaint();
    return true;
}

bool TextEdit::unfold(std::size_t startLine) {
    Impl& d = *impl_;
    const std::size_t i = d.foldIndex(startLine);
    if (i == Impl::kNoFold || !d.folded[i]) return false;
    d.folded[i] = 0;
    d.foldStartChanged(startLine);
    const Impl::LineSpan span{startLine + 1, d.folds[i].endLine};
    d.syncHidden({&span, 1});
    invalidatePaint();
    return true;
}

bool TextEdit::toggleFold(std::size_t startLine) {
    const std::size_t i = impl_->foldIndex(startLine);
    if (i == Impl::kNoFold) return false;
    return impl_->folded[i] ? unfold(startLine) : fold(startLine);
}

TextEdit& TextEdit::foldAll() {
    Impl& d = *impl_;
    for (std::size_t i = 0; i < d.folds.size(); ++i) {
        if (d.folded[i]) continue;
        d.folded[i] = 1;
        d.foldStartChanged(d.folds[i].startLine);
    }
    d.syncHidden(d.hiddenSpans());  // every line hidden before is hidden still
    d.evictSelections();
    invalidatePaint();
    return *this;
}

TextEdit& TextEdit::unfoldAll() {
    Impl& d = *impl_;
    const std::vector<Impl::LineSpan> was = d.hiddenSpans();
    for (std::size_t i = 0; i < d.folds.size(); ++i) {
        if (!d.folded[i]) continue;
        d.folded[i] = 0;
        d.foldStartChanged(d.folds[i].startLine);
    }
    d.syncHidden(was);
    invalidatePaint();
    return *this;
}

bool TextEdit::isFolded(std::size_t startLine) const {
    const std::size_t i = impl_->foldIndex(startLine);
    return i != Impl::kNoFold && impl_->folded[i] != 0;
}

bool TextEdit::isLineHidden(std::size_t line) const { return impl_->lineHidden(line); }

TextEdit& TextEdit::setFoldMarkers(bool on) {
    Impl& d = *impl_;
    if (d.foldMarkers == on) return *this;
    d.foldMarkers = on;
    invalidateLayout();
    invalidatePaint();
    return *this;
}

bool TextEdit::foldMarkers() const { return impl_->foldMarkers; }

}  // namespace wb
