// CodeEditor's diagnostics: each service's sink replaces its own; the union is kept sorted,
// mapped through the document's changes by TextEdit's decoration rules, and shown as Squiggle
// decorations on the "diagnostics" layer and markers in the "diagnostics" gutter column.
//
// The editor maps its own records rather than reading the layer back: TextEdit re-sorts a layer
// by start after a change collapses a decoration, so a decoration's place in decorations() does
// not identify which service published it. Both follow the same rules from the same normalised
// ranges, so the records and the layer agree.
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "code_detail.hpp"
#include "widgetbox/code/code_editor.hpp"

namespace wb::code {

namespace {

constexpr std::string_view kGutterId = "diagnostics";

// 1 (Error) to 4 (Hint); a value outside LSP's range counts as an Error.
int rankOf(Severity s) {
    const int r = static_cast<int>(s);
    return r >= 1 && r <= 4 ? r : 1;
}

std::string classOf(Severity s) {
    switch (rankOf(s)) {
        case 2: return "warning";
        case 3: return "info";
        case 4: return "hint";
        default: return "error";
    }
}

// TextEdit::setDecorations' normalisation: ends in order, the start clamped to the document, the
// end clamped and moved forward to a code-point boundary.
TextRange normalised(TextRange r, const TextDocument& doc) {
    if (r.end < r.start) std::swap(r.start, r.end);
    r.start = doc.clamp(r.start);
    if (r.end.line >= doc.lineCount()) {
        r.end = doc.endPosition();
    } else {
        const std::size_t len = doc.lineLength(r.end.line);
        std::size_t col = std::min(r.end.column, len);
        while (col < len && doc.clamp({r.end.line, col}).column != col) ++col;
        r.end.column = col;
    }
    return r;
}

}  // namespace

std::string detail::diagnosticText(const Diagnostic& d) {
    std::string t = d.message;
    if (d.source.empty() && d.code.empty()) return writeMarks(t);
    t += " (";
    t += d.source;
    if (!d.source.empty() && !d.code.empty()) t += ' ';
    t += d.code;
    t += ')';
    return writeMarks(t);
}

bool CodeEditor::Impl::before(const DiagRecord& a, const DiagRecord& b) {
    if (a.d.range.start != b.d.range.start) return a.d.range.start < b.d.range.start;
    if (a.priority != b.priority) return a.priority > b.priority;
    if (a.order != b.order) return a.order < b.order;
    return a.seq < b.seq;
}

bool CodeEditor::Impl::spansLines(const DiagRecord& r) { return r.d.range.end.line != r.d.range.start.line; }

void CodeEditor::Impl::Sink::publish(std::vector<Diagnostic> diagnostics, std::uint64_t revision) {
    if (closed || !ed) return;
    ed->publish(owner->sink, std::move(diagnostics), revision);
}

void CodeEditor::Impl::publish(const std::shared_ptr<Sink>& sinkRef, std::vector<Diagnostic> in,
                               std::uint64_t revision) {
    const std::shared_ptr<Sink> sink = sinkRef;  // kept through the handlers below
    if (!te || !sink) return;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te || sink->closed) return;  // the document it was for is gone
    Service& s = *sink->owner;
    if (knownRevision < announcedRevision || revision > knownRevision) {
        // An edit is still being delivered (a changed handler connected before this editor's
        // published): the layer has moved already and the records not yet, so every publish, for
        // any revision, waits for the end of the edit call and is mapped from there. Past the
        // document's revision: dropped.
        if (revision <= announcedRevision && revision <= te->document().revision())
            s.pending = PendingPublish{std::move(in), revision};
        return;
    }
    s.pending.reset();  // superseded
    applyPublish(s, std::move(in), revision);
}

