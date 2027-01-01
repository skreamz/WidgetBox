#pragma once
/// @file
/// Drag and drop: the data a drag carries, the events and hooks of its targets, and the options
/// of its source. The session itself is Context state (Context::dragActive, cancelDrag); widgets
/// take part through Widget::setDragSource, Widget::setDropHandler, the protected
/// Widget::startDrag and the protected drop hooks (Widget::dragOver, dragLeave, drop).
///
/// The session, one per Context at a time:
/// - Starting. A mouse or pen press (button 0) on a widget with a drag source, or inside one
///   (the nearest such ancestor-or-self is the source), that moves more than kDragThreshold
///   while the press's capture stays inside the source, calls the source's prepare(data,
///   options); true starts the drag. A press whose Down a widget strictly between the press
///   target and the source consumed (a Slider, a TextField inside a draggable card) never
///   starts one: that widget keeps its gesture. One press is remembered per Context: a second
///   pointer's press on a source replaces the first one's. Touch needs a long press: at the
///   first Move past kLongPressSlop from the Down, a finger held kLongPressSeconds
///   (Context::time() since the Down; no timer) drags, while a quicker one is left alone, so a
///   ScrollArea pans it. A widget may instead call startDrag from its handleEvent. Either way
///   the capturer of the pointer gets PointerAction::Cancel (never a click; not the widget that
///   called startDrag itself), the session owns the pointer until the drag ends, the hover is
///   cleared and tooltips hide.
///   After a drag only the window under the pointer hovers, also where windows overlap.
/// - Tooltips. No hover or focus tooltip opens in any window while a drag of any kind runs, and its
///   start hides those that show; Window::showTooltip still works and its tooltip stays. After the
///   drag the widget under the mouse or pen shows its tooltip after the usual delay, without a move,
///   or the focused widget does (Window::setTooltipOnFocus). With both, it is the focused widget's
///   when a key, a gamepad or the app ended the drag, and the mouse's when its press or release did.
/// - Targets. Every Move of the pointer hit-tests its window and asks the hit widget, then each
///   ancestor, dragOver(event) until one answers an action the source allows: that widget is
///   the target (disabled widgets and widgets awaiting removal are skipped). When the target
///   changes, the previous one gets dragLeave().
/// - Actions. The source allows a set of DropAction bits (DragOptions::allowed). The proposal is
///   Move; Copy while Ctrl is held, Link with Ctrl+Shift when Link is allowed. With
///   Context::appleModifiers() the macOS keys: Option (alt) for Copy, Option+Cmd for Link (Cmd
///   alone proposes Move). A proposal the source does not allow falls back to
///   Move, then Copy, then Link. A key event whose modifiers differ from the last ones seen
///   (modifier keys arrive as key events with their mods) asks the target again at the last
///   position.
/// - Ending. The release asks the targets again at its position, then calls the target's
///   drop(event, action); `finished` runs with that action when drop returns true, and with Ignore
///   when the drop is refused, released over no target, or cancelled (Escape or Back key-down or
///   gamepad B in any window, a pointer Cancel, Context::cancelDrag, the window closing); its
///   DragResult also names the window the drag ended over and the desktop point. A cancel gives the
///   target dragLeave(); a drop does not. `finished` runs only while the source lives, after the
///   session has ended (so dragActive() is false there). A destroyed target is forgotten (no leave);
///   a destroyed source reads as null in DragEvent::source.
/// - Feedback. A DragPreview (an overlay child, typeName "DragPreview", never hit-test visible)
///   shows the options' icon and label 12 right of and 16 below the pointer (12 left of it when the
///   source is laid out right to left), tagged "refused" while nothing accepts. With neither a
///   label nor an icon there is no preview (only the cursor). A mouse or pen drag shows
///   Cursor::Arrow over a target and Cursor::NotAllowed elsewhere; at the end the hovered widget's
///   cursor returns. Outside every window (window positions known for the window reporting the
///   pointer, the point outside its area and outside every other window: PlatformBackend::windowAt)
///   on a platform with multiple windows, PlatformCapabilities::previewWindows and moveWindows, the
///   preview leaves the overlay for a WindowKind::Preview window of DragOptions::previewSize
///   (layout units, times Context::userScale; default: the overlay preview's measured size), whose
///   top-left is the pointer's desktop point plus 12 right and 16 down in that window's desktop
///   units (right to left its top-right, 12 left), moved with PlatformBackend::moveWindow on each
///   Move (its answer is not read: a false one does not hide the window). Its DragPreview fills the
///   window and is tagged "window" (never "refused": outside every window nothing accepts).
///   Re-entering a window destroys it and the overlay preview returns; so does the drag's end (also
///   through ~Context, which makes no platform call). A Preview window that fails to be created (a
///   throwing createWindow) means no OS preview for the rest of that drag (a throwing
///   capabilities() or moveWindow reads as unsupported); one left on a platform without these
///   capabilities by Context::setPlatform is destroyed. Sticky and OS drags never show one.
/// - Auto-scroll. While the pointer rests within ScrollArea::kAutoScrollMargin of the edge of a
///   ScrollArea under it, a 1/60 s Context timer scrolls the innermost one that can still move
///   (ScrollArea::autoScroll), then asks the targets again.
///
/// - Between windows. When the platform reports window positions (PlatformBackend::windowOrigin,
///   windowScale and windowAt), a pointer over another window of the same Context hit-tests that
///   window: a window-local position p maps to the desktop point origin + p * scale (the window's
///   own scale, times Context::userScale) and back with the other window's, the targets there are
///   asked with its local positions, the preview moves into its overlay and the drop runs there. The
///   window the drag started in keeps the pointer's capture: with
///   PlatformCapabilities::pointerCapture a mouse or pen drag also calls
///   PlatformBackend::setPointerCapture(origin, true) when it starts and (origin, false) when it
///   ends (only after a true answer; a throw reads as false), so it keeps its pointer outside the
///   window where the host turned the platform's own capture off. The cursor is per Context (one
///   mouse): a live mouse or pen capture in any window owns it, and hover in another window
///   does not set it. Without positions (Wayland, embedded
///   hosts) a drag stays in its window; an Up or Cancel of its pointer that another window reports
///   (a platform that does not capture the pointer) cancels it. Closing the window the drag started
///   in cancels it; closing only the window under the pointer forgets its target (no leave: it dies
///   with the window) and the drag goes on from its own window.
/// - Sticky drags (Context::startStickyDrag; the dock's pick mode where window positions are
///   unknown). The drag starts with no pointer held, no capture and no Cancel sent to anyone;
///   until the first Move there is no target and no preview. Mouse and pen Moves in any window
///   of the Context are its positions in that window (local: no desktop space is needed, the
///   pointer is inside it), except those of a pointer whose press a window still holds (that
///   press finishes as usual). The next button-0 Down of a mouse or pen, or a touch Down (a
///   tap), drops where it is, and that Down and its Up are consumed in whichever window reports
///   them, never reaching a widget; another button's Down cancels (also consumed with its Up),
///   as do Escape, Back, gamepad B, a mouse or pen Cancel, Context::cancelDrag, the source's
///   destruction (from a Context timer, so by the end of the next update(); the target gets
///   dragLeave and `finished` does not run, as the source is gone) and its window's destruction.
///   Closing only the window it is over forgets the target there (no leave) and the drag waits
///   for its next Move. Core sees no app focus change: the app losing focus (the user switched
///   to another app, so the click never comes) is the platform's to report by cancelling.
///   wb::sdl3::Platform::processEvent does so on SDL_EVENT_WINDOW_FOCUS_LOST, after the events
///   already queued; other hosts call Context::cancelDrag on focus loss while dragSticky(). A
///   Leave of the window it is over clears the target, the preview and its auto-scroll until
///   the next Move. A press while the source is gone (before its cancel runs) cancels instead
///   of dropping. While it runs hover is suppressed and the cursor follows the
///   rule above (Arrow over a target, NotAllowed elsewhere), given back at its end (also after
///   a touch tap). Only the dropping button's release is swallowed: another mouse button
///   pressed meanwhile is the widgets'. It never shows an OS preview window.
/// - From the OS. OsDropEvents (event.hpp) run the same session with no source and no pointer
///   capture: Begin starts it (DragEvent::fromOs true, source null, allowed and proposed Copy, the
///   data empty: the OS names the files only at the drop), each Move asks the targets (a target
///   that wants files accepts fromOs while the data is empty), File (DragData::addFile) and Text
///   (kTextFormat; several are joined one per line) fill the data, and Complete asks the target
///   again at the last position with the filled data (so a text-only target can refuse files),
///   then drops. A Complete with nothing dropped (the drag left the window) cancels. Until the
///   first Move, File and Text events give the position. The OS shows the drag: there is no
///   preview and the cursor is not set; Escape does not cancel it (cancelDrag does, and the rest
///   of that OS drag is then ignored). OS events of another window than the OS drag's are
///   ignored, except a Begin, which replaces it; OS events during an in-app drag are ignored.
///
/// User code (prepare, the hooks, finished) runs inside the event's dispatch scope, so removals
/// it requests are deferred. Every hook may call Context::cancelDrag (a no-op once the drag is
/// ending, inside drop).
#include <any>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/command.hpp"
#include "widgetbox/event.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/item_model.hpp"

