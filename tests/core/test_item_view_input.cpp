#include <doctest/doctest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/item_selection.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::ItemKey;
using wb::ItemSelection;
using wb::Key;
using wb::ListView;
using wb::Modifiers;
using wb::PointerAction;
using wb::PointerType;
using wb::SelectionMode;
using wb::ViewItem;
using Ranges = std::vector<ItemSelection::Range>;
using Currents = std::vector<std::optional<ItemKey>>;

std::shared_ptr<wb::StringListModel> stringRows(std::size_t n) {
    std::vector<std::string> rows;
    for (std::size_t i = 0; i < n; ++i) rows.push_back("a" + std::to_string(i));
    return std::make_shared<wb::StringListModel>(std::move(rows));
}

bool inside(const wb::Widget* w, const wb::Widget& ancestor) {
    for (const wb::Widget* x = w; x; x = x->parent())
        if (x == &ancestor) return true;
    return false;
}

bool checked(const wb::Widget& w) { return w.state().has(wb::WidgetState::Checked); }

// A fixed-size spacer.
struct Block : wb::Widget {
    float h;
    explicit Block(float height) : h(height) { setHitTestVisible(false); }
    wb::Size measure(wb::Size) override { return {10, h}; }
};

// Drives a window's input.
struct Driver {
    wb::Context& ctx;
    wb::Window& win;

    void pointer(PointerAction a, wb::Vec2 p, int button = 0, Modifiers m = {}, int clicks = 1,
                 PointerType t = PointerType::Mouse, std::uint64_t id = 0) {
        wb::PointerEvent e{a, t, p, button, id};
        e.clicks = a == PointerAction::Down ? clicks : 0;
        e.mods = m;
        ctx.queueEvent(win.id(), e);
        ctx.update(0);
    }
    void click(wb::Vec2 p, Modifiers m = {}, int button = 0, int clicks = 1) {
        pointer(PointerAction::Down, p, button, m, clicks);
        pointer(PointerAction::Up, p, button, m);
    }
    void key(Key k, Modifiers m = {}) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, false, m});
        ctx.update(0);
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false, false, m});
        ctx.update(0);
    }
    void pad(wb::GamepadButton b) {
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, true});
        ctx.update(0);
        ctx.queueEvent(win.id(), wb::GamepadEvent{b, false});
        ctx.update(0);
    }
};

constexpr Modifiers kCtrl{.ctrl = true};
constexpr Modifiers kShift{.shift = true};
constexpr Modifiers kSuper{.super = true};

// The point inside row i (20-unit rows, at the top of the window, unscrolled).
wb::Vec2 row(std::size_t i) { return {50, static_cast<float>(i) * 20 + 10}; }

// A 300 x 200 window filled by a ListView of 20-unit rows "a<i>".
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    ListView& list = win.root().add<ListView>();
    std::shared_ptr<wb::StringListModel> model;
    Driver in{ctx, win};
    int selections = 0;
    Currents currents;
    std::vector<ItemKey> activations;

    explicit Fixture(std::size_t rows = 1000) : model(stringRows(rows)) {
        ctx.setAppleModifiers(false);
        list.setRowHeight(20);
        list.setModel(model);
        list.onSelectionChanged([this] { ++selections; })
            .onCurrentChanged([this](std::optional<ItemKey> k) { currents.push_back(k); })
            .onActivated([this](ItemKey k) { activations.push_back(k); });
        ctx.update(0);
    }
    Ranges ranges() const {
        auto r = list.selection().ranges();
        return {r.begin(), r.end()};
    }
};

}  // namespace

TEST_CASE("a click selects the row and makes it current") {
    Fixture f;
    CHECK(f.list.selectionMode() == SelectionMode::Single);
    CHECK_FALSE(f.list.current());
    f.in.click({50, 50});
    CHECK(f.ranges() == Ranges{{2, 2}});
    CHECK(f.list.current() == ItemKey{2});
    CHECK(f.list.currentIndex() == std::size_t{2});
    CHECK(f.list.isSelected(2));
    CHECK_FALSE(f.list.isSelected(3));
    CHECK(f.selections == 1);
    CHECK(f.currents == Currents{2});
    CHECK(f.list.hasFocus());
    REQUIRE(f.list.itemAt(2));
    CHECK(f.list.itemAt(2)->isSelected());
    CHECK(f.list.itemAt(2)->isCurrent());
    // The same click again changes nothing.
    f.in.click({50, 50});
    CHECK(f.selections == 1);
    CHECK(f.currents.size() == 1);
}

TEST_CASE("Primary click toggles and Shift click extends from the anchor") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    f.in.click(row(2));
    f.in.click(row(5), kCtrl);
    CHECK(f.ranges() == Ranges{{2, 2}, {5, 5}});
    f.in.click(row(8), kShift);
    CHECK(f.ranges() == Ranges{{5, 8}});
    CHECK(f.list.current() == ItemKey{8});
    // Row 10 is not visible in a 200-unit window: scroll so it is.
    f.list.setScrollOffset({0, 100});
    f.ctx.update(0);
    f.in.click({50, 10 * 20 + 10 - 100}, {.shift = true, .ctrl = true});
    CHECK(f.ranges() == Ranges{{5, 10}});
    f.list.setScrollOffset({0, 0});
    f.ctx.update(0);
    // Primary+click toggles off.
    f.in.click(row(6), kCtrl);
    CHECK(f.ranges() == Ranges{{5, 5}, {7, 10}});

    SUBCASE("with Apple modifiers Cmd toggles") {
        f.ctx.setAppleModifiers(true);
        f.in.click(row(1));
        CHECK(f.ranges() == Ranges{{1, 1}});
        f.in.click(row(3), kSuper);
        CHECK(f.ranges() == Ranges{{1, 1}, {3, 3}});
        f.in.click(row(5), kCtrl);  // Ctrl is not Primary on Apple: a plain click
        CHECK(f.ranges() == Ranges{{5, 5}});
        f.in.click(row(7), kSuper);
        f.in.click(row(5), kSuper);
        CHECK(f.ranges() == Ranges{{7, 7}});
    }
}

TEST_CASE("in Single mode modifier clicks select one row") {
    Fixture f;
    f.in.click(row(2));
    f.in.click(row(5), kCtrl);
    CHECK(f.ranges() == Ranges{{5, 5}});
    f.in.click(row(8), kShift);
    CHECK(f.ranges() == Ranges{{8, 8}});
    f.in.click(row(8), kCtrl);
    CHECK(f.ranges() == Ranges{{8, 8}});
    CHECK(f.list.current() == ItemKey{8});
}

TEST_CASE("in NoSelection mode clicks select nothing but move current") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::NoSelection);
    f.in.click(row(3));
    CHECK(f.list.selection().empty());
    CHECK(f.list.current() == ItemKey{3});
    CHECK(f.selections == 0);
    CHECK(f.currents == Currents{3});
    f.in.click(row(4), kShift);
    f.in.click(row(5), kCtrl);
    CHECK(f.list.selection().empty());
    CHECK(f.list.current() == ItemKey{5});
    // setSelection is ignored too.
    ItemSelection s;
    s.add(1, 2);
    f.list.setSelection(s);
    CHECK(f.list.selection().empty());
    CHECK_FALSE(f.list.isSelected(1));
}

TEST_CASE("setSelectionMode, setSelection and setCurrent keep the books") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    ItemSelection s;
    s.add(1, 3);
    s.add(7, 7);
    f.list.setSelection(s);
    CHECK(f.ranges() == Ranges{{1, 3}, {7, 7}});
    CHECK(f.selections == 1);
    CHECK(f.list.setCurrent(2));
    CHECK(f.currents == Currents{2});
    CHECK_FALSE(f.list.setCurrent(1000));
    CHECK(f.list.current() == ItemKey{2});
    // Single keeps one row: the current one when it is selected.
    f.list.setSelectionMode(SelectionMode::Single);
    CHECK(f.ranges() == Ranges{{2, 2}});
    CHECK(f.selections == 2);
    f.list.clearSelection();
    CHECK(f.list.selection().empty());
    CHECK(f.selections == 3);
    f.list.clearSelection();
    CHECK(f.selections == 3);
    f.list.setSelection(s);  // Single: the first key
    CHECK(f.ranges() == Ranges{{1, 1}});
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(1));
    CHECK(f.list.itemAt(1)->isSelected());
    CHECK_FALSE(f.list.itemAt(3)->isSelected());
    CHECK(f.list.itemAt(2)->isCurrent());
}

