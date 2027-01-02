// NumberField: a TextField holding a number, scrubbed by dragging; DragLabel.
#include "widgetbox/number_field.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "access_tree_builder.hpp"
#include "hold_hook.hpp"
#include "mirror.hpp"
#include "number_detail.hpp"
#include "number_text.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/text_layout.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/painter.hpp"

namespace wb {

namespace {

constexpr std::array<std::string_view, 5> kParts{"selection", "placeholder", "prefix", "fill", "suffix"};
constexpr std::size_t kPrefixPart = 2;
constexpr std::size_t kFillPart = 3;
constexpr std::size_t kSuffixPart = 4;
constexpr double kIntegerLimit = 9007199254740992.0;  // 2^53
constexpr std::string_view kMixedPlaceholder = "\u2014";

double multiplier(Modifiers m) { return m.shift ? 10.0 : (m.alt ? 0.1 : 1.0); }

// Whether a move from the press starts a scrub: past the threshold horizontally and, for touch,
// more horizontal than vertical.
bool startsScrub(Vec2 start, Vec2 now, bool touch) {
    const float dx = std::abs(now.x - start.x), dy = std::abs(now.y - start.y);
    return dx > kDragThreshold && (!touch || dx > dy);
}

// Whether w and every widget around it are visible.
bool visibleInTree(const Widget& w) {
    for (const Widget* p = &w; p; p = p->parent())
        if (!p->visible()) return false;
    return true;
}

// The characters detail::evaluateExpression can read in any region: digits, a decimal point or
// comma, the operators and signs, parentheses, spaces and tabs, and an exponent's e or E.
bool expressionCharacter(char32_t c) {
    if (c >= U'0' && c <= U'9') return true;
    switch (c) {
    case U'.':
    case U',':
    case U'+':
    case U'-':
    case U'*':
    case U'/':
    case U'(':
    case U')':
    case U' ':
    case U'\t':
    case U'e':
    case U'E': return true;
    default: return false;
    }
}

}  // namespace

NumberField::NumberField(double value) {
    setBaseInputFilter([this](char32_t c) {
        if (expressionCharacter(c)) return true;
        std::size_t i = 0;
        if (c == detail::decodeUtf8(detail::regionOf(*this).decimalSeparator, i)) return true;
        i = 0;
        return !entryPoint_.empty() && c == detail::decodeUtf8(entryPoint_, i);
    });
    setTextDirection(TextDirection::LeftToRight);
    setAutocorrect(false);  // no word suggestions for numbers (setAutocorrect(true) turns them on)
    value_ = normalize(std::isnan(value) ? 0.0 : value);
    showValue();
}

// --- Value ------------------------------------------------------------------------------------

double NumberField::minimum() const { return integer_ ? std::clamp(min_, -kIntegerLimit, kIntegerLimit) : min_; }

double NumberField::maximum() const { return integer_ ? std::clamp(max_, -kIntegerLimit, kIntegerLimit) : max_; }

bool NumberField::rangeFinite() const { return std::isfinite(min_) && std::isfinite(max_); }

double NumberField::normalize(double v) const {
    if (std::isnan(v)) return value_;
    const double lo = minimum(), hi = maximum();
    if (v >= hi) {
        // At or past a bound, the bound itself (also off the step grid; for an integer field the
        // nearest integer inside).
        v = integer_ ? std::floor(hi) : hi;
    } else if (v <= lo) {
        v = integer_ ? std::ceil(lo) : lo;
    } else {
        if (integer_) v = std::round(v);
        if (step_ > 0) {
            const double base = std::isfinite(lo) ? lo : 0.0;
            const double snapped = base + std::round((v - base) / step_) * step_;
            if (std::isfinite(snapped)) v = integer_ ? std::round(snapped) : snapped;
        }
    }
    v = std::clamp(v, lo, hi);
    if (!std::isfinite(v)) v = v > 0 ? std::numeric_limits<double>::max() : std::numeric_limits<double>::lowest();
    if (v == 0) v = 0;  // no -0
    return v;
}

std::string NumberField::formatted() const {
    return mixed_ ? std::string{} : detail::showDecimal(value_, decimals(), shownPoint_);
}

void NumberField::takePoint(bool entry) {
    if (!entry) entryPoint_.clear();
    else if (shownPoint_ != "." && shownPoint_ != "," && regionOutdated() && text().contains(shownPoint_))
        entryPoint_ = shownPoint_;  // those two are read in every region
    shownPoint_ = detail::regionOf(*this).decimalSeparator;
}

std::string NumberField::internalTextForm() const { return entryPoint_.empty() ? shownPoint_ : entryPoint_; }

std::string NumberField::internalTextFormNow() const { return detail::regionOf(*this).decimalSeparator; }

void NumberField::internalSetTextForm(const std::string& form) {
    if (form == internalTextForm()) return;
    // As if the value had been shown with it: the text may be that value (an undo), which then is no
    // entry and is written with the region's separator again.
    shownPoint_ = form;
    shown_ = formatted();
    const bool read = form == "." || form == "," || !regionOutdated();
    entryPoint_ = read ? std::string() : form;
    if (regionOutdated()) requestAfterLayout();
}

void NumberField::showValue() {
    takePoint(false);
    shown_ = formatted();
    if (text() != shown_) TextField::setText(shown_);
    invalidatePaint();
}

void NumberField::updateShown() {
    const bool entry = detail::NumberText::entry(*this);
    takePoint(entry);
    shown_ = formatted();
    if (!entry && text() != shown_) TextField::setText(shown_);
    invalidatePaint();
}

bool NumberField::regionOutdated() const { return shownPoint_ != detail::regionOf(*this).decimalSeparator; }

void NumberField::followRegion() {
    // Another text would end a composition: handleEvent() and focusChanged() ask again.
    if (!regionOutdated() || composing()) return;
    const std::size_t from = anchor(), to = caret();
    const std::size_t point = shown_.find(shownPoint_), length = shownPoint_.size();
    const bool entry = detail::NumberText::entry(*this);
    updateShown();
    if (entry || point == std::string::npos) return;
    // The selection stays on its digits.
    const auto moved = [&](std::size_t at) { return at > point ? at - length + shownPoint_.size() : at; };
    TextField::setSelection(moved(from), moved(to));
}

void NumberField::stringsChanged() {
    TextField::stringsChanged();
    followRegion();
}

void NumberField::arrange(Rect r) {
    TextField::arrange(r);
    if (regionOutdated() && !composing()) requestAfterLayout();  // made before it was in a window
}

void NumberField::applyPlaceholder() {
    using Own = detail::OwnText;
    // The dash shows over the app's text too, which stays the app's.
    const bool app = Own::isAppSet(*this, Own::Placeholder);
    Own::reclaim(*this, Own::Placeholder);
    Own::placeholder(static_cast<TextField&>(*this), mixed_ ? std::string(kMixedPlaceholder) : placeholder_);
    if (app) Own::appSet(*this, Own::Placeholder);
}

NumberField& NumberField::setValue(double v) {
    if (std::isnan(v)) return *this;
    value_ = normalize(v);
    if (mixed_) {
        mixed_ = false;
        applyPlaceholder();
    }
    updateShown();
    return *this;
}

NumberField& NumberField::setRange(double min, double max) {
    if (std::isnan(min)) min = -std::numeric_limits<double>::infinity();
    if (std::isnan(max)) max = std::numeric_limits<double>::infinity();
    if (min > max) std::swap(min, max);
    min_ = min;
    max_ = max;
    value_ = normalize(value_);
    updateShown();
    refreshTextInput();  // the minimum picks the keyboard
    return *this;
}

TextInputOptions NumberField::textInputOptions() const {
    // TextField's hints (capitalisation, autocorrect, the return key and its action, password),
    // with the numeric kind while setInputKind has not chosen one.
    TextInputOptions o = TextField::textInputOptions();
    if (!password() && !inputKindSet()) o.kind = minimum() >= 0 ? TextInputKind::Number : TextInputKind::Text;
    return o;
}

NumberField& NumberField::setStep(double s) {
    step_ = std::isfinite(s) && s > 0 ? s : 0;
    value_ = normalize(value_);
    updateShown();
    return *this;
}

NumberField& NumberField::setInteger(bool on) {
    integer_ = on;
    value_ = normalize(value_);
    updateShown();
    return *this;
}

NumberField& NumberField::setDecimals(int n) {
    decimals_ = std::clamp(n, 0, 9);
    updateShown();
    return *this;
}

NumberField& NumberField::setDragSpeed(double s) {
    dragSpeed_ = std::isfinite(s) && s > 0 ? s : 0;
    return *this;
}

NumberField& NumberField::setPrefix(std::string p) {
    if (p == prefix_) return *this;
    prefix_ = std::move(p);
    invalidateLayout();
    invalidatePaint();
    return *this;
}

NumberField& NumberField::setSuffix(std::string s) {
    if (s == suffix_) return *this;
    suffix_ = std::move(s);
    invalidateLayout();
    invalidatePaint();
    notifyAccessibilityChanged();  // the description starts with it
    return *this;
}

NumberField& NumberField::setMixed(bool on) {
    if (on == mixed_) return *this;
    mixed_ = on;
    applyPlaceholder();
    updateShown();
    return *this;
}

NumberField& NumberField::setText(std::string text) {
    if (const std::optional<double> v = detail::evaluateExpression(text, detail::regionOf(*this).decimalSeparator))
        setValue(*v);
    return *this;
}

NumberField& NumberField::setPlaceholder(std::string text) {
    detail::OwnText::appSet(*this, detail::OwnText::Placeholder);
    placeholder_ = std::move(text);
    applyPlaceholder();
    return *this;
}

// --- Sessions ---------------------------------------------------------------------------------

bool NumberField::keySessionStranded() const { return keySession_ && !inSession_; }

void NumberField::runSession(double v, bool step) {
    // First, so that it goes last: a handler's removal waits for the whole session and for `leave`.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    if (keySessionStranded()) endKeySession(true);
    keyStart_ = value_;
    keySession_ = true;
    inSession_ = true;
    // A throwing handler leaves the session open (keySession_ stays true): the next Escape,
    // release, blur or session ends it, once.
    struct Leave {
        bool& emitting;
        ~Leave() { emitting = false; }
    } leave{inSession_};
    editBegun.emit();
    value_ = v;
    if (mixed_) {
        mixed_ = false;
        applyPlaceholder();
    }
    showValue();
    if (Context* c = context(); c && step) c->emitFeedback(UiFeedback::Step, this);
    valueChanged.emit(value_);
    keySession_ = false;
    editEnded.emit(true);
}

void NumberField::endKeySession(bool commit) {
    if (!keySessionStranded()) return;
    std::optional<Context::DispatchGuard> guard;  // a handler's removal waits for editEnded
    if (Context* c = context()) guard.emplace(*c);
    if (!commit && value_ != keyStart_) {
        value_ = keyStart_;
        showValue();
        valueChanged.emit(value_);  // a throw leaves it open: a retry only ends it
    }
    keySession_ = false;
    editEnded.emit(commit);
}

void NumberField::commitEntry() {
    if (!detail::NumberText::entry(*this)) return;
    if (readOnly()) {  // an entry typed before the field became read-only is dropped
        showValue();
        return;
    }
    const std::optional<double> r = detail::NumberText::evaluate(*this);
    if (!r) {
        showValue();  // reverts, with no signal but the refused commit's Error
        if (Context* c = context()) c->emitFeedback(UiFeedback::Error, this);
        return;
    }
    const double v = normalize(*r);
    if (v == value_ && !mixed_) {
        showValue();
        return;
    }
    const std::weak_ptr<int> token = alive_;
    runSession(v);
    if (!token.expired() && !removalPendingFor(*this)) emitCommitted();
}

void NumberField::stepBy(double delta) {
    const double v = normalize(value_ + delta);
    if (v == value_ && !mixed_) {
        showValue();
        return;
    }
    runSession(v, true);
}

void NumberField::beginScrub() {
    if (scrubbing_ || readOnly()) return;
    if (endOwed_ || keySessionStranded()) {  // an end that has not been sent yet
        const std::weak_ptr<int> token = alive_;
        if (!payOwedEnd()) return;
        if (keySessionStranded()) endKeySession(true);
        // Its handler may have hidden, disabled or removed the field, and nothing would end this scrub.
        if (token.expired() || removalPendingFor(*this)) return;
        if (!enabled() || readOnly() || scrubbing_ || !visibleInTree(*this)) return;
    }
    scrubStart_ = value_;
    scrubOffset_ = 0;
    double speed = 0;
    if (dragSpeed_ > 0) speed = dragSpeed_;
    else if (step_ > 0) speed = step_ * 0.25;
    else if (rangeFinite() && max_ > min_) speed = (maximum() - minimum()) / 400;
    if (!(std::isfinite(speed) && speed > 0)) speed = std::max(std::abs(scrubStart_), 1.0) * 0.01;
    scrubSpeed_ = speed;
    scrubbing_ = true;
    if (mixed_) {
        mixed_ = false;
        applyPlaceholder();
    }
    showValue();  // a typed entry is discarded
    editBegun.emit();
}

void NumberField::scrubBy(float dxLayout, Modifiers mods) {
    if (!scrubbing_ || readOnly() || !std::isfinite(dxLayout)) return;
    scrubOffset_ += static_cast<double>(dxLayout) * scrubSpeed_ * multiplier(mods);
    const double v = normalize(scrubStart_ + scrubOffset_);
    if (v == value_) return;
    value_ = v;
    showValue();
    // A stepped field's scrub lands on another step at each change (an unstepped one is
    // continuous: no Step).
    std::optional<Context::DispatchGuard> guard;  // scrubBy is public: a removal waits for valueChanged
    if (Context* c = context(); c && step_ > 0) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Step, this);
    }
    valueChanged.emit(value_);
}

