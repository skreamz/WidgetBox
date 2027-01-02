// TextField: single-line editing on caret stops, selection, clipboard, undo and caret blink.
#include "widgetbox/text_field.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

#include "caret_moves.hpp"
#include "edit_menu.hpp"
#include "hold_hook.hpp"
#include "input_gate.hpp"
#include "menu_detail.hpp"
#include "mirror.hpp"
#include "own_text.hpp"
#include "popup_focus.hpp"
#include "skin_paint.hpp"
#include "text_drag.hpp"
#include "text_segment.hpp"
#include "touch_selection.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/detail/unicode_text.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

constexpr float kCaretWidth = 1;  // layout units (at least 1 px when painted)
constexpr std::size_t kNoCaret = static_cast<std::size_t>(-1);  // touchDownCaret_ unset
constexpr std::string_view kBullet = "\u2022";  // a password field's mask, one per caret stop
constexpr std::array<std::string_view, 2> kParts{"selection", "placeholder"};

// The style's letter spacing for the field's one line (NaN or an infinity as 0). A single line has no
// line pitch, so lineHeight does not apply.
float spacingOf(const Style& s) { return std::isfinite(s.letterSpacing) ? s.letterSpacing : 0.f; }

std::vector<CaretStop> codePointStops(std::string_view s) {
    std::vector<CaretStop> out;
    for (std::size_t i = 0; i < s.size();) {
        out.push_back({static_cast<std::uint32_t>(i), 0});
        detail::decodeUtf8(s, i);
    }
    out.push_back({static_cast<std::uint32_t>(s.size()), 0});
    return out;
}

// Whether the line's paragraph starts at its right end. Stops that tell no directions go from the left.
bool startsAtRight(const std::vector<CaretStop>& stops, std::string_view shown, TextDirection d) {
    return !std::isnan(stops.front().before) && detail::readsRightToLeft(shown, d);
}

// The last stop at or before byte.
const CaretStop& stopAtOrBefore(const std::vector<CaretStop>& stops, std::size_t byte) {
    auto it = std::upper_bound(stops.begin(), stops.end(), byte,
                               [](std::size_t b, const CaretStop& st) { return b < st.byte; });
    return it == stops.begin() ? stops.front() : *std::prev(it);
}

// How far right the glyphs of `text` go to stand under its stops: detail::trailingBlankRoom. A provider
// that ignores letter spacing (its glyphs then end elsewhere than the spacing says) gets it without.
float glyphShift(std::string_view text, const std::vector<CaretStop>& stops, const GlyphRun& run, TextOptions o) {
    const float room = detail::trailingBlankRoom(text, stops, o);
    if (room == 0 || o.letterSpacing == 0) return room;
    o.letterSpacing = 0;
    const float unspaced = detail::trailingBlankRoom(text, stops, o);
    const float shown = detail::rowWidth(stops) - run.size.w;
    return std::abs(shown - unspaced) < std::abs(shown - room) ? unspaced : room;
}

// r (w's frame) in window layout units: the box of its mapped corners.
Rect toWindow(const Widget& w, Rect r) {
    const Vec2 a = w.mapToWindow({r.x, r.y}), b = w.mapToWindow({r.x + r.w, r.y + r.h});
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::abs(b.x - a.x), std::abs(b.y - a.y)};
}

}  // namespace

// The touch selection's view of the field (D3). Rects and points are in window layout units.
struct TextField::TouchHost final : detail::TouchSelectionHost {
    TextField& f;
    explicit TouchHost(TextField& field) : f(field) {}

    Widget& hostWidget() override { return f; }
    Rect endRect(bool caretEnd) const override {
        const Rect c = f.contentBox();
        const float lh = f.lineHeight();
        const float x = f.textX() + detail::placeX(f.stops(), f.endPlace(caretEnd));
        return toWindow(f, {x, c.y + (c.h - lh) * 0.5f, kCaretWidth, lh});
    }
    Rect visibleTextBox() const override { return toWindow(f, f.contentBox().intersect(f.visibleBounds())); }
    std::optional<Rect> selectionBounds() const override {
        if (!f.mixed()) return std::nullopt;  // the ends say it
        const auto& boxes = f.selectedBoxes();
        if (boxes.empty()) return std::nullopt;
        const Rect c = f.contentBox();
        const float lh = f.lineHeight();
        return toWindow(f, {f.textX() + boxes.front().first, c.y + (c.h - lh) * 0.5f,
                            boxes.back().second - boxes.front().first, lh});
    }
    bool hasSelection() const override { return f.anchor_ != f.caret_; }
    bool selectionIsAll() const override {
        // Empty text has nothing more to select.
        return std::min(f.anchor_, f.caret_) == 0 && std::max(f.anchor_, f.caret_) == f.text_.size();
    }
    bool editable() const override { return f.enabled() && !f.readOnly_; }
    bool password() const override { return f.password_; }
    bool dragEndTo(bool caretEnd, Vec2 windowPoint, bool caretOnly) override {
        const std::optional<Vec2> local = f.mapFromWindow(windowPoint);
        if (!local) return false;
        const detail::CaretPlace place = f.placeAtX(local->x);
        if (caretOnly || f.anchor_ == f.caret_) {
            const bool moved = !f.samePlace(place, f.caretPlace());
            if (!moved && f.anchor_ == f.caret_) return false;
            f.moveCaret(place, false);
            return moved;
        }
        std::size_t to = place.byte;
        // The ends never cross: the moving end keeps at least one stop from the other.
        std::size_t& end = caretEnd ? f.caret_ : f.anchor_;
        const std::size_t other = caretEnd ? f.anchor_ : f.caret_;
        const auto& s = f.stops();
        const std::size_t oi = f.stopIndex(other);
        if (end > other) to = std::max<std::size_t>(to, s[std::min(oi + 1, s.size() - 1)].byte);
        else to = std::min<std::size_t>(to, s[oi > 0 ? oi - 1 : 0].byte);
        if (to == end) return false;
        end = to;
        if (caretEnd) f.caretAfter_ = f.endPlace(true).after;
        f.lastEdit_ = EditKind::Idle;
        f.ensureVisible(detail::placeX(f.stops(), f.endPlace(caretEnd)));  // the moving end stays in view
        f.restartBlink();
        f.invalidatePaint();
        return true;
    }
    // The ends follow the finger (dragEndTo keeps the moving end visible): nothing scrolls on
    // its own, so nothing is left to stop in handleDragEnded.
    void autoScrollToward(Vec2) override {}
    bool canRun(EditAction a) const override { return f.canPerformEditAction(a); }
    void runAction(EditAction a) override {
        struct Acting {
            bool& flag;
            explicit Acting(bool& b) : flag(b) { flag = true; }
            ~Acting() { flag = false; }  // an override need not call the base version
        } acting(f.barActs_);  // the controller's dispatch scope keeps f alive
        f.performEditAction(a);
    }
    bool openMoreMenu(Vec2 windowPoint) override { return detail::ContextMenuHook::open(f, windowPoint); }
    // Asked again and again while the bar shows: it makes no menu. The edit menu counts when an item
    // would be enabled, or the app adds some, so an empty field with nothing to paste shows no bar.
    bool moreApplies() override {
        if (!f.editMenuApplies())
            return detail::ContextMenuHook::applies(f, f.mapToWindow(f.bounds().center()));
        return !f.text_.empty() || f.canUndo() || f.canRedo() || f.contextMenuOpening.size() > 0 ||
               (!f.readOnly_ && detail::clipboardHasText(f.context()));
    }
    void handleDragEnded() override {}
};

struct TextField::MenuState {
    detail::EditMenu menu;
    detail::PopupWait wait;  // internalFocusHeld
};

// Made before the gate judges a replacement of [a, b): when that is the whole text, it is read, and
// filtered, in `form`. The form until then comes back unless the edit is accepted: it may be refused,
// and the app's filter or validator may throw.
struct TextField::FormChange {
    TextField& f;
    const std::string before;
    bool settled = false;

    FormChange(TextField& field, std::size_t a, std::size_t b, const std::string& form)
        : f(field), before(field.internalTextForm()) {
        if (a == 0 && b == f.text_.size()) f.internalSetTextForm(form);
    }
    FormChange(const FormChange&) = delete;
    FormChange& operator=(const FormChange&) = delete;
    ~FormChange() { revert(); }
    void accept() { settled = true; }
    // Before user code hears of a refusal; it may delete the field.
    void revert() {
        if (!std::exchange(settled, true)) f.internalSetTextForm(before);
    }
};

TextField::TextField(std::string text) { setText(std::move(text)); }

