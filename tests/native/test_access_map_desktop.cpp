// The pure desktop accessibility mappings (access_map_desktop.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#ifdef WB_HAVE_ATSPI_CONSTANTS
#include <atspi/atspi-constants.h>
#endif

#include <widgetbox/accessibility.hpp>

#include "access_map_desktop.hpp"
#include "marked_strings.hpp"

using namespace wb;
namespace nd = wb::native::detail;

namespace {

const Strings kEnglish;

constexpr int kRoleCount = static_cast<int>(AccessRole::Link) + 1;

struct Row {
    AccessRole role;
    int uia;
    std::string_view uiaLocal;
    std::uint32_t atspi;
    std::string_view atspiName, macRole, macSub;
};

// Written by hand from the design's role table.
const Row kRows[] = {
    {AccessRole::Generic, 50025, "", 39, "panel", "AXGroup", ""},
    {AccessRole::Group, 50026, "", 39, "panel", "AXGroup", ""},
    {AccessRole::Text, 50020, "", 29, "label", "AXStaticText", ""},
    {AccessRole::Button, 50000, "", 43, "push button", "AXButton", ""},
    {AccessRole::Checkbox, 50002, "", 7, "check box", "AXCheckBox", ""},
    {AccessRole::Radio, 50013, "", 44, "radio button", "AXRadioButton", ""},
    {AccessRole::Slider, 50015, "", 51, "slider", "AXSlider", ""},
    {AccessRole::SpinButton, 50016, "", 52, "spin button", "AXIncrementor", ""},
    {AccessRole::ProgressBar, 50012, "", 42, "progress bar", "AXProgressIndicator", ""},
    {AccessRole::TextField, 50004, "", 79, "entry", "AXTextField", ""},
    {AccessRole::TextArea, 50004, "", 61, "text", "AXTextArea", ""},
    {AccessRole::ComboBox, 50003, "", 11, "combo box", "AXPopUpButton", ""},
    {AccessRole::List, 50008, "", 31, "list", "AXList", ""},
    {AccessRole::ListItem, 50007, "", 32, "list item", "AXStaticText", ""},
    {AccessRole::Tree, 50023, "", 65, "tree", "AXOutline", ""},
    {AccessRole::TreeItem, 50024, "", 91, "tree item", "AXRow", "AXOutlineRow"},
    {AccessRole::Table, 50036, "", 55, "table", "AXTable", ""},
    {AccessRole::Row, 50029, "", 90, "table row", "AXRow", "AXTableRow"},
    {AccessRole::Cell, 50025, "cell", 56, "table cell", "AXCell", ""},
    {AccessRole::ColumnHeader, 50035, "", 10, "column header", "AXButton", "AXSortButton"},
    {AccessRole::Grid, 50028, "", 55, "table", "AXList", ""},
    {AccessRole::TabList, 50018, "", 38, "page tab list", "AXTabGroup", ""},
    {AccessRole::Tab, 50019, "", 37, "page tab", "AXRadioButton", "AXTabButton"},
    {AccessRole::TabPanel, 50033, "", 39, "panel", "AXGroup", ""},
    {AccessRole::Menu, 50009, "", 33, "menu", "AXMenu", ""},
    {AccessRole::MenuBar, 50010, "", 34, "menu bar", "AXMenuBar", ""},
    {AccessRole::MenuItem, 50011, "", 35, "menu item", "AXMenuItem", ""},
    {AccessRole::Toolbar, 50021, "", 63, "tool bar", "AXToolbar", ""},
    {AccessRole::Separator, 50038, "", 50, "separator", "AXSplitter", ""},
    {AccessRole::Image, 50006, "", 27, "image", "AXImage", ""},
    {AccessRole::Dialog, 50032, "", 16, "dialog", "AXGroup", "AXDialog"},
    {AccessRole::Alert, 50020, "alert", 2, "alert", "AXGroup", "AXApplicationAlert"},
    {AccessRole::Status, 50020, "status", 54, "status bar", "AXStaticText", "AXApplicationStatus"},
    {AccessRole::ScrollArea, 50033, "", 49, "scroll pane", "AXScrollArea", ""},
    {AccessRole::Splitter, 50033, "splitter", 53, "split pane", "AXSplitter", ""},
    {AccessRole::Window, 50032, "", 23, "frame", "AXGroup", ""},
    {AccessRole::Tooltip, 50022, "", 64, "tool tip", "AXHelpTag", ""},
    {AccessRole::Switch, 50000, "toggle switch", 62, "toggle button", "AXCheckBox", "AXSwitch"},
    {AccessRole::Heading, 50020, "", 83, "heading", "AXHeading", ""},
    {AccessRole::Link, 50005, "", 88, "link", "AXLink", ""},
};

AccessNode nodeOf(AccessRole r) {
    AccessNode n;
    n.info.role = r;
    return n;
}

AccessActions actions(std::initializer_list<AccessAction> l) {
    AccessActions a;
    for (AccessAction x : l) a.add(x);
    return a;
}

bool bit(const std::array<std::uint32_t, 2>& w, unsigned b) { return (w[b / 32] >> (b % 32)) & 1u; }

}  // namespace

