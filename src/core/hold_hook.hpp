#pragma once
// The continuous-drag opt-out of the touch hold (internal, not installed; Layer 4b ruling F-I1).
// A built-in control that drags continuously from a touch Down (a Slider, a Splitter handle, a
// colour area, a touch control, a NumberField or DragLabel scrub press) marks the Down from its
// handleEvent: the window then arms no touch hold for that Down, so a finger held still and then
// dragged keeps dragging instead of opening an ancestor's context menu. Click-type targets do not
// mark, so a hold on them still opens the menu. There is no public opt-out yet.

namespace wb {
class Widget;
}

namespace wb::detail {

struct HoldHook {
    // From w's handleEvent at a Down that w takes as a continuous drag: records w as w's
    // window's mark for the Down being dispatched (whatever the pointer type; no user code).
    // The window clears the mark before each routed Down's dispatch and after it; at a touch
    // button-0 Down it arms no touch hold when the mark is the Down's target or one of its
    // ancestors. At a mouse or pen Down the mark is set but has no effect (no hold arms for
    // them); a mark set outside a Down's dispatch is cleared by the next Down before it is read.
    static void continuousDrag(Widget& w);
    // Whether w's window is asking contextMenuFor on behalf of a touch hold (arming it, at its
    // deadline, or at an at-Up hold's Up) rather than for a context click, a key or the edit
    // bar. A TextEdit that cannot take focus passes its own edit menu on then (ruling F-I2).
    static bool touchHoldAsks(const Widget& w);
};

}  // namespace wb::detail