// teardown blurs a focused field first (focusChanged cancels the timer and hides the touch
// selection); this covers every other way a pending timer or an overlay widget could outlive
// the field.
TextField::~TextField() {
    if (Context* c = context()) c->cancelTimer(std::exchange(blinkTimer_, TimerId::Invalid));
    hideTouchSelection();
    touchSel_.reset();  // before the host it calls
    menuState_.reset();  // in Widget::teardown's dispatch scope, so the menu's removal is deferred
}

TextField& TextField::setText(std::string text) {
    hideTouchSelection();
    internalSetTextForm(internalTextFormNow());
    text_ = detail::singleLineText(text);
    if (!inEdit_) baseline_ = text_;
    else if (!hasFocus()) oweCommit();  // the handler may have moved the focus before
    ++textRevision_;
    caret_ = anchor_ = text_.size();
    caretAfter_ = true;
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
    refreshTextInput();  // a focused field switches the platform's keyboard now
    return *this;
}

TextField& TextField::setTextDirection(TextDirection d) {
    if (d == direction_) return *this;
    direction_ = d;
    cache_.valid = false;
    displayCache_.valid = false;
    ensureCaretVisible();
    invalidatePaint();
    return *this;
}

TextField& TextField::setTextAlign(Align a) {
    if (a == textAlign_) return *this;
    textAlign_ = a;
    ensureCaretVisible();
    invalidatePaint();
    return *this;
}

TextField& TextField::setReadOnly(bool on) {
    if (on == readOnly_) return *this;
    hideTouchSelection();  // the edit bar's items change
    if (on) abandonComposition();
    readOnly_ = on;
    lastEdit_ = EditKind::Idle;
    setReadOnlyState(on);
    refreshTextInput();  // a focused field starts or stops the platform's text input now
    return *this;
}

TextField& TextField::setDropEnabled(bool on) {
    dropEnabled_ = on;
    if (!on) clearDropCaret();
    return *this;
}

TextField& TextField::setMaxLength(std::size_t clusters) {
    if (clusters == maxLength_) return *this;
    maxLength_ = clusters;
    notifyAccessibilityChanged();  // nothing is drawn
    return *this;
}

TextField& TextField::setInputFilter(std::function<bool(char32_t)> filter) {
    filter_ = std::move(filter);
    combineFilters();
    return *this;
}

void TextField::setBaseInputFilter(std::function<bool(char32_t)> filter) {
    baseFilter_ = std::move(filter);
    combineFilters();
}

void TextField::combineFilters() {
    if (baseFilter_ && filter_)
        gateFilter_ = [base = baseFilter_, own = filter_](char32_t c) { return base(c) && own(c); };
    else
        gateFilter_ = baseFilter_ ? baseFilter_ : filter_;
}

TextField& TextField::setValidator(std::function<bool(std::string_view)> validator) {
    validator_ = std::move(validator);
    return *this;
}

TextField& TextField::setInputKind(TextInputKind kind) {
    if (kind == TextInputKind::Password) return setPassword(true);  // the kind before is kept
    if (kind == kind_) return *this;
    kind_ = kind;
    refreshTextInput();
    return *this;
}

TextField& TextField::setCapitalization(Capitalization c) {
    if (c == capitalization_) return *this;
    capitalization_ = c;
    refreshTextInput();
    return *this;
}

TextField& TextField::setAutocorrect(bool on) {
    if (on == autocorrect_) return *this;
    autocorrect_ = on;
    refreshTextInput();
    return *this;
}

TextField& TextField::setReturnKey(std::optional<ReturnKey> key) {
    if (key == returnKey_) return *this;
    returnKey_ = key;
    refreshTextInput();
    return *this;
}

ReturnKey TextField::returnKey() const {
    if (returnKey_) return *returnKey_;
    switch (returnAction_) {
    case ReturnAction::Next: return ReturnKey::Next;
    case ReturnAction::Done: return ReturnKey::Done;
    case ReturnAction::Submit: break;
    }
    return ReturnKey::Default;
}

TextField& TextField::setReturnAction(ReturnAction action) {
    if (action == returnAction_) return *this;
    returnAction_ = action;
    refreshTextInput();  // the return key hint follows the action
    return *this;
}

TextInputOptions TextField::textInputOptions() const {
    // Password wins: no autocorrect and the kind's own capitalisation.
    if (password_) return {.kind = TextInputKind::Password, .autocorrect = false, .returnKey = returnKey()};
    return {.kind = inputKind(), .autocorrect = autocorrect_, .capitalization = capitalization_, .returnKey = returnKey()};
}

TextField& TextField::setPlaceholder(std::string text) {
    detail::OwnText::appSet(*this, detail::OwnText::Placeholder);
    placeholder_ = std::move(text);
    invalidatePaint();
    return *this;
}

TextField& TextField::setSelection(std::size_t anchor, std::size_t caret) {
    hideTouchSelection();
    select(anchor, caret);
    return *this;
}

void TextField::select(std::size_t anchor, std::size_t caret, std::optional<bool> after) {
    anchor_ = snapBack(anchor);
    caret_ = snapBack(caret);
    caretAfter_ = after.value_or(caret_ > anchor_);
    lastEdit_ = EditKind::Idle;
    ensureCaretVisible();
    restartBlink();
    invalidatePaint();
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
    return ctx->fonts().metricsFor(detail::fontKeyOf(*this), style().fontSize, scale()).lineHeight;
}

Rect TextField::contentBox() const {
    return detail::mirrorIf(detail::rtl(*this), bounds(), bounds().inset(style().padding).inset(reservedInsets()));
}

Align TextField::sideOfText() const {
    return detail::sided(textAlign_ == Align::Fill ? Align::Start : textAlign_, detail::rtl(*this));
}

float TextField::alignShift(float boxWidth, float width) const {
    const float free = std::max(0.f, boxWidth - width);
    switch (sideOfText()) {
    case Align::Center: return free * 0.5f;
    case Align::End: return free;
    default: return 0;
    }
}

float TextField::caretRoom() const { return sideOfText() == Align::Start ? kCaretWidth : 0.f; }

float TextField::insideRight(float x, float right, float width) const {
    return caretRoom() > 0 ? x : std::min(x, right - width);
}

float TextField::textShift(const Rect& content) const {
    // Read from the left, at the left: the line's width does not matter.
    if (!scrollFromRight_ && sideOfText() == Align::Start) return -scroll_;
    const float width = detail::rowWidth(displayStops());
    const float most = std::max(0.f, width + caretRoom() - content.w);
    return alignShift(content.w, width) - (scrollFromRight_ ? std::max(0.f, most - scroll_) : scroll_);
}

float TextField::textX() const {
    const Rect c = contentBox();
    return c.x + textShift(c);
}

TextOptions TextField::lineOptions() const {
    TextOptions o;
    o.letterSpacing = spacingOf(style());
    o.direction = password_ ? TextDirection::LeftToRight : direction_;
    return o;
}

void TextField::computeStops(std::vector<CaretStop>& out, std::string_view shown) const {
    Context* ctx = context();
    const FontKey font = detail::fontKeyOf(*this);
    const float size = style().fontSize, sc = scale();
    const TextOptions o = lineOptions();
    out = ctx ? ctx->fonts().caretStopsFor(shown, font, size, sc, o) : codePointStops(shown);
    // A provider that breaks the contract (no stop at 0 or at the end) falls back to code points.
    if (out.empty() || out.front().byte != 0 || out.back().byte != shown.size()) out = codePointStops(shown);
    if (!password_) return;
    // One bullet per cluster: stop i of the text is where the masked string's stop before bullet i
    // (its byte kBullet.size() * i) is, whichever way the hidden text reads.
    std::string masked;
    masked.reserve(kBullet.size() * (out.size() - 1));
    for (std::size_t i = 1; i < out.size(); ++i) masked += kBullet;
    std::vector<CaretStop> ms = ctx ? ctx->fonts().caretStopsFor(masked, font, size, sc, o) : codePointStops(masked);
    if (ms.empty() || ms.front().byte != 0 || ms.back().byte != masked.size()) ms = codePointStops(masked);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const CaretStop& m = stopAtOrBefore(ms, kBullet.size() * i);
        out[i] = {out[i].byte, m.x, m.before, m.rtl};
    }
}

