#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/calendar.hpp"
#include "widgetbox/combo_box.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/access_binding.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

// Task 3 of Layer 4e: the accessible description and actions of the basic widgets and the text
// fields. Each action is compared with the key or click it stands for: the same signals, the
// same number of times.

namespace {

using wb::AccessAction;
using wb::AccessRole;

wb::AccessNodeId idOf(const wb::Widget& w) { return {w.serial(), 0}; }

wb::AccessInfo describe(const wb::Widget& w) {
    wb::AccessInfo info;
    w.describeAccessibilityInto(info);
    return info;
}

// A window with a column, a platform (the clipboard) and a recording bridge.
struct Fixture {
    wb::test::FakePlatform platform;  // the clipboard; outlives the context
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.title = "Main", .size{400, 300}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::test::RecordingAccessBridge bridge;

    Fixture() {
        ctx.setPlatform(&platform);
        ctx.setAppleModifiers(false);  // Ctrl is Primary
    }
    void frame() {
        ctx.update(0);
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
    // Requests the action on w's node and runs the update that performs it.
    bool act(const wb::Widget& w, AccessAction a, wb::AccessArgs args = {}) {
        if (!ctx.requestAccessibilityAction(idOf(w), a, std::move(args))) return false;
        frame();
        frame();
        return true;
    }
    void key(wb::Key k, wb::Modifiers mods = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, mods});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, mods});
        frame();
        frame();
    }
    void click(const wb::Widget& w) {
        const wb::Vec2 p = w.bounds().center();
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, p});
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, p});
        frame();
        frame();
    }
    wb::AccessTree& tree() {
        REQUIRE(ctx.accessibilityTree() != nullptr);
        return *ctx.accessibilityTree();
    }
    bool inTree(const wb::Widget& w) { return tree().node(idOf(w)) != nullptr; }
};

wb::Modifiers ctrl() { return {.ctrl = true}; }

// The first descendant of w (w included) with typeName t, or null.
wb::Widget* findType(wb::Widget& w, std::string_view t) {
    if (w.typeName() == t) return &w;
    for (const auto& c : w.children())
        if (wb::Widget* found = findType(*c, t)) return found;
    return nullptr;
}

}  // namespace

TEST_CASE("Label exposes role name value states and actions") {
    Fixture f;
    auto& l = f.col.add<wb::Label>("Hello");
    const wb::AccessInfo info = describe(l);
    CHECK(info.role == AccessRole::Text);
    CHECK(info.name == "Hello");
    CHECK(info.value.empty());
    CHECK_FALSE(info.range.has_value());
    CHECK(info.actions == wb::AccessActions{});
    l.setText("Bye");
    CHECK(describe(l).name == "Bye");
}

TEST_CASE("Button exposes role name value states and actions") {
    Fixture f;
    auto& b = f.col.add<wb::Button>("OK");
    f.frame();
    wb::AccessInfo info = describe(b);
    CHECK(info.role == AccessRole::Button);
    CHECK(info.name == "OK");
    CHECK_FALSE(info.states.disabled);
    CHECK(info.actions.has(AccessAction::Activate));
    b.setLabel("Confirm");
    CHECK(describe(b).name == "Confirm");  // the label overrides the text
    b.setLabel("");
    b.setEnabled(false);
    info = describe(b);
    CHECK(info.name == "OK");
    CHECK(info.states.disabled);
    b.setEnabled(true);

    int clicks = 0;
    b.clicked.connect([&] { ++clicks; });
    f.click(b);
    CHECK(clicks == 1);
    f.activate();
    CHECK(f.act(b, AccessAction::Activate));
    CHECK(clicks == 2);  // one click, as by hand
}

TEST_CASE("a checkable Button exposes checkable and checked, and Activate toggles it") {
    Fixture f;
    auto& b = f.col.add<wb::Button>("Like");
    CHECK_FALSE(describe(b).states.checkable);
    b.setCheckable(true);
    wb::AccessInfo info = describe(b);
    CHECK(info.role == AccessRole::Button);  // a toggle button where the platform has one
    CHECK(info.name == "Like");
    CHECK(info.states.checkable);
    CHECK_FALSE(info.states.checked);
    CHECK(info.actions.has(AccessAction::Activate));
    b.setChecked(true);
    CHECK(describe(b).states.checked);
    b.setChecked(false);

    std::vector<bool> toggles;
    int clicks = 0;
    b.toggled.connect([&](bool on) { toggles.push_back(on); });
    b.clicked.connect([&] { ++clicks; });
    f.activate();
    // The snapshot the bridge reads.
    const wb::AccessNode* node = f.tree().node(idOf(b));
    REQUIRE(node != nullptr);
    CHECK(node->info.states.checkable);
    CHECK_FALSE(node->info.states.checked);
    CHECK(f.act(b, AccessAction::Activate));
    REQUIRE(toggles.size() == 1);  // one toggle and one click, as Space
    CHECK(toggles[0]);
    CHECK(clicks == 1);
    CHECK(b.checked());
    node = f.tree().node(idOf(b));
    REQUIRE(node != nullptr);
    CHECK(node->info.states.checked);
    b.focus();
    f.key(wb::Key::Space);
    REQUIRE(toggles.size() == 2);
    CHECK_FALSE(toggles[1]);
    CHECK(clicks == 2);
}

