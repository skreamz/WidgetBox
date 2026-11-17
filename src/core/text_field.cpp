// TextField: single-line editing on caret stops, selection, clipboard, undo and caret blink.
#include "widgetbox/text_field.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <string>
#include <utility>

#include "skin_paint.hpp"
#include "text_segment.hpp"
#include "widget_text.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

constexpr float kCaretWidth = 1;  // layout units (at least 1 px when painted)
constexpr std::string_view kBullet = "\u2022";  // a password field's mask, one per caret stop
constexpr std::array<std::string_view, 2> kParts{"selection", "placeholder"};

// CR, LF and tab become spaces, the other control characters (Cc: U+0000..U+001F and
// U+007F..U+009F) are dropped, and every byte that does not start a valid sequence becomes
// U+FFFD.
std::string clean(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size();) {
        const std::size_t start = i;
        const char32_t cp = detail::decodeUtf8(in, i);
        if (cp == U'\r' || cp == U'\n' || cp == U'\t') out += ' ';
        else if (cp < 0x20 || (cp >= 0x7F && cp <= 0x9F)) continue;
        else if (cp == 0xFFFD && i - start == 1) out += "\xEF\xBF\xBD";
        else out.append(in.substr(start, i - start));
    }
    return out;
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

// The x of the last stop at or before byte.
float xAtOrBefore(const std::vector<CaretStop>& stops, std::size_t byte) {
    auto it = std::upper_bound(stops.begin(), stops.end(), byte,
                               [](std::size_t b, const CaretStop& st) { return b < st.byte; });
    return it == stops.begin() ? stops.front().x : std::prev(it)->x;
}

}  // namespace

TextField::TextField(std::string text) { setText(std::move(text)); }

// teardown blurs a focused field first (focusChanged cancels the timer); this covers every other
// way a pending timer could outlive the field.
TextField::~TextField() {
    if (Context* c = context()) c->cancelTimer(std::exchange(blinkTimer_, TimerId::Invalid));
}

TextField& TextField::setText(std::string text) {
    text_ = clean(text);
    ++textRevision_;
    caret_ = anchor_ = text_.size();
    undo_.clear();
    redo_.clear();
    lastEdit_ = EditKind::Idle;
    ensureCaretVisible();
    invalidatePaint();
    return *this;
}

TextField& TextField::setPassword(bool on) {
    if (on == password_) return *this;
    password_ = on;
    // The stops keep their bytes (they come from the real text); only their x change.
    cache_.valid = false;
    displayCache_.valid = false;
    ensureCaretVisible();
    invalidatePaint();
    return *this;
}

TextField& TextField::setPlaceholder(std::string text) {
    placeholder_ = std::move(text);
    invalidatePaint();
    return *this;
}

TextField& TextField::setSelection(std::size_t anchor, std::size_t caret) {
    anchor_ = snapBack(anchor);
    caret_ = snapBack(caret);
    lastEdit_ = EditKind::Idle;
    ensureCaretVisible();
    restartBlink();
    invalidatePaint();
    return *this;
}

TextField& TextField::selectAll() { return setSelection(0, text_.size()); }

std::string_view TextField::selectedText() const {
    const std::size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
    return std::string_view{text_}.substr(a, b - a);
}

// --- Geometry ---------------------------------------------------------------------------------

float TextField::scale() const {
    const Context* ctx = context();
    return ctx ? ctx->userScale() * window()->dpiScale() : 1.0f;
}

float TextField::lineHeight() const {
    Context* ctx = context();
    if (!ctx) return style().fontSize * 1.2f;
    return ctx->fonts().metrics(detail::fontFamilyOf(*this), style().fontSize, scale()).lineHeight;
}

Rect TextField::contentBox() const { return bounds().inset(style().padding).inset(reservedInsets()); }

