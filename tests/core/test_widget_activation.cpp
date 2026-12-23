// Widget's activation signals (gap 40): activated, doubleClicked and secondaryClicked, on a plain
// widget made interactive and on the widgets that already take input.
#include <doctest/doctest.h>

#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

#include "recording_access_bridge.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::PointerType;

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

bool dragSource(wb::DragData& d, wb::DragOptions&) {
    d.setText(std::string(wb::kTextFormat), "x");
    return true;
}

// A 400 x 300 window with a Canvas filling it and one plain Widget at {100, 50, 80, 40} that
// records every signal it emits.
struct Rig {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::Widget& w;
    int activated = 0;
    std::vector<wb::Vec2> doubles, secondaries;
    bool gone = false;
    Rig()
        : win(ctx.createWindow({.size = {400, 300}})), canvas(win.root().add<wb::Canvas>()),
          w(canvas.add<wb::Widget>()) {
        place(w, {100, 50, 80, 40});
        watch(w);
        ctx.update(0);
    }
    void watch(wb::Widget& x) {
        x.activated.connect([this] { ++activated; });
        x.doubleClicked.connect([this](wb::Vec2 p) { doubles.push_back(p); });
        x.secondaryClicked.connect([this](wb::Vec2 p) { secondaries.push_back(p); });
        x.destroyed.connect([this] { gone = true; });
    }
    void pointer(A a, wb::Vec2 p, PointerType t = PointerType::Mouse, int button = 0, std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, button, id});
        ctx.update(0);
    }
    void click(wb::Vec2 p, int button = 0) {
        pointer(A::Down, p, PointerType::Mouse, button);
        pointer(A::Up, p, PointerType::Mouse, button);
    }
    void key(wb::Key k, bool repeat = false) {
        ctx.queueEvent(win.id(), wb::KeyEvent{k, true, repeat});
        ctx.queueEvent(win.id(), wb::KeyEvent{k, false});
        ctx.update(0);
    }
    void touchDown(wb::Vec2 p) { pointer(A::Down, p, PointerType::Touch, 0, 1); }
    void touchMove(wb::Vec2 p) { pointer(A::Move, p, PointerType::Touch, 0, 1); }
    void touchUp(wb::Vec2 p) { pointer(A::Up, p, PointerType::Touch, 0, 1); }
};

}  // namespace

TEST_CASE("activation: interactive is off by default and setInteractive makes a widget focusable") {
    Rig f;
    CHECK_FALSE(f.w.interactive());
    CHECK_FALSE(f.w.isFocusable());
    CHECK(&f.w.setInteractive(true) == &f.w);
    CHECK(f.w.interactive());
    CHECK(f.w.isFocusable());
    f.w.setInteractive(false);
    CHECK_FALSE(f.w.isFocusable());
}

TEST_CASE("activation: a non-interactive plain widget emits nothing and takes no focus") {
    Rig f;
    f.click({120, 60});
    f.click({120, 60});  // a double click
    f.click({120, 60}, 2);
    f.w.focus();
    CHECK_FALSE(f.w.hasFocus());
    f.key(wb::Key::Enter);
    f.touchDown({120, 60});
    f.ctx.update(0.6);
    f.touchUp({120, 60});
    CHECK(f.activated == 0);
    CHECK(f.doubles.empty());
    CHECK(f.secondaries.empty());
}

TEST_CASE("activation: a click on an interactive widget emits activated once and focuses it") {
    Rig f;
    f.w.setInteractive(true);
    f.click({120, 60});
    CHECK(f.activated == 1);
    CHECK(f.w.hasFocus());
    CHECK(f.doubles.empty());
    CHECK(f.secondaries.empty());
}

TEST_CASE("activation: a press released outside the widget emits nothing") {
    Rig f;
    f.w.setInteractive(true);
    f.pointer(A::Down, {120, 60});
    f.pointer(A::Up, {300, 200});
    f.pointer(A::Down, {120, 60}, PointerType::Mouse, 2);
    f.pointer(A::Up, {300, 200}, PointerType::Mouse, 2);
    CHECK(f.activated == 0);
    CHECK(f.secondaries.empty());
}