TEST_CASE("a Switch exposes the Switch role, checkable and checked, and Activate toggles it") {
    Fixture f;
    auto& sw = f.col.add<wb::Switch>("Wi-Fi");
    wb::AccessInfo info = describe(sw);
    CHECK(info.role == AccessRole::Switch);
    CHECK(info.name == "Wi-Fi");
    CHECK(info.states.checkable);
    CHECK_FALSE(info.states.checked);
    CHECK_FALSE(info.states.mixed);
    CHECK(info.actions.has(AccessAction::Activate));
    sw.setChecked(true);
    CHECK(describe(sw).states.checked);
    sw.setChecked(false);

    std::vector<bool> toggles;
    sw.toggled.connect([&](bool on) { toggles.push_back(on); });
    f.activate();
    // The snapshot the bridge reads.
    const wb::AccessNode* node = f.tree().node(idOf(sw));
    REQUIRE(node != nullptr);
    CHECK(node->info.role == AccessRole::Switch);
    CHECK(node->info.name == "Wi-Fi");
    CHECK(node->info.states.checkable);
    CHECK_FALSE(node->info.states.checked);
    CHECK(f.act(sw, AccessAction::Activate));
    REQUIRE(toggles.size() == 1);  // one toggle, as Space
    CHECK(toggles[0]);
    CHECK(sw.checked());
    node = f.tree().node(idOf(sw));
    REQUIRE(node != nullptr);
    CHECK(node->info.states.checked);
    sw.focus();
    f.key(wb::Key::Space);
    REQUIRE(toggles.size() == 2);
    CHECK_FALSE(toggles[1]);
}

TEST_CASE("an action on a Calendar's cell stays on the date it was asked for") {
    Fixture f;
    auto& cal = f.col.add<wb::Calendar>(wb::Date{2026, 12, 22});
    f.activate();
    const auto cell = [&](wb::Date d) {
        for (int i = 0; i < wb::Calendar::kCells; ++i)
            if (cal.cellDate(i) == d) return wb::AccessNodeId{cal.serial(), static_cast<std::uint32_t>(i + 1)};
        return wb::AccessNodeId{};
    };
    const auto ask = [&](wb::Date d) { return f.ctx.requestAccessibilityAction(cell(d), AccessAction::Activate); };

    // Another month before the action runs: the date is not on its page, nothing happens.
    REQUIRE(ask({2026, 12, 15}));
    cal.setVisibleMonth(2027, 3);
    f.frame();
    f.frame();
    CHECK(cal.date() == wb::Date{2026, 12, 22});

    // The next month shows it too, in another cell.
    cal.setVisibleMonth(2026, 12);
    f.frame();
    f.frame();
    REQUIRE(ask({2026, 12, 31}));
    cal.setVisibleMonth(2027, 1);
    f.frame();
    f.frame();
    CHECK(cal.date() == wb::Date{2026, 12, 31});

    // The first weekday moves every cell.
    REQUIRE(ask({2026, 12, 10}));
    cal.setFirstWeekday(6);
    f.frame();
    f.frame();
    CHECK(cal.date() == wb::Date{2026, 12, 10});

    // Refused until a change is described, and with a number read before it.
    const wb::AccessNodeId tenth = cell({2026, 12, 10});
    const std::uint64_t read = f.tree().node(tenth)->partsChange;
    CHECK(read != 0);
    cal.setVisibleMonth(2027, 1);
    CHECK_FALSE(f.ctx.requestAccessibilityAction(tenth, AccessAction::Activate));
    f.frame();
    f.frame();
    CHECK_FALSE(f.ctx.requestAccessibilityAction(tenth, AccessAction::Activate, {}, read));
    CHECK(ask({2027, 1, 10}));
    f.frame();
    CHECK(cal.date() == wb::Date{2027, 1, 10});
}

TEST_CASE("a bound day of a Calendar is followed") {
    Fixture f;
    auto& cal = f.col.add<wb::Calendar>(wb::Date{2026, 12, 22});
    f.activate();
    wb::detail::AccessBinding day;
    for (int i = 0; i < wb::Calendar::kCells; ++i)
        if (cal.cellDate(i) == wb::Date{2026, 12, 31})
            day.bind(f.ctx, {cal.serial(), static_cast<std::uint32_t>(i + 1)});
    cal.setVisibleMonth(2027, 5);
    f.frame();
    CHECK_FALSE(day.request(f.ctx, AccessAction::Activate));
    cal.setVisibleMonth(2027, 1);
    cal.setFirstWeekday(3);
    CHECK(day.request(f.ctx, AccessAction::Activate));
    f.frame();
    CHECK(cal.date() == wb::Date{2026, 12, 31});
}