void TextField::computeStops(std::vector<CaretStop>& out, std::string_view shown) const {
    Context* ctx = context();
    const std::string_view family = detail::fontFamilyOf(*this);
    const float size = style().fontSize, sc = scale();
    out = ctx ? ctx->fonts().caretStops(shown, family, size, sc) : codePointStops(shown);
    // A provider that breaks the contract (no stop at 0 or at the end) falls back to code points.
    if (out.empty() || out.front().byte != 0 || out.back().byte != shown.size()) out = codePointStops(shown);
    if (!password_) return;
    // One bullet per cluster: stop i of the text is at the x of the masked string's stop before
    // bullet i (its byte kBullet.size() * i).
    std::string masked;
    masked.reserve(kBullet.size() * (out.size() - 1));
    for (std::size_t i = 1; i < out.size(); ++i) masked += kBullet;
    std::vector<CaretStop> ms = ctx ? ctx->fonts().caretStops(masked, family, size, sc) : codePointStops(masked);
    if (ms.empty() || ms.front().byte != 0 || ms.back().byte != masked.size()) ms = codePointStops(masked);
    for (std::size_t i = 0; i < out.size(); ++i) out[i].x = xAtOrBefore(ms, kBullet.size() * i);
}

const std::vector<CaretStop>& TextField::stops() const {
    Context* ctx = context();
    const FontProvider* provider = ctx ? &ctx->fonts() : nullptr;
    const std::string_view family = detail::fontFamilyOf(*this);
    const float size = style().fontSize, sc = scale();
    StopCache& c = cache_;
    if (c.valid && c.provider == provider && c.textRevision == textRevision_ && c.family == family &&
        c.size == size && c.scale == sc && c.password == password_)
        return c.stops;
    computeStops(c.stops, text_);
    c.provider = provider;
    c.textRevision = textRevision_;
    c.family.assign(family);
    c.size = size;
    c.scale = sc;
    c.password = password_;
    c.valid = true;
    return c.stops;
}

std::string TextField::displayText() const {
    if (preedit_.empty()) return text_;
    const std::size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
    std::string out = text_.substr(0, a);
    out += preedit_;
    out.append(text_, b);
    return out;
}

const std::vector<CaretStop>& TextField::displayStops() const {
    if (preedit_.empty()) return stops();
    Context* ctx = context();
    const FontProvider* provider = ctx ? &ctx->fonts() : nullptr;
    const std::string_view family = detail::fontFamilyOf(*this);
    const float size = style().fontSize, sc = scale();
    std::string shown = displayText();
    DisplayCache& c = displayCache_;
    if (c.valid && c.provider == provider && c.text == shown && c.family == family && c.size == size &&
        c.scale == sc && c.password == password_)
        return c.stops;
    computeStops(c.stops, shown);
    c.provider = provider;
    c.text = std::move(shown);
    c.family.assign(family);
    c.size = size;
    c.scale = sc;
    c.password = password_;
    c.valid = true;
    return c.stops;
}

std::string TextField::paintedText() const {
    if (!password_) return displayText();
    std::string out;
    const std::size_t n = displayStops().size() - 1;
    out.reserve(kBullet.size() * n);
    for (std::size_t i = 0; i < n; ++i) out += kBullet;
    return out;
}

float TextField::caretDisplayX() const {
    if (preedit_.empty()) return stopX(caret_);
    return xAtOrBefore(displayStops(), std::min(anchor_, caret_) + preeditCursor_);
}

void TextField::abandonComposition() {
    if (preedit_.empty()) return;
    Context* c = context();
    if (c && c->platform() && window()) {
        try {
            c->platform()->clearComposition(window()->id());
        } catch (...) {
            // Also reached from blur on the destruction path, which must not throw.
        }
    }
    clearPreedit();
}

void TextField::clearPreedit() {
    if (preedit_.empty()) return;
    preedit_.clear();
    preeditCursor_ = 0;
    ensureCaretVisible();
    invalidatePaint();
}