TEST_CASE("every role has a UIA type, an AT-SPI role and a macOS role") {
    static_assert(sizeof(kRows) / sizeof(kRows[0]) == kRoleCount);
    for (int i = 0; i < kRoleCount; ++i) {
        const Row& row = kRows[i];
        CAPTURE(i);
        REQUIRE(static_cast<int>(row.role) == i);
        CHECK(nd::uiaControlType(row.role) == row.uia);
        CHECK(nd::uiaLocalizedType(row.role, kEnglish) == row.uiaLocal);
        CHECK(nd::atspiRole(row.role) == row.atspi);
        CHECK(nd::atspiRoleName(row.role) == row.atspiName);
        // A ListItem without children (nodeOf) is a leaf.
        const nd::MacRole m = nd::macRole(nodeOf(row.role));
        CHECK(m.role == row.macRole);
        CHECK(m.subrole == row.macSub);
    }
}

TEST_CASE("role variations: password fields and list items with children") {
    AccessNode f = nodeOf(AccessRole::TextField);
    f.info.states.password = true;
    CHECK(nd::macRole(f) == nd::MacRole{"AXTextField", "AXSecureTextField"});
    AccessNode li = nodeOf(AccessRole::ListItem);
    li.children.push_back(AccessNodeId{1, 0});
    CHECK(nd::macRole(li) == nd::MacRole{"AXGroup", ""});
}

TEST_CASE("a Switch is a switch where the platform has one, and a toggle elsewhere") {
    AccessNode n = nodeOf(AccessRole::Switch);
    n.info.actions = actions({AccessAction::Activate});
    n.info.states.checkable = true;
    // macOS: NSSwitch's role and subrole.
    CHECK(nd::macRole(n) == nd::MacRole{"AXCheckBox", "AXSwitch"});
    // AT-SPI: a toggle button, as a checkable Button (ATSPI_ROLE_SWITCH is too new to rely on).
    CHECK(nd::atspiRole(n.info) == 62);
    CHECK(nd::atspiRoleName(n.info) == "toggle button");
    // UIA: a Button with the Toggle pattern (no Invoke) and the "toggle switch" localized type,
    // as the Windows ToggleSwitch reports.
    CHECK(nd::uiaControlType(n.info.role) == 50000);
    CHECK(nd::uiaLocalizedType(n.info.role, kEnglish) == "toggle switch");
    const nd::UiaPatterns p = nd::uiaPatterns(n.info);
    CHECK(p.toggle);
    CHECK_FALSE(p.invoke);
    CHECK(nd::uiaToggleState(n.info.states) == 0);
    n.info.states.checked = true;
    CHECK(nd::uiaToggleState(n.info.states) == 1);
    const auto st = nd::atspiStates(n.info, true);
    CHECK(bit(st, nd::atspi_state::kCheckable));
    CHECK(bit(st, nd::atspi_state::kChecked));
    // A checkable Button stays a toggle button: the two differ on macOS and UIA.
    AccessNode b = nodeOf(AccessRole::Button);
    b.info.states.checkable = true;
    CHECK(nd::macRole(b) != nd::macRole(n));
    CHECK(nd::uiaLocalizedType(b.info.role, kEnglish) != nd::uiaLocalizedType(n.info.role, kEnglish));
}

TEST_CASE("a checkable Button is a toggle button where the platform has one") {
    AccessNode n = nodeOf(AccessRole::Button);
    n.info.actions = actions({AccessAction::Activate});
    n.info.states.checkable = true;
    CHECK(nd::macRole(n) == nd::MacRole{"AXCheckBox", "AXToggle"});
    CHECK(nd::atspiRole(n.info) == 62);  // ATSPI_ROLE_TOGGLE_BUTTON
    CHECK(nd::atspiRoleName(n.info) == "toggle button");
    // UIA: a Button with the Toggle pattern (no Invoke) is a toggle button.
    CHECK(nd::uiaControlType(n.info.role) == 50000);
    const nd::UiaPatterns p = nd::uiaPatterns(n.info);
    CHECK(p.toggle);
    CHECK_FALSE(p.invoke);
    n.info.states.checked = true;
    CHECK(nd::uiaToggleState(n.info.states) == 1);
    CHECK(bit(nd::atspiStates(n.info, true), nd::atspi_state::kChecked));
    // A plain Button is a push button.
    n.info.states = {};
    CHECK(nd::macRole(n) == nd::MacRole{"AXButton", ""});
    CHECK(nd::atspiRole(n.info) == 43);
    CHECK(nd::atspiRoleName(n.info) == "push button");
}