void NumberField::endScrub(bool commit) {
    if (!scrubbing_) return;
    std::optional<Context::DispatchGuard> guard;  // a handler's removal waits for editEnded
    if (Context* c = context()) guard.emplace(*c);
    if (!commit && value_ != scrubStart_) {
        value_ = scrubStart_;
        showValue();
        valueChanged.emit(value_);  // a throw leaves the scrub open: a retry only ends it
    }
    scrubbing_ = false;
    editEnded.emit(commit);
}

bool NumberField::payOwedEnd() {
    if (!std::exchange(endOwed_, false)) return true;
    const std::weak_ptr<int> token = alive_;
    editEnded.emit(true);
    return !token.expired() && !removalPendingFor(*this);
}

void NumberField::deferEnd() {
    if (!scrubbing_) return;
    scrubbing_ = false;
    endOwed_ = true;
    requestAfterLayout();
}

void NumberField::afterLayout() {
    followRegion();
    if (std::exchange(endOwed_, false)) {
        // A throwing handler must not strand the commit a blur owes: ask again.
        try {
            editEnded.emit(true);
        } catch (...) {
            if (commitOwed_) requestAfterLayout();
            throw;
        }
        if (removalPendingFor(*this)) return;
    }
    TextField::afterLayout();  // last: a blur's commit is a session after that one
}