TEST_CASE("activation: a double click emits doubleClicked once with the local position") {
    Rig f;
    f.w.setInteractive(true);
    f.click({120, 60});
    CHECK(f.doubles.empty());
    f.pointer(A::Down, {121, 62});
    REQUIRE(f.doubles.size() == 1);
    CHECK(f.doubles[0] == wb::Vec2{21, 12});  // relative to the bounds' top-left
    f.pointer(A::Up, {121, 62});
    CHECK(f.doubles.size() == 1);
    CHECK(f.activated == 2);  // each click of the pair completes
    f.click({121, 62});        // the third click is no double click
    CHECK(f.doubles.size() == 1);
}

TEST_CASE("activation: a right click emits secondaryClicked with the local position") {
    Rig f;
    f.w.setInteractive(true);
    f.pointer(A::Down, {150, 80}, PointerType::Mouse, 2);
    CHECK(f.secondaries.empty());  // at the release, not the press
    f.pointer(A::Up, {150, 80}, PointerType::Mouse, 2);
    REQUIRE(f.secondaries.size() == 1);
    CHECK(f.secondaries[0] == wb::Vec2{50, 30});
    CHECK(f.activated == 0);
}

TEST_CASE("activation: a right release while the left button is still held emits secondaryClicked at once") {
    Rig f;
    f.w.setInteractive(true);
    f.pointer(A::Down, {120, 60});
    f.pointer(A::Down, {140, 70}, PointerType::Mouse, 2);  // joins the left button's capture
    f.pointer(A::Up, {140, 70}, PointerType::Mouse, 2);
    REQUIRE(f.secondaries.size() == 1);  // while the capture continues
    CHECK(f.secondaries[0] == wb::Vec2{40, 20});
    CHECK(f.activated == 0);
    f.pointer(A::Up, {140, 70});
    CHECK(f.activated == 1);
    CHECK(f.secondaries.size() == 1);
}

TEST_CASE("activation: a right click on a widget with a context menu opens the menu, no secondaryClicked") {
    Rig f;
    f.w.setInteractive(true);
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Cut", [] {});
    f.w.setContextMenu(&menu);
    f.ctx.update(0);
    f.click({120, 60}, 2);
    CHECK(menu.isOpen());
    CHECK(f.secondaries.empty());
}

TEST_CASE("activation: Enter and Space on the focused interactive widget emit activated") {
    Rig f;
    f.w.setInteractive(true);
    f.w.focus();
    REQUIRE(f.w.hasFocus());
    f.key(wb::Key::Enter);
    CHECK(f.activated == 1);
    f.key(wb::Key::Space);
    CHECK(f.activated == 2);
    f.key(wb::Key::Space, true);  // a held key's repeat activates no more
    CHECK(f.activated == 2);
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::A, true});
    f.ctx.update(0);
    CHECK(f.activated == 3);
}

TEST_CASE("activation: setInteractive(false) blurs the focused widget") {
    Rig f;
    f.w.setInteractive(true);
    f.w.focus();
    REQUIRE(f.w.hasFocus());
    f.w.setInteractive(false);
    CHECK_FALSE(f.w.hasFocus());
    f.key(wb::Key::Enter);
    CHECK(f.activated == 0);
}

TEST_CASE("activation: a touch long press emits secondaryClicked while held, and no click follows") {
    Rig f;
    f.w.setInteractive(true);
    f.touchDown({130, 70});
    f.ctx.update(0.4);
    CHECK(f.secondaries.empty());
    f.ctx.update(0.2);  // past kLongPressSeconds
    REQUIRE(f.secondaries.size() == 1);
    CHECK(f.secondaries[0] == wb::Vec2{30, 20});
    f.ctx.update(1);
    CHECK(f.secondaries.size() == 1);  // once
    f.touchUp({130, 70});
    CHECK(f.activated == 0);
    CHECK(f.secondaries.size() == 1);
    // A short tap afterwards still clicks.
    f.touchDown({130, 70});
    f.touchUp({130, 70});
    CHECK(f.activated == 1);
}