void CodeEditor::Impl::applyPublish(Service& s, std::vector<Diagnostic> in, std::uint64_t revision, bool emitNow) {
    const std::uint64_t lag = knownRevision - revision;
    if (lag > changeLog.size()) return;  // before the log (or the document's opening): dropped
    for (std::size_t i = changeLog.size() - static_cast<std::size_t>(lag); i < changeLog.size(); ++i)
        for (Diagnostic& d : in) {
            if (d.range.end < d.range.start) std::swap(d.range.start, d.range.end);
            mapRange(d.range, changeLog[i].before, changeLog[i].after);
        }
    const TextDocument& doc = te->document();
    for (Diagnostic& d : in) d.range = normalised(d.range, doc);
    // Unchanged (the same list again, as mapped since): nothing to do.
    std::vector<const DiagRecord*> old;
    for (const DiagRecord& r : diags)
        if (r.owner == &s) old.push_back(&r);
    std::sort(old.begin(), old.end(), [](const DiagRecord* x, const DiagRecord* y) { return x->seq < y->seq; });
    if (old.size() == in.size() &&
        std::equal(old.begin(), old.end(), in.begin(), [](const DiagRecord* r, const Diagnostic& d) { return r->d == d; }))
        return;
    std::erase_if(diags, [&s](const DiagRecord& r) { return r.owner == &s; });
    for (std::size_t i = 0; i < in.size(); ++i) diags.push_back({std::move(in[i]), &s, s.priority, s.order, i});
    sortDiagnostics();
    pushDiagnostics();
    if (emitNow) emitDiagnosticsChanged();
    else diagOwed = true;  // inside the document's change signal: emitted after the edit call
}

void CodeEditor::Impl::applyPending() {
    const auto a = alive;
    const std::vector<std::shared_ptr<Service>> snapshot = services;
    for (const auto& e : snapshot) {
        if (!e->open || !e->pending || e->pending->revision > knownRevision) continue;
        PendingPublish p = std::move(*e->pending);
        e->pending.reset();
        applyPublish(*e, std::move(p.diagnostics), p.revision, false);
        if (!*a || !te) return;
    }
}

bool CodeEditor::Impl::dropDiagnostics(const Service& s) {
    const std::size_t n = std::erase_if(diags, [&s](const DiagRecord& r) { return r.owner == &s; });
    if (n == 0) return false;
    sortDiagnostics();
    if (te) pushDiagnostics();
    return true;
}

bool CodeEditor::Impl::clearDiagnostics() {
    const bool had = !diags.empty();
    diags.clear();
    multi.clear();
    markerRanges.clear();
    markersAll = false;
    if (te) {
        te->setDecorations(diagLayer, {});
        if (gutterAdded) te->clearGutterMarkers(kGutterId);
        markersShown = false;
    }
    return had;
}

void CodeEditor::Impl::sortDiagnostics() {
    std::sort(diags.begin(), diags.end(), before);
    multi.clear();
    for (std::size_t i = 0; i < diags.size(); ++i)
        if (spansLines(diags[i])) multi.push_back(i);
}

void CodeEditor::Impl::pushDiagnostics() {
    std::vector<TextDecoration> decos;
    decos.reserve(diags.size());
    for (const DiagRecord& r : diags)
        decos.push_back({r.d.range, classOf(r.d.severity), DecorationKind::Squiggle, detail::diagnosticText(r.d)});
    stats.diagnosticsPushed += decos.size();
    te->setDecorations(diagLayer, std::move(decos));
    pushMarkers();
}

// Per start line, the most severe diagnostic's class (hints alone: none) and every message of
// the line joined by "\n".
void CodeEditor::Impl::pushMarkers() {
    markerRanges.clear();
    markersAll = false;
    if (!gutterAdded || (diags.empty() && !markersShown)) return;
    te->clearGutterMarkers(kGutterId);
    markersShown = !diags.empty();
    for (std::size_t i = 0; i < diags.size();) {
        const std::size_t line = diags[i].d.range.start.line;
        int best = 5;
        std::string tip;
        for (; i < diags.size() && diags[i].d.range.start.line == line; ++i) {
            const Diagnostic& d = diags[i].d;
            best = std::min(best, rankOf(d.severity));
            if (!tip.empty()) tip += '\n';
            tip += detail::writeMarks(d.message);
        }
        if (best > 3) continue;  // hints only
        ++stats.markersSet;
        te->setGutterMarker(kGutterId, line, GutterMarker{classOf(static_cast<Severity>(best)), {}, {}, std::move(tip)});
    }
}

