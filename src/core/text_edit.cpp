// TextEdit: the document, selections, keys, pointer, clipboard and caret blink.
#include "widgetbox/text_edit.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>

#include "text_edit_detail.hpp"
#include "text_segment.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/menu.hpp"

namespace wb {

namespace {

// "track" was appended in 3d, "refresh" (ScrollArea's pull-to-refresh indicator) in batch 9,
// "direction-mark" in batch 11b: the indices of the earlier parts never change.
constexpr std::array<std::string_view, 14> kParts{
    "thumb",  "selection",   "placeholder",         "current-line", "find-match", "find-current",
    "gutter", "line-number", "line-number-current", "fold-marker",  "fold",       "track",
    "refresh", "direction-mark"};

// Where a position lands after a change: unchanged before it, moved with the text after it, the
// change's start inside a removed range. At the exact insertion point of a pure insertion it
// stays before the text, unless the view itself made the edit (`after`).
TextPosition mapPosition(TextPosition p, const TextChange& c, bool after) {
    const TextRange& b = c.before;
    if (p < b.start) return p;
    if (p == b.start && b.empty()) return after ? c.after.end : p;
    if (p < b.end) return c.after.start;
    if (p.line == b.end.line) return {c.after.end.line, c.after.end.column + (p.column - b.end.column)};
    return {p.line - b.end.line + c.after.end.line, p.column};
}

// Line breaks in s as TextDocument counts them: "\r\n" and a lone '\r' are one each.
std::size_t countBreaks(std::string_view s) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\n') {
            ++n;
        } else if (s[i] == '\r') {
            ++n;
            if (i + 1 < s.size() && s[i + 1] == '\n') ++i;
        }
    }
    return n;
}

// The byte offset just after the k-th line break of s (k >= 1; s.size() when it has fewer).
std::size_t afterBreaks(std::string_view s, std::size_t k) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\n' && s[i] != '\r') continue;
        if (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ++i;
        if (++n == k) return i + 1;
    }
    return s.size();
}

// A preedit as shown: line breaks and the other control characters (C0 but tab, C1) dropped,
// every byte that does not start a valid sequence U+FFFD.
std::string cleanPreedit(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size();) {
        const std::size_t start = i;
        const char32_t cp = detail::decodeUtf8(in, i);
        if ((cp < 0x20 && cp != U'\t') || (cp >= 0x7F && cp <= 0x9F)) continue;
        if (cp == 0xFFFD && i - start == 1) out += "\xEF\xBF\xBD";
        else out.append(in.substr(start, i - start));
    }
    return out;
}

// Typed text: the control characters (C0 but tab, LF and CR, DEL and C1) dropped; the document
// normalises the rest.
std::string cleanTyped(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size();) {
        const std::size_t start = i;
        const char32_t cp = detail::decodeUtf8(in, i);
        if (cp < 0x20 && cp != U'\t' && cp != U'\n' && cp != U'\r') continue;
        if (cp >= 0x7F && cp <= 0x9F) continue;
        out.append(in.substr(start, i - start));
    }
    return out;
}

// The lines of s, split at "\n", "\r\n" and a lone '\r'; a final line break ends the last line
// rather than starting an empty one.
std::vector<std::string> splitLines(std::string_view s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\n' && s[i] != '\r') continue;
        out.emplace_back(s.substr(start, i - start));
        if (s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n') ++i;
        start = i + 1;
    }
    if (start < s.size()) out.emplace_back(s.substr(start));
    return out;
}

// Sets a flag for a scope (exceptions included).
// Runs f when the scope ends, also when unwinding.
template <class F>
struct ScopeExit {
    F f;
    ~ScopeExit() { f(); }
};

struct FlagScope {
    bool& flag;
    bool old;
    FlagScope(bool& f, bool v) : flag(f), old(f) { flag = v; }
    ~FlagScope() { flag = old; }
    FlagScope(const FlagScope&) = delete;
    FlagScope& operator=(const FlagScope&) = delete;
};

}  // namespace

// ---- construction and the document ----------------------------------------------------------

TextEdit::TextEdit() : TextEdit(std::string_view{}) {}

TextEdit::TextEdit(std::string_view text) : impl_(std::make_unique<Impl>(*this)) {
    setDirections(true, true);
    impl_->attach(std::make_shared<TextDocument>(text));
}

// Teardown blurs a focused editor first (focusChanged cancels the timers); this covers every
// other way a pending timer could outlive it.
TextEdit::~TextEdit() {
    // The touch selection first (its overlay widgets go; a held handle's end is told while the
    // state it reads is alive).
    impl_->hideTouch();
    impl_->touchSel.reset();
    if (Context* c = context()) {
        c->cancelTimer(std::exchange(impl_->blinkTimer, TimerId::Invalid));
        c->cancelTimer(std::exchange(impl_->autoTimer, TimerId::Invalid));
        c->cancelTimer(std::exchange(impl_->refineTimer, TimerId::Invalid));
    }
    impl_->cancelHoverTimer();
    impl_->cancelFindTimers();
    // Runs inside Widget::teardown's dispatch scope, so the menu's removal is deferred.
    impl_->menu.remove();
}

void TextEdit::Impl::attach(std::shared_ptr<TextDocument> d) {
    adjustConn = ScopedConnection{};
    resetConn = ScopedConnection{};
    doc = std::move(d);
    adjustConn = doc->adjusting.connect([this](const TextChange& c) { onAdjusting(c); });
    resetConn = doc->reset.connect([this] { onReset(); });
    resetView();
}

void TextEdit::Impl::resetView() {
    // Every position moved: the touch selection hides (before the drags end, so ending them
    // shows nothing); a held handle's drag is ended without user code.
    hideTouch();
    handleScroll.reset();
    abandonComposition();
    window.line = static_cast<std::size_t>(-1);
    selQueue.clear();
    editTrace.clear();
    removedRows.clear();
    forgetRow();
    sels.assign(1, TextSelection{});
    sticky.assign(1, kUnset);
    trailing.assign(1, 0);
    primary = 0;
    endDrag();
    tapPending = false;
    reveal.reset();
    anchor.reset();
    rows.reset(doc->lineCount(), 1);
    estimated.assign(doc->lineCount(), 0);
    lineBytes.clear();
    estimatedCount = 0;
    dropLayouts();
    if (wrapOn) estimateAll();
    maxWidth = 0;
    findRestart();  // every line is searched again
    clearAllSpans();
    if (anyDecorations() || anyMarkers()) self.tooltipSpotsChanged();
    clearAllDecorations();
    clearAllMarkers();
    clearAllFolds();  // (the row map above shows every line)
    visibleForce = true;  // visibleLinesChanged after the next layout, even when equal
    // Every position moved: the tracked popups close and a rested hover ends, from the next
    // afterLayout (no user code runs here, inside the document's reset).
    ++viewGen;
    ++textGen;
    for (const auto& t : popups) t->lost = true;
    endHover(false);
    self.invalidateLayout();
    self.invalidatePaint();
}

void TextEdit::Impl::onReset() { resetView(); }

void TextEdit::Impl::onAdjusting(const TextChange& c) {
    // A change touching the lines of the selection the preedit replaces ends the composition
    // (before that selection moves); one elsewhere only shifts it.
    if (!preedit.empty()) {
        const TextRange r = sels[primary].range();
        if (c.before.start.line <= r.end.line && c.before.end.line >= r.start.line) abandonComposition();
    }
    window.line = static_cast<std::size_t>(-1);
    ++viewGen;
    ++textGen;
    mapPopups(c);
    if (batchSels) traceEdit(c);
    // The view keeps its first visible row where it is (scroll anchoring): captured before the
    // rows change, moved with the text.
    captureAnchor();
    if (anchor) anchor->pos = mapPosition(anchor->pos, c, false);
    const TextRange& b = c.before;
    // This view's own edit: queued for one pass at its end (flushSels), while the changes come
    // from the last to the first.
    if (batchSels && (selQueue.empty() ||
                      (b.end <= selQueue.back().before.start && selQueue.back().after == editing))) {
        selQueue.push_back({b, c.after.end, editing});
    } else {
        flushSels();
        mapSelections(c);
    }
    // A drag in progress keeps its origin and the selections an Alt press kept on their text.
    if (dragging) {
        dragOrigin = {mapPosition(dragOrigin.anchor, c, false), mapPosition(dragOrigin.caret, c, false)};
        for (std::size_t i = 0; i < dragBase.size(); ++i) {
            TextSelection& k = dragBase[i];
            if (i < dragBaseTrailing.size() && dragBaseTrailing[i] == detail::kRowEnd &&
                k.caret.line >= b.start.line && k.caret.line <= b.end.line)
                dragBaseTrailing[i] = detail::kBefore;
            k = {mapPosition(k.anchor, c, false), mapPosition(k.caret, c, false)};
        }
        colLine = mapPosition({colLine, 0}, c, false).line;
    }
    adjustLayouts(c);
    mapSpans(c);
    if (anyDecorations()) {
        mapDecorations(c);
        self.tooltipSpotsChanged();  // a decoration tooltip shown may have moved away
    }
    if (anyMarkers()) {
        mapMarkers(c);
        self.tooltipSpotsChanged();  // a marker tooltip shown may have moved away
    }
    mapFolds(c);  // after adjustLayouts: the hidden lines' rows are in their new places
    findAdjust(c);
    self.invalidateLayout();
    self.invalidatePaint();
}

void TextEdit::Impl::mapPopups(const TextChange& c) {
    for (const auto& t : popups) {
        // A change touching its line may move the row break: the affinity goes.
        if (t->pos.line >= c.before.start.line && t->pos.line <= c.before.end.line &&
            t->trailing == detail::kRowEnd)
            t->trailing = detail::kBefore;
        t->pos = mapPosition(t->pos, c, false);
    }
}

void TextEdit::Impl::mapSelections(const TextChange& c) {
    // Only the selections on the changed lines are mapped one by one (sels is sorted: found by
    // binary search); the ones on later lines move by the change's line delta, the earlier ones
    // stay. Mapping keeps the order, so merging around the change is all that is left.
    const TextRange& b = c.before;
    const auto lo = static_cast<std::size_t>(
        std::partition_point(sels.begin(), sels.end(),
                             [&](const TextSelection& x) { return x.range().end.line < b.start.line; }) -
        sels.begin());
    const auto hi = static_cast<std::size_t>(
        std::partition_point(sels.begin() + static_cast<std::ptrdiff_t>(lo), sels.end(),
                             [&](const TextSelection& x) { return x.range().start.line <= b.end.line; }) -
        sels.begin());
    for (std::size_t i = lo; i < hi; ++i) {
        TextSelection& s = sels[i];
        // A caret at a row's end on a changed line loses that (its row break may move).
        if (trailing[i] == detail::kRowEnd && s.caret.line >= b.start.line && s.caret.line <= b.end.line)
            trailing[i] = detail::kBefore;
        ++stats.selectionsMapped;
        s.anchor = mapPosition(s.anchor, c, editing);
        s.caret = mapPosition(s.caret, c, editing);
    }
    if (c.after.end.line != b.end.line) {
        for (std::size_t i = hi; i < sels.size(); ++i) {
            sels[i].anchor.line = sels[i].anchor.line - b.end.line + c.after.end.line;
            sels[i].caret.line = sels[i].caret.line - b.end.line + c.after.end.line;
        }
    }
    if (lo < hi) mergeSorted(lo > 0 ? lo - 1 : 0, hi + 1);
}

void TextEdit::Impl::flushSels() {
    if (selQueue.empty()) return;
    // From the first change in the document to the last. Every change's `before` is in the
    // selections' coordinates (the ones queued before it all lie after it).
    std::vector<SelChange> q = std::move(selQueue);
    selQueue.clear();
    std::reverse(q.begin(), q.end());
    const std::size_t k = q.size();
    // The changes applied in sequence (the last one in the document first) move a position that
    // lies after changes [0, i] (and before the others) as one map: a position on line lastLine
    // (the end line of change i) to line finalLine, its column shifted by colShift; one on a later
    // line down by lineShift lines.
    struct Map {
        long long lineShift = 0, colShift = 0;
        std::size_t lastLine = 0, finalLine = 0;
    };
    std::vector<Map> maps(k);
    for (std::size_t i = 0; i < k; ++i) {
        const SelChange& ch = q[i];
        const auto dl = static_cast<long long>(ch.afterEnd.line) - static_cast<long long>(ch.before.end.line);
        const auto dc = static_cast<long long>(ch.afterEnd.column) - static_cast<long long>(ch.before.end.column);
        Map m{dl, dc, ch.before.end.line, ch.afterEnd.line};
        if (i > 0) {
            // Then map i - 1. When change i's text ends on change i - 1's end line, what follows
            // it there moves with that line's columns too.
            const Map& p = maps[i - 1];
            const bool same = ch.afterEnd.line == p.lastLine;
            m.lineShift += p.lineShift;
            m.finalLine = same ? p.finalLine
                               : static_cast<std::size_t>(static_cast<long long>(ch.afterEnd.line) + p.lineShift);
            if (same) m.colShift += p.colShift;
        }
        maps[i] = m;
    }
    // The first and the last of a run of insertions at one position (they land in the order given).
    auto joins = [&](std::size_t a, std::size_t b) {
        return q[a].before.empty() && q[b].before.empty() && q[a].before.start == q[b].before.start;
    };
    std::vector<std::size_t> runEnd(k);
    for (std::size_t i = k; i-- > 0;) runEnd[i] = i + 1 < k && joins(i, i + 1) ? runEnd[i + 1] : i;
    // The first of a chain of pure removals each ending where the next starts (a position at the
    // end of the last goes to the start of the first).
    auto pureRemoval = [&](std::size_t i) { return !q[i].before.empty() && q[i].afterEnd == q[i].before.start; };
    std::vector<std::size_t> chainStart(k);
    for (std::size_t i = 0; i < k; ++i)
        chainStart[i] = i > 0 && pureRemoval(i) && pureRemoval(i - 1) && q[i - 1].before.end == q[i].before.start
                            ? chainStart[i - 1]
                            : i;
    // Map i (changes [0, i] applied; none when i is -1) for a position at or after change i's end.
    auto through = [&](std::ptrdiff_t i, TextPosition r) -> TextPosition {
        if (i < 0) return r;
        const Map& m = maps[static_cast<std::size_t>(i)];
        if (r.line == m.lastLine)
            return {m.finalLine, static_cast<std::size_t>(static_cast<long long>(r.column) + m.colShift)};
        return {static_cast<std::size_t>(static_cast<long long>(r.line) + m.lineShift), r.column};
    };
    // As mapPosition through every change in sequence: a position inside a removed range, or at
    // the end of a pure removal, goes to the removal's start and is mapped through the changes
    // before it from there (so it stays before text inserted at that start, as carets do unless
    // they move past insertions). At most three rounds: after a jump the position is a change's
    // start, which no earlier change contains.
    auto map = [&](TextPosition p) -> TextPosition {
        std::size_t lim = k;
        for (;;) {
            const auto i = static_cast<std::size_t>(
                std::partition_point(q.begin(), q.begin() + static_cast<std::ptrdiff_t>(lim),
                                     [&](const SelChange& ch) {
                                         return ch.before.end < p || (ch.before.end == p && !ch.before.empty());
                                     }) -
                q.begin());
            if (i < lim) {
                const SelChange& ch = q[i];
                if (ch.before.start < p) {  // inside a removed range: its start, through the earlier ones
                    p = ch.before.start;
                    lim = i;
                    continue;
                }
                if (ch.before.empty() && ch.before.start == p && ch.after) {
                    const std::size_t last = runEnd[i];
                    return through(static_cast<std::ptrdiff_t>(last) - 1, q[last].afterEnd);
                }
            }
            if (i > 0 && q[i - 1].before.end == p && pureRemoval(i - 1)) {
                lim = chainStart[i - 1];  // the end of pure removals: their start, through the earlier ones
                p = q[lim].before.start;
                continue;
            }
            return through(static_cast<std::ptrdiff_t>(i) - 1, p);
        }
    };
    // Whether a change touches the line (a trailing caret there loses its affinity).
    auto touched = [&](std::size_t line) {
        const auto it = std::partition_point(q.begin(), q.end(),
                                             [&](const SelChange& ch) { return ch.before.end.line < line; });
        return it != q.end() && it->before.start.line <= line;
    };
    const TextPosition first = q.front().before.start;
    const auto from = static_cast<std::size_t>(
        std::partition_point(sels.begin(), sels.end(), [&](const TextSelection& x) { return x.range().end < first; }) -
        sels.begin());
    const std::vector<TextSelection> old(sels.begin() + static_cast<std::ptrdiff_t>(from), sels.end());
    const std::vector<std::uint8_t> oldTrailing(trailing.begin() + static_cast<std::ptrdiff_t>(from), trailing.end());
    for (std::size_t i = from; i < sels.size(); ++i) {
        TextSelection& s = sels[i];
        if (trailing[i] == detail::kRowEnd && touched(s.caret.line)) trailing[i] = detail::kBefore;
        s.anchor = map(s.anchor);
        s.caret = map(s.caret);
        ++stats.selectionsMapped;
    }
    // Merging once at the end agrees with merging after each change, except where two selections
    // came to touch while both were non-empty and one collapsed afterwards: change by change they
    // merged (and must have: a caret left on the other's caret would type twice). Then (rarely)
    // the changes are applied again one by one.
    bool replay = false;
    for (std::size_t i = from; i + 1 < sels.size() && !replay; ++i) {
        const TextSelection &a = old[i - from], &b = old[i + 1 - from];
        const TextRange ra = sels[i].range(), rb = sels[i + 1].range();
        const bool met = a.range().end < b.range().start && ra.end == rb.start;
        replay = met && ra.empty() != rb.empty() && !a.empty() && !b.empty();
    }
    if (replay) {
        std::copy(old.begin(), old.end(), sels.begin() + static_cast<std::ptrdiff_t>(from));
        std::copy(oldTrailing.begin(), oldTrailing.end(), trailing.begin() + static_cast<std::ptrdiff_t>(from));
        for (auto it = q.rbegin(); it != q.rend(); ++it) {  // in the order they were emitted
            FlagScope own(editing, it->after);
            mapSelections(TextChange{it->before, {it->before.start, it->afterEnd}, {}, {}, 0});
        }
        return;
    }
    mergeSorted(from > 0 ? from - 1 : 0);
}

