#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/color_picker.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/access_binding.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/file_dialog.hpp"
#include "widgetbox/file_system.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/popup.hpp"
#include "widgetbox/property_grid.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/toast.hpp"
#include "widgetbox/toolbar.hpp"
#include "widgetbox/widgets.hpp"

// Task 4 of Layer 4e: the accessible description and actions of the overlays, the editor
// chrome, docking, the property grid and the colour picker. Each action is compared with the key
// or click it stands for: the same signals, the same number of times.

namespace {

using wb::AccessAction;
using wb::AccessRole;
using wb::Rect;
using Kind = wb::AccessEvent::Kind;

wb::AccessNodeId idOf(const wb::Widget& w) { return {w.serial(), 0}; }
wb::AccessNodeId partOf(const wb::Widget& w, int i) { return {w.serial(), static_cast<std::uint32_t>(i + 1)}; }

wb::AccessInfo describe(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

// A window with a column, a platform (the clipboard) and a recording bridge.
struct Fixture {
    wb::test::FakePlatform platform;
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::test::RecordingAccessBridge bridge;

    Fixture() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);
    }
    ~Fixture() { ctx.setAccessibilityBridge(nullptr); }
    void frame(double dt = 0) {
        ctx.update(dt);
        ctx.render();
    }
    // Installs the bridge with an active reader and settles.
    void activate() {
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        frame();
        frame();
        bridge.clear();
    }
    bool actOn(wb::AccessNodeId id, AccessAction a) {
        if (!ctx.requestAccessibilityAction(id, a)) return false;
        frame();
        frame();
        return true;
    }
    bool act(const wb::Widget& w, AccessAction a) { return actOn(idOf(w), a); }
    void key(wb::Key k, wb::Modifiers mods = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, mods});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, mods});
        frame();
        frame();
    }
    void clickAt(wb::Vec2 p) {
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p});
        frame();
        frame();
    }
    void click(const wb::Widget& w) { clickAt(w.bounds().center()); }
    wb::AccessTree& tree() {
        REQUIRE(ctx.accessibilityTree() != nullptr);
        return *ctx.accessibilityTree();
    }
    bool inTree(const wb::Widget& w) { return tree().node(idOf(w)) != nullptr; }
    const wb::AccessNode& part(const wb::Widget& w, int i) {
        const wb::AccessNode* n = tree().node(partOf(w, i));
        REQUIRE(n != nullptr);
        return *n;
    }
    wb::Command& cmd(std::string id, std::string label, std::optional<wb::Shortcut> s = std::nullopt) {
        return ctx.commands().add(std::move(id), std::move(label), s);
    }
};

// The first descendant of w (w included) with typeName t (and tag `tag`, when given), or null.
wb::Widget* findType(wb::Widget& w, std::string_view t, std::string_view tag = {}) {
    if (w.typeName() == t && (tag.empty() || w.tag() == tag)) return &w;
    for (const auto& c : w.children())
        if (wb::Widget* found = findType(*c, t, tag)) return found;
    return nullptr;
}

// The first descendant of w (w included) whose label() is `label`, or null.
wb::Widget* findLabel(wb::Widget& w, std::string_view label) {
    if (w.label() == label) return &w;
    for (const auto& c : w.children())
        if (wb::Widget* found = findLabel(*c, label)) return found;
    return nullptr;
}

// The MenuItem of m with text `text`.
wb::MenuItem& itemOf(wb::Menu& m, std::string_view text) {
    wb::MenuItem* found = nullptr;
    std::vector<wb::Widget*> todo{&m};
    while (!todo.empty() && !found) {
        wb::Widget* w = todo.back();
        todo.pop_back();
        if (auto* it = dynamic_cast<wb::MenuItem*>(w); it && it->text() == text) found = it;
        for (const auto& c : w->children()) todo.push_back(c.get());
    }
    REQUIRE(found != nullptr);
    return *found;
}

}  // namespace

TEST_CASE("Popup exposes role name value states and actions") {
    Fixture f;
    auto& anchor = f.col.add<wb::Button>("Anchor");
    auto& pop = f.win.overlay().add<wb::Popup>();
    pop.setLabel("Palette");
    pop.add<wb::Label>("Inside");
    int closed = 0;
    pop.onClosed([&] { ++closed; });
    f.frame();
    CHECK_FALSE(describe(pop).actions.has(AccessAction::Dismiss));  // closed: nothing to dismiss
    pop.open(anchor);
    f.frame();
    wb::AccessInfo info = describe(pop);
    CHECK(info.role == AccessRole::Group);
    CHECK(info.name == "Palette");
    CHECK(info.actions.has(AccessAction::Dismiss));

    f.key(wb::Key::Escape);
    CHECK_FALSE(pop.isOpen());
    CHECK(closed == 1);
    pop.open(anchor);
    f.activate();
    CHECK(f.act(pop, AccessAction::Dismiss));
    CHECK_FALSE(pop.isOpen());
    CHECK(closed == 2);  // one close, as Escape

    pop.setDismissible(false);
    pop.open(anchor);
    f.frame();
    CHECK_FALSE(describe(pop).actions.has(AccessAction::Dismiss));  // Escape leaves it too
    CHECK_FALSE(f.act(pop, AccessAction::Dismiss));
    CHECK(pop.isOpen());
}

TEST_CASE("Tooltip exposes role name value states and actions") {
    Fixture f;
    auto& b = f.col.add<wb::Button>("Save");
    b.setTooltip("Save the file");
    f.frame();
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{wb::PointerAction::Move, wb::PointerType::Mouse, b.bounds().center()});
    f.frame();
    f.frame(0.6);
    wb::Widget* tip = findType(f.win.overlay(), "Tooltip");
    REQUIRE(tip != nullptr);
    REQUIRE(tip->visible());
    const wb::AccessInfo info = describe(*tip);
    CHECK(info.role == AccessRole::Tooltip);
    CHECK(info.name == "Save the file");
    CHECK(info.actions == wb::AccessActions{});
}

TEST_CASE("Menu exposes role name value states and actions") {
    Fixture f;
    auto& anchor = f.col.add<wb::Button>("Anchor");
    auto& m = f.win.overlay().add<wb::Menu>();
    m.addAction("Open", [] {});
    int closed = 0;
    m.onClosed([&] { ++closed; });
    f.frame();
    m.showBelow(anchor, true);
    f.frame();
    const wb::AccessInfo info = describe(m);
    CHECK(info.role == AccessRole::Menu);
    CHECK(info.actions.has(AccessAction::Dismiss));
    CHECK_FALSE(info.actions.has(AccessAction::Activate));

    f.key(wb::Key::Escape);
    CHECK_FALSE(m.isOpen());
    CHECK(closed == 1);
    m.showBelow(anchor, true);
    f.activate();
    CHECK(f.act(m, AccessAction::Dismiss));
    CHECK_FALSE(m.isOpen());
    CHECK(closed == 2);  // as Escape
}