namespace wb {

/// @addtogroup input
/// @{

class Widget;
class Window;

/// A set of drop actions is a std::uint8_t of these bits. Ignore (0) is "no action".
enum class DropAction : std::uint8_t { Ignore = 0, Copy = 1, Move = 2, Link = 4 };

constexpr std::uint8_t operator|(DropAction a, DropAction b) {
    return static_cast<std::uint8_t>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}
constexpr std::uint8_t operator|(std::uint8_t a, DropAction b) {
    return static_cast<std::uint8_t>(a | static_cast<std::uint8_t>(b));
}
/// Whether the set holds the action (never for Ignore).
constexpr bool allowsAction(std::uint8_t set, DropAction a) {
    return a != DropAction::Ignore && (set & static_cast<std::uint8_t>(a)) != 0;
}

/// The text format, and the format addFile marks.
inline constexpr std::string_view kTextFormat = "text/plain", kFilesFormat = "files";

/// What a drag carries, by format: texts, in-app values (std::any, so T must be copyable) and
/// file paths. Setting a format again replaces its text or value. formats() lists every format
/// that holds something, in the order first set.
class DragData {
public:
    DragData& setText(std::string format, std::string text);
    std::optional<std::string_view> text(std::string_view format) const;
    template <class T>
    DragData& setValue(std::string format, T value) {
        entry(std::move(format)).value = std::any(std::move(value));
        return *this;
    }
    /// Null when the format holds no value or a value of another type.
    template <class T>
    const T* value(std::string_view format) const {
        const Entry* e = find(format);
        return e ? std::any_cast<T>(&e->value) : nullptr;
    }
    /// Appends a path and marks kFilesFormat.
    DragData& addFile(std::string path);
    std::span<const std::string> files() const { return files_; }
    bool has(std::string_view format) const { return find(format) != nullptr; }
    std::vector<std::string> formats() const;

private:
    struct Entry {
        std::string format;
        std::optional<std::string> text;
        std::any value;
    };
    Entry& entry(std::string format);
    const Entry* find(std::string_view format) const;
    std::vector<Entry> entries_;
    std::vector<std::string> files_;
};

/// What a target is asked and given. pos is in the target's own frame (layout units, relative to
/// its window unless a render transform maps it: Widget::mapFromWindow);
/// data lives for the session (keep no reference past the hook); source is null when it was
/// destroyed (or for an OS drop, where fromOs is true). proposed is the action the modifiers ask
/// for, within `allowed`.
struct DragEvent {
    Vec2 pos;
    const DragData& data;
    Widget* source;
    std::uint8_t allowed;
    DropAction proposed;
    PointerType pointerType;
    Modifiers mods;
    bool fromOs = false;
};

/// How a drag ended, for its source's finished: the action the drop took (Ignore when cancelled,
/// refused or released over nothing); the window the drag ended over (the release, or the last
/// position for a cancel), null when that was outside every window of the Context; that point in
/// the platform's global desktop space (PlatformBackend::windowOrigin) when the platform reports
/// window positions; whether it was cancelled (Escape, Back, gamepad B, a pointer Cancel,
/// Context::cancelDrag, the window closing; a release reported by another window without window
/// positions) rather than released; and the end point, always set: in `window`'s layout units
/// when `window` is set, otherwise in the units of the window the drag started in (possibly
/// outside its area). So a source tells "released over nothing" from "cancelled", and where.
struct DragResult {
    DropAction action = DropAction::Ignore;
    Window* window = nullptr;
    std::optional<Vec2> desktopPos{};
    bool cancelled = false;
    Vec2 pos{};
};

/// Filled by a drag source's prepare (or given to startDrag).
struct DragOptions {
    std::uint8_t allowed = DropAction::Copy | DropAction::Move;
    std::string label{};
    std::optional<Icon> icon{};
    std::function<void(const DragResult&)> finished{};
    /// The size, in layout units, of the preview window shown outside every window ("Feedback"):
    /// empty for the overlay preview's measured size. A dock drag sets the panel's floating size.
    std::optional<Size> previewSize{};
};

/// A widget's drop hooks without subclassing (Widget::setDropHandler): over answers the action it
/// accepts (Ignore: not this widget; an empty over accepts nothing), leave follows when the
/// pointer moves to another target or the drag is cancelled, drop returns whether it took the
/// data.
struct DropHandler {
    std::function<DropAction(const DragEvent&)> over{};
    std::function<void()> leave{};
    std::function<bool(const DragEvent&, DropAction)> drop{};
};

/// The format an item view's drag carries its rows in (a DraggedItems value).
inline constexpr std::string_view kItemsFormat = "widgetbox/items";

/// The rows an item view drags (ItemView::setDragEnabled): the source view, as an identity only
/// (never dereferenced: compare it with a view's address; the view may be gone by the time a
/// target reads it, which DragEvent::source tells), and the dragged keys in view order. While
/// the drag runs the source view keeps the keys on the same data as its model changes (a
/// removed item's key leaves, also one removed while hidden in a tree whose model answers
/// TreeModel::hasItem, at the next update; a reset cancels the drag): ItemView, "Source". The keys
/// can therefore become empty (every dragged item removed); hosts must handle an empty list. The
/// drag's kTextFormat texts are a snapshot from the drag's start and are not updated.
struct DraggedItems {
    const Widget* view;
    std::vector<ItemKey> keys;
};

/// Where a drop lands in an item view (ItemView::setDropEnabled). Between: before the row at
/// `index` (index == the row count: at the end); for a list, grid or table `index` is a view
/// index (a sorted table's host maps it with ItemView::keyOfIndex), for a tree it is a child
/// index under `parent`. OnItem: onto `item` (its row at `index` for a list, grid or table; for
/// a tree, `parent` and `index` place `item` among its siblings).
struct DropPosition {
    enum class Kind { Between, OnItem };
    Kind kind = Kind::Between;
    ItemKey parent = kRootItem;
    std::size_t index = 0;
    ItemKey item = kRootItem;
};

/// The press travel (layout units) that starts a mouse or pen drag; a touch drag's long press:
/// held this long within this slop.
inline constexpr float kDragThreshold = 4;
inline constexpr double kLongPressSeconds = 0.5;
inline constexpr float kLongPressSlop = 8;

/// @}

}  // namespace wb
