#include "widgetbox/widgets.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <variant>
#include <vector>

#include "mirror.hpp"
#include "own_text.hpp"
#include "skin_paint.hpp"
#include "widget_text.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
#include "layout_detail.hpp"

namespace wb {

namespace {
constexpr float kIndicator = 16;  // the indicator's width and height
constexpr Size kIndicatorSize{kIndicator, kIndicator};
constexpr float kGap = 8;         // between the indicator and the text
constexpr float kDot = 6;         // a checked Radio's dot diameter

constexpr float kDashW = 8, kDashH = 2;  // an indeterminate Checkbox's dash

constexpr std::array<std::string_view, 1> kParts{"indicator"};
constexpr std::array<std::string_view, 2> kCheckboxParts{"indicator", "mixed"};

// A Switch: its track, and the thumb inset in it.
constexpr float kTrackW = 36, kTrackH = 20, kThumb = 16, kThumbInset = 2;
constexpr Size kTrackSize{kTrackW, kTrackH};
constexpr std::array<std::string_view, 2> kSwitchParts{"track", "thumb"};

// Whether a part's shadow draws.
bool showsShadow(const Style& s) {
    return s.shadow && s.shadow->color.a > 0 && std::isfinite(s.shadow->blur) &&
           std::isfinite(s.shadow->offset.x) && std::isfinite(s.shadow->offset.y);
}

// One of a Switch's parts: the backdrop and layer, the shadow, the skin or fill, the border.
void paintSwitchPart(Painter& p, const Widget& w, detail::PartSlot slot, Rect box, const Style& s) {
    detail::PartEffects fx(p, w, slot, box, s);
    if (showsShadow(s)) p.shadow(box, s.radius, s.shadow->blur, s.shadow->offset, s.shadow->color);
    detail::paintSkinOrFill(p, w, slot, box, s, s.radius);
    if (s.border.a > 0 && s.borderWidth > 0) p.strokeRoundedRect(box, s.radius, s.borderWidth, s.border);
}

// A sibling radio that arrows may move to and that keeps the group's Tab stop: enabled and
// visible (siblings share their ancestors, so the own flag decides).
bool usableRadio(const Radio& r) { return r.visible() && r.enabled(); }
}  // namespace

namespace detail {

std::span<const std::string_view> Toggle::styleParts() const { return kParts; }

void Toggle::setTextImpl(std::string t) {
    OwnText::appSet(*this, OwnText::Text);
    text_ = std::move(t);
    invalidateLayout();
    invalidatePaint();
}

void Toggle::setWrapImpl(bool on) {
    if (on == wrap_) return;
    wrap_ = on;
    invalidateLayout();
    invalidatePaint();
}

// As a wrapping Label's, with its style's line height.
TextOptions Toggle::wrapOptions(float width) const {
    TextOptions opts;
    opts.maxWidth = std::max(0.f, width);
    opts.wrap = true;
    return multiLineOptions(style(), opts);
}

Size Toggle::measureWith(Size box, Size available) const {
    const Insets pad = style().padding;
    const float beside = box.w + kGap + pad.left + pad.right;
    const Size t = detail::measureText(*this, text_, wrap_ ? wrapOptions(available.w - beside) : TextOptions{});
    return {box.w + kGap + t.w + pad.left + pad.right, std::max(box.h, t.h) + pad.top + pad.bottom};
}

Size Toggle::measure(Size available) { return measureWith(kIndicatorSize, available); }

std::optional<Toggle::TextPlace> Toggle::severalLines(Size box) const {
    if (!wrap_) return std::nullopt;
    const Rect content = bounds().inset(style().padding);
    const float height = detail::measureText(*this, text_, wrapOptions(content.w - box.w - kGap)).h;
    // Every line of a plain text is as tall as the next.
    const float line = detail::measureText(*this, " ", wrapOptions(std::numeric_limits<float>::infinity())).h;
    if (!(height > line * 1.5f)) return std::nullopt;
    return TextPlace{.top = std::max(0.f, (content.h - height) * 0.5f), .height = height, .line = line};
}

Rect Toggle::boxRect(Size box) const {
    const Rect content = bounds().inset(style().padding);
    float top = (content.h - box.h) * 0.5f;
    if (const auto t = severalLines(box)) top = std::max(0.f, t->top + (t->line - box.h) * 0.5f);
    return mirrorIf(rtl(*this), bounds(), {content.x, content.y + top, box.w, box.h});
}

void Toggle::paintTextBeside(Painter& p, Size box) {
    const Rect content = bounds().inset(style().padding);
    const float x = content.x + box.w + kGap;
    const float width = std::max(0.f, content.x + content.w - x);
    const Rect room = mirrorIf(rtl(*this), bounds(), {x, content.y, width, content.h});
    TextOptions opts;
    if (wrap_) {
        opts = wrapOptions(width);
    } else {
        opts.maxWidth = width;
        opts.elide = true;
    }
    const auto lines = severalLines(box);
    if (!lines) {
        paintText(p, *this, text_, room, style().foreground, opts);
        return;
    }
    // paintText would centre a text taller than the room, which shows its start instead and cuts its end.
    const Rect lineBox{room.x, room.y + lines->top, room.w, lines->height};
    const bool cut = lines->top + lines->height > content.h + 1e-3f;
    if (cut) p.pushClip(room);
    paintText(p, *this, text_, lineBox, style().foreground, opts, Align::Start, room);
    if (cut) p.popClip();
}

void Toggle::paintContent(Painter& p) {
    const std::size_t index = indicatorPart();
    const Style& part = partStyle(index);
    const Rect box = boxRect(kIndicatorSize);  // mirrored, and the mark in it keeps its shape
    {
        // The box, then its mark (the tick, dash or dot) over the whole indicator box.
        const auto slot = static_cast<PartSlot>(index + 1);
        PartEffects fx(p, *this, slot, box, part);
        paintSkinOrFill(p, *this, slot, box, part, part.radius);
        if (part.border.a > 0 && part.borderWidth > 0)
            p.strokeRoundedRect(box, part.radius, part.borderWidth, part.border);
        // The mark shows while checked (or in the other parts): a transition into or out of
        // the checked state fades it in or out, never through a look neither end shows.
        const bool always = index != 0;
        const MarkShown shown{.from = always || SkinClocks::transitionFrom(*this).has(WidgetState::Checked),
                              .to = always || checked()};
        paintMark(p, *this, slot, box, part, shown, [&] { paintIndicator(p, box, part); });
    }
    paintTextBeside(p, kIndicatorSize);
}

}  // namespace detail

Checkbox::Checkbox(std::string text, bool checked) : Toggle(std::move(text)) { setCheckedState(checked); }

std::span<const std::string_view> Checkbox::styleParts() const { return kCheckboxParts; }

Checkbox& Checkbox::setIndeterminate(bool on) {
    if (on == indeterminate_) return *this;
    indeterminate_ = on;
    invalidatePaint();
    return *this;
}

// An indeterminate box always checks (the mixed value becomes true).
void Checkbox::activate() {
    const bool next = indeterminate_ || !checked();
    indeterminate_ = false;
    setCheckedState(next);
    invalidatePaint();
    std::optional<Context::DispatchGuard> guard;  // a handler's removal waits for `toggled`
    if (Context* c = context()) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Toggle, this);  // before user code
    }
    toggled.emit(next);
}