TEST_CASE("AT-SPI role of an AccessInfo: a password field is password text") {
    AccessInfo f;
    f.role = AccessRole::TextField;
    CHECK(nd::atspiRole(f) == 79);
    CHECK(nd::atspiRoleName(f) == "entry");
    f.states.password = true;
    CHECK(nd::atspiRole(f) == 40);
    CHECK(nd::atspiRoleName(f) == "password text");
    AccessInfo a;
    a.role = AccessRole::TextArea;
    a.states.password = true;
    CHECK(nd::atspiRole(a) == 61);
    CHECK(nd::atspiRoleName(a) == "text");
    AccessInfo b;
    b.role = AccessRole::Button;
    b.states.password = true;
    CHECK(nd::atspiRole(b) == 43);
    CHECK(nd::atspiRoleName(b) == "push button");
}

TEST_CASE("AT-SPI Text interface for an empty, unnamed editable field") {
    const std::vector<std::string_view> want{"org.a11y.atspi.Accessible", "org.a11y.atspi.Component",
                                             "org.a11y.atspi.Text"};
    for (const AccessRole r : {AccessRole::TextField, AccessRole::TextArea, AccessRole::SpinButton}) {
        AccessInfo f;
        f.role = r;
        CHECK(nd::atspiInterfaces(f) == want);
    }
    // A label or status with nothing to read has none.
    for (const AccessRole r : {AccessRole::Text, AccessRole::Status}) {
        AccessInfo l;
        l.role = r;
        const std::vector<std::string_view> bare{"org.a11y.atspi.Accessible", "org.a11y.atspi.Component"};
        CHECK(nd::atspiInterfaces(l) == bare);
    }
}

TEST_CASE("AT-SPI Text interface for Status and SpinButton") {
    AccessInfo st;
    st.role = AccessRole::Status;
    st.name = "Ready";
    const std::vector<std::string_view> wantStatus{"org.a11y.atspi.Accessible", "org.a11y.atspi.Component",
                                                   "org.a11y.atspi.Text"};
    CHECK(nd::atspiInterfaces(st) == wantStatus);
    AccessInfo sp;
    sp.role = AccessRole::SpinButton;
    sp.value = "3";
    sp.actions = actions({AccessAction::SetText});
    const std::vector<std::string_view> wantSpin{"org.a11y.atspi.Accessible", "org.a11y.atspi.Component",
                                                 "org.a11y.atspi.Action", "org.a11y.atspi.Text",
                                                 "org.a11y.atspi.EditableText"};
    // SetText alone maps to no Action, so the Action interface is absent.
    const std::vector<std::string_view> wantSpinNoAction{"org.a11y.atspi.Accessible", "org.a11y.atspi.Component",
                                                         "org.a11y.atspi.Text", "org.a11y.atspi.EditableText"};
    CHECK(nd::atspiInterfaces(sp) == wantSpinNoAction);
    sp.actions.add(AccessAction::Focus);
    CHECK(nd::atspiInterfaces(sp) == wantSpin);
}

TEST_CASE("UIA toggle, expand-collapse and live values") {
    AccessStates s;
    CHECK(nd::uiaToggleState(s) == 0);
    s.checked = true;
    CHECK(nd::uiaToggleState(s) == 1);
    s.mixed = true;
    CHECK(nd::uiaToggleState(s) == 2);
    AccessStates e;
    CHECK(nd::uiaExpandCollapseState(e) == 3);
    e.expandable = true;
    CHECK(nd::uiaExpandCollapseState(e) == 0);
    e.expanded = true;
    CHECK(nd::uiaExpandCollapseState(e) == 1);
    CHECK(nd::uiaLiveSetting(AccessLive::Off) == 0);
    CHECK(nd::uiaLiveSetting(AccessLive::Polite) == 1);
    CHECK(nd::uiaLiveSetting(AccessLive::Assertive) == 2);
}

