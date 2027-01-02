#pragma once

/// @file
/// The accessibility model: what a widget tells a screen reader about itself. Pure
/// data and logic, no OS calls. A widget describes itself through Widget::describeAccessibility
/// (and, for a view whose items are not widgets, its accessibility parts); the app can override
/// the name, description and role with Widget::setAccessibleName, setAccessibleDescription and
/// setAccessibleRole, make a title a heading with setAccessibleHeading, name a control after its
/// label with setLabeledBy, and hide a subtree with setAccessibilityHidden.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "widgetbox/backend.hpp"
#include "widgetbox/geometry.hpp"
#include "widgetbox/signal.hpp"
#include "widgetbox/widget.hpp"

namespace wb {

class Strings;

/// @addtogroup accessibility
/// @{

/// What a node is, for a screen reader. Separate from wb::Role, which the widgets' own logic reads.
/// Switch (batch 7, appended) is an on/off switch (wb::Switch), checkable: the platforms that have
/// a switch role report it as one, the others as a toggle button.
/// Heading and Link (batch 13, appended): a title that readers jump to (Widget::setAccessibleHeading
/// gives one its level, AccessInfo::level), and a text that leads elsewhere, which Activate follows.
/// A later 1.x release may add values at the end: a switch over them needs a default.
enum class AccessRole : std::uint8_t {
    Generic, Group, Text, Button, Checkbox, Radio, Slider, SpinButton, ProgressBar, TextField,
    TextArea, ComboBox, List, ListItem, Tree, TreeItem, Table, Row, Cell, ColumnHeader, Grid,
    TabList, Tab, TabPanel, Menu, MenuBar, MenuItem, Toolbar, Separator, Image, Dialog, Alert,
    Status, ScrollArea, Splitter, Window, Tooltip, Switch, Heading, Link
};

/// What a screen reader can ask a node to do. Refresh (batch 9, appended) reloads a node's
/// content, as a pull to refresh does (ScrollArea::setPullToRefresh): AT-SPI's "refresh" action,
/// a custom action named "Refresh" on Android, macOS and iOS; UIA has no pattern for it.
/// Edit (batch 10, appended) opens the in-place editor of an item view's row or cell
/// (ItemView::beginEdit), where SetText gives the text without one: AT-SPI's "edit" action, a
/// custom action named "Edit" on Android, macOS and iOS; UIA has no pattern for it either.
/// A later 1.x release may add values at the end: a switch over them needs a default.
enum class AccessAction : std::uint8_t {
    Activate, Increment, Decrement, ScrollForward, ScrollBackward, Expand, Collapse, SetText,
    SetSelection, Focus, ShowMenu, Dismiss, Refresh, Edit
};

/// How a change of a node's name or value is announced.
enum class AccessLive : std::uint8_t { Off, Polite, Assertive };

/// A struct of flags, not a bit mask like WidgetState, so each reads as a named field.
struct AccessStates {
    bool disabled = false, focusable = false, focused = false, checkable = false, checked = false,
         mixed = false, selectable = false, selected = false, expandable = false, expanded = false,
         readOnly = false, modal = false, password = false, multiline = false;
    /// Holds a value it cannot accept: a non-empty Widget::invalidReason, or WidgetState::Invalid
    /// (AT-SPI INVALID_ENTRY, macOS AXInvalid, UIA IsDataValidForForm false, Android
    /// setContentInvalid, iOS ", invalid" after the hint).
    bool invalid = false;
    bool operator==(const AccessStates&) const = default;
};

/// A set of AccessActions, one bit each.
struct AccessActions {
    std::uint16_t bits = 0;
    void add(AccessAction a);
    void remove(AccessAction a);
    bool has(AccessAction a) const;
    bool operator==(const AccessActions&) const = default;
};

/// A ranged value (a slider, a progress bar, a spin button).
struct AccessRange {
    double min = 0, max = 0, now = 0, step = 0;
    bool operator==(const AccessRange&) const = default;
};

/// An action's arguments: the text of SetText, the offsets of SetSelection (UTF-8 bytes).
struct AccessArgs {
    std::string text;
    int selectionStart = 0, selectionEnd = 0;
};

/// A node: a widget (its serial) and a part. part 0 is the widget itself; part i + 1 is the
/// widget's accessibility part i.
struct AccessNodeId {
    std::uint64_t widget = 0;
    std::uint32_t part = 0;
    auto operator<=>(const AccessNodeId&) const = default;
};

/// One node's description. value: the spoken value text. Selection offsets are UTF-8 byte offsets
/// into value; bridges convert. Collection fields are -1 when unknown or not applicable. level: a
/// TreeItem's depth, 1 for a top item, or a Heading's level, 1 (a page's title) to 9.
struct AccessInfo {
    AccessRole role = AccessRole::Generic;
    std::string name, description, value;
    std::optional<AccessRange> range;
    AccessStates states;
    AccessActions actions;
    AccessLive live = AccessLive::Off;
    int selectionStart = -1, selectionEnd = -1;
    int rowCount = -1, columnCount = -1, rowIndex = -1, columnIndex = -1, level = -1;
    /// A stamp of `value` (0: none), for a value too large to copy and compare on every repaint
    /// (TextEdit's document): two descriptions with the same nonzero stamp hold the same value, so
    /// the tree compares the stamps instead of the bytes, and Widget::describeAccessibilityInto
    /// keeps out.value when it already holds the stamp the widget's accessibilityValueStamp()
    /// gives. A describe that changes a stamped value sets valueRevision back to 0.
    std::uint64_t valueRevision = 0;
    /// The text a SetText replaces, where that is neither `value` nor, for a row, item or cell
    /// without a value, its name: a row that shows "Play  (Button)" and is edited as "Play"
    /// (ListModel::editText). May be empty. UIA and macOS give it as the node's value; it is not in
    /// `value`, which is spoken after the name. Android and AT-SPI clients can read only the text
    /// shown, so there such a node does not offer SetText.
    std::optional<std::string> editText;
    /// The widget whose name `name` is (Widget::setLabeledBy), part 0, set by
    /// Widget::describeAccessibilityInto. Unset when the name is not the label's: the app set one
    /// with setAccessibleName, or the label's is empty (Widget::labeledBy still gives the label).
    /// It may have no node: a hidden label, or one in no window or in another one.
    std::optional<AccessNodeId> labeledBy;
    /// ScrollForward reveals what is further left (and ScrollBackward what is further right): an area
    /// that pages sideways and is laid out right to left (ScrollArea). For a bridge whose scroll
    /// gestures name a side of the screen: iOS's do. The two actions themselves go in reading order.
    bool scrollsFromRight = false;
    /// The most characters the user may leave in a text field, counted as the user sees them
    /// (grapheme clusters: TextField::setMaxLength, TextEdit::setMaxLength). -1: no limit, or a field
    /// that is read-only. Android has a field for it; the bridges of the other platforms end the
    /// description with it ("At most 12 characters", StringId::AccessMaxLength), so don't put it in
    /// `description` yourself.
    int maxLength = -1;
    bool operator==(const AccessInfo&) const = default;
};

/// The accessibility role a widget of wb::Role r has by default (Widget::describeAccessibility).
/// Role::Generic and any Role without a mapping give AccessRole::Generic.
AccessRole defaultAccessRole(Role r);
/// The enumerator's name ("Button", "TextField", ...), for dumps and tests.
std::string_view accessRoleName(AccessRole r);

namespace detail {
// A widget's app-set overrides (Widget::setAccessibleName, ...) and its invalid reason
// (Widget::setInvalidReason), and both ends of the label link (Widget::setLabeledBy), allocated
// on the first set. An empty name or description is not an override.
struct AccessOverrides {
    std::string name, description;
    std::optional<AccessRole> role;
    int heading = 0;  // setAccessibleHeading's level, 0: none
    std::string invalidReason;
    // The control's end. The label is alive while labelGone is connected: also a label deleted
    // without a teardown, which emits no `destroyed`, takes its signal and so the connection along.
    Widget* label = nullptr;
    ScopedConnection labelGone;     // label->destroyed: forget it
    ScopedConnection labelChanged;  // the label's `changed`
    // The label's end, made by the first link to it: it changed where the controls' windows may
    // not hear of it (Widget::tellLabeled).
    std::unique_ptr<Signal<>> changed;
};
}  // namespace detail

/// One node of the accessibility tree: a widget, or one of a widget's accessibility parts.
struct AccessNode {
    AccessNodeId id, parent;      ///< the root's parent is {}
    WindowId window{};            ///< the window whose tree holds it (a world screen's: its host)
    AccessInfo info;
    /// The window's layout units (Window::layoutSize), after transforms (mapRectToWindow), clipped
    /// by every clipping ancestor (a ScrollArea) and the window's rect: empty when nothing shows
    /// (the node stays in the tree). A world screen's node is projected into its host window's
    /// layout units (WorldScreen::setAccessibilityProjection); empty without a projection.
    Rect rect;
    std::vector<AccessNodeId> children;  ///< reading order
    /// The widget's change counter when this was described: another value once one of the widget's
    /// part numbers may name another part (a row was inserted, a tab moved, a calendar shows another
    /// month), and always 0 for a widget that keeps none. A
    /// bridge that queues an action, or keeps a copy of the tree, gives it back with the action
    /// (Context::requestAccessibilityAction), which is refused when the parts changed since. A new
    /// counter alone is described again but is no change of the node.
    std::uint64_t partsChange = 0;
};

/// What changed since the last flush, handed to AccessibilityBridge::accessibilityEvents.
/// - TreeChanged: the children of `node` changed (a window's root itself when it is new, and
///   node {} when the window's root went: the window closed or its root was hidden). A root also
///   gets one after Context::setStrings, for what the bridge itself says (its names of roles and
///   actions), even when no node reads differently.
/// - NodeChanged: the node's description or rect changed. ValueChanged: only its value or range
///   changed (at most once every 0.5 s of Context::time() per node; see Context). When only a
///   widget's AccessNode::partsChange did, and the flush has no other event of its window but
///   announcements, that widget's node gets a NodeChanged, so a kept copy of the tree is renewed.
/// - FocusChanged: the window's focused node is now `node` ({}: none).
/// - Announcement: `text` is to be spoken with `live` (Context::announce, or a live node).
/// - ScreenChanged: the window's modal state changed (a modal opened or closed); node is the root.
struct AccessEvent {
    enum class Kind : std::uint8_t {
        TreeChanged, NodeChanged, ValueChanged, FocusChanged, Announcement, ScreenChanged
    };
    Kind kind;
    WindowId window{};
    AccessNodeId node{};          ///< the subtree root for TreeChanged
    std::string_view text;        ///< Announcement only; valid during the call
    AccessLive live = AccessLive::Off;
};

namespace detail {
class AccessTreeBuilder;
}

/// The accessibility tree (Context::accessibilityTree): one root per shown OS window (role Window,
/// named by the window title; a Preview window has none), built from the widgets' descriptions
/// while a bridge is installed and a screen reader is active. Host thread only. Node pointers
/// stay valid until the next flush (the end of the next Context::update), or until the tree is
/// freed.
/// The rules the tree follows:
/// - A widget is left out, with its subtree, when it is hidden or not drawn, awaits removal, is
///   accessibilityHidden(), or lies outside its window's modal region while a modal is up (the
///   pointer's region, Window::inModalRegion(w, true): the toasts above a modal stay in).
/// - A widget whose description is Generic, with no name, no actions and no parts, is not a node:
///   its children join its parent (one with no children, a Spacer, leaves nothing).
/// - The overlay's children (popups, menus, toasts, dialogs) follow the root's, in z-order.
/// - A WorldScreen's window has no root of its own: its tree hangs under an OS window's root, as
///   a Group named by its title, before that window's own children, its node rects projected
///   (WorldScreen::setAccessibilityProjection). With no OS window it keeps a root of its own.
/// - A widget's accessibility parts are its first children (part i + 1 for part i): the parts
///   [accessibilityFirstPart(), + accessibilityPartCount()) below accessibilityPartLimit(), each
///   under its accessibilityPartParent() part when that one is built (a table row's cells), else
///   under the widget; with accessibilityHidesChildren() its child widgets are skipped, except the
///   descendants accessibilityPartOfChild() maps to a built part, which join that part (a view's
///   delegate widgets under their row or cell).
class AccessTree {
public:
    explicit AccessTree(Context& ctx);
    ~AccessTree();
    AccessTree(const AccessTree&) = delete;
    AccessTree& operator=(const AccessTree&) = delete;