TEST_CASE("a Calendar is a Grid of named Cells, and Activate on a cell is a click on it") {
    Fixture f;
    auto& cal = f.col.add<wb::Calendar>(wb::Date{2026, 12, 22});
    cal.setFirstWeekday(0);
    cal.setRange(wb::Date{2026, 12, 3}, std::nullopt);
    std::vector<wb::Date> changed, activated;
    cal.onDateChanged([&](wb::Date d) { changed.push_back(d); });
    cal.onDateActivated([&](wb::Date d) { activated.push_back(d); });
    wb::AccessInfo info = describe(cal);
    CHECK(info.role == AccessRole::Grid);
    CHECK(info.name == "Calendar");
    CHECK(info.value == "Tuesday 22 December 2026");
    CHECK(info.description == "December 2026");
    CHECK(info.rowCount == 6);
    CHECK(info.columnCount == 7);
    CHECK(info.states.focusable);
    CHECK(info.actions.has(AccessAction::Activate));
    cal.setLabel("Due date");
    CHECK(describe(cal).name == "Due date");
    cal.setLabel("");

    f.activate();
    // The snapshot the bridge reads: 42 cells under the grid (and the header buttons).
    const wb::AccessNode* grid = f.tree().node(idOf(cal));
    REQUIRE(grid != nullptr);
    CHECK(grid->info.role == AccessRole::Grid);
    int cells = 0;
    for (const wb::AccessNodeId& id : grid->children) {
        const wb::AccessNode* n = f.tree().node(id);
        REQUIRE(n != nullptr);
        if (n->info.role == AccessRole::Cell) ++cells;
    }
    CHECK(cells == 42);
    const wb::AccessNode* prev = f.tree().node(idOf(cal.previousButton()));
    REQUIRE(prev != nullptr);
    CHECK(prev->info.role == AccessRole::Button);
    CHECK(prev->info.name == "Previous month");
    CHECK(f.tree().node(idOf(cal.nextButton()))->info.name == "Next month");
    // The first cell (from Monday) is Monday 30 November, out of range.
    const wb::AccessNode* first = f.tree().node({cal.serial(), 1});
    REQUIRE(first != nullptr);
    CHECK(first->info.role == AccessRole::Cell);
    CHECK(first->info.name == "Monday 30 November 2026");
    CHECK(first->info.rowIndex == 0);
    CHECK(first->info.columnIndex == 0);
    CHECK(first->info.states.disabled);
    CHECK(first->info.states.selectable);
    CHECK_FALSE(first->info.states.selected);
    CHECK_FALSE(first->info.actions.has(AccessAction::Activate));
    // 22 December is cell 22 (node 23): row 3, column 1, selected.
    const wb::AccessNode* sel = f.tree().node({cal.serial(), 23});
    REQUIRE(sel != nullptr);
    CHECK(sel->info.name == "Tuesday 22 December 2026");
    CHECK(sel->info.rowIndex == 3);
    CHECK(sel->info.columnIndex == 1);
    CHECK(sel->info.states.selected);
    CHECK_FALSE(sel->info.states.disabled);
    CHECK(sel->info.actions.has(AccessAction::Activate));
    // Activate on another cell selects it, as a click does; on the selected one it activates.
    CHECK(f.act(cal, AccessAction::Activate) == true);
    CHECK(activated == std::vector<wb::Date>{{2026, 12, 22}});
    CHECK(f.ctx.requestAccessibilityAction({cal.serial(), 24}, AccessAction::Activate));
    f.frame();
    f.frame();
    CHECK(cal.date() == wb::Date{2026, 12, 23});
    CHECK(changed == std::vector<wb::Date>{{2026, 12, 23}});
    const wb::AccessNode* now = f.tree().node({cal.serial(), 24});
    REQUIRE(now != nullptr);
    CHECK(now->info.states.selected);
    CHECK_FALSE(f.tree().node({cal.serial(), 23})->info.states.selected);
    CHECK(f.tree().node(idOf(cal))->info.value == "Wednesday 23 December 2026");
    CHECK(f.ctx.requestAccessibilityAction({cal.serial(), 24}, AccessAction::Activate));
    f.frame();
    f.frame();
    CHECK(activated.size() == 2);
    CHECK(changed.size() == 1);
    // A disabled cell does nothing.
    f.ctx.requestAccessibilityAction({cal.serial(), 1}, AccessAction::Activate);
    f.frame();
    f.frame();
    CHECK(cal.date() == wb::Date{2026, 12, 23});
    CHECK(changed.size() == 1);
    // Keys move the selection the tree reports.
    cal.focus();
    f.key(wb::Key::Right);
    CHECK(f.tree().node({cal.serial(), 25})->info.states.selected);
}

TEST_CASE("Checkbox exposes role name value states and actions") {
    Fixture f;
    auto& c = f.col.add<wb::Checkbox>("Snap");
    wb::AccessInfo info = describe(c);
    CHECK(info.role == AccessRole::Checkbox);
    CHECK(info.name == "Snap");
    CHECK(info.states.checkable);
    CHECK_FALSE(info.states.checked);
    CHECK_FALSE(info.states.mixed);
    CHECK(info.actions.has(AccessAction::Activate));
    c.setIndeterminate(true);
    CHECK(describe(c).states.mixed);
    c.setChecked(true);
    info = describe(c);
    CHECK(info.states.checked);
    CHECK_FALSE(info.states.mixed);
    c.setChecked(false);

    std::vector<bool> toggles;
    c.toggled.connect([&](bool on) { toggles.push_back(on); });
    f.frame();
    c.focus();
    f.key(wb::Key::Space);
    REQUIRE(toggles.size() == 1);
    CHECK(toggles[0]);
    f.activate();
    CHECK(f.act(c, AccessAction::Activate));
    REQUIRE(toggles.size() == 2);  // one toggle, as Space
    CHECK_FALSE(toggles[1]);
    CHECK_FALSE(c.checked());
}

TEST_CASE("Radio exposes role name value states and actions") {
    Fixture f;
    auto& a = f.col.add<wb::Radio>("Small", true);
    auto& b = f.col.add<wb::Radio>("Large");
    wb::AccessInfo info = describe(b);
    CHECK(info.role == AccessRole::Radio);
    CHECK(info.name == "Large");
    CHECK(info.states.checkable);
    CHECK_FALSE(info.states.checked);
    CHECK(describe(a).states.checked);
    CHECK(info.actions.has(AccessAction::Activate));

    int aToggles = 0, bToggles = 0;
    a.toggled.connect([&](bool) { ++aToggles; });
    b.toggled.connect([&](bool) { ++bToggles; });
    f.frame();
    b.focus();
    f.key(wb::Key::Space);
    CHECK(b.checked());
    CHECK(aToggles == 1);
    CHECK(bToggles == 1);
    f.activate();
    CHECK(f.act(a, AccessAction::Activate));  // as Space on a
    CHECK(a.checked());
    CHECK_FALSE(b.checked());
    CHECK(aToggles == 2);
    CHECK(bToggles == 2);
}