TextEdit& TextEdit::setText(std::string_view text) {
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->doc->setText(text);
    return *this;
}

std::string TextEdit::text() const { return impl_->doc->text(); }

TextDocument& TextEdit::document() const { return *impl_->doc; }

const std::shared_ptr<TextDocument>& TextEdit::sharedDocument() const { return impl_->doc; }

TextEdit& TextEdit::setDocument(std::shared_ptr<TextDocument> doc) {
    if (!doc) doc = std::make_shared<TextDocument>();
    if (doc == impl_->doc) return *this;
    impl_->attach(std::move(doc));
    return *this;
}

TextEdit& TextEdit::setReadOnly(bool on) {
    if (on != impl_->readOnly) impl_->hideTouch();  // its edit bar's items change
    if (on) impl_->abandonComposition();
    impl_->readOnly = on;
    setReadOnlyState(on);
    if (on && impl_->find.bar) impl_->find.bar->showReplace(false);  // never in read-only mode
    refreshTextInput();  // a focused editor starts or stops the platform's text input now
    return *this;
}

bool TextEdit::readOnly() const { return impl_->readOnly; }

TextEdit& TextEdit::setMaxLength(std::size_t clusters) {
    if (clusters == impl_->maxLength) return *this;
    impl_->maxLength = clusters;
    notifyAccessibilityChanged();  // nothing is drawn
    return *this;
}

std::size_t TextEdit::maxLength() const { return impl_->maxLength; }

TextEdit& TextEdit::setInputFilter(std::function<bool(char32_t)> filter) {
    impl_->inputFilter = std::move(filter);
    return *this;
}

TextEdit& TextEdit::setValidator(std::function<bool(std::string_view)> validator) {
    impl_->validator = std::move(validator);
    return *this;
}

bool TextEdit::acceptsTextInput() const { return enabled() && !impl_->readOnly; }

bool TextEdit::composing() const { return !impl_->preedit.empty(); }

TextEdit& TextEdit::setIndentUsingSpaces(bool on, int width) {
    impl_->indentSpaces = on;
    impl_->indentWidth = std::clamp(width, 1, 16);
    return *this;
}

bool TextEdit::indentUsingSpaces() const { return impl_->indentSpaces; }

int TextEdit::indentWidth() const { return impl_->indentWidth; }

TextEdit& TextEdit::setTabMovesFocus(bool on) {
    impl_->tabMovesFocus = on;
    return *this;
}

bool TextEdit::tabMovesFocus() const { return impl_->tabMovesFocus; }

TextInputOptions TextEdit::textInputOptions() const { return impl_->keyboard; }

TextEdit& TextEdit::setInputKind(TextInputKind kind) {
    if (kind == TextInputKind::Password || kind == impl_->keyboard.kind) return *this;
    impl_->keyboard.kind = kind;
    refreshTextInput();
    return *this;
}

TextInputKind TextEdit::inputKind() const { return impl_->keyboard.kind; }

TextEdit& TextEdit::setCapitalization(Capitalization c) {
    impl_->capitalizationSet = true;  // also when it is the one before: a CodeEditor keeps it
    if (c == impl_->keyboard.capitalization) return *this;
    impl_->keyboard.capitalization = c;
    refreshTextInput();
    return *this;
}

Capitalization TextEdit::capitalization() const { return impl_->keyboard.capitalization; }

TextEdit& TextEdit::setAutocorrect(bool on) {
    impl_->autocorrectSet = true;
    if (on == impl_->keyboard.autocorrect) return *this;
    impl_->keyboard.autocorrect = on;
    refreshTextInput();
    return *this;
}

bool TextEdit::autocorrect() const { return impl_->keyboard.autocorrect; }

TextEdit& TextEdit::setReturnKey(ReturnKey key) {
    if (key == impl_->keyboard.returnKey) return *this;
    impl_->keyboard.returnKey = key;
    refreshTextInput();
    return *this;
}

ReturnKey TextEdit::returnKey() const { return impl_->keyboard.returnKey; }

void TextEdit::useCodeKeyboard() {
    if (!impl_->autocorrectSet) impl_->keyboard.autocorrect = false;
    if (!impl_->capitalizationSet) impl_->keyboard.capitalization = Capitalization::Off;
    refreshTextInput();
}

TextEdit& TextEdit::setEnterSubmits(bool on) {
    impl_->enterSubmits = on;
    return *this;
}

bool TextEdit::enterSubmits() const { return impl_->enterSubmits; }

TextEdit& TextEdit::setLineLimit(std::size_t lines) {
    impl_->lineLimit = lines;
    return *this;
}

std::size_t TextEdit::lineLimit() const { return impl_->lineLimit; }

TextEdit& TextEdit::appendText(std::string_view text) {
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    if (text.empty()) return *this;
    // As of the last layout (true before the first: a new log follows its tail).
    const bool atBottom = scrollOffset().y >= contentSize().h - contentViewportSize().h - 0.5f;
    const std::shared_ptr<TextDocument> doc = impl_->doc;  // a handler may replace it
    const TextPosition end = doc->endPosition();
    const std::size_t lines = doc->lineCount();
    const std::size_t total = lines + countBreaks(text);
    std::vector<TextReplace> edits;
    if (impl_->lineLimit > 0 && total > impl_->lineLimit) {
        // The oldest lines go in the same (unrecorded) edit.
        const std::size_t drop = total - impl_->lineLimit;
        if (drop <= lines - 1) {
            edits.push_back({{{0, 0}, {drop, 0}}, {}});
            edits.push_back({{end, end}, std::string(text)});
        } else {
            // Every current line goes, and the appended text's first drop - (lines - 1) lines.
            edits.push_back({{{0, 0}, end}, std::string(text.substr(afterBreaks(text, drop - (lines - 1))))});
        }
    } else {
        edits.push_back({{end, end}, std::string(text)});
    }
    EditOptions options;
    options.recordUndo = false;
    doc->applyEdits(edits, options);  // by code: a caret at the end stays before the text
    if (atBottom) {
        // The tail wins over keeping the first visible row (offsetRequested drops the anchor); a
        // pending reveal is kept, and applies after it.
        requestOffset({scrollOffset().x, std::numeric_limits<float>::max()});
    }
    return *this;
}

TextEdit& TextEdit::appendLine(std::string_view text) {
    if (impl_->doc->length() == 0) return appendText(text);
    std::string line = "\n";
    line += text;
    return appendText(line);
}

TextEdit& TextEdit::setPlaceholder(std::string text) {
    impl_->placeholder = std::move(text);
    invalidatePaint();
    return *this;
}

const std::string& TextEdit::placeholder() const { return impl_->placeholder; }

TextEdit& TextEdit::setHeightInLines(std::size_t minLines, std::size_t maxLines) {
    impl_->minLines = minLines;
    impl_->maxLines = maxLines;
    invalidateLayout();
    return *this;
}

TextEdit& TextEdit::setWrapMode(WrapMode mode) {
    if (impl_->wrap == mode) return *this;
    impl_->wrap = mode;
    // Wrapped rows scroll vertically only; the row counts change at the next arrange.
    setDirections(mode == WrapMode::Off, true);
    invalidateLayout();
    invalidatePaint();
    return *this;
}

TextEdit& TextEdit::setTextDirection(TextDirection d) {
    if (impl_->direction == d) return *this;
    impl_->direction = d;  // part of what the layouts are kept for (syncKey)
    invalidateLayout();
    invalidatePaint();
    return *this;
}

TextDirection TextEdit::textDirection() const { return impl_->direction; }

TextEdit& TextEdit::setDirectionMarksShown(bool on) {
    if (impl_->marksShown == on) return *this;
    impl_->marksShown = on;  // part of what the layouts are kept for (syncKey)
    invalidateLayout();
    invalidatePaint();
    return *this;
}

bool TextEdit::directionMarksShown() const { return impl_->marksShown; }

TextEdit& TextEdit::setScrollOffset(Vec2 offset) {
    ScrollArea::setScrollOffset(offset);
    return *this;
}

// An explicit offset (also through a ScrollArea reference) wins over keeping the first visible
// row, and the app's own setScrollOffset over a pending reveal.
void TextEdit::offsetRequested() { impl_->anchor.reset(); }

void TextEdit::dropPendingReveals() { impl_->reveal.reset(); }

WrapMode TextEdit::wrapMode() const { return impl_->wrap; }

TextEdit& TextEdit::setTabWidth(int columns) {
    impl_->tabWidth = std::clamp(columns, 1, 16);
    invalidateLayout();
    invalidatePaint();
    return *this;
}

int TextEdit::tabWidth() const { return impl_->tabWidth; }

const TextEditStats& TextEdit::stats() const { return impl_->stats; }

void TextEdit::resetStats() { impl_->stats = {}; }

TextEdit& TextEdit::revealPosition(TextPosition p, RevealAlign align) {
    impl_->reveal = Impl::Reveal{impl_->doc->clamp(p), detail::kBefore, false, align, true};
    invalidateLayout();
    return *this;
}

void TextEdit::userScrolled() { impl_->reveal.reset(); }

std::span<const std::string_view> TextEdit::styleParts() const { return kParts; }

PlatformBackend::Cursor TextEdit::cursor() const {
    return impl_->overBar || impl_->overGutter ? PlatformBackend::Cursor::Arrow : PlatformBackend::Cursor::IBeam;
}

// ---- selections -------------------------------------------------------------------------------