// --- Input ------------------------------------------------------------------------------------

bool NumberField::handleEvent(const Event& e) {
    // A host may send the event itself, and the handlers may remove this field.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const auto toTextField = [&] {
        const bool wasComposing = composing();
        const bool used = TextField::handleEvent(e);
        if (wasComposing && !composing() && regionOutdated()) requestAfterLayout();  // it kept the old text
        return used;
    };
    if (auto* p = std::get_if<PointerEvent>(&e)) {
        // A key session a throwing handler left open ends at the next release, committed.
        if (p->action == PointerAction::Up && keySessionStranded()) endKeySession(true);
        if (press_ && press_->type == p->type && press_->id == p->pointerId) return handlePress(*p);
        // The first pointer owns the press: another pointer's Down neither replaces it nor
        // reaches the text field.
        if (press_) return p->action == PointerAction::Down && p->type != PointerType::Touch;
        // The end of a scrub whose release was lost comes before this press. Its handler may have
        // hidden, disabled or removed the field: the press is gone then.
        if (endOwed_ && p->action == PointerAction::Down && p->button == 0) {
            if (!payOwedEnd()) return true;
            if (!holdsCapture(*p)) return p->type != PointerType::Touch;
        }
        // A scrub another driver opened (a DragLabel, a host) owns the gesture too.
        if (scrubbing_ && p->action == PointerAction::Down) return p->type != PointerType::Touch;
        // Read-only: no scrub, so the press is the text field's (focus, selection).
        if (p->action == PointerAction::Down && p->button == 0 && !hasFocus() && !readOnly()) {
            press_ = Press{p->type, p->pointerId, p->pos, p->pos.x, p->clicks};
            detail::HoldHook::continuousDrag(*this);  // held still then dragged, it scrubs
            return p->type != PointerType::Touch;  // a touch Down is never consumed
        }
        return toTextField();
    }
    if (auto* k = std::get_if<KeyEvent>(&e); k && k->down && hasFocus() && !composing()) {
        if (dismissTouchSelection(*k)) return true;  // also for a key handled here
        if (handleKey(*k)) return true;
    }
    return toTextField();
}

