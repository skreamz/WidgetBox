#include "widgetbox/widget.hpp"

#include <algorithm>
#include <optional>

#include "widgetbox/context.hpp"

namespace wb {

// Runs no user code: all teardown (and the destroyed signal) happens in teardown().
Widget::~Widget() {
    if (auto* c = context()) c->forget(*this);
}

void Widget::teardown(std::unique_ptr<Widget> self) noexcept {
    std::optional<Context::DispatchGuard> guard;
    if (auto* c = self->context()) guard.emplace(*c);
    self->dying_ = true;
    self->notifyUnavailable();  // clears focus (and blurred fires) while the widget is fully alive
    while (!self->children_.empty()) {
        auto child = std::move(self->children_.back());
        self->children_.pop_back();
        child->parent_ = nullptr;
        teardown(std::move(child));
    }
    self->destroyed.emit();
    self.reset();
}

Context* Widget::context() const { return window_ ? &window_->context() : nullptr; }

void Widget::attach(std::unique_ptr<Widget> child) {
    child->parent_ = this;
    child->setWindow(window_);
    children_.push_back(std::move(child));
    invalidateLayout();
}

void Widget::setWindow(Window* w) {
    window_ = w;
    for (auto& c : children_) c->setWindow(w);
}

void Widget::remove() {
    if (!parent_ || dying_) return;  // window roots (and detached widgets) cannot be removed
    if (auto* c = context(); c && c->dispatching()) {
        c->deferRemove(*this);
        return;
    }
    removeNow();
}

void Widget::removeNow() {
    Widget* p = parent_;
    if (!p) return;
    auto it = std::find_if(p->children_.begin(), p->children_.end(),
                           [this](const auto& u) { return u.get() == this; });
    if (it == p->children_.end()) return;
    auto self = std::move(*it);
    p->children_.erase(it);
    parent_ = nullptr;
    p->invalidateLayout();
    teardown(std::move(self));
}

void Widget::setVisible(bool v) {
    if (visible_ == v) return;
    visible_ = v;
    if (!v) notifyUnavailable();
    invalidateLayout();
}

void Widget::setEnabled(bool e) {
    if (enabled_ == e) return;
    enabled_ = e;
    if (!e) notifyUnavailable();
    invalidatePaint();
}

void Widget::notifyUnavailable() {
    if (window_) window_->onSubtreeUnavailable(*this);
}

void Widget::setStateFlag(std::uint8_t flag, bool on) {
    auto next = static_cast<std::uint8_t>(on ? state_ | flag : state_ & ~flag);
    if (next == state_) return;
    state_ = next;
    invalidatePaint();
}

bool Widget::enabled() const {
    for (const Widget* w = this; w; w = w->parent_)
        if (!w->enabled_) return false;
    return true;
}

std::uint8_t Widget::state() const {
    return enabled() ? static_cast<std::uint8_t>(state_ & ~Disabled)
                     : static_cast<std::uint8_t>(state_ | Disabled);
}

void Widget::setTheme(std::shared_ptr<const Theme> t) {
    theme_ = std::move(t);
    snapStyleTree(*this);
    invalidateLayout();
}

void Widget::setTag(std::string t) {
    if (t == tag_) return;
    tag_ = std::move(t);
    snapStyle();
    invalidateLayout();
}

const Theme& Widget::theme() const {
    for (const Widget* w = this; w; w = w->parent_)
        if (w->theme_) return *w->theme_;
    if (auto* c = context()) return c->theme();
    static const std::shared_ptr<const Theme> fallback = themes::dark();
    return *fallback;
}

const Style& Widget::style() const {
    if (!style_.resolved) snapStyle();
    return style_.current;
}

void Widget::snapStyle() const {
    style_.resolvedState = state();
    style_.current = style_.from = style_.to = theme().resolve(typeName(), tag_, style_.resolvedState);
    style_.elapsed = 0;
    style_.animating = false;
    style_.resolved = true;
}

void Widget::snapStyleTree(const Widget& w) {
    w.snapStyle();
    for (auto& c : w.children_) snapStyleTree(*c);
}

namespace {
float smoothstep(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}
}  // namespace

bool Widget::updateStyle(float dt) {
    StyleState& s = style_;
    if (!s.resolved) {
        snapStyle();
        return false;
    }
    if (std::uint8_t now = state(); now != s.resolvedState) {
        s.resolvedState = now;
        s.from = s.current;
        s.to = theme().resolve(typeName(), tag_, now);
        s.elapsed = 0;
        s.animating = true;
        if (Context* c = context()) c->requestRedraw();
    }
    if (!s.animating) return false;
    Insets oldPad = s.current.padding;
    float oldFont = s.current.fontSize;
    float duration = s.to.transitionSeconds;
    s.elapsed += dt;
    // A non-positive or NaN duration snaps.
    bool done = !(duration > 0.f) || s.elapsed >= duration;
    s.current = done ? s.to : lerp(s.from, s.to, smoothstep(s.elapsed / duration));
    s.animating = !done;
    const Insets& np = s.current.padding;
    if (np.left != oldPad.left || np.top != oldPad.top || np.right != oldPad.right ||
        np.bottom != oldPad.bottom || s.current.fontSize != oldFont) invalidateLayout();
    if (Context* c = context()) c->requestRedraw();  // current changed, including the final frame
    return s.animating;
}

bool Widget::updateStyleTree(Widget& w, float dt) {
    bool animating = w.updateStyle(dt);
    for (auto& c : w.children_) animating |= updateStyleTree(*c, dt);
    return animating;
}

void Widget::invalidateLayout() {
    if (window_) window_->layoutDirty_ = true;
    if (auto* c = context()) c->requestRedraw();
}

void Widget::invalidatePaint() {
    if (auto* c = context()) c->requestRedraw();
}

}  // namespace wb
