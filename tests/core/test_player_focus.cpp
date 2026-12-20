// Per-player focus: Widget::setPlayerScope, Window::playerFocus and setPlayerFocus, and the
// routing of a player's pad inside its scope.
#include <doctest/doctest.h>

#include <vector>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using B = wb::GamepadButton;

// A focusable widget that counts activations and records the pad buttons it sees.
struct Cell : wb::Widget {
    int activations = 0;
    std::vector<wb::GamepadEvent> buttons;
    int axes = 0;
    bool consume = false;
    Cell() { layout().preferred = wb::Size{60, 30}; }
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* g = std::get_if<wb::GamepadEvent>(&e)) {
            buttons.push_back(*g);
            return consume;
        }
        if (std::holds_alternative<wb::GamepadAxisEvent>(e)) {
            ++axes;
            return consume;
        }
        return false;
    }

protected:
    void activate() override { ++activations; }
};

// A container that records the pad buttons that bubble to it.
template <class Base>
struct Recorder : Base {
    std::vector<wb::GamepadEvent> buttons;
    bool consumeB = false;
    bool handleEvent(const wb::Event& e) override {
        if (auto* g = std::get_if<wb::GamepadEvent>(&e)) {
            buttons.push_back(*g);
            return consumeB && g->button == B::B;
        }
        return false;
    }
};

// Two scopes side by side, players 0 and 1, two cells each; pad 1 is player 0, pad 2 player 1,
// pad 3 has no player.
struct Couch {
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{400, 200}});
    Recorder<wb::Row>& row = w.root().add<Recorder<wb::Row>>();
    Recorder<wb::Column>& s0 = row.add<Recorder<wb::Column>>();
    Recorder<wb::Column>& s1 = row.add<Recorder<wb::Column>>();
    Cell& a0 = s0.add<Cell>();
    Cell& a1 = s0.add<Cell>();
    Cell& b0 = s1.add<Cell>();
    Cell& b1 = s1.add<Cell>();

    Couch() {
        s0.layout().stretch = 1;
        s1.layout().stretch = 1;
        row.layout().stretch = 1;
        s0.setPlayerScope(0);
        s1.setPlayerScope(1);
        for (int id : {1, 2, 3}) ctx.queueGamepadDevice({id, true, wb::GamepadType::Xbox, "Pad"});
        ctx.update(0);
        ctx.setGamepadPlayer(1, 0);
        ctx.setGamepadPlayer(2, 1);
    }
    void pad(int id, B b, bool down = true) {
        ctx.queueEvent(w.id(), wb::GamepadEvent{b, down, id});
        ctx.update(0);
    }
    void press(int id, B b) {
        pad(id, b, true);
        pad(id, b, false);
    }
};

bool shownFocused(const wb::Widget& x) { return x.state().has(wb::WidgetState::Focused); }

}  // namespace

TEST_CASE("each player's pad moves and activates only inside its own scope") {
    Couch c;
    CHECK(c.s0.playerScope() == 0);
    CHECK(!c.row.playerScope());
    // The first nav input focuses the scope's first Tab stop.
    c.press(1, B::DPadDown);
    CHECK(c.w.playerFocus(0) == &c.a0);
    c.press(1, B::DPadDown);
    CHECK(c.w.playerFocus(0) == &c.a1);
    // Right would leave the scope: nothing there for player 0.
    c.press(1, B::DPadRight);
    CHECK(c.w.playerFocus(0) == &c.a1);
    c.press(2, B::DPadUp);
    CHECK(c.w.playerFocus(1) == &c.b0);
    c.press(2, B::DPadLeft);
    CHECK(c.w.playerFocus(1) == &c.b0);
    // Both show the Focused state; the window focus is untouched.
    CHECK(shownFocused(c.a1));
    CHECK(shownFocused(c.b0));
    CHECK(!shownFocused(c.a0));
    CHECK(c.w.focusedWidget() == nullptr);
    CHECK(!c.a1.hasFocus());
    CHECK(c.w.focusVisible());
    // A activates that player's widget.
    c.press(1, B::A);
    CHECK(c.a1.activations == 1);
    CHECK(c.b0.activations == 0);
    c.press(2, B::A);
    CHECK(c.b0.activations == 1);
    CHECK(c.a1.activations == 1);
}