void TextEdit::Impl::normalize() {
    if (sels.empty()) {
        sels.assign(1, TextSelection{});
        sticky.assign(1, kUnset);
        primary = 0;
    }
    sticky.resize(sels.size(), kUnset);
    trailing.resize(sels.size(), 0);
    primary = std::min(primary, sels.size() - 1);
    for (TextSelection& s : sels) {
        s.anchor = doc->clamp(s.anchor);
        s.caret = doc->clamp(s.caret);
    }
    auto before = [](const TextSelection& a, const TextSelection& b) {
        const TextRange ra = a.range(), rb = b.range();
        return ra.start != rb.start ? ra.start < rb.start : ra.end < rb.end;
    };
    if (!std::is_sorted(sels.begin(), sels.end(), before)) {
        std::vector<std::size_t> order(sels.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::stable_sort(order.begin(), order.end(),
                         [&](std::size_t a, std::size_t b) { return before(sels[a], sels[b]); });
        std::vector<TextSelection> outSels;
        std::vector<float> outSticky;
        std::vector<std::uint8_t> outTrailing;
        outSels.reserve(order.size());
        outSticky.reserve(order.size());
        outTrailing.reserve(order.size());
        std::size_t outPrimary = 0;
        for (std::size_t idx : order) {
            if (idx == primary) outPrimary = outSels.size();
            outSels.push_back(sels[idx]);
            outSticky.push_back(sticky[idx]);
            outTrailing.push_back(trailing[idx]);
        }
        sels = std::move(outSels);
        sticky = std::move(outSticky);
        trailing = std::move(outTrailing);
        primary = outPrimary;
    }
    mergeSorted();
    // No selection end stays in hidden lines: the regions hiding it unfold.
    unfoldAtSelections();
}

void TextEdit::Impl::mergeSorted(std::size_t from, std::size_t to) {
    to = std::min(to, sels.size());
    if (from + 1 >= to) return;
    std::size_t w = from, outPrimary = primary;
    for (std::size_t r = from; r < to; ++r) {
        if (w > from) {
            TextSelection& prev = sels[w - 1];
            const TextSelection cur = sels[r];
            const TextRange pr = prev.range(), cr = cur.range();
            if (cr.start < pr.end || (cr.start == pr.end && pr.empty() == cr.empty())) {
                const TextPosition end = std::max(pr.end, cr.end);
                const bool forward = prev.empty() ? cur.caret >= cur.anchor : prev.caret >= prev.anchor;
                // The caret left keeps the side it had on a mixed line; of two on one byte the primary's, else
                // the first one's.
                const TextPosition caret = forward ? end : pr.start;
                const bool first = prev.caret == caret && !(r == primary && cur.caret == caret);
                const TextSelection both = forward ? TextSelection{pr.start, end} : TextSelection{end, pr.start};
                const std::uint8_t side = first ? trailing[w - 1] : cur.caret == caret ? trailing[r] : endSide(both);
                prev = both;
                sticky[w - 1] = kUnset;
                trailing[w - 1] = side == detail::kAfter ? side : detail::kBefore;
                if (r == primary) outPrimary = w - 1;
                continue;
            }
        }
        if (r == primary) outPrimary = w;
        if (w != r) {
            sels[w] = sels[r];
            sticky[w] = sticky[r];
            trailing[w] = trailing[r];
        }
        ++w;
    }
    // Close the gap the merges left.
    const std::size_t gone = to - w;
    if (gone > 0) {
        const auto at = static_cast<std::ptrdiff_t>(w), end = static_cast<std::ptrdiff_t>(to);
        sels.erase(sels.begin() + at, sels.begin() + end);
        sticky.erase(sticky.begin() + at, sticky.begin() + end);
        trailing.erase(trailing.begin() + at, trailing.begin() + end);
        if (primary >= to) outPrimary = primary - gone;
    }
    primary = outPrimary;
}

void TextEdit::Impl::fillSides() {
    trailing.resize(std::min(trailing.size(), sels.size()));
    while (trailing.size() < sels.size()) trailing.push_back(endSide(sels[trailing.size()]));
}

void TextEdit::Impl::setAll(std::vector<TextSelection> s, std::size_t prim, std::vector<std::uint8_t> trail,
                            bool keepRun) {
    abandonComposition();
    selQueue.clear();  // replaced: queued changes are already in the new selections' coordinates
    sels = std::move(s);
    sticky.assign(sels.size(), kUnset);
    trailing = std::move(trail);
    fillSides();
    primary = prim;
    normalize();
    if (!keepRun) doc->breakUndoMerge();
    restartBlink();
    self.invalidatePaint();
}

void TextEdit::Impl::setOne(TextSelection s, std::optional<std::uint8_t> trail, bool keepRun) {
    abandonComposition();
    selQueue.clear();
    sels.assign(1, s);
    sticky.assign(1, kUnset);
    trailing.assign(1, trail.value_or(endSide(s)));
    primary = 0;
    normalize();
    if (!keepRun) doc->breakUndoMerge();
    restartBlink();
    self.invalidatePaint();
}

void TextEdit::Impl::setAllFrom(std::span<const TextSelection> s, std::size_t prim,
                                std::span<const std::uint8_t> trail) {
    abandonComposition();
    selQueue.clear();
    sels.assign(s.begin(), s.end());
    sticky.assign(sels.size(), kUnset);
    trailing.assign(trail.begin(), trail.end());
    fillSides();
    primary = prim;
    normalize();
    doc->breakUndoMerge();
    restartBlink();
    self.invalidatePaint();
}

const std::vector<TextSelection>& TextEdit::selections() const {
    impl_->flushSels();
    return impl_->sels;
}

std::size_t TextEdit::primary() const {
    impl_->flushSels();
    return impl_->primary;
}

TextPosition TextEdit::caret() const {
    impl_->flushSels();
    return impl_->sels[impl_->primary].caret;
}

TextEdit& TextEdit::setSelection(TextSelection s) { return setSelections({s}, 0); }

TextEdit& TextEdit::setSelections(std::vector<TextSelection> s, std::size_t primary) {
    // After an edit of the current input event (a plug-in placing carets after its edit) the typing
    // run goes on and the event's undo step's selections-after follow (when nothing came after its
    // edit; TextDocument::setUndoSelectionsAfter), so redo restores these selections. Otherwise a
    // caret move ends the run, as everywhere.
    const bool inStep = impl_->eventDepth > 0 && impl_->eventRecorded;
    impl_->hideTouch();  // a selection made by code: the touch selection's handles are stale
    impl_->setAll(std::move(s), primary, {}, inStep);
    if (inStep) impl_->doc->setUndoSelectionsAfter(impl_->sels);
    impl_->refreshStatus();  // the find bar's "3 of 120" follows the primary selection
    return *this;
}

std::string TextEdit::selectedText() const {
    impl_->flushSels();
    std::string out;
    for (std::size_t i = 0; i < impl_->sels.size(); ++i) {
        if (i) out += '\n';
        out += impl_->doc->text(impl_->sels[i].range());
    }
    return out;
}

TextEdit& TextEdit::selectAll() {
    impl_->hideTouch();
    impl_->setOne({{0, 0}, impl_->doc->endPosition()});
    return *this;
}

TextEdit& TextEdit::addNextOccurrence() {
    impl_->flushSels();
    impl_->addNextOccurrence();
    return *this;
}

TextSelection TextEdit::Impl::lineAt(std::size_t line) const {
    if (line + 1 < doc->lineCount()) return {{line, 0}, {line + 1, 0}};
    return {{line, 0}, {line, doc->lineLength(line)}};
}

void TextEdit::Impl::copyRanges(std::vector<CopyRange>& out) const {
    std::vector<CopyRange>& v = copyScratch;
    v.clear();
    for (const TextSelection& s : sels) {
        if (!s.empty()) {
            v.push_back({s.range()});
            continue;
        }
        // The caret's whole line with its line break (the last line has none in the document).
        const std::size_t l = s.caret.line;
        if (l + 1 < doc->lineCount()) v.push_back({{{l, 0}, {l + 1, 0}}, true});
        else v.push_back({{{l, 0}, {l, doc->lineLength(l)}}, true, true});
    }
    // A stable insertion sort by start (std::stable_sort takes a buffer): sels are sorted, so
    // only a caret line's start moves back, past the selections on its own line.
    for (std::size_t i = 1; i < v.size(); ++i) {
        const CopyRange r = v[i];
        std::size_t j = i;
        for (; j > 0 && r.range.start < v[j - 1].range.start; --j) v[j] = v[j - 1];
        v[j] = r;
    }
    // Overlapping ranges (a caret line twice, a selection inside or across a caret's line) are
    // taken once.
    out.clear();
    for (const CopyRange& r : v) {
        if (!out.empty() && (r.range.start < out.back().range.end || r.range == out.back().range)) {
            CopyRange& b = out.back();
            b.range.end = std::max(b.range.end, r.range.end);
            b.caret = b.caret || r.caret;
            b.lastLine = b.lastLine || r.lastLine;
        } else {
            out.push_back(r);
        }
    }
    for (CopyRange& r : out) {
        const TextRange& g = r.range;
        r.whole = r.caret && g.start.column == 0 &&
                  (r.lastLine ? g.end == doc->endPosition() : g.end.column == 0 && g.end.line > g.start.line);
    }
}

void TextEdit::Impl::collectCopy(Copied& out) const {
    std::vector<CopyRange>& ranges = copyList;
    copyRanges(ranges);
    out.text.clear();
    out.wholeLine.clear();
    out.group.clear();
    // The pieces' strings are reused in place (their capacity kept), the surplus dropped.
    if (out.pieces.size() > ranges.size()) out.pieces.resize(ranges.size());
    std::size_t group = 0;
    for (std::size_t i = 0; i < ranges.size(); ++i) {
        const CopyRange& r = ranges[i];
        if (i > 0) {
            if (r.range.start != ranges[i - 1].range.end) ++group;
            // Pieces are joined by '\n', except after a whole line (it ends with its break).
            if (!ranges[i - 1].whole) out.text += '\n';
        }
        if (i == out.pieces.size()) out.pieces.emplace_back();
        std::string& piece = out.pieces[i];
        piece.clear();
        // Line by line through a reused buffer (TextDocument::text(range) returns a new string).
        const TextRange g = r.range;
        for (std::size_t line = g.start.line; line <= g.end.line; ++line) {
            if (line > g.start.line) piece += '\n';
            if (line == g.end.line && g.end.column == 0 && line > g.start.line) break;
            doc->lineText(line, copyLineBuf);
            const std::size_t from = line == g.start.line ? std::min(g.start.column, copyLineBuf.size()) : 0;
            const std::size_t to = line == g.end.line ? std::min(g.end.column, copyLineBuf.size()) : copyLineBuf.size();
            if (to > from) piece.append(copyLineBuf, from, to - from);
        }
        if (r.lastLine) piece += '\n';
        out.text += piece;
        out.wholeLine.push_back(r.whole ? 1 : 0);
        out.group.push_back(group);
    }
}

void TextEdit::copy() {
    impl_->flushSels();
    Context* c = context();
    if (!c || !c->platform()) return;
    impl_->collectCopy(impl_->copied);
    c->platform()->setClipboardText(impl_->copied.text);
}

void TextEdit::cut() {
    impl_->flushSels();
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->runEvent(false, [this] { impl_->cut(); });
}

void TextEdit::paste() {
    impl_->flushSels();
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->runEvent(false, [this] { impl_->paste(); });
}

void TextEdit::undo() {
    impl_->flushSels();
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->runEvent(false, [this] { impl_->undoRedo(false); });
}

void TextEdit::redo() {
    impl_->flushSels();
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->runEvent(false, [this] { impl_->undoRedo(true); });
}

// ---- editing ----------------------------------------------------------------------------------

bool TextEdit::Impl::edit(std::vector<TextReplace> per, EditMerge merge, bool collapse,
                          std::vector<std::size_t> past) {
    if (per.empty()) return false;
    past.resize(per.size(), 0);
    lastDeleteDir = 0;
    // Join overlapping ranges (two word deletions reaching into each other); owner[i] is the edit
    // replacement i became part of.
    for (TextReplace& r : per) {
        const TextPosition a = doc->clamp(r.range.start), b = doc->clamp(r.range.end);
        r.range = {std::min(a, b), std::max(a, b)};
    }
    std::vector<std::size_t> order(per.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t x, std::size_t y) { return per[x].range.start < per[y].range.start; });
    std::vector<TextReplace> edits;
    // Per edit, the side of the caret it replaces.
    std::vector<std::uint8_t> sides;
    const auto sideBefore = [&](std::size_t i) { return per.size() == trailing.size() ? trailing[i] : detail::kBefore; };
    std::vector<std::size_t> owner(per.size()), editPast;
    for (std::size_t i : order) {
        if (!edits.empty() && per[i].range.start < edits.back().range.end) {
            edits.back().range.end = std::max(edits.back().range.end, per[i].range.end);
            edits.back().text += per[i].text;
        } else {
            edits.push_back(std::move(per[i]));
            editPast.push_back(past[i]);
            sides.push_back(sideBefore(i));
        }
        owner[i] = edits.size() - 1;
    }
    if (gate(edits) == detail::GateResult::Refused) return false;  // nothing changes
    const bool perSelection = owner.size() == sels.size();
    const std::size_t primaryBefore = primary;
    const std::shared_ptr<TextDocument> keep = doc;  // a handler may replace it (setDocument)
    const std::uint64_t revision = doc->revision();
    EditOptions options;
    options.merge = eventMerge(merge);  // an input event's later edits join its first
    options.selectionsBefore = sels;
    std::vector<TextRange> inserted;
    editTrace.clear();
    removedRows.clear();
    if (collapse)
        for (const TextReplace& r : edits)
            if (r.text.empty() && r.range.start != r.range.end) prepareRemoval(r.range.start.line);
    {
        // This view's own edit: a caret at an insertion point ends after the text (collapse). The
        // selections follow its changes in one pass at the end.
        FlagScope own(editing, collapse);
        FlagScope batch(batchSels, true);
        // Applied when the edit ends, also when a document handler's exception unwinds it (a
        // timer might otherwise write the selections with changes still pending).
        ScopeExit flush{[this] { flushSels(); }};
        inserted = doc->applyEdits(edits, options);
    }
    if (doc != keep) {
        editedPending = true;
        return true;
    }
    flushSels();
    if (doc->revision() == revision) return false;
    noteRecorded();
    if (collapse && inserted.size() == edits.size()) {
        std::vector<TextSelection> next;
        next.reserve(inserted.size());
        for (std::size_t j = 0; j < inserted.size(); ++j) {
            const TextPosition p{inserted[j].end.line, inserted[j].end.column + editPast[j]};
            next.push_back({p, p});
        }
        sels = std::move(next);
        primary = perSelection ? owner[primaryBefore] : 0;
        sidesAfterEdit(sides);
    } else {
        for (std::uint8_t& side : trailing)
            if (side == detail::kRowEnd) side = detail::kBefore;
    }
    sticky.assign(sels.size(), kUnset);
    normalize();
    doc->setUndoSelectionsAfter(sels);
    revealInstant();
    if (collapse) revealTyped(inserted);
    restartBlink();
    self.invalidatePaint();
    editedPending = true;
    return true;
}

void TextEdit::Impl::prepareRemoval(std::size_t line) {
    if (line < layouts.size() && !lineHidden(line) && !plainLine(line)) layout(line);
}

void TextEdit::Impl::traceEdit(const TextChange& c) {
    if (!editTrace.empty() && editTrace.back().start < c.before.end) {  // a later step of an undo or redo
        editTrace.clear();
        removedRows.clear();
    }
    EditTrace& t = editTrace.emplace_back();
    t.start = c.before.start;
    t.end = c.before.end;
    t.afterEnd = c.after.end;
    const std::size_t line = t.start.line;
    if (line >= layouts.size() || !layouts[line] || !layouts[line]->mixed()) return;
    const detail::LineLayout& L = *layouts[line];
    // The layout is still the one before the edit: the changes come from the last to the first, so what lies
    // before them stands in it as it did.
    const std::uint32_t row = rowIn(L, t.start.column);
    const bool known = !removedRows.empty() && removedRows.back().line == &L;
    if (!known || removedRows.back().row != row) {
        RemovedRow& r = removedRows.emplace_back();
        r.line = &L;
        r.row = row;
        r.changed = !known && L.dirtyFrom != detail::LineLayout::kClean;
    }
    RemovedRow& r = removedRows.back();
    if (!c.inserted.empty()) r.changed = true;
    if (r.changed || t.start == t.end) return;
    const std::size_t from = rowStartCol(L, row), to = rowEndCol(L, row);
    if (r.stops.empty()) {
        forgetRow();
        r.stops = rowStops(L, row).stops;
        forgetRow();
        float left = std::numeric_limits<float>::infinity();
        for (const CaretStop& st : r.stops) left = std::min({left, st.x, st.before});
        for (CaretStop& st : r.stops) {
            st.byte -= static_cast<std::uint32_t>(from);
            st.x -= left;
            st.before -= left;
        }
        r.text.assign(to - from, ' ');
    }
    t.row = removedRows.size() - 1;
    const std::size_t end = t.end.line == line ? std::min(t.end.column, to) : to;
    t.span = {t.start.column - from, std::max(end, t.start.column) - from};
    const std::string_view gone = c.removed.substr(0, t.span.second - t.span.first);
    r.text.replace(t.span.first, gone.size(), gone);
}

void TextEdit::Impl::sidesAfterEdit(std::span<const std::uint8_t> before) {
    std::vector<EditTrace> trace = std::exchange(editTrace, {});
    const std::vector<RemovedRow> removed = std::exchange(removedRows, {});
    trailing.assign(sels.size(), detail::kBefore);
    // From the first change in the document on: where each ends now, after the ones before it.
    std::ranges::reverse(trace);
    struct Done {
        TextPosition end;
        bool text = false;
        std::size_t rowStart = 0;       // where the removed text's row starts now, if it does
        std::optional<float> retyped;   // from the row's left edge
        std::size_t row = EditTrace::kNoRow;
    };
    std::vector<Done> done(trace.size());
    std::size_t lastLine = static_cast<std::size_t>(-1), newLine = 0, oldColumn = 0, newColumn = 0;
    std::ptrdiff_t lines = 0;
    std::vector<detail::ByteSpan> spans;
    std::vector<std::optional<float>> at;
    for (std::size_t i = 0; i < trace.size(); ++i) {
        const EditTrace& t = trace[i];
        TextPosition start{static_cast<std::size_t>(static_cast<std::ptrdiff_t>(t.start.line) + lines), t.start.column};
        if (t.start.line == lastLine) start = {newLine, newColumn + (t.start.column - oldColumn)};
        done[i].end = {start.line + (t.afterEnd.line - t.start.line),
                       t.afterEnd.line == t.start.line ? start.column + (t.afterEnd.column - t.start.column)
                                                       : t.afterEnd.column};
        done[i].text = t.afterEnd != t.start;
        if (t.row != EditTrace::kNoRow && !removed[t.row].changed) {
            done[i].row = t.row;
            if (i > 0 && done[i - 1].row == t.row) {
                done[i].rowStart = done[i - 1].rowStart;
            } else {
                spans.clear();
                done[i].rowStart = start.column - std::min(start.column, t.span.first);
            }
            spans.push_back(t.span);
            if (i + 1 == trace.size() || trace[i + 1].row != t.row) {
                detail::retypedAt(removed[t.row].stops, removed[t.row].text, spans, at);
                for (std::size_t k = 0; k < at.size(); ++k) done[i + 1 - at.size() + k].retyped = at[k];
            }
        }
        lastLine = t.end.line;
        oldColumn = t.end.column;
        newLine = done[i].end.line;
        newColumn = done[i].end.column;
        lines = static_cast<std::ptrdiff_t>(newLine) - static_cast<std::ptrdiff_t>(lastLine);
    }
    forgetRow();
    for (std::size_t i = 0; i < sels.size(); ++i) {
        const TextPosition p = sels[i].caret;
        if (!sels[i].empty()) {  // (an undo) with the selected text
            trailing[i] = endSide(sels[i]);
            continue;
        }
        const bool side = i < before.size() && before[i] == detail::kAfter;
        if (side) trailing[i] = detail::kAfter;
        const auto here = std::ranges::equal_range(done, p, {}, &Done::end);
        const auto text = std::ranges::find_if(here, &Done::text);
        if (text != here.end()) {
            trailing[i] = detail::kAfter;
            continue;
        }
        const auto gone = std::ranges::find_if(here, [](const Done& d) { return d.retyped.has_value(); });
        if (gone == here.end() || lineHidden(p.line) || plainLine(p.line)) continue;
        const detail::LineLayout& L = layout(p.line);
        if (!L.mixed()) continue;
        // Only in the row it was removed from; one that starts elsewhere now has other text in it.
        std::uint32_t row = rowIn(L, p.column);
        if (rowStartCol(L, row) != gone->rowStart) row = rowIn(L, p.column, detail::kAfter);
        if (rowStartCol(L, row) != gone->rowStart) continue;
        const std::vector<CaretStop>& stops = rowStops(L, row).stops;
        float left = std::numeric_limits<float>::infinity();
        for (const CaretStop& st : stops) left = std::min({left, st.x, st.before});
        trailing[i] = sideOf(L, p.column, detail::sideAfterRemoval(stops, p.column, *gone->retyped + left, side));
    }
    forgetRow();
}

detail::GateResult TextEdit::Impl::gate(std::vector<TextReplace>& edits, bool structured) {
    const detail::InputRules rules{maxLength, inputFilter, validator};
    if (eventDepth == 0 || !rules.active() || edits.empty()) return detail::GateResult::Accepted;
    if (std::all_of(edits.begin(), edits.end(), [](const TextReplace& r) { return r.text.empty(); }))
        return detail::GateResult::Accepted;  // deletions are never refused
    std::vector<std::size_t> order(edits.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::vector<TextRange> ranges(edits.size());
    for (std::size_t i = 0; i < edits.size(); ++i) {
        const TextPosition a = doc->clamp(edits[i].range.start), b = doc->clamp(edits[i].range.end);
        ranges[i] = {std::min(a, b), std::max(a, b)};
    }
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t x, std::size_t y) { return ranges[x].start < ranges[y].start; });
    for (std::size_t k = 1; k < order.size(); ++k)
        if (ranges[order[k]].start < ranges[order[k - 1]].end) return detail::GateResult::Accepted;  // applyEdits throws
    // The lines the edits touch, as one span; the rest of the document is counted apart.
    const TextPosition spanStart{ranges[order.front()].start.line, 0};
    const std::size_t lastLine = ranges[order.back()].end.line;
    const TextPosition spanEnd{lastLine, doc->lineLength(lastLine)};
    const std::size_t base = doc->offsetOf(spanStart);
    const std::string span = doc->text({spanStart, spanEnd});
    std::vector<detail::GateEdit> gated;
    gated.reserve(edits.size());
    for (std::size_t i : order) {
        // Line breaks as the document will store them, so the clusters count what lands.
        std::string text;
        text.reserve(edits[i].text.size());
        const std::string& in = edits[i].text;
        for (std::size_t j = 0; j < in.size(); ++j) {
            if (in[j] != '\r') text += in[j];
            else if (j + 1 >= in.size() || in[j + 1] != '\n') text += '\n';
        }
        gated.push_back({doc->offsetOf(ranges[i].start) - base, doc->offsetOf(ranges[i].end) - base, std::move(text)});
    }
    const std::size_t outside = maxLength > 0 ? documentClusters() - (gateStops(span).size() - 1) : 0;
    const auto stops = [this](std::string_view s) { return gateStops(s); };
    const auto whole = [&](std::string candidate) {
        std::string all = doc->text({{0, 0}, spanStart});
        all += candidate;
        all += doc->text({spanEnd, doc->endPosition()});
        return all;
    };
    const detail::GateResult r = detail::gateEdits(rules, span, gated, stops, outside, whole, structured);
    if (r != detail::GateResult::Accepted) rejectedPending = true;
    if (r != detail::GateResult::Refused)
        for (std::size_t k = 0; k < order.size(); ++k) edits[order[k]].text = std::move(gated[k].text);
    return r;
}