TEST_CASE("Slider exposes role name value states and actions") {
    Fixture f;
    auto& s = f.col.add<wb::Slider>(0, 10, 4);
    s.setStep(0.5f);
    s.setLabel("Volume");
    wb::AccessInfo info = describe(s);
    CHECK(info.role == AccessRole::Slider);
    CHECK(info.name == "Volume");
    REQUIRE(info.range.has_value());
    CHECK(info.range->min == doctest::Approx(0));
    CHECK(info.range->max == doctest::Approx(10));
    CHECK(info.range->now == doctest::Approx(4));
    CHECK(info.range->step == doctest::Approx(0.5));
    CHECK(info.value == "4");
    CHECK(info.actions.has(AccessAction::Increment));
    CHECK(info.actions.has(AccessAction::Decrement));
    CHECK(info.actions.has(AccessAction::Focus));
    CHECK_FALSE(info.actions.has(AccessAction::Activate));  // a slider has nothing to activate
    s.setValue(2.5f);
    CHECK(describe(s).value == "2.5");

    std::vector<float> changes;
    s.changed.connect([&](float v) { changes.push_back(v); });
    f.frame();
    s.focus();
    f.key(wb::Key::Right);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == doctest::Approx(3));
    f.key(wb::Key::Left);
    REQUIRE(changes.size() == 2);
    f.activate();
    CHECK(f.act(s, AccessAction::Increment));  // one step, as Right
    REQUIRE(changes.size() == 3);
    CHECK(changes[2] == doctest::Approx(3));
    CHECK(f.act(s, AccessAction::Decrement));  // as Left
    REQUIRE(changes.size() == 4);
    CHECK(changes[3] == doctest::Approx(2.5));

    // At the end the key emits nothing, and neither does the action.
    s.setValue(10);
    f.key(wb::Key::Right);
    CHECK(changes.size() == 4);
    CHECK(f.act(s, AccessAction::Increment));
    CHECK(changes.size() == 4);

    // A continuous slider steps by a hundredth of its range, as its keys do.
    s.setStep(0);
    s.setValue(5);
    CHECK(f.act(s, AccessAction::Increment));
    REQUIRE(changes.size() == 5);
    CHECK(changes[4] == doctest::Approx(5.1));
}

TEST_CASE("a screen reader's step on a Slider is one edit") {
    Fixture f;
    auto& s = f.col.add<wb::Slider>(0.f, 10.f, 9.f).setStep(1);
    std::vector<std::string> log;
    s.onEditBegun([&] { log.push_back("begin"); });
    s.onChange([&](float) { log.push_back("changed"); });
    s.onEditEnded([&](bool committed) { log.push_back(committed ? "end 1" : "end 0"); });
    f.activate();
    CHECK(f.act(s, AccessAction::Increment));
    CHECK(log == std::vector<std::string>{"begin", "changed", "end 1"});
    CHECK(f.act(s, AccessAction::Increment));  // at the maximum
    CHECK(log.size() == 3);

    // One that removes the slider.
    s.onEditEnded([&](bool) { s.remove(); });
    const auto id = idOf(s);
    CHECK(f.act(s, AccessAction::Decrement));
    CHECK(log.size() == 6);
    CHECK(f.tree().node(id) == nullptr);
}

TEST_CASE("Slider setValueText gives the spoken value") {
    Fixture f;
    auto& s = f.col.add<wb::Slider>(0.f, 2.f, 1.f).setStep(1);
    f.activate();
    const auto spoken = [&] { return f.tree().node(idOf(s))->info.value; };
    CHECK(spoken() == "1");
    s.setValueText([](float v) { return std::string(v < 1 ? "Low" : v < 2 ? "Medium" : "High"); });
    f.frame();
    CHECK(spoken() == "Medium");
    CHECK(f.tree().node(idOf(s))->info.range->now == 1);  // the number stays

    // A new value brings its text, from the user and from the app.
    f.ctx.update(1);  // value events are throttled: let setValueText's go out first
    f.bridge.clear();
    CHECK(f.act(s, AccessAction::Increment));
    f.ctx.update(1);
    CHECK(spoken() == "High");
    CHECK(f.bridge.count(wb::AccessEvent::Kind::ValueChanged, idOf(s)) == 1);
    s.setValue(0);
    f.frame();
    CHECK(spoken() == "Low");

    s.setValueText(nullptr);
    f.frame();
    CHECK(spoken() == "0");
}

TEST_CASE("a throwing Slider setValueText leaves update and the tree recovers") {
    Fixture f;
    auto& s = f.col.add<wb::Slider>(0.f, 2.f, 1.f);
    f.activate();
    bool armed = true;
    s.setValueText([&](float) {
        if (armed) throw std::runtime_error("text");
        return std::string("fine");
    });
    f.ctx.update(0);
    CHECK_THROWS_WITH_AS(f.ctx.update(0), "text", std::runtime_error);
    armed = false;
    try {
        f.frame();  // may bring the error of the update that threw
    } catch (const std::runtime_error&) {
    }
    f.frame();
    REQUIRE(f.inTree(s));
    CHECK(f.tree().node(idOf(s))->info.value == "fine");
}

TEST_CASE("ProgressBar exposes role name value states and actions") {
    Fixture f;
    auto& p = f.col.add<wb::ProgressBar>();
    p.setLabel("Download");
    p.setValue(0.426f);
    wb::AccessInfo info = describe(p);
    CHECK(info.role == AccessRole::ProgressBar);
    CHECK(info.name == "Download");
    REQUIRE(info.range.has_value());
    CHECK(info.range->min == doctest::Approx(0));
    CHECK(info.range->max == doctest::Approx(1));
    CHECK(info.range->now == doctest::Approx(0.426));
    CHECK(info.range->step == doctest::Approx(0));
    CHECK(info.value == "43%");
    CHECK(info.actions == wb::AccessActions{});
    p.setValue(1);
    CHECK(describe(p).value == "100%");
    p.setValue(0.004f);
    CHECK(describe(p).value == "0%");
    p.setIndeterminate(true);
    info = describe(p);
    CHECK_FALSE(info.range.has_value());
    CHECK(info.value == "busy");
    p.setIndeterminate(false);
}