TEST_CASE("UIA patterns follow the actions and states") {
    SUBCASE("a checkbox toggles, it does not invoke") {
        AccessInfo i;
        i.role = AccessRole::Checkbox;
        i.states.checkable = true;
        i.actions = actions({AccessAction::Activate});
        nd::UiaPatterns want;
        want.toggle = true;
        CHECK(nd::uiaPatterns(i) == want);
    }
    SUBCASE("a button invokes") {
        AccessInfo i;
        i.role = AccessRole::Button;
        i.actions = actions({AccessAction::Activate});
        nd::UiaPatterns want;
        want.invoke = true;
        CHECK(nd::uiaPatterns(i) == want);
    }
    SUBCASE("a slider has a range value, and a value with a text") {
        AccessInfo i;
        i.role = AccessRole::Slider;
        i.actions = actions({AccessAction::Increment, AccessAction::Decrement});
        i.range = AccessRange{0, 10, 3, 1};
        nd::UiaPatterns want;
        want.rangeValue = true;
        CHECK(nd::uiaPatterns(i) == want);
        i.value = "Medium";
        want.value = true;
        CHECK(nd::uiaPatterns(i) == want);
    }
    SUBCASE("a text field has value and text") {
        AccessInfo i;
        i.role = AccessRole::TextField;
        i.actions = actions({AccessAction::SetText, AccessAction::SetSelection});
        nd::UiaPatterns want;
        want.value = true;
        want.text = true;
        CHECK(nd::uiaPatterns(i) == want);
    }
    SUBCASE("a read-only text area with a value has text") {
        AccessInfo i;
        i.role = AccessRole::TextArea;
        i.states.readOnly = true;
        i.value = "x";
        nd::UiaPatterns want;
        want.value = true;
        want.text = true;
        CHECK(nd::uiaPatterns(i) == want);
    }
    SUBCASE("a row with an index is a grid item") {
        AccessInfo i;
        i.role = AccessRole::Row;
        i.rowIndex = 2;
        nd::UiaPatterns want;
        want.gridItem = true;
        CHECK(nd::uiaPatterns(i) == want);
    }
    SUBCASE("a grid with counts") {
        AccessInfo i;
        i.role = AccessRole::Grid;
        i.rowCount = 3;
        i.columnCount = 0;
        nd::UiaPatterns want;
        want.grid = true;
        CHECK(nd::uiaPatterns(i) == want);
    }
    SUBCASE("a list scrolls") {
        AccessInfo i;
        i.role = AccessRole::List;
        i.actions = actions({AccessAction::ScrollForward});
        nd::UiaPatterns want;
        want.scroll = true;
        CHECK(nd::uiaPatterns(i) == want);
    }
    SUBCASE("a selectable item and an expandable one") {
        AccessInfo i;
        i.role = AccessRole::TreeItem;
        i.states.selectable = true;
        i.states.expandable = true;
        i.actions = actions({AccessAction::Activate});
        nd::UiaPatterns want;
        want.selectionItem = true;
        want.expandCollapse = true;
        CHECK(nd::uiaPatterns(i) == want);
    }
}

TEST_CASE("UIA: a value's change raises one property") {
    using nd::UiaValueChange;
    AccessInfo was;
    was.role = AccessRole::Slider;
    was.actions = actions({AccessAction::Increment, AccessAction::Decrement});
    was.range = AccessRange{0, 2, 1, 1};
    was.value = "Medium";
    AccessInfo now = was;
    SUBCASE("the number moved, its text with it") {
        now.range->now = 2;
        now.value = "High";
        CHECK(nd::uiaValueChange(now, &was) == UiaValueChange::Number);
    }
    SUBCASE("only the text changed") {
        now.value = "Mittel";
        CHECK(nd::uiaValueChange(now, &was) == UiaValueChange::Text);
    }
    SUBCASE("the text went, and the Value pattern with it") {
        now.value.clear();
        CHECK(nd::uiaValueChange(now, &was) == UiaValueChange::Number);
    }
    SUBCASE("nothing to compare with") {
        CHECK(nd::uiaValueChange(now, nullptr) == UiaValueChange::Number);
        CHECK(nd::uiaValueChange(now, &was) == UiaValueChange::Number);  // seen already: throttled
    }
    SUBCASE("a range that is new") {
        was.range.reset();
        CHECK(nd::uiaValueChange(now, &was) == UiaValueChange::Number);
    }
    SUBCASE("a number field tells its number, also while its text is typed") {
        was.actions = now.actions = actions({AccessAction::SetText, AccessAction::Increment});
        now.value = "12";
        CHECK(nd::uiaValueChange(now, &was) == UiaValueChange::Number);
    }
    SUBCASE("no range") {
        was.range.reset();
        now.range.reset();
        CHECK(nd::uiaValueChange(now, &was) == UiaValueChange::Text);
        CHECK(nd::uiaValueChange(now, nullptr) == UiaValueChange::Text);
    }
}