bool NumberField::handleKey(const KeyEvent& k) {
    switch (k.key) {
    case Key::Escape:
        if (keySessionStranded()) {  // a key session a throwing handler left open: cancel it
            endKeySession(false);
            return true;
        }
        if (text() == shown_) return false;  // bubbles (a dialog closes)
        showValue();
        return true;
    case Key::Up:
    case Key::Down:
    case Key::PageUp:
    case Key::PageDown: {
        if (readOnly()) return false;  // the text field's (or a parent's) key
        if (scrubbing_) return true;  // a DragLabel's (or a host's) scrub owns the value
        const double unit = step_ > 0 ? step_ : 1.0;
        const double sign = k.key == Key::Up || k.key == Key::PageUp ? 1.0 : -1.0;
        const double pages = k.key == Key::PageUp || k.key == Key::PageDown ? 10.0 : 1.0;
        stepBy(sign * unit * pages);
        return true;
    }
    default: return false;
    }
}

bool NumberField::handlePress(const PointerEvent& p) {
    const bool touch = p.type == PointerType::Touch;
    switch (p.action) {
    case PointerAction::Down: return !touch;  // another button of the same pointer
    case PointerAction::Move: {
        if (press_->cancelled) return !touch;
        if (!press_->scrubbing) {
            if (!startsScrub(press_->start, p.pos, touch)) return !touch;  // touch: let it pan
            press_->scrubbing = true;
            press_->lastX = p.pos.x;
            beginScrub();
            // editBegun's handlers may have hidden the field (the capture dropped).
            if (!press_ || !press_->scrubbing || !scrubbing_) return true;
            scrubBy(p.pos.x - press_->start.x, p.mods);
            return true;
        }
        const float dx = p.pos.x - press_->lastX;
        press_->lastX = p.pos.x;
        scrubBy(dx, p.mods);
        return true;
    }
    case PointerAction::Up: {
        const Press pr = *press_;
        press_.reset();
        if (pr.cancelled) return !touch;
        if (pr.scrubbing) {
            endScrub(true);
            return !touch;  // a touch Up bubbles, so a ScrollArea forgets the finger
        }
        if (holdsCapture(p) && visibleBounds().contains(p.pos)) {  // a click or a tap: typing
            focus();
            if (hasFocus()) {
                selectAll();
                if (!touch) pressSelectedAll(pr.start, pr.clicks);
            }
        }
        return !touch;
    }
    case PointerAction::Cancel: {
        const Press pr = *press_;
        press_.reset();
        if (pr.scrubbing && !pr.cancelled) endScrub(true);
        return false;
    }
    case PointerAction::Leave: return false;
    }
    return false;
}