TEST_CASE("activation: a touch moved past the slop before the deadline is no long press") {
    Rig f;
    f.w.setInteractive(true);
    f.touchDown({110, 60});
    f.touchMove({150, 60});
    f.ctx.update(0.6);
    f.touchUp({150, 60});
    CHECK(f.secondaries.empty());
}

TEST_CASE("activation: on a drag source the touch long press drags instead") {
    Rig f;
    f.w.setInteractive(true);
    f.w.setDragSource(dragSource);
    f.ctx.update(0);
    f.touchDown({120, 60});
    f.ctx.update(0.6);
    CHECK(f.secondaries.empty());
    f.touchMove({140, 60});
    CHECK(f.ctx.dragActive());
    f.ctx.cancelDrag();
    f.touchUp({140, 60});
    CHECK(f.secondaries.empty());
}

TEST_CASE("activation: a touch long press on an interactive widget with a context menu opens the menu") {
    Rig f;
    f.w.setInteractive(true);
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Cut", [] {});
    f.w.setContextMenu(&menu);
    f.ctx.update(0);
    f.touchDown({120, 60});
    f.ctx.update(0.6);
    CHECK(menu.isOpen());
    CHECK(f.secondaries.empty());
    f.touchUp({120, 60});
}

TEST_CASE("activation: a context menu that would not open leaves the touch long press to secondaryClicked") {
    Rig f;
    f.w.setInteractive(true);
    wb::Menu loose;  // in no window's overlay: showsContextMenu rejects it
    loose.addAction("Cut", [] {});
    f.w.setContextMenu(&loose);
    f.ctx.update(0);
    f.touchDown({120, 60});
    f.ctx.update(0.6);
    CHECK_FALSE(loose.isOpen());
    REQUIRE(f.secondaries.size() == 1);
    f.touchUp({120, 60});
    CHECK(f.activated == 0);
    f.w.setContextMenu(nullptr);
}

TEST_CASE("activation: a Button emits clicked then activated, by click and by key") {
    Rig f;
    auto& b = f.canvas.add<wb::Button>("Go");
    place(b, {10, 200, 80, 30});
    std::vector<std::string> order;
    b.clicked.connect([&] { order.push_back("clicked"); });
    b.activated.connect([&] { order.push_back("activated"); });
    f.ctx.update(0);
    CHECK_FALSE(b.interactive());  // takes input without setInteractive
    f.click({30, 210});
    CHECK(order == std::vector<std::string>{"clicked", "activated"});
    order.clear();
    REQUIRE(b.hasFocus());
    f.key(wb::Key::Enter);
    CHECK(order == std::vector<std::string>{"clicked", "activated"});
}

TEST_CASE("activation: a Button emits doubleClicked and secondaryClicked without setInteractive") {
    Rig f;
    auto& b = f.canvas.add<wb::Button>("Go");
    place(b, {10, 200, 80, 30});
    f.watch(b);
    f.ctx.update(0);
    f.click({30, 210});
    f.click({30, 210});
    CHECK(f.doubles.size() == 1);
    f.pointer(A::Down, {40, 215}, PointerType::Mouse, 2);
    f.pointer(A::Up, {40, 215}, PointerType::Mouse, 2);
    REQUIRE(f.secondaries.size() == 1);
    CHECK(f.secondaries[0] == wb::Vec2{30, 15});
}