TEST_CASE("MenuItem exposes role name value states and actions") {
    Fixture f;
    auto& anchor = f.col.add<wb::Button>("Anchor");
    auto& m = f.win.overlay().add<wb::Menu>();
    wb::Command& grid = f.cmd("grid", "Show &Grid", wb::Shortcut::parse("Primary+G"));
    grid.setCheckable(true);
    int fired = 0;
    grid.onTriggered([&] { ++fired; });
    wb::Command& off = f.cmd("off", "Disabled");
    off.setEnabled(false);
    wb::MenuItem& gridItem = m.addCommand(grid);
    wb::MenuItem& offItem = m.addCommand(off);
    wb::Menu& sub = m.addSubmenu("More");
    sub.addAction("Deep", [] {});
    wb::MenuItem& moreItem = itemOf(m, "More");
    int subOpened = 0;
    sub.onAboutToOpen([&](wb::Widget&, wb::Vec2) { ++subOpened; });
    f.frame();

    wb::AccessInfo info = describe(gridItem);
    CHECK(info.role == AccessRole::MenuItem);
    CHECK(info.name == "Show Grid");
    CHECK(info.description == "Ctrl+G");
    CHECK(info.states.checkable);
    CHECK_FALSE(info.states.checked);
    CHECK_FALSE(info.states.expandable);
    CHECK(info.actions.has(AccessAction::Activate));
    CHECK_FALSE(info.actions.has(AccessAction::Expand));
    CHECK(describe(offItem).states.disabled);
    CHECK_FALSE(describe(offItem).states.checkable);
    info = describe(moreItem);
    CHECK(info.states.expandable);
    CHECK_FALSE(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Expand));

    // Enter on the item, then Activate: one trigger each, the menu closed each time.
    m.showBelow(anchor, true);
    f.frame();
    REQUIRE(gridItem.hasFocus());
    f.key(wb::Key::Enter);
    CHECK(fired == 1);
    CHECK_FALSE(m.isOpen());
    CHECK(describe(gridItem).states.checked);
    m.showBelow(anchor, true);
    f.activate();
    CHECK(f.act(gridItem, AccessAction::Activate));
    CHECK(fired == 2);
    CHECK_FALSE(m.isOpen());
    CHECK_FALSE(describe(gridItem).states.checked);

    // Right on the submenu item, then Expand: the submenu opens once each.
    m.showBelow(anchor, true);
    f.frame();
    moreItem.focus();
    f.key(wb::Key::Right);
    CHECK(sub.isOpen());
    CHECK(subOpened == 1);
    CHECK(describe(moreItem).states.expanded);
    CHECK_FALSE(describe(moreItem).actions.has(AccessAction::Expand));
    sub.close();
    f.frame();
    CHECK(f.act(moreItem, AccessAction::Expand));
    CHECK(sub.isOpen());
    CHECK(subOpened == 2);
    f.act(offItem, AccessAction::Activate);  // disabled: nothing happens
    CHECK(m.isOpen());
}

TEST_CASE("MenuBar and MenuBarItem expose role name value states and actions") {
    Fixture f;
    auto& bar = f.col.add<wb::MenuBar>();
    wb::Menu& file = bar.addMenu("&File");
    file.addAction("Quit", [] {});
    int opened = 0, closed = 0;
    file.onAboutToOpen([&](wb::Widget&, wb::Vec2) { ++opened; });
    file.onClosed([&] { ++closed; });
    f.frame();
    auto* title = dynamic_cast<wb::MenuBarItem*>(findType(bar, "MenuBarItem"));
    REQUIRE(title != nullptr);
    CHECK(describe(bar).role == AccessRole::MenuBar);
    wb::AccessInfo info = describe(*title);
    CHECK(info.role == AccessRole::MenuItem);
    CHECK(info.name == "File");
    CHECK(info.states.expandable);
    CHECK_FALSE(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Activate));

    // A press on the title opens and closes the menu; so does Activate.
    f.click(*title);
    CHECK(file.isOpen());
    CHECK(opened == 1);
    info = describe(*title);
    CHECK(info.states.expanded);
    CHECK_FALSE(info.states.checked);
    f.click(*title);
    CHECK_FALSE(file.isOpen());
    CHECK(closed == 1);
    f.activate();
    CHECK(f.act(*title, AccessAction::Activate));
    CHECK(file.isOpen());
    CHECK(opened == 2);
    CHECK(f.act(*title, AccessAction::Activate));
    CHECK_FALSE(file.isOpen());
    CHECK(closed == 2);
}

TEST_CASE("Toolbar ToolButton and ToolbarOverflow expose role name value states and actions") {
    Fixture f;
    auto& tb = f.col.add<wb::Toolbar>();
    wb::Command& bold = f.cmd("bold", "&Bold", wb::Shortcut::parse("Primary+B"));
    bold.setCheckable(true);
    int fired = 0;
    bold.onTriggered([&] { ++fired; });
    wb::ToolButton& b = tb.addCommand(bold);
    for (int i = 0; i < 12; ++i) tb.addCommand(f.cmd("c" + std::to_string(i), "Command " + std::to_string(i)));
    f.frame();
    f.frame();
    CHECK(describe(tb).role == AccessRole::Toolbar);
    wb::AccessInfo info = describe(b);
    CHECK(info.role == AccessRole::Button);
    CHECK(info.name == "Bold");
    CHECK(info.description == "Bold (Ctrl+B)");
    CHECK(info.states.checkable);
    CHECK_FALSE(info.states.checked);
    CHECK(info.actions.has(AccessAction::Activate));

    f.click(b);
    CHECK(fired == 1);
    CHECK(describe(b).states.checked);
    f.activate();
    CHECK(f.act(b, AccessAction::Activate));
    CHECK(fired == 2);  // as a click
    CHECK_FALSE(describe(b).states.checked);
    bold.setEnabled(false);
    f.frame();
    CHECK(describe(b).states.disabled);
    f.act(b, AccessAction::Activate);  // disabled: nothing happens
    CHECK(fired == 2);

    wb::ToolbarOverflow* more = tb.overflowButton();
    REQUIRE(more != nullptr);
    REQUIRE(more->visible());
    info = describe(*more);
    CHECK(info.role == AccessRole::Button);
    CHECK(info.name == "More");
    CHECK(info.actions.has(AccessAction::Activate));
    CHECK_FALSE(info.states.expanded);
    f.click(*more);
    REQUIRE(tb.overflowMenu() != nullptr);
    CHECK(tb.overflowMenu()->isOpen());
    CHECK(describe(*more).states.expanded);
    tb.overflowMenu()->close();
    f.frame();
    CHECK(f.act(*more, AccessAction::Activate));
    CHECK(tb.overflowMenu()->isOpen());  // as the click
}