void Checkbox::paintIndicator(Painter& p, Rect box, const Style& part) {
    if (indeterminate_) {
        p.fillRect({box.x + (box.w - kDashW) * 0.5f, box.y + (box.h - kDashH) * 0.5f, kDashW, kDashH}, part.foreground);
        return;
    }
    const Vec2 pts[] = {{box.x + 4, box.y + 8.5f}, {box.x + 7, box.y + 11.5f}, {box.x + 12, box.y + 5}};
    p.strokePolyline(pts, 2, part.foreground);
}

Radio::Radio(std::string text, bool checked) : Toggle(std::move(text)) { setCheckedState(checked); }

std::vector<Radio*> Radio::checkedSiblings() const {
    std::vector<Radio*> out;
    if (!parent()) return out;
    for (const auto& c : parent()->children())
        if (auto* r = dynamic_cast<Radio*>(c.get()); r && r != this && r->checked()) out.push_back(r);
    return out;
}

Radio& Radio::setChecked(bool on) {
    if (on)
        for (Radio* other : checkedSiblings()) other->setCheckedState(false);
    setCheckedState(on);
    return *this;
}

void Radio::activate() {
    if (checked()) return;
    // Handlers may remove radios: the removals wait for this scope, so the pointers stay valid.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const std::vector<Radio*> others = checkedSiblings();
    for (Radio* other : others) other->setCheckedState(false);
    setCheckedState(true);
    if (Context* c = context()) c->emitFeedback(UiFeedback::Toggle, this);  // once, for this one
    // A handler may check a radio again (unchecking this one): each signal reports the state
    // as it still is when its turn comes.
    for (Radio* other : others)
        if (!other->checked()) other->toggled.emit(false);
    if (checked()) toggled.emit(true);
}

