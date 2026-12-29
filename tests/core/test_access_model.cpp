#include <doctest/doctest.h>

#include <array>
#include <optional>
#include <string>

#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// A focusable widget that counts activate() and exposes the protected accessibility action.
struct ActivateProbe : wb::Widget {
    int activations = 0;
    bool focusable() const override { return true; }
    bool act(wb::AccessAction a) { return performAccessibilityAction(a, wb::AccessArgs{}); }
protected:
    void activate() override { ++activations; }
};

// A widget with a fixed wb::Role and no focus.
struct RoleProbe : wb::Widget {
    wb::Role r = wb::Role::Generic;
    wb::Role role() const override { return r; }
};

wb::AccessInfo describe(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

}  // namespace

TEST_CASE("AccessActions add and has round-trip every action") {
    constexpr std::array all{
        wb::AccessAction::Activate,      wb::AccessAction::Increment,
        wb::AccessAction::Decrement,     wb::AccessAction::ScrollForward,
        wb::AccessAction::ScrollBackward, wb::AccessAction::Expand,
        wb::AccessAction::Collapse,      wb::AccessAction::SetText,
        wb::AccessAction::SetSelection,  wb::AccessAction::Focus,
        wb::AccessAction::ShowMenu,      wb::AccessAction::Dismiss,
        wb::AccessAction::Refresh,       wb::AccessAction::Edit};
    for (const auto a : all) {
        wb::AccessActions one;
        CHECK_FALSE(one.has(a));
        one.add(a);
        CHECK(one.has(a));
        for (const auto b : all) {
            if (b != a) CHECK_FALSE(one.has(b));
        }
    }
    wb::AccessActions every;
    for (const auto a : all) every.add(a);
    for (const auto a : all) CHECK(every.has(a));
    every.add(wb::AccessAction::Focus);  // adding twice changes nothing
    wb::AccessActions again;
    for (const auto a : all) again.add(a);
    CHECK(every == again);
}

TEST_CASE("defaultAccessRole maps every Role in the table") {
    using wb::AccessRole;
    using wb::Role;
    CHECK(wb::defaultAccessRole(Role::Generic) == AccessRole::Generic);
    CHECK(wb::defaultAccessRole(Role::Panel) == AccessRole::Group);
    CHECK(wb::defaultAccessRole(Role::DockArea) == AccessRole::Group);
    CHECK(wb::defaultAccessRole(Role::DockStack) == AccessRole::Group);
    CHECK(wb::defaultAccessRole(Role::DockPanel) == AccessRole::Group);
    CHECK(wb::defaultAccessRole(Role::DockFrame) == AccessRole::Group);
    CHECK(wb::defaultAccessRole(Role::PropertyGrid) == AccessRole::Group);
    CHECK(wb::defaultAccessRole(Role::Label) == AccessRole::Text);
    CHECK(wb::defaultAccessRole(Role::Button) == AccessRole::Button);
    CHECK(wb::defaultAccessRole(Role::ToolButton) == AccessRole::Button);
    CHECK(wb::defaultAccessRole(Role::Window) == AccessRole::Window);
    CHECK(wb::defaultAccessRole(Role::Image) == AccessRole::Image);
    CHECK(wb::defaultAccessRole(Role::Checkbox) == AccessRole::Checkbox);
    CHECK(wb::defaultAccessRole(Role::Radio) == AccessRole::Radio);
    CHECK(wb::defaultAccessRole(Role::Slider) == AccessRole::Slider);
    CHECK(wb::defaultAccessRole(Role::ProgressBar) == AccessRole::ProgressBar);
    CHECK(wb::defaultAccessRole(Role::TextField) == AccessRole::TextField);
    CHECK(wb::defaultAccessRole(Role::TextEdit) == AccessRole::TextArea);
    CHECK(wb::defaultAccessRole(Role::Dropdown) == AccessRole::ComboBox);
    CHECK(wb::defaultAccessRole(Role::ScrollArea) == AccessRole::ScrollArea);
    CHECK(wb::defaultAccessRole(Role::Separator) == AccessRole::Separator);
    CHECK(wb::defaultAccessRole(Role::Popup) == AccessRole::Group);
    CHECK(wb::defaultAccessRole(Role::Tooltip) == AccessRole::Tooltip);
    CHECK(wb::defaultAccessRole(Role::Menu) == AccessRole::Menu);
    CHECK(wb::defaultAccessRole(Role::MenuItem) == AccessRole::MenuItem);
    CHECK(wb::defaultAccessRole(Role::MenuBar) == AccessRole::MenuBar);
    CHECK(wb::defaultAccessRole(Role::Toolbar) == AccessRole::Toolbar);
    CHECK(wb::defaultAccessRole(Role::Splitter) == AccessRole::Splitter);
    CHECK(wb::defaultAccessRole(Role::Dialog) == AccessRole::Dialog);
    CHECK(wb::defaultAccessRole(Role::Toast) == AccessRole::Status);
    CHECK(wb::defaultAccessRole(Role::ListView) == AccessRole::List);
    CHECK(wb::defaultAccessRole(Role::TreeView) == AccessRole::Tree);
    CHECK(wb::defaultAccessRole(Role::ViewItem) == AccessRole::ListItem);
    CHECK(wb::defaultAccessRole(Role::TableView) == AccessRole::Table);
    CHECK(wb::defaultAccessRole(Role::TableHeader) == AccessRole::Row);
    CHECK(wb::defaultAccessRole(Role::GridView) == AccessRole::Grid);
    CHECK(wb::defaultAccessRole(Role::TabBar) == AccessRole::TabList);
    CHECK(wb::defaultAccessRole(Role::TabView) == AccessRole::TabPanel);
    CHECK(wb::defaultAccessRole(Role::PropertyRow) == AccessRole::Row);
    CHECK(wb::defaultAccessRole(Role::PropertyCategory) == AccessRole::TreeItem);
    CHECK(wb::defaultAccessRole(Role::Switch) == AccessRole::Switch);

    CHECK(wb::accessRoleName(AccessRole::Generic) == "Generic");
    CHECK(wb::accessRoleName(AccessRole::Button) == "Button");
    CHECK(wb::accessRoleName(AccessRole::TextField) == "TextField");
    CHECK(wb::accessRoleName(AccessRole::Tooltip) == "Tooltip");
    CHECK(wb::accessRoleName(AccessRole::Switch) == "Switch");
}