TEST_CASE("Splitter exposes role name value states and actions") {
    Fixture f;
    auto& sp = f.col.add<wb::Splitter>(wb::Orientation::Horizontal);
    sp.layout().preferred = wb::Size{400, 100};
    for (int i = 0; i < 3; ++i) sp.add<wb::Widget>().layout().preferred = wb::Size{100, 100};
    int moved = 0, changed = 0;
    sp.onHandleMoved([&](std::size_t) { ++moved; });
    sp.onSizesChanged([&] { ++changed; });
    f.frame();
    f.frame();
    CHECK(describe(sp).role == AccessRole::Splitter);
    CHECK_FALSE(describe(sp).actions.has(AccessAction::Activate));

    f.activate();
    const wb::AccessNode& h1 = f.part(sp, 0);
    CHECK(h1.info.role == AccessRole::Slider);
    CHECK(h1.info.name == "Splitter handle 1");
    REQUIRE(h1.info.range.has_value());
    CHECK(h1.info.range->min == 0);
    CHECK(h1.info.range->max == doctest::Approx(400));
    CHECK(h1.info.range->step == doctest::Approx(wb::Splitter::kKeyStep));
    const double start = h1.info.range->now;
    CHECK(start > 0);
    CHECK(h1.info.actions.has(AccessAction::Increment));
    CHECK(h1.info.actions.has(AccessAction::Decrement));
    CHECK(f.part(sp, 1).info.name == "Splitter handle 2");
    CHECK(f.tree().node(partOf(sp, 2)) == nullptr);  // two handles

    // Right on the focused handle, then Increment: one move of kKeyStep each.
    const float pane0 = sp.sizes()[0];
    REQUIRE(sp.focusHandle(0));
    f.key(wb::Key::Right);
    CHECK(moved == 1);
    CHECK(changed == 1);
    CHECK(sp.sizes()[0] == doctest::Approx(pane0 + wb::Splitter::kKeyStep));
    CHECK(f.actOn(partOf(sp, 0), AccessAction::Increment));
    CHECK(moved == 2);
    CHECK(changed == 2);
    CHECK(sp.sizes()[0] == doctest::Approx(pane0 + 2 * wb::Splitter::kKeyStep));
    CHECK(f.part(sp, 0).info.range->now == doctest::Approx(start + 2 * wb::Splitter::kKeyStep));
    f.key(wb::Key::Left);
    CHECK(f.actOn(partOf(sp, 0), AccessAction::Decrement));
    CHECK(moved == 4);
    CHECK(changed == 4);
    CHECK(sp.sizes()[0] == doctest::Approx(pane0));

    // At a pane's minimum neither the key nor Decrement moves.
    sp.children()[0]->layout().minSize = {pane0, 0};
    f.frame();
    f.key(wb::Key::Left);
    CHECK(moved == 4);
    f.actOn(partOf(sp, 0), AccessAction::Decrement);
    CHECK(moved == 4);
    CHECK(changed == 4);
}

TEST_CASE("an action on a splitter handle stays between the panes it was asked for") {
    Fixture f;
    auto& sp = f.col.add<wb::Splitter>(wb::Orientation::Horizontal);
    sp.layout().preferred = wb::Size{400, 100};
    std::vector<wb::Widget*> panes;
    for (int i = 0; i < 4; ++i) {
        panes.push_back(&sp.add<wb::Widget>());
        panes.back()->layout().preferred = wb::Size{90, 100};
    }
    std::vector<std::size_t> moved;
    sp.onHandleMoved([&](std::size_t h) { moved.push_back(h); });
    f.frame();
    f.frame();
    f.activate();
    const auto read = [&] { return f.tree().node(partOf(sp, 0))->partsChange; };
    const std::uint64_t before = read();
    f.frame();
    CHECK(read() == before);

    // The first pane goes, before the action runs and before a layout: the last handle is still that.
    REQUIRE(f.ctx.requestAccessibilityAction(partOf(sp, 2), AccessAction::Increment));
    panes[0]->remove(wb::Transition::Immediate);
    const float at = panes[2]->bounds().w;
    f.frame();
    f.frame();
    CHECK(moved.size() == 1);
    CHECK(panes[2]->bounds().w > at);

    // The handles were numbered again since the read: refused.
    CHECK(read() != before);
    CHECK_FALSE(f.ctx.requestAccessibilityAction(partOf(sp, 1), AccessAction::Increment, {}, before));

    // A layout between the request and its run (a layout measured by the app).
    moved.clear();
    REQUIRE(f.ctx.requestAccessibilityAction(partOf(sp, 1), AccessAction::Increment));
    panes[1]->setVisible(false);
    sp.arrange(sp.bounds());
    f.frame();
    f.frame();
    CHECK(moved == std::vector<std::size_t>{0});

    // A pane beside the handle went: nothing moves.
    moved.clear();
    REQUIRE(f.ctx.requestAccessibilityAction(partOf(sp, 0), AccessAction::Increment));
    panes[2]->setVisible(false);
    panes[1]->setVisible(true);
    sp.arrange(sp.bounds());
    f.frame();
    f.frame();
    CHECK(moved.empty());
}

TEST_CASE("an action on a tab stays on the tab it was asked for") {
    Fixture f;
    auto& bar = f.col.add<wb::TabBar>();
    for (const char* t : {"a", "b", "c"}) bar.addTab({.text = t});
    f.frame();
    f.activate();
    const auto current = [&] { return bar.current() ? bar.tab(*bar.current()).text : std::string(); };
    const auto ask = [&](int tab) { return f.ctx.requestAccessibilityAction(partOf(bar, tab), AccessAction::Activate); };

    // A tab goes and another comes before the action runs.
    REQUIRE(ask(2));
    bar.removeTab(0);
    bar.addTab({.text = "d"});
    f.frame();
    CHECK(current() == "c");  // b, c, d
    f.frame();

    // Tabs were moved, and its text changed.
    REQUIRE(ask(0));
    bar.moveTab(0, 2);
    bar.setTab(2, {.text = "B"});
    f.frame();
    CHECK(current() == "B");  // c, d, B
    f.frame();

    // The tab went.
    REQUIRE(ask(0));
    bar.removeTab(0);
    bar.insertTab(0, {.text = "e"});
    f.frame();
    CHECK(current() == "B");  // e, d, B
    f.frame();

    // Refused until a change is described, and with a number read before it.
    const std::uint64_t read = f.part(bar, 1).partsChange;
    bar.insertTab(0, {.text = "f"});
    CHECK_FALSE(ask(1));
    f.frame();
    f.frame();
    CHECK_FALSE(f.ctx.requestAccessibilityAction(partOf(bar, 1), AccessAction::Activate, {}, read));
    REQUIRE(ask(1));
    f.frame();
    CHECK(current() == "e");
}

