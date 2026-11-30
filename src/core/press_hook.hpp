#pragma once
// Press observers (internal, not installed): told of every pointer Down a window routes, before
// it is dispatched, so that an overlay (a text widget's touch selection) can hide on a press
// anywhere. The list lives on the Context and keeps its capacity: registering costs an
// allocation at most once, a Down none while no observer is registered, and no hit test while
// none wants presses.
#include "widgetbox/context.hpp"
#include "widgetbox/event.hpp"

namespace wb::detail {

class PressObserver {
public:
    // Whether pointerPressed would act now (something shown). Cheap, no user code; the window
    // hit-tests a Down for the observers only when one wants it.
    virtual bool wantsPresses() const = 0;
    // A pointer Down in `window`, before its dispatch and before any light dismiss, with the
    // widget under it (null: none). It must run no user code and must not register or remove
    // observers.
    virtual void pointerPressed(Window& window, const PointerEvent& e, Widget* target) = 0;

protected:
    ~PressObserver() = default;
};

struct PressHook {
    // Appends o unless it is listed. May allocate (past the capacity).
    static void add(Context& c, PressObserver& o);
    static void remove(Context& c, PressObserver& o);
};

}  // namespace wb::detail