TEST_CASE("pressing a row of a multi-selection keeps the selection until the release") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    f.in.click(row(2));
    f.in.click(row(5), kCtrl);
    f.in.click(row(8), kCtrl);
    REQUIRE(f.ranges() == Ranges{{2, 2}, {5, 5}, {8, 8}});
    f.in.pointer(PointerAction::Down, row(5));
    CHECK(f.ranges() == Ranges{{2, 2}, {5, 5}, {8, 8}});
    CHECK(f.list.current() == ItemKey{5});
    f.in.pointer(PointerAction::Up, row(5));
    CHECK(f.ranges() == Ranges{{5, 5}});
    // A press on an unselected row selects at once.
    f.in.pointer(PointerAction::Down, row(6));
    CHECK(f.ranges() == Ranges{{6, 6}});
    f.in.pointer(PointerAction::Up, row(6));
    CHECK(f.ranges() == Ranges{{6, 6}});
}

TEST_CASE("a right click on an unselected row selects it and on a selected row keeps the selection") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Open", [] {});
    Ranges atOpen;
    std::optional<ItemKey> currentAtOpen;
    cm.aboutToOpen.connect([&](wb::Widget&, wb::Vec2) {
        atOpen = f.ranges();
        currentAtOpen = f.list.current();
    });
    f.list.setContextMenu(&cm);
    f.in.click(row(2));
    f.in.click(row(5), kCtrl);
    f.in.click(row(7), {}, 2);
    CHECK(cm.isOpen());
    CHECK(atOpen == Ranges{{7, 7}});
    CHECK(currentAtOpen == ItemKey{7});
    CHECK(f.list.hasFocus() == false);  // the menu has focus now
    f.in.key(Key::Escape);
    CHECK_FALSE(cm.isOpen());
    CHECK(f.list.hasFocus());
    f.in.click(row(2));
    f.in.click(row(5), kCtrl);
    f.in.click(row(2), {}, 2);
    CHECK(cm.isOpen());
    CHECK(atOpen == Ranges{{2, 2}, {5, 5}});
    CHECK(currentAtOpen == ItemKey{2});
}

TEST_CASE("a touch tap selects on release and a pan selects nothing") {
    Fixture f;
    constexpr std::uint64_t finger = 7;
    f.in.pointer(PointerAction::Down, row(3), 0, {}, 1, PointerType::Touch, finger);
    CHECK(f.list.selection().empty());
    CHECK_FALSE(f.list.hasFocus());
    f.in.pointer(PointerAction::Up, row(3), 0, {}, 0, PointerType::Touch, finger);
    CHECK(f.ranges() == Ranges{{3, 3}});
    CHECK(f.list.current() == ItemKey{3});
    // The tap focuses the view, so the selection looks active (and no ring shows).
    CHECK(f.list.hasFocus());
    CHECK_FALSE(f.win.focusVisible());
    REQUIRE(f.list.itemAt(3));
    CHECK(f.list.itemAt(3)->tag().empty());
    // A pan: the content follows the finger, nothing is selected.
    f.in.pointer(PointerAction::Down, row(8), 0, {}, 1, PointerType::Touch, finger);
    f.in.pointer(PointerAction::Move, {50, 120}, 0, {}, 0, PointerType::Touch, finger);
    f.in.pointer(PointerAction::Move, {50, 100}, 0, {}, 0, PointerType::Touch, finger);
    CHECK(f.list.scrollOffset().y > 0);
    f.ctx.update(1.0);  // rests, so no fling
    f.in.pointer(PointerAction::Up, {50, 100}, 0, {}, 0, PointerType::Touch, finger);
    CHECK(f.ranges() == Ranges{{3, 3}});
    CHECK(f.list.current() == ItemKey{3});
    CHECK(f.selections == 1);
    // A double tap activates the row on its second release.
    f.list.setScrollOffset({0, 0});
    f.ctx.update(0);
    f.in.pointer(PointerAction::Down, row(4), 0, {}, 1, PointerType::Touch, finger);
    f.in.pointer(PointerAction::Up, row(4), 0, {}, 0, PointerType::Touch, finger);
    CHECK(f.activations.empty());
    f.in.pointer(PointerAction::Down, row(4), 0, {}, 2, PointerType::Touch, finger);
    CHECK(f.activations.empty());
    f.in.pointer(PointerAction::Up, row(4), 0, {}, 0, PointerType::Touch, finger);
    CHECK(f.activations == std::vector<ItemKey>{4});
}

TEST_CASE("a double click activates the row") {
    Fixture f;
    f.in.pointer(PointerAction::Down, row(4), 0, {}, 1);
    f.in.pointer(PointerAction::Up, row(4));
    CHECK(f.activations.empty());
    f.in.pointer(PointerAction::Down, row(4), 0, {}, 2);
    f.in.pointer(PointerAction::Up, row(4));
    CHECK(f.activations == std::vector<ItemKey>{4});
    // Counted by the window when the platform does not count.
    f.in.pointer(PointerAction::Down, row(6), 0, {}, 0);
    f.in.pointer(PointerAction::Up, row(6));
    f.in.pointer(PointerAction::Down, row(6), 0, {}, 0);
    f.in.pointer(PointerAction::Up, row(6));
    CHECK(f.activations == std::vector<ItemKey>{4, 6});
}

TEST_CASE("a double click whose selection handler changes the rows activates nothing") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    bool armed = false;
    f.list.onSelectionChanged([&] {
        if (std::exchange(armed, false)) f.model->remove(0);  // the rows shift up
    });
    // Mouse: the second press toggles row 2 off, and the handler moves "a3" to index 2.
    f.in.pointer(PointerAction::Down, row(2), 0, kCtrl, 1);
    f.in.pointer(PointerAction::Up, row(2), 0, kCtrl);
    armed = true;
    f.in.pointer(PointerAction::Down, row(2), 0, kCtrl, 2);
    f.in.pointer(PointerAction::Up, row(2), 0, kCtrl);
    CHECK_FALSE(armed);
    CHECK(f.activations.empty());
    // Touch: the same on the second tap's release.
    constexpr std::uint64_t finger = 3;
    f.in.pointer(PointerAction::Down, row(5), 0, kCtrl, 1, PointerType::Touch, finger);
    f.in.pointer(PointerAction::Up, row(5), 0, kCtrl, 0, PointerType::Touch, finger);
    armed = true;
    f.in.pointer(PointerAction::Down, row(5), 0, kCtrl, 2, PointerType::Touch, finger);
    f.in.pointer(PointerAction::Up, row(5), 0, kCtrl, 0, PointerType::Touch, finger);
    CHECK_FALSE(armed);
    CHECK(f.activations.empty());
    // With the rows left alone the same presses activate.
    f.in.pointer(PointerAction::Down, row(7), 0, kCtrl, 1);
    f.in.pointer(PointerAction::Up, row(7), 0, kCtrl);
    f.in.pointer(PointerAction::Down, row(7), 0, kCtrl, 2);
    f.in.pointer(PointerAction::Up, row(7), 0, kCtrl);
    CHECK(f.activations == std::vector<ItemKey>{7});
}

TEST_CASE("presses on two rows are not a double click") {
    Fixture f;
    // Two quick taps either side of the edge between rows 1 and 2: the window counts them as a
    // double tap (4 units apart, inside the touch slop), but they hit two rows.
    constexpr std::uint64_t finger = 3;
    f.in.pointer(PointerAction::Down, {50, 38}, 0, {}, 0, PointerType::Touch, finger);
    f.in.pointer(PointerAction::Up, {50, 38}, 0, {}, 0, PointerType::Touch, finger);
    CHECK(f.ranges() == Ranges{{1, 1}});
    f.in.pointer(PointerAction::Down, {50, 42}, 0, {}, 0, PointerType::Touch, finger);
    f.in.pointer(PointerAction::Up, {50, 42}, 0, {}, 0, PointerType::Touch, finger);
    CHECK(f.activations.empty());
    CHECK(f.ranges() == Ranges{{2, 2}});  // a single tap on row 2
    // A third tap on row 2 is the double tap.
    f.in.pointer(PointerAction::Down, {50, 44}, 0, {}, 0, PointerType::Touch, finger);
    f.in.pointer(PointerAction::Up, {50, 44}, 0, {}, 0, PointerType::Touch, finger);
    CHECK(f.activations == std::vector<ItemKey>{2});
    // Mouse: a platform count of 2 on another row is a single click.
    f.in.click(row(5));
    f.in.click(row(6), {}, 0, 2);
    CHECK(f.activations == std::vector<ItemKey>{2});
    CHECK(f.ranges() == Ranges{{6, 6}});
    f.in.click(row(6), {}, 0, 2);
    CHECK(f.activations == std::vector<ItemKey>{2, 6});
}

