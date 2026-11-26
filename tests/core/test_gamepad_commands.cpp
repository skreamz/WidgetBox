// Gamepad buttons bound to commands and raw handlers (Layer 3e Task 5).
#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/command.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::GamepadButton;
using wb::ShortcutScope;

void pad(wb::Context& c, wb::Window& w, GamepadButton b, bool down = true, bool repeat = false) {
    c.queueEvent(w.id(), wb::GamepadEvent{b, down, 0, repeat});
    c.update(0);
}
void tap(wb::Context& c, wb::Window& w, GamepadButton b) {
    pad(c, w, b, true);
    pad(c, w, b, false);
}

struct Counter {
    int n = 0;
    wb::ScopedConnection conn;
    explicit Counter(wb::Command& c) : conn(c.triggered.connect([this] { ++n; })) {}
};

struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    Fixture() : win(ctx.createWindow({.size{300, 300}})) { ctx.update(0); }
};

struct Eater : wb::Widget {
    int n = 0;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* g = std::get_if<wb::GamepadEvent>(&e); g && g->down && g->button == GamepadButton::Start) {
            ++n;
            return true;
        }
        return false;
    }
};

}  // namespace

TEST_CASE("Start bound in the application scope triggers with nothing focused") {
    Fixture f;
    auto& cmd = f.ctx.commands().add("pause", "Pause");
    cmd.setGamepadButton(GamepadButton::Start);
    CHECK(cmd.gamepadButton() == std::optional<GamepadButton>{GamepadButton::Start});
    CHECK(f.ctx.commands().commandsForButton(GamepadButton::Start) == std::vector<wb::Command*>{&cmd});
    CHECK(f.ctx.commands().commandsForButton(GamepadButton::Back).empty());
    Counter c(cmd);
    REQUIRE(f.win.focusedWidget() == nullptr);
    tap(f.ctx, f.win, GamepadButton::Start);
    CHECK(c.n == 1);
    pad(f.ctx, f.win, GamepadButton::Start, false);
    CHECK(c.n == 1);  // an up never triggers
}

TEST_CASE("a widget-scope button binding wins over a window-scope one") {
    Fixture f;
    auto& col = f.win.root().add<wb::Column>();
    auto& b = col.add<wb::Button>("b");
    auto& other = col.add<wb::Button>("o");
    auto& win = f.ctx.commands().add("w", "W");
    win.setGamepadButton(GamepadButton::Y).setScope(ShortcutScope::of(f.win));
    auto& wid = f.ctx.commands().add("x", "X");
    wid.setGamepadButton(GamepadButton::Y).setScope(ShortcutScope::of(col));
    Counter cw(win), cx(wid);
    f.ctx.update(0);
    b.focus();
    tap(f.ctx, f.win, GamepadButton::Y);
    CHECK(cx.n == 1);
    CHECK(cw.n == 0);
    f.win.root().focus();  // not focusable: nothing
    other.focus();
    tap(f.ctx, f.win, GamepadButton::Y);
    CHECK(cx.n == 2);  // other is inside col too
}

TEST_CASE("the focused widget consuming the button stops the binding") {
    Fixture f;
    auto& e = f.win.root().add<Eater>();
    auto& cmd = f.ctx.commands().add("pause", "Pause");
    cmd.setGamepadButton(GamepadButton::Start);
    Counter c(cmd);
    f.ctx.update(0);
    e.focus();
    tap(f.ctx, f.win, GamepadButton::Start);
    CHECK(e.n == 1);
    CHECK(c.n == 0);
}

TEST_CASE("A activates the focused button before any binding on A and the binding runs when nothing is focused") {
    Fixture f;
    auto& b = f.win.root().add<wb::Button>("b");
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    auto& cmd = f.ctx.commands().add("a", "A");
    cmd.setGamepadButton(GamepadButton::A);
    Counter c(cmd);
    f.ctx.update(0);
    b.focus();
    tap(f.ctx, f.win, GamepadButton::A);
    CHECK(clicks == 1);
    CHECK(c.n == 0);
    b.setEnabled(false);  // activation does nothing: the binding gets it
    f.win.root().focus();
    tap(f.ctx, f.win, GamepadButton::A);
    CHECK(c.n == 1);
}