TEST_CASE("a bound tab and a bound splitter handle are followed") {
    Fixture f;
    auto& bar = f.col.add<wb::TabBar>();
    for (const char* t : {"a", "b", "c"}) bar.addTab({.text = t});
    auto& sp = f.col.add<wb::Splitter>(wb::Orientation::Horizontal);
    sp.layout().preferred = wb::Size{400, 100};
    std::vector<wb::Widget*> panes;
    for (int i = 0; i < 3; ++i) panes.push_back(&sp.add<wb::Widget>());
    std::vector<std::size_t> moved;
    sp.onHandleMoved([&](std::size_t h) { moved.push_back(h); });
    sp.setSizes({130, 130, 130});
    f.frame();
    f.activate();
    wb::detail::AccessBinding tab, handle;
    tab.bind(f.ctx, partOf(bar, 2));
    handle.bind(f.ctx, partOf(sp, 1));
    panes[0]->remove(wb::Transition::Immediate);
    for (int i = 0; i < 3; ++i) {
        bar.insertTab(0, {.text = "new"});
        f.frame();
        bar.moveTab(1, 0);
    }
    CHECK(tab.request(f.ctx, AccessAction::Activate));
    f.frame();
    CHECK(bar.tab(bar.current().value()).text == "c");
    CHECK(handle.request(f.ctx, AccessAction::Increment));
    f.frame();
    CHECK(moved == std::vector<std::size_t>{0});
    bar.removeTab(bar.current().value());
    CHECK_FALSE(tab.request(f.ctx, AccessAction::Activate));
}

TEST_CASE("TabBar exposes role name value states and actions") {
    Fixture f;
    auto& bar = f.col.add<wb::TabBar>();
    bar.addTab({.text = "One"});
    bar.addTab({.text = "Two", .tooltip = "The second"});
    bar.addTab({.text = "Three"});
    std::vector<std::optional<std::size_t>> changes;
    bar.onCurrentChanged([&](std::optional<std::size_t> i) { changes.push_back(i); });
    f.frame();
    CHECK(describe(bar).role == AccessRole::TabList);
    CHECK_FALSE(describe(bar).actions.has(AccessAction::Activate));

    f.activate();
    const wb::AccessNode& two = f.part(bar, 1);
    CHECK(two.info.role == AccessRole::Tab);
    CHECK(two.info.name == "Two");
    CHECK(two.info.description == "The second");
    CHECK(two.info.rowIndex == 1);
    CHECK(two.info.states.selectable);
    CHECK_FALSE(two.info.states.selected);
    CHECK(two.info.actions.has(AccessAction::Activate));
    CHECK(f.part(bar, 0).info.states.selected);
    CHECK(f.part(bar, 2).info.rowIndex == 2);

    // A click on a tab, then Activate on another: one currentChanged each.
    f.clickAt(bar.tabRect(1).center());
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == 1);
    CHECK(f.actOn(partOf(bar, 2), AccessAction::Activate));
    REQUIRE(changes.size() == 2);
    CHECK(changes[1] == 2);
    CHECK(bar.current() == 2);
    CHECK(f.part(bar, 2).info.states.selected);
    // The current tab again: neither the click nor Activate emits.
    f.clickAt(bar.tabRect(2).center());
    CHECK(f.actOn(partOf(bar, 2), AccessAction::Activate));
    CHECK(changes.size() == 2);
}

TEST_CASE("a disabled tab is told as disabled and takes no action") {
    Fixture f;
    auto& bar = f.col.add<wb::TabBar>();
    bar.addTab({.text = "One"});
    bar.addTab({.text = "Two", .tooltip = "Not yet", .enabled = false});
    int changes = 0;
    bar.onCurrentChanged([&](std::optional<std::size_t>) { ++changes; });
    f.activate();
    CHECK_FALSE(f.part(bar, 0).info.states.disabled);
    const wb::AccessNode& two = f.part(bar, 1);
    CHECK(two.info.states.disabled);
    CHECK(two.info.description == "Not yet");
    CHECK_FALSE(two.info.actions.has(AccessAction::Activate));
    f.actOn(partOf(bar, 1), AccessAction::Activate);
    CHECK(bar.current() == std::size_t{0});
    CHECK(changes == 0);
    bar.setTab(1, {.text = "Two"});
    f.frame();
    f.frame();
    CHECK_FALSE(f.part(bar, 1).info.states.disabled);
    CHECK(f.actOn(partOf(bar, 1), AccessAction::Activate));
    CHECK(changes == 1);
}

TEST_CASE("a Dropdown's disabled entry is told as disabled and takes no action") {
    Fixture f;
    auto& d = f.col.add<wb::Dropdown>(std::vector<std::string>{"Red", "Green"});
    d.setItemEnabled(1, false);
    int changes = 0;
    d.onChange([&](std::size_t) { ++changes; });
    f.activate();
    d.open();
    f.frame();
    f.frame();
    std::vector<wb::Widget*> items;
    for (const auto& popup : f.win.overlay().children())
        if (wb::Widget* first = findType(*popup, "DropdownItem"))
            for (const auto& c : first->parent()->children()) items.push_back(c.get());
    REQUIRE(items.size() == 2);
    const wb::AccessNode* red = f.tree().node(idOf(*items[0]));
    const wb::AccessNode* green = f.tree().node(idOf(*items[1]));
    REQUIRE((red && green));
    CHECK_FALSE(red->info.states.disabled);
    CHECK(green->info.states.disabled);
    for (const AccessAction a : {AccessAction::Activate, AccessAction::Focus}) {
        CHECK(red->info.actions.has(a));
        CHECK_FALSE(green->info.actions.has(a));
    }
    f.act(*items[1], AccessAction::Activate);
    f.act(*items[1], AccessAction::Focus);
    CHECK(changes == 0);
    CHECK_FALSE(items[1]->hasFocus());
    CHECK(d.isOpen());
}

TEST_CASE("a ComboBox's disabled row is told as disabled and takes no action") {
    Fixture f;
    auto& c = f.col.add<wb::ComboBox>(std::vector<std::string>{"Red", "Green"});
    c.setItemEnabled(1, false);
    int chosen = 0;
    c.onItemChosen([&](std::size_t) { ++chosen; });
    f.activate();
    c.open();
    f.frame();
    f.frame();
    wb::Widget* list = nullptr;
    for (const auto& popup : f.win.overlay().children())
        if (wb::Widget* found = findType(*popup, "ComboList")) list = found;
    REQUIRE(list);
    CHECK_FALSE(f.part(*list, 0).info.states.disabled);
    CHECK(f.part(*list, 1).info.states.disabled);
    CHECK_FALSE(f.part(*list, 1).info.actions.has(AccessAction::Activate));
    CHECK_FALSE(f.part(*list, 1).info.actions.has(AccessAction::Focus));
    f.actOn(partOf(*list, 1), AccessAction::Activate);
    f.actOn(partOf(*list, 1), AccessAction::Focus);
    CHECK(chosen == 0);
    CHECK(c.highlighted() == std::size_t{0});
    // An open list follows at once.
    c.setItemEnabled(1, true);
    f.frame();
    f.frame();
    CHECK_FALSE(f.part(*list, 1).info.states.disabled);
}