// TextEdit moves a marker with its line and the records move with their text, so the two can
// only disagree on the lines a change leaves (its replaced lines collapse onto the inserted ones:
// a join, a split at a line's start). Each change's inserted lines are noted, and the ranges
// noted earlier in the edit call are moved through it the way lines move.
void CodeEditor::Impl::noteMarkerLines(const TextChange& c) {
    if (!gutterAdded || markersAll || (diags.empty() && !markersShown)) return;
    const TextRange& b = c.before;
    const TextRange& after = c.after;
    auto map = [&](std::size_t line, bool high) {
        if (line < b.start.line) return line;
        if (line > b.end.line) return line - b.end.line + after.end.line;
        return high ? after.end.line : after.start.line;
    };
    for (auto& [lo, hi] : markerRanges) {
        lo = map(lo, false);
        hi = map(hi, true);
    }
    markerRanges.emplace_back(after.start.line, after.end.line);
    if (markerRanges.size() > kMaxMarkerRanges) {
        markerRanges.clear();
        markersAll = true;
    }
}

void CodeEditor::Impl::pushChangedMarkers() {
    if (markersAll) return pushMarkers();
    if (markerRanges.empty()) return;
    std::vector<std::pair<std::size_t, std::size_t>> ranges = std::move(markerRanges);
    markerRanges.clear();
    if (!gutterAdded) return;
    std::sort(ranges.begin(), ranges.end());
    const std::size_t lines = te->document().lineCount();
    std::size_t next = 0;  // lines before it are done
    std::size_t count = 0;
    for (const auto& [lo, hi] : ranges) count += hi - lo + 1;
    // More lines than records: one pass over the records is less work.
    if (count > diags.size() + kMaxMarkerRanges) return pushMarkers();
    for (const auto& [lo, hi] : ranges)
        for (std::size_t line = std::max(lo, next); line <= hi && line < lines; ++line) {
            setMarkerOf(line);
            next = line + 1;
        }
}

void CodeEditor::Impl::setMarkerOf(std::size_t line) {
    auto it = std::partition_point(diags.begin(), diags.end(),
                                   [line](const DiagRecord& r) { return r.d.range.start.line < line; });
    int best = 5;
    std::string tip;
    for (; it != diags.end() && it->d.range.start.line == line; ++it) {
        best = std::min(best, rankOf(it->d.severity));
        if (!tip.empty()) tip += '\n';
        tip += detail::writeMarks(it->d.message);
    }
    const GutterMarker* now = te->gutterMarker(kGutterId, line);
    if (best > 3) {  // none, or hints only
        if (!now) return;
        ++stats.markersSet;
        te->setGutterMarker(kGutterId, line, std::nullopt);
        return;
    }
    const std::string cls = classOf(static_cast<Severity>(best));
    if (now && now->cls == cls && !now->icon && now->text.empty() && now->tooltip == tip) return;
    ++stats.markersSet;
    markersShown = true;
    te->setGutterMarker(kGutterId, line, GutterMarker{cls, {}, {}, std::move(tip)});
}

void CodeEditor::Impl::refreshGutterWidth() {
    if (!opts.diagnosticsGutter) return;
    const float h = te->lineHeight();
    if (gutterAdded && h == gutterWidth) return;
    if (gutterAdded) te->removeGutter(kGutterId);
    gutterAdded = false;
    te->addGutter(std::string(kGutterId), h);
    gutterAdded = true;
    gutterWidth = h;
    pushMarkers();
}

// TextEdit's decoration mapping (TextEdit "Decorations"), over the records: both ends move with
// the text, an insertion at either end stays outside, one inside grows the range, a deletion of
// the whole range leaves it empty at the cut. A change keeping the line count visits the
// multi-line records starting before its line and the records on its lines; one adding or
// removing lines also every later record.
void CodeEditor::Impl::mapRange(TextRange& r, const TextRange& b, const TextRange& after) {
    auto shift = [&](TextPosition p) -> TextPosition {
        if (p.line == b.end.line) return {after.end.line, after.end.column + (p.column - b.end.column)};
        return {p.line - b.end.line + after.end.line, p.column};
    };
    // A start: an insertion at it moves it; inside a removed range it goes to the change's end.
    auto mapStart = [&](TextPosition p) {
        if (p < b.start) return p;
        if (p >= b.end) return shift(p);
        return after.end;
    };
    // An end: an insertion at it leaves it; inside a removed range it goes to the change's start.
    auto mapEnd = [&](TextPosition p) {
        if (p <= b.start) return p;
        if (p >= b.end) return shift(p);
        return after.start;
    };
    TextPosition s0 = mapStart(r.start);
    const TextPosition e0 = mapEnd(r.end);
    if (e0 < s0) s0 = e0;  // an empty range at an insertion point stays before the text
    r = {s0, e0};
}