TEST_CASE("Dropdown exposes role name value states and actions") {
    Fixture f;
    auto& d = f.col.add<wb::Dropdown>(std::vector<std::string>{"Red", "Green", "Blue"});
    d.setLabel("Colour");
    d.setSelected(1);
    f.frame();
    wb::AccessInfo info = describe(d);
    CHECK(info.role == AccessRole::ComboBox);
    CHECK(info.name == "Colour");
    CHECK(info.value == "Green");
    CHECK(info.states.expandable);
    CHECK_FALSE(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Activate));
    CHECK(info.actions.has(AccessAction::Expand));
    CHECK_FALSE(info.actions.has(AccessAction::Collapse));

    int changes = 0;
    d.changed.connect([&](std::size_t) { ++changes; });
    f.activate();
    CHECK(f.act(d, AccessAction::Expand));
    CHECK(d.isOpen());
    info = describe(d);
    CHECK(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Collapse));
    CHECK_FALSE(info.actions.has(AccessAction::Expand));
    CHECK(f.act(d, AccessAction::Collapse));
    CHECK_FALSE(d.isOpen());
    CHECK(f.act(d, AccessAction::Activate));  // as Enter: opens the list
    CHECK(d.isOpen());
    CHECK(changes == 0);
}

TEST_CASE("Dropdown's internal items expose role name value states and actions") {
    Fixture f;
    auto& d = f.col.add<wb::Dropdown>(std::vector<std::string>{"Red", "Green", "Blue"});
    d.setSelected(1);
    f.frame();
    d.open();
    f.frame();
    REQUIRE(d.isOpen());
    wb::Widget* list = findType(f.win.overlay(), "ScrollArea");
    REQUIRE(list != nullptr);
    std::vector<wb::Widget*> items;
    for (const auto& c : list->children())
        if (wb::Widget* it = findType(*c, "DropdownItem")) items.push_back(it);
    REQUIRE(items.size() == 3);
    wb::AccessInfo info = describe(*items[1]);
    CHECK(info.role == AccessRole::ListItem);
    CHECK(info.name == "Green");
    CHECK(info.states.selectable);
    CHECK(info.states.selected);
    CHECK_FALSE(info.states.checked);  // a list item is selected, not checked
    CHECK(info.actions.has(AccessAction::Activate));
    info = describe(*items[2]);
    CHECK(info.name == "Blue");
    CHECK(info.states.selectable);
    CHECK_FALSE(info.states.selected);

    // Enter on an item chooses it; Activate does the same.
    std::vector<std::size_t> changes;
    d.changed.connect([&](std::size_t i) { changes.push_back(i); });
    items[0]->focus();
    f.key(wb::Key::Enter);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0] == 0);
    CHECK_FALSE(d.isOpen());
    d.open();
    f.frame();
    f.activate();
    wb::Widget* blue = nullptr;
    for (const auto& c : list->children())
        if (wb::Widget* it = findType(*c, "DropdownItem"); it && describe(*it).name == "Blue") blue = it;
    REQUIRE(blue != nullptr);
    REQUIRE(f.inTree(*blue));
    CHECK(f.act(*blue, AccessAction::Activate));
    REQUIRE(changes.size() == 2);
    CHECK(changes[1] == 2);
    CHECK(d.selected() == 2u);
    CHECK_FALSE(d.isOpen());
}

TEST_CASE("TextField exposes role name value states and actions") {
    Fixture f;
    auto& t = f.col.add<wb::TextField>("hello");
    t.setPlaceholder("Search");
    wb::AccessInfo info = describe(t);
    CHECK(info.role == AccessRole::TextField);
    CHECK(info.name == "Search");  // the placeholder, without a label
    CHECK(info.value == "hello");
    CHECK(info.selectionStart == 5);
    CHECK(info.selectionEnd == 5);
    CHECK_FALSE(info.states.readOnly);
    CHECK_FALSE(info.states.focused);
    CHECK_FALSE(info.states.password);
    CHECK(info.actions.has(AccessAction::Focus));
    CHECK(info.actions.has(AccessAction::SetText));
    CHECK(info.actions.has(AccessAction::SetSelection));
    CHECK_FALSE(info.actions.has(AccessAction::Activate));
    t.setLabel("Query");
    t.setSelection(1, 3);
    info = describe(t);
    CHECK(info.name == "Query");  // the label wins
    CHECK(info.selectionStart == 1);
    CHECK(info.selectionEnd == 3);
    t.setEnabled(false);
    info = describe(t);
    CHECK(info.states.disabled);
    CHECK_FALSE(info.actions.has(AccessAction::SetText));
    t.setEnabled(true);

    f.activate();
    CHECK(f.act(t, AccessAction::Focus));
    CHECK(t.hasFocus());
    CHECK(describe(t).states.focused);
    wb::AccessArgs sel;
    sel.selectionStart = 4;
    sel.selectionEnd = 0;
    CHECK(f.act(t, AccessAction::SetSelection, sel));
    CHECK(t.anchor() == 4);
    CHECK(t.caret() == 0);
    sel.selectionStart = -3;
    sel.selectionEnd = 99;
    CHECK(f.act(t, AccessAction::SetSelection, sel));  // clamped to the text
    CHECK(t.anchor() == 0);
    CHECK(t.caret() == 5);

    // SetText emits changed once, as pasting the whole text does.
    std::vector<std::string> changes;
    t.changed.connect([&](const std::string& s) { changes.push_back(s); });
    f.platform.clipboard = "pasted";
    f.key(wb::Key::A, ctrl());
    f.key(wb::Key::V, ctrl());
    REQUIRE(changes.size() == 1);
    CHECK(t.text() == "pasted");
    wb::AccessArgs set;
    set.text = "typed\tby voice";
    CHECK(f.act(t, AccessAction::SetText, set));
    REQUIRE(changes.size() == 2);
    CHECK(changes[1] == "typed by voice");  // cleaned as a paste is
    CHECK(t.text() == "typed by voice");
    CHECK(t.caret() == t.text().size());
    CHECK(f.act(t, AccessAction::SetText, set));  // the same text: no edit, as a paste
    CHECK(changes.size() == 2);
    set.text.clear();
    CHECK(f.act(t, AccessAction::SetText, set));  // empty clears the field
    REQUIRE(changes.size() == 3);
    CHECK(t.text().empty());
}