std::size_t TextField::stopIndex(std::size_t byte) const {
    const auto& s = stops();
    auto it = std::upper_bound(s.begin(), s.end(), byte,
                               [](std::size_t b, const CaretStop& st) { return b < st.byte; });
    return it == s.begin() ? 0 : static_cast<std::size_t>(it - s.begin()) - 1;
}

float TextField::stopX(std::size_t byte) const { return stops()[stopIndex(byte)].x; }

std::size_t TextField::snapBack(std::size_t byte) const {
    return stops()[stopIndex(std::min(byte, text_.size()))].byte;
}

std::size_t TextField::snapForward(std::size_t byte) const {
    for (const CaretStop& s : stops())
        if (s.byte >= byte) return s.byte;
    return text_.size();
}

std::size_t TextField::stopAtX(float x) const {
    const float rel = x - (contentBox().x - scrollX_);
    const auto& s = stops();
    std::size_t best = 0;
    for (std::size_t i = 1; i < s.size(); ++i)
        if (std::abs(s[i].x - rel) < std::abs(s[best].x - rel)) best = i;
    return s[best].byte;
}

std::size_t TextField::wordLeft(std::size_t byte) const {
    if (password_) return 0;  // the words stay hidden
    const auto& s = stops();
    auto cls = [&](std::size_t i) {
        std::size_t at = s[i].byte;
        return detail::charClass(detail::decodeUtf8(text_, at));
    };
    std::size_t i = stopIndex(byte);
    while (i > 0 && cls(i - 1) == 0) --i;
    if (i > 0) {
        const int c = cls(i - 1);
        while (i > 0 && cls(i - 1) == c) --i;
    }
    return s[i].byte;
}

std::size_t TextField::wordRight(std::size_t byte) const {
    if (password_) return text_.size();
    const auto& s = stops();
    auto cls = [&](std::size_t i) {
        std::size_t at = s[i].byte;
        return detail::charClass(detail::decodeUtf8(text_, at));
    };
    const std::size_t last = s.size() - 1;
    std::size_t i = stopIndex(byte);
    while (i < last && cls(i) == 0) ++i;
    if (i < last) {
        const int c = cls(i);
        while (i < last && cls(i) == c) ++i;
    }
    return s[i].byte;
}

// The run of one class around the cluster after `byte` (the one before it at the end).
void TextField::selectWordAt(std::size_t byte) {
    if (password_) {  // the words stay hidden: a double click selects all
        selectAll();
        return;
    }
    const auto& s = stops();
    if (s.size() < 2) {
        setSelection(0, 0);
        return;
    }
    auto cls = [&](std::size_t i) {
        std::size_t at = s[i].byte;
        return detail::charClass(detail::decodeUtf8(text_, at));
    };
    const std::size_t last = s.size() - 1;
    std::size_t k = stopIndex(byte);
    if (k == last) --k;
    const int c = cls(k);
    std::size_t lo = k, hi = k + 1;
    while (lo > 0 && cls(lo - 1) == c) --lo;
    while (hi < last && cls(hi) == c) ++hi;
    setSelection(s[lo].byte, s[hi].byte);
}

void TextField::ensureCaretVisible() {
    const Rect c = contentBox();
    if (!(c.w > 0)) {
        scrollX_ = 0;
        return;
    }
    float widest = 0;
    for (const CaretStop& s : displayStops()) widest = std::max(widest, s.x);
    const float x = caretDisplayX();
    if (x - scrollX_ > c.w - kCaretWidth) scrollX_ = x - (c.w - kCaretWidth);
    if (x - scrollX_ < 0) scrollX_ = x;
    scrollX_ = std::clamp(scrollX_, 0.f, std::max(0.f, widest + kCaretWidth - c.w));
}

std::optional<TextInputArea> TextField::textInputArea() const {
    return TextInputArea{contentBox(), caretDisplayX() - scrollX_};
}

Size TextField::measure(Size) {
    const Insets pad = style().padding;
    const Insets r = reservedInsets();
    return {kMinContentWidth + pad.left + pad.right + r.left + r.right, lineHeight() + pad.top + pad.bottom};
}

