// The Context's list of held touch controls (internal; touch_controls.cpp).
#pragma once

#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {
class Context;
class Widget;
class Window;
}

namespace wb::detail {

// A touch control while it is held down or owes a release: listed by the Context, which polls
// it each update and releases it on a switch of the input family away from Touch.
class TouchHeld {
public:
    // The update's poll against Context::time(): moved, held, repeated, an owed release. User
    // code. It may delist the control.
    virtual void touchPoll(double now) = 0;
    // Releases the control at once (signals, virtual pad events). User code. It must delist it.
    virtual void touchRelease() = 0;

protected:
    ~TouchHeld() = default;
};

// The Context's side of the list (a friend of Context). None runs user code.
struct TouchHook {
    // Appends h unless it is listed. May allocate (the first press past the capacity).
    static void add(Context& c, TouchHeld& h);
    static void remove(Context& c, TouchHeld& h);
    // Whether the Context is being destroyed (nothing is queued then).
    static bool tearingDown(const Context& c);
    // Whether w dies with its window or Context (destroyWindow, ~Context) rather than by a
    // removal inside a live window: its release is then dropped, not paid.
    static bool dyingSilently(const Widget& w);
    // A Transfer slide (TouchButton): the topmost widget at a window point (Window::hitTest, so
    // the modal region and hit slop apply), and the hand-over of e's live capture to `to`
    // (Window::moveCapture, e in window units; the old capturer's Cancel is user code).
    static Widget* hitTest(const Window& w, Vec2 windowPoint, PointerType type);
    static bool moveCapture(Window& w, Widget& to, const PointerEvent& windowEvent);
    static bool removalPending(const Context& c, const Widget& w);
};

}  // namespace wb::detail