TEST_CASE("a text field tells its max length") {
    using K = wb::AccessEvent::Kind;
    Fixture f;
    auto& t = f.col.add<wb::TextField>("abc");
    t.setLabel("Name");
    CHECK(describe(t).maxLength == -1);
    t.setMaxLength(12);
    CHECK(describe(t).maxLength == 12);
    CHECK(describe(t).description.empty());  // the bridges put it in words, not the core
    t.setReadOnly(true);
    CHECK(describe(t).maxLength == -1);
    t.setReadOnly(false);
    t.setPassword(true);
    CHECK(describe(t).maxLength == 12);  // says nothing of the text
    t.setPassword(false);
    t.setMaxLength(std::numeric_limits<std::size_t>::max());
    CHECK(describe(t).maxLength == std::numeric_limits<int>::max());
    t.setMaxLength(0);
    CHECK(describe(t).maxLength == -1);

    // The fields made of it.
    auto& n = f.col.add<wb::NumberField>();
    n.setMaxLength(4);
    CHECK(describe(n).maxLength == 4);
    auto& c = f.col.add<wb::ComboBox>();
    c.setMaxLength(8);
    CHECK(describe(c).maxLength == 8);
    c.setReadOnly(true);
    CHECK(describe(c).maxLength == -1);

    // A reused description keeps no old limit.
    wb::AccessInfo reused;
    n.describeAccessibilityInto(reused);
    t.describeAccessibilityInto(reused);
    CHECK(reused.maxLength == -1);

    // In the tree: a change is told once, the same limit again is not.
    f.activate();
    REQUIRE(f.tree().node(idOf(t)) != nullptr);
    CHECK(f.tree().node(idOf(t))->info.maxLength == -1);
    CHECK(f.tree().dump(f.win.id()).find("maxLength=12") == std::string::npos);
    t.setMaxLength(12);
    f.frame();
    CHECK(f.bridge.count(K::NodeChanged, idOf(t)) == 1);
    CHECK(f.tree().node(idOf(t))->info.maxLength == 12);
    CHECK(f.tree().dump(f.win.id()).find("TextField \"Name\" value=\"abc\" maxLength=12 [") != std::string::npos);
    f.bridge.clear();
    t.setMaxLength(12);
    f.frame();
    CHECK(f.bridge.count(K::NodeChanged) == 0);
    t.setReadOnly(true);
    f.frame();
    CHECK(f.bridge.count(K::NodeChanged, idOf(t)) == 1);
    CHECK(f.tree().node(idOf(t))->info.maxLength == -1);
}

TEST_CASE("a password field exposes no text") {
    Fixture f;
    auto& t = f.col.add<wb::TextField>("hunter2");
    t.setPassword(true);
    t.setLabel("Password");
    t.setSelection(2, 5);
    const wb::AccessInfo info = describe(t);
    CHECK(info.role == AccessRole::TextField);
    CHECK(info.name == "Password");
    CHECK(info.value.empty());
    CHECK(info.states.password);
    CHECK(info.selectionStart == -1);  // offsets would give the length away
    CHECK(info.selectionEnd == -1);
    CHECK(info.description.empty());
    f.activate();
    const std::string dump = f.ctx.dumpAccessibilityTree(f.win.id());
    CHECK(dump.find("hunter2") == std::string::npos);
    CHECK(dump.find("\xE2\x80\xA2") == std::string::npos);  // no bullets either
    // Setting the text still works (a password manager fills it).
    wb::AccessArgs set;
    set.text = "s3cret";
    int changes = 0;
    t.changed.connect([&](const std::string&) { ++changes; });
    CHECK(f.act(t, AccessAction::SetText, set));
    CHECK(changes == 1);
    CHECK(t.text() == "s3cret");
    CHECK(describe(t).value.empty());
}

TEST_CASE("SetText on a TextField is one undo step") {
    Fixture f;
    auto& t = f.col.add<wb::TextField>("abc");
    f.frame();
    t.focus();
    f.key(wb::Key::End);
    f.ctx.queueEvent(f.win.id(), wb::TextInputEvent{"d"});
    f.frame();
    CHECK(t.text() == "abcd");
    f.activate();
    wb::AccessArgs set;
    set.text = "replaced";
    int changes = 0;
    t.changed.connect([&](const std::string&) { ++changes; });
    CHECK(f.act(t, AccessAction::SetText, set));
    CHECK(changes == 1);
    CHECK(t.text() == "replaced");
    f.key(wb::Key::Z, ctrl());
    CHECK(t.text() == "abcd");  // one step back: the text before SetText
    CHECK(changes == 2);
    f.key(wb::Key::Z, ctrl());
    CHECK(t.text() == "abc");  // the typing before it is its own step
    wb::Modifiers redo = ctrl();
    redo.shift = true;
    f.key(wb::Key::Z, redo);
    f.key(wb::Key::Z, redo);
    CHECK(t.text() == "replaced");
}

TEST_CASE("SetText on a TextField commits, with and without the focus") {
    Fixture f;
    auto& t = f.col.add<wb::TextField>("abc");
    std::vector<std::string> commits;
    int submits = 0;
    t.onCommit([&](const std::string& s) { commits.push_back(s); }).onSubmit([&](const std::string&) { ++submits; });
    f.frame();
    f.activate();
    wb::AccessArgs set;
    set.text = "one";
    CHECK(f.act(t, AccessAction::SetText, set));
    f.frame();
    CHECK(commits == std::vector<std::string>{"one"});
    CHECK(f.act(t, AccessAction::SetText, set));  // the same text
    f.frame();
    CHECK(commits.size() == 1);
    t.focus();
    set.text = "two";
    CHECK(f.act(t, AccessAction::SetText, set));
    f.frame();
    CHECK(t.hasFocus());
    CHECK(commits == std::vector<std::string>{"one", "two"});
    f.win.clearFocus();
    f.frame();
    CHECK(commits.size() == 2);
    CHECK(submits == 0);
}

