#pragma once
// Text drag and drop, shared by TextField and TextEdit (not installed). The widgets keep their
// own positions (byte offsets, TextPosition) and edits; this holds the press that may become a
// drag, the drag the widget is the source of, and the rules both follow (drag_drop.hpp has the
// session's).
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/drag_drop.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"

namespace wb {
class Widget;
}

namespace wb::detail {

// The state a text widget keeps for drag and drop.
struct TextDragState {
    // A mouse or pen press inside the selection that becomes a drag once it travels past
    // kDragThreshold; its release without that places the caret at the press.
    bool armed = false;
    PointerType type = PointerType::Mouse;
    std::uint64_t id = 0;
    Vec2 pos{};
    // The drag this widget is the source of, from its start to its `finished`; droppedOnSelf:
    // its drop landed in this widget, which already did the move itself.
    bool active = false, droppedOnSelf = false;
    // The text's revision when the drag started: a source deletes its moved text only while
    // nothing else changed it.
    std::uint64_t revision = 0;
    // The last dragOver made the widget the target through its DropHandler (the app's), which
    // then also gets the leave and the drop.
    bool handlerTarget = false;

    // Whether p may arm a press: a mouse or pen primary single press, no Shift or Alt.
    static bool canArm(const PointerEvent& p);
    void arm(const PointerEvent& p);
    bool armedBy(const PointerEvent& p) const { return armed && p.type == type && p.pointerId == id; }
    // Whether p (of the armed pointer) has travelled past kDragThreshold from the press.
    bool passed(const PointerEvent& p) const;
};

// Fills a drag of `text` for a text widget to start (Widget::startDrag, from its handleEvent at
// the armed pointer's event): kTextFormat, Copy and Move allowed (Copy only when copyOnly),
// labelled with the start of the text, and marks the state active (the caller clears it when
// startDrag refuses). When the drag ends with Move and the drop did not land in the widget
// itself, movedOut runs (the source deletes its selection).
void prepareTextDrag(DragData& data, DragOptions& options, std::string text, bool copyOnly, TextDragState& state,
                     std::function<void()> movedOut);

// The text a drag offers (kTextFormat), or nullopt.
std::optional<std::string_view> dragText(const DragEvent& e);

// What an enabled, editable text widget `self` answers to e: Ignore without text (an OS drag
// is accepted while its data is still empty: it names the text only at the drop); its own drag
// takes the proposed action (Move, or Copy with Ctrl, Option under Apple keys; Link reads as
// Copy); another's is a Copy, or a Move when the source allows only that.
DropAction textDropAction(const DragEvent& e, const Widget& self);

// The preview label: the text's first line, cut at 32 code points with an ellipsis.
std::string textDragLabel(std::string_view text);

// Whether a drop at `at` of a widget's own selection [lo, hi] lands on it (or at its edges): such
// a drop does nothing.
template <class P>
bool dropOnSelection(const P& at, const P& lo, const P& hi) {
    return !(at < lo) && !(hi < at);
}

}  // namespace wb::detail