void TextField::arrange(Rect r) {
    Widget::arrange(r);
    ensureCaretVisible();
}

// --- Editing ----------------------------------------------------------------------------------

void TextField::moveCaret(std::size_t to, bool extend) {
    caret_ = to;
    if (!extend) anchor_ = to;
    lastEdit_ = EditKind::Idle;
    ensureCaretVisible();
    restartBlink();
    invalidatePaint();
}

void TextField::pushUndo(EditKind kind) {
    redo_.clear();
    if (kind == EditKind::Typing && lastEdit_ == EditKind::Typing) return;  // the run goes on
    undo_.push_back({text_, anchor_, caret_});
    if (undo_.size() > kUndoLimit) undo_.erase(undo_.begin());
}

bool TextField::replaceSelection(std::string_view insert, EditKind kind) {
    const std::size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
    if (a == b && insert.empty()) return false;
    pushUndo(kind);
    text_.replace(a, b - a, insert);
    ++textRevision_;
    caret_ = anchor_ = snapForward(a + insert.size());
    lastEdit_ = kind;
    ensureCaretVisible();
    restartBlink();
    invalidatePaint();
    emitChanged();
    return true;
}

void TextField::restore(const Snapshot& s) {
    text_ = s.text;
    ++textRevision_;
    anchor_ = snapBack(s.anchor);
    caret_ = snapBack(s.caret);
    lastEdit_ = EditKind::Idle;
    ensureCaretVisible();
    restartBlink();
    invalidatePaint();
}

void TextField::undo() {
    if (undo_.empty()) return;
    Snapshot prev = std::move(undo_.back());
    undo_.pop_back();
    redo_.push_back({text_, anchor_, caret_});
    restore(prev);
    emitChanged();
}

void TextField::redo() {
    if (redo_.empty()) return;
    Snapshot next = std::move(redo_.back());
    redo_.pop_back();
    undo_.push_back({text_, anchor_, caret_});
    if (undo_.size() > kUndoLimit) undo_.erase(undo_.begin());
    restore(next);
    emitChanged();
}

void TextField::copy() {
    if (anchor_ == caret_ || password_) return;
    if (Context* c = context(); c && c->platform()) c->platform()->setClipboardText(selectedText());
}

// A copy: a handler that calls setText must not change what later handlers receive.
void TextField::emitChanged() {
    const std::string now = text_;
    changed.emit(now);
}

// --- Caret blink ------------------------------------------------------------------------------

void TextField::restartBlink() {
    if (!hasFocus()) return;
    Context* ctx = context();
    if (!ctx) return;
    caretOn_ = true;
    invalidatePaint();
    ctx->cancelTimer(blinkTimer_);
    // Cancelled on blur and in the destructor, so `this` is alive whenever it fires.
    struct Tick {
        TextField* self;
        void operator()() const {
            self->blinkTimer_ = TimerId::Invalid;
            self->caretOn_ = !self->caretOn_;
            self->invalidatePaint();
            if (Context* c = self->context()) self->blinkTimer_ = c->addTimer(kCaretBlinkSeconds, Tick{self});
        }
    };
    blinkTimer_ = ctx->addTimer(kCaretBlinkSeconds, Tick{this});
}

void TextField::stopBlink() {
    if (Context* c = context()) c->cancelTimer(blinkTimer_);
    blinkTimer_ = TimerId::Invalid;
    caretOn_ = true;
}

void TextField::focusChanged(bool gained) {
    dragging_ = false;
    tapPending_ = false;
    lastEdit_ = EditKind::Idle;
    if (!gained) {
        focusedByThisDown_ = false;
        abandonComposition();
        stopBlink();
        invalidatePaint();
        return;
    }
    const bool visible = window() && window()->focusVisible();
    // Ruling N4: only a focus the pointer could have given (focus not visible) arms the flag.
    focusedByThisDown_ = !visible;
    if (visible) {  // keyboard or gamepad focus selects all
        anchor_ = 0;
        caret_ = text_.size();
        ensureCaretVisible();
    }
    restartBlink();
}