TEST_CASE("Activate on a ComboBox's row chooses it as a click does") {
    // Who removes the ComboBox: nobody, itemChosen's handler or committed's.
    for (const int remover : {0, 1, 2}) {
        CAPTURE(remover);
        Fixture f;
        auto& c = f.col.add<wb::ComboBox>(std::vector<std::string>{"Red", "Green"});
        std::vector<std::string> log;
        bool gone = false;
        c.destroyed.connect([&] { gone = true; });
        c.onChange([&](const std::string&) { log.push_back("changed"); });  // not for a chosen item
        c.onItemChosen([&](std::size_t i) {
            log.push_back("chosen " + std::to_string(i));
            if (remover == 1) c.remove();
        });
        c.onCommit([&](const std::string& s) {
            log.push_back("commit " + s);
            if (remover == 2) c.remove();
        });
        int felt = 0;
        const wb::ScopedConnection conn =
            f.ctx.feedback.connect([&](wb::UiFeedback what, wb::Widget*) { felt += what == wb::UiFeedback::Activate; });
        f.activate();
        c.open();
        f.frame();
        f.frame();
        wb::Widget* list = findType(f.win.overlay(), "ComboList");
        REQUIRE(list);
        CHECK(f.part(*list, 1).info.actions.has(AccessAction::Activate));
        CHECK(f.actOn(partOf(*list, 1), AccessAction::Activate));
        CHECK(log == std::vector<std::string>{"chosen 1", "commit Green"});
        CHECK(felt == 1);
        CHECK(gone == (remover != 0));
        if (gone) {
            CHECK_FALSE(findType(f.win.overlay(), "ComboList"));
        } else {
            CHECK(c.text() == "Green");
            CHECK_FALSE(c.isOpen());
        }
    }
    // A field made read-only while its list is open chooses nothing.
    Fixture f;
    auto& c = f.col.add<wb::ComboBox>(std::vector<std::string>{"Red", "Green"});
    int chosen = 0, felt = 0;
    c.onItemChosen([&](std::size_t) { ++chosen; });
    const wb::ScopedConnection conn = f.ctx.feedback.connect(
        [&](wb::UiFeedback what, wb::Widget*) { felt += what == wb::UiFeedback::Activate; });
    f.activate();
    c.open();
    c.setReadOnly(true);
    f.frame();
    f.frame();
    wb::Widget* list = findType(f.win.overlay(), "ComboList");
    REQUIRE(list);
    f.actOn(partOf(*list, 1), AccessAction::Activate);
    CHECK(chosen == 0);
    CHECK(felt == 0);
    CHECK(c.text().empty());
}

TEST_CASE("a ComboBox's last enabled row is not told as focused once it is disabled") {
    Fixture f;
    auto& c = f.col.add<wb::ComboBox>(std::vector<std::string>{"Red", "Green"});
    c.setItemEnabled(1, false);
    f.activate();
    c.open();
    f.frame();
    f.frame();
    wb::Widget* list = findType(f.win.overlay(), "ComboList");
    REQUIRE(list);
    CHECK(f.part(*list, 0).info.states.focused);
    c.setItemEnabled(0, false);
    f.frame();
    f.frame();
    CHECK_FALSE(c.highlighted());
    for (const int i : {0, 1}) {
        CHECK_FALSE(f.part(*list, i).info.states.focused);
        CHECK_FALSE(f.part(*list, i).info.states.selected);
    }
}

TEST_CASE("a Dropdown's list that takes the focus itself has the Dropdown's name") {
    Fixture f;
    auto& d = f.col.add<wb::Dropdown>(std::vector<std::string>{"Red", "Green"});
    d.setLabel("Colour");
    d.open();
    f.frame();
    wb::Widget* item = findType(f.win.overlay(), "DropdownItem");
    REQUIRE(item);
    wb::Widget& area = *item->parent();
    CHECK(describe(area).name.empty());  // it takes no focus: only the popup is named
    d.setItemEnabled(0, false).setItemEnabled(1, false);
    CHECK(describe(area).states.focusable);
    CHECK(describe(area).name == "Colour");
}

TEST_CASE("a tab's accessibility rect ends where the bar's overflow button begins") {
    Fixture f;
    auto& bar = f.col.add<wb::TabBar>();
    for (int i = 0; i < 20; ++i) bar.addTab({.text = "Tab number " + std::to_string(i)});
    f.activate();
    const Rect strip = bar.stripRect();
    REQUIRE(strip.w < bar.bounds().w);
    bool cut = false;
    for (int i = 0; i < 20; ++i) {
        CAPTURE(i);
        const wb::AccessNode* n = f.tree().node(partOf(bar, i));
        REQUIRE(n != nullptr);
        const Rect tab = bar.tabRect(static_cast<std::size_t>(i));
        const Rect shows = tab.intersect(strip);
        if (shows.empty()) CHECK(n->rect.empty());
        else CHECK(n->rect == shows);
        cut = cut || (!shows.empty() && shows.w < tab.w);
    }
    CHECK(cut);
}

TEST_CASE("TabView exposes role name value states and actions") {
    Fixture f;
    auto& view = f.col.add<wb::TabView>();
    view.addPage<wb::Label>({.text = "General"}, "general page");
    view.addPage<wb::Label>({.text = "Advanced"}, "advanced page");
    f.frame();
    wb::AccessInfo info = describe(view);
    CHECK(info.role == AccessRole::TabPanel);
    CHECK(info.name == "General");
    view.setCurrent(1);
    CHECK(describe(view).name == "Advanced");
}

TEST_CASE("Dialog exposes role name value states and actions") {
    Fixture f;
    auto& behind = f.col.add<wb::Button>("Behind");
    auto& d = f.win.overlay().add<wb::Dialog>("Settings");
    d.addButton("OK", wb::Dialog::Accepted, true);
    std::vector<int> results;
    d.onFinished([&](int r) { results.push_back(r); });
    f.frame();
    CHECK_FALSE(describe(d).states.modal);
    d.open();
    f.frame();
    wb::AccessInfo info = describe(d);
    CHECK(info.role == AccessRole::Dialog);
    CHECK(info.name == "Settings");
    CHECK(info.states.modal);
    CHECK(info.actions.has(AccessAction::Dismiss));
    CHECK_FALSE(info.actions.has(AccessAction::Activate));

    f.key(wb::Key::Escape);
    REQUIRE(results.size() == 1);
    CHECK(results[0] == wb::Dialog::Rejected);
    d.open();
    f.activate();
    CHECK(f.act(d, AccessAction::Dismiss));
    REQUIRE(results.size() == 2);  // one reject, as Escape
    CHECK(results[1] == wb::Dialog::Rejected);
    CHECK_FALSE(d.isOpen());
    CHECK(f.inTree(behind));

    d.setEscapeRejects(false);
    d.open();
    f.frame();
    CHECK_FALSE(describe(d).actions.has(AccessAction::Dismiss));
    CHECK_FALSE(f.act(d, AccessAction::Dismiss));
    CHECK(d.isOpen());
}

