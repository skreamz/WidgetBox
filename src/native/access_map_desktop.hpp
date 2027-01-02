// The pure mappings of the desktop accessibility bridges (Layer 4f): AccessRole, AccessInfo and
// AccessAction to Windows UI Automation, Linux AT-SPI and macOS NSAccessibility. No OS call and no
// OS header (the constants are written out here; the bridge files static_assert them against the
// real headers); compiled and tested on every platform.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <widgetbox/accessibility.hpp>
#include <widgetbox/strings.hpp>

namespace wb::native::detail {

// The value of a node as a desktop client reads and edits it (UIA's Value, AT-SPI's EditableText,
// AXValue): info.editText when there is one, else info.value, except that a row, item or cell that
// offers SetText and has no value gives its name. That is its text, and what a SetText replaces.
// An empty text field stays empty, whatever its name. The core's description keeps the value empty, or a reader that says name and
// value would say the text twice. A view into `info`.
std::string_view editableValue(const AccessInfo& info);

// ---- UI Automation ----

// UIA_*ControlTypeId.
namespace uia {
inline constexpr int kButton = 50000, kCheckBox = 50002, kComboBox = 50003, kEdit = 50004,
    kHyperlink = 50005, kImage = 50006, kListItem = 50007, kList = 50008, kMenu = 50009, kMenuBar = 50010,
    kMenuItem = 50011,
    kProgressBar = 50012, kRadioButton = 50013, kSlider = 50015, kSpinner = 50016, kTab = 50018,
    kTabItem = 50019, kText = 50020, kToolBar = 50021, kToolTip = 50022, kTree = 50023, kTreeItem = 50024,
    kCustom = 50025, kGroup = 50026, kDataGrid = 50028, kDataItem = 50029, kWindow = 50032, kPane = 50033,
    kHeaderItem = 50035, kTable = 50036, kSeparator = 50038;
}  // namespace uia

int uiaControlType(AccessRole r);
// The LocalizedControlType text for the roles UIA has no type for, else empty:
// Cell "cell", Splitter "splitter", Status "status", Alert "alert", Switch "toggle switch" (a
// Button with the Toggle pattern, as the Windows ToggleSwitch reports); each from `strings`
// (AccessTypeCell...). A view into `strings`.
std::string_view uiaLocalizedType(AccessRole r, const Strings& strings);

struct UiaPatterns {
    bool invoke = false, toggle = false, value = false, rangeValue = false, expandCollapse = false,
         selectionItem = false, scroll = false, text = false, grid = false, gridItem = false;
    bool operator==(const UiaPatterns&) const = default;
};
// Value and RangeValue both for a node with a range and a text for its value (a slider's "Medium").
UiaPatterns uiaPatterns(const AccessInfo& info);
// The property that tells a change of a node's value, one per change: Number is RangeValue.Value, Text
// is Value.Value. `before` is the node as last seen, null when unknown.
// - Without a range: Text. With one: Number, except Text where only the value's text changed.
// - A node with SetText and a range (a number field) always tells its number.
// - Number too when nothing differs: an event that waited for the value throttle, whose change was
//   already seen with another event.
enum class UiaValueChange : std::uint8_t { Number, Text };
UiaValueChange uiaValueChange(const AccessInfo& now, const AccessInfo* before);
// UIA ToggleState: 0 off, 1 on, 2 indeterminate. ExpandCollapseState: 0 collapsed, 1 expanded, 3 leaf.
int uiaToggleState(const AccessStates& s);
int uiaExpandCollapseState(const AccessStates& s);
// LiveSetting: 0 off, 1 polite, 2 assertive.
int uiaLiveSetting(AccessLive l);
// HeadingLevel: HeadingLevel1 (80051) to HeadingLevel9 (80059) for a Heading with a level, else 0 (the
// property is then left unset, which UIA reads as HeadingLevel_None, 80050).
int uiaHeadingLevel(const AccessInfo& info);

// ---- AT-SPI ----

// AtspiRole values, verbatim from at-spi2-core's atspi-constants.h (enum order). Switch is
// TOGGLE_BUTTON (62, "toggle button"), not ATSPI_ROLE_SWITCH (130), which only at-spi2-core 2.56
// and later know.
std::uint32_t atspiRole(AccessRole r);
// GetRoleName: "push button", "check box", ...
std::string_view atspiRoleName(AccessRole r);
// The role of a node as the bridges report it (they call these, not the AccessRole overloads): a
// TextField with states.password is PASSWORD_TEXT (40) and "password text", a Button with
// states.checkable is TOGGLE_BUTTON (62) and "toggle button"; every other node is the
// AccessRole's.
std::uint32_t atspiRole(const AccessInfo& info);
std::string_view atspiRoleName(const AccessInfo& info);
// GetLocalizedRoleName: the same, in the language of `strings` (AccessRolePanel...).
const std::string& atspiLocalizedRoleName(const AccessInfo& info, const Strings& strings);
// Strings::language() as the Locale AT-SPI reports, a POSIX name: "pt-BR" is "pt_BR", "sr-Latn-RS"
// "sr_RS@latin". Empty (unknown) for "en", which is what stands there when nothing was set, and for
// what is no language tag. An app whose texts are English on purpose says "en-US" or "en-GB".
std::string atspiLocale(std::string_view language);

// AtspiStateType values (the bit positions of GetState).
namespace atspi_state {
inline constexpr unsigned kActive = 1, kChecked = 4, kCollapsed = 5, kEditable = 7, kEnabled = 8,
    kExpandable = 9, kExpanded = 10, kFocusable = 11, kFocused = 12, kModal = 16, kMultiLine = 17,
    kSelectable = 22, kSelected = 23, kSensitive = 24, kShowing = 25, kSingleLine = 26, kVisible = 30,
    kIndeterminate = 32, kInvalidEntry = 36, kCheckable = 41, kReadOnly = 43;
}  // namespace atspi_state

// Whether a node is EDITABLE for AT-SPI: a client may write the text it can read (shownTextActions).
bool atspiEditable(const AccessInfo& info);

// GetState: two uint32 words, a bit per AtspiStateType.
std::array<std::uint32_t, 2> atspiStates(const AccessInfo& info, bool showing);
// GetInterfaces: always "org.a11y.atspi.Accessible" and "org.a11y.atspi.Component"; plus Action when
// any action maps (atspiActions), Value with a range, Text for TextField, TextArea and SpinButton
// (always) and for Text, Status, Heading or Link with a value or name, and EditableText with SetText (but not
// where that replaces a text the client cannot read, shownTextActions). In that order.
std::vector<std::string_view> atspiInterfaces(const AccessInfo& info);

struct AtspiActionEntry {
    AccessAction action;
    std::string_view name;  // GetName: never translated
    StringId localized;     // GetLocalizedName's text
};
// The node's actions in this order and these names: Activate "click", Focus "focus", Increment
// "increment", Decrement "decrement", Expand "expand", Collapse "collapse", ShowMenu "showmenu",
// ScrollForward "scroll forward", ScrollBackward "scroll backward", Dismiss "dismiss", Refresh
// "refresh", Edit "edit". SetText and SetSelection go through EditableText and Text instead.
std::vector<AtspiActionEntry> atspiActions(const AccessActions& a);

// ---- macOS ----

// An empty subrole means none.
struct MacRole {
    std::string_view role, subrole;
    bool operator==(const MacRole&) const = default;
};
MacRole macRole(const AccessNode& n);  // n.children decides ListItem; states.password a TextField's subrole;
                                       // states.checkable makes a Button AXCheckBox/AXToggle; a Switch is
                                       // AXCheckBox/AXSwitch

}  // namespace wb::native::detail
