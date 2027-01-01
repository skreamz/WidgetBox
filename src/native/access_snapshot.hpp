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
#include <widgetbox/strings.hpp>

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
//   - partsChange: the node's AccessNode::partsChange, which goes with an action on it.
//   - labeledBy: the virtual id of the label that names it (info.labeledBy), -1 when it has none, or
//     the label is not in this snapshot (hidden, or in another window) or is its root.
//   - titleLeftOut: a dialog whose title is no node of this snapshot (buildSnapshot).
struct AccessSnapshotNode {
    int id = 0, parent = kAndroidHostViewId;
    AccessNodeId node;
    AccessInfo info;
    std::array<int, 4> rectPx{};
    std::vector<int> children;
    int selectionStart16 = -1, selectionEnd16 = -1;
    std::uint64_t partsChange = 0;
    int labeledBy = -1;
    bool titleLeftOut = false;
};

// The library's texts in English, one table for the process.
const std::shared_ptr<const Strings>& englishTable();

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
    // The texts its nodes were described with, for what the bridge itself says (action and role
    // names). Never null, and never changed, so any thread can read them; another thread must not
    // ask the Context.
    std::shared_ptr<const Strings> strings = englishTable();
};

// Builds window w's snapshot from the tree (host thread, during AccessibilityBridge::
// accessibilityEvents). `dpiScale` is the window's pixels per window unit (its dpiScale() times
// the Context's userScale()). `ids` is the window's id map: every node in the snapshot gets its
// id, and the ids of nodes no longer in the window are forgotten. A window with no root gives an
// empty snapshot (and forgets every id). `strings` is the Context's sharedStrings().
// With `leaveOutDialogTitles`, a Dialog's title (its Heading part, not a heading the app put in it)
// is left out while it is also the dialog's name: it has no id, and a point on it is the dialog's.
std::shared_ptr<const AccessSnapshot> buildSnapshot(AccessTree& tree, WindowId w, float dpiScale,
                                                    AccessIdMap& ids, std::shared_ptr<const Strings> strings,
                                                    bool leaveOutDialogTitles = false);

// {left, top, right, bottom} pixels of a rect in window units at `scale` pixels per unit.
std::array<int, 4> pixelRect(Rect r, float scale);

// An event of a snapshot flush, with its node resolved to a virtual id.
//   - id: the node's virtual id; -1 (HOST_VIEW_ID) for the window itself, which is what an event
//     naming a window's root gives (the host view stands for the root, which is no virtual view:
//     a new window's TreeChanged, a change of the root's children, a focus or screen change on
//     it), as do a TreeChanged of node {} (the window's root went), a FocusChanged to none, and an
//     Announcement or ScreenChanged without a node in the snapshot.
//   - text: the Announcement's text (copied); live its politeness.
struct SnapshotEvent {
    AccessEvent::Kind kind = AccessEvent::Kind::TreeChanged;
    WindowId window{};
    int id = kAndroidHostViewId;
    std::string text;
    AccessLive live = AccessLive::Off;
};
using AndroidAccessEvent = SnapshotEvent;

// An action a screen reader asked of a snapshot node, ready for Shared::postAccessAction.
struct AccessRequest {
    AccessNodeId node;
    AccessAction action = AccessAction::Activate;
    AccessArgs args;
    std::uint64_t partsChange = 0;  // the snapshot node's
};

// The request of an AccessibilityNodeProvider.performAction (Android's UI thread) for the node
// with virtual id `virtualId` in `snap`: nullopt when the snapshot has no such node, the ACTION_*
// value `action` has no AccessAction, or the node does not offer the one it resolves to against its
// own actions (shownTextActions, fromAndroidAction(action, has): SCROLL_FORWARD is Increment on a slider). The
// arguments: SET_TEXT's `text`; SET_SELECTION's start `arg0` and end `arg1`, UTF-16 offsets into
// the snapshot's value, converted to UTF-8 bytes (utf8Offset; a negative one stays -1).
std::optional<AccessRequest> androidActionRequest(const AccessSnapshot& snap, int virtualId, int action, int arg0,
                                                  int arg1, std::string_view text);