void TextEdit::Impl::typeText(std::string_view text, EditMerge merge) {
    std::vector<TextReplace> per;
    per.reserve(sels.size());
    for (const TextSelection& s : sels) per.push_back({s.range(), std::string(text)});
    edit(std::move(per), merge, true);
}

void TextEdit::Impl::deleteKey(bool back, bool word) {
    const bool allEmpty = std::all_of(sels.begin(), sels.end(), [](const TextSelection& s) { return s.empty(); });
    std::vector<TextReplace> per;
    per.reserve(sels.size());
    for (const TextSelection& s : sels) {
        if (!s.empty()) {
            per.push_back({s.range(), {}});
            continue;
        }
        const TextPosition c = snap(s.caret);
        if (back) per.push_back({{word ? wordLeft(c) : stepLeft(c), c}, {}});
        else per.push_back({{c, word ? wordRight(c) : stepRight(c)}, {}});
    }
    // A run of plain Backspaces (or Deletes) is one step; a change of direction starts another.
    const EditMerge merge = allEmpty && !word ? EditMerge::Deleting : EditMerge::Never;
    const int dir = back ? -1 : 1;
    if (merge == EditMerge::Deleting && dir != lastDeleteDir) doc->breakUndoMerge();
    // Nothing to delete (at the document's ends) still shows the caret.
    if (!edit(std::move(per), merge, true)) revealCaret();
    lastDeleteDir = merge == EditMerge::Deleting ? dir : 0;
}

std::vector<std::size_t> TextEdit::Impl::touchedLines() const {
    std::vector<std::size_t> out;
    for (const TextSelection& s : sels) {
        const TextRange r = s.range();
        std::size_t last = r.end.line;
        if (last > r.start.line && r.end.column == 0) --last;
        for (std::size_t l = r.start.line; l <= last; ++l)
            if (out.empty() || out.back() < l) out.push_back(l);
    }
    return out;
}

void TextEdit::Impl::indent() {
    const std::string unit = indentSpaces ? std::string(static_cast<std::size_t>(indentWidth), ' ') : "\t";
    const bool spans = std::any_of(sels.begin(), sels.end(),
                                   [](const TextSelection& s) { return s.anchor.line != s.caret.line; });
    if (!spans) {
        typeText(unit, EditMerge::Never);
        return;
    }
    std::vector<TextReplace> per;
    for (std::size_t l : touchedLines()) per.push_back({{{l, 0}, {l, 0}}, unit});
    edit(std::move(per), EditMerge::Never, false);
}

void TextEdit::Impl::outdent() {
    const auto width = static_cast<std::size_t>(indentWidth);
    std::vector<TextReplace> per;
    for (std::size_t l : touchedLines()) {
        // At most indentWidth (<= 16) leading bytes.
        const std::string lead = doc->text({{l, 0}, {l, std::min(width, doc->lineLength(l))}});
        stats.textBytesRead += lead.size();
        std::size_t n = 0;
        if (!lead.empty() && lead[0] == '\t') n = 1;
        else
            while (n < lead.size() && lead[n] == ' ') ++n;
        if (n > 0) per.push_back({{{l, 0}, {l, n}}, {}});
    }
    edit(std::move(per), EditMerge::Never, false);
}

bool TextEdit::Impl::cut() {
    Context* c = self.context();
    if (readOnly || !c || !c->platform()) return false;
    // What copy takes; a caret's last line goes with the line break before it.
    std::vector<TextReplace> per;
    copyRanges(copyList);
    for (const CopyRange& r : copyList) {
        TextRange g = r.range;
        if (r.lastLine && g.start.column == 0 && g.start.line > 0)
            g.start = {g.start.line - 1, doc->lineLength(g.start.line - 1)};
        per.push_back({g, {}});
    }
    // An empty document has nothing to copy or remove.
    if (doc->length() == 0) return false;
    collectCopy(copied);
    c->platform()->setClipboardText(copied.text);  // first: a throw removes nothing
    return edit(std::move(per), EditMerge::Never, true);
}

bool TextEdit::Impl::paste() {
    Context* c = self.context();
    if (readOnly || !c || !c->platform()) return false;
    const std::string text = c->platform()->clipboardText();
    if (text.empty()) return false;
    // This view's own copy goes one piece per selection when there are as many, else one group
    // of touching pieces per selection (what a cut leaves); other text with as many lines as
    // there are selections goes one line each; otherwise the whole text goes to each.
    std::vector<std::string> pieces;
    std::vector<std::uint8_t> whole;
    if (copied.text == text && copied.pieces.size() == sels.size()) {
        pieces = copied.pieces;
        whole = copied.wholeLine;
    } else if (copied.text == text && !copied.group.empty() && copied.group.back() + 1 == sels.size()) {
        pieces.assign(sels.size(), {});
        whole.assign(sels.size(), 1);
        for (std::size_t i = 0; i < copied.pieces.size(); ++i) {
            pieces[copied.group[i]] += copied.pieces[i];
            if (!copied.wholeLine[i]) whole[copied.group[i]] = 0;
        }
    } else if (sels.size() > 1) {
        pieces = splitLines(text);
        if (pieces.size() != sels.size()) pieces.clear();
        whole.assign(pieces.size(), 0);
    }
    std::vector<TextReplace> per;
    std::vector<std::size_t> past(sels.size(), 0);
    per.reserve(sels.size());
    // The replacement that already puts whole lines above a line (several carets on one line
    // share one insert, so each lands below all of them).
    std::size_t aboveIndex = static_cast<std::size_t>(-1), aboveLine = 0;
    for (std::size_t i = 0; i < sels.size(); ++i) {
        const TextSelection& s = sels[i];
        if (pieces.empty()) {
            per.push_back({s.range(), text});
        } else if (whole[i] && s.empty()) {
            // A whole line goes above the caret's line; the caret keeps its column.
            if (aboveIndex != static_cast<std::size_t>(-1) && aboveLine == s.caret.line) {
                per[aboveIndex].text += pieces[i];
                per.push_back({{s.caret, s.caret}, {}});
                continue;
            }
            aboveIndex = per.size();
            aboveLine = s.caret.line;
            per.push_back({{{s.caret.line, 0}, {s.caret.line, 0}}, std::move(pieces[i])});
            past[i] = s.caret.column;
        } else {
            per.push_back({s.range(), std::move(pieces[i])});
        }
    }
    return edit(std::move(per), EditMerge::Never, true, std::move(past));
}

bool TextEdit::Impl::undoRedo(bool redo) {
    if (readOnly) return false;
    lastDeleteDir = 0;
    const std::shared_ptr<TextDocument> keep = doc;
    std::optional<std::vector<TextSelection>> restored;
    editTrace.clear();
    removedRows.clear();
    for (std::size_t i = 0; i < sels.size(); ++i)
        if (i == 0 || sels[i].caret.line != sels[i - 1].caret.line) prepareRemoval(sels[i].caret.line);
    {
        FlagScope batch(batchSels, true);  // the selections follow in one pass at the end
        ScopeExit flush{[this] { flushSels(); }};  // also when a handler's exception unwinds
        restored = redo ? doc->redo() : doc->undo();
    }
    if (!restored) return false;
    editedPending = true;
    if (doc != keep) return true;
    if (!restored->empty()) {
        sels = *restored;
        primary = std::min(primary, sels.size() - 1);
    }
    sidesAfterEdit({});
    sticky.assign(sels.size(), kUnset);
    normalize();
    revealInstant();
    restartBlink();
    self.invalidatePaint();
    return true;
}

void TextEdit::Impl::flushEdited() {
    const std::weak_ptr<int> token = alive;
    if (std::exchange(editedPending, false)) self.edited.emit();
    if (!token.expired() && std::exchange(rejectedPending, false)) {
        // Error, then rejected unless a handler destroyed the editor.
        if (Context* c = self.context()) c->emitFeedback(UiFeedback::Error, &self);
        if (!token.expired()) self.rejected.emit();
    }
}

// ---- IME composition --------------------------------------------------------------------------

void TextEdit::Impl::abandonComposition() {
    if (preedit.empty()) return;
    Context* c = self.context();
    if (c && c->platform() && self.window()) {
        try {
            c->platform()->clearComposition(self.window()->id());
        } catch (...) {
            // Also reached from blur on the destruction path, which must not throw.
        }
    }
    clearPreedit();
}

void TextEdit::Impl::clearPreedit() {
    if (preedit.empty()) return;
    preedit.clear();
    preeditCursor = 0;
    composeLine.reset();
    composeText.clear();
    self.invalidatePaint();
    self.invalidateLayout();  // the line's rows as shown may change
}

bool TextEdit::Impl::handleText(const TextInputEvent& t) {
    endHover(true);
    if (!self.hasFocus() || readOnly) return false;
    // A commit may follow the composition's end (an empty TextEditingEvent) in the event before.
    const bool commit = !preedit.empty() || imeJustEnded;
    clearPreedit();
    const std::string text = cleanTyped(t.utf8);
    if (text.empty()) return true;
    typed(text, commit);
    return true;
}

void TextEdit::Impl::typed(const std::string& text, bool commit) {
    hideTouch();  // typing hides the handles, the caret handle and the bar
    // An IME commit is an undo step of its own, before and after; typed text runs.
    if (commit) doc->breakUndoMerge();
    bool consumed = false;
    if (!offerText(text, consumed)) return;  // the editor is gone
    if (!consumed) typeText(text, commit ? EditMerge::Never : EditMerge::Typing);
    if (commit) doc->breakUndoMerge();
}

void TextEdit::Impl::typePublic(std::string_view text) {
    if (readOnly) return;
    abandonComposition();
    const std::string clean = cleanTyped(text);
    if (!clean.empty()) typed(clean, false);
}

bool TextEdit::Impl::handleEditing(const TextEditingEvent& t) {
    endHover(true);
    if (!self.hasFocus() || readOnly) return false;
    if (preedit.empty() && t.utf8.empty()) return true;  // no composition to end
    // A new composition ends the typing run, so its commit is an undo step of its own.
    if (preedit.empty()) doc->breakUndoMerge();
    const std::string shown = cleanPreedit(t.utf8);
    if (!shown.empty()) hideTouch();
    if (shown.empty()) {
        clearPreedit();
        imeEnded = true;  // a commit in the next event is still the composition's
        return true;
    }
    preedit = shown;
    // The cursor counts code points; unset or past the end puts the caret at the end.
    preeditCursor = preedit.size();
    if (t.cursor >= 0) {
        std::size_t at = 0;
        for (int i = 0; i < t.cursor && at < preedit.size(); ++i) detail::decodeUtf8(preedit, at);
        preeditCursor = at;
    }
    composeLine.reset();
    revealCaret();  // the caret inside the preedit
    restartBlink();
    self.invalidatePaint();
    return true;
}

// ---- caret movement ---------------------------------------------------------------------------

template <class F>
void TextEdit::Impl::moveCarets(F&& to, bool extend, bool keepSticky, bool revealAfter) {
    forgetRow();
    for (std::size_t i = 0; i < sels.size(); ++i) {
        nextTrailing = detail::kBefore;
        const TextPosition p = to(i);
        sels[i].caret = p;
        trailing[i] = nextTrailing;
        if (!extend) sels[i].anchor = p;
        if (!keepSticky) sticky[i] = kUnset;
    }
    nextTrailing = detail::kBefore;
    forgetRow();
    normalize();
    doc->breakUndoMerge();
    restartBlink();
    if (revealAfter) revealCaret();
    self.invalidatePaint();
}

void TextEdit::Impl::pageCarets(int dir, bool extend) {
    const float lh = lineHeight();
    const auto whole = lh > 0 ? static_cast<long long>(std::floor(textBox().h / lh)) : 1;
    const long long page = std::max<long long>(1, whole - 1);
    vertical(dir < 0 ? -page : page, extend);
}

void TextEdit::Impl::vertical(long long by, bool extend) {
    moveCarets(
        [&](std::size_t i) {
            const TextPosition c = snap(sels[i].caret);
            const std::uint8_t side = trailing[i];
            long long target = 0;
            {
                // The caret's row as drawn (rows made exact on the way: a handler may).
                const detail::LineLayout& L = measured(c.line);
                const std::uint32_t row = rowIn(L, c.column, side);
                if (std::isnan(sticky[i])) sticky[i] = across(L, row, xOf(L, c.column, side), self.fromRight());
                target = static_cast<long long>(rows.firstRow(c.line) + row) + by;
            }
            if (target < 0) return TextPosition{};
            if (static_cast<std::size_t>(target) >= rows.totalRows()) {
                // Past the last row: the document's end, or the last shown line's when hidden.
                const TextPosition end = doc->endPosition();
                if (!lineHidden(end.line)) return end;
                const std::size_t line = rows.lineAtRow(rows.totalRows() - 1).first;
                return TextPosition{line, doc->lineLength(line)};
            }
            const std::size_t line = rows.lineAtRow(static_cast<std::size_t>(target)).first;
            const detail::LineLayout& L = measured(line);
            const std::size_t first = rows.firstRow(line);
            const auto at = static_cast<std::size_t>(target);
            const auto sub = static_cast<std::uint32_t>(std::min<std::size_t>(at - std::min(first, at), L.rows - 1));
            const ColumnPlace to = placeAtX(L, sub, fromAcross(L, sub, sticky[i], self.fromRight()));
            nextTrailing = to.side;
            return TextPosition{line, to.col};
        },
        extend, true);
}

char32_t TextEdit::Impl::codePointAt(std::size_t line, std::size_t b) {
    LineWindow& w = window;
    const bool inside = w.line == line && b >= w.base &&
                        (b + 4 <= w.base + w.text.size() || (w.toEnd && b < w.base + w.text.size()));
    if (!inside) {
        const std::size_t len = doc->lineLength(line);
        const std::size_t start = b > LineWindow::kHalf ? b - LineWindow::kHalf : 0;
        const std::size_t end = std::min(len, b + LineWindow::kHalf);
        // The document rounds both ends down to code-point boundaries.
        w.line = line;
        w.base = doc->clamp({line, start}).column;
        w.text = doc->text({{line, w.base}, {line, end}});
        w.toEnd = end == len;
        stats.textBytesRead += w.text.size();
    }
    std::size_t at = b - w.base;
    return detail::decodeUtf8(w.text, at);
}

TextPosition TextEdit::Impl::stepLeft(TextPosition p) {
    const TextPosition c = snap(p);
    if (c.column == 0) return c.line > 0 ? TextPosition{c.line - 1, doc->lineLength(c.line - 1)} : c;
    return {c.line, *prevStop(layout(c.line), c.column)};
}

TextPosition TextEdit::Impl::stepRight(TextPosition p) {
    const TextPosition c = snap(p);
    const auto next = nextStop(layout(c.line), c.column);
    if (!next) return c.line + 1 < doc->lineCount() ? TextPosition{c.line + 1, 0} : c;
    return {c.line, *next};
}

TextPosition TextEdit::Impl::enterLine(TextPosition p, bool forward) {
    if (plainLine(p.line)) return p;
    const detail::LineLayout& L = layout(p.line);
    if (!L.mixed()) return p;
    const bool start = forward && p.column == 0;
    const RowStops& r = rowStops(L, start ? 0 : L.rows - 1);
    const detail::CaretPlace e =
        detail::selectionEdge(r.stops, r.stops.front().byte, r.stops.back().byte, start == L.rtl(), r.mixed);
    nextTrailing = sideOf(L, e.byte, e.after);
    return {p.line, e.byte};
}