// --- Input ------------------------------------------------------------------------------------

bool TextField::handleEvent(const Event& e) {
    // The composition ended in the event before this one (only).
    imeJustEnded_ = std::exchange(imeEnded_, false);
    if (auto* p = std::get_if<PointerEvent>(&e)) return handlePointer(*p);
    focusedByThisDown_ = false;
    if (auto* k = std::get_if<KeyEvent>(&e)) return handleKey(*k);
    if (auto* t = std::get_if<TextInputEvent>(&e)) {
        if (!hasFocus()) return false;
        // A commit may follow the composition's end (an empty TextEditingEvent) in the event
        // before. It is an undo step of its own: typing after it starts another run.
        const bool commit = !preedit_.empty() || imeJustEnded_;
        clearPreedit();
        const std::string in = clean(t->utf8);
        if (!in.empty()) replaceSelection(in, commit ? EditKind::Other : EditKind::Typing);
        return true;
    }
    if (auto* t = std::get_if<TextEditingEvent>(&e)) {
        if (!hasFocus()) return false;
        if (preedit_.empty() && t->utf8.empty()) return true;  // no composition to end
        // A new composition ends the typing run, so its commit is an undo step of its own.
        if (preedit_.empty()) lastEdit_ = EditKind::Idle;
        if (t->utf8.empty()) imeEnded_ = true;  // a commit in the next event is still its own
        preedit_ = clean(t->utf8);
        // The cursor counts code points; unset or past the end puts the caret at the end.
        preeditCursor_ = preedit_.size();
        if (t->cursor >= 0) {
            std::size_t at = 0;
            for (int i = 0; i < t->cursor && at < preedit_.size(); ++i) detail::decodeUtf8(preedit_, at);
            preeditCursor_ = at;
        }
        ensureCaretVisible();
        restartBlink();
        invalidatePaint();
        return true;
    }
    return false;
}