// Review Focus 1: a slot that destroys the widget that emitted.
TEST_CASE("activation: each slot may destroy its widget") {
    Rig f;
    f.w.setInteractive(true);
    auto removeOnce = [&f] {
        if (!f.gone) f.w.remove(wb::Transition::Immediate);
    };
    SUBCASE("activated by a click") {
        f.w.activated.connect(removeOnce);
        f.click({120, 60});
        CHECK(f.gone);
        CHECK(f.activated == 1);
    }
    SUBCASE("activated by Enter") {
        f.w.activated.connect(removeOnce);
        f.w.focus();
        f.key(wb::Key::Enter);
        CHECK(f.gone);
        f.key(wb::Key::Enter);  // nothing is focused now
        CHECK(f.activated == 1);
    }
    SUBCASE("doubleClicked") {
        f.w.doubleClicked.connect([removeOnce](wb::Vec2) { removeOnce(); });
        f.click({120, 60});
        f.click({120, 60});
        CHECK(f.gone);
        CHECK(f.doubles.size() == 1);
        CHECK(f.activated == 1);  // the second click's Up has no widget to complete on
    }
    SUBCASE("secondaryClicked by a right click") {
        f.w.secondaryClicked.connect([removeOnce](wb::Vec2) { removeOnce(); });
        f.click({120, 60}, 2);
        CHECK(f.gone);
        CHECK(f.secondaries.size() == 1);
    }
    SUBCASE("secondaryClicked by a touch long press") {
        f.w.secondaryClicked.connect([removeOnce](wb::Vec2) { removeOnce(); });
        f.touchDown({120, 60});
        f.ctx.update(0.6);
        CHECK(f.gone);
        f.touchUp({120, 60});
        CHECK(f.secondaries.size() == 1);
        CHECK(f.activated == 0);
    }
    f.ctx.update(0);
}

TEST_CASE("activation: a Button whose clicked slot removes it emits no activated") {
    Rig f;
    auto& b = f.canvas.add<wb::Button>("Go");
    place(b, {10, 200, 80, 30});
    bool gone = false;
    int activated = 0;
    b.destroyed.connect([&] { gone = true; });
    b.clicked.connect([&] { b.remove(wb::Transition::Immediate); });
    b.activated.connect([&] { ++activated; });
    f.ctx.update(0);
    f.click({30, 210});
    f.ctx.update(0);
    CHECK(gone);
    CHECK(activated == 0);
}

TEST_CASE("activation: the accessibility Activate action emits activated") {
    Rig f;
    f.w.setInteractive(true);
    wb::test::RecordingAccessBridge bridge;
    f.ctx.setAccessibilityBridge(&bridge);
    f.ctx.setScreenReaderActive(true);
    f.ctx.update(0);
    f.ctx.update(0);
    REQUIRE(f.ctx.requestAccessibilityAction({f.w.serial(), 0}, wb::AccessAction::Activate));
    f.ctx.update(0);
    CHECK(f.activated == 1);
    f.ctx.setAccessibilityBridge(nullptr);
}

TEST_CASE("activation: gamepad A on a player's focus emits activated") {
    Rig f;
    auto& scope = f.canvas.add<wb::Panel>();
    place(scope, {200, 150, 150, 100});
    scope.setPlayerScope(0);
    auto& x = scope.add<wb::Widget>();
    x.setInteractive(true);
    int activated = 0;
    x.activated.connect([&] { ++activated; });
    f.ctx.queueGamepadDevice({1, true, wb::GamepadType::Xbox, "Pad"});
    f.ctx.update(0);
    f.ctx.setGamepadPlayer(1, 0);
    f.win.setPlayerFocus(0, &x);
    REQUIRE(f.win.playerFocus(0) == &x);
    CHECK_FALSE(x.hasFocus());  // a player's focus, not the window's
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::A, true, 1});
    f.ctx.update(0);
    CHECK(activated == 1);
    CHECK(f.activated == 0);
}

// setActivateOnClick(false): a click only focuses; keys, the pad and accessibility activate.

TEST_CASE("activation: activateOnClick is true by default and chains") {
    Rig f;
    CHECK(f.w.activateOnClick());
    CHECK(&f.w.setActivateOnClick(false) == &f.w);
    CHECK_FALSE(f.w.activateOnClick());
    auto& b = f.canvas.add<wb::Button>("b");
    static_assert(std::is_same_v<decltype(b.setActivateOnClick(false)), wb::Widget&>);
    f.w.setActivateOnClick(true);
    CHECK(f.w.activateOnClick());
}