TEST_CASE("the default description of a plain widget uses label tooltip and state") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{200, 100}});
    auto& probe = w.root().add<ActivateProbe>();
    probe.setLabel("Save");
    probe.setTooltip("Writes the file");
    ctx.update(0);

    auto info = describe(probe);
    CHECK(info.role == wb::AccessRole::Generic);
    CHECK(info.name == "Save");
    CHECK(info.description == "Writes the file");
    CHECK(info.value.empty());
    CHECK_FALSE(info.range.has_value());
    CHECK_FALSE(info.states.disabled);
    CHECK(info.states.focusable);
    CHECK_FALSE(info.states.focused);
    CHECK_FALSE(info.states.checked);
    CHECK(info.actions.has(wb::AccessAction::Activate));
    CHECK(info.actions.has(wb::AccessAction::Focus));
    CHECK_FALSE(info.actions.has(wb::AccessAction::ShowMenu));
    CHECK(info.live == wb::AccessLive::Off);
    CHECK(info.rowCount == -1);
    CHECK(info.selectionStart == -1);

    probe.focus();
    wb::test::setState(probe, wb::WidgetState::Focused | wb::WidgetState::Checked);
    info = describe(probe);
    CHECK(info.states.focused);
    CHECK(info.states.checked);

    probe.setEnabled(false);
    info = describe(probe);
    CHECK(info.states.disabled);

    // A plain, unfocusable widget lists no actions; a context menu adds ShowMenu.
    auto& plain = w.root().add<wb::Widget>();
    info = describe(plain);
    CHECK_FALSE(info.states.focusable);
    CHECK(info.actions == wb::AccessActions{});
    auto& menu = w.overlay().add<wb::Menu>();
    plain.setContextMenu(&menu);
    info = describe(plain);
    CHECK(info.actions.has(wb::AccessAction::ShowMenu));
    CHECK_FALSE(info.actions.has(wb::AccessAction::Activate));

    // The wb::Role maps through defaultAccessRole; a reused AccessInfo is reset first.
    auto& button = w.root().add<wb::Button>("OK");
    wb::AccessInfo reused;
    reused.value = "stale";
    reused.range = wb::AccessRange{0, 1, 0.5, 0.1};
    reused.rowCount = 3;
    reused.states.selected = true;
    reused.scrollsFromRight = true;
    button.describeAccessibilityInto(reused);
    CHECK(reused.role == wb::AccessRole::Button);
    CHECK(reused.name == "OK");  // a Button is named by its text (Task 3)
    CHECK(reused.value.empty());
    CHECK_FALSE(reused.range.has_value());
    CHECK(reused.rowCount == -1);
    CHECK_FALSE(reused.states.selected);
    CHECK_FALSE(reused.scrollsFromRight);
}

