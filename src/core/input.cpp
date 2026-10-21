// Input routing: the context's event queue, hit-testing, hover, pointer capture and bubbling.
#include <algorithm>
#include <cstddef>
#include <iterator>
#include <type_traits>

#include "widgetbox/context.hpp"

namespace wb {

namespace {

// Disabled widgets are hit (they block what is underneath) but are never targets.
Widget* enabledOrNull(Widget* w) { return w && w->enabled() ? w : nullptr; }

bool within(const Widget* x, const Widget& root) {
    for (; x; x = x->parent()) if (x == &root) return true;
    return false;
}

}  // namespace

void Context::queueEvent(WindowId window, Event e) { eventQueue_.emplace_back(window, std::move(e)); }

void Context::routeEvents() {
    std::vector<std::pair<WindowId, Event>> events;
    events.swap(eventQueue_);
    std::size_t i = 0;
    try {
        for (; i < events.size(); ++i) {
            auto it = std::find_if(windowPtrs_.begin(), windowPtrs_.end(),
                                   [&](Window* w) { return w->id() == events[i].first; });
            if (it == windowPtrs_.end()) continue;
            // Removals and window destruction requested by handlers apply after each event,
            // so the next event never sees a widget that is waiting to be removed.
            DispatchGuard guard(*this);
            (*it)->routeEvent(events[i].second);
        }
    } catch (...) {
        eventQueue_.insert(eventQueue_.begin(),
                           std::make_move_iterator(events.begin() + static_cast<std::ptrdiff_t>(i) + 1),
                           std::make_move_iterator(events.end()));
        throw;
    }
}

void Window::routeEvent(const Event& e) {
    std::visit([this](const auto& ev) {
        using T = std::decay_t<decltype(ev)>;
        if constexpr (std::is_same_v<T, PointerEvent>) {
            routePointer(ev);
        } else if constexpr (std::is_same_v<T, ScrollEvent>) {
            if (Widget* t = enabledOrNull(hitTest(ev.pos))) dispatch(t, ev);
        }
        // Key, text and gamepad events have no target until focus exists (Task 9).
    }, e);
}

Widget* Window::hitTest(Vec2 p) const { return hitTest(*rootPtr_, p); }

// The topmost widget containing p: children last-to-first, then the widget itself.
Widget* Window::hitTest(Widget& w, Vec2 p) {
    if (!w.visible_) return nullptr;  // nothing under a hidden widget is hit
    if (w.clipsChildren() && !w.bounds_.contains(p)) return nullptr;
    for (auto it = w.children_.rbegin(); it != w.children_.rend(); ++it)
        if (Widget* hit = hitTest(**it, p)) return hit;
    return w.hitTestVisible_ && w.bounds_.contains(p) ? &w : nullptr;
}

void Window::dispatch(Widget* target, const Event& e) {
    for (Widget* w = target; w; w = w->parent_) {
        if (!w->enabled()) return;  // a handler may have disabled the rest of the chain
        if (w->handleEvent(e)) return;
    }
}

std::vector<Window::PointerCapture>::iterator Window::findCapture(std::uint64_t pointerId) {
    return std::find_if(captures_.begin(), captures_.end(),
                        [&](const PointerCapture& c) { return c.pointerId == pointerId; });
}

void Window::setHover(Widget* w, std::uint64_t pointerId) {
    hoverPointer_ = pointerId;
    if (hover_ == w) return;
    if (hover_) hover_->setStateFlag(Hovered, false);
    hover_ = w;
    if (hover_) hover_->setStateFlag(Hovered, true);
}

void Window::refreshPressed(Widget& w) {
    bool pressed = std::any_of(captures_.begin(), captures_.end(),
                               [&](const PointerCapture& c) { return c.widget == &w; });
    w.setStateFlag(Pressed, pressed);
}

void Window::onSubtreeUnavailable(Widget& w) {
    if (within(hover_, w)) setHover(nullptr, hoverPointer_);
    for (auto& c : captures_) {
        if (!within(c.widget, w)) continue;
        Widget* lost = std::exchange(c.widget, nullptr);  // drop: ignored until the next Down
        refreshPressed(*lost);
    }
    // Task 9: clear focus here as well.
}

void Window::routePointer(const PointerEvent& e) {
    const bool touch = e.type == PointerType::Touch;
    const std::uint64_t id = e.pointerId;
    auto cap = findCapture(id);

    switch (e.action) {
    case PointerAction::Down: {
        if (cap != captures_.end()) {  // a Down without the previous Up: release, no click
            Widget* old = cap->widget;
            captures_.erase(cap);
            if (old) refreshPressed(*old);
        }
        Widget* target = enabledOrNull(hitTest(e.pos));
        if (target || !touch) setHover(target, id);
        if (!target) return;
        captures_.push_back({id, target});
        refreshPressed(*target);
        dispatch(target, e);
        return;
    }
    case PointerAction::Move: {
        if (cap != captures_.end()) {
            Widget* c = cap->widget;
            if (!c) return;
            // While captured, hover only applies to the capturer.
            setHover(c->bounds().contains(e.pos) ? c : nullptr, id);
            dispatch(c, e);
            return;
        }
        Widget* target = enabledOrNull(hitTest(e.pos));
        if (!touch) setHover(target, id);
        if (target) dispatch(target, e);
        return;
    }
    case PointerAction::Up:
    case PointerAction::Cancel: {
        if (cap == captures_.end()) {
            if (e.action == PointerAction::Cancel) return;
            Widget* target = enabledOrNull(hitTest(e.pos));
            if (!touch) setHover(target, id);
            if (target) dispatch(target, e);
            return;
        }
        Widget* c = cap->widget;
        if (!c) {  // dropped: the release is ignored too
            captures_.erase(cap);
            return;
        }
        dispatch(c, e);
        // Handlers cannot add or erase captures, but hiding or disabling may have dropped this one.
        cap = findCapture(id);
        bool stillCaptured = cap->widget == c;
        captures_.erase(cap);
        if (stillCaptured) {
            refreshPressed(*c);
            if (e.action == PointerAction::Up && c->bounds().contains(e.pos) &&
                !ctx_->removalPending(*c))
                c->activate();
        }
        if (touch) {
            if (hoverPointer_ == id) setHover(nullptr, id);
        } else {
            setHover(enabledOrNull(hitTest(e.pos)), id);
        }
        return;
    }
    case PointerAction::Leave:
        setHover(nullptr, id);
        return;
    }
}

}  // namespace wb
