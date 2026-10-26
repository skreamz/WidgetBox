// TextEdit: the document, selections, keys, pointer, clipboard and caret blink.
#include "widgetbox/text_edit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>

#include "text_edit_detail.hpp"
#include "text_segment.hpp"
#include "widgetbox/detail/text_layout.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 6> kParts{"thumb", "selection", "placeholder", "current-line",
                                                 "find-match", "find-current"};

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

// Sets a flag for a scope (exceptions included).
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
    if (Context* c = context()) {
        c->cancelTimer(std::exchange(impl_->blinkTimer, TimerId::Invalid));
        c->cancelTimer(std::exchange(impl_->autoTimer, TimerId::Invalid));
        c->cancelTimer(std::exchange(impl_->refineTimer, TimerId::Invalid));
    }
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
    abandonComposition();
    window.line = static_cast<std::size_t>(-1);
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
    estimatedCount = 0;
    dropLayouts();
    if (wrapOn) estimateAll();
    maxWidth = 0;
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
    // The view keeps its first visible row where it is (scroll anchoring): captured before the
    // rows change, moved with the text.
    captureAnchor();
    if (anchor) anchor->pos = mapPosition(anchor->pos, c, false);
    for (std::size_t i = 0; i < sels.size(); ++i) {
        TextSelection& s = sels[i];
        // A trailing caret on a changed line loses its affinity (its row break may move).
        if (s.caret.line >= c.before.start.line && s.caret.line <= c.before.end.line) trailing[i] = 0;
        s.anchor = mapPosition(s.anchor, c, editing);
        s.caret = mapPosition(s.caret, c, editing);
    }
    adjustLayouts(c);
    normalize();
    self.invalidateLayout();
    self.invalidatePaint();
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
    if (on) impl_->abandonComposition();
    impl_->readOnly = on;
    refreshTextInput();  // a focused editor starts or stops the platform's text input now
    return *this;
}

bool TextEdit::readOnly() const { return impl_->readOnly; }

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
    const bool atBottom = scrollOffset().y >= contentSize().h - viewportSize().h - 0.5f;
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
        // The tail wins over keeping the first visible row (offsetRequested drops the anchor).
        ScrollArea::setScrollOffset({scrollOffset().x, std::numeric_limits<float>::max()});
    }
    return *this;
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

TextEdit& TextEdit::setScrollOffset(Vec2 offset) {
    ScrollArea::setScrollOffset(offset);
    return *this;
}

// An explicit offset (also through a ScrollArea reference) wins over keeping the first visible
// row.
void TextEdit::offsetRequested() { impl_->anchor.reset(); }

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

TextEdit& TextEdit::revealPosition(TextPosition p) {
    impl_->reveal = Impl::Reveal{impl_->doc->clamp(p)};
    invalidateLayout();
    return *this;
}

void TextEdit::userScrolled() { impl_->reveal.reset(); }

std::span<const std::string_view> TextEdit::styleParts() const { return kParts; }

PlatformBackend::Cursor TextEdit::cursor() const {
    return impl_->overBar ? PlatformBackend::Cursor::Arrow : PlatformBackend::Cursor::IBeam;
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
    std::vector<std::size_t> order(sels.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const TextRange ra = sels[a].range(), rb = sels[b].range();
        return ra.start != rb.start ? ra.start < rb.start : ra.end < rb.end;
    });
    std::vector<TextSelection> out;
    std::vector<float> outSticky;
    std::vector<std::uint8_t> outTrailing;
    std::size_t outPrimary = 0;
    for (std::size_t idx : order) {
        const TextSelection cur = sels[idx];
        if (!out.empty()) {
            TextSelection& prev = out.back();
            const TextRange pr = prev.range(), cr = cur.range();
            if (cr.start < pr.end || (cr.start == pr.end && pr.empty() == cr.empty())) {
                const TextPosition end = std::max(pr.end, cr.end);
                const bool forward = prev.empty() ? cur.caret >= cur.anchor : prev.caret >= prev.anchor;
                prev = forward ? TextSelection{pr.start, end} : TextSelection{end, pr.start};
                outSticky.back() = kUnset;
                outTrailing.back() = 0;
                if (idx == primary) outPrimary = out.size() - 1;
                continue;
            }
        }
        if (idx == primary) outPrimary = out.size();
        out.push_back(cur);
        outSticky.push_back(sticky[idx]);
        outTrailing.push_back(trailing[idx]);
    }
    sels = std::move(out);
    sticky = std::move(outSticky);
    trailing = std::move(outTrailing);
    primary = outPrimary;
}