TEST_CASE("NumberField exposes role name value states and actions") {
    Fixture f;
    auto& n = f.col.add<wb::NumberField>(2);
    n.setRange(0, 10);
    n.setStep(0.5);
    n.setLabel("Width");
    f.frame();
    wb::AccessInfo info = describe(n);
    CHECK(info.role == AccessRole::SpinButton);
    CHECK(info.name == "Width");
    REQUIRE(info.range.has_value());
    CHECK(info.range->min == doctest::Approx(0));
    CHECK(info.range->max == doctest::Approx(10));
    CHECK(info.range->now == doctest::Approx(2));
    CHECK(info.range->step == doctest::Approx(0.5));
    CHECK(info.value == "2");
    CHECK_FALSE(info.states.mixed);
    CHECK(info.actions.has(AccessAction::Increment));
    CHECK(info.actions.has(AccessAction::Decrement));
    CHECK(info.actions.has(AccessAction::SetText));
    n.setMixed(true);
    info = describe(n);
    CHECK(info.states.mixed);
    CHECK(info.value.empty());
    n.setValue(2);

    int begun = 0, ended = 0;
    std::vector<double> values;
    n.editBegun.connect([&] { ++begun; });
    n.valueChanged.connect([&](double v) { values.push_back(v); });
    n.editEnded.connect([&](bool) { ++ended; });
    n.focus();
    f.key(wb::Key::Up);
    CHECK(begun == 1);
    REQUIRE(values.size() == 1);
    CHECK(values[0] == doctest::Approx(2.5));
    CHECK(ended == 1);
    f.key(wb::Key::Down);
    CHECK(begun == 2);
    f.activate();
    CHECK(f.act(n, AccessAction::Increment));  // as Up: one session
    CHECK(begun == 3);
    REQUIRE(values.size() == 3);
    CHECK(values[2] == doctest::Approx(2.5));
    CHECK(ended == 3);
    CHECK(describe(n).value == "2.5");
    CHECK(f.act(n, AccessAction::Decrement));  // as Down
    CHECK(begun == 4);
    REQUIRE(values.size() == 4);
    CHECK(values[3] == doctest::Approx(2));
    CHECK(ended == 4);

    // SetText evaluates and commits, as typing the text and pressing Enter does.
    wb::AccessArgs set;
    set.text = "3*2";
    CHECK(f.act(n, AccessAction::SetText, set));
    CHECK(n.value() == doctest::Approx(6));
    CHECK(begun == 5);
    REQUIRE(values.size() == 5);
    CHECK(values[4] == doctest::Approx(6));
    CHECK(ended == 5);
    CHECK(n.text() == "6");
    set.text = "nonsense";
    CHECK(f.act(n, AccessAction::SetText, set));  // reverts, no session
    CHECK(n.value() == doctest::Approx(6));
    CHECK(n.text() == "6");
    CHECK(begun == 5);
}

TEST_CASE("a NumberField's description starts with its suffix") {
    using K = wb::AccessEvent::Kind;
    Fixture f;
    auto& n = f.col.add<wb::NumberField>(2);
    n.setLabel("Width");
    f.activate();
    CHECK(describe(n).description.empty());
    n.setSuffix("px");
    f.frame();
    CHECK(f.bridge.count(K::NodeChanged, idOf(n)) == 1);
    REQUIRE(f.tree().node(idOf(n)) != nullptr);
    CHECK(f.tree().node(idOf(n))->info.description == "px");
    n.setSuffix("kg");
    f.frame();
    CHECK(f.tree().node(idOf(n))->info.description == "kg");
    n.setSuffix("");
    f.frame();
    CHECK(f.tree().node(idOf(n))->info.description.empty());
    n.setSuffix("px");
    CHECK(describe(n).name == "Width");
    CHECK(describe(n).value == "2");  // the text that is edited
    n.setTooltip("Of the frame");
    CHECK(describe(n).description == "px. Of the frame");
    n.setInvalidReason("Too wide");
    CHECK(describe(n).description == "px. Too wide");
    CHECK(describe(n).states.invalid);
    n.setAccessibleDescription("Without the border");  // in place of the reason, as on every widget
    CHECK(describe(n).description == "px. Without the border");
    n.setAccessibleDescription("px");  // said once
    CHECK(describe(n).description == "px");
    n.setAccessibleDescription("");
    n.setMixed(true);
    CHECK(describe(n).description == "px. Too wide");
    n.setSuffix("");
    CHECK(describe(n).description == "Too wide");
    n.setInvalidReason("");
    CHECK(describe(n).description == "Of the frame");
    // The max length is not in it: the platform bridges add that at the end.
    n.setTooltip("").setSuffix("px").setMaxLength(4);
    CHECK(describe(n).description == "px");
    CHECK(describe(n).maxLength == 4);
}

TEST_CASE("ComboBox exposes role name value states and actions") {
    Fixture f;
    auto& c = f.col.add<wb::ComboBox>(std::vector<std::string>{"Arial", "Courier"}, "Arial");
    c.setLabel("Font");
    f.frame();
    wb::AccessInfo info = describe(c);
    CHECK(info.role == AccessRole::ComboBox);
    CHECK(info.name == "Font");
    CHECK(info.value == "Arial");
    CHECK(info.states.expandable);
    CHECK_FALSE(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Expand));
    CHECK_FALSE(info.actions.has(AccessAction::Collapse));
    CHECK(info.actions.has(AccessAction::SetText));

    f.activate();
    CHECK(f.act(c, AccessAction::Expand));
    CHECK(c.isOpen());
    info = describe(c);
    CHECK(info.states.expanded);
    CHECK(info.actions.has(AccessAction::Collapse));
    CHECK(f.act(c, AccessAction::Collapse));
    CHECK_FALSE(c.isOpen());

    // SetText: an edit as a paste of the whole text, then the commit of Enter.
    int changes = 0;
    std::vector<std::string> commits;
    c.changed.connect([&](const std::string&) { ++changes; });
    c.committed.connect([&](const std::string& t) { commits.push_back(t); });
    wb::AccessArgs set;
    set.text = "Courier";
    CHECK(f.act(c, AccessAction::SetText, set));
    CHECK(changes == 1);
    REQUIRE(commits.size() == 1);
    CHECK(commits[0] == "Courier");
    CHECK(c.text() == "Courier");
    CHECK(describe(c).value == "Courier");
    CHECK_FALSE(c.isOpen());

    // By hand: select all, paste, then Enter (no row highlighted) gives the same signals.
    c.focus();
    f.platform.clipboard = "Arial";
    f.key(wb::Key::A, ctrl());
    f.key(wb::Key::V, ctrl());
    f.key(wb::Key::Enter);
    CHECK(changes == 2);
    REQUIRE(commits.size() == 2);
    CHECK(commits[1] == "Arial");
}