bool TextField::handleKey(const KeyEvent& k) {
    if (!k.down) return false;
    if (!preedit_.empty()) {
        // The input method owns the keys while composing: nothing edits, moves or submits.
        // Tab, Escape, Back, PageUp and PageDown still bubble.
        switch (k.key) {
        case Key::Tab:
        case Key::Escape:
        case Key::Back:
        case Key::PageUp:
        case Key::PageDown: return false;
        default: return true;
        }
    }
    // Ctrl+Alt is AltGr on Windows layouts: those keys type text, never a shortcut.
    const bool shortcut = (k.mods.ctrl || k.mods.super) && !k.mods.alt;
    const bool shift = k.mods.shift;
    const auto& s = stops();
    const std::size_t i = stopIndex(caret_);
    const std::size_t prev = i > 0 ? s[i - 1].byte : caret_;
    const std::size_t next = i + 1 < s.size() ? s[i + 1].byte : caret_;
    const bool selection = anchor_ != caret_;
    // Alt without Ctrl or Super on a letter the field claims is left to routing (a menu bar
    // mnemonic or an Alt binding); any text it types still arrives as a TextInputEvent.
    const bool altOnly = k.mods.alt && !k.mods.ctrl && !k.mods.super;
    switch (k.key) {
    case Key::A: case Key::C: case Key::V: case Key::X: case Key::Z: case Key::Space:
        if (altOnly) return false;
        break;
    default: break;
    }
    switch (k.key) {
    case Key::Left:
        if (shortcut) moveCaret(wordLeft(caret_), shift);
        else if (selection && !shift) moveCaret(std::min(anchor_, caret_), false);
        else moveCaret(prev, shift);
        return true;
    case Key::Right:
        if (shortcut) moveCaret(wordRight(caret_), shift);
        else if (selection && !shift) moveCaret(std::max(anchor_, caret_), false);
        else moveCaret(next, shift);
        return true;
    case Key::Home: moveCaret(0, shift); return true;
    case Key::End: moveCaret(text_.size(), shift); return true;
    case Key::Backspace:
    case Key::Delete: {
        if (!selection) {
            const bool back = k.key == Key::Backspace;
            const std::size_t to = back ? (shortcut ? wordLeft(caret_) : prev) : (shortcut ? wordRight(caret_) : next);
            if (to == caret_) return true;
            // The deleted range becomes the selection only inside the edit, so undo restores the
            // caret where it was.
            const std::size_t from = caret_;
            pushUndo(EditKind::Other);
            text_.erase(std::min(from, to), std::max(from, to) - std::min(from, to));
            ++textRevision_;
            // The erase may join the clusters on either side (a vowel jamo after a leading
            // consonant), so the old offset need not be a stop any more.
            caret_ = anchor_ = snapBack(std::min(from, to));
            lastEdit_ = EditKind::Other;
            ensureCaretVisible();
            restartBlink();
            invalidatePaint();
            emitChanged();
            return true;
        }
        replaceSelection({}, EditKind::Other);
        return true;
    }
    case Key::Enter: {
        if (k.repeat) return true;  // a held Enter submits once
        const std::string now = text_;
        submitted.emit(now);
        return true;
    }
    case Key::A:
        if (shortcut) selectAll();
        return true;
    case Key::C:
        if (shortcut) copy();
        return true;
    case Key::X:
        // Without a platform there is no clipboard: cutting would only delete. A password field
        // copies nothing, so it cuts nothing.
        if (shortcut && selection && !password_ && context() && context()->platform()) {
            copy();
            replaceSelection({}, EditKind::Other);
        }
        return true;
    case Key::V:
        if (shortcut) {
            Context* c = context();
            if (!c || !c->platform()) return true;
            const std::string in = clean(c->platform()->clipboardText());
            // Nothing to paste, or the selection itself: no edit (the caret goes after it).
            if (in.empty()) return true;
            if (in == selectedText()) moveCaret(std::max(anchor_, caret_), false);
            else replaceSelection(in, EditKind::Other);
        }
        return true;
    case Key::Z:
        if (shortcut) {
            if (shift) redo();
            else undo();
        }
        return true;
    case Key::Space: return true;  // the text arrives as a TextInputEvent
    default: return false;          // Tab, Escape, Up, Down, PageUp, PageDown, Back
    }
}

bool TextField::handlePointer(const PointerEvent& p) {
    const bool touch = p.type == PointerType::Touch;
    const bool sameDrag = dragging_ && dragType_ == p.type && dragId_ == p.pointerId;
    const bool sameTap = tapPending_ && tapType_ == p.type && tapId_ == p.pointerId;
    switch (p.action) {
    case PointerAction::Down: {
        const bool focusedNow = std::exchange(focusedByThisDown_, false);
        if (p.button != 0 || !hasFocus()) return false;
        abandonComposition();  // a press in the field drops the composition first
        if (touch) {
            // Never consumed: an enclosing ScrollArea measures its slop from this Down.
            tapPending_ = focusedNow;
            dragging_ = !focusedNow;
            if (focusedNow) {
                tapType_ = p.type;
                tapId_ = p.pointerId;
            } else {
                dragType_ = p.type;
                dragId_ = p.pointerId;
                moveCaret(stopAtX(p.pos.x), false);
            }
            return false;
        }
        const double now = context()->time();
        const Vec2 d = p.pos - lastPressPos_;
        if (lastPressTime_ && now - *lastPressTime_ <= kDoubleClickSeconds &&
            std::hypot(d.x, d.y) <= kDoubleClickDistance) {
            lastPressTime_.reset();
            dragging_ = false;
            selectWordAt(stopAtX(p.pos.x));
            return true;
        }
        lastPressTime_ = now;
        lastPressPos_ = p.pos;
        dragging_ = true;
        dragType_ = p.type;
        dragId_ = p.pointerId;
        moveCaret(stopAtX(p.pos.x), false);
        return true;
    }
    case PointerAction::Move:
        focusedByThisDown_ = false;
        if (!sameDrag) return false;  // a touch whose Down focused the field: let it pan
        if (!holdsCapture(p)) {
            dragging_ = false;
            return false;
        }
        moveCaret(stopAtX(p.pos.x), !touch);  // touch moves the caret, never selects
        return true;
    case PointerAction::Up:
        focusedByThisDown_ = false;
        if (sameTap) {
            tapPending_ = false;
            if (holdsCapture(p) && visibleBounds().contains(p.pos)) moveCaret(stopAtX(p.pos.x), false);
            return false;
        }
        if (!sameDrag) return false;
        dragging_ = false;
        return !touch;  // a touch Up bubbles, so a ScrollArea forgets the finger
    case PointerAction::Cancel:
        focusedByThisDown_ = false;
        if (sameTap) tapPending_ = false;
        if (sameDrag) dragging_ = false;
        return false;
    case PointerAction::Leave:
        focusedByThisDown_ = false;
        return false;
    }
    return false;
}

