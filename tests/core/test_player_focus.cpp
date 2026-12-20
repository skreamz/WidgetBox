// Per-player focus: Widget::setPlayerScope, Window::playerFocus and setPlayerFocus, and the
// routing of a player's pad inside its scope.
#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/grid_view.hpp"
#include "widgetbox/item_model.hpp"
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

namespace {

struct Cells : wb::ListModel {
    std::size_t rowCount() const override { return 4; }
    std::string text(std::size_t row, std::size_t) const override { return "P" + std::to_string(row); }
};

// Character select: two scopes, each a 2 x 2 GridView of portraits above a Ready button.
struct Select {
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{600, 300}});
    wb::Row& row = w.root().add<wb::Row>();
    wb::Column& s0 = row.add<wb::Column>();
    wb::Column& s1 = row.add<wb::Column>();
    wb::GridView& g0 = s0.add<wb::GridView>();
    wb::Button& ready0 = s0.add<wb::Button>("Ready");
    wb::GridView& g1 = s1.add<wb::GridView>();
    wb::Button& ready1 = s1.add<wb::Button>("Ready");
    std::vector<wb::ItemKey> act0, act1;
    wb::ScopedConnection c0 = g0.activated.connect([this](wb::ItemKey k) { act0.push_back(k); });
    wb::ScopedConnection c1 = g1.activated.connect([this](wb::ItemKey k) { act1.push_back(k); });

    Select() {
        row.layout().stretch = 1;
        for (wb::Column* s : {&s0, &s1}) s->layout().stretch = 1;
        for (wb::GridView* g : {&g0, &g1}) {
            g->setModel(std::make_shared<Cells>());
            g->setCellSize({100, 50});
            g->layout().preferred = wb::Size{240, 140};
        }
        s0.setPlayerScope(0);
        s1.setPlayerScope(1);
        for (int id : {1, 2}) ctx.queueGamepadDevice({id, true, wb::GamepadType::Xbox, "Pad"});
        ctx.update(0);
        ctx.setGamepadPlayer(1, 0);
        ctx.setGamepadPlayer(2, 1);
    }
    void press(int id, B b) {
        ctx.queueEvent(w.id(), wb::GamepadEvent{b, true, id});
        ctx.queueEvent(w.id(), wb::GamepadEvent{b, false, id});
        ctx.update(0);
    }
};

}  // namespace

TEST_CASE("each player's D-pad moves the current item of the grid in its own scope") {
    Select s;
    s.press(1, B::DPadDown);  // the first Tab stop: grid 0
    REQUIRE(s.w.playerFocus(0) == &s.g0);
    s.press(2, B::DPadDown);
    REQUIRE(s.w.playerFocus(1) == &s.g1);
    CHECK(s.g0.hasAnyFocus());
    CHECK(!s.g0.hasFocus());
    s.press(1, B::DPadRight);
    s.press(1, B::DPadRight);  // the grid's first move picks cell 0, then 1
    CHECK(s.g0.currentIndex() == 1);
    CHECK(s.w.playerFocus(0) == &s.g0);
    s.press(2, B::DPadDown);
    s.press(2, B::DPadDown);
    CHECK(s.g1.currentIndex() == 2);
    CHECK(s.g0.currentIndex() == 1);  // independent
    s.press(1, B::DPadDown);
    CHECK(s.g0.currentIndex() == 3);
    CHECK(s.g1.currentIndex() == 2);
    // A activates the current item, for that player's grid only.
    s.press(1, B::A);
    CHECK(s.act0 == std::vector<wb::ItemKey>{*s.g0.current()});
    CHECK(s.act1.empty());
    s.press(2, B::A);
    CHECK(s.act1 == std::vector<wb::ItemKey>{*s.g1.current()});
    CHECK(s.w.focusedWidget() == nullptr);
}