TEST_CASE("activation: with activateOnClick off a click focuses but does not activate") {
    Rig f;
    f.w.setInteractive(true).setActivateOnClick(false);
    f.click({140, 70});
    CHECK(f.w.hasFocus());
    CHECK(f.activated == 0);
    // Turned back on, the next click activates again.
    f.w.setActivateOnClick(true);
    f.click({140, 70});
    CHECK(f.activated == 1);
}

TEST_CASE("activation: with activateOnClick off a touch tap does not activate either") {
    Rig f;
    f.w.setInteractive(true).setActivateOnClick(false);
    f.touchDown({140, 70});
    f.touchUp({140, 70});
    CHECK(f.activated == 0);
}

TEST_CASE("activation: with activateOnClick off a Button's click emits neither clicked nor activated") {
    Rig f;
    auto& b = f.canvas.add<wb::Button>("b");
    place(b, {20, 200, 100, 30});
    int clicked = 0, activated = 0;
    b.onClick([&] { ++clicked; });
    b.activated.connect([&] { ++activated; });
    b.setActivateOnClick(false);
    f.ctx.update(0);
    f.click({60, 215});
    CHECK(b.hasFocus());
    CHECK(clicked == 0);
    CHECK(activated == 0);
    // Enter still activates: activate() (clicked) then activated.
    f.key(wb::Key::Enter);
    CHECK(clicked == 1);
    CHECK(activated == 1);
}

TEST_CASE("activation: with activateOnClick off Enter, Space, gamepad A and accessibility still activate") {
    Rig f;
    f.w.setInteractive(true).setActivateOnClick(false);
    f.click({140, 70});
    REQUIRE(f.w.hasFocus());
    REQUIRE(f.activated == 0);
    f.key(wb::Key::Enter);
    CHECK(f.activated == 1);
    f.key(wb::Key::Space);
    CHECK(f.activated == 2);
    SUBCASE("gamepad A on the window focus") {
        f.ctx.queueGamepadDevice({1, true, wb::GamepadType::Xbox, "Pad"});
        f.ctx.update(0);
        f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::A, true, 1});
        f.ctx.update(0);
        CHECK(f.activated == 3);
    }
    SUBCASE("the accessibility Activate action") {
        wb::test::RecordingAccessBridge bridge;
        f.ctx.setAccessibilityBridge(&bridge);
        f.ctx.setScreenReaderActive(true);
        f.ctx.update(0);
        f.ctx.update(0);
        REQUIRE(f.ctx.requestAccessibilityAction({f.w.serial(), 0}, wb::AccessAction::Activate));
        f.ctx.update(0);
        CHECK(f.activated == 3);
        f.ctx.setAccessibilityBridge(nullptr);
    }
}

TEST_CASE("activation: with activateOnClick off gamepad A on a player's focus still activates") {
    Rig f;
    auto& scope = f.canvas.add<wb::Panel>();
    place(scope, {200, 150, 150, 100});
    scope.setPlayerScope(0);
    auto& x = scope.add<wb::Widget>();
    x.setInteractive(true).setActivateOnClick(false);
    int activated = 0;
    x.activated.connect([&] { ++activated; });
    f.ctx.queueGamepadDevice({1, true, wb::GamepadType::Xbox, "Pad"});
    f.ctx.update(0);
    f.ctx.setGamepadPlayer(1, 0);
    f.win.setPlayerFocus(0, &x);
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::A, true, 1});
    f.ctx.update(0);
    CHECK(activated == 1);
}

TEST_CASE("activation: with activateOnClick off double and secondary clicks are unchanged") {
    Rig f;
    f.w.setInteractive(true).setActivateOnClick(false);
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Down, PointerType::Mouse, {110, 60}, 0, 0, 1});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Up, PointerType::Mouse, {110, 60}, 0, 0, 1});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Down, PointerType::Mouse, {110, 60}, 0, 0, 2});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{A::Up, PointerType::Mouse, {110, 60}, 0, 0, 2});
    f.ctx.update(0);
    CHECK(f.doubles.size() == 1);
    CHECK(f.activated == 0);
    f.click({120, 60}, 2);
    CHECK(f.secondaries.size() == 1);
    CHECK(f.activated == 0);
}