bool TextEdit::Impl::wordGoesOn(std::size_t line, std::uint32_t row, detail::CaretPlace to, bool right, bool forward) {
    const detail::LineLayout& L = layout(line);
    if (forward ? row + 1 >= L.rows : row == 0) return false;
    if (detail::moveVisually(rowStops(L, row).stops, to, right, rowStops(L, row).mixed)) return false;
    const auto classAt = [&](std::size_t b) { return detail::charClass(detail::decodeUtf8(rowText(line), b)); };
    const std::size_t crossed = to.after ? prevStop(L, to.byte).value_or(0) : to.byte;
    const int c = classAt(crossed);
    if (c == 0) return true;  // blanks alone: the word is in the next row
    // Cut between the rows: the word's two parts next to each other in the text, and at the rows' edges. What
    // has no width there (a direction mark) is not looked at.
    const auto shown = [&](const std::vector<CaretStop>& s, bool last) {  // the first or last one of a row
        std::size_t k = last ? s.size() - 2 : 0;
        while ((last ? k > 0 : k + 2 < s.size()) && s[k].x == s[k + 1].before) last ? --k : ++k;
        return k;
    };
    const std::vector<CaretStop>& from = rowStops(L, row).stops;
    if (crossed != from[shown(from, forward)].byte) return false;
    const RowStops& next = rowStops(L, forward ? row + 1 : row - 1);
    const std::size_t k = shown(next.stops, !forward);
    if (classAt(next.stops[k].byte) != c) return false;
    // The edge where the way goes on is the one where the word does.
    const float edge = detail::placeX(next.stops, detail::selectionEdge(next.stops, next.stops.front().byte,
                                                                        next.stops.back().byte, !right, next.mixed));
    return edge == (forward ? next.stops[k].x : next.stops[k + 1].before);
}

TextPosition TextEdit::Impl::stepOver(std::size_t i, bool right, bool word) {
    const TextPosition c = snap(sels[i].caret);
    const detail::LineLayout& L = layout(c.line);
    if (!L.mixed() && !readsFromRight(L)) {
        const TextPosition p = outOfFold(right ? (word ? wordRight(c) : stepRight(c)) : (word ? wordLeft(c) : stepLeft(c)),
                                         right);
        return p.line == c.line ? p : enterLine(p, right);
    }
    const bool forward = right != readsFromRight(L);
    std::optional<detail::CaretPlace> to;
    if (L.mixed()) {
        std::uint32_t row = rowIn(L, c.column, trailing[i]);
        detail::CaretPlace from{c.column, trailing[i] != detail::kBefore};
        while (true) {
            const RowStops& r = rowStops(L, row);
            const auto next = word ? detail::moveWordVisually(r.stops, rowText(c.line), from, right, r.mixed)
                                   : detail::moveVisually(r.stops, from, right, r.mixed);
            if (next) to = next;
            if (next && !(word && wordGoesOn(c.line, row, *next, right, forward))) break;
            if (forward ? row + 1 >= L.rows : row == 0) break;
            row = forward ? row + 1 : row - 1;
            // Its other edge is where the caret already is, in the text.
            const RowStops& n = rowStops(L, row);
            from = detail::selectionEdge(n.stops, n.stops.front().byte, n.stops.back().byte, !right, n.mixed);
        }
    }
    if (to) {
        nextTrailing = sideOf(L, to->byte, to->after);
        return {c.line, to->byte};
    }
    if (forward ? c.line + 1 >= doc->lineCount() : c.line == 0) {
        nextTrailing = trailing[i];
        return c;
    }
    return enterLine(outOfFold(forward ? TextPosition{c.line + 1, 0}
                                       : TextPosition{c.line - 1, doc->lineLength(c.line - 1)},
                               forward),
                     forward);
}

TextPosition TextEdit::Impl::collapseTo(std::size_t i, bool right) {
    const TextRange r = sels[i].range();
    const std::size_t line = sels[i].caret.line;
    const bool toEnd = right != (emptyFromRight(doc->lineLength(line)) || (!plainLine(line) && layout(line).rtl()));
    const TextPosition p = toEnd ? r.end : r.start;
    if (plainLine(p.line)) return p;
    const detail::LineLayout& L = layout(p.line);
    if (!L.mixed()) return p;
    // The part of it on the row it ends (or starts) on.
    const std::uint32_t row = rowIn(L, p.column, toEnd ? detail::kAfter : detail::kBefore);
    const std::size_t from = std::max(rowStartCol(L, row), r.start.line == p.line ? r.start.column : 0);
    const std::size_t to = r.end.line == p.line ? std::min(rowEndCol(L, row), r.end.column) : rowEndCol(L, row);
    const RowStops& s = rowStops(L, row);
    // The side of the row that its line reads to (toEnd) or from: `right`, when that is the caret's line.
    const detail::CaretPlace e = detail::selectionEdge(s.stops, from, to, toEnd != L.rtl(), s.mixed);
    nextTrailing = sideOf(L, e.byte, e.after);
    return {p.line, e.byte};
}

TextPosition TextEdit::Impl::wordRight(TextPosition p) {
    p = snap(p);
    const detail::LineLayout& L = layout(p.line);
    const std::size_t len = lineLength(L);
    if (p.column >= len) return p.line + 1 < doc->lineCount() ? TextPosition{p.line + 1, 0} : p;
    auto cls = [&](std::size_t b) { return detail::charClass(codePointAt(p.line, b)); };
    std::size_t i = p.column;
    while (i < len && cls(i) == 0) i = *nextStop(L, i);
    if (i < len) {
        const int c = cls(i);
        while (i < len && cls(i) == c) i = *nextStop(L, i);
    }
    return {p.line, i};
}

TextPosition TextEdit::Impl::wordLeft(TextPosition p) {
    p = snap(p);
    if (p.column == 0) return p.line > 0 ? TextPosition{p.line - 1, doc->lineLength(p.line - 1)} : p;
    const detail::LineLayout& L = layout(p.line);
    auto cls = [&](std::size_t b) { return detail::charClass(codePointAt(p.line, b)); };
    std::size_t i = p.column;
    while (i > 0 && cls(*prevStop(L, i)) == 0) i = *prevStop(L, i);
    if (i > 0) {
        const int c = cls(*prevStop(L, i));
        while (i > 0 && cls(*prevStop(L, i)) == c) i = *prevStop(L, i);
    }
    return {p.line, i};
}

TextPosition TextEdit::Impl::home(TextPosition p) {
    p = snap(p);
    const detail::LineLayout& L = layout(p.line);
    const std::size_t len = lineLength(L);
    std::size_t first = 0;
    while (first < len) {
        const char32_t cp = codePointAt(p.line, first);
        if (cp != U' ' && cp != U'\t') break;
        first = *nextStop(L, first);
    }
    return {p.line, p.column == first ? 0 : first};
}

TextPosition TextEdit::Impl::rowHome(std::size_t i) {
    const TextPosition c = snap(sels[i].caret);
    const detail::LineLayout& L = measured(c.line);
    const std::uint32_t r = rowIn(L, c.column, trailing[i]);
    // A continuation row: its start; the first row: the first non-blank, then column 0.
    if (r > 0) return {c.line, rowStartCol(L, r)};
    return home(c);
}

TextPosition TextEdit::Impl::rowEnd(std::size_t i) {
    const TextPosition c = snap(sels[i].caret);
    const detail::LineLayout& L = measured(c.line);
    const std::uint32_t r = rowIn(L, c.column, trailing[i]);
    if (r + 1 >= L.rows) return {c.line, doc->lineLength(c.line)};
    // Before the spaces hanging at a break at spaces; else at the break, drawn on this row.
    const std::size_t start = rowStartCol(L, r);
    std::size_t e = rowEndCol(L, r);
    bool hung = false;
    while (e > start) {
        const auto p = prevStop(L, e);
        if (!p || !blankAt(L, *p)) break;
        e = *p;
        hung = true;
    }
    if (!hung) nextTrailing = sideOf(L, e, true);
    return {c.line, e};
}

// The run of one word class around the cluster after p (the one before it at the line's end).
TextSelection TextEdit::Impl::wordAt(TextPosition p) {
    p = snap(p);
    const detail::LineLayout& L = layout(p.line);
    const std::size_t len = lineLength(L);
    if (len == 0) return {p, p};
    auto cls = [&](std::size_t b) { return detail::charClass(codePointAt(p.line, b)); };
    std::size_t k = p.column;
    if (k >= len) k = *prevStop(L, len);
    const int c = cls(k);
    std::size_t lo = k, hi = *nextStop(L, k);
    while (lo > 0 && cls(*prevStop(L, lo)) == c) lo = *prevStop(L, lo);
    while (hi < len && cls(hi) == c) hi = *nextStop(L, hi);
    return {{p.line, lo}, {p.line, hi}};
}

// ---- caret blink ------------------------------------------------------------------------------

void TextEdit::Impl::restartBlink() {
    if (!self.hasFocus()) return;
    Context* ctx = self.context();
    if (!ctx) return;
    caretOn = true;
    self.invalidatePaint();
    ctx->cancelTimer(blinkTimer);
    // Cancelled on blur and in the destructor, so the editor is alive whenever it fires.
    struct Tick {
        Impl* d;
        void operator()() const {
            d->blinkTimer = TimerId::Invalid;
            d->caretOn = !d->caretOn;
            d->self.invalidatePaint();
            if (Context* c = d->self.context()) d->blinkTimer = c->addTimer(kCaretBlinkSeconds, Tick{d});
        }
    };
    blinkTimer = ctx->addTimer(kCaretBlinkSeconds, Tick{this});
}

void TextEdit::Impl::stopBlink() {
    if (Context* c = self.context()) c->cancelTimer(blinkTimer);
    blinkTimer = TimerId::Invalid;
    caretOn = true;
}

void TextEdit::focusChanged(bool gained) {
    Impl& d = *impl_;
    d.flushSels();
    if (!gained) d.abandonComposition();
    d.doc->breakUndoMerge();
    // Blur, hide, disable, removal and a move to another window all blur first. Hidden before
    // the drags end, so that ending them shows nothing.
    if (!gained) d.hideTouch();
    d.endDrag();
    d.textDrag.armed = false;
    d.tapPending = false;
    if (gained) d.restartBlink();
    else d.stopBlink();
    invalidatePaint();
}

// ---- drag and auto-scroll ---------------------------------------------------------------------

void TextEdit::Impl::endDrag() {
    dragging = false;
    if (Context* c = self.context()) c->cancelTimer(autoTimer);
    autoTimer = TimerId::Invalid;
    stopHoldDrag();  // a touch hold's drag is a drag too
}

void TextEdit::Impl::dragTo(TextPosition at, std::uint8_t side, TextPosition word) {
    TextSelection cur{dragOrigin.anchor, at};
    const TextRange o = dragOrigin.range();
    if (dragUnit == 1) {
        const TextRange w = wordAt(word).range();
        cur = word < o.start ? TextSelection{o.end, w.start} : TextSelection{o.start, std::max(w.end, o.end)};
    } else if (dragUnit == 2) {
        const TextSelection l = lineAt(at.line);
        cur = at.line < o.start.line ? TextSelection{o.end, l.anchor} : TextSelection{o.start, std::max(l.caret, o.end)};
    }
    // The dragged selection beside the ones an Alt press kept; it is the primary.
    dragAll.assign(dragBase.begin(), dragBase.end());
    dragAll.push_back(cur);
    dragAllTrailing.assign(dragBaseTrailing.begin(), dragBaseTrailing.end());
    dragAllTrailing.resize(dragBase.size(), 0);
    if (dragUnit != 0) side = cur.caret > cur.anchor ? detail::kAfter : detail::kBefore;
    dragAllTrailing.push_back(side);
    setAllFrom(dragAll, dragBase.size(), dragAllTrailing);
}

void TextEdit::Impl::dragAt(Vec2 w) {
    if (dragColumn) {
        columnTo(w);
        return;
    }
    const PointHit h = hitAt(w);
    dragTo(h.at, h.side, h.word);
}

void TextEdit::Impl::columnTo(Vec2 w) {
    syncKey();
    if (rows.totalRows() == 0 || layouts.empty()) return;
    const RowPoint to = rowPointAt(w);
    std::vector<TextSelection> out;
    std::vector<std::uint8_t> trail;
    // One selection per visual row from the press's x to the pointer's (a row too short gets a
    // caret at its end), walked by line so that rows made exact on the way shift nothing.
    auto addRow = [&](std::size_t line, std::uint32_t sub) {
        const detail::LineLayout& L = measured(line);
        if (sub >= L.rows) return;
        const bool right = self.fromRight();
        const ColumnPlace a = placeAtX(L, sub, fromAcross(L, sub, colX, right));
        const ColumnPlace c = placeAtX(L, sub, fromAcross(L, sub, to.across, right));
        out.push_back({{line, a.col}, {line, c.col}});
        trail.push_back(c.side);
    };
    auto rowsOf = [&](std::size_t line) -> std::uint32_t { return rows.rows(line) == 0 ? 0 : measured(line).rows; };
    const bool down = colLine < to.line || (colLine == to.line && colSub <= to.sub);
    for (std::size_t line = colLine;; down ? ++line : --line) {
        if (const std::uint32_t n = rowsOf(line); n > 0) {
            if (down) {
                const std::uint32_t s0 = line == colLine ? std::min(colSub, n - 1) : 0;
                const std::uint32_t s1 = line == to.line ? to.sub : n - 1;
                for (std::uint32_t sub = s0; sub <= s1; ++sub) addRow(line, sub);
            } else {
                const std::uint32_t s0 = line == colLine ? std::min(colSub, n - 1) : n - 1;
                const std::uint32_t s1 = line == to.line ? to.sub : 0;
                for (std::uint32_t sub = s0 + 1; sub-- > s1;) addRow(line, sub);
            }
        }
        if (line == to.line) break;
    }
    if (out.empty()) return;
    const std::size_t last = out.size() - 1;  // the pointer's row is the primary
    setAll(std::move(out), last, std::move(trail));
}

void TextEdit::Impl::addCaretVertical(int dir) {
    // The outermost caret in that direction.
    std::size_t idx = 0;
    for (std::size_t i = 1; i < sels.size(); ++i)
        if (dir < 0 ? sels[i].caret < sels[idx].caret : sels[i].caret > sels[idx].caret) idx = i;
    doc->breakUndoMerge();
    restartBlink();
    const TextPosition c = snap(sels[idx].caret);
    long long target = 0;
    {
        const detail::LineLayout& L = measured(c.line);
        const std::uint8_t side = trailing[idx];
        const std::uint32_t row = rowIn(L, c.column, side);
        if (std::isnan(sticky[idx])) sticky[idx] = across(L, row, xOf(L, c.column, side), self.fromRight());
        target = static_cast<long long>(rows.firstRow(c.line) + row) + dir;
    }
    if (target < 0 || static_cast<std::size_t>(target) >= rows.totalRows()) {
        revealCaret();
        return;
    }
    const float x = sticky[idx];
    const auto at = static_cast<std::size_t>(target);
    const std::size_t line = rows.lineAtRow(at).first;
    const detail::LineLayout& L = measured(line);
    const std::size_t first = rows.firstRow(line);
    const auto sub = static_cast<std::uint32_t>(std::min<std::size_t>(at - std::min(first, at), L.rows - 1));
    const ColumnPlace to = placeAtX(L, sub, fromAcross(L, sub, x, self.fromRight()));
    sels.push_back({{line, to.col}, {line, to.col}});
    sticky.push_back(x);
    trailing.push_back(to.side);
    primary = sels.size() - 1;
    normalize();
    revealCaret();
    self.invalidatePaint();
}

bool TextEdit::Impl::addNextOccurrence() {
    const bool whole = occurrenceWhole && occurrenceSels == sels;
    const TextSelection prim = sels[primary];
    auto finish = [&](bool wholeWords) {
        occurrenceSels = sels;
        occurrenceWhole = wholeWords;
        doc->breakUndoMerge();
        restartBlink();
        revealCaret();
        self.invalidatePaint();
        return true;
    };
    if (prim.empty()) {
        // The word at the caret (the one before it when the caret is after a word).
        const TextPosition c = snap(prim.caret);
        auto blank = [&](const TextSelection& w) {
            const TextRange r = w.range();
            return r.empty() || detail::charClass(codePointAt(r.start.line, r.start.column)) == 0;
        };
        TextSelection w = wordAt(c);
        if (blank(w) && c.column > 0) w = wordAt({c.line, *prevStop(layout(c.line), c.column)});
        if (blank(w)) return false;
        std::vector<TextSelection> all = sels;
        all[primary] = {w.range().start, w.range().end};
        std::vector<std::uint8_t> trail = trailing;
        trail[primary] = endSide(all[primary]);
        setAll(std::move(all), primary, std::move(trail));
        return finish(true);
    }
    const std::string needle = doc->text(prim.range());
    stats.textBytesRead += needle.size();
    const auto found = findOccurrence(needle, sels.back().range().end, whole);
    if (!found) return false;
    std::vector<TextSelection> all = sels;
    all.push_back({found->start, found->end});
    const std::size_t added = all.size() - 1;
    setAll(std::move(all), added, trailing);
    return finish(whole);
}

