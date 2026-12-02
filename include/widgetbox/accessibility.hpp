#pragma once

// The accessibility model (Layer 4e): what a widget tells a screen reader about itself. Pure
// data and logic, no OS calls. A widget describes itself through Widget::describeAccessibility
// (and, for a view whose items are not widgets, its accessibility parts); the app can override
// the name, description and role with Widget::setAccessibleName, setAccessibleDescription and
// setAccessibleRole, and hide a subtree with setAccessibilityHidden.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "widgetbox/widget.hpp"

namespace wb {

// What a node is, for a screen reader. Separate from wb::Role, which the widgets' own logic reads.
enum class AccessRole : std::uint8_t {
    Generic, Group, Text, Button, Checkbox, Radio, Slider, SpinButton, ProgressBar, TextField,
    TextArea, ComboBox, List, ListItem, Tree, TreeItem, Table, Row, Cell, ColumnHeader, Grid,
    TabList, Tab, TabPanel, Menu, MenuBar, MenuItem, Toolbar, Separator, Image, Dialog, Alert,
    Status, ScrollArea, Splitter, Window, Tooltip
};

// What a screen reader can ask a node to do.
enum class AccessAction : std::uint8_t {
    Activate, Increment, Decrement, ScrollForward, ScrollBackward, Expand, Collapse, SetText,
    SetSelection, Focus, ShowMenu, Dismiss
};

// How a change of a node's name or value is announced.
enum class AccessLive : std::uint8_t { Off, Polite, Assertive };

// A struct of flags, not a bit mask: WidgetState's unscoped Disabled, Focused and Checked live
// in namespace wb.
struct AccessStates {
    bool disabled = false, focusable = false, focused = false, checkable = false, checked = false,
         mixed = false, selectable = false, selected = false, expandable = false, expanded = false,
         readOnly = false, modal = false, password = false, multiline = false;
    bool operator==(const AccessStates&) const = default;
};

// A set of AccessActions, one bit each.
struct AccessActions {
    std::uint16_t bits = 0;
    void add(AccessAction a);
    bool has(AccessAction a) const;
    bool operator==(const AccessActions&) const = default;
};

// A ranged value (a slider, a progress bar, a spin button).
struct AccessRange {
    double min = 0, max = 0, now = 0, step = 0;
    bool operator==(const AccessRange&) const = default;
};

// An action's arguments: the text of SetText, the offsets of SetSelection (UTF-8 bytes).
struct AccessArgs {
    std::string text;
    int selectionStart = 0, selectionEnd = 0;
};

// One node's description. value: the spoken value text. Selection offsets are UTF-8 byte offsets
// into value; bridges convert. Collection fields are -1 when unknown or not applicable.
struct AccessInfo {
    AccessRole role = AccessRole::Generic;
    std::string name, description, value;
    std::optional<AccessRange> range;
    AccessStates states;
    AccessActions actions;
    AccessLive live = AccessLive::Off;
    int selectionStart = -1, selectionEnd = -1;
    int rowCount = -1, columnCount = -1, rowIndex = -1, columnIndex = -1, level = -1;
    bool operator==(const AccessInfo&) const = default;
};

// A node: a widget (its serial) and a part. part 0 is the widget itself; part i + 1 is the
// widget's accessibility part i.
struct AccessNodeId {
    std::uint64_t widget = 0;
    std::uint32_t part = 0;
    auto operator<=>(const AccessNodeId&) const = default;
};

// The accessibility role a widget of wb::Role r has by default (Widget::describeAccessibility).
// Role::Generic and any Role without a mapping give AccessRole::Generic.
AccessRole defaultAccessRole(Role r);
// The enumerator's name ("Button", "TextField", ...), for dumps and tests.
std::string_view accessRoleName(AccessRole r);

namespace detail {
// A widget's app-set overrides (Widget::setAccessibleName, ...), allocated on the first set.
// An empty name or description is not an override.
struct AccessOverrides {
    std::string name, description;
    std::optional<AccessRole> role;
};
}  // namespace detail

}  // namespace wb
