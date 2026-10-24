#pragma once
// Internal: the window's toast stack (toast.cpp), for Dialog and the input router (not installed).
#include "widgetbox/widget.hpp"

namespace wb {
class Window;
}

namespace wb::detail {

// Whether w is a toast stack (the overlay child notify() creates). A modal leaves it in its
// region for pointer input only, so toasts stay clickable above an open dialog.
bool isToastStack(const Widget& w);

// Raises w's toast stack, when it has one, above the other overlay children. notify() calls it,
// and Dialog::open after raising itself. Runs no user code.
void raiseToasts(Window& w);

// After `gone` (in w) was hidden, disabled or is being removed: pauses the timer of each toast
// inside it that no longer shows. Runs no user code.
void toastsUnavailable(Window& w, const Widget& gone);

}  // namespace wb::detail