TEST_CASE("Down and Up move the current row and select it") {
    Fixture f;
    f.list.focus();
    f.in.key(Key::Down);  // no current row: the first
    CHECK(f.list.current() == ItemKey{0});
    CHECK(f.ranges() == Ranges{{0, 0}});
    f.in.key(Key::Down);
    f.in.key(Key::Down);
    CHECK(f.list.current() == ItemKey{2});
    CHECK(f.ranges() == Ranges{{2, 2}});
    f.in.key(Key::Up);
    CHECK(f.list.current() == ItemKey{1});
    CHECK(f.ranges() == Ranges{{1, 1}});
    CHECK(f.currents == Currents{0, 1, 2, 1});
    f.in.key(Key::Space);
    CHECK(f.ranges() == Ranges{{1, 1}});
    f.list.clearSelection();
    f.in.key(Key::Space);
    CHECK(f.ranges() == Ranges{{1, 1}});
}

TEST_CASE("Up and Down are consumed at the ends") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{300, 300}});
    auto& col = win.root().add<wb::Column>();
    auto& above = col.add<wb::Button>("above");
    ListView& list = col.add<ListView>();
    list.layout().stretch = 1;
    auto& below = col.add<wb::Button>("below");
    list.setRowHeight(20);
    list.setModel(stringRows(30));
    ctx.update(0);
    Driver in{ctx, win};
    list.focus();
    in.key(Key::Down);
    in.key(Key::Up);
    CHECK(list.current() == ItemKey{0});
    CHECK(list.hasFocus());
    in.key(Key::End);
    in.key(Key::Down);
    CHECK(list.current() == ItemKey{29});
    CHECK(list.hasFocus());
    CHECK_FALSE(above.hasFocus());
    CHECK_FALSE(below.hasFocus());
    // Left and Right are not the list's: spatial navigation has them.
    in.key(Key::Left);
    CHECK(list.current() == ItemKey{29});
    // An empty list does not hold the arrows.
    list.setModel(stringRows(0));
    ctx.update(0);
    in.key(Key::Down);
    CHECK(below.hasFocus());
}

TEST_CASE("Shift+Down extends and Primary+Down moves current only, Primary+Space toggles") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    f.in.click(row(2));
    f.in.key(Key::Down, kShift);
    f.in.key(Key::Down, kShift);
    CHECK(f.ranges() == Ranges{{2, 4}});
    CHECK(f.list.current() == ItemKey{4});
    f.in.key(Key::Up, kShift);
    CHECK(f.ranges() == Ranges{{2, 3}});
    f.in.key(Key::Down, kCtrl);
    f.in.key(Key::Down, kCtrl);
    CHECK(f.list.current() == ItemKey{5});
    CHECK(f.ranges() == Ranges{{2, 3}});
    f.in.key(Key::Space, kCtrl);
    CHECK(f.ranges() == Ranges{{2, 3}, {5, 5}});
    f.in.key(Key::Space, kCtrl);
    CHECK(f.ranges() == Ranges{{2, 3}});
    // Shift extends from the anchor (the last plain or Primary-toggled row).
    f.in.key(Key::Space, kCtrl);
    f.in.key(Key::Down, kShift);
    CHECK(f.ranges() == Ranges{{5, 6}});
}

TEST_CASE("a Shift range over 100000 rows is one range") {
    Fixture f(100000);
    f.list.setSelectionMode(SelectionMode::Multi);
    f.in.click(row(0));
    f.in.key(Key::End, kShift);
    CHECK(f.ranges() == Ranges{{0, 99999}});
    CHECK(f.list.current() == ItemKey{99999});
    f.in.key(Key::Home, kShift);
    CHECK(f.ranges() == Ranges{{0, 0}});
}

TEST_CASE("Home End PageUp and PageDown move by the page") {
    Fixture f;
    f.in.click(row(0));
    f.in.key(Key::PageDown);
    CHECK(f.list.current() == ItemKey{9});
    f.in.key(Key::PageDown);
    CHECK(f.list.current() == ItemKey{18});
    f.in.key(Key::PageUp);
    CHECK(f.list.current() == ItemKey{9});
    f.in.key(Key::End);
    CHECK(f.list.current() == ItemKey{999});
    CHECK(f.ranges() == Ranges{{999, 999}});
    f.in.key(Key::PageDown);
    CHECK(f.list.current() == ItemKey{999});
    f.in.key(Key::Home);
    CHECK(f.list.current() == ItemKey{0});
    f.in.key(Key::PageUp);
    CHECK(f.list.current() == ItemKey{0});
}

TEST_CASE("Primary+A selects all in Multi mode") {
    Fixture f;
    f.in.click(row(1));
    f.in.key(Key::A, kCtrl);
    CHECK(f.ranges() == Ranges{{1, 1}});  // Single: not taken
    f.list.setSelectionMode(SelectionMode::Multi);
    f.in.key(Key::A, kCtrl);
    CHECK(f.ranges() == Ranges{{0, 999}});
    CHECK(f.list.current() == ItemKey{1});
}

TEST_CASE("Enter and gamepad A activate the current row and the D-pad moves it") {
    Fixture f;
    f.list.focus();
    f.in.key(Key::Enter);  // no current row: nothing
    CHECK(f.activations.empty());
    f.in.click(row(3));
    f.in.key(Key::Enter);
    CHECK(f.activations == std::vector<ItemKey>{3});
    f.in.pad(wb::GamepadButton::DPadDown);
    CHECK(f.list.current() == ItemKey{4});
    CHECK(f.ranges() == Ranges{{4, 4}});
    f.in.pad(wb::GamepadButton::A);
    CHECK(f.activations == std::vector<ItemKey>{3, 4});
    f.in.pad(wb::GamepadButton::DPadUp);
    f.in.pad(wb::GamepadButton::DPadUp);
    CHECK(f.list.current() == ItemKey{2});
    CHECK(f.list.hasFocus());
}

TEST_CASE("type-ahead jumps to the next row starting with the typed letters") {
    Fixture f(0);
    f.model->setRows({"Apple", "Banana", "Blueberry", "Cherry", "cranberry", "7up"});
    f.ctx.update(0);
    f.list.focus();
    f.in.key(Key::B);
    CHECK(f.list.current() == ItemKey{1});
    CHECK(f.ranges() == Ranges{{1, 1}});
    f.in.key(Key::B);  // repeating one letter cycles through its matches
    CHECK(f.list.current() == ItemKey{2});
    f.ctx.update(1.1);
    f.in.key(Key::C);
    CHECK(f.list.current() == ItemKey{3});
    f.in.key(Key::C);
    CHECK(f.list.current() == ItemKey{4});  // ASCII case-insensitive
    f.in.key(Key::C);
    CHECK(f.list.current() == ItemKey{3});  // wraps
    f.ctx.update(1.1);
    f.in.key(Key::B);
    CHECK(f.list.current() == ItemKey{1});
    f.in.key(Key::L);
    CHECK(f.list.current() == ItemKey{2});
    f.ctx.update(1.1);
    f.in.key(Key::Num7);
    CHECK(f.list.current() == ItemKey{5});
    f.ctx.update(1.1);
    f.in.key(Key::A, {.shift = true});  // Shift types a capital: still type-ahead
    CHECK(f.list.current() == ItemKey{0});
    f.ctx.update(1.1);
    f.in.key(Key::Z);  // no match: nothing moves
    CHECK(f.list.current() == ItemKey{0});
}

TEST_CASE("keyboard moves reveal the current row") {
    Fixture f;
    f.list.focus();
    f.in.key(Key::End);
    CHECK(f.list.scrollOffset().y == doctest::Approx(f.list.contentSize().h - 200));
    REQUIRE(f.list.itemAt(999));
    f.in.key(Key::Home);
    CHECK(f.list.scrollOffset().y == doctest::Approx(0));
    f.in.key(Key::PageDown);
    f.in.key(Key::PageDown);  // row 18: its bottom at 380
    CHECK(f.list.scrollOffset().y == doctest::Approx(180));
}

TEST_CASE("the Menu key opens the context menu at the current row") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{300, 400}});
    auto& col = win.root().add<wb::Column>();
    ListView& list = col.add<ListView>();
    list.layout().stretch = 1;
    col.add<Block>(200.f);
    list.setRowHeight(20);
    auto model = stringRows(100);
    list.setModel(model);
    wb::Menu& cm = win.overlay().add<wb::Menu>();
    cm.addAction("Open", [] {});
    cm.addAction("Delete", [] {});
    list.setContextMenu(&cm);
    ctx.update(0);
    Driver in{ctx, win};
    in.click(row(2));
    in.key(Key::Menu);
    REQUIRE(cm.isOpen());
    const wb::Rect r = list.itemRect(2);
    CHECK(cm.bounds().x == doctest::Approx(r.x));
    CHECK(cm.bounds().y == doctest::Approx(r.y + r.h));
    CHECK(dynamic_cast<wb::MenuItem*>(win.focusedWidget()));
    CHECK(inside(win.focusedWidget(), cm));
    in.key(Key::Escape);
    REQUIRE(list.hasFocus());
    // Shift+F10 does the same; a current row scrolled out of view clamps into the viewport.
    list.setScrollOffset({0, 1000});
    ctx.update(0);
    in.key(Key::F10, kShift);
    REQUIRE(cm.isOpen());
    CHECK(cm.bounds().y == doctest::Approx(list.bounds().y));
    in.key(Key::Escape);
    // No current row: the view declines and the window opens the menu below the view.
    model->setRows({"x", "y"});
    ctx.update(0);
    REQUIRE_FALSE(list.current());
    REQUIRE(list.hasFocus());
    in.key(Key::Menu);
    REQUIRE(cm.isOpen());
    CHECK(cm.bounds().y == doctest::Approx(list.bounds().y + list.bounds().h + cm.gap()));
    CHECK(cm.bounds().x == doctest::Approx(list.bounds().x));
}