TEST_CASE("FileDialog exposes role name value states and actions") {
    Fixture f;
    auto fs = std::make_shared<wb::MemoryFileSystem>();
    std::vector<bool> answers;
    wb::FileDialog* d = wb::openFileDialog(f.win, fs, {}, [&](const wb::FileDialogResult& r) { answers.push_back(r.accepted); });
    REQUIRE(d != nullptr);
    f.frame();
    const wb::AccessInfo info = describe(*d);
    CHECK(info.role == AccessRole::Dialog);
    CHECK_FALSE(d->title().empty());
    CHECK(info.name == d->title());
    CHECK(info.states.modal);
    CHECK(info.actions.has(AccessAction::Dismiss));
    f.activate();
    CHECK(f.act(*d, AccessAction::Dismiss));
    REQUIRE(answers.size() == 1);  // Cancel's answer, as Escape
    CHECK_FALSE(answers[0]);
}

TEST_CASE("Toast exposes role name value states and actions") {
    Fixture f;
    int undone = 0;
    wb::Toast& t = wb::notify(f.win, "Saved", {.seconds = 0, .actionText = "Undo", .action = [&] { ++undone; }});
    wb::Toast& plain = wb::notify(f.win, "Copied", {.seconds = 0});
    wb::Toast& fixed = wb::notify(f.win, "Fixed", {.seconds = 0, .closable = false});
    int closed = 0, plainClosed = 0;
    t.onClosed([&] { ++closed; });
    plain.onClosed([&] { ++plainClosed; });
    f.frame();
    wb::AccessInfo info = describe(plain);
    CHECK(info.role == AccessRole::Status);
    CHECK(info.name == "Copied");
    CHECK(info.live == wb::AccessLive::Polite);
    CHECK(info.actions.has(AccessAction::Dismiss));
    CHECK_FALSE(describe(fixed).actions.has(AccessAction::Dismiss));

    wb::Widget* action = findType(t, "Button");
    REQUIRE(action != nullptr);
    info = describe(*action);
    CHECK(info.role == AccessRole::Button);
    CHECK(info.name == "Undo");
    CHECK(info.actions.has(AccessAction::Activate));

    f.activate();
    CHECK(f.act(plain, AccessAction::Dismiss));
    CHECK(plainClosed == 1);  // close(): one `closed`
    CHECK(f.act(*action, AccessAction::Activate));
    CHECK(undone == 1);  // as a click: the action, then the toast closes
    CHECK(closed == 1);
    CHECK_FALSE(f.act(fixed, AccessAction::Dismiss));
}

TEST_CASE("a toast announces its text once") {
    Fixture f;
    f.activate();
    wb::notify(f.win, "Saved", {.seconds = 0});
    for (int i = 0; i < 4; ++i) f.frame();
    REQUIRE(f.bridge.count(Kind::Announcement) == 1);
    CHECK(f.bridge.last(Kind::Announcement)->text == "Saved");
    CHECK(f.bridge.last(Kind::Announcement)->live == wb::AccessLive::Polite);
}

TEST_CASE("a toast above a modal dialog is announced and dismissible") {
    Fixture f;
    auto& behind = f.col.add<wb::Button>("Behind");
    auto& d = f.win.overlay().add<wb::Dialog>("Settings");
    d.addButton("OK", wb::Dialog::Accepted, true);
    f.activate();
    d.open();
    f.frame();
    REQUIRE_FALSE(f.inTree(behind));
    f.bridge.clear();
    wb::Toast& t = wb::notify(f.win, "Saved", {.seconds = 0});
    int closed = 0;
    t.onClosed([&] { ++closed; });
    for (int i = 0; i < 4; ++i) f.frame();
    REQUIRE(f.bridge.count(Kind::Announcement) == 1);
    CHECK(f.bridge.last(Kind::Announcement)->text == "Saved");
    CHECK(f.inTree(t));
    CHECK_FALSE(f.inTree(behind));  // the rest stays covered
    CHECK(f.act(t, AccessAction::Dismiss));
    CHECK(closed == 1);
    CHECK(d.isOpen());
    d.reject();
    for (int i = 0; i < 3; ++i) f.frame();
    CHECK(f.bridge.count(Kind::Announcement) == 1);  // not again when the dialog closes
}

TEST_CASE("DockPanel exposes role name value states and actions") {
    Fixture f;
    auto& space = f.col.add<wb::DockSpace>();
    space.layout().preferred = wb::Size{400, 250};
    wb::DockPanel& scene = space.addPanel("scene", "Scene");
    wb::DockPanel& insp = space.addPanel("insp", "Inspector", {"scene", wb::DockSide::Right, 0.3f});
    scene.add<wb::Button>("In scene");
    insp.add<wb::Button>("In inspector");
    int changes = 0;
    space.activePanelChanged.connect([&](wb::DockPanel*) { ++changes; });
    f.frame();
    f.frame();
    const wb::AccessInfo info = describe(insp);
    CHECK(info.role == AccessRole::Group);
    CHECK(info.name == "Inspector");
    CHECK(info.actions.has(AccessAction::Activate));

    scene.activate();
    f.frame();
    CHECK(space.activePanel() == &scene);
    const int byHand = changes;
    f.activate();
    CHECK(f.act(insp, AccessAction::Activate));
    CHECK(space.activePanel() == &insp);
    CHECK(changes == byHand + 1);  // activate(), as by hand
}

namespace {

struct Thing {
    std::string name;
    std::string locked;
};

// A grid over `things`: "name" (writable) and "locked" (no setter) in category General, and an
// Object row "obj" with one child.
struct GridFixture : Fixture {
    std::vector<Thing> things;
    wb::PropertyGrid& grid = col.add<wb::PropertyGrid>();

    explicit GridFixture(std::vector<Thing> t) : things(std::move(t)) {
        grid.layout().preferred = wb::Size{400, 280};
        wb::PropertySet s;
        s.objects = things.size();
        wb::PropertyDesc name;
        name.id = "name";
        name.type = wb::PropertyType::String;
        name.meta.category = "General";
        name.get = [this](std::size_t o) -> wb::PropertyValue { return things.at(o).name; };
        name.set = [this](std::size_t o, const wb::PropertyValue& v) { things.at(o).name = std::get<std::string>(v); };
        s.properties.push_back(name);
        wb::PropertyDesc locked;
        locked.id = "locked";
        locked.type = wb::PropertyType::String;
        locked.meta.category = "General";
        locked.get = [this](std::size_t o) -> wb::PropertyValue { return things.at(o).locked; };
        s.properties.push_back(locked);
        wb::PropertyDesc obj;
        obj.id = "obj";
        obj.type = wb::PropertyType::Object;
        obj.meta.category = "General";
        obj.children = [] {
            wb::PropertyDesc inner;
            inner.id = "inner";
            inner.type = wb::PropertyType::String;
            inner.get = [](std::size_t) -> wb::PropertyValue { return std::string("x"); };
            return std::vector<wb::PropertyDesc>{inner};
        };
        s.properties.push_back(obj);
        grid.setProperties(std::move(s));
        frame();
        frame();
    }
    wb::PropertyRow& row(std::string id) {
        wb::PropertyRow* r = grid.rowFor({std::move(id)});
        REQUIRE(r != nullptr);
        return *r;
    }
};

}  // namespace