    /// The windows with a root: the shown OS windows (a world screen's tree hangs under one).
    std::span<const WindowId> windows() const;
    const AccessNode* root(WindowId w) const;
    /// A part that is not in the tree yet (an off-screen virtual row) is described on demand
    /// and kept until the next flush.
    const AccessNode* node(AccessNodeId id);
    std::optional<AccessNodeId> hitTest(WindowId w, Vec2 windowPoint) const;  ///< innermost
    std::optional<AccessNodeId> focus() const;
    std::string dump(WindowId w) const;  ///< one line per node: indent, role, "name", value, max length, states

private:
    /// @cond WB_INTERNAL
    friend class detail::AccessTreeBuilder;
    /// @endcond
    friend class Context;
    struct Slot {
        AccessNode node;
        Widget* widget = nullptr;  ///< the widget (a part's: its owner); null once destroyed
        double valueSentAt = -1e300;  ///< Context::time() of the last ValueChanged
        bool valuePending = false;    ///< a value change waits for the throttle
    };
    struct IndexEntry {
        AccessNodeId id;
        std::uint32_t slot;
    };
    /// One window's nodes in preorder (slots[0] is the root), and the previous build's, which
    /// the next build is compared with. Both keep their capacity.
    struct WindowTree {
        WindowId id{};
        std::vector<Slot> slots, prevSlots;
        std::size_t count = 0, prevCount = 0;
        std::vector<IndexEntry> index, prevIndex;  ///< sorted by id
        const Widget* modal = nullptr;     ///< compared, never dereferenced
        const Widget* focusWidget = nullptr;  ///< compared, never dereferenced
        /// The world screens' windows whose trees hang under this root, in Context::windows()
        /// order, with their modal and focused widget at the last flush (compared only).
        struct Attached {
            WindowId id{};
            const Widget* modal = nullptr;
            const Widget* focusWidget = nullptr;
            bool operator==(const Attached&) const = default;
        };
        std::vector<Attached> attached;  ///< keeps its capacity
        std::optional<AccessNodeId> focus;
        std::size_t pendingValues = 0;
        bool built = false;      ///< described at least once
        bool announced = false;  ///< the bridge was told of its root (TreeChanged)
        bool seen = false;       ///< scratch: still in Context::windows()
    };
    /// The entry for id in a sorted index, or null.
    static const IndexEntry* findIn(const std::vector<IndexEntry>& index, AccessNodeId id);
    const WindowTree* treeOf(WindowId w) const;
    /// The node's slot in its window, or null.
    const Slot* find(AccessNodeId id) const;
    Slot* find(AccessNodeId id);
    /// find, then the nodes described on demand.
    const AccessNode* lookup(AccessNodeId id) const;

