// The Android side's immutable picture of one window's accessibility tree (Layer 4e). The host
// thread builds one per window at each accessibility flush and publishes it; the Java UI thread
// (AccessibilityNodeProvider, Task 9) reads the latest published one under a mutex and never
// touches the Context. Pure: compiled and tested on every platform.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <widgetbox/accessibility.hpp>

#include "access_map.hpp"
#include "access_source.hpp"

namespace wb::native::detail {

// One node of a snapshot.
//   - id: its virtual id (AccessIdMap); parent: its parent's, -1 (HOST_VIEW_ID) for the root.
//   - node: the tree's id of it, which an action is posted with (Shared::postAccessAction).
//   - info: its description, with info.range made float-safe (floatSafeRange). info's selection
//     offsets stay UTF-8 bytes into info.value; selectionStart16 / selectionEnd16 are the same
//     offsets in UTF-16 units (utf16Offset), -1 when none. The anchor may follow the caret.
//   - rectPx: {left, top, right, bottom} in the window's pixels: the node rect times the scale
//     buildSnapshot is given, each edge rounded (a non-finite edge gives 0, and each edge is
//     clamped to int).
//   - children: their virtual ids, in reading order.
struct AccessSnapshotNode {
    int id = 0, parent = kAndroidHostViewId;
    AccessNodeId node;
    AccessInfo info;
    std::array<int, 4> rectPx{};
    std::vector<int> children;
    int selectionStart16 = -1, selectionEnd16 = -1;
};

// One window's nodes in preorder (nodes[0] is the root, a parent precedes its children and a later
// sibling's subtree follows an earlier one's). focus: the virtual id of the window's focused node,
// -1 when it has none.
struct AccessSnapshot {
    std::vector<AccessSnapshotNode> nodes;
    int focus = -1;
    // The node with virtual id `id`, or null.
    const AccessSnapshotNode* find(int id) const;
    // The virtual id of the innermost (and topmost) node whose pixel rect holds the point (left and
    // top inclusive, right and bottom exclusive), -1 when the root's does not.
    int hitTest(int xPx, int yPx) const;
    // {virtual id, index into nodes}, sorted by id (find).
    std::vector<std::pair<int, std::uint32_t>> index;
};

// Builds window w's snapshot from the tree (host thread, during AccessibilityBridge::
// accessibilityEvents). `dpiScale` is the window's pixels per window unit (its dpiScale() times
// the Context's userScale()). `ids` is the window's id map: every node in the snapshot gets its
// id, and the ids of nodes no longer in the window are forgotten. A window with no root gives an
// empty snapshot (and forgets every id).
std::shared_ptr<const AccessSnapshot> buildSnapshot(AccessTree& tree, WindowId w, float dpiScale,
                                                    AccessIdMap& ids);

// {left, top, right, bottom} pixels of a rect in window units at `scale` pixels per unit.
std::array<int, 4> pixelRect(Rect r, float scale);

// An event of the Android flush, with its node resolved to a virtual id.
//   - id: the node's virtual id; -1 (HOST_VIEW_ID) for the window itself, which is what a
//     TreeChanged of node {} (the window's root went), a FocusChanged to none, and an
//     Announcement or ScreenChanged without a node in the snapshot give.
//   - text: the Announcement's text (copied); live its politeness.
struct AndroidAccessEvent {
    AccessEvent::Kind kind = AccessEvent::Kind::TreeChanged;
    WindowId window{};
    int id = kAndroidHostViewId;
    std::string text;
    AccessLive live = AccessLive::Off;
};

// An action a screen reader asked of a snapshot node, ready for Shared::postAccessAction.
struct AccessRequest {
    AccessNodeId node;
    AccessAction action = AccessAction::Activate;
    AccessArgs args;
};

// The request of an AccessibilityNodeProvider.performAction (Android's UI thread) for the node
// with virtual id `virtualId` in `snap`: nullopt when the snapshot has no such node, the ACTION_*
// value `action` has no AccessAction, or the node does not list the one it resolves to against its
// own actions (fromAndroidAction(action, has): SCROLL_FORWARD is Increment on a slider). The
// arguments: SET_TEXT's `text`; SET_SELECTION's start `arg0` and end `arg1`, UTF-16 offsets into
// the snapshot's value, converted to UTF-8 bytes (utf8Offset; a negative one stays -1).
std::optional<AccessRequest> androidActionRequest(const AccessSnapshot& snap, int virtualId, int action, int arg0,
                                                  int arg1, std::string_view text);

// The Android AccessOut: at each flush it rebuilds the snapshot of every window with a root (when
// the flush has an event other than an Announcement), publishes them, drops those of windows that
// lost their root, then queues the events with their virtual ids and calls the notify hook.
//
// Task 9 (android.cpp) fills the seam: it sets the notify hook (host thread) to hand
// takeEvents() to Java (WidgetBoxNative.a11yEvents), and its JNI natives read snapshot(window)
// on the UI thread. Events are queued only while a notify hook is set, so nothing piles up
// without a reader.
class AndroidAccessOut final : public AccessOut {
public:
    // `notify`: the hook setNotify sets (android.cpp's makeAndroidAccessOut passes the one that
    // hands the events to Java, so it is in place before the first flush).
    explicit AndroidAccessOut(std::function<void()> notify = {}) : notify_(std::move(notify)) {}
    void accessibilityEvents(Context& ctx, AccessTree& tree, std::span<const AccessEvent> events) override;
    void detach(WindowId window) override;

    // Any thread: the latest published snapshot of the window (null: none). The snapshot is
    // immutable; the shared_ptr keeps it alive after a newer one is published.
    std::shared_ptr<const AccessSnapshot> snapshot(WindowId window) const;
    // Any thread: the events queued since the last call, oldest first.
    std::vector<AndroidAccessEvent> takeEvents();
    // Host thread: called at the end of a flush that queued events, on the host thread, with no
    // lock held. Null: no calls, and no events are queued.
    void setNotify(std::function<void()> notify);

private:
    // Host thread only.
    std::map<WindowId, AccessIdMap> ids_;
    std::function<void()> notify_;
    // Under mutex_.
    mutable std::mutex mutex_;
    std::map<WindowId, std::shared_ptr<const AccessSnapshot>> published_;
    std::vector<AndroidAccessEvent> events_;
};

}  // namespace wb::native::detail