TEST_CASE("DragLabel exposes role name value states and actions") {
    Fixture f;
    auto& n = f.col.add<wb::NumberField>(1);
    auto& l = f.col.add<wb::DragLabel>("X", &n);
    const wb::AccessInfo info = describe(l);
    CHECK(info.role == AccessRole::Text);
    CHECK(info.name == "X");
    CHECK(info.value.empty());
    CHECK(info.actions == wb::AccessActions{});
}

TEST_CASE("Image exposes role name value states and actions") {
    Fixture f;
    auto& unnamed = f.col.add<wb::Image>(wb::TextureId{7}, wb::Size{16, 16});
    auto& labelled = f.col.add<wb::Image>(wb::TextureId{7}, wb::Size{16, 16});
    labelled.setLabel("Logo");
    auto& named = f.col.add<wb::Image>(wb::TextureId{7}, wb::Size{16, 16});
    named.setAccessibleName("Avatar");
    wb::AccessInfo info = describe(labelled);
    CHECK(info.role == AccessRole::Image);
    CHECK(info.name == "Logo");
    CHECK(info.actions == wb::AccessActions{});
    info = describe(named);
    CHECK(info.role == AccessRole::Image);
    CHECK(info.name == "Avatar");
    f.activate();
    CHECK_FALSE(f.inTree(unnamed));  // decoration: excluded
    CHECK(f.inTree(labelled));
    CHECK(f.inTree(named));
    named.setAccessibleName("");
    f.frame();
    CHECK_FALSE(f.inTree(named));
}

TEST_CASE("Separator exposes role name value states and actions") {
    Fixture f;
    auto& s = f.col.add<wb::Separator>();
    const wb::AccessInfo info = describe(s);
    CHECK(info.role == AccessRole::Separator);
    CHECK(info.name.empty());
    CHECK(info.value.empty());
    CHECK(info.actions == wb::AccessActions{});
    f.activate();
    CHECK(f.inTree(s));
}

TEST_CASE("ScrollArea exposes role name value states and actions") {
    Fixture f;
    auto& a = f.col.add<wb::ScrollArea>();
    a.layout().preferred = wb::Size{200, 100};
    a.setLabel("Log");
    auto& tall = a.add<wb::Spacer>(1000);
    (void)tall;
    f.frame();
    f.frame();
    REQUIRE(a.contentSize().h > 900);
    wb::AccessInfo info = describe(a);
    CHECK(info.role == AccessRole::ScrollArea);
    CHECK(info.name == "Log");
    CHECK(info.actions.has(AccessAction::ScrollForward));
    CHECK_FALSE(info.actions.has(AccessAction::ScrollBackward));  // at the start
    CHECK_FALSE(info.actions.has(AccessAction::Activate));

    std::vector<float> scrolls;
    a.scrolled.connect([&](wb::Vec2 o) { scrolls.push_back(o.y); });
    a.focus();
    REQUIRE(a.hasFocus());
    f.key(wb::Key::PageDown);
    REQUIRE(scrolls.size() == 1);
    const float paged = scrolls[0];
    CHECK(paged > 0);
    f.key(wb::Key::PageUp);
    REQUIRE(scrolls.size() == 2);
    CHECK(scrolls[1] == doctest::Approx(0));

    f.activate();
    CHECK(f.act(a, AccessAction::ScrollForward));  // one page, as PageDown
    REQUIRE(scrolls.size() == 3);
    CHECK(scrolls[2] == doctest::Approx(paged));
    info = describe(a);
    CHECK(info.actions.has(AccessAction::ScrollForward));
    CHECK(info.actions.has(AccessAction::ScrollBackward));
    CHECK(f.act(a, AccessAction::ScrollBackward));  // as PageUp
    REQUIRE(scrolls.size() == 4);
    CHECK(scrolls[3] == doctest::Approx(0));

    // At the end it can only go back.
    a.setScrollOffset({0, 5000});
    f.frame();
    f.frame();
    info = describe(a);
    CHECK_FALSE(info.actions.has(AccessAction::ScrollForward));
    CHECK(info.actions.has(AccessAction::ScrollBackward));

    // Content that fits offers neither.
    auto& small = f.col.add<wb::ScrollArea>();
    small.layout().preferred = wb::Size{200, 100};
    small.add<wb::Spacer>(10);
    f.frame();
    info = describe(small);
    CHECK_FALSE(info.actions.has(AccessAction::ScrollForward));
    CHECK_FALSE(info.actions.has(AccessAction::ScrollBackward));
}

TEST_CASE("SetText and Expand sent to a ComboBox before one update leave its list open") {
    Fixture f;
    auto& c = f.col.add<wb::ComboBox>(std::vector<std::string>{"Arial", "Courier"}, "Arial");
    std::vector<std::string> commits;
    c.onCommit([&](const std::string& t) { commits.push_back(t); });
    f.frame();
    f.activate();
    wb::AccessArgs set;
    set.text = "Courier";
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(c), AccessAction::SetText, set));
    REQUIRE(f.ctx.requestAccessibilityAction(idOf(c), AccessAction::Expand));
    f.frame();
    f.frame();
    CHECK(c.isOpen());
    CHECK(commits == std::vector<std::string>{"Courier"});
}