    Context* ctx_;
    std::vector<WindowTree> trees_;
    std::vector<WindowId> windowIds_;  ///< the windows with a root, in Context::windows() order
    std::vector<std::unique_ptr<AccessNode>> onDemand_;  ///< the first onDemandCount_ are live
    std::size_t onDemandCount_ = 0;
    std::optional<AccessNodeId> focus_;
    std::uint64_t generation_ = 0;  ///< the Context's redraw generation at the last flush
    std::shared_ptr<const Strings> strings_;  ///< the Context's texts at the last flush, compared only
    /// The flush's events and the texts their views point at (announcements first queued by
    /// Context::announce, then the live nodes'); the first textCount_ texts are live.
    std::vector<AccessEvent> events_;
    std::vector<std::uint32_t> eventTexts_;  ///< per event: its text's index, or kNoText
    std::vector<std::string> texts_;
    std::size_t textCount_ = 0;
    struct Announced {
        std::uint32_t text;
        AccessLive live;
    };
    std::vector<Announced> announced_;
    std::uint64_t announcements_ = 0;  ///< texts given to Context::announce so far
    /// Context::announce calls made during the bridge call, queued for the next flush (texts_
    /// must not move while the call reads its views).
    std::vector<std::pair<std::string, AccessLive>> lateAnnounced_;
    TimerId valueTimer_{};  ///< a one-shot wake while a throttled value waits
    double valueTimerDue_ = 0;
    static constexpr std::uint32_t kNoText = 0xffffffffu;
};

/// The platform side of accessibility (the native module's Android and iOS bridges, a test's
/// recorder). Set with Context::setAccessibilityBridge.
class AccessibilityBridge {
public:
    virtual ~AccessibilityBridge() = default;
    /// Host thread, at the end of update(), inside a DispatchGuard. Must not change widgets.
    virtual void accessibilityEvents(AccessTree& tree, std::span<const AccessEvent> events) = 0;
};

/// @}

}  // namespace wb