void TextEdit::Impl::setAll(std::vector<TextSelection> s, std::size_t prim) {
    abandonComposition();
    sels = std::move(s);
    sticky.assign(sels.size(), kUnset);
    trailing.assign(sels.size(), 0);
    primary = prim;
    normalize();
    doc->breakUndoMerge();
    restartBlink();
    self.invalidatePaint();
}

const std::vector<TextSelection>& TextEdit::selections() const { return impl_->sels; }

std::size_t TextEdit::primary() const { return impl_->primary; }

TextPosition TextEdit::caret() const { return impl_->sels[impl_->primary].caret; }

TextEdit& TextEdit::setSelection(TextSelection s) { return setSelections({s}, 0); }

TextEdit& TextEdit::setSelections(std::vector<TextSelection> s, std::size_t primary) {
    impl_->setAll(std::move(s), primary);
    return *this;
}

std::string TextEdit::selectedText() const {
    std::string out;
    for (std::size_t i = 0; i < impl_->sels.size(); ++i) {
        if (i) out += '\n';
        out += impl_->doc->text(impl_->sels[i].range());
    }
    return out;
}

TextEdit& TextEdit::selectAll() {
    impl_->setAll({{{0, 0}, impl_->doc->endPosition()}}, 0);
    return *this;
}

TextSelection TextEdit::Impl::lineAt(std::size_t line) const {
    if (line + 1 < doc->lineCount()) return {{line, 0}, {line + 1, 0}};
    return {{line, 0}, {line, doc->lineLength(line)}};
}

std::string TextEdit::Impl::clipboardText() const {
    const bool allEmpty = std::all_of(sels.begin(), sels.end(), [](const TextSelection& s) { return s.empty(); });
    std::string out;
    if (allEmpty) {
        // The whole lines of the carets, each with its line break (once per line).
        std::size_t lastLine = static_cast<std::size_t>(-1);
        for (const TextSelection& s : sels) {
            if (s.caret.line == lastLine) continue;
            lastLine = s.caret.line;
            out += doc->lineText(lastLine);
            out += '\n';
        }
        return out;
    }
    for (std::size_t i = 0; i < sels.size(); ++i) {
        if (i) out += '\n';
        out += sels[i].empty() ? doc->lineText(sels[i].caret.line) : doc->text(sels[i].range());
    }
    return out;
}

void TextEdit::copy() {
    Context* c = context();
    if (!c || !c->platform()) return;
    c->platform()->setClipboardText(impl_->clipboardText());
}

void TextEdit::cut() {
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->cut();
    impl_->flushEdited();
}

void TextEdit::paste() {
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->paste();
    impl_->flushEdited();
}

void TextEdit::undo() {
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->undoRedo(false);
    impl_->flushEdited();
}

void TextEdit::redo() {
    std::optional<Context::DispatchGuard> guard;  // a document handler may remove this editor
    if (Context* c = context()) guard.emplace(*c);
    impl_->undoRedo(true);
    impl_->flushEdited();
}

// ---- editing ----------------------------------------------------------------------------------