TEST_CASE("at a grid's edge a player's D-pad does what the window focus's does") {
    // The window focus first, on grid 0 of one setup, driven by a pad with no player.
    Select win;
    win.g0.focus();
    for (B b : {B::DPadDown, B::DPadDown, B::DPadDown, B::DPadRight, B::DPadRight}) win.press(3, b);
    const wb::Widget* windowLands = win.w.focusedWidget();
    const auto windowCurrent = win.g0.currentIndex();
    // Today a GridView keeps the D-pad at its edges (GridView: "at the first or last row they
    // stay"), so focus stays on it.
    CHECK(windowLands == &win.g0);
    CHECK(windowCurrent == 3);
    // The same moves by player 0 in another.
    Select s;
    s.w.setPlayerFocus(0, &s.g0);
    REQUIRE(s.w.playerFocus(0) == &s.g0);
    for (B b : {B::DPadDown, B::DPadDown, B::DPadDown, B::DPadRight, B::DPadRight}) s.press(1, b);
    CHECK(s.g0.currentIndex() == windowCurrent);
    CHECK((s.w.playerFocus(0) == &s.g0) == (windowLands == &win.g0));
    CHECK((s.w.playerFocus(0) == &s.ready0) == (windowLands == &win.ready0));
}

TEST_CASE("a scope added, shown, hidden or removed at runtime is seen by the next event") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{400, 200}});
    auto& row = w.root().add<wb::Row>();
    auto& outside = row.add<Cell>();
    ctx.queueGamepadDevice({1, true, wb::GamepadType::Xbox, "Pad"});
    ctx.update(0);
    ctx.setGamepadPlayer(1, 0);
    auto pad = [&](B b) {
        ctx.queueEvent(w.id(), wb::GamepadEvent{b, true, 1});
        ctx.queueEvent(w.id(), wb::GamepadEvent{b, false, 1});
        ctx.update(0);
    };
    outside.focus();
    pad(B::A);  // no scope yet: the window focus
    CHECK(outside.activations == 1);
    // A scope added at runtime.
    auto& scope = row.add<wb::Column>();
    auto& inner = scope.add<Cell>();
    scope.setPlayerScope(0);
    pad(B::A);  // the first A focuses the scope's first Tab stop
    CHECK(w.playerFocus(0) == &inner);
    CHECK(outside.activations == 1);
    pad(B::A);
    CHECK(inner.activations == 1);
    // Hidden: as today again; shown: back to the scope.
    scope.setVisible(false);
    pad(B::A);
    CHECK(outside.activations == 2);
    scope.setVisible(true);
    pad(B::A);
    CHECK(w.playerFocus(0) == &inner);
    CHECK(outside.activations == 2);
    // A subtree holding a scope moved in from another window.
    auto& other = ctx.createWindow({.size{100, 100}});
    auto& box = other.root().add<wb::Column>();
    auto& scope2 = box.add<wb::Column>();
    auto& inner2 = scope2.add<Cell>();
    scope2.setPlayerScope(1);
    ctx.queueGamepadDevice({2, true, wb::GamepadType::Xbox, "Pad"});
    ctx.update(0);
    ctx.setGamepadPlayer(2, 1);
    REQUIRE(box.moveTo(row));  // moved in from another window
    ctx.queueEvent(w.id(), wb::GamepadEvent{B::A, true, 2});
    ctx.update(0);
    CHECK(w.playerFocus(1) == &inner2);
    // Removed: as today.
    scope.remove(wb::Transition::Immediate);
    ctx.update(0);
    pad(B::A);
    CHECK(outside.activations == 3);
    // A scope cleared at runtime.
    scope2.setPlayerScope(std::nullopt);
    ctx.queueEvent(w.id(), wb::GamepadEvent{B::A, false, 2});
    ctx.queueEvent(w.id(), wb::GamepadEvent{B::A, true, 2});
    ctx.update(0);
    CHECK(outside.activations == 4);
}