// ---- The JNI reads (android.cpp copies their results into Java arrays) ----

// The packed node of WidgetBoxNative.a11yNode: an int[] with these indices (mirrored by
// WidgetBoxAccessibility.N_*). rect: rectPx; selection: selectionStart16 / selectionEnd16; live:
// the AccessLive's value (0 off, 1 polite, 2 assertive); labeledBy: the label's virtual id, -1 none.
namespace android_node {
inline constexpr int kParent = 0, kRole = 1, kFlags = 2, kActions = 3, kLeft = 4, kTop = 5, kRight = 6,
                     kBottom = 7, kRowCount = 8, kColumnCount = 9, kRowIndex = 10, kColumnIndex = 11,
                     kSelectionStart = 12, kSelectionEnd = 13, kLive = 14, kLabeledBy = 15,
                     kSize = 16;
}  // namespace android_node

// The bits of its flags (mirrored by WidgetBoxAccessibility.F_*): AccessStates' flags in their
// declaration order, then what the role gives: editable text (TextField, TextArea, SpinButton: an
// android.widget.EditText, whose text is the value), an image (the name is a content
// description), a header (ColumnHeader, Heading), and whether the node has a range (a11yRange).
namespace android_flag {
inline constexpr std::uint32_t kDisabled = 1u << 0, kFocusable = 1u << 1, kFocused = 1u << 2,
                               kCheckable = 1u << 3, kChecked = 1u << 4, kMixed = 1u << 5,
                               kSelectable = 1u << 6, kSelected = 1u << 7, kExpandable = 1u << 8,
                               kExpanded = 1u << 9, kReadOnly = 1u << 10, kModal = 1u << 11,
                               kPassword = 1u << 12, kMultiline = 1u << 13, kInvalid = 1u << 14,
                               kEditableText = 1u << 16,
                               kImage = 1u << 17, kHeader = 1u << 18, kRange = 1u << 19;
}  // namespace android_flag

// What a packed node holds (unpackAndroidNode; the tests read it back).
struct AndroidNodeFields {
    int parent = kAndroidHostViewId;
    AccessRole role = AccessRole::Generic;
    AccessStates states;
    bool editableText = false, image = false, header = false, range = false;
    std::uint32_t actions = 0;  // androidActions
    std::array<int, 4> rectPx{};
    int rowCount = -1, columnCount = -1, rowIndex = -1, columnIndex = -1;
    int selectionStart16 = -1, selectionEnd16 = -1;
    AccessLive live = AccessLive::Off;
    int labeledBy = -1;
};

// The node packed as android_node lays it out (its own parent, as the snapshot has it).
std::vector<int> packAndroidNode(const AccessSnapshotNode& n);
// The inverse; an array shorter than android_node::kSize gives the defaults.
AndroidNodeFields unpackAndroidNode(std::span<const int> packed);

// The host view (HOST_VIEW_ID, -1) stands for the window's root node, which is no virtual view:
//   - androidNode: the packed node `virtualId`, nullopt for the root, the host or an id the
//     snapshot lacks. A child of the root has the host (-1) as its parent; the node that is the
//     snapshot's focus has kFocused set.
//   - androidChildren: the virtual children of `virtualId`: the host's are the root's (none in an
//     empty snapshot); nullopt for the root or an unknown id.
//   - androidHit: the virtual view under the pixel, -1 (the host) for the root or outside it.
//   - androidFocus: the input focus's virtual id, -1 (the host) when none or the root.
std::optional<std::vector<int>> androidNode(const AccessSnapshot& snap, int virtualId);
std::optional<std::vector<int>> androidChildren(const AccessSnapshot& snap, int virtualId);
int androidHit(const AccessSnapshot& snap, int xPx, int yPx);
int androidFocus(const AccessSnapshot& snap);