std::optional<TextRange> TextEdit::Impl::findOccurrence(std::string_view needle, TextPosition from, bool wholeWord) {
    const std::vector<std::string> parts = [&] {
        std::vector<std::string> v;
        std::size_t start = 0;
        for (std::size_t i = 0; i <= needle.size(); ++i) {
            if (i < needle.size() && needle[i] != '\n') continue;
            v.emplace_back(needle.substr(start, i - start));
            start = i + 1;
        }
        return v;
    }();
    // The word classes at the needle's two ends (whole words: the text beyond must differ).
    std::size_t at = 0;
    const int firstClass = detail::charClass(detail::decodeUtf8(needle, at));
    at = needle.size();
    do --at;
    while (at > 0 && (static_cast<unsigned char>(needle[at]) & 0xC0) == 0x80);
    const int lastClass = detail::charClass(detail::decodeUtf8(needle, at));
    auto accept = [&](const TextRange& r) {
        // No overlap with a non-empty selection (a caret inside merges with it).
        auto it = std::partition_point(sels.begin(), sels.end(),
                                       [&](const TextSelection& x) { return x.range().end <= r.start; });
        for (; it != sels.end() && it->range().start < r.end; ++it)
            if (!it->empty()) return false;
        if (!wholeWord) return true;
        if (r.start.column > 0) {
            const std::size_t prev = doc->clamp({r.start.line, r.start.column - 1}).column;
            if (detail::charClass(codePointAt(r.start.line, prev)) == firstClass) return false;
        }
        if (r.end.column < doc->lineLength(r.end.line) &&
            detail::charClass(codePointAt(r.end.line, r.end.column)) == lastClass)
            return false;
        return true;
    };
    const std::size_t n = doc->lineCount();
    const std::size_t k = parts.size() - 1;
    std::string text, other;
    // Every line from `from`'s, wrapping to the start and back to `from`'s line (only before
    // from's column on that second visit).
    for (std::size_t step = 0; step <= n; ++step) {
        const std::size_t l = (from.line + step) % n;
        const bool firstVisit = step == 0, lastVisit = step == n;
        doc->lineText(l, text);
        stats.textBytesRead += text.size();
        auto inWindow = [&](std::size_t col) {
            return (!firstVisit || col >= from.column) && (!lastVisit || col < from.column);
        };
        if (k == 0) {
            for (std::size_t pos = text.find(parts[0]); pos != std::string::npos; pos = text.find(parts[0], pos + 1)) {
                if (lastVisit && pos >= from.column) break;
                if (!inWindow(pos)) continue;
                const TextRange r{{l, pos}, {l, pos + parts[0].size()}};
                if (accept(r)) return r;
            }
            continue;
        }
        // Across lines: this line ends with the first part, the next ones are the middle parts
        // and the last line starts with the last part.
        if (text.size() < parts[0].size() || l + k >= n) continue;
        const std::size_t pos = text.size() - parts[0].size();
        if (!inWindow(pos) || text.compare(pos, std::string::npos, parts[0]) != 0) continue;
        bool match = true;
        for (std::size_t j = 1; j <= k && match; ++j) {
            doc->lineText(l + j, other);
            stats.textBytesRead += other.size();
            match = j < k ? other == parts[j] : other.compare(0, parts[k].size(), parts[k]) == 0;
        }
        const TextRange r{{l, pos}, {l + k, parts[k].size()}};
        if (match && accept(r)) return r;
    }
    return std::nullopt;
}

void TextEdit::Impl::armAutoScroll() {
    Context* ctx = self.context();
    if (!ctx || autoTimer != TimerId::Invalid) return;
    autoLast = ctx->time();
    // Cancelled by endDrag (blur, release, a reset) and in the destructor.
    autoTimer = ctx->addTimer(kAutoScrollFrame, [this] {
        autoTimer = TimerId::Invalid;
        autoScrollStep();
    });
}

void TextEdit::Impl::autoScrollStep() {
    Context* ctx = self.context();
    if (!ctx) return;
    const double now = ctx->time();
    const double dt = std::min(now - autoLast, kAutoScrollMaxStep);
    if (!dragging) {
        // A touch selection handle held at the edge: its end follows the scroll.
        if (!handleScroll || !self.nearAutoScrollEdge(handleScroll->point)) return;
        const HandleScroll h = *handleScroll;
        self.autoScroll(h.point, static_cast<float>(dt));
        // An input event (a DispatchGuard holds it). A tick per caret stop the end scrolls to, as
        // for the finger's own moves (TouchSelection::handleDragged).
        if (handleDragTo(h.caretEnd, h.point, h.caretOnly))
            if (Context* c = self.context()) c->haptic(HapticFeedback::Selection);
        if (handleScroll && !dragging) armAutoScroll();
        return;
    }
    if (!self.nearAutoScrollEdge(dragPos)) return;
    // An input event of its own: the selectionChanged hooks and signal when the drag moved the
    // selections (a hook's edit counts as the event's: edited follows).
    runEvent(true, [&] {
        self.autoScroll(dragPos, static_cast<float>(dt));
        // The pointer leads, not the caret.
        if (holdDrag) holdDragAt(dragPos);
        else dragAt(dragPos);
        armAutoScroll();
    });
}

// ---- input ------------------------------------------------------------------------------------

bool TextEdit::handleEvent(const Event& e) {
    Impl& d = *impl_;
    d.flushSels();
    const bool outer = d.eventDepth == 0;
    // Compared only by an outer event (runEvent's scratch: nested events never touch it).
    std::vector<TextSelection>& before = d.eventSelsBefore;
    if (outer) before.assign(d.sels.begin(), d.sels.end());
    // The composition ended in the event before this one (only).
    d.imeJustEnded = std::exchange(d.imeEnded, false);
    const std::weak_ptr<int> token = d.alive;
    bool consumed = false;
    bool selectionMoved = false;
    try {
        // The event: dispatch (the plug-ins' keyDown, textInput and pointerDown hooks run inside),
        // then the edited hooks and the selectionChanged hooks; the signals follow below.
        // A throw ends the event here; an edited it owes stays pending for the next one (2e-1),
        // but a gutter press is emitted before the exception propagates (never at a later event).
        Impl::EventScope scope(d);
        if (auto* p = std::get_if<PointerEvent>(&e)) consumed = d.handlePointer(e, *p);
        else if (auto* k = std::get_if<KeyEvent>(&e)) consumed = d.handleKey(*k);
        else if (auto* t = std::get_if<TextInputEvent>(&e)) consumed = d.handleText(*t);
        else if (auto* c = std::get_if<TextEditingEvent>(&e)) consumed = d.handleEditing(*c);
        else if (std::holds_alternative<ScrollEvent>(e)) consumed = ScrollArea::handleEvent(e);
        // Gamepad input is not consumed.
        if (token.expired()) return true;
        if (!outer) return consumed;  // (an event delivered from a hook) the outer one ends it
        if (!d.editedHooks()) return true;
        d.flushSels();
        if (d.sels != before) {
            selectionMoved = true;
            d.refreshStatus();  // the find bar's "3 of 120" follows the primary selection
            if (!d.selectionHooks()) return true;
        }
    } catch (...) {
        if (outer && !token.expired())
            if (std::optional<Impl::GutterPress> press = std::exchange(d.gutterPress, std::nullopt))
                gutterPressed.emit(press->id, press->line, press->event);
        throw;
    }
    const bool wasEdited = std::exchange(d.editedPending, false);
    const bool wasRejected = std::exchange(d.rejectedPending, false);
    const bool submits = std::exchange(d.submitPending, false);
    const bool foldsInput = std::exchange(d.foldsInput, false);
    std::optional<Impl::GutterPress> press = std::exchange(d.gutterPress, std::nullopt);
    const bool hoverEnd = std::exchange(d.hoverEndNow, false);
    const bool pointerMove = std::exchange(d.pointerMovedNow, false);
    const std::optional<TextPosition> pointerAt = d.pointerAt;
    // A gutter press, last (its handler may remove this editor); also when a handler before it
    // throws (then before the exception propagates).
    auto emitPress = [&] {
        if (press && !token.expired()) gutterPressed.emit(press->id, press->line, press->event);
    };
    try {
        if (hoverEnd) hoverEnded.emit();
        if (!token.expired() && pointerMove) pointerMoved.emit(pointerAt);
        if (!token.expired() && selectionMoved) selectionChanged.emit();
        if (wasEdited && !token.expired()) edited.emit();
        if (wasRejected && !token.expired()) {
            if (Context* c = context()) c->emitFeedback(UiFeedback::Error, this);
            if (!token.expired()) rejected.emit();
        }
        if (foldsInput && !token.expired()) foldsChanged.emit();
        if (submits && !token.expired()) submitted.emit();
    } catch (...) {
        emitPress();
        throw;
    }
    emitPress();
    return consumed;
}

bool TextEdit::Impl::handleKey(const KeyEvent& k) {
    if (k.down) endHover(true);
    if (!k.down || !self.hasFocus()) return false;
    // Any key hides the touch selection; Escape and Back while its bar shows only close it.
    if (touchShown()) {
        const bool bar = touchSel->barShown();
        hideTouch();
        if (bar && (k.key == Key::Escape || k.key == Key::Back)) return true;
    }
    // The plug-ins first (not while composing: the input method owns the keys then).
    if (preedit.empty()) {
        bool used = false;
        if (!offerKey(k, used) || used) return true;
    }
    // The context-menu keys are declined, so the window opens the context menu (built now when
    // no layout has built it yet).
    if (!k.mods.ctrl && !k.mods.alt && !k.mods.super && (k.key == Key::Menu || (k.key == Key::F10 && k.mods.shift))) {
        ensureMenu();
        return false;
    }
    if (!preedit.empty()) {
        // The input method owns the keys while composing: nothing edits or moves. Tab, Escape,
        // Back, PageUp and PageDown still bubble.
        switch (k.key) {
        case Key::Tab:
        case Key::Escape:
        case Key::Back:
        case Key::PageUp:
        case Key::PageDown: return false;
        default: return true;
        }
    }
    // Ctrl+Alt is AltGr on Windows layouts: never a shortcut.
    const bool primaryMod = k.mods.primary && !k.mods.alt;
    const bool altOnly = k.mods.alt && !k.mods.ctrl && !k.mods.super;
    const bool anyMod = k.mods.ctrl || k.mods.super || k.mods.alt;
    const bool shift = k.mods.shift;
    switch (k.key) {
    case Key::A: case Key::C: case Key::V: case Key::X: case Key::Z: case Key::Y: case Key::Space:
        if (altOnly) return false;
        break;
    default: break;
    }
    switch (k.key) {
    case Key::Left:
    case Key::Right: {
        const bool right = k.key == Key::Right;
        moveCarets(
            [&](std::size_t i) {
                return primaryMod || shift || sels[i].empty() ? stepOver(i, right, primaryMod) : collapseTo(i, right);
            },
            shift);
        return true;
    }
    case Key::Up:
    case Key::Down:
        if (shift && altOnly) addCaretVertical(k.key == Key::Up ? -1 : 1);
        else vertical(k.key == Key::Up ? -1 : 1, shift);
        return true;
    case Key::PageUp:
    case Key::PageDown:
        pageCarets(k.key == Key::PageUp ? -1 : 1, shift);
        return true;
    case Key::Home:
        moveCarets([&](std::size_t i) { return primaryMod ? TextPosition{} : rowHome(i); }, shift);
        return true;
    case Key::End:
        moveCarets([&](std::size_t i) { return primaryMod ? doc->endPosition() : rowEnd(i); }, shift);
        return true;
    case Key::Backspace:
    case Key::Delete:
        if (readOnly) return false;
        deleteKey(k.key == Key::Backspace, primaryMod);
        return true;
    case Key::Enter:
        // Ctrl, Cmd or Alt with Enter are left to the host's bindings (a submit).
        if (anyMod) return false;
        if (enterSubmits && !shift) {
            if (!k.repeat) submitPending = true;  // a held Enter submits once
            return true;
        }
        if (readOnly) return false;
        typeText("\n", EditMerge::Never);
        return true;
    case Key::Tab:
        // Ctrl+Tab (and Cmd or Alt with Tab) always reach the window: the way out of the editor.
        if (readOnly || anyMod || tabMovesFocus) return false;
        if (shift) outdent();
        else indent();
        return true;
    case Key::A:
        if (primaryMod) self.selectAll();
        return primaryMod || !readOnly;
    case Key::C:
        if (primaryMod) self.copy();
        return primaryMod || !readOnly;
    case Key::X:
        if (readOnly) return false;
        if (primaryMod) cut();
        return true;
    case Key::V:
        if (readOnly) return false;
        if (primaryMod) paste();
        return true;
    case Key::Z:
        if (readOnly) return false;
        if (primaryMod) undoRedo(shift);
        return true;
    case Key::Y:
        if (readOnly) return false;
        if (primaryMod) undoRedo(true);
        return true;
    case Key::D:
        if (!primaryMod) return false;
        addNextOccurrence();
        return true;
    case Key::F:
        if (!primaryMod) return false;
        self.openFind(false);
        return true;
    case Key::H:
        if (!primaryMod) return false;
        self.openFind(!readOnly);
        return true;
    case Key::LeftBracket:
    case Key::RightBracket:
        // Primary+Shift+[ folds the innermost region at the caret, Primary+Shift+] unfolds it.
        if (!primaryMod || !shift) return false;
        foldAtCaret(k.key == Key::LeftBracket);
        return true;
    case Key::F3:
        if (anyMod || find.pattern.empty()) return false;
        findStep(!shift);
        return true;
    case Key::Escape:
        // An open find bar closes first; then several selections collapse to the primary; then
        // it bubbles.
        if (self.findOpen()) {
            self.closeFind();
            return true;
        }
        if (sels.size() < 2) return false;
        setOne(sels[primary], trailing[primary]);
        revealCaret();
        return true;
    case Key::Space:
        // Plain and Shift+Space type (the text arrives as a TextInputEvent); Ctrl, Cmd or Alt with
        // Space are left to the host's bindings (a completion trigger).
        return !readOnly && !anyMod;
    default: return false;
    }
}

void TextEdit::Impl::contextPressAt(Vec2 pos) {
    syncKey();
    if (rows.totalRows() > 0 && !layouts.empty()) {
        const PointHit h = hitAt(pos);
        const bool inside = std::any_of(sels.begin(), sels.end(), [&](const TextSelection& x) {
            return !x.empty() && hitInside(h, x.range());
        });
        if (!inside) {
            setOne({h.at, h.at}, h.side == detail::kAfter ? h.side : detail::kBefore);
            reveal.reset();
        }
    }
    ensureMenu();
}

void TextEdit::touchContextPress(Vec2 point) {
    Impl& d = *impl_;
    // An editor that cannot take focus passes a touch hold's question about its own edit menu on
    // to its ancestors (contextMenuFor): their menu opens over it and its caret stays (ruling
    // F-I2). A host menu (setContextMenu) is still this editor's, and the caret moves as usual.
    if (!isFocusable() && (!contextMenu() || contextMenu() == d.menu.get())) return;
    // The scrollbars and the gutter open no menu of the text (contextMenuFor).
    if (ScrollArea::claimsPointerAt(point, PointerType::Touch) || d.gutterBox().contains(point)) return;
    Context* c = context();
    if (!c) return;
    Context::DispatchGuard guard(*c);  // selectionChanged handlers may remove this TextEdit
    d.runEvent(true, [&] { d.contextPressAt(point); });
}