const std::vector<CaretStop>& TextField::stops() const {
    Context* ctx = context();
    const FontProvider* provider = ctx ? &ctx->fonts() : nullptr;
    const FontKey font = detail::fontKeyOf(*this);
    const float size = style().fontSize, sc = scale(), spacing = spacingOf(style());
    StopCache& c = cache_;
    if (c.valid && c.provider == provider && c.textRevision == textRevision_ && c.family == font.family &&
        c.weight == font.weight && c.italic == font.italic && c.letterSpacing == spacing && c.size == size &&
        c.scale == sc && c.password == password_)
        return c.stops;
    computeStops(c.stops, text_);
    c.mixed = detail::isMixed(c.stops);
    c.fromRight = startsAtRight(c.stops, text_, lineOptions().direction);
    c.provider = provider;
    c.textRevision = textRevision_;
    c.family.assign(font.family);
    c.weight = font.weight;
    c.italic = font.italic;
    c.letterSpacing = spacing;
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
    const FontKey font = detail::fontKeyOf(*this);
    const float size = style().fontSize, sc = scale(), spacing = spacingOf(style());
    std::string shown = displayText();
    DisplayCache& c = displayCache_;
    if (c.valid && c.provider == provider && c.text == shown && c.family == font.family &&
        c.weight == font.weight && c.italic == font.italic && c.letterSpacing == spacing && c.size == size &&
        c.scale == sc && c.password == password_)
        return c.stops;
    computeStops(c.stops, shown);
    c.mixed = detail::isMixed(c.stops);
    c.fromRight = startsAtRight(c.stops, shown, lineOptions().direction);
    c.provider = provider;
    c.text = std::move(shown);
    c.family.assign(font.family);
    c.weight = font.weight;
    c.italic = font.italic;
    c.letterSpacing = spacing;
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
    if (preedit_.empty()) return detail::placeX(stops(), caretPlace());
    return detail::placeX(displayStops(), {std::min(anchor_, caret_) + preeditCursor_, preeditCursor_ > 0});
}

bool TextField::mixed() const {
    stops();  // fills the cache
    return cache_.mixed;
}

detail::CaretPlace TextField::caretPlace() const { return {caret_, caretAfter_}; }

detail::CaretPlace TextField::endPlace(bool caretEnd) const {
    if (anchor_ == caret_) return caretPlace();
    const std::size_t end = caretEnd ? caret_ : anchor_;
    return {end, end == std::max(anchor_, caret_)};
}

bool TextField::samePlace(detail::CaretPlace a, detail::CaretPlace b) const {
    return a.byte == b.byte && detail::placeX(stops(), a) == detail::placeX(stops(), b);
}

