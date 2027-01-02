// The pure desktop accessibility mappings (access_map_desktop.hpp).
#include "access_map_desktop.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "access_map.hpp"

namespace wb::native::detail {

int uiaControlType(AccessRole r) {
    switch (r) {
        case AccessRole::Generic: return uia::kCustom;
        case AccessRole::Group: return uia::kGroup;
        case AccessRole::Text: return uia::kText;
        case AccessRole::Button: return uia::kButton;
        case AccessRole::Checkbox: return uia::kCheckBox;
        case AccessRole::Radio: return uia::kRadioButton;
        case AccessRole::Slider: return uia::kSlider;
        case AccessRole::SpinButton: return uia::kSpinner;
        case AccessRole::ProgressBar: return uia::kProgressBar;
        case AccessRole::TextField: return uia::kEdit;
        case AccessRole::TextArea: return uia::kEdit;
        case AccessRole::ComboBox: return uia::kComboBox;
        case AccessRole::List: return uia::kList;
        case AccessRole::ListItem: return uia::kListItem;
        case AccessRole::Tree: return uia::kTree;
        case AccessRole::TreeItem: return uia::kTreeItem;
        case AccessRole::Table: return uia::kTable;
        case AccessRole::Row: return uia::kDataItem;
        case AccessRole::Cell: return uia::kCustom;
        case AccessRole::ColumnHeader: return uia::kHeaderItem;
        case AccessRole::Grid: return uia::kDataGrid;
        case AccessRole::TabList: return uia::kTab;
        case AccessRole::Tab: return uia::kTabItem;
        case AccessRole::TabPanel: return uia::kPane;
        case AccessRole::Menu: return uia::kMenu;
        case AccessRole::MenuBar: return uia::kMenuBar;
        case AccessRole::MenuItem: return uia::kMenuItem;
        case AccessRole::Toolbar: return uia::kToolBar;
        case AccessRole::Separator: return uia::kSeparator;
        case AccessRole::Image: return uia::kImage;
        case AccessRole::Dialog: return uia::kWindow;
        case AccessRole::Alert: return uia::kText;
        case AccessRole::Status: return uia::kText;
        case AccessRole::ScrollArea: return uia::kPane;
        case AccessRole::Splitter: return uia::kPane;
        case AccessRole::Window: return uia::kWindow;
        case AccessRole::Tooltip: return uia::kToolTip;
        // The Windows ToggleSwitch: a Button with the Toggle pattern, "toggle switch".
        case AccessRole::Switch: return uia::kButton;
        case AccessRole::Heading: return uia::kText;  // its level: uiaHeadingLevel
        case AccessRole::Link: return uia::kHyperlink;
    }
    return uia::kCustom;
}

std::string_view uiaLocalizedType(AccessRole r, const Strings& strings) {
    switch (r) {
        case AccessRole::Cell: return strings.get(StringId::AccessTypeCell);
        case AccessRole::Splitter: return strings.get(StringId::AccessTypeSplitter);
        case AccessRole::Status: return strings.get(StringId::AccessTypeStatus);
        case AccessRole::Alert: return strings.get(StringId::AccessTypeAlert);
        case AccessRole::Switch: return strings.get(StringId::AccessTypeSwitch);
        default: return {};
    }
}

std::string_view editableValue(const AccessInfo& info) {
    if (info.editText) return *info.editText;
    const AccessRole r = info.role;
    const bool item = r == AccessRole::ListItem || r == AccessRole::TreeItem || r == AccessRole::Row ||
                      r == AccessRole::Cell;
    return item && info.value.empty() && info.actions.has(AccessAction::SetText) ? info.name : info.value;
}

UiaPatterns uiaPatterns(const AccessInfo& info) {
    const AccessStates& s = info.states;
    const AccessActions& a = info.actions;
    UiaPatterns p;
    p.invoke = a.has(AccessAction::Activate) && !s.checkable && !s.selectable;
    p.toggle = s.checkable;
    p.selectionItem = s.selectable;
    p.value = a.has(AccessAction::SetText) || !info.value.empty();
    p.rangeValue = info.range.has_value();
    p.expandCollapse = a.has(AccessAction::Expand) || a.has(AccessAction::Collapse) || s.expandable;
    p.scroll = a.has(AccessAction::ScrollForward) || a.has(AccessAction::ScrollBackward);
    const bool textRole = info.role == AccessRole::TextField || info.role == AccessRole::TextArea ||
                          info.role == AccessRole::SpinButton;
    p.text = textRole && (a.has(AccessAction::SetText) || a.has(AccessAction::SetSelection) ||
                          (s.readOnly && !info.value.empty()));
    p.grid = info.rowCount >= 0 && info.columnCount >= 0;
    p.gridItem = info.rowIndex >= 0;
    return p;
}

UiaValueChange uiaValueChange(const AccessInfo& now, const AccessInfo* before) {
    if (!now.range) return UiaValueChange::Text;
    const bool textAlone = before && before->range && before->range->now == now.range->now &&
                           editableValue(*before) != editableValue(now);
    return textAlone && !now.actions.has(AccessAction::SetText) && uiaPatterns(now).value ? UiaValueChange::Text
                                                                                         : UiaValueChange::Number;
}

int uiaToggleState(const AccessStates& s) {
    if (s.mixed) return 2;
    return s.checked ? 1 : 0;
}

int uiaExpandCollapseState(const AccessStates& s) {
    if (!s.expandable) return 3;
    return s.expanded ? 1 : 0;
}

int uiaLiveSetting(AccessLive l) {
    switch (l) {
        case AccessLive::Off: return 0;
        case AccessLive::Polite: return 1;
        case AccessLive::Assertive: return 2;
    }
    return 0;
}

int uiaHeadingLevel(const AccessInfo& info) {
    const int level = headingLevel(info);
    return level > 0 ? 80050 + level : 0;
}

// ---- AT-SPI ----

std::uint32_t atspiRole(AccessRole r) {
    switch (r) {
        case AccessRole::Generic: return 39;
        case AccessRole::Group: return 39;
        case AccessRole::Text: return 29;
        case AccessRole::Button: return 43;
        case AccessRole::Checkbox: return 7;
        case AccessRole::Radio: return 44;
        case AccessRole::Slider: return 51;
        case AccessRole::SpinButton: return 52;
        case AccessRole::ProgressBar: return 42;
        case AccessRole::TextField: return 79;
        case AccessRole::TextArea: return 61;
        case AccessRole::ComboBox: return 11;
        case AccessRole::List: return 31;
        case AccessRole::ListItem: return 32;
        case AccessRole::Tree: return 65;
        case AccessRole::TreeItem: return 91;
        case AccessRole::Table: return 55;
        case AccessRole::Row: return 90;
        case AccessRole::Cell: return 56;
        case AccessRole::ColumnHeader: return 10;
        case AccessRole::Grid: return 55;
        case AccessRole::TabList: return 38;
        case AccessRole::Tab: return 37;
        case AccessRole::TabPanel: return 39;
        case AccessRole::Menu: return 33;
        case AccessRole::MenuBar: return 34;
        case AccessRole::MenuItem: return 35;
        case AccessRole::Toolbar: return 63;
        case AccessRole::Separator: return 50;
        case AccessRole::Image: return 27;
        case AccessRole::Dialog: return 16;
        case AccessRole::Alert: return 2;
        case AccessRole::Status: return 54;
        case AccessRole::ScrollArea: return 49;
        case AccessRole::Splitter: return 53;
        case AccessRole::Window: return 23;
        case AccessRole::Tooltip: return 64;
        // TOGGLE_BUTTON, not ATSPI_ROLE_SWITCH (130): that arrived in at-spi2-core 2.56, and
        // the older desktops still in wide use (Ubuntu 24.04, Debian 12, RHEL 9) would not
        // speak a role they do not know, nor its on/off state.
        case AccessRole::Switch: return 62;
        case AccessRole::Heading: return 83;
        case AccessRole::Link: return 88;
    }
    return 39;
}

std::string_view atspiRoleName(AccessRole r) {
    switch (r) {
        case AccessRole::Generic: return "panel";
        case AccessRole::Group: return "panel";
        case AccessRole::Text: return "label";
        case AccessRole::Button: return "push button";
        case AccessRole::Checkbox: return "check box";
        case AccessRole::Radio: return "radio button";
        case AccessRole::Slider: return "slider";
        case AccessRole::SpinButton: return "spin button";
        case AccessRole::ProgressBar: return "progress bar";
        case AccessRole::TextField: return "entry";
        case AccessRole::TextArea: return "text";
        case AccessRole::ComboBox: return "combo box";
        case AccessRole::List: return "list";
        case AccessRole::ListItem: return "list item";
        case AccessRole::Tree: return "tree";
        case AccessRole::TreeItem: return "tree item";
        case AccessRole::Table: return "table";
        case AccessRole::Row: return "table row";
        case AccessRole::Cell: return "table cell";
        case AccessRole::ColumnHeader: return "column header";
        case AccessRole::Grid: return "table";
        case AccessRole::TabList: return "page tab list";
        case AccessRole::Tab: return "page tab";
        case AccessRole::TabPanel: return "panel";
        case AccessRole::Menu: return "menu";
        case AccessRole::MenuBar: return "menu bar";
        case AccessRole::MenuItem: return "menu item";
        case AccessRole::Toolbar: return "tool bar";
        case AccessRole::Separator: return "separator";
        case AccessRole::Image: return "image";
        case AccessRole::Dialog: return "dialog";
        case AccessRole::Alert: return "alert";
        case AccessRole::Status: return "status bar";
        case AccessRole::ScrollArea: return "scroll pane";
        case AccessRole::Splitter: return "split pane";
        case AccessRole::Window: return "frame";
        case AccessRole::Tooltip: return "tool tip";
        case AccessRole::Switch: return "toggle button";  // see atspiRole
        case AccessRole::Heading: return "heading";
        case AccessRole::Link: return "link";
    }
    return "panel";
}

std::uint32_t atspiRole(const AccessInfo& info) {
    if (info.role == AccessRole::TextField && info.states.password) return 40;
    if (info.role == AccessRole::Button && info.states.checkable) return 62;  // TOGGLE_BUTTON
    return atspiRole(info.role);
}

std::string_view atspiRoleName(const AccessInfo& info) {
    if (info.role == AccessRole::TextField && info.states.password) return "password text";
    if (info.role == AccessRole::Button && info.states.checkable) return "toggle button";
    return atspiRoleName(info.role);
}

namespace {

// The text beside atspiRoleName's.
StringId atspiRoleText(AccessRole r) {
    switch (r) {
        case AccessRole::Generic: return StringId::AccessRolePanel;
        case AccessRole::Group: return StringId::AccessRolePanel;
        case AccessRole::Text: return StringId::AccessRoleLabel;
        case AccessRole::Button: return StringId::AccessRolePushButton;
        case AccessRole::Checkbox: return StringId::AccessRoleCheckBox;
        case AccessRole::Radio: return StringId::AccessRoleRadioButton;
        case AccessRole::Slider: return StringId::AccessRoleSlider;
        case AccessRole::SpinButton: return StringId::AccessRoleSpinButton;
        case AccessRole::ProgressBar: return StringId::AccessRoleProgressBar;
        case AccessRole::TextField: return StringId::AccessRoleEntry;
        case AccessRole::TextArea: return StringId::AccessRoleText;
        case AccessRole::ComboBox: return StringId::AccessRoleComboBox;
        case AccessRole::List: return StringId::AccessRoleList;
        case AccessRole::ListItem: return StringId::AccessRoleListItem;
        case AccessRole::Tree: return StringId::AccessRoleTree;
        case AccessRole::TreeItem: return StringId::AccessRoleTreeItem;
        case AccessRole::Table: return StringId::AccessRoleTable;
        case AccessRole::Row: return StringId::AccessRoleTableRow;
        case AccessRole::Cell: return StringId::AccessRoleTableCell;
        case AccessRole::ColumnHeader: return StringId::AccessRoleColumnHeader;
        case AccessRole::Grid: return StringId::AccessRoleTable;
        case AccessRole::TabList: return StringId::AccessRolePageTabList;
        case AccessRole::Tab: return StringId::AccessRolePageTab;
        case AccessRole::TabPanel: return StringId::AccessRolePanel;
        case AccessRole::Menu: return StringId::AccessRoleMenu;
        case AccessRole::MenuBar: return StringId::AccessRoleMenuBar;
        case AccessRole::MenuItem: return StringId::AccessRoleMenuItem;
        case AccessRole::Toolbar: return StringId::AccessRoleToolBar;
        case AccessRole::Separator: return StringId::AccessRoleSeparator;
        case AccessRole::Image: return StringId::AccessRoleImage;
        case AccessRole::Dialog: return StringId::AccessRoleDialog;
        case AccessRole::Alert: return StringId::AccessRoleAlert;
        case AccessRole::Status: return StringId::AccessRoleStatusBar;
        case AccessRole::ScrollArea: return StringId::AccessRoleScrollPane;
        case AccessRole::Splitter: return StringId::AccessRoleSplitPane;
        case AccessRole::Window: return StringId::AccessRoleFrame;
        case AccessRole::Tooltip: return StringId::AccessRoleToolTip;
        case AccessRole::Switch: return StringId::AccessRoleToggleButton;
        case AccessRole::Heading: return StringId::AccessRoleHeading;
        case AccessRole::Link: return StringId::AccessRoleLink;
    }
    return StringId::AccessRolePanel;
}

}  // namespace

const std::string& atspiLocalizedRoleName(const AccessInfo& info, const Strings& strings) {
    if (info.role == AccessRole::TextField && info.states.password)
        return strings.get(StringId::AccessRolePasswordText);
    if (info.role == AccessRole::Button && info.states.checkable) return strings.get(StringId::AccessRoleToggleButton);
    return strings.get(atspiRoleText(info.role));
}

std::string atspiLocale(std::string_view language) {
    if (language == "en") return {};  // nothing set
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    const auto isLetter = [&lower](char c) { return lower(c) >= 'a' && lower(c) <= 'z'; };
    const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
    std::string name, region, script;
    std::string_view rest = language.substr(0, language.find_first_of(".@"));  // "pl_PL.UTF-8"
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find_first_of("-_"), rest.size());
        std::string part(rest.substr(0, end));
        rest.remove_prefix(std::min(end + 1, rest.size()));
        for (char& c : part) c = lower(c);
        const bool letters = std::all_of(part.begin(), part.end(), isLetter);
        if (name.empty()) {
            if (!letters || part.size() < 2 || part.size() > 8) return {};
            name = std::move(part);
        } else if (part.size() < 2) {
            break;  // an extension or private use: the rest is no part of a locale
        } else if (region.empty() && ((letters && part.size() == 2) ||
                                      (part.size() == 3 && std::all_of(part.begin(), part.end(), isDigit)))) {
            for (char& c : part)
                if (isLetter(c)) c = static_cast<char>(c - 'a' + 'A');
            region = std::move(part);
        } else if (script.empty() && region.empty() && letters && part.size() == 4) {
            script = std::move(part);
        }
    }
    // Chinese has its script in the region.
    if (region.empty() && name == "zh" && script == "hant") region = "TW";
    if (region.empty() && name == "zh" && script == "hans") region = "CN";
    if (!region.empty()) name += "_" + region;
    if (script == "latn") name += "@latin";
    if (script == "cyrl") name += "@cyrillic";
    return name;
}