bool TextEdit::Impl::handlePointer(const Event& e, const PointerEvent& p) {
    const bool touch = p.type == PointerType::Touch;
    // The finger a touch hold gave the editor: its drag selects by words (or moves the caret).
    if (holdDrag && touch && p.pointerId == holdId && p.action != PointerAction::Down) {
        switch (p.action) {
        case PointerAction::Move:
            if (!self.holdsCapture(p)) {
                endHoldDrag();
                return false;
            }
            // Hidden meanwhile (a key, a press elsewhere): the drag ends where it is.
            if (!holdCaret && (!touchSel || !touchSel->active())) {
                endDrag();
                return true;
            }
            if (!holdMoved) {
                const Vec2 d = p.pos - holdPos;
                const Context* c = self.context();
                const float slop = c ? c->gestureSettings().touchSlop : 0.f;
                if (d.x * d.x + d.y * d.y <= slop * slop) return true;
                holdMoved = true;
                if (!holdCaret) touchSelection().setDragging(true);  // the bar hides while it drags
            }
            dragPos = p.pos;
            holdDragAt(p.pos);
            if (self.nearAutoScrollEdge(p.pos)) armAutoScroll();
            return true;
        case PointerAction::Up:
        case PointerAction::Cancel: endHoldDrag(); return true;
        default: return false;
        }
    }
    const bool sameDrag = dragging && dragType == p.type && dragId == p.pointerId;
    const bool sameTap = tapPending && tapType == p.type && tapId == p.pointerId;
    switch (p.action) {
    case PointerAction::Down: {
        endHover(true);
        pressTookMenu = false;
        textDrag.armed = false;
        if (holdDrag) {
            // Another pointer: the hold's drag ends where it is. A second finger does nothing
            // more here (the selection stays); a mouse or pen press goes on (and hides).
            endHoldDrag();
            if (touch) return false;
        }
        if (!touch) hideTouch();  // any mouse or pen press, any button
        // A mouse or pen press in the gutter (not on a scrollbar over it) belongs to the gutter:
        // it never places the caret (the line numbers select their line).
        if (!touch && !self.ScrollArea::claimsPointerAt(p.pos, p.type) && gutterBox().contains(p.pos)) {
            syncKey();
            if (const std::optional<GutterHit> hit = gutterAt(p.pos)) pressGutter(*hit, p);
            return true;
        }
        // A press on the box after a folded line unfolds it (the caret stays).
        if (!touch && p.button == 0 && !self.ScrollArea::claimsPointerAt(p.pos, p.type)) {
            if (const std::optional<std::size_t> line = foldBoxAt(p.pos)) {
                self.unfold(*line);
                foldsInput = true;
                return true;
            }
        }
        // A mouse or pen press on the text is offered to the plug-ins first.
        if (!touch && !plugins.empty() && !self.ScrollArea::claimsPointerAt(p.pos, p.type)) {
            bool used = false;
            if (!offerPress(p, positionAt(p.pos), used)) return true;
            if (used) {
                pressTookMenu = p.button == 2;  // the window's context click opens nothing
                return true;
            }
        }
        // A press in the text drops the composition first (not one on the scrollbars).
        if (touch || (p.button == 0 && !self.ScrollArea::claimsPointerAt(p.pos, p.type))) abandonComposition();
        if (touch) {
            // Never consumed: the ScrollArea pans from this Down; a tap places the caret on lift.
            tapPending = true;
            tapPanned = false;
            tapType = p.type;
            tapId = p.pointerId;
            return self.ScrollArea::handleEvent(e);
        }
        // A secondary press on the text outside every non-empty selection puts one caret there
        // first; the window then opens the context menu (built now when no layout has yet).
        if (p.button == 2 && !self.ScrollArea::claimsPointerAt(p.pos, p.type)) {
            contextPressAt(p.pos);
            return true;
        }
        // A column selection: Alt+Shift with the primary button, or the middle button.
        const bool altKey = p.mods.alt && !p.mods.ctrl && !p.mods.super;
        const bool column = (p.button == 0 && altKey && p.mods.shift) || p.button == 1;
        // The scrollbars belong to the ScrollArea.
        if ((p.button != 0 && !column) || self.ScrollArea::claimsPointerAt(p.pos, p.type))
            return self.ScrollArea::handleEvent(e);
        if (!self.hasFocus()) self.focus();
        // A press inside the primary selection may drag its text (released in place: a caret).
        if (!column && detail::TextDragState::canArm(p) && !self.isDragSource() && !sels[primary].empty()) {
            const TextRange r = sels[primary].range();
            const PointHit h = hitAt(p.pos);
            // Beside a row's text is not on the selection, unless its line break is.
            if (hitInside(h, r) && (!h.past || r.end.line > h.at.line)) {
                textDrag.arm(p);
                dragging = false;
                return true;
            }
        }
        dragBase.clear();
        dragBaseTrailing.clear();
        dragColumn = column;
        if (column) {
            syncKey();
            if (rows.totalRows() == 0 || layouts.empty()) return true;
            const RowPoint rp = rowPointAt(p.pos);
            colLine = rp.line;
            colSub = rp.sub;
            colX = rp.across;
            columnTo(p.pos);
        } else {
            const PointHit h = hitAt(p.pos);
            const TextPosition at = h.at;
            dragUnit = p.clicks == 2 ? 1 : p.clicks >= 3 ? 2 : 0;
            // Alt+click on one of several carets removes it.
            if (altKey && !p.mods.shift && p.clicks == 1 && sels.size() > 1) {
                const auto it = std::find_if(sels.begin(), sels.end(),
                                             [&](const TextSelection& x) { return x.empty() && x.caret == at; });
                if (it != sels.end()) {
                    const auto i = static_cast<std::size_t>(it - sels.begin());
                    std::vector<TextSelection> rest = sels;
                    std::vector<std::uint8_t> restTrailing = trailing;
                    rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(i));
                    restTrailing.erase(restTrailing.begin() + static_cast<std::ptrdiff_t>(i));
                    const std::size_t prim = primary > i ? primary - 1 : std::min(primary, rest.size() - 1);
                    setAll(std::move(rest), prim, std::move(restTrailing));
                    reveal.reset();
                    return true;
                }
            }
            // Alt adds the press's caret, word or line (and its drag) to the selections.
            if (altKey) {
                dragBase = sels;
                dragBaseTrailing = trailing;
            }
            if (p.clicks == 2) dragOrigin = wordAt(h.word);
            else if (p.clicks >= 3) dragOrigin = lineAt(at.line);
            else if (p.mods.shift && !altKey) dragOrigin = {sels[primary].anchor, at};
            else dragOrigin = {at, at};
            // Past the end of a row that breaks: the caret stays on that row.
            dragTo(at, h.side, h.word);
        }
        reveal.reset();
        dragging = true;
        dragType = p.type;
        dragId = p.pointerId;
        dragPos = p.pos;
        return true;
    }
    case PointerAction::Move: {
        if (textDrag.armedBy(p)) {
            if (!self.holdsCapture(p)) {
                textDrag.armed = false;
                return false;
            }
            if (!textDrag.passed(p)) return true;
            textDrag.armed = false;
            if (startTextDrag(p)) return true;
            // The session refused: select from the press, as a press outside the selection does.
            const TextPosition from = positionAt(textDrag.pos);
            dragBase.clear();
            dragBaseTrailing.clear();
            dragColumn = false;
            dragUnit = 0;
            dragOrigin = {from, from};
            dragging = true;
            dragType = p.type;
            dragId = p.pointerId;
            dragPos = p.pos;
            dragAt(p.pos);
            return true;
        }
        if (sameDrag) {
            if (!self.holdsCapture(p)) {
                endDrag();
                return false;
            }
            dragPos = p.pos;
            dragAt(p.pos);
            if (self.nearAutoScrollEdge(p.pos)) armAutoScroll();
            return true;
        }
        if (!touch && !self.captureWithin(p)) {
            hoverMove(p);
            // Hover: the cursor is an IBeam over the text, an arrow over the scrollbars.
            const bool bar = self.ScrollArea::claimsPointerAt(p.pos, p.type);
            const bool gutter = !bar && gutterBox().contains(p.pos);
            if (bar != overBar || gutter != overGutter) {
                overBar = bar;
                overGutter = gutter;
                self.refreshCursor();
            }
        }
        const bool consumed = self.ScrollArea::handleEvent(e);
        if (consumed && sameTap) tapPanned = true;
        return consumed;
    }
    case PointerAction::Up: {
        if (textDrag.armedBy(p)) {
            textDrag.armed = false;
            std::uint8_t side = detail::kBefore;
            const TextPosition at = positionAt(textDrag.pos, &side);
            setOne({at, at}, side);
            restartBlink();
            return true;
        }
        if (sameDrag) {
            endDrag();
            return true;
        }
        if (sameTap) {
            tapPending = false;
            if (!tapPanned && self.holdsCapture(p) && self.visibleBounds().contains(p.pos)) {
                hideTouch();  // a tap in the editor ends the touch selection (D3)
                // A tap in the gutter reaches the host without moving the caret.
                if (gutterBox().contains(p.pos)) {
                    if (const std::optional<GutterHit> hit = gutterAt(p.pos)) {
                        const GutterColumn colAt = gutterColumns()[hit->column];
                        // A tap on a fold arrow toggles it.
                        if (colAt.gutter == GutterColumn::kFolding && self.toggleFold(hit->line)) foldsInput = true;
                        gutterPress = GutterPress{columnId(colAt), hit->line, p};
                    }
                } else if (const std::optional<std::size_t> line = foldBoxAt(p.pos)) {
                    self.unfold(*line);
                    foldsInput = true;
                } else {
                    std::uint8_t side = detail::kBefore;
                    const TextPosition at = positionAt(p.pos, &side);
                    setOne({at, at}, side == detail::kAfter ? side : detail::kBefore);
                    showCaretHandle();
                }
            }
        }
        return self.ScrollArea::handleEvent(e);
    }
    case PointerAction::Cancel:
        endHover(true);
        if (textDrag.armedBy(p)) textDrag.armed = false;
        if (sameTap) tapPending = false;
        if (sameDrag) endDrag();
        return self.ScrollArea::handleEvent(e);
    case PointerAction::Leave:
        endHover(true);
        return self.ScrollArea::handleEvent(e);
    }
    return false;
}

// ---- text drag and drop ------------------------------------------------------------------------

bool TextEdit::Impl::startTextDrag(const PointerEvent& p) {
    const TextRange r = sels[primary].range();
    DragData data;
    DragOptions options;
    detail::prepareTextDrag(data, options, doc->text(r), readOnly, textDrag, [this] { dragMovedOut(); });
    textDrag.revision = doc->revision();
    dragDoc = doc;
    dragRange = r;
    if (self.startDrag(p, std::move(data), std::move(options))) return true;
    textDrag.active = false;
    return false;
}

void TextEdit::Impl::dragMovedOut() {
    flushSels();
    if (readOnly || dragDoc.lock() != doc || doc->revision() != textDrag.revision) return;
    std::optional<Context::DispatchGuard> guard;  // a handler may remove this editor
    if (Context* c = self.context()) guard.emplace(*c);
    const TextRange r = dragRange;
    runEvent(true, [&] {
        abandonComposition();
        hideTouch();
        std::vector<TextReplace> per{{r, {}}};
        edit(std::move(per), EditMerge::Never, true);
    });
}

bool TextEdit::Impl::dropInsert(TextPosition at, std::string text) {
    std::vector<TextReplace> per{{{at, at}, std::move(text)}};
    // The gate first: a refused drop leaves the composition and the focus (rejected is owed).
    std::vector<TextReplace> probe = per;
    if (gate(probe) == detail::GateResult::Refused) return false;
    abandonComposition();
    hideTouch();
    // One replacement: edit leaves one caret after it, whatever the selections were.
    if (!edit(std::move(per), EditMerge::Never, true)) return false;
    if (!self.hasFocus()) self.focus();
    return true;
}

bool TextEdit::Impl::dropMove(TextPosition at) {
    const TextRange r = dragRange;
    std::vector<TextReplace> per{{r, {}}, {{at, at}, doc->text(r)}};
    // A move must pass untrimmed: a trim would lose the text it deletes (rejected is owed).
    std::vector<TextReplace> probe = per;
    if (gate(probe) != detail::GateResult::Accepted) return false;
    abandonComposition();
    hideTouch();
    if (!edit(std::move(per), EditMerge::Never, true)) return false;
    textDrag.droppedOnSelf = true;
    // edit left a caret after each replacement: the one after the moved text stays.
    flushSels();
    if (sels.size() > 1) {
        const TextSelection caret = at < r.start ? sels.front() : sels.back();
        setOne(caret, detail::kAfter);
        doc->setUndoSelectionsAfter(sels);
        revealInstant();  // edit showed one of the two
        // The moved text ends at the caret: its last line is in view as typed text is.
        const TextPosition end = caret.caret;
        const std::size_t size = r.start.line == r.end.line ? r.end.column - r.start.column : end.column;
        const TextRange moved{{end.line, end.column - size}, end};
        revealTyped({&moved, 1});
    }
    if (!self.hasFocus()) self.focus();
    return true;
}

void TextEdit::Impl::clearDropCaret() {
    if (!dropAt) return;
    dropAt.reset();
    dropSide = detail::kBefore;
    self.invalidatePaint();
}

TextEdit& TextEdit::setDropEnabled(bool on) {
    impl_->dropEnabled = on;
    if (!on) impl_->clearDropCaret();
    return *this;
}

bool TextEdit::dropEnabled() const { return impl_->dropEnabled; }

std::optional<TextPosition> TextEdit::dropCaret() const { return impl_->dropAt; }

DropAction TextEdit::dragOver(const DragEvent& e) {
    Impl& d = *impl_;
    // A DropHandler the app set is authoritative: it alone answers, as on a plain widget.
    if (hasDropHandler()) {
        d.clearDropCaret();
        return Widget::dragOver(e);
    }
    const DropAction a =
        d.dropEnabled && enabled() && !d.readOnly ? detail::textDropAction(e, *this) : DropAction::Ignore;
    if (a == DropAction::Ignore) {
        d.clearDropCaret();
        return a;
    }
    std::uint8_t side = detail::kBefore;
    const TextPosition at = d.positionAt(e.pos, &side);
    if (side == detail::kRowEnd) side = detail::kBefore;
    if (d.dropAt != at || d.dropSide != side) {
        d.dropAt = at;
        d.dropSide = side;
        invalidatePaint();
    }
    return a;
}

void TextEdit::dragLeave() {
    Impl& d = *impl_;
    d.clearDropCaret();
    if (hasDropHandler()) Widget::dragLeave();
}

bool TextEdit::drop(const DragEvent& e, DropAction action) {
    Impl& d = *impl_;
    d.flushSels();
    d.clearDropCaret();
    if (hasDropHandler()) return Widget::drop(e, action);
    if (!d.dropEnabled || !enabled() || d.readOnly || detail::textDropAction(e, *this) == DropAction::Ignore)
        return false;
    const std::optional<std::string_view> t = detail::dragText(e);
    if (!t || t->empty()) return false;
    const TextPosition at = d.positionAt(e.pos);
    const bool own = e.source == this && d.textDrag.active;
    // Its own drag: nothing when the document changed meanwhile (the range is stale) or when it
    // lands on the dragged range.
    if (own && (d.dragDoc.lock() != d.doc || d.doc->revision() != d.textDrag.revision ||
                detail::dropOnSelection(at, d.dragRange.start, d.dragRange.end)))
        return false;
    std::optional<Context::DispatchGuard> guard;  // a handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    std::string text(*t);
    bool done = false;
    d.runEvent(true, [&] { done = own && action == DropAction::Move ? d.dropMove(at) : d.dropInsert(at, std::move(text)); });
    return done;
}

}  // namespace wb

namespace wb {

// ---- touch selection (Layer 4b D3) ---------------------------------------------------------------

namespace {

// r (w's frame) in window layout units: the box of its mapped corners.
Rect toWindow(const Widget& w, Rect r) {
    const Vec2 a = w.mapToWindow({r.x, r.y}), b = w.mapToWindow({r.x + r.w, r.y + r.h});
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::abs(b.x - a.x), std::abs(b.y - a.y)};
}

}  // namespace

detail::TouchSelection& TextEdit::Impl::touchSelection() {
    if (!touchSel) touchSel = std::make_unique<detail::TouchSelection>(touchHost);
    return *touchSel;
}

void TextEdit::Impl::hideTouch() {
    if (touchSel) touchSel->hideAll();
}

bool TextEdit::Impl::touchShown() const {
    return touchSel && (touchSel->handlesShown() || touchSel->caretHandleShown() || touchSel->barShown());
}

void TextEdit::Impl::showCaretHandle() {
    if (!self.hasFocus() || !self.enabled() || readOnly) return;
    const Context* c = self.context();
    if (!c || c->gestureSettings().selectionHandles != SelectionHandles::Teardrop) return;
    touchSelection().showCaretHandle();
    self.requestAfterLayout();  // placed against the caret as laid out
}

Rect TextEdit::Impl::caretLine(TextPosition p, std::uint8_t side) {
    syncKey();
    const Rect box = textBox();
    const float lh = lineHeight();
    // Nowhere to show: above the text box.
    const float start = self.fromRight() ? box.x + box.w : box.x;
    const Rect away{start, box.y - 2 * lh - 1, kCaretWidth, lh};
    if (layouts.empty() || layouts.size() != doc->lineCount()) return away;
    p = doc->clamp(p);
    const std::size_t lineRow = rows.firstRow(p.line), n = rows.rows(p.line);
    if (n == 0) return away;  // folded away
    const Vec2 o = origin();
    const auto [first, last] = visibleRows();
    // Only a line whose rows meet the viewport is laid out; another is outside the text box.
    if (lineRow + n <= first || lineRow >= last)
        return {start, o.y + static_cast<float>(static_cast<double>(lineRow) * lh), kCaretWidth, lh};
    const detail::LineLayout& L = layout(p.line);
    const std::size_t col = snapColumn(L, p.column);
    const std::uint32_t sub = rowIn(L, col, side);
    const std::size_t row = lineRow + sub;
    // After blanks that hang: at the edge.
    float x = rowX(L, sub) + xOf(L, col, side);
    if (self.fromRight()) x = std::min(x, o.x);
    else if (L.rtl()) x = std::max(x, o.x);
    return {x, o.y + static_cast<float>(static_cast<double>(row) * lh), kCaretWidth, lh};
}