Radio* Radio::stepSibling(int step) const {
    if (!parent()) return nullptr;
    std::vector<Radio*> group;
    std::size_t self = 0;
    for (const auto& c : parent()->children()) {
        auto* r = dynamic_cast<Radio*>(c.get());
        if (!r) continue;
        if (r == this) self = group.size();
        else if (!usableRadio(*r) || removalPendingFor(*r)) continue;
        group.push_back(r);
    }
    const std::size_t n = group.size();
    if (n < 2) return nullptr;
    return group[step > 0 ? (self + 1) % n : (self + n - 1) % n];
}

bool Radio::handleEvent(const Event& e) {
    auto* k = std::get_if<KeyEvent>(&e);
    if (!k || !k->down || k->mods.ctrl || k->mods.alt || k->mods.super || k->mods.shift) return false;
    int step = 0;
    // The parent placed the radios: in a right-to-left row the one before this stands at its right.
    switch (detail::sided(k->key, parent() && detail::rtl(*parent()))) {
    case Key::Left: case Key::Up: step = -1; break;
    case Key::Right: case Key::Down: step = 1; break;
    default: return false;
    }
    Radio* next = stepSibling(step);
    if (!next) return false;
    // Focus handlers may remove radios: the removals wait for this scope.
    std::optional<Context::DispatchGuard> guard;
    if (Context* c = context()) guard.emplace(*c);
    const bool moved = !next->hasFocus();
    next->focus();
    // Used only when focus landed there (a focus handler may have moved it on).
    if (!next->hasFocus()) return false;
    // A keyboard move (FocusMove), then the check's Toggle (next stays alive under the guard).
    if (Context* c = context(); c && moved) c->emitFeedback(UiFeedback::FocusMove, next);
    if (removalPendingFor(*next) || !next->hasFocus()) return true;
    detail::scrollIntoViewInstant(*next);
    if (!removalPendingFor(*next) && next->enabled()) next->activate();
    return true;
}

// Tab enters a group at its checked radio only.
bool Radio::skipsTab() const {
    if (checked() || !parent()) return false;
    for (const auto& c : parent()->children())
        if (auto* r = dynamic_cast<Radio*>(c.get()); r && r != this && r->checked() && usableRadio(*r))
            return true;
    return false;
}

void Radio::paintIndicator(Painter& p, Rect box, const Style& part) {
    const float o = (kIndicator - kDot) * 0.5f;
    p.fillRoundedRect({box.x + o, box.y + o, kDot, kDot}, kDot * 0.5f, part.foreground);
}

// Activate is Widget's: activate(), as Space and a click run it.
void detail::Toggle::describeAccessibility(AccessInfo& out) const {
    Widget::describeAccessibility(out);
    if (out.name.empty()) out.name = text_;
    // The library's tooltip for a cut text says nothing more to a screen reader.
    if (out.description == text_ && !OwnText::isAppSet(*this, OwnText::Tooltip)) out.description.clear();
    out.states.checkable = true;
}