TEST_CASE("an accessible name override wins over the description") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{200, 100}});
    auto& probe = w.root().add<ActivateProbe>();
    probe.setLabel("X");
    probe.setTooltip("Closes");
    CHECK_FALSE(wb::TestAccess::hasAccessOverrides(probe));
    CHECK(describe(probe).name == "X");
    CHECK_FALSE(wb::TestAccess::hasAccessOverrides(probe));  // describing allocates no block

    probe.setAccessibleName("Close");
    CHECK(wb::TestAccess::hasAccessOverrides(probe));
    auto info = describe(probe);
    CHECK(info.name == "Close");
    CHECK(info.description == "Closes");

    probe.setAccessibleDescription("Closes the document");
    info = describe(probe);
    CHECK(info.name == "Close");
    CHECK(info.description == "Closes the document");

    // An empty override clears it: the description's own value returns.
    probe.setAccessibleName("");
    probe.setAccessibleDescription("");
    info = describe(probe);
    CHECK(info.name == "X");
    CHECK(info.description == "Closes");

    // Clearing an override on a widget that never set one allocates nothing.
    auto& other = w.root().add<wb::Widget>();
    other.setAccessibleName("");
    other.setAccessibleDescription("");
    other.setAccessibleRole(std::nullopt);
    other.setAccessibilityHidden(false);
    CHECK_FALSE(wb::TestAccess::hasAccessOverrides(other));
}

TEST_CASE("a role override wins and clearing it restores the default") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{200, 100}});
    auto& probe = w.root().add<RoleProbe>();
    probe.r = wb::Role::Label;
    CHECK(describe(probe).role == wb::AccessRole::Text);

    probe.setAccessibleRole(wb::AccessRole::Alert);
    CHECK(describe(probe).role == wb::AccessRole::Alert);
    CHECK(probe.role() == wb::Role::Label);  // wb::Role is untouched

    probe.setAccessibleRole(std::nullopt);
    CHECK(describe(probe).role == wb::AccessRole::Text);
}

TEST_CASE("setAccessibilityHidden is reported and default false") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{200, 100}});
    auto& probe = w.root().add<wb::Widget>();
    CHECK_FALSE(probe.accessibilityHidden());
    probe.setAccessibilityHidden(true);
    CHECK(probe.accessibilityHidden());
    CHECK_FALSE(wb::TestAccess::hasAccessOverrides(probe));  // a flag, not the overrides block
    probe.setAccessibilityHidden(false);
    CHECK_FALSE(probe.accessibilityHidden());
}

TEST_CASE("the default Activate action calls activate once and only when enabled") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{200, 100}});
    auto& probe = w.root().add<ActivateProbe>();
    ctx.update(0);

    CHECK(probe.act(wb::AccessAction::Activate));
    CHECK(probe.activations == 1);

    probe.setEnabled(false);
    CHECK_FALSE(probe.act(wb::AccessAction::Activate));
    CHECK(probe.activations == 1);

    probe.setEnabled(true);
    CHECK(probe.act(wb::AccessAction::Activate));
    CHECK(probe.activations == 2);

    // Focus focuses; actions the widget does not support are declined.
    CHECK(probe.act(wb::AccessAction::Focus));
    CHECK(probe.hasFocus());
    CHECK_FALSE(probe.act(wb::AccessAction::Increment));
    CHECK_FALSE(probe.act(wb::AccessAction::ShowMenu));  // no context menu
    CHECK(probe.activations == 2);
}