bool atspiEditable(const AccessInfo& info) {
    return shownTextActions(info).has(AccessAction::SetText) && !info.states.readOnly;
}

std::array<std::uint32_t, 2> atspiStates(const AccessInfo& info, bool showing) {
    std::array<std::uint32_t, 2> w{0, 0};
    auto set = [&w](unsigned bit, bool on) {
        if (on) w[bit / 32] |= std::uint32_t{1} << (bit % 32);
    };
    namespace st = atspi_state;
    const AccessStates& s = info.states;
    set(st::kEnabled, !s.disabled);
    set(st::kSensitive, !s.disabled);
    set(st::kVisible, true);
    set(st::kShowing, showing);
    set(st::kFocusable, s.focusable);
    set(st::kFocused, s.focused);
    set(st::kCheckable, s.checkable);
    set(st::kChecked, s.checked);
    set(st::kIndeterminate, s.mixed);
    set(st::kSelectable, s.selectable);
    set(st::kSelected, s.selected);
    set(st::kExpandable, s.expandable);
    set(st::kExpanded, s.expanded);
    set(st::kCollapsed, s.expandable && !s.expanded);
    set(st::kReadOnly, s.readOnly);
    set(st::kModal, s.modal);
    set(st::kEditable, atspiEditable(info));
    set(st::kMultiLine, s.multiline);
    set(st::kSingleLine, !s.multiline && info.role == AccessRole::TextField);
    set(st::kInvalidEntry, s.invalid);
    set(st::kActive, info.role == AccessRole::Window);
    return w;
}