TEST_CASE("rows inserted above shift the selection and current") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    f.in.click(row(5));
    f.in.click(row(7), kCtrl);
    const int before = f.selections;
    f.currents.clear();
    f.model->insert(0, "new");
    CHECK(f.ranges() == Ranges{{6, 6}, {8, 8}});
    CHECK(f.list.current() == ItemKey{8});
    CHECK(f.selections == before + 1);
    CHECK(f.currents == Currents{8});
    // Below: nothing moves and nothing is emitted.
    f.model->insert(20, "later");
    CHECK(f.ranges() == Ranges{{6, 6}, {8, 8}});
    CHECK(f.selections == before + 1);
    CHECK(f.currents.size() == 1);
    // The anchor moved too.
    f.ctx.update(0);
    f.in.click(row(9), kShift);
    CHECK(f.ranges() == Ranges{{8, 9}});
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(8));
    CHECK(f.list.itemAt(8)->isSelected());
    CHECK_FALSE(f.list.itemAt(7)->isSelected());
}

TEST_CASE("rows removed under the current row move current to the next row") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    f.in.click(row(5));
    f.in.click(row(6), kCtrl);
    f.currents.clear();
    f.model->remove(5);
    CHECK(f.list.current() == ItemKey{5});  // the row now at its index ("a6")
    CHECK(f.ranges() == Ranges{{5, 5}});
    CHECK(f.currents == Currents{5});
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(5));
    CHECK(f.list.itemAt(5)->text() == "a6");
    CHECK(f.list.itemAt(5)->isCurrent());
    CHECK(f.list.itemAt(5)->isSelected());
    // Rows removed above shift it.
    f.model->remove(0, 2);
    CHECK(f.list.current() == ItemKey{3});
    CHECK(f.ranges() == Ranges{{3, 3}});
    // The last row: current moves to the new last row.
    CHECK(f.list.setCurrent(996));
    f.model->remove(996);
    CHECK(f.list.current() == ItemKey{995});
    // Every row: no current row, reported as nullopt.
    f.currents.clear();
    f.model->remove(0, 1000);
    CHECK_FALSE(f.list.current());
    CHECK(f.list.selection().empty());
    CHECK(f.currents == Currents{std::nullopt});
    // A reset clears the selection and the current row.
    f.model->setRows({"a", "b"});
    f.list.setCurrent(1);
    f.list.setSelection([] {
        ItemSelection s;
        s.add(0, 1);
        return s;
    }());
    f.currents.clear();
    f.model->setRows({"c"});
    CHECK_FALSE(f.list.current());
    CHECK(f.list.selection().empty());
    CHECK(f.currents == Currents{std::nullopt});
    // Again with no current row: nothing to report.
    f.model->setRows({"d"});
    CHECK(f.currents.size() == 1);
    // setModel(nullptr) clears it too.
    f.list.setCurrent(0);
    f.currents.clear();
    f.list.setModel(nullptr);
    CHECK_FALSE(f.list.current());
    CHECK(f.currents == Currents{std::nullopt});
}

TEST_CASE("the current row shows the focus ring only while the view has focus and focus is visible") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{300, 240}});
    auto& col = win.root().add<wb::Column>();
    auto& before = col.add<wb::Button>("before");
    ListView& list = col.add<ListView>();
    list.layout().stretch = 1;
    list.setRowHeight(20);
    list.setModel(stringRows(100));
    ctx.update(0);
    Driver in{ctx, win};
    const wb::Color ring = ctx.theme().tokens().palette.focusRing;
    auto ringVertices = [&] {
        int n = 0;
        float y0 = 1e9f, y1 = -1e9f;
        for (auto& v : ctx.paintWindow(win).vertices) {
            if ((v.color & 0xFFFFFF) != (ring.packABGR() & 0xFFFFFF)) continue;
            ++n;
            y0 = std::min(y0, v.pos.y);
            y1 = std::max(y1, v.pos.y);
        }
        return std::tuple{n, y0, y1};
    };
    list.setCurrent(2);
    before.focus();
    in.key(Key::Tab);
    REQUIRE(list.hasFocus());
    ctx.update(0);
    auto [n, y0, y1] = ringVertices();
    CHECK(n > 0);
    const wb::Rect r = list.itemRect(2);
    CHECK(y0 >= r.y - 4);  // the row's ring, not the view's
    CHECK(y1 <= r.y + r.h + 4);
    // A click focuses the view without a visible ring.
    in.click({50, list.bounds().y + 4 * 20 + 10});
    REQUIRE(list.current() == ItemKey{4});
    CHECK(std::get<0>(ringVertices()) == 0);
    // The arrows show it again, on the new current row.
    in.key(Key::Down);
    auto [n2, a0, a1] = ringVertices();
    CHECK(n2 > 0);
    CHECK(a0 >= list.itemRect(5).y - 4);
    // Focus elsewhere: none.
    in.key(Key::Tab, kShift);
    REQUIRE(before.hasFocus());
    const auto [n3, b0, b1] = ringVertices();
    (void)b1;
    CHECK(b0 < list.bounds().y);  // only the button's ring
    CHECK(n3 > 0);
}

TEST_CASE("selected rows have the checked state and the inactive tag while the view has no focus") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{300, 240}});
    auto& col = win.root().add<wb::Column>();
    ListView& list = col.add<ListView>();
    list.layout().stretch = 1;
    auto& other = col.add<wb::Button>("other");
    list.setRowHeight(20);
    list.setModel(stringRows(100));
    ctx.update(0);
    Driver in{ctx, win};
    REQUIRE(list.itemAt(0));
    CHECK(list.itemAt(0)->tag() == "inactive");
    in.click(row(2));
    REQUIRE(list.hasFocus());
    for (std::size_t i = 0; i < 8; ++i) {
        REQUIRE(list.itemAt(i));
        CHECK(list.itemAt(i)->tag().empty());
        CHECK(checked(*list.itemAt(i)) == (i == 2));
    }
    other.focus();
    ctx.update(0);
    for (std::size_t i = 0; i < 8; ++i) CHECK(list.itemAt(i)->tag() == "inactive");
    CHECK(checked(*list.itemAt(2)));
    // The theme dims an inactive selection.
    const wb::Theme& th = ctx.theme();
    CHECK(list.itemAt(2)->style().background == th.resolve("ListRow", "inactive", wb::WidgetState::Checked).background);
    // Rows bound while inactive are inactive.
    list.setScrollOffset({0, 400});
    ctx.update(0);
    REQUIRE(list.itemAt(25));
    CHECK(list.itemAt(25)->tag() == "inactive");
    list.focus();
    ctx.update(0);
    CHECK(list.itemAt(25)->tag().empty());
}

TEST_CASE("focus in a delegate's field keeps the rows active") {
    Fixture f(100);
    f.list.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::TextField>(); },
                        .bind = [](ViewItem& item, wb::Widget& content) {
                            static_cast<wb::TextField&>(content).setText(item.text());
                        }});
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(1));
    CHECK(f.list.itemAt(0)->tag() == "inactive");
    f.list.itemAt(1)->content()->focus();
    f.ctx.update(0);
    CHECK(f.list.itemAt(0)->tag().empty());
    CHECK(f.list.itemAt(1)->tag().empty());
    // Typing in the field is not type-ahead, and its keys stay its own.
    f.in.key(Key::B);
    CHECK_FALSE(f.list.current());
    f.win.clearFocus();
    f.ctx.update(0);
    CHECK(f.list.itemAt(0)->tag() == "inactive");
}

TEST_CASE("a focused row whose model row changed is bound again when focus leaves it") {
    Fixture f(100);
    f.list.setDelegate({.create = [](ViewItem& item) -> wb::Widget& { return item.add<wb::TextField>(); },
                        .bind = [](ViewItem& item, wb::Widget& content) {
                            static_cast<wb::TextField&>(content).setText(item.text());
                        }});
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(0));
    auto* field = static_cast<wb::TextField*>(f.list.itemAt(0)->content());
    field->focus();
    f.model->set(0, "changed");
    f.ctx.update(0);
    CHECK(field->text() == "a0");  // pinned: keeps its content while focused
    f.list.focus();
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(0));
    CHECK(f.list.itemAt(0)->text() == "changed");
    CHECK(static_cast<wb::TextField*>(f.list.itemAt(0)->content())->text() == "changed");
}

