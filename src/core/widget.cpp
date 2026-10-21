#include "widgetbox/widget.hpp"

#include <algorithm>

#include "widgetbox/context.hpp"

namespace wb {

Widget::~Widget() {
    if (auto* c = context()) c->forget(*this);
    // Children first; each emits its own destroyed. Their parent_ is not touched.
    children_.clear();
    destroyed.emit();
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
    if (!parent_) return;  // window roots (and detached widgets) cannot be removed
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
    p->invalidateLayout();
    self.reset();  // destroys this subtree
}

void Widget::setVisible(bool v) {
    if (visible_ == v) return;
    visible_ = v;
    invalidateLayout();
}

void Widget::setEnabled(bool e) {
    if (enabled_ == e) return;
    enabled_ = e;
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

void Widget::invalidateLayout() {
    if (auto* c = context()) c->requestRedraw();
}

void Widget::invalidatePaint() {
    if (auto* c = context()) c->requestRedraw();
}

}  // namespace wb
