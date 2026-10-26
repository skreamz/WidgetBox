// TextEdit: the document, selections, keys, pointer, clipboard and caret blink.
#include "widgetbox/text_edit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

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
    window.line = static_cast<std::size_t>(-1);
    sels.assign(1, TextSelection{});
    sticky.assign(1, kUnset);
    primary = 0;
    endDrag();
    tapPending = false;
    reveal.reset();
    rows.reset(doc->lineCount(), 1);
    dropLayouts();
    maxWidth = 0;
    self.invalidateLayout();
    self.invalidatePaint();
}

void TextEdit::Impl::onReset() { resetView(); }

void TextEdit::Impl::onAdjusting(const TextChange& c) {
    window.line = static_cast<std::size_t>(-1);
    for (TextSelection& s : sels) {
        s.anchor = mapPosition(s.anchor, c, editing);
        s.caret = mapPosition(s.caret, c, editing);
    }
    adjustLayouts(c);
    normalize();
    self.invalidateLayout();
    self.invalidatePaint();
}

TextEdit& TextEdit::setText(std::string_view text) {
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
    impl_->readOnly = on;
    return *this;
}

bool TextEdit::readOnly() const { return impl_->readOnly; }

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
    impl_->wrap = mode;
    invalidateLayout();
    return *this;
}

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
    impl_->reveal = impl_->doc->clamp(p);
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
                if (idx == primary) outPrimary = out.size() - 1;
                continue;
            }
        }
        if (idx == primary) outPrimary = out.size();
        out.push_back(cur);
        outSticky.push_back(sticky[idx]);
    }
    sels = std::move(out);
    sticky = std::move(outSticky);
    primary = outPrimary;
}

void TextEdit::Impl::setAll(std::vector<TextSelection> s, std::size_t prim) {
    sels = std::move(s);
    sticky.assign(sels.size(), kUnset);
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

// ---- caret movement ---------------------------------------------------------------------------

template <class F>
void TextEdit::Impl::moveCarets(F&& to, bool extend, bool keepSticky, bool revealCaret) {
    for (std::size_t i = 0; i < sels.size(); ++i) {
        const TextPosition p = to(i);
        sels[i].caret = p;
        if (!extend) sels[i].anchor = p;
        if (!keepSticky) sticky[i] = kUnset;
    }
    normalize();
    doc->breakUndoMerge();
    restartBlink();
    if (revealCaret) self.revealPosition(sels[primary].caret);
    self.invalidatePaint();
}

void TextEdit::Impl::vertical(long long by, bool extend) {
    moveCarets(
        [&](std::size_t i) {
            const TextPosition c = snap(sels[i].caret);
            if (std::isnan(sticky[i])) sticky[i] = xOf(layout(c.line), c.column);
            const long long target = static_cast<long long>(rowOf(c)) + by;
            if (target < 0) return TextPosition{};
            if (static_cast<std::size_t>(target) >= rows.totalRows()) return doc->endPosition();
            const auto [line, sub] = rows.lineAtRow(static_cast<std::size_t>(target));
            return TextPosition{line, stopAtX(layout(line), static_cast<std::uint32_t>(sub), sticky[i])};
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

void TextEdit::Impl::dragTo(TextPosition at) {
    if (dragUnit == 0) {
        moveCarets([&](std::size_t) { return at; }, true, false, false);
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
    bool consumed = false;
    if (auto* p = std::get_if<PointerEvent>(&e)) consumed = d.handlePointer(e, *p);
    else if (auto* k = std::get_if<KeyEvent>(&e)) consumed = d.handleKey(*k);
    else if (std::holds_alternative<ScrollEvent>(e)) consumed = ScrollArea::handleEvent(e);
    // Gamepad input is not consumed; text input arrives with editing.
    if (d.sels != before) selectionChanged.emit();
    return consumed;
}

bool TextEdit::Impl::handleKey(const KeyEvent& k) {
    if (!k.down || !self.hasFocus()) return false;
    // Ctrl+Alt is AltGr on Windows layouts: never a shortcut.
    const bool primaryMod = (k.mods.ctrl || k.mods.super) && !k.mods.alt;
    const bool altOnly = k.mods.alt && !k.mods.ctrl && !k.mods.super;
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
                const TextPosition c = snap(s.caret);
                if (c.column == 0) return c.line > 0 ? TextPosition{c.line - 1, doc->lineLength(c.line - 1)} : c;
                return TextPosition{c.line, *prevStop(layout(c.line), c.column)};
            },
            shift);
        return true;
    case Key::Right:
        moveCarets(
            [&](std::size_t i) {
                const TextSelection& s = sels[i];
                if (primaryMod) return wordRight(s.caret);
                if (!s.empty() && !shift) return s.range().end;
                const TextPosition c = snap(s.caret);
                const auto next = nextStop(layout(c.line), c.column);
                if (!next) return c.line + 1 < doc->lineCount() ? TextPosition{c.line + 1, 0} : c;
                return TextPosition{c.line, *next};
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
        moveCarets([&](std::size_t i) { return primaryMod ? TextPosition{} : home(sels[i].caret); }, shift);
        return true;
    case Key::End:
        moveCarets(
            [&](std::size_t i) {
                const std::size_t line = sels[i].caret.line;
                return primaryMod ? doc->endPosition() : TextPosition{line, doc->lineLength(line)};
            },
            shift);
        return true;
    case Key::A:
        if (primaryMod) self.selectAll();
        return true;
    case Key::C:
        if (primaryMod) self.copy();
        return true;
    case Key::Space:
        // Plain and Shift+Space type (the text arrives as a TextInputEvent); Ctrl, Cmd or Alt with
        // Space are left to the host's bindings (a completion trigger).
        return !k.mods.ctrl && !k.mods.super && !k.mods.alt;
    default: return false;
    }
}

bool TextEdit::Impl::handlePointer(const Event& e, const PointerEvent& p) {
    const bool touch = p.type == PointerType::Touch;
    const bool sameDrag = dragging && dragType == p.type && dragId == p.pointerId;
    const bool sameTap = tapPending && tapType == p.type && tapId == p.pointerId;
    switch (p.action) {
    case PointerAction::Down: {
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
        const TextPosition at = positionAt(p.pos);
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
            dragTo(positionAt(p.pos));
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