bool TextEdit::Impl::edit(std::vector<TextReplace> per, EditMerge merge, bool collapse) {
    if (per.empty()) return false;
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
    std::vector<std::size_t> owner(per.size());
    for (std::size_t i : order) {
        if (!edits.empty() && per[i].range.start < edits.back().range.end) {
            edits.back().range.end = std::max(edits.back().range.end, per[i].range.end);
            edits.back().text += per[i].text;
        } else {
            edits.push_back(std::move(per[i]));
        }
        owner[i] = edits.size() - 1;
    }
    const bool perSelection = owner.size() == sels.size();
    const std::size_t primaryBefore = primary;
    const std::shared_ptr<TextDocument> keep = doc;  // a handler may replace it (setDocument)
    const std::uint64_t revision = doc->revision();
    EditOptions options;
    options.merge = merge;
    options.selectionsBefore = sels;
    std::vector<TextRange> inserted;
    {
        // This view's own edit: a caret at an insertion point ends after the text (collapse).
        FlagScope own(editing, collapse);
        inserted = doc->applyEdits(edits, options);
    }
    if (doc != keep) {
        editedPending = true;
        return true;
    }
    if (doc->revision() == revision) return false;
    if (collapse && inserted.size() == edits.size()) {
        std::vector<TextSelection> next;
        next.reserve(inserted.size());
        for (const TextRange& r : inserted) next.push_back({r.end, r.end});
        sels = std::move(next);
        primary = perSelection ? owner[primaryBefore] : 0;
    }
    sticky.assign(sels.size(), kUnset);
    trailing.assign(sels.size(), 0);
    normalize();
    doc->setUndoSelectionsAfter(sels);
    self.revealPosition(sels[primary].caret);
    restartBlink();
    self.invalidatePaint();
    editedPending = true;
    return true;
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
    edit(std::move(per), merge, true);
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
    const bool allEmpty = std::all_of(sels.begin(), sels.end(), [](const TextSelection& s) { return s.empty(); });
    std::vector<TextReplace> per;
    per.reserve(sels.size());
    for (const TextSelection& s : sels) {
        if (!allEmpty) {
            per.push_back({s.range(), {}});  // an empty one among others copies its line, cuts nothing
            continue;
        }
        // The caret's whole line with a line break: its own, else the one before it.
        const std::size_t l = s.caret.line;
        if (l + 1 < doc->lineCount()) per.push_back({{{l, 0}, {l + 1, 0}}, {}});
        else if (l > 0) per.push_back({{{l - 1, doc->lineLength(l - 1)}, {l, doc->lineLength(l)}}, {}});
        else per.push_back({{{l, 0}, {l, doc->lineLength(l)}}, {}});
    }
    // An empty document has nothing to copy or remove.
    if (doc->length() == 0) return false;
    c->platform()->setClipboardText(clipboardText());  // first: a throw removes nothing
    return edit(std::move(per), EditMerge::Never, true);
}

bool TextEdit::Impl::paste() {
    Context* c = self.context();
    if (readOnly || !c || !c->platform()) return false;
    const std::string text = c->platform()->clipboardText();
    if (text.empty()) return false;
    std::vector<TextReplace> per;
    per.reserve(sels.size());
    for (const TextSelection& s : sels) per.push_back({s.range(), text});
    return edit(std::move(per), EditMerge::Never, true);
}

bool TextEdit::Impl::undoRedo(bool redo) {
    if (readOnly) return false;
    lastDeleteDir = 0;
    const std::shared_ptr<TextDocument> keep = doc;
    const auto restored = redo ? doc->redo() : doc->undo();
    if (!restored) return false;
    editedPending = true;
    if (doc != keep) return true;
    if (!restored->empty()) {
        sels = *restored;
        primary = std::min(primary, sels.size() - 1);
    }
    sticky.assign(sels.size(), kUnset);
    trailing.assign(sels.size(), 0);
    normalize();
    self.revealPosition(sels[primary].caret);
    restartBlink();
    self.invalidatePaint();
    return true;
}

void TextEdit::Impl::flushEdited() {
    if (std::exchange(editedPending, false)) self.edited.emit();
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
    if (!self.hasFocus() || readOnly) return false;
    // A commit may follow the composition's end (an empty TextEditingEvent) in the event before.
    const bool commit = !preedit.empty() || imeJustEnded;
    clearPreedit();
    const std::string text = cleanTyped(t.utf8);
    if (text.empty()) return true;
    // An IME commit is an undo step of its own, before and after; typed text runs.
    if (commit) doc->breakUndoMerge();
    typeText(text, commit ? EditMerge::Never : EditMerge::Typing);
    if (commit) doc->breakUndoMerge();
    return true;
}

bool TextEdit::Impl::handleEditing(const TextEditingEvent& t) {
    if (!self.hasFocus() || readOnly) return false;
    if (preedit.empty() && t.utf8.empty()) return true;  // no composition to end
    // A new composition ends the typing run, so its commit is an undo step of its own.
    if (preedit.empty()) doc->breakUndoMerge();
    const std::string shown = cleanPreedit(t.utf8);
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
    for (std::size_t i = 0; i < sels.size(); ++i) {
        nextTrailing = false;
        const TextPosition p = to(i);
        sels[i].caret = p;
        trailing[i] = nextTrailing ? 1 : 0;
        if (!extend) sels[i].anchor = p;
        if (!keepSticky) sticky[i] = kUnset;
    }
    nextTrailing = false;
    normalize();
    doc->breakUndoMerge();
    restartBlink();
    if (revealAfter) revealCaret();
    self.invalidatePaint();
}