TEST_CASE("removing the view from an activated handler is safe") {
    SUBCASE("a double click") {
        Fixture f;
        f.list.onActivated([&](ItemKey) { f.list.remove(); });
        f.in.pointer(PointerAction::Down, row(4), 0, {}, 1);
        f.in.pointer(PointerAction::Up, row(4));
        f.in.pointer(PointerAction::Down, row(4), 0, {}, 2);
        f.in.pointer(PointerAction::Up, row(4));
        CHECK(f.win.root().children().empty());
        f.in.key(Key::Down);
    }
    SUBCASE("Enter") {
        Fixture f;
        f.list.onActivated([&](ItemKey) { f.list.remove(); });
        f.in.click(row(1));
        f.in.key(Key::Enter);
        CHECK(f.win.root().children().empty());
        f.in.key(Key::Enter);
    }
    SUBCASE("a selection handler") {
        Fixture f;
        f.list.onSelectionChanged([&] { f.list.remove(); });
        f.in.click(row(1));
        CHECK(f.win.root().children().empty());
    }
    SUBCASE("a model handler") {
        Fixture f;
        f.in.click(row(3));
        f.list.onCurrentChanged([&](std::optional<ItemKey>) { f.list.remove(); });
        f.model->remove(3);
        f.ctx.update(0);
        CHECK(f.win.root().children().empty());
    }
}

TEST_CASE("the tap that stops a fling selects nothing") {
    Fixture f;
    constexpr std::uint64_t finger = 3;
    auto touch = [&](PointerAction a, float y, double dt) {
        wb::PointerEvent e{a, PointerType::Touch, {50, y}, 0, finger};
        e.clicks = a == PointerAction::Down ? 1 : 0;
        f.ctx.queueEvent(f.win.id(), e);
        f.ctx.update(dt);
    };
    float y = 180;
    touch(PointerAction::Down, y, 0.01);
    for (int i = 0; i < 5; ++i) touch(PointerAction::Move, y -= 20, 0.01);
    touch(PointerAction::Up, y, 0.01);
    REQUIRE(f.list.flinging());
    touch(PointerAction::Down, 50, 0.01);
    CHECK_FALSE(f.list.flinging());
    touch(PointerAction::Up, 50, 0.01);
    CHECK(f.list.selection().empty());
    CHECK_FALSE(f.list.current());
    CHECK(f.selections == 0);
    // The next tap selects.
    touch(PointerAction::Down, 50, 0.01);
    touch(PointerAction::Up, 50, 0.01);
    CHECK(f.list.selection().count() == 1);
}

TEST_CASE("a right click in Single and NoSelection modes") {
    Fixture f;
    wb::Menu& cm = f.win.overlay().add<wb::Menu>();
    cm.addAction("Open", [] {});
    f.list.setContextMenu(&cm);
    f.in.click(row(2));
    f.in.click(row(4), {}, 2);  // Single: the unselected row becomes the selection
    CHECK(cm.isOpen());
    CHECK(f.ranges() == Ranges{{4, 4}});
    CHECK(f.list.current() == ItemKey{4});
    f.in.key(Key::Escape);
    f.in.click(row(4), {}, 2);  // the selected row keeps it
    CHECK(f.ranges() == Ranges{{4, 4}});
    f.in.key(Key::Escape);
    f.list.setSelectionMode(SelectionMode::NoSelection);
    const int before = f.selections;
    f.in.click(row(6), {}, 2);  // NoSelection: only the current row moves
    CHECK(cm.isOpen());
    CHECK(f.list.selection().empty());
    CHECK(f.list.current() == ItemKey{6});
    CHECK(f.selections == before);
}

TEST_CASE("Primary+Shift+arrow adds a range to the selection") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    f.in.click(row(1));
    f.in.click(row(5), kCtrl);  // anchor 5
    f.in.key(Key::Down, {.shift = true, .ctrl = true});
    f.in.key(Key::Down, {.shift = true, .ctrl = true});
    CHECK(f.ranges() == Ranges{{1, 1}, {5, 7}});
    CHECK(f.list.current() == ItemKey{7});
    // Already covered: nothing changes and nothing is emitted.
    const int before = f.selections;
    f.in.key(Key::Up, {.shift = true, .ctrl = true});
    CHECK(f.ranges() == Ranges{{1, 1}, {5, 7}});
    CHECK(f.selections == before);
}

TEST_CASE("type-ahead keys within the timeout extend the prefix") {
    Fixture f(0);
    f.model->setRows({"bat", "bee", "bed", "cab"});
    f.ctx.update(0);
    f.list.focus();
    f.in.key(Key::B);
    CHECK(f.list.current() == ItemKey{0});
    f.ctx.update(0.9);
    f.in.key(Key::E);  // "be": still one prefix
    CHECK(f.list.current() == ItemKey{1});
    f.ctx.update(0.9);
    f.in.key(Key::D);  // "bed"
    CHECK(f.list.current() == ItemKey{2});
    f.ctx.update(1.1);
    f.in.key(Key::E);  // a new prefix "e": no row
    CHECK(f.list.current() == ItemKey{2});
}

TEST_CASE("a Shift click with no anchor selects the clicked row") {
    Fixture f;
    f.list.setSelectionMode(SelectionMode::Multi);
    f.in.click(row(4), kShift);
    CHECK(f.ranges() == Ranges{{4, 4}});
    CHECK(f.list.current() == ItemKey{4});
    f.in.click(row(6), kShift);  // the click set the anchor
    CHECK(f.ranges() == Ranges{{4, 6}});
}

namespace {
// A list that never takes focus from a press (a ComboBox's list).
struct NoPressFocusList : ListView {
    bool focusOnPress() const override { return false; }
};
}  // namespace

TEST_CASE("a press on a list row leaves focus where it was") {
    wb::Context ctx;
    ctx.setAppleModifiers(false);
    wb::Window& win = ctx.createWindow({.size{300, 240}});
    auto& col = win.root().add<wb::Column>();
    auto& field = col.add<wb::TextField>();
    auto& list = col.add<NoPressFocusList>();
    list.layout().stretch = 1;
    list.setRowHeight(20);
    list.setModel(stringRows(100));
    list.setDragEnabled(true);
    ctx.update(0);
    field.focus();
    ctx.update(0);
    REQUIRE(field.hasFocus());
    int blurs = 0;
    field.blurred.connect([&] { ++blurs; });
    Driver in{ctx, win};
    const auto at = [&](std::size_t i) {
        const wb::Rect r = list.itemRect(i);
        return wb::Vec2{r.x + 20, r.y + r.h * 0.5f};
    };
    // A click selects the row and focus stays in the field.
    in.click(at(2));
    CHECK(field.hasFocus());
    CHECK_FALSE(list.hasFocus());
    CHECK(list.isSelected(2));
    // A tap.
    constexpr std::uint64_t finger = 5;
    in.pointer(PointerAction::Down, at(3), 0, {}, 1, PointerType::Touch, finger);
    in.pointer(PointerAction::Up, at(3), 0, {}, 0, PointerType::Touch, finger);
    CHECK(field.hasFocus());
    CHECK(list.isSelected(3));
    // A long press on an unselected row selects it (and starts a drag).
    in.pointer(PointerAction::Down, at(5), 0, {}, 1, PointerType::Touch, finger + 1);
    ctx.update(0.6);
    in.pointer(PointerAction::Move, at(5) + wb::Vec2{0, 20}, 0, {}, 0, PointerType::Touch, finger + 1);
    CHECK(list.isSelected(5));
    CHECK(field.hasFocus());
    in.pointer(PointerAction::Up, at(5) + wb::Vec2{0, 20}, 0, {}, 0, PointerType::Touch, finger + 1);
    CHECK(field.hasFocus());
    CHECK(blurs == 0);
}