TEST_CASE("the editable value of a row or cell without a value is its name") {
    AccessInfo info;
    info.name = "shown";
    for (const AccessRole r : {AccessRole::ListItem, AccessRole::TreeItem, AccessRole::Row, AccessRole::Cell}) {
        CAPTURE(static_cast<int>(r));
        info.role = r;
        info.value.clear();
        info.actions = {};
        CHECK(nd::editableValue(info).empty());  // it cannot be edited: no value
        info.actions.add(AccessAction::SetText);
        CHECK(nd::editableValue(info) == "shown");
        info.editText = "edited";  // what a SetText replaces is not what is shown
        CHECK(nd::editableValue(info) == "edited");
        info.editText = "";
        CHECK(nd::editableValue(info).empty());
        info.editText.reset();
        info.value = "own";
        CHECK(nd::editableValue(info) == "own");
    }
    // An empty field is empty, whatever its name.
    info.value.clear();
    for (const AccessRole r : {AccessRole::TextField, AccessRole::TextArea, AccessRole::SpinButton,
                               AccessRole::ComboBox, AccessRole::Generic}) {
        CAPTURE(static_cast<int>(r));
        info.role = r;
        CHECK(nd::editableValue(info).empty());
    }
}

TEST_CASE("only a client that can read the text a SetText replaces is offered it") {
    AccessInfo info;
    info.role = AccessRole::ListItem;
    info.name = "Play  (Button)";
    info.actions = actions({AccessAction::Activate, AccessAction::SetText});
    const auto atspi = [&] {
        const auto all = nd::atspiInterfaces(info);
        const bool listed = std::find(all.begin(), all.end(), "org.a11y.atspi.EditableText") != all.end();
        const bool state = bit(nd::atspiStates(info, true), nd::atspi_state::kEditable);
        CHECK(listed == state);
        return listed;
    };
    CHECK(atspi());  // edited as shown
    CHECK(nd::uiaPatterns(info).value);
    info.editText = "Play";
    CHECK_FALSE(atspi());
    CHECK(nd::uiaPatterns(info).value);  // UIA reads it as the value
    info.editText = "";
    CHECK_FALSE(atspi());
    info.editText = info.name;
    CHECK(atspi());
    // A widget with a value shows that.
    info.role = AccessRole::TextField;
    info.value = "Play";
    CHECK_FALSE(atspi());
    info.editText = "Play";
    CHECK(atspi());
}