std::vector<AtspiActionEntry> atspiActions(const AccessActions& a) {
    static constexpr AtspiActionEntry kAll[] = {
        {AccessAction::Activate, "click", StringId::AccessLinuxActionClick},
        {AccessAction::Focus, "focus", StringId::AccessLinuxActionFocus},
        {AccessAction::Increment, "increment", StringId::AccessLinuxActionIncrement},
        {AccessAction::Decrement, "decrement", StringId::AccessLinuxActionDecrement},
        {AccessAction::Expand, "expand", StringId::AccessLinuxActionExpand},
        {AccessAction::Collapse, "collapse", StringId::AccessLinuxActionCollapse},
        {AccessAction::ShowMenu, "showmenu", StringId::AccessLinuxActionShowMenu},
        {AccessAction::ScrollForward, "scroll forward", StringId::AccessLinuxActionScrollForward},
        {AccessAction::ScrollBackward, "scroll backward", StringId::AccessLinuxActionScrollBackward},
        {AccessAction::Dismiss, "dismiss", StringId::AccessLinuxActionDismiss},
        {AccessAction::Refresh, "refresh", StringId::AccessLinuxActionRefresh},
        {AccessAction::Edit, "edit", StringId::AccessLinuxActionEdit},
    };
    std::vector<AtspiActionEntry> out;
    for (const AtspiActionEntry& e : kAll)
        if (a.has(e.action)) out.push_back(e);
    return out;
}