namespace {
struct AxisCell : wb::Widget {
    int axes = 0;
    AxisCell() { layout().preferred = wb::Size{60, 30}; }
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (std::holds_alternative<wb::GamepadAxisEvent>(e)) ++axes;
        return false;
    }
};
struct AxisColumn : wb::Column {
    int axes = 0;
    bool handleEvent(const wb::Event& e) override {
        if (std::holds_alternative<wb::GamepadAxisEvent>(e)) ++axes;
        return false;
    }
};
}  // namespace

TEST_CASE("an earlier scope shown again takes the player's focus away at once, and axes stay in scope") {
    wb::Context ctx;
    wb::Window& w = ctx.createWindow({.size{400, 200}});
    auto& top = w.root().add<AxisColumn>();
    top.layout().stretch = 1;
    auto& s1 = top.add<wb::Column>();
    auto& s0 = top.add<wb::Column>();
    auto& b0 = s1.add<AxisCell>();
    auto& a0 = s0.add<AxisCell>();
    s1.setVisible(false, wb::Transition::Immediate);
    s0.setPlayerScope(0);
    s1.setPlayerScope(0);
    ctx.queueGamepadDevice({1, true, wb::GamepadType::Xbox, "Pad"});
    ctx.update(0);
    ctx.setGamepadPlayer(1, 0);
    ctx.queueEvent(w.id(), wb::GamepadEvent{B::DPadDown, true, 1});
    ctx.queueEvent(w.id(), wb::GamepadEvent{B::DPadDown, false, 1});
    ctx.update(0);
    REQUIRE(w.playerFocus(0) == &a0);
    s1.setVisible(true, wb::Transition::Immediate);  // s1, first in tree order, is the scope now
    CHECK(!w.playerFocus(0));
    CHECK(!a0.state().has(wb::WidgetState::Focused));
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightX, 0.7f, 1});
    ctx.update(0);
    CHECK(a0.axes == 0);
    CHECK(top.axes == 0);  // outside every scope
    // A subtree holding an earlier scope moved in does the same.
    w.setPlayerFocus(0, &b0);
    REQUIRE(w.playerFocus(0) == &b0);
    auto& other = ctx.createWindow({.size{100, 100}});
    auto& s2 = other.root().add<wb::Column>();
    s2.add<AxisCell>();
    s2.setPlayerScope(0);
    ctx.update(0);
    REQUIRE(s2.moveTo(top, 0));
    CHECK(!w.playerFocus(0));
    CHECK(!b0.state().has(wb::WidgetState::Focused));
}

TEST_CASE("an axis to a player focus that navigation can no longer use stays in scope") {
    Couch c;
    c.press(1, B::DPadDown);
    REQUIRE(c.w.playerFocus(0) == &c.a0);
    // A singular transform: no longer drawn, so navigation could not focus it (dropped at the
    // player's next button, not now).
    c.a0.setRenderTransform({.scale = {0, 0}});
    c.a0.axes = 0;
    c.ctx.queueEvent(c.w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightX, 0.7f, 1});
    c.ctx.update(0);
    CHECK(c.a0.axes == 0);
}

TEST_CASE("keys and unscoped pads bubbling past a player-focused ScrollArea do not scroll it") {
    Couch c;
    auto& area = c.s0.add<wb::ScrollArea>();
    area.setKeyboardScroll(wb::KeyboardScroll::Always);
    area.layout().preferred = wb::Size{100, 60};
    auto& inner = area.add<Cell>();
    inner.layout().preferred = wb::Size{80, 400};
    c.ctx.update(0);
    c.w.setPlayerFocus(0, &area);
    REQUIRE(c.w.playerFocus(0) == &area);
    inner.focus();  // the window focus inside the player's area
    REQUIRE(c.w.focusedWidget() == &inner);
    c.ctx.queueEvent(c.w.id(), wb::KeyEvent{wb::Key::Down, true});
    c.ctx.update(0);
    CHECK(area.scrollOffset().y == 0);
    c.press(3, B::DPadDown);  // a pad with no player: the window focus's
    CHECK(area.scrollOffset().y == 0);
    // The player's own D-pad scrolls it.
    c.press(1, B::DPadDown);
    CHECK(area.scrollOffset().y > 0);
}
