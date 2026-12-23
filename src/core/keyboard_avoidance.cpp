// Keyboard avoidance: the on-screen keyboard's rectangle and the lift (context.hpp, Window).
#include <algorithm>
#include <cmath>
#include <optional>

#include "widgetbox/context.hpp"
#include "widgetbox/scroll_area.hpp"

namespace wb {

namespace {
bool finite(Rect r) { return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.w) && std::isfinite(r.h); }

bool within(const Widget* x, const Widget& root) {
    for (; x; x = x->parent())
        if (x == &root) return true;
    return false;
}

// The focused widget itself or its nearest ancestor that is a ScrollArea able to scroll
// vertically now (its content taller than its viewport, as of the last layout).
ScrollArea* scrollerFor(Widget& w) {
    for (Widget* x = &w; x; x = x->parent()) {
        auto* s = dynamic_cast<ScrollArea*>(x);
        if (s && s->scrollsVertically() && s->contentSize().h > s->viewportSize().h) return s;
    }
    return nullptr;
}
}  // namespace

Rect Window::rootRect() const {
    const Rect c = contentRect();
    return {c.x, c.y - keyboardLift_, c.w, c.h};
}

void Window::setKeyboardRect(std::optional<Rect> platformLogical) {
    // Hidden: empty, no height or width, or a broken value.
    if (platformLogical && (!finite(*platformLogical) || platformLogical->empty())) platformLogical.reset();
    if (platformLogical == keyboardRect_) return;
    keyboardRect_ = platformLogical;
    ctx_->requestRedraw();
    Context::DispatchGuard guard(*ctx_);
    keyboardChanged.emit();
}

std::optional<Rect> Window::keyboardLayoutRect() const {
    if (!keyboardRect_) return std::nullopt;
    const float us = ctx_->userScale();
    const Rect& k = *keyboardRect_;
    return Rect{k.x / us, k.y / us, k.w / us, k.h / us};
}

void Window::setKeyboardAvoidance(bool on) {
    if (on == keyboardAvoidance_) return;
    keyboardAvoidance_ = on;
    ctx_->requestRedraw();
}

bool Window::setKeyboardLift(float lift) {
    if (lift == keyboardLift_) return false;
    keyboardLift_ = lift;
    layoutDirty_ = true;
    hoverDirty_ = true;
    ctx_->requestRedraw();
    return true;
}

bool Window::releaseKeyboardAvoidance() {
    avoidKey_.reset();
    bool layout = setKeyboardLift(0);
    for (const AvoidedScroll& s : avoidedScrolls_) {
        // An area that became unavailable was erased (forgetAvoidanceIn); one scrolled since by
        // anything else keeps its offset.
        ScrollArea& a = *s.area;
        if (a.window() != this || ctx_->removalPending(a) || a.scrollOffset() != s.set) continue;
        a.requestOffset(s.prior);  // keeps the area's pending reveals
        layout = true;
    }
    avoidedScrolls_.clear();
    return layout;
}

void Window::forgetAvoidanceIn(const Widget& w) noexcept {
    std::erase_if(avoidedScrolls_, [&](const AvoidedScroll& s) { return within(s.area, w); });
    if (avoidKey_ && within(avoidKey_->target, w)) avoidKey_.reset();
}

bool Window::avoidKeyboard() {
    const std::optional<Rect> kb = keyboardAvoidance_ ? keyboardLayoutRect() : std::nullopt;
    Widget* target = textInputActive_ ? focused_ : nullptr;
    if (target && (target->dying_ || ctx_->removalPending(*target))) target = nullptr;
    const std::optional<TextInputArea> a = kb && target ? target->textInputArea() : std::nullopt;
    if (!a || !finite(a->rect)) return releaseKeyboardAvoidance();

    // Run only when something it depends on changed. A scroll moves the area with the widget,
    // so the key keeps the area relative to the widget: the user may scroll the field away.
    const Rect b = target->bounds();
    const AvoidKey key{*kb, target, {a->rect.x - b.x, a->rect.y - b.y, a->rect.w, a->rect.h}, a->cursorX,
                       contentRect(), layoutEpoch_};
    if (avoidKey_ && *avoidKey_ == key) return false;
    avoidKey_ = key;

    // The area in window layout units, as it would be with no lift.
    Rect area = target->mapRectToWindow(a->rect);
    area.y += keyboardLift_;
    const float kbTop = kb->y;
    if (area.y + area.h + kKeyboardMargin <= kbTop) return setKeyboardLift(0);

    bool layout = false;
    if (ScrollArea* s = scrollerFor(*target)) {
        // How much of the viewport (without the lift) the keyboard covers; the area, grown down
        // by that and the margin, is revealed in the current (lifted) frame.
        const Rect v = s->bounds();
        const float covered = std::clamp(v.y + keyboardLift_ + v.h - kbTop, 0.f, v.h);
        const Vec2 before = s->scrollOffset();
        s->reveal({area.x, area.y - keyboardLift_, area.w, area.h + covered + kKeyboardMargin});
        const Vec2 after = s->scrollOffset();
        if (after != before) {
            auto it = std::find_if(avoidedScrolls_.begin(), avoidedScrolls_.end(),
                                   [&](const AvoidedScroll& e) { return e.area == s; });
            if (it == avoidedScrolls_.end()) avoidedScrolls_.push_back({s, before, after});
            else it->set = after;
            // The content moved with the offset (at once, or at the layout pass below).
            area.y -= after.y - before.y;
            layout = true;
        }
    }
    float lift = std::clamp(area.y + area.h + kKeyboardMargin - kbTop, 0.f, kb->h);
    if (lift < 0.01f) lift = 0;  // rounding left by a reveal that brought the area all the way up
    if (setKeyboardLift(lift)) layout = true;
    return layout;
}

}  // namespace wb