const std::vector<std::pair<float, float>>& TextField::selectedBoxes() const {
    detail::selectionBoxes(stops(), std::min(anchor_, caret_), std::max(anchor_, caret_), boxes_,
                           mixed());
    return boxes_;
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

std::size_t TextField::snapBack(std::size_t byte) const {
    return stops()[stopIndex(std::min(byte, text_.size()))].byte;
}

std::size_t TextField::snapForward(std::size_t byte) const {
    for (const CaretStop& s : stops())
        if (s.byte >= byte) return s.byte;
    return text_.size();
}

detail::CaretPlace TextField::placeAtX(float x) const {
    return detail::placeAt(stops(), x - textX(), mixed());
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

void TextField::selectWordAt(detail::CaretPlace p) {
    if (password_) {  // the words stay hidden: a double click selects all
        selectAll();
        return;
    }
    const auto [lo, hi] = wordAt(p);
    hideTouchSelection();
    select(lo, hi, true);
}

std::pair<std::size_t, std::size_t> TextField::wordAt(detail::CaretPlace p) const {
    const auto& s = stops();
    if (s.size() < 2) return {0, 0};
    auto cls = [&](std::size_t i) {
        std::size_t at = s[i].byte;
        return detail::charClass(detail::decodeUtf8(text_, at));
    };
    const std::size_t last = s.size() - 1;
    std::size_t k = stopIndex(p.byte);
    if (k == last || (p.after && k > 0)) --k;
    const int c = cls(k);
    std::size_t lo = k, hi = k + 1;
    while (lo > 0 && cls(lo - 1) == c) --lo;
    while (hi < last && cls(hi) == c) ++hi;
    return {s[lo].byte, s[hi].byte};
}

void TextField::ensureCaretVisible() { ensureVisible(caretDisplayX()); }

void TextField::ensureTypedVisible() {
    const bool turned = scrollFromRight_ != paragraphFromRight();
    ensureCaretVisible();
    const auto& s = displayStops();
    const float boxWidth = contentBox().w;
    const std::size_t byte = preedit_.empty() ? caret_ : std::min(anchor_, caret_) + preeditCursor_;
    const auto at = std::upper_bound(s.begin(), s.end(), byte,
                                     [](std::size_t b, const CaretStop& st) { return b < st.byte; });
    const auto i = static_cast<std::size_t>(at - s.begin()) - 1;
    if (i == 0 || (!turned && s[i - 1].rtl == scrollFromRight_)) return;
    // The letters before the caret that read the same way: all of them when they fit, or the last one.
    const float caret = caretDisplayX();
    std::size_t first = i - 1;
    while (first > 0 && s[first - 1].rtl == s[i - 1].rtl) --first;
    if (!(std::abs(s[first].x - caret) <= boxWidth - kCaretWidth)) first = i - 1;
    ensureVisible(s[first].x);
    ensureVisible(caret);
}

bool TextField::paragraphFromRight() const {
    displayStops();  // fills the cache
    return preedit_.empty() ? cache_.fromRight : displayCache_.fromRight;
}

void TextField::ensureVisible(float x) {
    // The handles and the bar follow the caret, the anchor and the scroll at the next layout.
    if (touchSelectionShown()) requestAfterLayout();
    const bool fromRight = paragraphFromRight();
    const Rect c = contentBox();
    if (!(c.w > 0)) {
        scroll_ = 0;
        scrollFromRight_ = fromRight;
        return;
    }
    const float width = detail::rowWidth(displayStops());
    const float aligned = alignShift(c.w, width), room = caretRoom();
    const float most = std::max(0.f, width + room - c.w);
    // From the left edge here. When the paragraph has turned, the caret stays where it was in the box.
    float left = fromRight ? most - scroll_ : scroll_;
    if (fromRight != scrollFromRight_) left = std::clamp(caretDisplayX() + aligned - caretInBox_, 0.f, most);
    if (x - left > c.w - room) left = x - (c.w - room);
    if (x - left < 0) left = x;
    left = std::clamp(left, 0.f, most);
    scroll_ = fromRight ? most - left : left;
    scrollFromRight_ = fromRight;
    caretInBox_ = caretDisplayX() + aligned - left;
}

std::optional<TextInputArea> TextField::textInputArea() const {
    const Rect c = contentBox();
    return TextInputArea{c, insideRight(caretDisplayX() + textShift(c), c.w, kCaretWidth)};
}

Size TextField::measure(Size) {
    const Insets pad = style().padding;
    const Insets r = reservedInsets();
    return {kMinContentWidth + pad.left + pad.right + r.left + r.right, lineHeight() + pad.top + pad.bottom};
}

void TextField::arrange(Rect r) {
    Widget::arrange(r);
    ensureCaretVisible();  // the touch selection follows (afterLayout)
}

// --- Editing ----------------------------------------------------------------------------------

void TextField::moveCaret(detail::CaretPlace to, bool extend) {
    caret_ = to.byte;
    caretAfter_ = to.after;
    if (!extend) anchor_ = to.byte;
    lastEdit_ = EditKind::Idle;
    ensureCaretVisible();
    restartBlink();
    invalidatePaint();
}

void TextField::pushUndo(EditKind kind, std::string form) {
    redo_.clear();
    if (kind == EditKind::Typing && lastEdit_ == EditKind::Typing) return;  // the run goes on
    undo_.push_back({text_, anchor_, caret_, caretAfter_, std::move(form)});
    if (undo_.size() > kUndoLimit) undo_.erase(undo_.begin());
}

detail::GateResult TextField::gate(std::size_t a, std::size_t b, std::string& insert) const {
    if (insert.empty()) return detail::GateResult::Accepted;
    std::vector<detail::GateEdit> edits{{a, b, std::move(insert)}};
    const detail::GateResult r = gateEdits(edits);
    insert = std::move(edits.front().text);
    return r;
}

detail::GateResult TextField::gateEdits(std::vector<detail::GateEdit>& edits) const {
    const detail::InputRules rules{maxLength_, gateFilter_, validator_};
    if (!rules.active()) return detail::GateResult::Accepted;
    // The caret's own stops (the provider's, or code points when it breaks the contract).
    std::vector<CaretStop> scratch;
    const auto stopsOf = [&](std::string_view s) {
        Context* ctx = context();
        scratch = ctx ? ctx->fonts().caretStopsFor(s, detail::fontKeyOf(*this), style().fontSize, scale(), lineOptions())
                      : codePointStops(s);
        if (scratch.empty() || scratch.front().byte != 0 || scratch.back().byte != s.size()) scratch = codePointStops(s);
        std::vector<std::size_t> out;
        out.reserve(scratch.size());
        for (const CaretStop& st : scratch) out.push_back(st.byte);
        return out;
    };
    return detail::gateEdits(rules, text_, edits, stopsOf, 0, [](std::string whole) { return whole; });
}

bool TextField::replaceSelection(std::string_view in, EditKind kind, bool composed) {
    const std::size_t a = std::min(anchor_, caret_), b = std::max(anchor_, caret_);
    if (a == b && in.empty()) return false;
    std::string gated(in);
    // A deletion leaves nothing to read: the form stays until something is typed.
    FormChange form(*this, a, b, in.empty() ? internalTextForm() : composed ? preeditForm_ : internalTextFormNow());
    const detail::GateResult verdict = gate(a, b, gated);
    if (verdict == detail::GateResult::Refused) {
        form.revert();
        emitRejected();
        return false;
    }
    const std::string_view insert = gated;
    const std::optional<float> retyped =
        insert.empty() && mixed() ? detail::retypedAt(stops(), text_, {a, b}) : std::nullopt;
    pushUndo(kind, form.before);
    form.accept();
    text_.replace(a, b - a, insert);
    ++textRevision_;
    caret_ = anchor_ = snapForward(a + insert.size());
    // With the text typed, where the direction changes after it.
    caretAfter_ = !insert.empty() || detail::sideAfterRemoval(stops(), caret_, retyped, caretAfter_);
    lastEdit_ = kind;
    if (insert.empty()) ensureCaretVisible();
    else ensureTypedVisible();
    restartBlink();
    invalidatePaint();
    emitChanged();
    if (verdict == detail::GateResult::Trimmed) emitRejected();
    return true;
}

void TextField::restore(const Snapshot& s) {
    internalSetTextForm(s.form);
    text_ = s.text;
    ++textRevision_;
    anchor_ = snapBack(s.anchor);
    caret_ = snapBack(s.caret);
    caretAfter_ = s.caretAfter;
    lastEdit_ = EditKind::Idle;
    ensureCaretVisible();
    restartBlink();
    invalidatePaint();
}

void TextField::undoText() {
    if (readOnly_ || undo_.empty()) return;
    Snapshot prev = std::move(undo_.back());
    undo_.pop_back();
    redo_.push_back({text_, anchor_, caret_, caretAfter_, internalTextForm()});
    restore(prev);
    emitChanged();
}

void TextField::redoText() {
    if (readOnly_ || redo_.empty()) return;
    Snapshot next = std::move(redo_.back());
    redo_.pop_back();
    undo_.push_back({text_, anchor_, caret_, caretAfter_, internalTextForm()});
    if (undo_.size() > kUndoLimit) undo_.erase(undo_.begin());
    restore(next);
    emitChanged();
}

void TextField::copyText() {
    if (anchor_ == caret_ || password_) return;
    if (Context* c = context(); c && c->platform()) c->platform()->setClipboardText(selectedText());
}

void TextField::cutText() {
    // Without a platform there is no clipboard: cutting would only delete. A password field
    // copies nothing, so it cuts nothing.
    if (readOnly_ || anchor_ == caret_ || password_ || !context() || !context()->platform()) return;
    copyText();
    replaceSelection({}, EditKind::Other);
}

void TextField::pasteText() {
    Context* c = context();
    if (readOnly_ || !c || !c->platform()) return;
    const std::string in = detail::singleLineText(c->platform()->clipboardText());
    // Nothing to paste, or the selection itself: no edit (the caret goes after it).
    if (in.empty()) return;
    if (in == selectedText()) {
        // It is new all the same.
        FormChange(*this, std::min(anchor_, caret_), std::max(anchor_, caret_), internalTextFormNow()).accept();
        moveCaret({std::max(anchor_, caret_), true}, false);
    } else {
        replaceSelection(in, EditKind::Other);
    }
}

// Shortcut+A then a paste of `text`: one undo step and changed, or no edit when the text is
// already that (the caret goes to the end). Unlike a paste, empty text clears the field.
void TextField::replaceAllAsPaste(std::string_view text) {
    const std::string in = detail::singleLineText(text);
    // The gate first: a refused SetText leaves the composition, the selection and the scroll.
    if (!in.empty() && in != text_) {
        std::string probe = in;
        FormChange form(*this, 0, text_.size(), internalTextFormNow());  // the probe's: replaceSelection() has its own
        const detail::GateResult verdict = gate(0, text_.size(), probe);
        form.revert();
        if (verdict == detail::GateResult::Refused) {
            emitRejected();
            return;
        }
    }
    abandonComposition();
    setSelection(0, text_.size());
    if (!in.empty() && in == selectedText()) {
        internalSetTextForm(internalTextFormNow());
        moveCaret({std::max(anchor_, caret_), true}, false);
    } else {
        replaceSelection(in, EditKind::Other);
    }
}

void TextField::emitRejected() {
    // A scope of its own: a feedback handler's removal waits until `rejected` has run, whichever
    // path refused the edit.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Error, this);
    }
    // The user's edit, like `changed`, while there is one to commit.
    const EmitScope scope(*this, inEdit_ || text_ != baseline_);
    rejected.emit();
}

// A copy: a handler that calls setText must not change what later handlers receive.
void TextField::emitChanged() {
    if (!hasFocus()) oweCommit();  // no blur will follow
    const std::string now = text_;
    const EmitScope scope(*this, true);
    changed.emit(now);
}

// --- Committing -------------------------------------------------------------------------------

void TextField::internalCommitText() {
    if (text_ != baseline_ && !readOnly_) emitCommitted();
}

void TextField::emitCommitted() {
    std::optional<Context::DispatchGuard> guard;  // the handlers may remove this field
    if (Context* c = context()) guard.emplace(*c);
    baseline_ = text_;
    const std::string now = text_;
    const EmitScope scope(*this, false);
    committed.emit(now);
}

void TextField::oweCommit() {
    commitOwed_ = true;
    requestAfterLayout();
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

const TextField::LastPress& TextField::countPress(const PointerEvent& p) {
    // The platform's or the window's count goes over the whole window, and a platform's may allow
    // more distance: a press goes on only from the one before it when that was here and near.
    LastPress now{p.pos, p.clicks, 1};
    if (lastPress_ && p.clicks > 1 && p.clicks == lastPress_->clicks + 1) {
        const Vec2 d = p.pos - lastPress_->pos;
        if (d.x * d.x + d.y * d.y <= Window::kDoubleClickSlop * Window::kDoubleClickSlop) {
            now.run = lastPress_->run + 1;
            now.all = lastPress_->all && now.run == 2;
        }
    }
    lastPress_ = now;
    return *lastPress_;
}

void TextField::focusChanged(bool gained) {
    dragging_ = false;
    if (drag_) drag_->armed = false;
    tapPending_ = false;
    lastEdit_ = EditKind::Idle;
    // Blur, hide, disable, removal and a move to another window all blur first. Hidden before
    // the hold's drag stops, so that stopping it shows nothing.
    if (!gained) hideTouchSelection();
    stopHoldDrag();
    touchDownCaret_ = kNoCaret;
    if (!gained) {
        focusedByThisDown_ = false;
        lastPress_.reset();
        abandonComposition();
        stopBlink();
        invalidatePaint();
        if (text_ != baseline_) oweCommit();  // no user code here
        return;
    }
    commitOwed_ = false;  // back: the edit goes on
    const bool visible = window() && window()->focusVisible();
    // Ruling N4: only a focus the pointer could have given (focus not visible) arms the flag.
    focusedByThisDown_ = !visible;
    // Keyboard or gamepad focus selects all, unless it only comes back from a menu or another popup.
    if (visible && !window()->focusReturns_) {
        anchor_ = 0;
        caret_ = text_.size();
        caretAfter_ = true;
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
    if (auto* k = std::get_if<KeyEvent>(&e)) {
        if (dismissTouchSelection(*k)) return true;
        return handleKey(*k);
    }
    if (auto* t = std::get_if<TextInputEvent>(&e)) {
        if (!hasFocus() || readOnly_) return false;
        hideTouchSelection();
        // A commit may follow the composition's end (an empty TextEditingEvent) in the event
        // before. It is an undo step of its own: typing after it starts another run.
        const bool commit = !preedit_.empty() || imeJustEnded_;
        const bool composed = !preedit_.empty() || (imeJustEnded_ && preeditEndForm_ == internalTextFormNow());
        clearPreedit();
        const std::string in = detail::singleLineText(t->utf8);
        if (!in.empty()) replaceSelection(in, commit ? EditKind::Other : EditKind::Typing, composed);
        return true;
    }
    if (auto* t = std::get_if<TextEditingEvent>(&e)) {
        if (!hasFocus() || readOnly_) return false;
        if (!t->utf8.empty()) hideTouchSelection();
        if (preedit_.empty() && t->utf8.empty()) return true;  // no composition to end
        // A new composition ends the typing run, so its commit is an undo step of its own.
        if (preedit_.empty()) {
            lastEdit_ = EditKind::Idle;
            const bool whole = std::min(anchor_, caret_) == 0 && std::max(anchor_, caret_) == text_.size();
            preeditForm_ = whole ? internalTextFormNow() : internalTextForm();
        }
        if (t->utf8.empty()) {
            imeEnded_ = true;  // a commit in the next event is still its own
            preeditEndForm_ = internalTextFormNow();
        }
        preedit_ = detail::singleLineText(t->utf8);
        // The cursor counts code points; unset or past the end puts the caret at the end.
        preeditCursor_ = preedit_.size();
        if (t->cursor >= 0) {
            std::size_t at = 0;
            for (int i = 0; i < t->cursor && at < preedit_.size(); ++i) detail::decodeUtf8(preedit_, at);
            preeditCursor_ = at;
        }
        ensureTypedVisible();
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
    if (detail::isContextMenuKey(k)) return openEditMenuAtCaret();  // else the window asks the ancestors
    // Ctrl+Alt is AltGr on Windows layouts: those keys type text, never a shortcut.
    const bool shortcut = k.mods.primary && !k.mods.alt;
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
    case Key::Right: {
        const bool right = k.key == Key::Right;
        const detail::CaretPlace from = caretPlace();
        std::optional<detail::CaretPlace> to;
        if (shortcut && password_)  // the words stay hidden
            to = right ? detail::CaretPlace{text_.size(), true} : detail::CaretPlace{};
        else if (shortcut) to = detail::moveWordVisually(s, text_, from, right, mixed());
        else if (selection && !shift)
            to = detail::selectionEdge(s, std::min(anchor_, caret_), std::max(anchor_, caret_), right,
                                       mixed());
        else to = detail::moveVisually(s, from, right, mixed());
        moveCaret(to.value_or(from), shift);
        return true;
    }
    case Key::Home: moveCaret({}, shift); return true;
    case Key::End: moveCaret({text_.size(), true}, shift); return true;
    case Key::Backspace:
    case Key::Delete: {
        if (readOnly_) return false;
        if (!selection) {
            const bool back = k.key == Key::Backspace;
            const std::size_t to = back ? (shortcut ? wordLeft(caret_) : prev) : (shortcut ? wordRight(caret_) : next);
            if (to == caret_) return true;
            // The deleted range becomes the selection only inside the edit, so undo restores the
            // caret where it was.
            const std::size_t from = caret_;
            const std::optional<float> retyped =
                mixed() ? detail::retypedAt(s, text_, {std::min(from, to), std::max(from, to)}) : std::nullopt;
            pushUndo(EditKind::Other);
            text_.erase(std::min(from, to), std::max(from, to) - std::min(from, to));
            ++textRevision_;
            // The erase may join the clusters on either side (a vowel jamo after a leading
            // consonant), so the old offset need not be a stop any more.
            caret_ = anchor_ = snapBack(std::min(from, to));
            caretAfter_ = detail::sideAfterRemoval(stops(), caret_, retyped, caretAfter_);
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
        const std::weak_ptr<int> token = alive_;
        internalCommitText();
        if (token.expired() || removalPendingFor(*this)) return true;
        const std::string now = text_;
        {
            const EmitScope scope(*this, false);
            submitted.emit(now);
        }
        // A handler that moved focus, or hid, removed or destroyed the field, wins.
        if (token.expired() || returnAction_ == ReturnAction::Submit || !hasFocus() || removalPendingFor(*this))
            return true;
        if (Window* w = window()) {
            if (returnAction_ == ReturnAction::Next) w->navigateTab(false);  // wraps as Tab does
            else w->clearFocus();
        }
        return true;
    }
    case Key::A:
        if (shortcut) selectAll();
        return shortcut || !readOnly_;
    case Key::C:
        if (shortcut) copyText();
        return shortcut || !readOnly_;
    case Key::X:
        if (readOnly_) return false;
        if (shortcut) cutText();
        return true;
    case Key::V:
        if (readOnly_) return false;
        if (shortcut) pasteText();
        return true;
    case Key::Z:
        if (readOnly_) return false;
        if (shortcut) {
            if (shift) redoText();
            else undoText();
        }
        return true;
    case Key::Space: return !readOnly_;  // the text arrives as a TextInputEvent
    default: return false;          // Tab, Escape, Up, Down, PageUp, PageDown, Back
    }
}

bool TextField::handlePointer(const PointerEvent& p) {
    const bool touch = p.type == PointerType::Touch;
    // The finger a touch hold gave the field: its drag selects by words (or moves the caret).
    if (holdDrag_ && touch && p.pointerId == holdId_ && p.action != PointerAction::Down) {
        switch (p.action) {
        case PointerAction::Move:
            if (!holdsCapture(p)) {
                endHoldDrag();
                return false;
            }
            // Hidden meanwhile (a key, a press elsewhere): the drag ends where it is.
            if (!holdCaret_ && (!touchSel_ || !touchSel_->active())) {
                stopHoldDrag();
                return true;
            }
            if (!holdMoved_) {
                const Vec2 d = p.pos - holdPos_;
                const Context* c = context();
                const float slop = c ? c->gestureSettings().touchSlop : 0.f;
                if (d.x * d.x + d.y * d.y <= slop * slop) return true;
                holdMoved_ = true;
                if (!holdCaret_) touchSelection().setDragging(true);  // the bar hides while it drags
            }
            holdDragTo(p.pos.x);
            return true;
        case PointerAction::Up:
        case PointerAction::Cancel: endHoldDrag(); return true;
        default: return false;
        }
    }
    // A press inside the selection: a drag of the text once it travels, else a caret at the press.
    if (drag_ && drag_->armedBy(p)) {
        switch (p.action) {
        case PointerAction::Move: {
            if (!holdsCapture(p)) {
                drag_->armed = false;
                return false;
            }
            if (!drag_->passed(p)) return true;
            drag_->armed = false;
            DragData data;
            DragOptions options;
            const std::size_t lo = std::min(anchor_, caret_), hi = std::max(anchor_, caret_);
            detail::prepareTextDrag(data, options, std::string(selectedText()), readOnly_, *drag_,
                                    [this] { dragMovedOut(); });
            drag_->revision = textRevision_;
            dragLo_ = lo;
            dragHi_ = hi;
            if (startDrag(p, std::move(data), std::move(options))) return true;
            drag_->active = false;
            // The session refused: select from the press, as a press outside the selection does.
            dragging_ = true;
            dragType_ = p.type;
            dragId_ = p.pointerId;
            moveCaret(placeAtX(drag_->pos.x), false);
            moveCaret(placeAtX(p.pos.x), true);
            return true;
        }
        case PointerAction::Up:
            drag_->armed = false;
            moveCaret(placeAtX(drag_->pos.x), false);
            return true;
        case PointerAction::Cancel: drag_->armed = false; return false;
        default: break;
        }
    }
    const bool sameDrag = dragging_ && dragType_ == p.type && dragId_ == p.pointerId;
    const bool sameTap = tapPending_ && tapType_ == p.type && tapId_ == p.pointerId;
    switch (p.action) {
    case PointerAction::Down: {
        // Another button of a drag's own pointer: the drag goes on, and no menu opens for it.
        const bool chorded = !touch && ((dragging_ && dragType_ == p.type && dragId_ == p.pointerId) ||
                                        (drag_ && drag_->armed));
        if (drag_) drag_->armed = false;
        const bool focusedNow = std::exchange(focusedByThisDown_, false);
        if (holdDrag_) {
            // Another pointer: the hold's drag ends where it is. A second finger does nothing
            // more here (the selection stays); a mouse or pen press goes on (and hides).
            endHoldDrag();
            if (touch) return false;
        }
        if (!touch) hideTouchSelection();  // any mouse or pen press, any button
        if (p.button == 2 && !touch && !chorded) contextPress(p.pos.x);  // the window opens the menu next
        if (p.button != 0 || !hasFocus()) return false;
        abandonComposition();  // a press in the field drops the composition first
        // A press in the field hides the touch selection (a touch tap here then places the
        // caret, as before).
        hideTouchSelection();
        if (touch) {
            // Only a Down on a field focused before it knows where the caret was.
            touchDownCaret_ = focusedNow ? kNoCaret : caret_;
            touchDownAfter_ = caretAfter_;
            touchDownSelection_ = anchor_ != caret_;
            // Never consumed: an enclosing ScrollArea measures its slop from this Down.
            tapPending_ = focusedNow;
            dragging_ = !focusedNow;
            if (focusedNow) {
                tapType_ = p.type;
                tapId_ = p.pointerId;
            } else {
                dragType_ = p.type;
                dragId_ = p.pointerId;
                moveCaret(placeAtX(p.pos.x), false);
            }
            return false;
        }
        // Every second press of a run: the third is a click again.
        if (const LastPress press = countPress(p); press.run % 2 == 0) {
            dragging_ = false;
            if (press.all) selectAll();
            else selectWordAt(placeAtX(p.pos.x));
            return true;
        }
        if (!password_ && anchor_ != caret_ && detail::TextDragState::canArm(p) && !isDragSource() &&
            overSelection(p.pos.x)) {
            dragState().arm(p);
            dragging_ = false;
            return true;
        }
        dragging_ = true;
        dragType_ = p.type;
        dragId_ = p.pointerId;
        moveCaret(placeAtX(p.pos.x), false);
        return true;
    }
    case PointerAction::Move:
        focusedByThisDown_ = false;
        if (!sameDrag) return false;  // a touch whose Down focused the field: let it pan
        if (!holdsCapture(p)) {
            dragging_ = false;
            return false;
        }
        moveCaret(placeAtX(p.pos.x), !touch);  // touch moves the caret, never selects
        return true;
    case PointerAction::Up:
        focusedByThisDown_ = false;
        if (sameTap) {
            tapPending_ = false;
            if (holdsCapture(p) && visibleBounds().contains(p.pos)) {
                moveCaret(placeAtX(p.pos.x), false);
                showCaretHandle();
            }
            return false;
        }
        if (!sameDrag) return false;
        dragging_ = false;
        if (touch && holdsCapture(p)) showCaretHandle();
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

// --- Drag and drop ----------------------------------------------------------------------------

detail::TextDragState& TextField::dragState() {
    if (!drag_) drag_ = std::make_unique<detail::TextDragState>();
    return *drag_;
}

bool TextField::overSelection(float x) const {
    const float rel = x - textX();
    return std::ranges::any_of(selectedBoxes(), [&](const auto& b) { return rel >= b.first && rel <= b.second; });
}

void TextField::clearDropCaret() {
    if (!dropAt_) return;
    dropAt_.reset();
    invalidatePaint();
}

DropAction TextField::dragOver(const DragEvent& e) {
    // A DropHandler the app set is authoritative: it alone answers, as on a plain widget.
    if (hasDropHandler()) {
        clearDropCaret();
        return Widget::dragOver(e);
    }
    const DropAction a =
        dropEnabled_ && enabled() && !readOnly_ ? detail::textDropAction(e, *this) : DropAction::Ignore;
    if (a == DropAction::Ignore) {
        clearDropCaret();
        return a;
    }
    const detail::CaretPlace at = placeAtX(e.pos.x);
    if (dropAt_ != at.byte || dropAfter_ != at.after) {
        dropAt_ = at.byte;
        dropAfter_ = at.after;
        invalidatePaint();
    }
    return a;
}

void TextField::dragLeave() {
    clearDropCaret();
    if (hasDropHandler()) Widget::dragLeave();
}

bool TextField::drop(const DragEvent& e, DropAction action) {
    clearDropCaret();
    if (hasDropHandler()) return Widget::drop(e, action);
    if (!dropEnabled_ || !enabled() || readOnly_ || detail::textDropAction(e, *this) == DropAction::Ignore) return false;
    const std::optional<std::string_view> t = detail::dragText(e);
    if (!t) return false;
    std::string in = detail::singleLineText(*t);
    if (in.empty()) return false;
    const std::size_t at = placeAtX(e.pos.x).byte;
    if (e.source == this && drag_ && drag_->active) {
        // Its own drag: nothing when the text changed meanwhile (the range is stale) or when it
        // lands on the dragged range.
        if (drag_->revision != textRevision_ || detail::dropOnSelection(at, dragLo_, dragHi_)) return false;
        if (action == DropAction::Move) return dropMove(at);
    }
    return dropInsert(at, std::move(in));
}

bool TextField::dropInsert(std::size_t at, std::string in) {
    // The gate first: a refused drop leaves the selection, the composition and the focus.
    FormChange form(*this, at, at, internalTextFormNow());
    const detail::GateResult verdict = gate(at, at, in);
    if (verdict == detail::GateResult::Refused) {
        form.revert();
        emitRejected();
        return false;
    }
    abandonComposition();
    hideTouchSelection();
    pushUndo(EditKind::Other, form.before);  // first: undo restores the selection the field had
    if (!hasFocus()) focus();
    text_.insert(at, in);
    form.accept();
    ++textRevision_;
    caret_ = anchor_ = snapForward(at + in.size());
    caretAfter_ = true;
    lastEdit_ = EditKind::Other;
    ensureTypedVisible();
    restartBlink();
    invalidatePaint();
    emitChanged();
    if (verdict == detail::GateResult::Trimmed) emitRejected();
    return true;
}

bool TextField::dropMove(std::size_t at) {
    const std::size_t lo = dragLo_, hi = dragHi_;
    const std::string moved = text_.substr(lo, hi - lo);
    std::vector<detail::GateEdit> edits;
    if (at < lo) {
        edits.push_back({at, at, moved});
        edits.push_back({lo, hi, {}});
    } else {
        edits.push_back({lo, hi, {}});
        edits.push_back({at, at, moved});
    }
    // A move must pass untrimmed: a trim would lose the text it deletes.
    if (gateEdits(edits) != detail::GateResult::Accepted) {
        emitRejected();
        return false;
    }
    abandonComposition();
    hideTouchSelection();
    if (!hasFocus()) focus();
    pushUndo(EditKind::Other);  // undo restores the text and the dragged selection
    text_ = detail::applyGateEdits(text_, edits);
    ++textRevision_;
    caret_ = anchor_ = snapForward((at < lo ? at : at - (hi - lo)) + moved.size());
    caretAfter_ = true;
    lastEdit_ = EditKind::Other;
    drag_->droppedOnSelf = true;
    ensureTypedVisible();
    restartBlink();
    invalidatePaint();
    emitChanged();
    return true;
}

void TextField::dragMovedOut() {
    if (!drag_ || drag_->revision != textRevision_ || readOnly_) return;
    abandonComposition();
    hideTouchSelection();
    // The dragged range, in the direction the selection had when it still covers it.
    if (std::min(anchor_, caret_) != dragLo_ || std::max(anchor_, caret_) != dragHi_) {
        anchor_ = dragLo_;
        caret_ = dragHi_;
        caretAfter_ = true;
    }
    replaceSelection({}, EditKind::Other);
}

// --- Touch selection --------------------------------------------------------------------------

detail::TouchSelection& TextField::touchSelection() {
    if (!touchSel_) {
        touchHost_ = std::make_unique<TouchHost>(*this);
        touchSel_ = std::make_unique<detail::TouchSelection>(*touchHost_);
    }
    return *touchSel_;
}

void TextField::hideTouchSelection() {
    if (touchSel_) touchSel_->hideAll();
}

void TextField::dismissTouchSelection() { hideTouchSelection(); }

bool TextField::dismissTouchSelection(const KeyEvent& k) {
    if (!k.down || !touchSelectionShown()) return false;
    // Escape and Back close the edit bar (consumed); any key hides the rest.
    const bool bar = touchSel_->barShown();
    hideTouchSelection();
    return bar && (k.key == Key::Escape || k.key == Key::Back);
}

bool TextField::touchSelectionShown() const {
    return touchSel_ && (touchSel_->handlesShown() || touchSel_->caretHandleShown() || touchSel_->barShown());
}

void TextField::showCaretHandle() {
    if (!hasFocus() || !enabled()) return;
    const Context* c = context();
    if (!c || c->gestureSettings().selectionHandles != SelectionHandles::Teardrop) return;
    touchSelection().showCaretHandle();
}

// Anywhere on the field but a subclass's reserved room (a ComboBox's arrow, a prefix).
bool TextField::acceptsTouchHold(Vec2 point) const {
    // A field that cannot take focus cannot select: the hold is not its (ruling F-I2).
    if (!enabled() || !isFocusable()) return false;
    const Rect b = bounds();
    const Insets r = reservedInsets();
    const Insets pad = style().padding;
    const float x0 = r.left > 0 ? b.x + pad.left + r.left : b.x;
    const float x1 = r.right > 0 ? b.x + b.w - pad.right - r.right : b.x + b.w;
    if (!detail::rtl(*this)) return point.x >= x0 && point.x < x1;
    const Rect room = detail::mirrorIn(b, {x0, b.y, x1 - x0, b.h});
    return point.x >= room.x && point.x < room.x + room.w;
}

void TextField::touchHeld(const PointerEvent& e) {
    if (!enabled()) return;
    if (!hasFocus()) focus();
    // focus() ran the focus handlers: they may have moved focus on, or hidden or removed this.
    if (!hasFocus() || !window()) return;
    focusedByThisDown_ = false;  // that focus belongs to this hold, not to a later Down
    abandonComposition();
    tapPending_ = false;  // the Up is no tap
    dragging_ = false;
    hideTouchSelection();
    stopHoldDrag();
    holdDrag_ = true;
    holdMoved_ = false;
    holdId_ = e.pointerId;
    holdPos_ = e.pos;
    const Context* c = context();
    const bool lollipop = c && c->gestureSettings().selectionHandles == SelectionHandles::Lollipop;
    const detail::CaretPlace at = placeAtX(e.pos.x);
    // The caret before this finger's Down moved it (a Down on the focused field moves it).
    const std::size_t caretBefore = std::exchange(touchDownCaret_, kNoCaret);
    holdCaret_ = lollipop && !touchDownSelection_ && caretBefore != kNoCaret &&
                 samePlace(at, {caretBefore, touchDownAfter_}) && !text_.empty();
    if (holdCaret_) {  // iOS: a hold on the caret drags it (no caret handle in this mode)
        if (caret_ != at.byte || anchor_ != at.byte) moveCaret(at, false);
        return;
    }
    // The cluster under the finger: none before the text, past it, or in empty text.
    const auto& s = stops();
    const float rel = e.pos.x - textX();
    const std::optional<std::size_t> k = detail::clusterAt(s, rel);
    bool word = false;
    if (password_ && !text_.empty()) {
        select(0, text_.size(), true);  // the words stay hidden
        word = true;
    } else if (k) {
        std::size_t b = s[*k].byte;
        if (detail::charClass(detail::decodeUtf8(text_, b)) != 0) {
            const auto [lo, hi] = wordAt({s[*k].byte, false});
            select(lo, hi, true);
            word = true;
        }
    }
    if (!word) moveCaret(at, false);  // whitespace, past the text or empty: the caret goes there
    holdLo_ = std::min(anchor_, caret_);
    holdHi_ = std::max(anchor_, caret_);
    if (word) touchSelection().showSelection();
    else touchSelection().showBarOnly();
}

void TextField::holdDragTo(float x) {
    const detail::CaretPlace place = placeAtX(x);
    if (holdCaret_) {
        if (!samePlace(place, caretPlace())) moveCaret(place, false);
        return;
    }
    const std::size_t at = place.byte;
    if (password_) return;  // everything stays selected
    std::size_t a = holdLo_, c = holdHi_;
    if (mixed()) {
        // The word the finger is on: next to a change of direction the nearest stop can be the far
        // end of it.
        const auto [lo, hi] = wordAt(place);
        if (at == holdLo_ && holdLo_ == holdHi_) {
            // Still where a hold beside no word put the caret.
        } else if (lo >= holdHi_) {
            c = hi;
        } else if (lo < holdLo_) {
            a = holdHi_;
            c = lo;
        }
    } else if (at > holdHi_) {
        // To the end of the run the stop before `at` is in.
        const std::size_t i = stopIndex(at);
        c = wordAt({stops()[i > 0 ? i - 1 : 0].byte, false}).second;
    } else if (at < holdLo_) {
        a = holdHi_;
        c = wordAt({at, false}).first;
    }
    if (a == anchor_ && c == caret_) return;
    select(a, c, c > a);
    // A drag out of whitespace grows a selection: the handles show (the bar waits for the Up).
    if (anchor_ != caret_ && touchSel_ && !touchSel_->handlesShown()) touchSel_->showSelection();
}

void TextField::endHoldDrag() {
    if (!holdDrag_) return;
    // Shown for what the drag left (unless hidden meanwhile), then the bar comes back.
    if (holdMoved_ && !holdCaret_ && touchSel_ && touchSel_->active()) {
        if (anchor_ != caret_) touchSel_->showSelection();
        else touchSel_->showBarOnly();
    }
    stopHoldDrag();
}

void TextField::stopHoldDrag() {
    if (!std::exchange(holdDrag_, false)) return;
    // The controller's drag flag is the field's to clear, also when hidden meanwhile.
    if (holdMoved_ && !holdCaret_ && touchSel_) touchSel_->setDragging(false);
}

void TextField::windowChanged(Window* old) {
    Widget::windowChanged(old);
    if (touchSel_) touchSel_->windowChanged();
    if (menuState_) menuState_->menu.moveTo(window());
}

void TextField::afterLayout() {
    Widget::afterLayout();
    if (touchSel_) touchSel_->relayout();
    // With the focus in the field's menu, or another popup at it, the edit goes on.
    if (!commitOwed_ || (!hasFocus() && internalFocusHeld())) return;
    commitOwed_ = false;
    if (!hasFocus()) internalCommitText();
}

// --- The edit commands and menu ---------------------------------------------------------------

bool TextField::takesCommands() const { return enabled() && !composing(); }

bool TextField::runCommand(EditAction action) {
    if (!takesCommands() || removalPendingFor(*this)) return false;
    std::optional<Context::DispatchGuard> guard;  // the handlers may remove this field
    if (Context* c = context()) guard.emplace(*c);
    const std::uint64_t before = textRevision_;
    const std::size_t anchorBefore = anchor_, caretBefore = caret_;
    bool did = false;  // what changes neither the text nor the selection
    switch (action) {
    case EditAction::Undo: undoText(); break;
    case EditAction::Redo: redoText(); break;
    case EditAction::Cut: cutText(); break;
    case EditAction::Copy:
        did = canPerformEditAction(action);
        copyText();
        break;
    case EditAction::Paste: pasteText(); break;
    case EditAction::SelectAll:
        did = canPerformEditAction(action);
        select(0, text_.size());
        break;
    }
    if (textRevision_ == before) return did || anchor_ != anchorBefore || caret_ != caretBefore;
    internalCommandEdited();
    return true;
}

bool TextField::canPerformEditAction(EditAction action) const {
    if (!takesCommands()) return false;
    const Context* c = context();
    const bool copies = anchor_ != caret_ && !password_ && c && c->platform();
    switch (action) {
    case EditAction::Undo: return !readOnly_ && !undo_.empty();
    case EditAction::Redo: return !readOnly_ && !redo_.empty();
    case EditAction::Cut: return !readOnly_ && copies;
    case EditAction::Copy: return copies;
    case EditAction::Paste: return !readOnly_ && detail::clipboardHasText(c);
    case EditAction::SelectAll: return !text_.empty();
    }
    return false;
}

bool TextField::performEditAction(EditAction action) {
    if (!std::exchange(barActs_, false)) hideTouchSelection();
    return runCommand(action);
}

void TextField::copy() {
    hideTouchSelection();
    runCommand(EditAction::Copy);
}

void TextField::cut() {
    hideTouchSelection();
    runCommand(EditAction::Cut);
}

void TextField::paste() {
    hideTouchSelection();
    runCommand(EditAction::Paste);
}

void TextField::undo() {
    hideTouchSelection();
    runCommand(EditAction::Undo);
}

void TextField::redo() {
    hideTouchSelection();
    runCommand(EditAction::Redo);
}

bool TextField::canUndo() const { return TextField::canPerformEditAction(EditAction::Undo); }

bool TextField::canRedo() const { return TextField::canPerformEditAction(EditAction::Redo); }

TextField::MenuState& TextField::menuState() {
    if (!menuState_) menuState_ = std::make_unique<MenuState>();
    return *menuState_;
}

TextField& TextField::setEditMenu(bool on) {
    if (on == editMenuOn_) return *this;
    editMenuOn_ = on;
    if (!on && menuState_) menuState_->menu.remove(true);  // user code, when it was open
    return *this;
}

bool TextField::editMenuApplies() const {
    return editMenuOn_ && !contextMenu() && window() && enabled() && isFocusable();
}

std::optional<Menu*> TextField::contextMenuFor(Widget& target, std::optional<Vec2> point) {
    // A touch hold selects, or is an ancestor's where the field takes none.
    if (&target != this || !editMenuApplies() || detail::HoldHook::touchHoldAsks(*this) || removalPendingFor(*this))
        return Widget::contextMenuFor(target, point);
    detail::EditMenu& menu = menuState().menu;
    if (Menu* m = menu.get()) return m;
    return &menu.build(*window(), [this](Widget& w) { fillEditMenu(w); });
}

void TextField::fillEditMenu(Widget& target) {
    Context* c = context();
    if (!c || !menuState_ || !menuState_->menu.get()) return;
    Context::DispatchGuard guard(*c);
    Menu& m = *menuState_->menu.get();
    abandonComposition();  // the menu is about to take the focus, which ends it: the items are for after
    m.clear();
    if (&target != this) return;  // opened by code for another widget
    detail::addEditItems(
        m, !readOnly_, [this](EditAction a) { return canPerformEditAction(a); },
        [this](EditAction a) { performEditAction(a); });
    contextMenuOpening.emit(m);
}

bool TextField::openEditMenuAtCaret() {
    if (!editMenuApplies()) return false;
    const Rect c = contentBox();
    const float x = insideRight(caretDisplayX() + textShift(c), c.w, kCaretWidth);
    return showContextMenuAt(
        mapToWindow({c.x + std::clamp(x, 0.f, std::max(0.f, c.w)), c.y + (c.h + lineHeight()) * 0.5f}));
}

void TextField::contextPress(float x) {
    if (!hasFocus()) focus();  // a NumberField takes no focus at a press
    if (!hasFocus() || removalPendingFor(*this)) return;  // refused, or a focus handler's doing
    focusedByThisDown_ = false;
    dragging_ = false;
    abandonComposition();
    if (!overSelection(x)) moveCaret(placeAtX(x), false);
}

bool TextField::internalFocusHeld() {
    if (!menuState_ && !detail::popupHoldingFocus(*this)) return false;
    detail::PopupWait& wait = menuState().wait;
    const bool waited = wait.waiting();
    if (wait.waits(*this, [this] { requestAfterLayout(); })) return true;
    // Asked before the wait's own turn, as by a PropertyGrid that commits what is owed: the rest of it,
    // such as a ComboBox that closes its list, is still to come.
    if (waited) requestAfterLayout();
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
    const Vec2 origin{c.x + textShift(c), c.y + (c.h - lh) * 0.5f};
    p.pushClip(c);
    const bool composing = !preedit_.empty();
    if (anchor_ != caret_ && !composing) {
        // Part "selection": a box per selection rect (square: the fill ignores the radius), its
        // effects around them all.
        const Style& sel = partStyle(0);
        const auto& boxes = selectedBoxes();
        if (!boxes.empty() && lh > 0) {
            const auto rectOf = [&](float x0, float x1) { return Rect{origin.x + x0, origin.y, x1 - x0, lh}; };
            detail::PartEffects fx(p, *this, 1, rectOf(boxes.front().first, boxes.back().second), sel);
            for (const auto& [x0, x1] : boxes) detail::paintSkinOrFill(p, *this, 1, rectOf(x0, x1), sel, 0);
        }
    }
    // The text itself is painted in place; only a preedit or a password's bullets build a
    // string (a copy of a long text each paint would allocate every frame).
    std::string built;
    if (password_ || composing) built = paintedText();
    const std::string_view display = password_ || composing ? std::string_view(built) : std::string_view(text_);
    const bool empty = display.empty();
    const std::string_view shown = empty ? std::string_view(placeholder_) : display;
    const Color col = empty ? partStyle(1).foreground : style().foreground;
    if (!shown.empty() && col.a > 0) {
        TextOptions o = lineOptions();
        if (empty) o.direction = TextDirection::Auto;  // the placeholder is a text of its own
        const auto run = ctx->textCache().shape(ctx->fonts(), shown, detail::fontKeyOf(*this), style().fontSize, s, o);
        // Moved by whole pixels, as the caret's own offset is rounded.
        const float shift = empty || password_ ? 0.f : glyphShift(shown, displayStops(), *run, o);
        float x = shift == 0 || !(s > 0) ? origin.x : (std::round(origin.x * s) + std::round(shift * s)) / s;
        if (empty) {  // by its own width; one that does not fit shows its paragraph's start
            const float over = std::max(0.f, run->size.w - c.w);
            x = c.x + alignShift(c.w, run->size.w) - (detail::readsRightToLeft(shown, o.direction) ? over : 0.f);
        }
        p.glyphRun(*run, {x, origin.y}, col);
    }
    if (composing && col.a > 0 && s > 0) {
        // The preedit's underline: 1 unit (at least 1 px) along the bottom of the line, snapped
        // like the caret.
        const std::size_t a = std::min(anchor_, caret_);
        const float ox = std::round(origin.x * s);
        const float h = std::max(1.f, std::round(kCaretWidth * s));
        const float y = std::round((origin.y + lh) * s) - h;
        const auto& ds = displayStops();  // fills the cache read next
        detail::selectionBoxes(ds, a, a + preedit_.size(), boxes_, displayCache_.mixed);
        for (const auto& b : boxes_) {
            const float x0 = ox + std::round(b.first * s), x1 = ox + std::round(b.second * s);
            if (x1 > x0) p.fillRect({x0 / s, y / s, (x1 - x0) / s, h / s}, col);
        }
    }
    // A caret's left edge in pixels, for its x in the row. Snapped as Painter::glyphRun places glyphs: the
    // origin rounded to whole pixels, then the stop's rounded offset. The box's right edge is its last whole
    // pixel.
    const auto caretPx = [&](float rowX, float w) {
        const float px = std::round(origin.x * s) + std::round(rowX * s);
        return insideRight(px, std::floor((c.x + c.w) * s + 0.01f), w);
    };
    if (hasFocus() && caretOn_ && (anchor_ == caret_ || composing) && style().foreground.a > 0 && s > 0) {
        const float w = std::max(1.f, std::round(kCaretWidth * s));
        const float px = caretPx(caretDisplayX(), w);
        const float py = std::round(origin.y * s);
        const float h = std::max(1.f, std::round(lh * s));
        p.fillRect({px / s, py / s, w / s, h / s}, style().foreground);
    }
    if (dropAt_ && style().foreground.a > 0 && s > 0) {
        // The drop caret: the caret's look at the drop stop, shown without focus and not blinking.
        const float w = std::max(1.f, std::round(kCaretWidth * s));
        const float px = caretPx(detail::placeX(stops(), {*dropAt_, dropAfter_}), w);
        const float py = std::round(origin.y * s);
        const float h = std::max(1.f, std::round(lh * s));
        p.fillRect({px / s, py / s, w / s, h / s}, style().foreground);
    }
    p.popClip();
}

// --- Accessibility ---------------------------------------------------------------------------

// Never reads displayText() or the masked string: a password field says nothing of its text,
// not even its length (the selection offsets would give that away).
void TextField::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    out.actions.remove(AccessAction::Activate);  // activate() does nothing
    if (out.name.empty()) out.name = placeholder_;
    if (password_) {
        out.states.password = true;
    } else {
        out.value = text_;
        out.selectionStart = static_cast<int>(anchor_);
        out.selectionEnd = static_cast<int>(caret_);
    }
    out.states.readOnly = readOnly_;
    if (!readOnly_) out.maxLength = detail::accessMaxLength(maxLength_);
    if (enabled()) {
        if (!readOnly_) out.actions.add(AccessAction::SetText);
        out.actions.add(AccessAction::SetSelection);
    }
    if (editMenuApplies()) out.actions.add(AccessAction::ShowMenu);
}

bool TextField::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    switch (action) {
    case AccessAction::SetText: {
        if (!enabled() || readOnly_) return false;
        const std::weak_ptr<int> token = alive_;
        replaceAllAsPaste(args.text);
        if (token.expired() || removalPendingFor(*this)) return true;
        commitOwed_ = false;  // without the focus the edit owed one: this is it
        internalCommitText();
        return true;
    }
    case AccessAction::SetSelection: {
        if (!enabled()) return false;
        const auto at = [this](int offset) {
            return static_cast<std::size_t>(std::clamp(offset, 0, static_cast<int>(text_.size())));
        };
        setSelection(at(args.selectionStart), at(args.selectionEnd));
        return true;
    }
    case AccessAction::ShowMenu: {
        if (!editMenuApplies()) return Widget::performAccessibilityAction(action, args);
        if (!hasFocus()) {
            const std::size_t from = anchor_, to = caret_;
            const bool after = caretAfter_;
            focus();  // as from the keyboard it selects all
            if (!hasFocus()) return false;
            select(from, to, after);
        }
        return openEditMenuAtCaret();
    }
    default: return Widget::performAccessibilityAction(action, args);
    }
}

}  // namespace wb