std::vector<std::string_view> atspiInterfaces(const AccessInfo& info) {
    std::vector<std::string_view> out{"org.a11y.atspi.Accessible", "org.a11y.atspi.Component"};
    if (!atspiActions(info.actions).empty()) out.push_back("org.a11y.atspi.Action");
    if (info.range) out.push_back("org.a11y.atspi.Value");
    const AccessRole r = info.role;
    // The editable roles always (an empty, unnamed field still has a caret to report); a label,
    // status, heading or link only with something to read.
    const bool editableRole = r == AccessRole::TextField || r == AccessRole::TextArea || r == AccessRole::SpinButton;
    const bool labelRole = r == AccessRole::Text || r == AccessRole::Status || r == AccessRole::Heading ||
                           r == AccessRole::Link;
    if (editableRole || (labelRole && (!info.value.empty() || !info.name.empty())))
        out.push_back("org.a11y.atspi.Text");
    if (shownTextActions(info).has(AccessAction::SetText)) out.push_back("org.a11y.atspi.EditableText");
    return out;
}

// ---- macOS ----

MacRole macRole(const AccessNode& n) {
    switch (n.info.role) {
        case AccessRole::Generic: return {"AXGroup", {}};
        case AccessRole::Group: return {"AXGroup", {}};
        case AccessRole::Text: return {"AXStaticText", {}};
        // A checkable Button is AppKit's toggle button: a check box with the toggle subrole.
        case AccessRole::Button:
            return n.info.states.checkable ? MacRole{"AXCheckBox", "AXToggle"} : MacRole{"AXButton", {}};
        case AccessRole::Checkbox: return {"AXCheckBox", {}};
        case AccessRole::Radio: return {"AXRadioButton", {}};
        case AccessRole::Slider: return {"AXSlider", {}};
        case AccessRole::SpinButton: return {"AXIncrementor", {}};
        case AccessRole::ProgressBar: return {"AXProgressIndicator", {}};
        case AccessRole::TextField:
            return {"AXTextField", n.info.states.password ? std::string_view{"AXSecureTextField"} : std::string_view{}};
        case AccessRole::TextArea: return {"AXTextArea", {}};
        case AccessRole::ComboBox: return {"AXPopUpButton", {}};
        case AccessRole::List: return {"AXList", {}};
        case AccessRole::ListItem:
            return n.children.empty() ? MacRole{"AXStaticText", {}} : MacRole{"AXGroup", {}};
        case AccessRole::Tree: return {"AXOutline", {}};
        case AccessRole::TreeItem: return {"AXRow", "AXOutlineRow"};
        case AccessRole::Table: return {"AXTable", {}};
        case AccessRole::Row: return {"AXRow", "AXTableRow"};
        case AccessRole::Cell: return {"AXCell", {}};
        case AccessRole::ColumnHeader: return {"AXButton", "AXSortButton"};
        case AccessRole::Grid: return {"AXList", {}};
        case AccessRole::TabList: return {"AXTabGroup", {}};
        case AccessRole::Tab: return {"AXRadioButton", "AXTabButton"};
        case AccessRole::TabPanel: return {"AXGroup", {}};
        case AccessRole::Menu: return {"AXMenu", {}};
        case AccessRole::MenuBar: return {"AXMenuBar", {}};
        case AccessRole::MenuItem: return {"AXMenuItem", {}};
        case AccessRole::Toolbar: return {"AXToolbar", {}};
        case AccessRole::Separator: return {"AXSplitter", {}};
        case AccessRole::Image: return {"AXImage", {}};
        case AccessRole::Dialog: return {"AXGroup", "AXDialog"};
        case AccessRole::Alert: return {"AXGroup", "AXApplicationAlert"};
        case AccessRole::Status: return {"AXStaticText", "AXApplicationStatus"};
        case AccessRole::ScrollArea: return {"AXScrollArea", {}};
        case AccessRole::Splitter: return {"AXSplitter", {}};
        case AccessRole::Window: return {"AXGroup", {}};
        case AccessRole::Tooltip: return {"AXHelpTag", {}};
        case AccessRole::Switch: return {"AXCheckBox", "AXSwitch"};  // NSSwitch
        case AccessRole::Heading: return {"AXHeading", {}};  // its value is its level
        case AccessRole::Link: return {"AXLink", {}};
    }
    return {"AXGroup", {}};
}

}  // namespace wb::native::detail