TEST_CASE("AT-SPI states, interfaces and actions") {
    SUBCASE("a disabled focused checked checkbox") {
        AccessInfo i;
        i.role = AccessRole::Checkbox;
        i.states.disabled = true;
        i.states.focusable = true;
        i.states.focused = true;
        i.states.checkable = true;
        i.states.checked = true;
        const auto w = nd::atspiStates(i, true);
        CHECK_FALSE(bit(w, 8));   // enabled
        CHECK_FALSE(bit(w, 24));  // sensitive
        CHECK(bit(w, 12));        // focused
        CHECK(bit(w, 11));        // focusable
        CHECK(bit(w, 4));         // checked
        CHECK(bit(w, 41));        // checkable
        CHECK(bit(w, 30));        // visible
        CHECK(bit(w, 25));        // showing
        CHECK_FALSE(bit(nd::atspiStates(i, false), 25));
    }
    SUBCASE("a text field, an expandable item, a window") {
        AccessInfo t;
        t.role = AccessRole::TextField;
        t.actions = actions({AccessAction::SetText});
        auto w = nd::atspiStates(t, true);
        CHECK(bit(w, 7));    // editable
        CHECK(bit(w, 26));   // single line
        CHECK_FALSE(bit(w, 17));
        CHECK(bit(w, 8));
        t.states.readOnly = true;
        t.states.multiline = true;
        w = nd::atspiStates(t, true);
        CHECK_FALSE(bit(w, 7));
        CHECK(bit(w, 43));   // read only
        CHECK(bit(w, 17));   // multi line
        CHECK_FALSE(bit(w, 26));
        CHECK_FALSE(bit(w, 36));
        t.states.invalid = true;
        CHECK(bit(nd::atspiStates(t, true), 36));  // invalid entry
        AccessInfo x;
        x.role = AccessRole::TreeItem;
        x.states.expandable = true;
        x.states.mixed = true;
        x.states.modal = true;
        w = nd::atspiStates(x, true);
        CHECK(bit(w, 9));
        CHECK(bit(w, 5));    // collapsed
        CHECK_FALSE(bit(w, 10));
        CHECK(bit(w, 32));   // indeterminate
        CHECK(bit(w, 16));   // modal
        x.states.expanded = true;
        w = nd::atspiStates(x, true);
        CHECK(bit(w, 10));
        CHECK_FALSE(bit(w, 5));
        AccessInfo win;
        win.role = AccessRole::Window;
        CHECK(bit(nd::atspiStates(win, true), 1));
        CHECK_FALSE(bit(nd::atspiStates(x, true), 1));
    }
    SUBCASE("a text field with SetText") {
        AccessInfo i;
        i.role = AccessRole::TextField;
        i.name = "Name";
        i.actions = actions({AccessAction::SetText, AccessAction::Focus});
        const std::vector<std::string_view> want{"org.a11y.atspi.Accessible", "org.a11y.atspi.Component",
                                                 "org.a11y.atspi.Action", "org.a11y.atspi.Text",
                                                 "org.a11y.atspi.EditableText"};
        CHECK(nd::atspiInterfaces(i) == want);
    }
    SUBCASE("a slider has Action and Value, a button without actions neither") {
        AccessInfo s;
        s.role = AccessRole::Slider;
        s.range = AccessRange{0, 1, 0, 0};
        s.actions = actions({AccessAction::Increment});
        const std::vector<std::string_view> want{"org.a11y.atspi.Accessible", "org.a11y.atspi.Component",
                                                 "org.a11y.atspi.Action", "org.a11y.atspi.Value"};
        CHECK(nd::atspiInterfaces(s) == want);
        AccessInfo b;
        b.role = AccessRole::Button;
        b.name = "Go";
        CHECK(nd::atspiInterfaces(b).size() == 2);
        AccessInfo t;
        t.role = AccessRole::Text;  // no name or value: no Text
        CHECK(nd::atspiInterfaces(t).size() == 2);
        t.value = "hi";
        CHECK(nd::atspiInterfaces(t).back() == "org.a11y.atspi.Text");
        // SetSelection alone maps to no Action (a TextArea has Text, empty or not).
        AccessInfo sel;
        sel.role = AccessRole::TextArea;
        sel.actions = actions({AccessAction::SetSelection});
        const std::vector<std::string_view> wantSel{"org.a11y.atspi.Accessible", "org.a11y.atspi.Component",
                                                    "org.a11y.atspi.Text"};
        CHECK(nd::atspiInterfaces(sel) == wantSel);
    }
    SUBCASE("atspiActions order and names") {
        const auto got = nd::atspiActions(actions({AccessAction::Activate, AccessAction::ShowMenu, AccessAction::Expand}));
        REQUIRE(got.size() == 3);
        CHECK(got[0].name == "click");
        CHECK(got[0].action == AccessAction::Activate);
        CHECK(got[1].name == "expand");
        CHECK(got[2].name == "showmenu");
        const auto all = nd::atspiActions(actions({AccessAction::Dismiss, AccessAction::ScrollBackward,
            AccessAction::ScrollForward, AccessAction::Collapse, AccessAction::Decrement,
            AccessAction::Increment, AccessAction::Focus, AccessAction::Activate, AccessAction::SetText,
            AccessAction::SetSelection}));
        const char* names[] = {"click", "focus", "increment", "decrement", "collapse", "scroll forward",
                               "scroll backward", "dismiss"};
        REQUIRE(all.size() == 8);
        for (std::size_t k = 0; k < 8; ++k) CHECK(all[k].name == names[k]);
        CHECK(nd::atspiActions({}).empty());
    }
    SUBCASE("Refresh is AT-SPI's \"refresh\", after dismiss") {
        const auto got = nd::atspiActions(actions({AccessAction::Refresh, AccessAction::Dismiss}));
        REQUIRE(got.size() == 2);
        CHECK(got[0].name == "dismiss");
        CHECK(got[1].name == "refresh");
        CHECK(got[1].action == AccessAction::Refresh);
        AccessInfo info;
        info.actions = actions({AccessAction::Refresh});
        const auto ifaces = nd::atspiInterfaces(info);
        CHECK(std::ranges::find(ifaces, std::string_view{"org.a11y.atspi.Action"}) != ifaces.end());
    }
    SUBCASE("Edit is AT-SPI's \"edit\", after refresh") {
        const auto got = nd::atspiActions(actions({AccessAction::Edit, AccessAction::Refresh}));
        REQUIRE(got.size() == 2);
        CHECK(got[0].name == "refresh");
        CHECK(got[1].name == "edit");
        CHECK(got[1].action == AccessAction::Edit);
        AccessInfo info;
        info.actions = actions({AccessAction::Edit});
        const auto ifaces = nd::atspiInterfaces(info);
        CHECK(std::ranges::find(ifaces, std::string_view{"org.a11y.atspi.Action"}) != ifaces.end());
    }
    SUBCASE("UIA has no pattern for Edit") {
        AccessInfo info;
        info.role = AccessRole::ListItem;
        const nd::UiaPatterns without = nd::uiaPatterns(info);
        info.actions = actions({AccessAction::Edit});
        CHECK(nd::uiaPatterns(info) == without);
    }
}