TEST_CASE("D-pad navigation runs before a D-pad binding, which sees what navigation did not use") {
    Fixture f;
    auto& col = f.win.root().add<wb::Column>();
    auto& a = col.add<wb::Button>("a");
    auto& b = col.add<wb::Button>("b");
    auto& cmd = f.ctx.commands().add("d", "D");
    cmd.setGamepadButton(GamepadButton::DPadDown);
    Counter c(cmd);
    f.ctx.update(0);
    a.focus();
    tap(f.ctx, f.win, GamepadButton::DPadDown);
    CHECK(b.hasFocus());
    CHECK(c.n == 0);
    tap(f.ctx, f.win, GamepadButton::DPadDown);  // nowhere further to go
    CHECK(c.n == 1);
}

TEST_CASE("a trigger bound to a command fires once per press") {
    Fixture f;
    auto& cmd = f.ctx.commands().add("fire", "Fire");
    cmd.setGamepadButton(GamepadButton::RightTrigger);
    Counter c(cmd);
    f.ctx.queueEvent(f.win.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 0.2f, 0});
    f.ctx.update(0);
    CHECK(c.n == 0);
    f.ctx.queueEvent(f.win.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 1.0f, 0});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 0.9f, 0});
    f.ctx.update(0);
    CHECK(c.n == 1);
    f.ctx.queueEvent(f.win.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 0.0f, 0});
    f.ctx.update(0);
    f.ctx.queueEvent(f.win.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 1.0f, 0});
    f.ctx.update(0);
    CHECK(c.n == 2);
}

TEST_CASE("only autoRepeat commands see D-pad repeats") {
    Fixture f;
    auto& once = f.ctx.commands().add("once", "Once");
    once.setGamepadButton(GamepadButton::DPadLeft);
    auto& again = f.ctx.commands().add("again", "Again");
    again.setGamepadButton(GamepadButton::DPadRight).setAutoRepeat(true);
    int raw = 0;
    auto h = f.ctx.commands().bindButton(GamepadButton::DPadUp, ShortcutScope::application(), [&] {
        ++raw;
        return true;
    });
    Counter co(once), ca(again);
    pad(f.ctx, f.win, GamepadButton::DPadLeft);
    pad(f.ctx, f.win, GamepadButton::DPadLeft, true, true);
    pad(f.ctx, f.win, GamepadButton::DPadLeft, true, true);
    CHECK(co.n == 1);  // the repeats are consumed
    pad(f.ctx, f.win, GamepadButton::DPadRight);
    pad(f.ctx, f.win, GamepadButton::DPadRight, true, true);
    CHECK(ca.n == 2);
    pad(f.ctx, f.win, GamepadButton::DPadUp);
    pad(f.ctx, f.win, GamepadButton::DPadUp, true, true);
    CHECK(raw == 2);  // a raw handler also sees repeats
}

TEST_CASE("a disabled command does not consume the button") {
    Fixture f;
    auto& top = f.ctx.commands().add("top", "Top");
    top.setGamepadButton(GamepadButton::X).setScope(ShortcutScope::of(f.win));
    auto& under = f.ctx.commands().add("under", "Under");
    under.setGamepadButton(GamepadButton::X);
    Counter ct(top), cu(under);
    top.setEnabled(false);
    tap(f.ctx, f.win, GamepadButton::X);
    CHECK(ct.n == 0);
    CHECK(cu.n == 1);
    top.setEnabled(true);
    tap(f.ctx, f.win, GamepadButton::X);
    CHECK(ct.n == 1);
    CHECK(cu.n == 1);
}

TEST_CASE("a binding disconnects with its KeyBinding") {
    Fixture f;
    int n = 0;
    {
        auto kb = f.ctx.commands().bindButton(GamepadButton::Back, ShortcutScope::application(), [&] {
            ++n;
            return true;
        });
        CHECK(kb.active());
        tap(f.ctx, f.win, GamepadButton::Back);
        CHECK(n == 1);
    }
    tap(f.ctx, f.win, GamepadButton::Back);
    CHECK(n == 1);
    auto& cmd = f.ctx.commands().add("c", "C");
    cmd.setGamepadButton(GamepadButton::Back);
    cmd.setGamepadButton(std::nullopt);
    CHECK(f.ctx.commands().commandsForButton(GamepadButton::Back).empty());
    Counter c(cmd);
    tap(f.ctx, f.win, GamepadButton::Back);
    CHECK(c.n == 0);
}