void TextEdit::Impl::vertical(long long by, bool extend) {
    moveCarets(
        [&](std::size_t i) {
            const TextPosition c = snap(sels[i].caret);
            const bool trail = trailing[i] != 0;
            long long target = 0;
            {
                // The caret's row as drawn (rows made exact on the way: a handler may).
                const detail::LineLayout& L = measured(c.line);
                if (std::isnan(sticky[i])) sticky[i] = xOf(L, c.column, trail);
                target = static_cast<long long>(rows.firstRow(c.line) + rowIn(L, c.column, trail)) + by;
            }
            if (target < 0) return TextPosition{};
            if (static_cast<std::size_t>(target) >= rows.totalRows()) return doc->endPosition();
            const std::size_t line = rows.lineAtRow(static_cast<std::size_t>(target)).first;
            const detail::LineLayout& L = measured(line);
            const std::size_t first = rows.firstRow(line);
            const auto at = static_cast<std::size_t>(target);
            const auto sub = static_cast<std::uint32_t>(std::min<std::size_t>(at - std::min(first, at), L.rows - 1));
            const std::size_t col = stopAtX(L, sub, sticky[i]);
            // At the end of a row that breaks: drawn there, not at the next row's start.
            nextTrailing = sub + 1 < L.rows && col == rowEndCol(L, sub) && rowBreakAt(L, col);
            return TextPosition{line, col};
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
    const std::uint32_t r = rowIn(L, c.column, trailing[i] != 0);
    // A continuation row: its start; the first row: the first non-blank, then column 0.
    if (r > 0) return {c.line, rowStartCol(L, r)};
    return home(c);
}

TextPosition TextEdit::Impl::rowEnd(std::size_t i) {
    const TextPosition c = snap(sels[i].caret);
    const detail::LineLayout& L = measured(c.line);
    const std::uint32_t r = rowIn(L, c.column, trailing[i] != 0);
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
    nextTrailing = !hung;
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
    if (!gained) d.abandonComposition();
    d.doc->breakUndoMerge();
    d.endDrag();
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
}

void TextEdit::Impl::dragTo(TextPosition at, bool trail) {
    if (dragUnit == 0) {
        moveCarets(
            [&](std::size_t) {
                nextTrailing = trail;
                return at;
            },
            true, false, false);
        return;
    }
    const TextRange o = dragOrigin.range();
    if (dragUnit == 1) {
        const TextRange w = wordAt(at).range();
        setAll({at < o.start ? TextSelection{o.end, w.start} : TextSelection{o.start, std::max(w.end, o.end)}}, 0);
    } else {
        const TextSelection l = lineAt(at.line);
        setAll({at.line < o.start.line ? TextSelection{o.end, l.anchor}
                                       : TextSelection{o.start, std::max(l.caret, o.end)}},
               0);
    }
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
    if (!dragging || !ctx || !self.nearAutoScrollEdge(dragPos)) return;
    const double now = ctx->time();
    const double dt = std::min(now - autoLast, kAutoScrollMaxStep);
    const std::vector<TextSelection> before = sels;
    self.autoScroll(dragPos, static_cast<float>(dt));
    dragTo(positionAt(dragPos));  // the pointer leads, not the caret
    armAutoScroll();
    if (sels != before) self.selectionChanged.emit();
}

// ---- input ------------------------------------------------------------------------------------

bool TextEdit::handleEvent(const Event& e) {
    Impl& d = *impl_;
    const std::vector<TextSelection> before = d.sels;
    // The composition ended in the event before this one (only).
    d.imeJustEnded = std::exchange(d.imeEnded, false);
    bool consumed = false;
    if (auto* p = std::get_if<PointerEvent>(&e)) consumed = d.handlePointer(e, *p);
    else if (auto* k = std::get_if<KeyEvent>(&e)) consumed = d.handleKey(*k);
    else if (auto* t = std::get_if<TextInputEvent>(&e)) consumed = d.handleText(*t);
    else if (auto* c = std::get_if<TextEditingEvent>(&e)) consumed = d.handleEditing(*c);
    else if (std::holds_alternative<ScrollEvent>(e)) consumed = ScrollArea::handleEvent(e);
    // Gamepad input is not consumed.
    const bool wasEdited = std::exchange(d.editedPending, false);
    if (d.sels != before) selectionChanged.emit();
    if (wasEdited) edited.emit();
    return consumed;
}

bool TextEdit::Impl::handleKey(const KeyEvent& k) {
    if (!k.down || !self.hasFocus()) return false;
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
    const bool primaryMod = (k.mods.ctrl || k.mods.super) && !k.mods.alt;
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
        moveCarets(
            [&](std::size_t i) {
                const TextSelection& s = sels[i];
                if (primaryMod) return wordLeft(s.caret);
                if (!s.empty() && !shift) return s.range().start;
                return stepLeft(s.caret);
            },
            shift);
        return true;
    case Key::Right:
        moveCarets(
            [&](std::size_t i) {
                const TextSelection& s = sels[i];
                if (primaryMod) return wordRight(s.caret);
                if (!s.empty() && !shift) return s.range().end;
                return stepRight(s.caret);
            },
            shift);
        return true;
    case Key::Up:
    case Key::Down:
        vertical(k.key == Key::Up ? -1 : 1, shift);
        return true;
    case Key::PageUp:
    case Key::PageDown: {
        const float lh = lineHeight();
        const auto whole = lh > 0 ? static_cast<long long>(std::floor(textBox().h / lh)) : 1;
        const long long page = std::max<long long>(1, whole - 1);
        vertical(k.key == Key::PageUp ? -page : page, shift);
        return true;
    }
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
        if (readOnly || anyMod) return false;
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
    case Key::Space:
        // Plain and Shift+Space type (the text arrives as a TextInputEvent); Ctrl, Cmd or Alt with
        // Space are left to the host's bindings (a completion trigger).
        return !readOnly && !anyMod;
    default: return false;  // Escape bubbles
    }
}

bool TextEdit::Impl::handlePointer(const Event& e, const PointerEvent& p) {
    const bool touch = p.type == PointerType::Touch;
    const bool sameDrag = dragging && dragType == p.type && dragId == p.pointerId;
    const bool sameTap = tapPending && tapType == p.type && tapId == p.pointerId;
    switch (p.action) {
    case PointerAction::Down: {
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
        // The scrollbars belong to the ScrollArea.
        if (p.button != 0 || self.ScrollArea::claimsPointerAt(p.pos, p.type)) return self.ScrollArea::handleEvent(e);
        if (!self.hasFocus()) self.focus();
        bool trail = false;
        const TextPosition at = positionAt(p.pos, &trail);
        dragUnit = p.clicks == 2 ? 1 : p.clicks >= 3 ? 2 : 0;
        if (p.clicks == 2) {
            dragOrigin = wordAt(at);
            setAll({dragOrigin}, 0);
        } else if (p.clicks >= 3) {
            dragOrigin = lineAt(at.line);
            setAll({dragOrigin}, 0);
        } else if (p.mods.shift) {
            setAll({{sels[primary].anchor, at}}, 0);
        } else {
            setAll({{at, at}}, 0);
        }
        // Past the end of a row that breaks: the caret stays on that row.
        if (dragUnit == 0 && sels.size() == 1 && sels[0].caret == at) trailing[0] = trail ? 1 : 0;
        reveal.reset();
        dragging = true;
        dragType = p.type;
        dragId = p.pointerId;
        dragPos = p.pos;
        return true;
    }
    case PointerAction::Move: {
        if (sameDrag) {
            if (!self.holdsCapture(p)) {
                endDrag();
                return false;
            }
            dragPos = p.pos;
            bool trail = false;
            const TextPosition at = positionAt(p.pos, &trail);
            dragTo(at, trail);
            if (self.nearAutoScrollEdge(p.pos)) armAutoScroll();
            return true;
        }
        if (!touch && !self.captureWithin(p)) {
            // Hover: the cursor is an IBeam over the text, an arrow over the scrollbars.
            const bool bar = self.ScrollArea::claimsPointerAt(p.pos, p.type);
            if (bar != overBar) {
                overBar = bar;
                self.refreshCursor();
            }
        }
        const bool consumed = self.ScrollArea::handleEvent(e);
        if (consumed && sameTap) tapPanned = true;
        return consumed;
    }
    case PointerAction::Up: {
        if (sameDrag) {
            endDrag();
            return true;
        }
        if (sameTap) {
            tapPending = false;
            if (!tapPanned && self.holdsCapture(p) && self.visibleBounds().contains(p.pos)) {
                const TextPosition at = positionAt(p.pos);
                setAll({{at, at}}, 0);
            }
        }
        return self.ScrollArea::handleEvent(e);
    }
    case PointerAction::Cancel:
        if (sameTap) tapPending = false;
        if (sameDrag) endDrag();
        return self.ScrollArea::handleEvent(e);
    case PointerAction::Leave:
        return self.ScrollArea::handleEvent(e);
    }
    return false;
}

}  // namespace wb