TEST_CASE("PropertyRow exposes role name value states and actions") {
    GridFixture f({{"Ann", "fixed"}});
    wb::AccessInfo info = describe(f.row("name"));
    CHECK(info.role == AccessRole::Row);
    CHECK(info.name == "Name");
    CHECK(info.value == "Ann");
    CHECK_FALSE(info.states.readOnly);
    CHECK_FALSE(info.states.mixed);
    CHECK_FALSE(info.states.expandable);
    CHECK_FALSE(info.actions.has(AccessAction::Expand));
    CHECK_FALSE(info.actions.has(AccessAction::Activate));
    info = describe(f.row("locked"));
    CHECK(info.value == "fixed");
    CHECK(info.states.readOnly);

    wb::PropertyRow& obj = f.row("obj");
    info = describe(obj);
    CHECK(info.states.expandable);
    CHECK_FALSE(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Expand));
    CHECK_FALSE(info.actions.has(AccessAction::Collapse));

    // Right and Left on the focused row, then Expand and Collapse: the same expansion.
    obj.focus();
    f.key(wb::Key::Right);
    CHECK(obj.expanded());
    CHECK(f.grid.rowFor({"obj", "inner"}) != nullptr);
    f.key(wb::Key::Left);
    CHECK_FALSE(obj.expanded());
    f.activate();
    CHECK(f.act(obj, AccessAction::Expand));
    CHECK(obj.expanded());
    CHECK(f.grid.rowFor({"obj", "inner"}) != nullptr);
    info = describe(obj);
    CHECK(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Collapse));
    CHECK_FALSE(f.act(obj, AccessAction::Expand));  // already expanded
    CHECK(f.act(obj, AccessAction::Collapse));
    CHECK_FALSE(obj.expanded());
}

TEST_CASE("a PropertyRow with differing values is mixed") {
    GridFixture f({{"Ann", "a"}, {"Bob", "a"}});
    const wb::AccessInfo info = describe(f.row("name"));
    CHECK(info.states.mixed);
    CHECK_FALSE(describe(f.row("locked")).states.mixed);
    CHECK(describe(f.row("locked")).value == "a");
}

TEST_CASE("PropertyCategory exposes role name value states and actions") {
    GridFixture f({{"Ann", "fixed"}});
    wb::PropertyCategory* cat = f.grid.category("General");
    REQUIRE(cat != nullptr);
    wb::AccessInfo info = describe(*cat);
    CHECK(info.role == AccessRole::TreeItem);
    CHECK(info.name == "General");
    CHECK(info.states.expandable);
    CHECK(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Collapse));
    CHECK_FALSE(info.actions.has(AccessAction::Expand));
    CHECK(info.actions.has(AccessAction::Activate));

    cat->focus();
    f.key(wb::Key::Left);
    CHECK_FALSE(cat->expanded());
    f.key(wb::Key::Right);
    CHECK(cat->expanded());
    f.click(*cat);
    CHECK_FALSE(cat->expanded());
    f.click(*cat);
    CHECK(cat->expanded());
    f.activate();
    CHECK(f.act(*cat, AccessAction::Collapse));
    CHECK_FALSE(cat->expanded());
    CHECK(describe(*cat).actions.has(AccessAction::Expand));
    CHECK(f.act(*cat, AccessAction::Expand));
    CHECK(cat->expanded());
    CHECK(f.act(*cat, AccessAction::Activate));  // a click toggles
    CHECK_FALSE(cat->expanded());
}

namespace {

struct PickerCounts {
    int begun = 0, changed = 0, ended = 0;
    void watch(wb::ColorPicker& p) {
        p.onEditBegun([this] { ++begun; });
        p.onColorChanged([this](wb::ColorF) { ++changed; });
        p.onEditEnded([this](bool) { ++ended; });
    }
};

}  // namespace

TEST_CASE("ColorPicker exposes role name value states and actions") {
    Fixture f;
    auto& picker = f.col.add<wb::ColorPicker>();
    picker.setLabel("Fill");
    f.frame();
    const wb::AccessInfo info = describe(picker);
    CHECK(info.role == AccessRole::Group);
    CHECK(info.name == "Fill");
}

TEST_CASE("ColorArea exposes role name value states and actions") {
    Fixture f;
    auto& picker = f.col.add<wb::ColorPicker>();
    picker.setColor({0.5f, 0.25f, 0.25f, 1});
    PickerCounts n;
    n.watch(picker);
    f.frame();
    wb::Widget* area = findType(picker, "ColorArea");
    REQUIRE(area != nullptr);
    wb::AccessInfo info = describe(*area);
    CHECK(info.role == AccessRole::Slider);
    CHECK(info.name == "Saturation and value");
    CHECK(info.value == "S 50%, V 50%");
    REQUIRE(info.range.has_value());
    CHECK(info.range->now == doctest::Approx(0.5));
    CHECK(info.actions.has(AccessAction::Increment));
    CHECK(info.actions.has(AccessAction::Decrement));
    CHECK_FALSE(info.actions.has(AccessAction::Activate));

    // Up, then Increment: one session each, the value up by 0.01.
    area->focus();
    f.key(wb::Key::Up);
    CHECK(n.begun == 1);
    CHECK(n.changed == 1);
    CHECK(n.ended == 1);
    CHECK(describe(*area).value == "S 50%, V 51%");
    f.activate();
    CHECK(f.act(*area, AccessAction::Increment));
    CHECK(n.begun == 2);
    CHECK(n.changed == 2);
    CHECK(n.ended == 2);
    CHECK(describe(*area).value == "S 50%, V 52%");
    f.key(wb::Key::Down);
    CHECK(f.act(*area, AccessAction::Decrement));
    CHECK(n.changed == 4);
    CHECK(n.ended == 4);
    CHECK(describe(*area).value == "S 50%, V 50%");
    area->setEnabled(false);
    f.frame();
    CHECK_FALSE(describe(*area).actions.has(AccessAction::Increment));
}