// What differs between the platforms that publish snapshots.
struct SnapshotOptions {
    // Android: TalkBack speaks a live node itself (its liveRegion), so its Announcement is
    // dropped. Windows keeps it (raised as LiveRegionChanged on the node: a new live node has no
    // other event saying it appeared), as does Linux (an AT-SPI Announcement).
    bool dropLiveAnnouncements = false;
    // Windows: a dialog's title is left out of the snapshot while it is also the dialog's name
    // (buildSnapshot's leaveOutDialogTitles): NVDA says a dialog's name and then the texts in it, so
    // it would say the title twice.
    bool leaveOutDialogTitles = false;
    // Windows and Linux: a reader speaks a new name of the focused node on the event for the name
    // (UIA's Name property, AT-SPI's accessible-name), so a Context::announce of that very text in the
    // same flush is dropped. Apple's and Android's readers say nothing for it: there it is kept.
    bool dropNameAnnouncements = false;
};

// The platform-neutral snapshot AccessOut: at each flush it rebuilds the snapshot of every window
// with a root (when the flush has an event other than an Announcement), publishes them, drops those
// of windows that lost their root, then queues the events with their virtual ids and calls the
// notify hook (when it queued any). With opts.dropLiveAnnouncements, a live node's Announcement
// (node != {}) is not queued: the node carries its liveRegion, which TalkBack speaks itself on the
// node's content change, so queuing it too would speak it twice. Context::announce's
// Announcements (node {}) are always queued. With opts.leaveOutDialogTitles, a title that is left out
// has no NodeChanged, and a dialog whose title came or went with a name gets a TreeChanged, first in
// the flush (the tree sends none: its children are the same). With opts.dropNameAnnouncements, a
// Context::announce of the focused node's name is not queued in the flush in which that name is new.
//
// Android (android.cpp, makeAndroidSnapshotOut) sets the notify hook (host thread) to hand
// takeEvents() to Java (WidgetBoxNative.a11yEvents), and its JNI natives read snapshot(window)
// on the UI thread. Events are queued only while a notify hook is set, so nothing piles up
// without a reader.
class SnapshotAccessOut : public AccessOut {
public:
    // `notify`: the hook setNotify sets (a platform passes the one that hands the events on, so it
    // is in place before the first flush).
    explicit SnapshotAccessOut(SnapshotOptions opts, std::function<void()> notify = {})
        : opts_(opts), notify_(std::move(notify)) {}
    void accessibilityEvents(Context& ctx, AccessTree& tree, std::span<const AccessEvent> events) override;
    void detach(WindowId window) override;

    // Any thread: the latest published snapshot of the window (null: none). The snapshot is
    // immutable; the shared_ptr keeps it alive after a newer one is published.
    std::shared_ptr<const AccessSnapshot> snapshot(WindowId window) const;
    // Any thread: the events queued since the last call, oldest first.
    std::vector<SnapshotEvent> takeEvents();
    // Host thread: called at the end of a flush that queued events, on the host thread, with no
    // lock held. Null: no calls, and no events are queued.
    void setNotify(std::function<void()> notify);
    // Any thread: the windows with a published snapshot (AT-SPI's application children).
    std::vector<WindowId> windows() const;

private:
    SnapshotOptions opts_;
    // Host thread only.
    std::map<WindowId, AccessIdMap> ids_;
    std::function<void()> notify_;
    // Under mutex_.
    mutable std::mutex mutex_;
    std::map<WindowId, std::shared_ptr<const AccessSnapshot>> published_;
    std::vector<SnapshotEvent> events_;
};

using AndroidAccessOut = SnapshotAccessOut;

// Android's options: {dropLiveAnnouncements = true}.
std::shared_ptr<SnapshotAccessOut> makeAndroidSnapshotOut(std::function<void()> notify);

}  // namespace wb::native::detail