bool NumberField::cancelPointerGesture() {
    if (!press_ || !press_->scrubbing || press_->cancelled) return false;
    press_->cancelled = true;
    endScrub(false);
    return true;
}

void NumberField::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (!press_ || press_->type != type || press_->id != pointerId) return;
    const bool owed = press_->scrubbing && !press_->cancelled;
    press_.reset();
    if (owed) deferEnd();  // no user code here: editEnded(true) follows in afterLayout()
}

void NumberField::focusChanged(bool gained) {
    TextField::focusChanged(gained);
    refreshCursor();
    if (!gained && keySessionStranded()) {  // no user code here: editEnded(true) in afterLayout()
        keySession_ = false;
        endOwed_ = true;
        requestAfterLayout();
    }
    if (!gained && text() != shown_) oweCommit();  // also an entry from TextField::setText
    if (!gained && regionOutdated()) requestAfterLayout();  // a composition kept the old text
}

PlatformBackend::Cursor NumberField::cursor() const {
    return hasFocus() || readOnly() ? PlatformBackend::Cursor::IBeam : PlatformBackend::Cursor::ResizeH;
}

// --- Layout and painting ----------------------------------------------------------------------

Size NumberField::measure(Size available) {
    Size s = TextField::measure(available);
    s.w -= TextField::kMinContentWidth - kNumberContentWidth;
    return s;
}

std::span<const std::string_view> NumberField::styleParts() const { return kParts; }