TEST_CASE("a throwing selectionChanged handler does not lose currentChanged") {
    Fixture f;
    bool boom = false;
    std::function<void()> meanwhile;
    f.list.selectionChanged.connect([&] {
        if (!std::exchange(boom, false)) return;
        if (meanwhile) meanwhile();
        throw std::runtime_error("app");
    });
    f.in.click(row(1));
    f.currents.clear();
    boom = true;
    SUBCASE("a click") {
        CHECK_THROWS_AS(f.in.pointer(PointerAction::Down, row(4)), std::runtime_error);
        CHECK(f.currents == Currents{4});
    }
    SUBCASE("a key") {
        CHECK_THROWS_AS(f.in.key(Key::Down), std::runtime_error);
        CHECK(f.currents == Currents{2});
    }
    SUBCASE("a removal that leaves the key the same") {
        CHECK_THROWS_AS(f.model->remove(1), std::runtime_error);
        CHECK(f.currents == Currents{1});
    }
    SUBCASE("a handler that moved it first") {
        meanwhile = [&] { f.list.setCurrent(7); };
        CHECK_THROWS_AS(f.in.pointer(PointerAction::Down, row(4)), std::runtime_error);
        CHECK(f.currents == Currents{7});  // told by setCurrent, once
    }
    SUBCASE("a handler that removed the view") {
        meanwhile = [&] { f.list.remove(wb::Transition::Immediate); };
        CHECK_THROWS_AS(f.in.pointer(PointerAction::Down, row(4)), std::runtime_error);
        CHECK(f.currents.empty());
        CHECK(f.win.root().children().empty());
        return;
    }
    SUBCASE("a currentChanged handler that throws too") {
        f.list.currentChanged.connect([](std::optional<ItemKey>) { throw std::logic_error("app"); });
        CHECK_THROWS_AS(f.in.pointer(PointerAction::Down, row(4)), std::runtime_error);
        CHECK(f.currents == Currents{4});
        CHECK_THROWS_AS(f.ctx.update(0), std::logic_error);  // the second error
    }
    const Currents told = f.currents;
    f.ctx.update(0);
    CHECK(f.currents == told);
    REQUIRE_FALSE(told.empty());
    CHECK(f.list.current() == told.back());
}

// ---- Disabled rows ----

namespace {

bool off(const ListView& l, std::size_t i) {
    const ViewItem* it = l.itemAt(i);
    return it && it->state().has(wb::WidgetState::Disabled);
}

// Rows that answer from a set, and count how often they are asked.
struct AskedRows : wb::ListModel {
    std::size_t rows;
    std::function<bool(std::size_t)> on = [](std::size_t) { return true; };
    mutable std::size_t asked = 0;
    explicit AskedRows(std::size_t n) : rows(n) {}
    std::size_t rowCount() const override { return rows; }
    std::string text(std::size_t row, std::size_t) const override { return "r" + std::to_string(row); }
    bool enabled(std::size_t row) const override {
        ++asked;
        return on(row);
    }
};

}  // namespace

TEST_CASE("a click on a disabled row focuses the view and changes nothing else") {
    for (const SelectionMode mode : {SelectionMode::Single, SelectionMode::Multi}) {
        Fixture f;
        f.list.setSelectionMode(mode);
        f.model->setEnabled(2, false);
        f.ctx.update(0);
        CHECK(off(f.list, 2));
        CHECK_FALSE(off(f.list, 1));
        CHECK_FALSE(f.list.itemEnabled(2));
        CHECK(f.list.itemEnabled(1));
        CHECK_FALSE(f.list.itemEnabled(1000));
        f.list.setSelection([] { ItemSelection s; s.add(4, 4); return s; }());
        REQUIRE(f.list.setCurrent(4));
        f.selections = 0;
        f.currents.clear();
        REQUIRE_FALSE(f.list.hasFocus());
        f.in.click(row(2));
        CHECK(f.list.hasFocus());
        f.in.click(row(2), kCtrl);
        f.in.click(row(2), kShift);
        f.in.click(row(2), {}, 0, 2);
        CHECK(f.ranges() == Ranges{{4, 4}});
        CHECK(f.list.current() == ItemKey{4});
        CHECK(f.selections == 0);
        CHECK(f.currents.empty());
        CHECK(f.activations.empty());
        f.model->setEnabled(2, true);
        f.ctx.update(0);
        CHECK_FALSE(off(f.list, 2));
        f.in.click(row(2));
        CHECK(f.ranges() == Ranges{{2, 2}});
    }
}

TEST_CASE("a tap on a disabled row focuses the view and selects nothing") {
    Fixture f;
    f.model->setEnabled(2, false);
    f.ctx.update(0);
    f.in.pointer(PointerAction::Down, row(2), 0, {}, 1, PointerType::Touch, 5);
    CHECK_FALSE(f.list.hasFocus());  // it may become a pan
    f.in.pointer(PointerAction::Up, row(2), 0, {}, 1, PointerType::Touch, 5);
    CHECK(f.list.hasFocus());
    CHECK(f.ranges().empty());
    CHECK_FALSE(f.list.current());
    // A drag that starts on it pans.
    f.in.pointer(PointerAction::Down, row(2), 0, {}, 1, PointerType::Touch, 6);
    for (int i = 1; i <= 4; ++i)
        f.in.pointer(PointerAction::Move, row(2) - wb::Vec2{0, static_cast<float>(i) * 10}, 0, {}, 1, PointerType::Touch, 6);
    CHECK(f.list.scrollOffset().y > 0);
    f.in.pointer(PointerAction::Up, {50, 10}, 0, {}, 1, PointerType::Touch, 6);
}

TEST_CASE("a right-click on a disabled row opens the menu as on empty space") {
    Fixture f(5);
    f.model->setEnabled(2, false);
    int opened = 0;
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Paste", [] {});
    menu.aboutToOpen.connect([&](wb::Widget&, wb::Vec2) { ++opened; });
    f.list.setContextMenu(&menu);
    f.list.setSelectionMode(SelectionMode::Multi);
    f.list.setSelection([] { ItemSelection s; s.add(0, 1); return s; }());
    f.ctx.update(0);
    f.in.click(row(2), {}, 2);
    CHECK(opened == 1);
    CHECK(f.ranges() == Ranges{{0, 1}});
    CHECK_FALSE(f.list.current());
}

TEST_CASE("keys land on the nearest enabled row past a disabled one, else before it") {
    Fixture f(30);
    for (const std::size_t i : {0u, 3u, 4u, 11u, 28u, 29u}) f.model->setEnabled(i, false);
    f.ctx.update(0);
    f.list.focus();
    f.in.key(Key::Down);
    CHECK(f.list.currentIndex() == std::size_t{1});  // no current row: the first enabled
    f.in.key(Key::Up);
    CHECK(f.list.currentIndex() == std::size_t{1});  // nothing enabled above
    f.in.key(Key::Down);
    f.in.key(Key::Down);
    CHECK(f.list.currentIndex() == std::size_t{5});
    f.in.key(Key::Up);
    CHECK(f.list.currentIndex() == std::size_t{2});
    f.in.pad(wb::GamepadButton::DPadDown);
    CHECK(f.list.currentIndex() == std::size_t{5});
    f.in.pad(wb::GamepadButton::DPadUp);
    CHECK(f.list.currentIndex() == std::size_t{2});
    f.in.key(Key::End);
    CHECK(f.list.currentIndex() == std::size_t{27});
    f.in.key(Key::Down);
    CHECK(f.list.currentIndex() == std::size_t{27});
    f.in.key(Key::PageDown);
    CHECK(f.list.currentIndex() == std::size_t{27});
    f.in.key(Key::Home);
    CHECK(f.list.currentIndex() == std::size_t{1});
    f.in.key(Key::PageDown);
    const std::size_t page = *f.list.currentIndex();
    CHECK(page > 5);
    CHECK(f.list.itemEnabled(page));
    f.in.key(Key::Home);
    f.model->setEnabled(page, false);
    f.in.key(Key::PageDown);
    CHECK(*f.list.currentIndex() > page);
    CHECK(f.list.itemEnabled(*f.list.currentIndex()));
}

TEST_CASE("Space, Enter and gamepad A do nothing on a disabled current row") {
    Fixture f(5);
    f.list.setSelectionMode(SelectionMode::Multi);
    f.model->setEnabled(2, false);
    f.ctx.update(0);
    f.list.focus();
    REQUIRE(f.list.setCurrent(2));  // app code may
    CHECK(f.list.current() == ItemKey{2});
    f.in.key(Key::Space);
    f.in.key(Key::Space, kCtrl);
    f.in.key(Key::Space, kShift);
    f.in.key(Key::Enter);
    f.in.pad(wb::GamepadButton::A);
    CHECK(f.ranges().empty());
    CHECK(f.activations.empty());
    f.list.setSelection([] { ItemSelection s; s.add(2, 2); return s; }());
    CHECK(f.list.isSelected(2));
}

TEST_CASE("type-ahead passes over disabled rows") {
    Fixture f(5);
    f.model->setRows({"apple", "beta", "bear", "cat"});
    f.model->setEnabled(1, false);
    f.ctx.update(0);
    f.list.focus();
    f.in.key(Key::B);
    CHECK(f.list.currentIndex() == std::size_t{2});
}