Switch::Switch(std::string text) : Toggle(std::move(text)) {}

std::span<const std::string_view> Switch::styleParts() const { return kSwitchParts; }

Size Switch::measure(Size available) { return measureWith(kTrackSize, available); }

Rect Switch::trackRect() const { return boxRect(kTrackSize); }

float Switch::slideProgress() const {
    if (!sliding_) return 1.f;
    const Context* ctx = context();
    if (!ctx || ctx->reducedMotion()) return 1.f;
    const Style& thumb = partStyle(1);
    const float duration = thumb.transitionSeconds;
    if (!(duration > 0.f)) return 1.f;
    const double t = (beginTime() - slideStart_) / static_cast<double>(duration);
    if (!(t < 1.0)) return 1.f;
    return std::clamp(thumb.transitionEase(static_cast<float>(std::max(t, 0.0))), 0.f, 1.f);
}

float Switch::thumbAt() const {
    const float target = checked() ? 1.f : 0.f;
    return slideFrom_ + (target - slideFrom_) * slideProgress();
}

void Switch::flip(bool on) {
    if (on == checked()) return;
    // From wherever the thumb is now: a flip mid-slide reverses from there.
    slideFrom_ = thumbAt();
    Context* ctx = context();
    sliding_ = ctx != nullptr;
    if (ctx) slideStart_ = beginTime();
    if (!ctx || drawn()) {
        setCheckedState(on);
        invalidatePaint();
    } else {
        setStateFlagUndrawn(WidgetState::Checked, on);
    }
    if (sliding_) startTicking();
}

bool Switch::ticksWhenHidden() const { return hasTickHandler(); }

bool Switch::tick(float dt) {
    const bool handler = Widget::tick(dt);
    if (slideProgress() >= 1.f) sliding_ = false;
    return handler || sliding_;
}

Rect Switch::thumbRect() const {
    const Rect track = trackRect();
    const float travel = kTrackW - 2 * kThumbInset - kThumb;
    return detail::mirrorIf(detail::rtl(*this), track,
                            {track.x + kThumbInset + travel * thumbAt(), track.y + kThumbInset, kThumb, kThumb});
}

Rect Switch::inkBounds() const {
    Rect r = Widget::inkBounds();
    const Style& s = partStyle(1);
    if (!showsShadow(s)) return r;
    // The thumb's shadow at either end of its travel: the offset span grown by 1.5 * blur.
    const Rect track = trackRect();
    const float g = 1.5f * std::max(s.shadow->blur, 0.f);
    const Rect t{track.x + kThumbInset + s.shadow->offset.x, track.y + kThumbInset + s.shadow->offset.y,
                 kTrackW - 2 * kThumbInset, kThumb};
    const float x0 = std::min(r.x, t.x - g), y0 = std::min(r.y, t.y - g);
    const float x1 = std::max(r.x + r.w, t.x + t.w + g), y1 = std::max(r.y + r.h, t.y + t.h + g);
    return {x0, y0, x1 - x0, y1 - y0};
}

void Switch::activate() {
    const bool next = !checked();
    flip(next);
    std::optional<Context::DispatchGuard> guard;  // a handler's removal waits for `toggled`
    if (Context* c = context()) {
        guard.emplace(*c);
        c->emitFeedback(UiFeedback::Toggle, this);  // before user code
    }
    toggled.emit(next);
}

void Switch::paintIndicator(Painter& p, Rect box, const Style& part) {
    paintSwitchPart(p, *this, 2, box, part);
}

void Switch::paintContent(Painter& p) {
    const Style& track = partStyle(0);
    paintSwitchPart(p, *this, 1, trackRect(), track);
    paintIndicator(p, thumbRect(), partStyle(1));
    paintTextBeside(p, kTrackSize);
}

void Checkbox::describeAccessibility(AccessInfo& out) const {
    Toggle::describeAccessibility(out);
    // Mixed is neither checked nor unchecked (checked() is kept underneath).
    out.states.mixed = indeterminate_;
    if (indeterminate_) out.states.checked = false;
}

}  // namespace wb