float NumberField::affixWidth(std::size_t part, const std::string& text) const {
    if (text.empty()) return 0;
    const Style& ps = partStyle(part);
    return ps.padding.left + detail::measureText(*this, ps, text, {}).w + ps.padding.right;
}

Insets NumberField::reservedInsets() const {
    return {affixWidth(kPrefixPart, prefix_), 0, affixWidth(kSuffixPart, suffix_), 0};
}

void NumberField::paintAffix(Painter& p, std::size_t part, const std::string& text) const {
    if (text.empty()) return;
    const Style& ps = partStyle(part);
    const Rect inner = bounds().inset(style().padding);
    const float room = affixWidth(part, text);
    const float w = room - ps.padding.left - ps.padding.right;
    const float from = part == kSuffixPart ? inner.x + inner.w - room : inner.x;
    const Rect box = detail::mirrorIf(detail::rtl(*this), bounds(), {from + ps.padding.left, inner.y, w, inner.h});
    if (!detail::drawsText(ps, ps.foreground) || w <= 0) return;
    // A field too narrow for it cuts it at its bounds. The tolerance is for rounding in an exact fit.
    const Rect b = bounds();
    const bool cut = box.x < b.x - 0.01f || box.x + box.w > b.x + b.w + 0.01f;
    if (cut) p.pushClip(b);
    detail::paintText(p, *this, ps, text, box, ps.foreground, {});
    if (cut) p.popClip();
}

void NumberField::paintContent(Painter& p) {
    if (!mixed_ && rangeFinite()) {
        const double lo = minimum(), hi = maximum();
        // Part "fill": its box is the content box, its span the value's fraction (square).
        const Style& fs = partStyle(kFillPart);
        const Rect box = contentBox();
        if (hi > lo && box.w > 0 && box.h > 0) {
            const double f = std::clamp((value_ - lo) / (hi - lo), 0.0, 1.0);
            const Rect span = detail::mirrorIf(detail::rtl(*this), box,
                                               {box.x, box.y, box.w * static_cast<float>(f), box.h});
            if (span.w > 0) {
                const auto slot = static_cast<detail::PartSlot>(kFillPart + 1);
                detail::PartEffects fx(p, *this, slot, box, fs);
                detail::paintSkinOrFill(p, *this, slot, box, fs, 0, span);
            }
        }
    }
    paintAffix(p, kPrefixPart, prefix_);
    paintAffix(p, kSuffixPart, suffix_);
    TextField::paintContent(p);
}

// --- DragLabel --------------------------------------------------------------------------------

DragLabel::DragLabel(std::string text, NumberField* target) : Label(std::move(text)) { setTarget(target); }

DragLabel::~DragLabel() = default;

DragLabel& DragLabel::setTarget(NumberField* target) {
    NumberField* old = this->target();
    if (target == old && target == target_) return *this;  // else a target deleted unheard goes
    const bool scrubbing = press_ && press_->scrubbing && !press_->cancelled;
    press_.reset();
    target_ = target;
    targetGone_ = target ? ScopedConnection(target->destroyed.connect([this] {
        // The target is going away: its scrub ends with no signal.
        target_ = nullptr;
        press_.reset();
        refreshCursor();
    }))
                         : ScopedConnection{};
    // The field is named after this label, unless the app linked it to another.
    if (old && old->labeledBy() == this) old->setLabeledBy(nullptr);
    if (target && !target->labeledBy()) target->setLabeledBy(this);
    refreshCursor();
    if (scrubbing && old) old->endScrub(true);
    return *this;
}

PlatformBackend::Cursor DragLabel::cursor() const {
    const NumberField* const t = target();
    return t && !t->readOnly() ? PlatformBackend::Cursor::ResizeH : PlatformBackend::Cursor::Arrow;
}