TEST_CASE("Shift ranges and Select All leave disabled rows out") {
    Fixture f(10);
    f.list.setSelectionMode(SelectionMode::Multi);
    f.model->setEnabled(3, false);
    f.model->setEnabled(5, false);
    f.ctx.update(0);
    f.in.click(row(1));
    f.in.click(row(7), kShift);
    CHECK(f.ranges() == Ranges{{1, 2}, {4, 4}, {6, 7}});
    f.in.key(Key::A, kCtrl);
    CHECK(f.ranges() == Ranges{{0, 2}, {4, 4}, {6, 9}});
    const int before = f.selections;
    f.in.key(Key::A, kCtrl);
    CHECK(f.selections == before);
    f.in.click(row(2));
    f.in.key(Key::Down, kShift);
    CHECK(f.ranges() == Ranges{{2, 2}, {4, 4}});
    // The anchor may become disabled: the range still counts from it.
    f.in.click(row(6));
    f.model->setEnabled(6, false);
    f.ctx.update(0);
    f.in.click(row(8), kShift);
    CHECK(f.ranges() == Ranges{{7, 8}});
}

TEST_CASE("100000 rows, Select All with one disabled, two ranges") {
    Fixture f(0);
    auto rows = std::make_shared<AskedRows>(100000);
    rows->on = [](std::size_t i) { return i != 50000; };
    f.list.setSelectionMode(SelectionMode::Multi).setModel(rows);
    f.ctx.update(0);
    f.list.focus();
    rows->asked = 0;
    f.in.key(Key::A, kCtrl);
    CHECK(f.ranges() == Ranges{{0, 49999}, {50001, 99999}});
    CHECK(rows->asked <= 100010);
    CHECK(f.selections == 1);
}

TEST_CASE("the model is asked for the rows that are bound, not for every frame") {
    Fixture f(0);
    auto rows = std::make_shared<AskedRows>(1000);
    f.list.setModel(rows);
    f.ctx.update(0);
    CHECK(rows->asked > 0);
    CHECK(rows->asked < 40);
    f.list.setScrollOffset({0, 5});  // another row comes into view
    f.ctx.update(0);
    rows->asked = 0;
    for (int i = 0; i < 5; ++i) {
        f.list.invalidatePaint();
        f.ctx.update(0.016);
        f.ctx.render();
    }
    f.list.setScrollOffset({0, 9});
    f.ctx.update(0);
    CHECK(rows->asked == 0);
    rows->rowsChanged.emit(1, 1);
    f.ctx.update(0);
    CHECK(rows->asked == 1);
}

TEST_CASE("all rows disabled") {
    Fixture f(6);
    f.list.setSelectionMode(SelectionMode::Multi);
    for (std::size_t i = 0; i < 6; ++i) f.model->setEnabled(i, false);
    f.ctx.update(0);
    f.in.click(row(1));
    CHECK(f.list.hasFocus());
    for (const Key k : {Key::Down, Key::Up, Key::Home, Key::End, Key::PageDown, Key::PageUp, Key::Space, Key::Enter}) {
        f.in.key(k);
        f.in.key(k, kShift);
    }
    f.in.key(Key::A, kCtrl);
    f.in.pad(wb::GamepadButton::DPadDown);
    f.in.pad(wb::GamepadButton::DPadUp);
    CHECK(f.ranges().empty());
    CHECK_FALSE(f.list.current());
    CHECK(f.selections == 0);
    CHECK(f.activations.empty());
    CHECK(f.list.hasFocus());
}

TEST_CASE("a row disabled while it is selected, hovered or pressed") {
    Fixture f(6);
    f.in.click(row(2));
    f.in.pointer(PointerAction::Move, row(2));
    REQUIRE(f.list.itemAt(2)->state().has(wb::WidgetState::Hovered));
    f.model->setEnabled(2, false);
    f.ctx.update(0);
    CHECK(f.list.isSelected(2));
    CHECK(f.list.current() == ItemKey{2});
    CHECK(checked(*f.list.itemAt(2)));
    CHECK_FALSE(f.list.itemAt(2)->state().has(wb::WidgetState::Hovered));
    CHECK(f.list.hasFocus());
    // Between the presses of a double click.
    f.in.pointer(PointerAction::Down, row(4));
    f.in.pointer(PointerAction::Up, row(4));
    f.model->setEnabled(4, false);
    f.in.click(row(4), {}, 0, 2);
    CHECK(f.activations.empty());
    // A press that waits for its release (in the selection, with drags on).
    f.list.setSelectionMode(SelectionMode::Multi).setDragEnabled(true);
    f.list.setSelection([] { ItemSelection s; s.add(0, 1); return s; }());
    f.in.pointer(PointerAction::Down, row(1));
    f.model->setEnabled(1, false);
    f.in.pointer(PointerAction::Up, row(1));
    CHECK(f.ranges() == Ranges{{0, 1}});
}

TEST_CASE("a disabled row's widgets are disabled with it, and a focus in them goes to the view") {
    Fixture f(6);
    int clicks = 0;
    f.list.setDelegate({[&](ViewItem& it) -> wb::Widget& {
                            auto& b = it.add<wb::Button>("x");
                            b.clicked.connect([&] { ++clicks; });
                            return b;
                        },
                        {}});
    f.ctx.update(0);
    f.in.click(row(1));
    CHECK(clicks == 1);
    wb::Widget& button = *f.list.itemAt(1)->children().front();
    button.focus();
    REQUIRE(button.hasFocus());
    f.model->setEnabled(1, false);
    f.ctx.update(0);
    CHECK(off(f.list, 1));
    CHECK_FALSE(button.enabled());
    CHECK(f.list.hasFocus());
    f.in.click(row(1));
    CHECK(clicks == 1);
    f.model->setEnabled(1, true);
    f.ctx.update(0);
    f.in.click(row(1));
    CHECK(clicks == 2);
}

TEST_CASE("a disabled row keeps its state while rows are inserted, moved and scrolled") {
    Fixture f(100);
    f.model->setEnabled(2, false);
    f.ctx.update(0);
    f.model->insert(0, "new");
    f.ctx.update(0);
    CHECK_FALSE(off(f.list, 2));
    CHECK(off(f.list, 3));
    f.model->move(3, 1, 0);
    f.ctx.update(0);
    CHECK(off(f.list, 0));
    CHECK_FALSE(off(f.list, 3));
    for (const float y : {0.f, 90.f, 700.f, 0.f}) {
        f.list.setScrollOffset({0, y});
        f.ctx.update(0);
        for (std::size_t i = 0; i < 100; ++i)
            if (f.list.itemAt(i)) CHECK(off(f.list, i) == (i == 0));
    }
}

TEST_CASE("a handler or a model that changes the rows while a disabled row is looked at") {
    Fixture f(0);
    auto rows = std::make_shared<AskedRows>(50);
    f.list.setSelectionMode(SelectionMode::Multi).setModel(rows);
    f.ctx.update(0);
    f.list.focus();
    bool armed = true;
    rows->on = [&, r = rows.get()](std::size_t i) {
        if (i == 20 && armed) {
            armed = false;
            r->rows = 5;
            r->reset.emit();
        }
        return i != 3;
    };
    f.in.key(Key::A, kCtrl);
    CHECK(f.list.count() == 5);
    CHECK(f.ranges().empty());
    f.in.key(Key::A, kCtrl);
    CHECK(f.ranges() == Ranges{{0, 2}, {4, 4}});
}

TEST_CASE("a Shift range whose model inserts rows when asked leaves the current row on its data") {
    for (const bool byKey : {true, false}) {
        CAPTURE(byKey);
        Fixture f(0);
        auto rows = std::make_shared<AskedRows>(10);
        f.list.setSelectionMode(SelectionMode::Multi).setModel(rows);
        f.ctx.update(0);
        f.list.focus();
        f.in.click(row(1));
        REQUIRE(f.list.current() == ItemKey{1});
        bool armed = true;
        // Row 1 is asked about for the range alone: the move only looks at the row it goes to.
        rows->on = [&, r = rows.get()](std::size_t i) {
            if (i == 1 && std::exchange(armed, false)) {
                r->rows += 2;
                r->rowsInserted.emit(0, 2);
            }
            return true;
        };
        if (byKey) f.in.key(Key::Down, kShift);
        else f.in.click(row(2), kShift);
        REQUIRE_FALSE(armed);
        CHECK(f.list.count() == 12);
        CHECK(f.list.current() == ItemKey{3});
        CHECK(f.ranges() == Ranges{{3, 3}});
        f.in.key(Key::Down, kShift);  // and the next range counts from there
        CHECK(f.ranges() == Ranges{{3, 4}});
    }
}