// --- Painting ---------------------------------------------------------------------------------

std::span<const std::string_view> TextField::styleParts() const { return kParts; }

void TextField::paintContent(Painter& p) {
    Context* ctx = context();
    const Rect c = contentBox();
    if (!ctx || !(c.w > 0) || !(c.h > 0)) return;
    const float s = p.scale();
    const float lh = lineHeight();
    const Vec2 origin{c.x - scrollX_, c.y + (c.h - lh) * 0.5f};
    p.pushClip(c);
    const bool composing = !preedit_.empty();
    if (anchor_ != caret_ && !composing) {
        const float x0 = stopX(anchor_), x1 = stopX(caret_);
        // Part "selection": a box per selection rect (square: the fill ignores the radius).
        const Style& sel = partStyle(0);
        const Rect box{origin.x + std::min(x0, x1), origin.y, std::abs(x1 - x0), lh};
        if (box.w > 0 && box.h > 0) {
            detail::PartEffects fx(p, *this, 1, box, sel);
            detail::paintSkinOrFill(p, *this, 1, box, sel, 0);
        }
    }
    const std::string display = paintedText();
    const bool empty = display.empty();
    const std::string& shown = empty ? placeholder_ : display;
    const Color col = empty ? partStyle(1).foreground : style().foreground;
    if (!shown.empty() && col.a > 0) {
        const auto run =
            ctx->textCache().shape(ctx->fonts(), shown, detail::fontFamilyOf(*this), style().fontSize, s, {});
        p.glyphRun(*run, origin, col);
    }
    if (composing && col.a > 0 && s > 0) {
        // The preedit's underline: 1 unit (at least 1 px) along the bottom of the line, snapped
        // like the caret.
        const std::size_t a = std::min(anchor_, caret_);
        const auto& ds = displayStops();
        const float ox = std::round(origin.x * s);
        const float x0 = ox + std::round(xAtOrBefore(ds, a) * s);
        const float x1 = ox + std::round(xAtOrBefore(ds, a + preedit_.size()) * s);
        const float h = std::max(1.f, std::round(kCaretWidth * s));
        const float y = std::round((origin.y + lh) * s) - h;
        if (x1 > x0) p.fillRect({x0 / s, y / s, (x1 - x0) / s, h / s}, col);
    }
    if (hasFocus() && caretOn_ && (anchor_ == caret_ || composing) && style().foreground.a > 0 && s > 0) {
        // Snapped as Painter::glyphRun places glyphs: the origin rounded to whole pixels, then the
        // stop's rounded offset.
        const float px = std::round(origin.x * s) + std::round(caretDisplayX() * s);
        const float py = std::round(origin.y * s);
        const float w = std::max(1.f, std::round(kCaretWidth * s));
        const float h = std::max(1.f, std::round(lh * s));
        p.fillRect({px / s, py / s, w / s, h / s}, style().foreground);
    }
    p.popClip();
}

}  // namespace wb