bool DragLabel::handleEvent(const Event& e) {
    auto* p = std::get_if<PointerEvent>(&e);
    if (!p) return Label::handleEvent(e);
    std::optional<Context::DispatchGuard> guard;  // as NumberField's: the target's handlers may remove this label
    if (Context* c = context()) guard.emplace(*c);
    const bool touch = p->type == PointerType::Touch;
    if (press_ && (press_->type != p->type || press_->id != p->pointerId))  // the first pointer owns it
        return p->action == PointerAction::Down && !touch;
    if (!press_) {
        if (p->action != PointerAction::Down || p->button != 0 || !target() || !target()->enabled()) return false;
        if (NumberField* const t = target(); t->endOwed_) {  // as the field's own press
            const bool there = t->payOwedEnd();
            if (removalPendingFor(*this) || !holdsCapture(*p)) return !touch;
            if (!there || target() != t || !t->enabled() || !visibleInTree(*t)) return !touch;
        }
        press_ = Press{p->type, p->pointerId, p->pos, p->pos.x};
        detail::HoldHook::continuousDrag(*this);  // held still then dragged, it scrubs
        return !touch;  // a touch Down is never consumed
    }
    switch (p->action) {
    case PointerAction::Down: return !touch;
    case PointerAction::Move: {
        if (press_->cancelled || !target()) return !touch;
        NumberField* t = target();
        if (!press_->scrubbing) {
            if (!startsScrub(press_->start, p->pos, touch)) return !touch;
            press_->scrubbing = true;
            press_->lastX = p->pos.x;
            t->beginScrub();
            // editBegun's handlers may have hidden this label or changed the target.
            if (!press_ || !press_->scrubbing || target() != t) return true;
            t->scrubBy(p->pos.x - press_->start.x, p->mods);
            return true;
        }
        const float dx = p->pos.x - press_->lastX;
        press_->lastX = p->pos.x;
        t->scrubBy(dx, p->mods);
        return true;
    }
    case PointerAction::Up: {
        const Press pr = *press_;
        press_.reset();
        if (pr.cancelled || !target()) return !touch;
        if (pr.scrubbing) {
            target()->endScrub(true);
            return !touch;
        }
        if (holdsCapture(*p) && visibleBounds().contains(p->pos)) {  // a click: type into the target
            NumberField* t = target();
            t->focus();
            if (t->hasFocus()) t->selectAll();
        }
        return !touch;
    }
    case PointerAction::Cancel: {
        const Press pr = *press_;
        press_.reset();
        if (pr.scrubbing && !pr.cancelled && target()) target()->endScrub(true);
        return false;
    }
    case PointerAction::Leave: return false;
    }
    return false;
}

bool DragLabel::cancelPointerGesture() {
    if (!press_ || !press_->scrubbing || press_->cancelled) return false;
    press_->cancelled = true;
    if (target()) target()->endScrub(false);
    return true;
}

void DragLabel::captureDropped(PointerType type, std::uint64_t pointerId) {
    if (!press_ || press_->type != type || press_->id != pointerId) return;
    const bool owed = press_->scrubbing && !press_->cancelled;
    press_.reset();
    if (owed && target()) target()->deferEnd();  // the target sends editEnded(true) from afterLayout()
}

// --- Accessibility ---------------------------------------------------------------------------

void NumberField::describeAccessibility(AccessInfo& out) const {
    TextField::describeAccessibility(out);
    out.role = AccessRole::SpinButton;
    // TextField's placeholder is the em dash while mixed: the name is this field's own.
    out.name = label();
    if (out.name.empty()) out.name = placeholder_;
    describeWith(out.description, tooltip());  // what Widget put there: no copy of it
    out.range = AccessRange{minimum(), maximum(), value_, step_};
    out.states.mixed = mixed_;
    if (enabled() && !readOnly()) {
        out.actions.add(AccessAction::Increment);
        out.actions.add(AccessAction::Decrement);
    }
}

void NumberField::describeWith(std::string& out, const std::string& theirs) const {
    out = suffix_;
    if (theirs != suffix_) detail::joinSpoken(out, theirs);
}

void NumberField::internalDescribeInvalid(std::string& out, const std::string& reason) const {
    describeWith(out, reason);
}

void NumberField::internalDescribeApp(std::string& out, const std::string& app) const { describeWith(out, app); }

bool NumberField::performAccessibilityAction(AccessAction action, const AccessArgs& args) {
    switch (action) {
    case AccessAction::Increment:
    case AccessAction::Decrement: {
        if (!enabled() || readOnly()) return false;
        if (scrubbing_) return true;  // as Up and Down: a scrub owns the value
        const double unit = step_ > 0 ? step_ : 1.0;
        stepBy(action == AccessAction::Increment ? unit : -unit);
        return true;
    }
    default: return TextField::performAccessibilityAction(action, args);
    }
}

}  // namespace wb