TEST_CASE("ColorStrip exposes role name value states and actions") {
    Fixture f;
    auto& picker = f.col.add<wb::ColorPicker>();
    picker.setColor({1, 0, 0, 1});
    PickerCounts n;
    n.watch(picker);
    f.frame();
    wb::Widget* hue = findType(picker, "ColorStrip", "hue");
    wb::Widget* alpha = findType(picker, "ColorStrip", "alpha");
    REQUIRE(hue != nullptr);
    REQUIRE(alpha != nullptr);
    wb::AccessInfo info = describe(*hue);
    CHECK(info.role == AccessRole::Slider);
    CHECK(info.name == "Hue");
    REQUIRE(info.range.has_value());
    CHECK(info.range->max == 360);
    CHECK(info.range->step == 1);
    CHECK(info.value == "0 degrees");
    CHECK(info.actions.has(AccessAction::Increment));
    info = describe(*alpha);
    CHECK(info.name == "Alpha");
    CHECK(info.value == "100%");
    REQUIRE(info.range.has_value());
    CHECK(info.range->max == 1);

    hue->focus();
    f.key(wb::Key::Right);
    CHECK(n.changed == 1);
    CHECK(describe(*hue).value == "1 degrees");
    f.activate();
    CHECK(f.act(*hue, AccessAction::Increment));  // as Right
    CHECK(n.begun == 2);
    CHECK(n.changed == 2);
    CHECK(n.ended == 2);
    CHECK(describe(*hue).value == "2 degrees");
    alpha->focus();
    f.key(wb::Key::Left);
    CHECK(n.changed == 3);
    CHECK(f.act(*alpha, AccessAction::Decrement));  // as Left
    CHECK(n.changed == 4);
    CHECK(describe(*alpha).value == "98%");
}

TEST_CASE("ColorButton and SwatchButton expose role name value states and actions") {
    Fixture f;
    auto& button = f.col.add<wb::ColorButton>(wb::ColorF{1, 0, 0, 0.5f});
    button.setLabel("Tint");
    f.frame();
    wb::AccessInfo info = describe(button);
    CHECK(info.role == AccessRole::Button);
    CHECK(info.name == "Tint");
    CHECK(info.value == "#FF000080");
    CHECK(info.states.expandable);
    CHECK_FALSE(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Activate));
    button.setColor({0, 0, 1, 1});
    CHECK(describe(button).value == "#0000FF");
    button.setMixed(true);
    CHECK(describe(button).states.mixed);
    CHECK(describe(button).value.empty());
    button.setColor({0, 0, 1, 1});

    // A click opens and closes the popup; so does Activate.
    f.click(button);
    CHECK(button.isOpen());
    CHECK(describe(button).states.expanded);
    f.click(button);
    CHECK_FALSE(button.isOpen());
    f.activate();
    CHECK(f.act(button, AccessAction::Activate));
    CHECK(button.isOpen());
    CHECK(f.act(button, AccessAction::Activate));
    CHECK_FALSE(button.isOpen());

    // The picker's previews and swatches.
    wb::ColorPicker* picker = button.picker();
    REQUIRE(picker != nullptr);
    picker->setColor({0, 0, 1, 1});
    picker->setOriginal({0, 1, 0, 1});
    picker->setSwatches({{1, 1, 0, 1}});
    auto& standalone = f.col.add<wb::ColorPicker>();
    standalone.setColor({0, 0, 1, 1});
    standalone.setOriginal({0, 1, 0, 1});
    standalone.setSwatches({{1, 1, 0, 1}});
    PickerCounts n;
    n.watch(standalone);
    f.frame();
    f.frame();
    wb::Widget* original = findLabel(standalone, "Original");
    wb::Widget* current = findLabel(standalone, "Current");
    wb::Widget* swatch = findLabel(standalone, "Swatch");
    REQUIRE(original != nullptr);
    REQUIRE(current != nullptr);
    REQUIRE(swatch != nullptr);
    CHECK(original->typeName() == "Widget");
    info = describe(*original);
    CHECK(info.role == AccessRole::Button);
    CHECK(info.name == "Original");
    CHECK(info.value == "#00FF00");
    CHECK(info.actions.has(AccessAction::Activate));
    info = describe(*current);
    CHECK(info.role == AccessRole::Button);
    CHECK(info.value == "#0000FF");
    CHECK_FALSE(info.actions.has(AccessAction::Activate));
    info = describe(*swatch);
    CHECK(info.role == AccessRole::Button);
    CHECK(info.name == "Swatch");
    CHECK(info.value == "#FFFF00");
    CHECK(info.actions.has(AccessAction::Activate));

    // A click on the original, then Activate on it: the original is applied once each.
    f.click(*original);
    CHECK(n.changed == 1);
    CHECK(standalone.color().g == 1);
    standalone.setColor({0, 0, 1, 1});
    CHECK(f.act(*original, AccessAction::Activate));
    CHECK(n.begun == 2);
    CHECK(n.changed == 2);
    CHECK(n.ended == 2);
    CHECK(standalone.color().g == 1);
    f.click(*swatch);
    CHECK(n.changed == 3);
    standalone.setColor({0, 0, 1, 1});
    CHECK(f.act(*swatch, AccessAction::Activate));
    CHECK(n.changed == 4);
    CHECK(standalone.color().r == 1);
    CHECK(standalone.color().g == 1);
}

TEST_CASE("TextFindBar exposes role name value states and actions") {
    Fixture f;
    auto& edit = f.col.add<wb::TextEdit>();
    edit.openFind();
    f.frame();
    REQUIRE(edit.findBar() != nullptr);
    const wb::AccessInfo info = describe(*edit.findBar());
    CHECK(info.role == AccessRole::Toolbar);
    CHECK(info.name == "Find");
}

TEST_CASE("an open menu is reachable and the content behind a modal dialog is not") {
    Fixture f;
    auto& behind = f.col.add<wb::Button>("Behind");
    auto& m = f.win.overlay().add<wb::Menu>();
    m.addAction("Open", [] {});
    wb::MenuItem& open = itemOf(m, "Open");
    auto& d = f.win.overlay().add<wb::Dialog>("Settings");
    wb::Button& ok = d.addButton("OK", wb::Dialog::Accepted, true);
    f.activate();
    CHECK(f.inTree(behind));
    CHECK_FALSE(f.inTree(open));

    m.showBelow(behind, true);
    f.frame();
    CHECK(f.inTree(m));
    CHECK(f.inTree(open));
    CHECK(f.inTree(behind));  // a menu is not modal
    m.close();
    f.frame();
    CHECK_FALSE(f.inTree(open));

    f.bridge.clear();
    d.open();
    f.frame();
    CHECK(f.inTree(d));
    CHECK(f.inTree(ok));
    CHECK_FALSE(f.inTree(behind));
    CHECK(f.bridge.count(Kind::ScreenChanged) == 1);
    CHECK_FALSE(f.ctx.requestAccessibilityAction(idOf(behind), AccessAction::Activate));
    d.reject();
    f.frame();
    CHECK(f.inTree(behind));
}
