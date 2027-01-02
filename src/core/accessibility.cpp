#include "widgetbox/accessibility.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

#include "access_tree_builder.hpp"
#include "own_text.hpp"
#include "widgetbox/context.hpp"

namespace wb {

void AccessActions::add(AccessAction a) {
    bits = static_cast<std::uint16_t>(bits | (1u << static_cast<unsigned>(a)));
}

void AccessActions::remove(AccessAction a) {
    bits = static_cast<std::uint16_t>(bits & ~(1u << static_cast<unsigned>(a)));
}

bool AccessActions::has(AccessAction a) const {
    return (bits & (1u << static_cast<unsigned>(a))) != 0;
}

AccessRole defaultAccessRole(Role r) {
    switch (r) {
    case Role::Generic: return AccessRole::Generic;
    case Role::Panel:
    case Role::DockArea:
    case Role::DockStack:
    case Role::DockPanel:
    case Role::DockFrame:
    case Role::PropertyGrid:
    case Role::Popup: return AccessRole::Group;
    case Role::Label: return AccessRole::Text;
    case Role::Button:
    case Role::ToolButton: return AccessRole::Button;
    case Role::Window: return AccessRole::Window;
    case Role::Image: return AccessRole::Image;
    case Role::Checkbox: return AccessRole::Checkbox;
    case Role::Radio: return AccessRole::Radio;
    case Role::Slider: return AccessRole::Slider;
    case Role::ProgressBar: return AccessRole::ProgressBar;
    case Role::TextField: return AccessRole::TextField;
    case Role::TextEdit: return AccessRole::TextArea;
    case Role::Dropdown: return AccessRole::ComboBox;
    case Role::ScrollArea: return AccessRole::ScrollArea;
    case Role::Separator: return AccessRole::Separator;
    case Role::Tooltip: return AccessRole::Tooltip;
    case Role::Menu: return AccessRole::Menu;
    case Role::MenuItem: return AccessRole::MenuItem;
    case Role::MenuBar: return AccessRole::MenuBar;
    case Role::Toolbar: return AccessRole::Toolbar;
    case Role::Splitter: return AccessRole::Splitter;
    case Role::Dialog: return AccessRole::Dialog;
    case Role::Toast: return AccessRole::Status;
    case Role::ListView: return AccessRole::List;
    case Role::TreeView: return AccessRole::Tree;
    case Role::ViewItem: return AccessRole::ListItem;
    case Role::TableView: return AccessRole::Table;
    case Role::TableHeader: return AccessRole::Row;
    case Role::GridView: return AccessRole::Grid;
    case Role::TabBar: return AccessRole::TabList;
    case Role::TabView: return AccessRole::TabPanel;
    case Role::PropertyRow: return AccessRole::Row;
    case Role::PropertyCategory: return AccessRole::TreeItem;
    case Role::Switch: return AccessRole::Switch;
    }
    return AccessRole::Generic;
}

std::string_view accessRoleName(AccessRole r) {
    switch (r) {
    case AccessRole::Generic: return "Generic";
    case AccessRole::Group: return "Group";
    case AccessRole::Text: return "Text";
    case AccessRole::Button: return "Button";
    case AccessRole::Checkbox: return "Checkbox";
    case AccessRole::Radio: return "Radio";
    case AccessRole::Slider: return "Slider";
    case AccessRole::SpinButton: return "SpinButton";
    case AccessRole::ProgressBar: return "ProgressBar";
    case AccessRole::TextField: return "TextField";
    case AccessRole::TextArea: return "TextArea";
    case AccessRole::ComboBox: return "ComboBox";
    case AccessRole::List: return "List";
    case AccessRole::ListItem: return "ListItem";
    case AccessRole::Tree: return "Tree";
    case AccessRole::TreeItem: return "TreeItem";
    case AccessRole::Table: return "Table";
    case AccessRole::Row: return "Row";
    case AccessRole::Cell: return "Cell";
    case AccessRole::ColumnHeader: return "ColumnHeader";
    case AccessRole::Grid: return "Grid";
    case AccessRole::TabList: return "TabList";
    case AccessRole::Tab: return "Tab";
    case AccessRole::TabPanel: return "TabPanel";
    case AccessRole::Menu: return "Menu";
    case AccessRole::MenuBar: return "MenuBar";
    case AccessRole::MenuItem: return "MenuItem";
    case AccessRole::Toolbar: return "Toolbar";
    case AccessRole::Separator: return "Separator";
    case AccessRole::Image: return "Image";
    case AccessRole::Dialog: return "Dialog";
    case AccessRole::Alert: return "Alert";
    case AccessRole::Status: return "Status";
    case AccessRole::ScrollArea: return "ScrollArea";
    case AccessRole::Splitter: return "Splitter";
    case AccessRole::Window: return "Window";
    case AccessRole::Tooltip: return "Tooltip";
    case AccessRole::Switch: return "Switch";
    case AccessRole::Heading: return "Heading";
    case AccessRole::Link: return "Link";
    }
    return "Unknown";
}

namespace detail {
void AccessOverridesDeleter::operator()(AccessOverrides* o) const noexcept { delete o; }
}  // namespace detail

// The Widget members (widget.hpp), kept here with the model they describe.

void Widget::setAccessibleName(std::string name) {
    detail::OwnText::appSet(*this, detail::OwnText::Name);
    if (!accessOverrides_) {
        if (name.empty()) return;
        accessOverrides_.reset(new detail::AccessOverrides);
    }
    if (accessOverrides_->name == name) return;
    accessOverrides_->name = std::move(name);
    notifyAccessibilityChanged();
}

bool Widget::hasAccessibleNameOverride() const {
    if (!accessOverrides_) return false;
    if (!accessOverrides_->name.empty()) return true;
    static thread_local std::string name;  // reused: asked at each description
    return detail::AccessTreeBuilder::labelNameInto(*this, name);
}

void Widget::setAccessibleDescription(std::string description) {
    if (!accessOverrides_) {
        if (description.empty()) return;
        accessOverrides_.reset(new detail::AccessOverrides);
    }
    if (accessOverrides_->description == description) return;
    accessOverrides_->description = std::move(description);
    notifyAccessibilityChanged();
}

Widget& Widget::setInvalidReason(std::string reason) {
    detail::OwnText::appSet(*this, detail::OwnText::Reason);
    if (reason == invalidReason()) return *this;
    if (!accessOverrides_) accessOverrides_.reset(new detail::AccessOverrides);
    accessOverrides_->invalidReason = std::move(reason);
    setInvalidState(!accessOverrides_->invalidReason.empty());
    notifyAccessibilityChanged();
    return *this;
}

const std::string& Widget::invalidReason() const {
    static const std::string kNone;
    return accessOverrides_ ? accessOverrides_->invalidReason : kNone;
}

void Widget::setAccessibleRole(std::optional<AccessRole> r) {
    if (!accessOverrides_) {
        if (!r) return;
        accessOverrides_.reset(new detail::AccessOverrides);
    }
    if (accessOverrides_->role == r) return;
    accessOverrides_->role = r;
    notifyAccessibilityChanged();
}

void Widget::setAccessibleHeading(int level) {
    level = std::clamp(level, 0, 9);
    if (!accessOverrides_) {
        if (level == 0) return;
        accessOverrides_.reset(new detail::AccessOverrides);
    }
    if (accessOverrides_->heading == level) return;
    accessOverrides_->heading = level;
    notifyAccessibilityChanged();
}

void Widget::setLabeledBy(Widget* label) {
    if (label == this || label == labeledBy()) return;
    if (!accessOverrides_) accessOverrides_.reset(new detail::AccessOverrides);
    detail::AccessOverrides& o = *accessOverrides_;
    o.label = label;
    o.labelGone = {};
    o.labelChanged = {};
    if (label) {
        if (!label->accessOverrides_) label->accessOverrides_.reset(new detail::AccessOverrides);
        std::unique_ptr<Signal<>>& changed = label->accessOverrides_->changed;
        if (!changed) changed = std::make_unique<Signal<>>();
        o.labelGone = label->destroyed.connect([this] { setLabeledBy(nullptr); });
        // The flag only, never notifyAccessibilityChanged: two widgets may label each other.
        o.labelChanged = changed->connect([this] {
            if (window_) window_->accessibilityChanged_ = true;
        });
    }
    notifyAccessibilityChanged();
}

Widget* Widget::labeledBy() const {
    return accessOverrides_ && accessOverrides_->labelGone.connected() ? accessOverrides_->label : nullptr;
}

void Widget::tellLabeled() {
    if (accessOverrides_ && accessOverrides_->changed) accessOverrides_->changed->emit();
}

void Widget::setAccessibilityHidden(bool h) {
    if (accessHidden_ == h) return;
    accessHidden_ = h;
    notifyAccessibilityChanged();
}

void Widget::notifyAccessibilityChanged() {
    if (window_) window_->accessibilityChanged_ = true;
    tellLabeled();  // in another window, or this one in none
}

void Widget::describeAccessibilityInto(AccessInfo& out) const {
    // Reset field by field, so the strings keep their capacity (a reused AccessInfo allocates
    // nothing when the description does not grow).
    out.role = AccessRole::Generic;
    out.name.clear();
    out.description.clear();
    // A stamped value the slot already holds is kept (TextEdit: no copy of the document).
    if (const std::uint64_t stamp = accessibilityValueStamp(); stamp == 0 || out.valueRevision != stamp) {
        out.value.clear();
        out.valueRevision = 0;
    }
    out.editText.reset();
    out.range.reset();
    out.states = AccessStates{};
    out.actions = AccessActions{};
    out.live = AccessLive::Off;
    out.selectionStart = out.selectionEnd = -1;
    out.rowCount = out.columnCount = out.rowIndex = out.columnIndex = out.level = -1;
    out.labeledBy.reset();
    out.scrollsFromRight = false;
    out.maxLength = -1;
    describeAccessibility(out);
    // Set here, so no describeAccessibility override can drop it.
    if (state().has(WidgetState::Invalid) || !invalidReason().empty()) out.states.invalid = true;
    if (const auto* o = accessOverrides_.get()) {
        if (!o->name.empty()) out.name = o->name;
        else if (detail::AccessTreeBuilder::labelNameInto(*this, out.name))
            out.labeledBy = AccessNodeId{labeledBy()->serial(), 0};
        // The invalid reason replaces the widget's own description; the app's still wins.
        if (!o->description.empty()) internalDescribeApp(out.description, o->description);
        else if (!o->invalidReason.empty()) internalDescribeInvalid(out.description, o->invalidReason);
        const AccessRole own = out.role;
        if (o->role) out.role = *o->role;
        else if (o->heading > 0) out.role = AccessRole::Heading;
        // A level means another thing for another role: a tree item's depth is no heading's level.
        if (out.role != own && (own == AccessRole::Heading || out.role == AccessRole::Heading)) out.level = -1;
        if (out.role == AccessRole::Heading && o->heading > 0) out.level = o->heading;
    }
}

void Widget::describeAccessibility(AccessInfo& out) const {
    out.role = defaultAccessRole(role());
    out.name = label();
    out.description = tooltip();
    const bool canFocus = isFocusable();
    out.states.disabled = !enabled();
    out.states.focusable = canFocus;
    out.states.focused = hasFocus();
    out.states.checked = state().has(WidgetState::Checked);
    if (canFocus) {
        out.actions.add(AccessAction::Activate);
        out.actions.add(AccessAction::Focus);
    }
    if (contextMenu()) out.actions.add(AccessAction::ShowMenu);
}

bool Widget::performAccessibilityAction(AccessAction action, const AccessArgs& /*args*/) {
    switch (action) {
    case AccessAction::Activate:
        if (!enabled()) return false;
        runActivate();
        return true;
    case AccessAction::Focus:
        focus();
        return hasFocus();
    case AccessAction::ShowMenu:
        return showContextMenuAt(mapToWindow(bounds().center()));
    default:
        return false;
    }
}

}  // namespace wb