TEST_CASE("a player's buttons bubble from its focused widget to the scope, then stop") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    c.a0.buttons.clear();
    c.s0.buttons.clear();
    c.row.buttons.clear();
    c.press(1, B::B);
    REQUIRE(c.a0.buttons.size() == 2);
    CHECK(c.a0.buttons[0].button == B::B);
    CHECK(c.a0.buttons[0].down);
    CHECK(!c.a0.buttons[1].down);
    CHECK(c.s0.buttons.size() == 2);
    CHECK(c.row.buttons.empty());  // never past the scope
    CHECK(c.s1.buttons.empty());
    // The other player's scope and focus see none of it.
    CHECK(c.b0.buttons.empty());
}

TEST_CASE("with no player focus a player's buttons go to its scope") {
    Couch c;
    c.press(2, B::B);
    CHECK(c.s1.buttons.size() == 2);
    CHECK(c.row.buttons.empty());
    CHECK(!c.w.playerFocus(1));
}

TEST_CASE("a player's unused button goes to the bindings from its focus chain") {
    Couch c;
    int windowHits = 0, scopeHits = 0, otherScopeHits = 0;
    auto wb1 = c.ctx.commands().bindButton(B::X, wb::ShortcutScope::of(c.w), [&] {
        ++windowHits;
        return true;
    });
    auto wb2 = c.ctx.commands().bindButton(B::Y, wb::ShortcutScope::of(c.s0), [&] {
        ++scopeHits;
        return true;
    });
    auto wb3 = c.ctx.commands().bindButton(B::Y, wb::ShortcutScope::of(c.s1), [&] {
        ++otherScopeHits;
        return true;
    });
    c.press(1, B::DPadDown);
    c.press(1, B::X);
    CHECK(windowHits == 1);
    c.press(1, B::Y);
    CHECK(scopeHits == 1);
    CHECK(otherScopeHits == 0);
    c.press(2, B::Y);  // player 1 has no focus: its chain starts at its scope
    CHECK(otherScopeHits == 1);
    CHECK(scopeHits == 1);
    // A consumed button reaches no binding.
    c.a0.consume = true;
    c.press(1, B::X);
    CHECK(windowHits == 1);
}

TEST_CASE("A on a player with no focus focuses the first Tab stop, without activating") {
    Couch c;
    c.press(1, B::A);
    CHECK(c.w.playerFocus(0) == &c.a0);
    CHECK(c.a0.activations == 0);
}

TEST_CASE("a player's axis events go to its focused widget, bubbling to the scope") {
    Couch c;
    c.press(1, B::DPadDown);
    c.ctx.queueEvent(c.w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightX, 0.7f, 1});
    c.ctx.update(0);
    CHECK(c.a0.axes == 1);
    CHECK(c.b0.axes == 0);
}

TEST_CASE("the left stick navigates a player's focus inside its scope") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    c.ctx.queueEvent(c.w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftY, 0.9f, 1});
    c.ctx.update(0);
    c.ctx.queueEvent(c.w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftY, 0.f, 1});
    c.ctx.update(0);
    CHECK(c.w.playerFocus(0) == &c.a1);
    CHECK(c.w.focusedWidget() == nullptr);
}