TEST_CASE("UIA's heading level is a heading's, never a tree item's depth") {
    AccessInfo info;
    info.role = AccessRole::Heading;
    CHECK(nd::uiaHeadingLevel(info) == 0);
    for (int level = 1; level <= 9; ++level) {
        info.level = level;
        CHECK(nd::uiaHeadingLevel(info) == 80050 + level);
    }
    info.role = AccessRole::TreeItem;
    CHECK(nd::uiaHeadingLevel(info) == 0);
}

TEST_CASE("a link is invoked when it takes activation") {
    AccessInfo info;
    info.role = AccessRole::Link;
    CHECK_FALSE(nd::uiaPatterns(info).invoke);
    info.actions = actions({AccessAction::Activate});
    CHECK(nd::uiaPatterns(info).invoke);
}

#ifdef WB_HAVE_ATSPI_CONSTANTS
TEST_CASE("AT-SPI values match atspi-constants.h") {
    struct R {
        AccessRole role;
        int value;
    };
    const R roles[] = {
        {AccessRole::Generic, ATSPI_ROLE_PANEL}, {AccessRole::Group, ATSPI_ROLE_PANEL},
        {AccessRole::Text, ATSPI_ROLE_LABEL}, {AccessRole::Button, ATSPI_ROLE_PUSH_BUTTON},
        {AccessRole::Checkbox, ATSPI_ROLE_CHECK_BOX}, {AccessRole::Radio, ATSPI_ROLE_RADIO_BUTTON},
        {AccessRole::Slider, ATSPI_ROLE_SLIDER}, {AccessRole::SpinButton, ATSPI_ROLE_SPIN_BUTTON},
        {AccessRole::ProgressBar, ATSPI_ROLE_PROGRESS_BAR}, {AccessRole::TextField, ATSPI_ROLE_ENTRY},
        {AccessRole::TextArea, ATSPI_ROLE_TEXT}, {AccessRole::ComboBox, ATSPI_ROLE_COMBO_BOX},
        {AccessRole::List, ATSPI_ROLE_LIST}, {AccessRole::ListItem, ATSPI_ROLE_LIST_ITEM},
        {AccessRole::Tree, ATSPI_ROLE_TREE}, {AccessRole::TreeItem, ATSPI_ROLE_TREE_ITEM},
        {AccessRole::Table, ATSPI_ROLE_TABLE}, {AccessRole::Row, ATSPI_ROLE_TABLE_ROW},
        {AccessRole::Cell, ATSPI_ROLE_TABLE_CELL}, {AccessRole::ColumnHeader, ATSPI_ROLE_COLUMN_HEADER},
        {AccessRole::Grid, ATSPI_ROLE_TABLE}, {AccessRole::TabList, ATSPI_ROLE_PAGE_TAB_LIST},
        {AccessRole::Tab, ATSPI_ROLE_PAGE_TAB}, {AccessRole::TabPanel, ATSPI_ROLE_PANEL},
        {AccessRole::Menu, ATSPI_ROLE_MENU}, {AccessRole::MenuBar, ATSPI_ROLE_MENU_BAR},
        {AccessRole::MenuItem, ATSPI_ROLE_MENU_ITEM}, {AccessRole::Toolbar, ATSPI_ROLE_TOOL_BAR},
        {AccessRole::Separator, ATSPI_ROLE_SEPARATOR}, {AccessRole::Image, ATSPI_ROLE_IMAGE},
        {AccessRole::Dialog, ATSPI_ROLE_DIALOG}, {AccessRole::Alert, ATSPI_ROLE_ALERT},
        {AccessRole::Status, ATSPI_ROLE_STATUS_BAR}, {AccessRole::ScrollArea, ATSPI_ROLE_SCROLL_PANE},
        {AccessRole::Splitter, ATSPI_ROLE_SPLIT_PANE}, {AccessRole::Window, ATSPI_ROLE_FRAME},
        {AccessRole::Tooltip, ATSPI_ROLE_TOOL_TIP},
        {AccessRole::Switch, ATSPI_ROLE_TOGGLE_BUTTON}, {AccessRole::Heading, ATSPI_ROLE_HEADING},
        {AccessRole::Link, ATSPI_ROLE_LINK},
    };
    static_assert(sizeof(roles) / sizeof(roles[0]) == kRoleCount);
    for (const R& r : roles) {
        CAPTURE(static_cast<int>(r.role));
        CHECK(static_cast<int>(nd::atspiRole(r.role)) == r.value);
    }
    // The password role AT-SPI has for a password entry (the bridge picks it).
    CHECK(ATSPI_ROLE_PASSWORD_TEXT == 40);
    namespace st = nd::atspi_state;
    CHECK(st::kActive == ATSPI_STATE_ACTIVE);
    CHECK(st::kChecked == ATSPI_STATE_CHECKED);
    CHECK(st::kCollapsed == ATSPI_STATE_COLLAPSED);
    CHECK(st::kEditable == ATSPI_STATE_EDITABLE);
    CHECK(st::kEnabled == ATSPI_STATE_ENABLED);
    CHECK(st::kExpandable == ATSPI_STATE_EXPANDABLE);
    CHECK(st::kExpanded == ATSPI_STATE_EXPANDED);
    CHECK(st::kFocusable == ATSPI_STATE_FOCUSABLE);
    CHECK(st::kFocused == ATSPI_STATE_FOCUSED);
    CHECK(st::kModal == ATSPI_STATE_MODAL);
    CHECK(st::kMultiLine == ATSPI_STATE_MULTI_LINE);
    CHECK(st::kSelectable == ATSPI_STATE_SELECTABLE);
    CHECK(st::kSelected == ATSPI_STATE_SELECTED);
    CHECK(st::kSensitive == ATSPI_STATE_SENSITIVE);
    CHECK(st::kShowing == ATSPI_STATE_SHOWING);
    CHECK(st::kSingleLine == ATSPI_STATE_SINGLE_LINE);
    CHECK(st::kVisible == ATSPI_STATE_VISIBLE);
    CHECK(st::kIndeterminate == ATSPI_STATE_INDETERMINATE);
    CHECK(st::kCheckable == ATSPI_STATE_CHECKABLE);
    CHECK(st::kReadOnly == ATSPI_STATE_READ_ONLY);
}
#endif