Rect TextEdit::Impl::TouchHost::endRect(bool caretEnd) const {
    d.flushSels();
    const TextSelection& s = d.sels[d.primary];
    // The later end stands with the selected text before it (which says nothing on a plain line).
    const TextPosition p = caretEnd ? s.caret : s.anchor;
    std::uint8_t side = caretEnd || s.empty() ? d.trailing[d.primary] : detail::kBefore;
    if (!s.empty() && side != detail::kRowEnd) side = p == s.range().end ? detail::kAfter : detail::kBefore;
    if (!caretEnd && side == detail::kRowEnd) side = detail::kBefore;
    return toWindow(d.self, d.caretLine(p, side));
}

std::optional<Rect> TextEdit::Impl::TouchHost::selectionBounds() const {
    d.flushSels();
    const TextRange r = d.sels[d.primary].range();
    if (r.empty() || r.start.line != r.end.line || r.start.line >= d.layouts.size()) return std::nullopt;
    const Rect a = d.caretLine(r.start, detail::kBefore), b = d.caretLine(r.end, detail::kAfter);
    const detail::LineLayout* L = d.layouts[r.start.line].get();
    if (a.y != b.y || !L || L->dirtyFrom != detail::LineLayout::kClean || !L->mixed()) return std::nullopt;
    const std::uint32_t row = rowIn(*L, r.start.column);
    d.forgetRow();
    const RowStops& s = d.rowStops(*L, row);
    const float o = d.rowX(*L, row);
    const auto edge = [&](bool right) {
        return o + detail::placeX(s.stops, detail::selectionEdge(s.stops, r.start.column, r.end.column, right, s.mixed));
    };
    const float left = edge(false), right = edge(true);
    d.forgetRow();
    return toWindow(d.self, {left, a.y, right - left, a.h});
}

Rect TextEdit::Impl::TouchHost::visibleTextBox() const {
    return toWindow(d.self, d.textBox().intersect(d.self.visibleBounds()));
}

bool TextEdit::Impl::TouchHost::hasSelection() const {
    d.flushSels();
    return !d.sels[d.primary].empty();
}

bool TextEdit::Impl::TouchHost::selectionIsAll() const {
    d.flushSels();
    // Empty text has nothing more to select.
    const TextRange r = d.sels[d.primary].range();
    return r.start == TextPosition{} && r.end == d.doc->endPosition();
}

bool TextEdit::Impl::TouchHost::dragEndTo(bool caretEnd, Vec2 windowPoint, bool caretOnly) {
    const std::optional<Vec2> local = d.self.mapFromWindow(windowPoint);
    if (!local) return false;
    d.lastCaretEnd = caretEnd;
    d.lastCaretOnly = caretOnly;
    return d.handleDragTo(caretEnd, *local, caretOnly);
}

bool TextEdit::Impl::handleDragTo(bool caretEnd, Vec2 local, bool caretOnly) {
    Context* c = self.context();
    if (!c) return false;
    Context::DispatchGuard guard(*c);  // selectionChanged handlers may remove this TextEdit
    bool moved = false;
    runEvent(true, [&] {
        flushSels();
        syncKey();
        if (rows.totalRows() == 0 || layouts.empty() || layouts.size() != doc->lineCount()) return;
        std::uint8_t side = detail::kBefore;
        TextPosition to = positionAt(local, &side);
        const TextSelection s = sels[primary];
        if (caretOnly || s.empty()) {
            if (sels.size() == 1 && s.empty() && s.caret == to && trailing[0] == side) return;
            moved = s.caret != to || trailing[primary] != side;
            setOne({to, to}, side);
        } else {
            // The ends never cross: the moving end keeps at least one stop from the other.
            const TextPosition other = caretEnd ? s.anchor : s.caret;
            const TextPosition end = caretEnd ? s.caret : s.anchor;
            if (other < end) to = std::max(to, stepRight(other));
            else to = std::min(to, stepLeft(other));
            if (to == end && sels.size() == 1) return;
            moved = to != end;
            setOne(caretEnd ? TextSelection{other, to} : TextSelection{to, s.caret});
        }
        reveal.reset();
        self.requestAfterLayout();  // the handles follow
    });
    return moved;
}

void TextEdit::Impl::TouchHost::autoScrollToward(Vec2 windowPoint) {
    const std::optional<Vec2> local = d.self.mapFromWindow(windowPoint);
    if (!local || !d.self.nearAutoScrollEdge(*local)) {
        d.handleScroll.reset();  // the timer's next step stops
        return;
    }
    d.handleScroll = HandleScroll{*local, d.lastCaretEnd, d.lastCaretOnly};
    d.armAutoScroll();
}

void TextEdit::Impl::TouchHost::handleDragEnded() {
    // Idempotent; never calls the controller. A selection drag's timer is its own.
    d.handleScroll.reset();
    if (d.dragging) return;
    if (Context* c = d.self.context()) c->cancelTimer(d.autoTimer);
    d.autoTimer = TimerId::Invalid;
}

void TextEdit::Impl::TouchHost::runAction(EditAction a) {
    struct Acting {
        bool& flag;
        explicit Acting(bool& b) : flag(b) { flag = true; }
        ~Acting() { flag = false; }  // an override need not call the base version
    } acting(d.barActs);  // the controller's dispatch scope keeps d alive
    d.self.performEditAction(a);
}

void TextEdit::Impl::holdDragAt(Vec2 local) {
    if (holdCaret) {
        syncKey();
        if (rows.totalRows() == 0 || layouts.empty()) return;
        std::uint8_t side = detail::kBefore;
        const TextPosition at = positionAt(local, &side);
        if (sels.size() != 1 || !sels[0].empty() || sels[0].caret != at ||
            (trailing[0] != side && side != detail::kRowEnd && trailing[0] != detail::kRowEnd)) {
            setOne({at, at}, side);
            reveal.reset();
        }
        return;
    }
    dragAt(local);
    // A drag out of whitespace grows a selection: the handles show (the bar waits for the Up).
    flushSels();
    if (touchSel && !sels[primary].empty() && !touchSel->handlesShown()) touchSel->showSelection();
    self.requestAfterLayout();  // the handles follow
}

bool TextEdit::keepsFingerFrom(const Widget& inside) const {
    const Widget* const bar = impl_->find.bar;
    for (const Widget* x = &inside; x && x != this; x = x->parent())
        if (x == bar) return true;
    return false;
}

void TextEdit::forgetPress(PointerType type, std::uint64_t id) {
    Impl& d = *impl_;
    if (d.dragging && d.dragType == type && d.dragId == id) {
        // A touch hold's drag is one of these (holdId == dragId). Its end brings the edit bar back,
        // which asks canPerformEditAction and the platform: not here, but in afterLayout().
        if (std::exchange(d.holdDrag, false) && d.holdMoved && !d.holdCaret && d.touchSel) {
            d.barOwed = true;
            requestAfterLayout();
        }
        d.endDrag();
    }
    if (d.textDrag.armed && d.textDrag.type == type && d.textDrag.id == id) d.textDrag.armed = false;
    if (d.tapPending && d.tapType == type && d.tapId == id) d.tapPending = false;
}

void TextEdit::Impl::endHoldDrag() {
    if (!holdDrag) return;
    // Shown for what the drag left (unless hidden meanwhile), then the bar comes back.
    if (holdMoved && !holdCaret && touchSel && touchSel->active()) {
        flushSels();
        if (!sels[primary].empty()) touchSel->showSelection();
        else touchSel->showBarOnly();
    }
    endDrag();  // stops the hold's drag (stopHoldDrag) and its auto-scroll
}

void TextEdit::Impl::stopHoldDrag() {
    if (!std::exchange(holdDrag, false)) return;
    // The controller's drag flag is the editor's to clear, also when hidden meanwhile.
    if (holdMoved && !holdCaret && touchSel) touchSel->setDragging(false);
}

bool TextEdit::acceptsTouchHold(Vec2 point) const {
    const Impl& d = *impl_;
    // A widget that cannot take focus cannot select: its finger stays a pan (ruling F-I2).
    if (!enabled() || !isFocusable() || ScrollArea::claimsPointerAt(point, PointerType::Touch)) return false;
    // The find bar is not the document; the gutter's hold is touchHeld's (a line, or a host's).
    if (d.find.bar && d.find.bar->visible() && d.find.bar->bounds().contains(point)) return false;
    return d.textBox().contains(point) || d.gutterBox().contains(point);
}

void TextEdit::touchHeld(const PointerEvent& e) {
    Impl& d = *impl_;
    if (!enabled()) return;
    // A hold in the gutter: the line numbers select the line, any other column reports a
    // secondary press (the finger's event with button 2) and nothing else happens.
    std::optional<Impl::GutterHit> gutterHit;
    if (d.gutterBox().contains(e.pos)) {
        d.flushSels();
        d.syncKey();
        d.tapPending = false;  // the Up is no tap (it would report the press again)
        d.endDrag();
        if (d.rows.totalRows() == 0 || d.layouts.empty() || d.layouts.size() != d.doc->lineCount()) return;
        gutterHit = d.gutterAt(e.pos);
        if (!gutterHit) return;  // below the last row
        const Impl::GutterColumn col = d.gutterColumns()[gutterHit->column];
        if (col.gutter != Impl::GutterColumn::kLineNumbers) {
            const std::weak_ptr<int> token = d.alive;
            PointerEvent secondary = e;
            secondary.button = 2;
            const std::string id = d.columnId(col);
            const std::size_t line = gutterHit->line;
            d.hideTouch();
            if (!token.expired()) gutterPressed.emit(id, line, secondary);
            return;
        }
    }
    if (!hasFocus()) focus();
    // focus() ran the focus handlers: they may have moved focus on, or hidden or removed this.
    if (!hasFocus() || !window() || removalPendingFor(*this)) return;
    d.flushSels();
    d.abandonComposition();
    d.tapPending = false;  // the Up is no tap
    d.hideTouch();
    d.endDrag();
    d.syncKey();
    if (d.rows.totalRows() == 0 || d.layouts.empty() || d.layouts.size() != d.doc->lineCount()) return;
    const Context* c = context();
    const bool lollipop = c && c->gestureSettings().selectionHandles == SelectionHandles::Lollipop;
    std::uint8_t side = detail::kBefore;
    const TextPosition at = d.positionAt(e.pos, &side);
    if (gutterHit) {
        // The line with its line break, as a primary press on the line numbers selects it; the
        // drag after the hold extends by lines.
        d.runEvent(true, [&] {
            d.dragBase.clear();
            d.dragBaseTrailing.clear();
            d.dragColumn = false;
            d.dragUnit = 2;
            d.dragOrigin = d.lineAt(gutterHit->line);
            d.dragTo({gutterHit->line, 0}, detail::kBefore, {gutterHit->line, 0});
            d.reveal.reset();
        });
        if (!hasFocus() || !window() || removalPendingFor(*this) || !holdsCapture(e)) return;
        d.flushSels();
        d.holdDrag = true;
        d.holdMoved = false;
        d.holdCaret = false;
        d.holdId = e.pointerId;
        d.holdPos = e.pos;
        d.dragging = true;
        d.dragType = e.type;
        d.dragId = e.pointerId;
        d.dragPos = e.pos;
        d.touchSelection().showSelection();
        requestAfterLayout();
        return;
    }
    const TextSelection current = d.sels[d.primary];
    const bool empty = d.doc->length() == 0;
    // iOS: a hold on the caret (no selection) drags it (no caret handle in this mode).
    const bool onCaret = lollipop && d.sels.size() == 1 && current.empty() && current.caret == at && !empty;
    // The word under the finger (the double-click word); none on whitespace, past a line's end,
    // below the last row or in empty text: the caret goes to the nearest stop there.
    std::optional<TextSelection> word;
    if (!onCaret)
        if (const std::optional<TextPosition> cl = d.clusterAt(e.pos))
            if (detail::charClass(d.codePointAt(cl->line, cl->column)) != 0) word = d.wordAt(*cl);
    d.runEvent(true, [&] {
        if (word) d.setOne(*word, detail::kAfter);
        else d.setOne({at, at}, side);
        d.reveal.reset();
    });
    // A selectionChanged handler may have moved focus, removed or moved this, or taken the finger.
    if (!hasFocus() || !window() || removalPendingFor(*this) || !holdsCapture(e)) return;
    d.flushSels();
    d.holdDrag = true;
    d.holdMoved = false;
    d.holdCaret = onCaret;
    d.holdId = e.pointerId;
    d.holdPos = e.pos;
    // The drag after the hold is the double-click drag (by words from the held word).
    d.dragging = true;
    d.dragType = e.type;
    d.dragId = e.pointerId;
    d.dragPos = e.pos;
    d.dragUnit = 1;
    d.dragOrigin = d.sels[d.primary];
    d.dragBase.clear();
    d.dragBaseTrailing.clear();
    d.dragColumn = false;
    if (onCaret) return;
    if (word) d.touchSelection().showSelection();
    else if (!d.readOnly || !empty) d.touchSelection().showBarOnly();  // read-only empty: nothing
    requestAfterLayout();
}

// ---- accessibility ----------------------------------------------------------------------------

namespace {
// AccessInfo::valueRevision stamps: unique per copy of a document's text, across Contexts.
std::atomic<std::uint64_t> accessStamps{0};
}  // namespace

// The kept copy, refreshed when the document (its id) or its revision changed.
std::uint64_t TextEdit::accessibilityValueStamp() const {
    Impl& d = *impl_;
    const TextDocument& src = *d.doc;
    if (d.accessStamp == 0 || d.accessDoc != src.id() || d.accessRevision != src.revision()) {
        d.accessValue = src.text();
        d.accessDoc = src.id();
        d.accessRevision = src.revision();
        d.accessStamp = accessStamps.fetch_add(1, std::memory_order_relaxed) + 1;
        ++d.accessCopies;
    }
    return d.accessStamp;
}

// See the header for the cost: one compare of the document's id and revision with the kept
// copy's, the copy again only when they differ, and the copy into `out` only when `out` does not
// already hold it (its stamp).
void TextEdit::describeAccessibility(AccessInfo& out) const {
    ScrollArea::describeAccessibility(out);  // Focus, ScrollForward/Backward while the view would move; no Activate
    Impl& d = *impl_;
    out.role = AccessRole::TextArea;
    out.states.multiline = true;
    out.states.readOnly = d.readOnly;
    if (!d.readOnly) out.maxLength = detail::accessMaxLength(d.maxLength);
    const TextDocument& src = *d.doc;
    if (const std::uint64_t stamp = accessibilityValueStamp(); out.valueRevision != stamp) {
        out.value = d.accessValue;
        out.valueRevision = stamp;
    }
    d.flushSels();
    const TextSelection& s = d.sels[d.primary];
    const auto offsetIn = [&src](TextPosition p) {
        return static_cast<int>(std::min(src.offsetOf(p), static_cast<std::size_t>(std::numeric_limits<int>::max())));
    };
    out.selectionStart = offsetIn(s.anchor);
    out.selectionEnd = offsetIn(s.caret);
    if (!enabled()) return;
    if (!d.readOnly) out.actions.add(AccessAction::SetText);
    out.actions.add(AccessAction::SetSelection);
}

// SetText and SetSelection run as an input event of the editor (the plug-ins' hooks, then
// selectionChanged and edited once each when something changed), as the keys they stand for.
// ScrollForward and ScrollBackward are ScrollArea's: the view pages, the carets stay.
bool TextEdit::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    Impl& d = *impl_;
    switch (action) {
    case AccessAction::SetText: {
        // Primary+A, then a paste of the text: one recorded applyEdits (one undo step).
        if (!enabled() || d.readOnly) return false;
        d.flushSels();
        std::optional<Context::DispatchGuard> guard;  // a hook or handler may remove this editor
        if (Context* c = context()) guard.emplace(*c);
        d.runEvent(true, [&] {
            std::vector<TextReplace> per;
            per.push_back({{{0, 0}, d.doc->endPosition()}, args.text});
            // The gate first: a refused SetText selects nothing (rejected is owed by the gate).
            std::vector<TextReplace> probe = per;
            if (d.gate(probe) == detail::GateResult::Refused) return;
            selectAll();
            d.edit(std::move(per), EditMerge::Never, true);
        });
        return true;
    }
    case AccessAction::SetSelection: {
        if (!enabled()) return false;
        d.flushSels();
        std::optional<Context::DispatchGuard> guard;
        if (Context* c = context()) guard.emplace(*c);
        d.runEvent(true, [&] {
            // positionOf clamps to the document and rounds down to a code point.
            const auto positionAt = [&d](int offset) {
                return d.doc->positionOf(static_cast<std::size_t>(std::max(offset, 0)));
            };
            const TextSelection s{positionAt(args.selectionStart), positionAt(args.selectionEnd)};
            setSelection(s);
            d.revealInstant();
        });
        return true;
    }
    default: return ScrollArea::performAccessibilityAction(action, args);
    }
}

std::size_t TextEdit::accessValueCopies() const { return impl_->accessCopies; }

}  // namespace wb
