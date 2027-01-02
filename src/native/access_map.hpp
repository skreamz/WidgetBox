// The pure mappings of the native accessibility bridges (Layer 4e): AccessRole and AccessAction to
// Android's AccessibilityNodeInfo classes and actions, AccessInfo to iOS accessibility traits (and
// the iOS element order, actions, rects and flush plan of access_ios.mm), the
// stable virtual ids Android needs, and the UTF-8 / UTF-16 offset conversions. No OS call; compiled
// and tested on every platform.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/detail/access_binding.hpp>
#include <widgetbox/strings.hpp>

namespace wb::native::detail {

// ---- Android ----

// AccessibilityNodeInfo.ACTION_* (the legacy bit values, which are also the ids of the matching
// AccessibilityNodeInfo.AccessibilityAction constants).
namespace android_action {
inline constexpr std::uint32_t kFocus = 0x1;
inline constexpr std::uint32_t kClick = 0x10;
inline constexpr std::uint32_t kLongClick = 0x20;
inline constexpr std::uint32_t kAccessibilityFocus = 0x40;
inline constexpr std::uint32_t kClearAccessibilityFocus = 0x80;
inline constexpr std::uint32_t kScrollForward = 0x1000;
inline constexpr std::uint32_t kScrollBackward = 0x2000;
inline constexpr std::uint32_t kSetSelection = 0x20000;
inline constexpr std::uint32_t kExpand = 0x40000;
inline constexpr std::uint32_t kCollapse = 0x80000;
inline constexpr std::uint32_t kDismiss = 0x100000;
inline constexpr std::uint32_t kSetText = 0x200000;
// Not Android's: Refresh has no standard action, so it is a custom AccessibilityAction labelled
// AccessActionRefresh ("Refresh") whose id is this bit (unused by the legacy ACTION_* bits, and no resource id, so it
// meets no standard action's id). WidgetBoxAccessibility.java adds it from this bit.
inline constexpr std::uint32_t kRefresh = 0x40000000;
// Edit, likewise: a custom action labelled AccessActionEdit ("Edit").
inline constexpr std::uint32_t kEdit = 0x20000000;
}  // namespace android_action

// View.NO_ID and AccessibilityNodeProvider.HOST_VIEW_ID: never a virtual id.
inline constexpr int kAndroidNoId = -1;
inline constexpr int kAndroidHostViewId = -1;

// The class name TalkBack reads for a node of role r (AccessibilityNodeInfo.setClassName):
//   Button android.widget.Button; Checkbox CheckBox; Radio RadioButton; Slider SeekBar;
//   SpinButton, TextField, TextArea EditText; ProgressBar ProgressBar; ComboBox Spinner;
//   List, Tree ListView; Grid, Table GridView; Image ImageView; ScrollArea ScrollView;
//   Text, Status, Alert, Tooltip, Heading, Link TextView; TabList TabWidget; Group, Dialog, Window, Toolbar,
//   Menu, MenuBar, TabPanel android.view.ViewGroup; Switch android.widget.Switch (what
//   Switch.getAccessibilityClassName gives); every other role android.view.View.
std::string_view androidClassName(AccessRole r);
// The class name of a node: a Button with states.checkable is android.widget.ToggleButton; every
// other node is its role's.
std::string_view androidClassName(const AccessInfo& info);

// The actions a client that can read only the shown text (the value, else the name) is offered, on
// Android and AT-SPI: info.actions, without SetText where that replaces another text
// (AccessInfo::editText). Such a client would send back the shown text with its change. A UIA or
// macOS client reads the text itself (editableValue).
using wb::detail::shownTextActions;

// The ACTION_* bits of a node's actions (packAndroidNode gives it shownTextActions):
//   Activate CLICK; ShowMenu LONG_CLICK; Focus FOCUS; Increment and ScrollForward SCROLL_FORWARD;
//   Decrement and ScrollBackward SCROLL_BACKWARD (a SeekBar's increment is a forward scroll);
//   Expand EXPAND; Collapse COLLAPSE; Dismiss DISMISS; SetText SET_TEXT; SetSelection
//   SET_SELECTION; Refresh android_action::kRefresh and Edit android_action::kEdit (custom
//   actions). ACCESSIBILITY_FOCUS and CLEAR_ACCESSIBILITY_FOCUS are not included: the provider
//   (Java) adds and handles them itself.
std::uint32_t androidActions(const AccessActions& a);
// The label of an action that is not Android's (kRefresh, kEdit), null for any other. It is in
// `strings`.
const std::string* androidActionLabel(int action, const Strings& strings);

// Whether the role is editable text on Android (android_flag::kEditableText): the node's text is
// its value.
bool androidEditableText(AccessRole role);

// AccessibilityNodeInfo.setHintText's text: the description; for a node with editable text
// (androidEditableText) the name, with the description after it. Empty: no hint.
std::string androidHintText(const AccessInfo& info, const Strings& strings);
// The role description TalkBack speaks in place of the class's: Link "link" (Android has no class or
// flag for one), from `strings` (AccessRoleLink). Empty for every other role. A view into `strings`.
std::string_view androidRoleDescription(const AccessInfo& info, const Strings& strings);

// A Heading's level, 1 to 9, as the platforms that have levels are told it (UIA's HeadingLevel, AT-SPI's
// attribute `level`, AXHeading's value); 0 for a Heading without one, and for every other role: a
// TreeItem's level is its depth.
int headingLevel(const AccessInfo& info);

// The AccessAction of an ACTION_* value, nullopt for one without (ACCESSIBILITY_FOCUS, COPY, ...).
// SCROLL_FORWARD gives ScrollForward and SCROLL_BACKWARD ScrollBackward; the overload below
// resolves them against the node's own actions.
std::optional<AccessAction> fromAndroidAction(int action);
// The same for a node with actions `has`: SCROLL_FORWARD gives Increment when the node has
// Increment and not ScrollForward (SCROLL_BACKWARD likewise gives Decrement), and CLICK (TalkBack's
// double tap) gives Focus when the node has Focus and not Activate (a text field, as
// iosActivateAction: focusing it lets the keyboard edit it).
std::optional<AccessAction> fromAndroidAction(int action, const AccessActions& has);

// ---- Every platform but Android ----

// The description as AT-SPI (Description), macOS (accessibilityHelp) and UIA (HelpText) give it, which
// have no field for a text field's max length: info.description (the app's own, or the invalid reason),
// then "At most 12 characters" for a node with info.maxLength. Empty: neither. iosHintText ends in the
// same way. Android has a field: android_node::kMaxLength.
std::string descriptionText(const AccessInfo& info, const Strings& strings);

// ---- iOS ----

// The UIAccessibilityTraits of a node, one flag per trait.
//   - button: Button, Checkbox, Radio, Tab, MenuItem, ComboBox, Switch.
//   - toggleButton: Switch (UIAccessibilityTraitToggleButton, iOS 17 and later: access_ios.mm
//     adds it only there, and drops selected for the "1" / "0" value it reads instead).
//   - adjustable: the node has Increment or Decrement.
//   - selected: states.selected, or a checkable node's states.checked.
//   - notEnabled: states.disabled.
//   - staticText: Text, Status, Alert, Tooltip.
//   - image: Image. updatesFrequently: ProgressBar. tabBar: TabList. header: ColumnHeader, Heading.
//   - link: Link.
//   - keyboardKey: no AccessRole maps to it in 4e (always false).
struct IosTraits {
    bool button = false, adjustable = false, selected = false, notEnabled = false, staticText = false,
         image = false, updatesFrequently = false, tabBar = false, header = false, keyboardKey = false,
         toggleButton = false, link = false;
    bool operator==(const IosTraits&) const = default;
};
IosTraits iosTraits(const AccessInfo& info);

// ---- iOS: VoiceOver's elements (access_ios.mm's pure half) ----
//
// iOS reads one window as the flat accessibilityElements array of SDL's view: the window's nodes
// in reading order, each a UIAccessibilityElement whose getters read the live tree.

// How a helper below finds a node by id (AccessTree::node, or a test's table); null: not there.
using AccessLookup = std::function<const AccessNode*(AccessNodeId)>;

// Whether `n` is a collapsed container on iOS: a node with children, of a structural role (Window,
// Group, List, Tree, Table, Grid, TabList, TabPanel, Toolbar, Menu, MenuBar, Dialog, ScrollArea),
// that is not a part. It contributes no element: its children stand in for it in the flat array
// (its name is not read; its actions are reached from them, see iosActionTarget). A part (a row,
// a cell) is always an element, with or without children; so is any node without children.
bool iosIsCollapsedContainer(const AccessNode& n);
// The ids of the window's elements: the tree below (and including) `root` in preorder (reading
// order: a node, then its children's subtrees in order), less the collapsed containers. A child
// `lookup` cannot find is skipped with its subtree.
std::vector<AccessNodeId> iosElementOrder(const AccessNode& root, const AccessLookup& lookup);
// The same for window `w` of `tree` (empty when it has no root). Host thread.
std::vector<AccessNodeId> iosElementOrder(AccessTree& tree, WindowId w);

// accessibilityActivate's action: Activate, else Focus (a text field, which Activate focuses so
// the normal keyboard edits it), else none.
std::optional<AccessAction> iosActivateAction(const AccessActions& a);

// accessibilityValue's text: info.value, else, for a node with a range and no value text (a
// progress bar described by its range only), the range's place as a whole percentage "NN%" of
// floatSafeRange(range) (0% when max == min), written as ValuePercent, else empty (no value).
std::string iosValueText(const AccessInfo& info, const Strings& strings);
// accessibilityHint's text: info.description, with ", invalid" after it for a node with
// states.invalid (iOS has no invalid trait): "Not a date, invalid", or "invalid" alone when there
// is no description. The max length comes last, as in descriptionText. Empty: no hint.
std::string iosHintText(const AccessInfo& info, const Strings& strings);

// UIAccessibilityScrollDirection's values.
namespace ios_scroll {
inline constexpr int kRight = 1;
inline constexpr int kLeft = 2;
inline constexpr int kUp = 3;
inline constexpr int kDown = 4;
inline constexpr int kNext = 5;
inline constexpr int kPrevious = 6;
}  // namespace ios_scroll
// accessibilityScroll:'s action. The vertical directions name the way the scroll bar moves and
// the horizontal ones the way the finger moves (VoiceOver's three-finger swipes), so Down, Left
// and Next reveal what follows (ScrollForward); Up, Right and Previous ScrollBackward. Nullopt
// for any other value. `fromRight` (AccessInfo::scrollsFromRight): what follows is further left, so
// Left and Right change places.
std::optional<AccessAction> iosScrollAction(int direction, bool fromRight = false);
// The node an action asked of element `from` goes to: `from` when it has the action, else its
// nearest ancestor that has it (a scroll of a row reaches its list, an escape inside a dialog the
// dialog: the containers are not elements). Nullopt when none has it or `from` is not found.
std::optional<AccessNodeId> iosActionTarget(AccessNodeId from, AccessAction a, const AccessLookup& lookup);
std::optional<AccessNodeId> iosActionTarget(AccessTree& tree, AccessNodeId from, AccessAction a);

// ---- What the elements of macOS and iOS ask (host thread) ----
// Such an element outlives a tree, and the number of its node may be another row's by the time
// VoiceOver acts. It holds an AccessBinding, made with it and again when its label or value is read,
// and asks through these: the action reaches what was read, or is refused.

// The element's default action (iosActivateAction). Gone: what it stood for is, or no longer takes it;
// nothing was asked. NoAction: it has none.
enum class ElementPress { Posted, Gone, NoAction };
ElementPress pressElement(Context& c, const wb::detail::AccessBinding& element);
// The action at the element or its nearest ancestor that has it (iosActionTarget); whether it was
// posted. When the element's row is gone and its widget is not, the widget and the widgets above it are
// asked (a scroll still reaches the list, an escape the dialog around it), never another row, and not
// for an action that the row had itself.
bool requestElementUp(Context& c, const wb::detail::AccessBinding& element, AccessAction action);
// accessibilityScroll: of the element: as requestElementUp, with the action that the direction means for
// each node on the way (iosScrollAction with its scrollsFromRight). False for an unknown direction.
bool scrollElement(Context& c, const wb::detail::AccessBinding& element, int direction);
// The element's custom actions (iosCustomActionTargets), each bound to what it goes to. When its row is
// gone: those of the containers that are left, from its widget up.
struct ElementAction {
    AccessAction action;
    std::string name;
    wb::detail::AccessBinding target;
};
std::vector<ElementAction> elementActions(Context& c, const wb::detail::AccessBinding& element);

// The UIAccessibilityCustomActions of a node with actions `a`: Expand "Expand", Collapse
// "Collapse", ShowMenu "Menu", Refresh "Refresh" and Edit "Edit", in that order, those it has, each
// named by its text in `strings` (AccessActionExpand...). A name is a view into `strings`: copy it.
struct IosCustomAction {
    AccessAction action;
    std::string_view name;
};
std::vector<IosCustomAction> iosCustomActions(const AccessActions& a, const Strings& strings);
// An element's custom actions with where each goes: the node's own (iosCustomActions, its own
// node the target), then those of each collapsed-container ancestor up to the window root,
// nearest first (a container is no element, so its Menu, Expand and Collapse would otherwise be
// unreachable: a list's context menu above its rows). An ancestor's are named "<its name>: Menu"
// (and so on; AccessActionOf), or plainly when it has no name; their target is the ancestor. Empty when `node`
// is not found.
struct IosCustomActionTarget {
    AccessAction action;
    AccessNodeId target;
    std::string name;
    bool operator==(const IosCustomActionTarget&) const = default;
};
std::vector<IosCustomActionTarget> iosCustomActionTargets(AccessNodeId node, const AccessLookup& lookup,
                                                          const Strings& strings);
std::vector<IosCustomActionTarget> iosCustomActionTargets(AccessTree& tree, AccessNodeId node,
                                                          const Strings& strings);

// A node rect (window layout units, AccessNode::rect) in the view's points, before
// UIAccessibilityConvertFrameToScreenCoordinates: each component times userScale. On iOS the
// window's units (Window::size) are points (dpiScale is the point-to-pixel ratio) and layout units
// are window units / userScale (context.hpp, "Units and scales"). A component that is not finite,
// or overflows, becomes 0; a scale that is not finite and positive counts as 1.
Rect iosPointRect(Rect layout, float userScale);

// The nodes VoiceOver just adjusted (accessibilityIncrement / accessibilityDecrement whose
// requestAccessibilityAction returned true). The action runs in the next update(), after
// VoiceOver already read the old accessibilityValue, so the flush that reports the node's
// ValueChanged (or NodeChanged) speaks the new value instead. A record is taken by that flush
// (a later change of the node is not spoken), and one that sees no change within kExpirySeconds
// of Context::time() (an adjustment at its limit) is dropped, so no unrelated change is spoken
// later. kExpirySeconds outlasts the ValueChanged throttle (0.5 s). Host thread.
class IosAdjustments {
public:
    static constexpr double kExpirySeconds = 1.0;
    // Records (or renews) `node`, adjusted at time `now`.
    void adjusted(AccessNodeId node, double now);
    // The recorded nodes with a ValueChanged or NodeChanged in `events`, in record order, each
    // removed; records older than kExpirySeconds at `now` are dropped too.
    std::vector<AccessNodeId> take(std::span<const AccessEvent> events, double now);
    std::size_t size() const { return records_.size(); }

private:
    struct Record {
        AccessNodeId node;
        double at;
    };
    std::vector<Record> records_;
};

// What one accessibility flush asks of the iOS side:
//   - rebuild: the windows whose element arrays are rebuilt, each once in first-seen order: those
//     of a TreeChanged (node {}: the window's root went, so its array empties) or ScreenChanged.
//     NodeChanged, ValueChanged and FocusChanged rebuild nothing (the getters read the live tree).
//   - screenChanged: a ScreenChanged arrived (UIAccessibilityScreenChangedNotification);
//     layoutChanged: a TreeChanged did and no ScreenChanged (UIAccessibilityLayoutChanged-
//     Notification; the screen change says more).
//   - announcements: the indexes of the Announcement events with a text, in order
//     (UIAccessibilityAnnouncementNotification each).
//   - speakValues: with `adjusted`, the nodes it gives up for these events (IosAdjustments::take
//     at `now`), whose new value is spoken (an announcement of the node's value).
struct IosFlushPlan {
    std::vector<WindowId> rebuild;
    bool screenChanged = false, layoutChanged = false;
    std::vector<std::size_t> announcements;
    std::vector<AccessNodeId> speakValues;
};
IosFlushPlan iosFlushPlan(std::span<const AccessEvent> events, IosAdjustments* adjusted = nullptr, double now = 0);

// ---- Ids ----

// Android's virtual view ids for one window's nodes: a stable positive int per live node, never 0
// or -1 (View.NO_ID, HOST_VIEW_ID), and never reused while the node it was given to is live.
// Ids are handed out in increasing order and wrap at INT_MAX (skipping live ones). One map per
// window (each window is one host view). Host thread only.
class AccessIdMap {
public:
    // The node's id; assigns one on first use. Marks the node seen in the current pass.
    int idFor(AccessNodeId id);
    std::optional<AccessNodeId> nodeFor(int virtualId) const;
    // The node's id when it has one, without assigning.
    std::optional<int> find(AccessNodeId id) const;
    void forget(AccessNodeId id);
    // A pass (buildSnapshot): beginPass, then idFor for every live node, then endPass forgets
    // every node idFor did not see since beginPass (the nodes that vanished).
    void beginPass() { ++pass_; }
    void endPass();
    std::size_t size() const { return ids_.size(); }
    // Tests: the next id to try (wrapping is otherwise 2^31 assignments away).
    void setNextForTesting(int next) { next_ = next; }

private:
    struct Entry {
        int id;
        std::uint64_t pass;
    };
    std::map<AccessNodeId, Entry> ids_;
    std::map<int, AccessNodeId> nodes_;
    int next_ = 1;
    std::uint64_t pass_ = 0;
};

// ---- Text and ranges ----

// The UTF-16 offset (Java String, NSString index) of a UTF-8 byte offset into `utf8`. A negative
// offset gives -1 (no selection); one past the end is clamped to the end; one inside a code point
// counts from that code point's start. A 4-byte sequence is two UTF-16 units; a byte that does not
// start a valid sequence counts as one unit (it becomes one U+FFFD).
int utf16Offset(std::string_view utf8, int byteOffset);
// The inverse: the UTF-8 byte offset of a UTF-16 offset (SetSelection's arguments from Android or
// iOS). Negative gives -1; past the end the end; inside a surrogate pair the pair's code point's
// first byte.
int utf8Offset(std::string_view utf8, int utf16Offset);
// The UTF-16 text of `utf8` (a Java String through JNI NewString, never NewStringUTF, which takes
// Modified UTF-8 and aborts under CheckJNI on anything else). A byte that does not start a valid
// sequence becomes one U+FFFD, exactly as the offsets above count it, so
// utf16Of(s).size() == utf16Offset(s, s.size()).
std::u16string utf16Of(std::string_view utf8);
// The UTF-8 text of `utf16` (a Java String's chars, from JNI GetStringChars): a lone surrogate
// becomes U+FFFD.
std::string utf8Of(std::u16string_view utf16);

// The range with every value finite and within float (Android's RangeInfo takes floats, iOS's
// values are formatted from it): a min that is NaN or below -FLT_MAX becomes -FLT_MAX (so -inf
// does), a max that is NaN or above FLT_MAX becomes FLT_MAX (so +inf does), a max below the min
// becomes the min, `now` is clamped into [min, max] (NaN gives min), and a step that is NaN or
// not positive becomes 0 (one above FLT_MAX, +inf included, becomes FLT_MAX).
AccessRange floatSafeRange(AccessRange r);

}  // namespace wb::native::detail