TEST_CASE("UIA's localized types are in the app's language, the control types are not") {
    const Strings marked = markedStrings();
    for (const Row& row : kRows) {
        CAPTURE(row.atspiName);
        const std::string want = row.uiaLocal.empty() ? std::string() : "<" + std::string(row.uiaLocal) + ">";
        CHECK(nd::uiaLocalizedType(row.role, marked) == want);
    }
}

TEST_CASE("AT-SPI's localized names are in the app's language, its own names are not") {
    const Strings marked = markedStrings();
    const auto check = [&marked](const AccessInfo& info) {
        const std::string own(nd::atspiRoleName(info));
        CAPTURE(own);
        CHECK(nd::atspiLocalizedRoleName(info, kEnglish) == own);
        CHECK(nd::atspiLocalizedRoleName(info, marked) == "<" + own + ">");
    };
    for (const Row& row : kRows) check(nodeOf(row.role).info);
    AccessInfo password = nodeOf(AccessRole::TextField).info;
    password.states.password = true;
    check(password);
    AccessInfo toggle = nodeOf(AccessRole::Button).info;
    toggle.states.checkable = true;
    check(toggle);

    AccessActions all;
    for (int i = 0; i <= static_cast<int>(AccessAction::Edit); ++i) all.add(static_cast<AccessAction>(i));
    const std::vector<nd::AtspiActionEntry> entries = nd::atspiActions(all);
    CHECK(entries.size() == 12);
    for (const nd::AtspiActionEntry& e : entries) {
        CAPTURE(e.name);
        CHECK(kEnglish.get(e.localized) == e.name);
        CHECK(marked.get(e.localized) == "<" + std::string(e.name) + ">");
    }
}

TEST_CASE("AT-SPI's locale is the language's tag as a POSIX name") {
    const auto locale = [](std::string_view tag) { return nd::atspiLocale(tag); };
    CHECK(nd::atspiLocale(kEnglish.language()).empty());  // nothing set: as before
    CHECK(locale("pl") == "pl");
    CHECK(locale("pt-BR") == "pt_BR");
    CHECK(locale("PT_br") == "pt_BR");
    CHECK(locale("en-US") == "en_US");
    CHECK(locale("es-419") == "es_419");
    CHECK(locale("pl_PL.UTF-8") == "pl_PL");
    CHECK(locale("sr-Latn-RS") == "sr_RS@latin");
    CHECK(locale("sr-Cyrl") == "sr@cyrillic");
    CHECK(locale("zh-Hant") == "zh_TW");
    CHECK(locale("zh-Hans") == "zh_CN");
    CHECK(locale("zh-Hant-HK") == "zh_HK");
    CHECK(locale("ca-ES-valencia") == "ca_ES");
    CHECK(locale("de-DE-u-co-phonebk") == "de_DE");
    // No tag: unknown.
    for (const std::string_view bad : {"", "-", "_DE", "x", "C", "12", "\xC3\xA9t\xC3\xA9", "abcdefghij", ".UTF-8"}) {
        CAPTURE(bad);
        CHECK(locale(bad).empty());
    }
    CHECK(locale("de-") == "de");
}