TEST_CASE("the tooltip of a disabled row still shows") {
    Fixture f(5);
    f.model->setRows({std::string(200, 'w'), "b"});
    f.model->setEnabled(0, false);
    f.ctx.update(0);
    f.in.pointer(PointerAction::Move, row(0));
    f.ctx.update(1);
    f.ctx.update(0);
    bool shown = false;
    for (const auto& c : f.win.overlay().children()) shown = shown || (c->typeName() == "Tooltip" && c->visible());
    CHECK(shown);
}

TEST_CASE("a removed current row goes to the nearest enabled one") {
    Fixture f(8);
    f.list.setSelectionMode(SelectionMode::Multi);
    f.model->setEnabled(3, false);
    f.model->setEnabled(4, false);
    f.model->setEnabled(7, false);
    f.ctx.update(0);
    f.list.setCurrent(2);
    f.currents.clear();
    f.model->remove(2);  // a3 and a4 are disabled
    CHECK(f.list.currentIndex() == std::size_t{4});
    CHECK(f.model->at(4) == "a5");
    CHECK(f.currents == Currents{4});  // told once
    // A Shift range starts there too.
    f.ctx.update(0);
    f.list.focus();
    f.in.key(Key::Up, kShift);
    CHECK(f.ranges() == Ranges{{1, 1}, {4, 4}});
    f.list.setCurrent(5);
    f.model->remove(5);  // only the disabled a7 is past it
    CHECK(f.list.currentIndex() == std::size_t{4});
    // An app's Delete key meets no disabled row before the enabled ones are gone.
    while (const auto at = f.list.currentIndex()) {
        if (!f.list.itemEnabled(*at)) break;
        f.model->remove(*at);
    }
    CHECK(f.model->rowCount() == 3);
    CHECK(f.list.currentIndex() == std::size_t{0});  // none enabled: the row that took a0's place
    for (std::size_t i = 0; i < 3; ++i) CHECK_FALSE(f.list.itemEnabled(i));
}

TEST_CASE("a removal asks a model without disabled rows once, and only for a lost current row") {
    Fixture f(0);
    auto rows = std::make_shared<AskedRows>(50);
    f.list.setModel(rows);
    f.ctx.update(0);
    f.list.setCurrent(5);
    rows->asked = 0;
    rows->rows = 49;
    rows->rowsRemoved.emit(8, 1);
    CHECK(rows->asked == 0);
    rows->rows = 48;
    rows->rowsRemoved.emit(5, 1);
    CHECK(rows->asked == 1);
    CHECK(f.list.currentIndex() == std::size_t{5});
}

TEST_CASE("a model that signals its removals late is asked when its rows are known") {
    Fixture f(0);
    auto rows = std::make_shared<AskedRows>(6);
    std::size_t out = 0;  // the largest row it was asked for while it had fewer
    rows->on = [&, r = rows.get()](std::size_t i) {
        if (i >= r->rows) out = std::max(out, i);
        return i != 2;
    };
    f.list.setModel(rows);
    f.ctx.update(0);
    f.list.setCurrent(2);
    f.currents.clear();
    rows->rows = 4;  // two removals, both made before the first signal
    rows->rowsRemoved.emit(2, 1);
    rows->rowsRemoved.emit(4, 1);
    CHECK(f.list.currentIndex() == std::size_t{3});
    CHECK(f.currents.back() == ItemKey{3});
    CHECK(out == 0);
    // A handler ahead of the view changes the rows again.
    wb::StringListModel* m = f.model.get();
    m->setRows({"a", "b", "c", "d", "e"});
    Fixture g(0);
    bool again = true;
    auto model = std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b", "c", "d", "e"});
    model->rowsRemoved.connect([&](std::size_t, std::size_t) {
        if (std::exchange(again, false)) model->remove(3);  // "e"
    });
    model->setEnabled(2, false);
    g.list.setModel(model);
    g.ctx.update(0);
    g.list.setCurrent(1);
    model->remove(1);  // "c" is disabled, "d" stays
    CHECK(model->rowCount() == 3);
    CHECK(g.list.currentIndex() == std::size_t{2});
    CHECK(g.list.itemEnabled(2));
}

TEST_CASE("a model that removes the view or changes its rows while it is asked after a removal") {
    for (const bool view : {false, true}) {
        CAPTURE(view);
        Fixture f(0);
        auto rows = std::make_shared<AskedRows>(9);
        f.list.setModel(rows);
        f.ctx.update(0);
        f.list.setCurrent(4);
        ListView* const list = &f.list;
        bool armed = true;
        rows->on = [&, r = rows.get()](std::size_t i) {
            if (std::exchange(armed, false)) {
                if (view) {
                    list->remove(wb::Transition::Immediate);
                } else {
                    r->rows = 3;
                    r->reset.emit();
                }
            }
            return i != 4;
        };
        rows->rows = 8;
        rows->rowsRemoved.emit(4, 1);
        CHECK_FALSE(armed);
        if (view) {
            CHECK(f.win.root().children().empty());
        } else {
            CHECK(f.list.count() == 3);
            CHECK_FALSE(f.list.current());
        }
    }
}

TEST_CASE("Primary and Shift add a range without its disabled rows to the selection") {
    Fixture f(10);
    f.list.setSelectionMode(SelectionMode::Multi);
    f.model->setEnabled(5, false);
    f.ctx.update(0);
    f.in.click(row(1));
    f.in.click(row(4), kCtrl);
    constexpr Modifiers both{.shift = true, .ctrl = true};
    f.in.click(row(7), both);
    CHECK(f.ranges() == Ranges{{1, 1}, {4, 4}, {6, 7}});
    const int before = f.selections;
    f.in.click(row(7), both);  // nothing new
    CHECK(f.selections == before);
    CHECK(f.ranges() == Ranges{{1, 1}, {4, 4}, {6, 7}});
}

TEST_CASE("a focused handler that removes the view during a press on a disabled row") {
    Fixture f(5);
    f.model->setEnabled(2, false);
    f.ctx.update(0);
    ListView* const list = &f.list;
    list->focused.connect([list] { list->remove(wb::Transition::Immediate); });
    SUBCASE("a mouse") { f.in.click(row(2)); }
    SUBCASE("a finger") {
        f.in.pointer(PointerAction::Down, row(2), 0, {}, 1, PointerType::Touch, 5);
        f.in.pointer(PointerAction::Up, row(2), 0, {}, 1, PointerType::Touch, 5);
    }
    CHECK(f.win.root().children().empty());
    CHECK(f.selections == 0);
    CHECK(f.currents.empty());
}

TEST_CASE("a press on a view inside a disabled row goes to the outer view") {
    Fixture f(3);
    auto inner = stringRows(3);
    inner->setEnabled(1, false);
    f.list.setRowHeight(60);
    f.list.setDelegate({[&](ViewItem& it) -> wb::Widget& {
                            auto& l = it.add<ListView>();
                            l.setRowHeight(20).setModel(inner);
                            return l;
                        },
                        {}});
    f.model->setEnabled(0, false);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.list.itemAt(0));
    auto& nested = dynamic_cast<ListView&>(*f.list.itemAt(0)->children().front());
    REQUIRE(nested.itemAt(1));
    for (const std::size_t i : {0u, 1u}) {  // an enabled and a disabled row of the inner view
        const wb::Rect r = nested.itemRect(i);
        f.in.click({r.x + 20, r.y + 10});
        CHECK(f.list.hasFocus());
        CHECK_FALSE(nested.current());
        CHECK_FALSE(f.list.current());
        f.win.clearFocus();
    }
}

TEST_CASE("a touch hold on a disabled row opens the menu as on empty space") {
    Fixture f(5);
    f.model->setEnabled(2, false);
    f.list.setSelectionMode(SelectionMode::Multi);
    f.list.setSelection([] { ItemSelection s; s.add(0, 1); return s; }());
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Paste", [] {});
    f.list.setContextMenu(&menu);
    f.ctx.update(0);
    f.in.pointer(PointerAction::Down, row(2), 0, {}, 1, PointerType::Touch, 5);
    f.ctx.update(0.6);
    f.ctx.update(0);
    CHECK(menu.isOpen());
    CHECK(f.ranges() == Ranges{{0, 1}});
    CHECK_FALSE(f.list.current());
    f.in.pointer(PointerAction::Up, row(2), 0, {}, 1, PointerType::Touch, 5);
    CHECK(f.ranges() == Ranges{{0, 1}});
}

TEST_CASE("a pen press on a disabled row focuses the view and selects nothing") {
    Fixture f(5);
    f.model->setEnabled(2, false);
    f.ctx.update(0);
    f.in.pointer(PointerAction::Down, row(2), 0, {}, 1, PointerType::Pen, 3);
    f.in.pointer(PointerAction::Up, row(2), 0, {}, 1, PointerType::Pen, 3);
    CHECK(f.list.hasFocus());
    CHECK(f.ranges().empty());
    CHECK_FALSE(f.list.current());
}
