#pragma once
// Scroll-motion observers (internal, not installed): told when a ScrollArea starts moving under
// a touch (a pan) and when it comes to rest again (the pan ended, and the fling or the spring
// after it), so that an overlay (a text widget's edit bar) can hide while the content moves and
// come back after; and after each layout pass that scrolled it, so that an overlay placed over
// content inside it (the selection handles) follows. The list lives on the Context and keeps its
// capacity: registering costs an allocation at most once, and a ScrollArea tells it only on
// those events (no timer, no allocation, a loop over nothing while no observer is registered).
#include <cstdint>

#include "widgetbox/event.hpp"

namespace wb {
class Context;
class ScrollArea;
class Widget;
}  // namespace wb

namespace wb::detail {

class ScrollMotionObserver {
public:
    // `area` started moving (a touch pan began) or came to rest (`moving` false: the pan, and
    // any fling or spring after it, ended). It must run no user code and must not register or
    // remove observers.
    virtual void scrollMotionChanged(ScrollArea& area, bool moving) = 0;
    // From area's afterLayout when its offset changed, before its scrolled signal. The same
    // rules.
    virtual void scrollMoved(ScrollArea& area) = 0;

protected:
    ~ScrollMotionObserver() = default;
};

struct ScrollMotionHook {
    // Appends o unless it is listed. May allocate (past the capacity).
    static void add(Context& c, ScrollMotionObserver& o);
    static void remove(Context& c, ScrollMotionObserver& o);
    // Whether area moves now: a touch pan holding its finger, or a fling or spring running.
    static bool moving(const ScrollArea& area);
    // Whether area's touch pan is driven by this pointer.
    static bool panningWith(const ScrollArea& area, PointerType type, std::uint64_t id);
    // A finger that came down on a disabled widget inside area (Window::armTouchScroll), e in window
    // units: area tracks it as it does a touch Down that bubbles there, and no override of its
    // handleEvent sees the Down. No user code.
    static void trackTouch(ScrollArea& area, const PointerEvent& e);
    // Whether this Move of a tracked finger starts area's pan. No user code.
    static bool panWouldStart(const ScrollArea& area, const PointerEvent& e);
    // Whether a part over area's content keeps a finger on `inside` from scrolling it and those around it.
    static bool keepsFingerFrom(const ScrollArea& area, const Widget& inside);
    // Tells every observer (ScrollArea::noteMotion, ScrollArea::afterLayout).
    static void notify(Context& c, ScrollArea& area, bool moving);
    static void notifyScrolled(Context& c, ScrollArea& area);
};

}  // namespace wb::detail