void CodeEditor::Impl::mapDiagnostics(const TextChange& c) {
    if (diags.empty()) return;
    const TextRange& b = c.before;
    const bool sameLines = c.after.end.line - c.after.start.line == b.end.line - b.start.line;
    const auto lo = static_cast<std::size_t>(
        std::partition_point(diags.begin(), diags.end(),
                             [&b](const DiagRecord& r) { return r.d.range.start.line < b.start.line; }) -
        diags.begin());
    std::size_t m = 0;
    for (; m < multi.size() && multi[m] < lo; ++m) mapRange(diags[multi[m]].d.range, b, c.after);
    bool unsorted = false;
    std::size_t i = lo;
    for (; i < diags.size(); ++i) {
        TextRange& r = diags[i].d.range;
        if (sameLines && r.start.line > b.end.line) break;
        mapRange(r, b, c.after);
        if (i > lo && before(diags[i], diags[i - 1])) unsorted = true;
    }
    if (unsorted)
        std::sort(diags.begin() + static_cast<std::ptrdiff_t>(lo), diags.begin() + static_cast<std::ptrdiff_t>(i),
                  before);
    std::vector<std::size_t> next;
    next.reserve(multi.size() + 1);
    for (std::size_t k = 0; k < m; ++k)
        if (spansLines(diags[multi[k]])) next.push_back(multi[k]);
    for (std::size_t j = lo; j < i; ++j)
        if (spansLines(diags[j])) next.push_back(j);
    for (std::size_t k = m; k < multi.size(); ++k)
        if (multi[k] >= i) next.push_back(multi[k]);
    multi = std::move(next);
}

bool CodeEditor::Impl::nextDiagnostic(bool forward) {
    if (!te) return false;
    Guard g(te);
    const auto a = alive;
    sync();
    if (!*a || !te || diags.empty()) return false;
    const TextPosition caret = te->caret();
    TextPosition target;
    if (forward) {
        const auto it = std::find_if(diags.begin(), diags.end(),
                                     [caret](const DiagRecord& r) { return r.d.range.start > caret; });
        target = it != diags.end() ? it->d.range.start : diags.front().d.range.start;
    } else {
        const auto it = std::partition_point(diags.begin(), diags.end(),
                                             [caret](const DiagRecord& r) { return r.d.range.start < caret; });
        target = it != diags.begin() ? std::prev(it)->d.range.start : diags.back().d.range.start;
    }
    te->setSelection({target, target});
    if (!*a || !te) return true;
    te->revealPosition(target);
    showDiagnosticCard(target);  // its messages, until the next key, edit or selection change
    if (*a && te) flushOrThrow();
    return true;
}

bool CodeEditor::Impl::emitDiagnosticsChanged() {
    const auto a = alive;
    self.diagnosticsChanged.emit();
    return *a && te;
}

std::vector<Diagnostic> CodeEditor::diagnostics() const {
    const Impl& d = *impl_;
    std::vector<Diagnostic> out;
    if (!d.te || !d.current()) return out;
    out.reserve(d.diags.size());
    for (const Impl::DiagRecord& r : d.diags) out.push_back(r.d);
    return out;
}

std::vector<Diagnostic> CodeEditor::diagnosticsAt(TextPosition p) const {
    const Impl& d = *impl_;
    std::vector<Diagnostic> out;
    if (!d.te || !d.current()) return out;
    for (const Impl::DiagRecord& r : d.diags) {
        const TextRange& x = r.d.range;
        if (x.start > p) break;
        if (p < x.end || (x.empty() && x.start == p)) out.push_back(r.d);
    }
    return out;
}

}  // namespace wb::code
