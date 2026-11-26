// The Context's list of held touch controls (internal; touch_controls.cpp).
#pragma once

namespace wb {
class Context;
class Widget;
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
};

}  // namespace wb::detail