TEST_CASE("Tab and a click use the window focus and leave a player's focus alone") {
    Couch c;
    c.press(1, B::DPadDown);
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a1);
    c.ctx.queueEvent(c.w.id(), wb::KeyEvent{wb::Key::Tab, true});
    c.ctx.update(0);
    CHECK(c.w.focusedWidget() == &c.a0);  // the window focus enters the scope as today
    CHECK(c.w.playerFocus(0) == &c.a1);
    CHECK(shownFocused(c.a0));
    CHECK(shownFocused(c.a1));
    // Focused both ways: the state stays until both go.
    c.ctx.queueEvent(c.w.id(), wb::KeyEvent{wb::Key::Tab, true});
    c.ctx.update(0);
    REQUIRE(c.w.focusedWidget() == &c.a1);
    CHECK(c.a1.hasFocus());
    c.ctx.queueEvent(c.w.id(), wb::KeyEvent{wb::Key::Tab, true});
    c.ctx.update(0);
    CHECK(c.w.focusedWidget() == &c.b0);
    CHECK(shownFocused(c.a1));  // still player 0's
    CHECK(!c.a1.hasFocus());
    c.w.setPlayerFocus(0, nullptr);
    CHECK(!shownFocused(c.a1));
    // A click focuses the window focus only.
    c.press(2, B::DPadDown);
    REQUIRE(c.w.playerFocus(1) == &c.b0);
    const wb::Rect r = c.b1.mapRectToWindow(c.b1.bounds());
    c.ctx.queueEvent(c.w.id(), wb::PointerEvent{wb::PointerAction::Down, wb::PointerType::Mouse, r.center()});
    c.ctx.queueEvent(c.w.id(), wb::PointerEvent{wb::PointerAction::Up, wb::PointerType::Mouse, r.center()});
    c.ctx.update(0);
    CHECK(c.w.playerFocus(1) == &c.b0);
    // The keyboard routes to the window focus.
    CHECK(c.w.focusedWidget() != &c.b0);
}

TEST_CASE("pads without a player, or whose player has no scope, route as today") {
    Couch c;
    c.ctx.queueGamepadDevice({4, true, wb::GamepadType::Xbox, "Pad"});
    c.ctx.update(0);
    c.ctx.setGamepadPlayer(4, 5);  // no scope for player 5
    c.a0.focus();
    c.press(3, B::DPadDown);
    CHECK(c.w.focusedWidget() == &c.a1);
    c.press(4, B::DPadRight);
    CHECK(c.w.focusedWidget() == &c.b1);
    c.press(3, B::A);
    CHECK(c.b1.activations == 1);
    CHECK(!c.w.playerFocus(0));
    CHECK(!c.w.playerFocus(5));
    // The row (outside any scope) hears them, as today.
    c.row.buttons.clear();
    c.press(3, B::B);
    CHECK(c.row.buttons.size() == 2);
}

TEST_CASE("a hidden or disabled scope routes its player's pad as today") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    c.s0.setVisible(false);
    c.ctx.update(0);
    CHECK(!c.w.playerFocus(0));
    CHECK(!shownFocused(c.a0));
    c.b0.focus();
    c.press(1, B::DPadDown);
    CHECK(c.w.focusedWidget() == &c.b1);
}

TEST_CASE("removing the player-focused widget or the scope clears that player's focus") {
    Couch c;
    c.press(1, B::DPadDown);
    c.press(2, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    REQUIRE(c.w.playerFocus(1) == &c.b0);
    c.a0.remove(wb::Transition::Immediate);
    c.ctx.update(0);
    CHECK(!c.w.playerFocus(0));
    CHECK(c.w.playerFocus(1) == &c.b0);
    // The next nav input starts again at the first Tab stop.
    c.press(1, B::DPadDown);
    CHECK(c.w.playerFocus(0) == &c.a1);
    c.s1.remove(wb::Transition::Immediate);
    c.ctx.update(0);
    CHECK(!c.w.playerFocus(1));
    CHECK(c.w.playerFocus(0) == &c.a1);
}

TEST_CASE("disabling, hiding or making unfocusable the player-focused widget clears it") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    c.a0.setEnabled(false);
    CHECK(!c.w.playerFocus(0));
    CHECK(!shownFocused(c.a0));
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a1);
    c.a1.setVisible(false);
    CHECK(!c.w.playerFocus(0));
    c.press(2, B::DPadDown);
    REQUIRE(c.w.playerFocus(1) == &c.b0);
    c.b0.setFocusable(false);
    CHECK(!c.w.playerFocus(1));
    CHECK(!shownFocused(c.b0));
}

TEST_CASE("clearing or changing a scope's player clears that player's focus") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    c.s0.setPlayerScope(3);
    CHECK(!c.w.playerFocus(0));
    CHECK(!shownFocused(c.a0));
    c.s0.setPlayerScope(std::nullopt);
    CHECK(!c.s0.playerScope());
}

TEST_CASE("moving the player-focused widget out of its scope clears that player's focus") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    c.a0.moveTo(c.row);
    CHECK(!c.w.playerFocus(0));
    CHECK(!shownFocused(c.a0));
}

TEST_CASE("moving the player-focused widget to another window clears that player's focus") {
    Couch c;
    auto& other = c.ctx.createWindow({.size{100, 100}});
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    c.a0.moveTo(other.root());
    CHECK(!c.w.playerFocus(0));
    CHECK(!shownFocused(c.a0));
}

TEST_CASE("a modal clears the player focus outside its region") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    auto& dlg = c.w.overlay().add<wb::Column>();
    dlg.add<Cell>();
    c.ctx.update(0);
    c.w.pushModal(dlg);
    CHECK(!c.w.playerFocus(0));
    CHECK(!shownFocused(c.a0));
}

TEST_CASE("reassigning a player to another pad moves control of its scope") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    c.ctx.setGamepadPlayer(3, 0);  // pad 1 now has none
    c.press(3, B::DPadDown);
    CHECK(c.w.playerFocus(0) == &c.a1);
    c.b0.focus();
    c.press(1, B::DPadDown);  // as today: the window focus
    CHECK(c.w.focusedWidget() == &c.b1);
    CHECK(c.w.playerFocus(0) == &c.a1);
}

TEST_CASE("with two scopes for one player the first in tree order wins") {
    Couch c;
    c.s1.setPlayerScope(0);
    c.press(1, B::DPadDown);
    CHECK(c.w.playerFocus(0) == &c.a0);
    c.w.setPlayerFocus(0, &c.b0);  // in the second scope: ignored
    CHECK(c.w.playerFocus(0) == &c.a0);
    // The first one going makes the second the scope.
    c.s0.setVisible(false);
    c.ctx.update(0);
    c.press(1, B::DPadDown);
    CHECK(c.w.playerFocus(0) == &c.b0);
}

TEST_CASE("setPlayerFocus takes only a focusable widget inside the player's scope") {
    Couch c;
    c.w.setPlayerFocus(0, &c.a1);
    CHECK(c.w.playerFocus(0) == &c.a1);
    CHECK(shownFocused(c.a1));
    c.w.setPlayerFocus(0, &c.b1);  // another player's scope
    CHECK(c.w.playerFocus(0) == &c.a1);
    c.w.setPlayerFocus(0, &c.s0);  // the scope itself
    CHECK(c.w.playerFocus(0) == &c.a1);
    c.w.setPlayerFocus(7, &c.a0);  // no scope for player 7
    CHECK(!c.w.playerFocus(7));
    auto& label = c.s0.add<wb::Label>("not focusable");
    c.ctx.update(0);
    c.w.setPlayerFocus(0, &label);
    CHECK(c.w.playerFocus(0) == &c.a1);
    c.w.setPlayerFocus(0, nullptr);
    CHECK(!c.w.playerFocus(0));
    CHECK(!shownFocused(c.a1));
}

TEST_CASE("the accessibility focus stays the window focus") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    wb::AccessInfo info;
    c.a0.describeAccessibilityInto(info);
    CHECK(!info.states.focused);
    c.a1.focus();
    wb::AccessInfo info2;
    c.a1.describeAccessibilityInto(info2);
    CHECK(info2.states.focused);
}

TEST_CASE("destroying the window with player focus set is clean") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{200, 200}});
    auto& s = w.root().add<wb::Column>();
    s.setPlayerScope(0);
    auto& cell = s.add<Cell>();
    ctx.queueGamepadDevice({1, true, wb::GamepadType::Xbox, "Pad"});
    ctx.update(0);
    ctx.setGamepadPlayer(1, 0);
    w.setPlayerFocus(0, &cell);
    REQUIRE(w.playerFocus(0) == &cell);
    ctx.destroyWindow(w);
    ctx.queueEvent(wb::WindowId{}, wb::GamepadEvent{B::DPadDown, true, 1});
    ctx.update(0);
}
