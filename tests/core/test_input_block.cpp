// The input block a system dialog puts on its window (detail::InputBlockHook): presses, moves,
// text and wheel stop at the window, what lets go still arrives, and the block ends with its owner.
#include <memory>
#include <variant>
#include <vector>

#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/widgets.hpp"

using wb::Window;
using wb::detail::InputBlockHook;

namespace {

struct Recorder : wb::Widget {
    std::vector<wb::Event> seen;
    bool handleEvent(const wb::Event& e) override {
        seen.push_back(e);
        return true;
    }
    int presses() const {
        int n = 0;
        for (const wb::Event& e : seen) {
            if (const auto* p = std::get_if<wb::PointerEvent>(&e)) n += p->action != wb::PointerAction::Up ? 1 : 0;
            if (const auto* k = std::get_if<wb::KeyEvent>(&e)) n += k->down ? 1 : 0;
            if (const auto* g = std::get_if<wb::GamepadEvent>(&e)) n += g->down ? 1 : 0;
            if (const auto* a = std::get_if<wb::GamepadAxisEvent>(&e)) n += a->value != 0 ? 1 : 0;
            if (std::holds_alternative<wb::ScrollEvent>(e) || std::holds_alternative<wb::TextInputEvent>(e)) ++n;
        }
        return n;
    }
};

struct BlockFixture {
    wb::Context ctx;
    Window& w;
    Recorder& r;
    std::shared_ptr<int> owner = std::make_shared<int>(1);
    BlockFixture() : w(ctx.createWindow({.size{200, 100}})), r(w.root().add<Recorder>()) {
        r.setFocusable(true);
        r.layout().preferred.w = 200;
        r.layout().preferred.h = 100;
        ctx.update(0);
        r.focus();
        r.seen.clear();
    }
    void everyKindOfInput() {
        ctx.queueEvent(w.id(), wb::PointerEvent{.action = wb::PointerAction::Move, .pos = {10, 10}});
        ctx.queueEvent(w.id(), wb::PointerEvent{.action = wb::PointerAction::Down, .pos = {10, 10}});
        ctx.queueEvent(w.id(), wb::PointerEvent{.action = wb::PointerAction::Up, .pos = {10, 10}});
        ctx.queueEvent(w.id(), wb::ScrollEvent{{10, 10}, {0, 1}});
        ctx.queueEvent(w.id(), wb::KeyEvent{.key = wb::Key::A, .down = true});
        ctx.queueEvent(w.id(), wb::TextInputEvent{"a"});
        ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::A, true, 3});
        ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftY, 1.f, 3});
        ctx.update(0.01);
        ctx.update(1.0);  // a held direction would repeat by now
    }
};

}  // namespace

TEST_CASE("input block: a blocked window takes no press, move, wheel, text or gamepad input") {
    BlockFixture f;
    InputBlockHook::block(f.w, f.owner);
    CHECK(InputBlockHook::blocked(f.w));
    f.everyKindOfInput();
    CHECK(f.r.presses() == 0);
    CHECK_FALSE(f.r.state().has(wb::WidgetState::Hovered));
    CHECK(f.w.focusedWidget() == &f.r);  // focus stays where it was

    InputBlockHook::release(f.w, f.owner.get());
    CHECK_FALSE(InputBlockHook::blocked(f.w));
    f.everyKindOfInput();
    CHECK(f.r.presses() > 5);
}

TEST_CASE("input block: another window still takes input") {
    BlockFixture f;
    Window& other = f.ctx.createWindow({.size{200, 100}});
    auto& r2 = other.root().add<Recorder>();
    r2.setFocusable(true);
    f.ctx.update(0);
    r2.focus();
    InputBlockHook::block(f.w, f.owner);
    f.ctx.queueEvent(other.id(), wb::KeyEvent{.key = wb::Key::A, .down = true});
    f.ctx.update(0);
    CHECK(r2.presses() == 1);
}

TEST_CASE("input block: a press held when it starts ends without a click, and releases still arrive") {
    BlockFixture f;
    int clicks = 0;
    auto& b = f.w.root().add<wb::Button>("Open");
    b.onClick([&] { ++clicks; });
    f.ctx.update(0);
    const wb::Vec2 at = b.mapToWindow({b.bounds().x + b.bounds().w / 2, b.bounds().y + b.bounds().h / 2});
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{.action = wb::PointerAction::Down, .pos = at});
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{.key = wb::Key::W, .down = true});
    f.ctx.queueEvent(f.w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightX, 0.8f, 3});
    f.ctx.update(0);
    CHECK(b.state().has(wb::WidgetState::Pressed));
    f.r.focus();
    f.r.seen.clear();

    InputBlockHook::block(f.w, f.owner);
    CHECK_FALSE(b.state().has(wb::WidgetState::Pressed));
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{.action = wb::PointerAction::Up, .pos = at});
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{.key = wb::Key::W, .down = false});
    f.ctx.queueEvent(f.w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightX, 0.7f, 3});
    f.ctx.update(0);
    CHECK(clicks == 0);
    CHECK_FALSE(b.state().has(wb::WidgetState::Hovered));
    REQUIRE(f.r.seen.size() == 2);  // the key's release, and the stick read as centred
    CHECK_FALSE(std::get<wb::KeyEvent>(f.r.seen[0]).down);
    CHECK(std::get<wb::GamepadAxisEvent>(f.r.seen[1]).value == 0.f);

    // Nothing is left over: the next press clicks.
    InputBlockHook::release(f.w, f.owner.get());
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{.action = wb::PointerAction::Down, .pos = at});
    f.ctx.queueEvent(f.w.id(), wb::PointerEvent{.action = wb::PointerAction::Up, .pos = at});
    f.ctx.update(0);
    CHECK(clicks == 1);
}

TEST_CASE("input block: two owners block until both let go, and destroying the window frees them") {
    BlockFixture f;
    auto second = std::make_shared<int>(2);
    InputBlockHook::block(f.w, f.owner);
    InputBlockHook::block(f.w, second);
    InputBlockHook::release(f.w, second.get());
    CHECK(InputBlockHook::blocked(f.w));
    InputBlockHook::release(f.w, second.get());  // not an owner any more: nothing
    CHECK(InputBlockHook::blocked(f.w));

    const std::weak_ptr<int> alive = f.owner;
    f.owner.reset();
    CHECK_FALSE(alive.expired());
    f.ctx.destroyWindow(f.w);
    CHECK(alive.expired());
}

TEST_CASE("input block: a drag over the window is cancelled") {
    BlockFixture f;
    f.ctx.queueEvent(f.w.id(), wb::OsDropEvent{wb::OsDropAction::Begin, {}, {}});
    f.ctx.update(0);
    REQUIRE(f.ctx.dragActive());
    InputBlockHook::block(f.w, f.owner);
    CHECK_FALSE(f.ctx.dragActive());
    f.ctx.queueEvent(f.w.id(), wb::OsDropEvent{wb::OsDropAction::Begin, {}, {}});
    f.ctx.update(0);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("input block: Escape in the blocked window runs its owner's way out, once per press") {
    BlockFixture f;
    int escapes = 0;
    InputBlockHook::block(f.w, f.owner, [&] {
        ++escapes;
        InputBlockHook::release(f.w, f.owner.get());
    });
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{.key = wb::Key::Escape, .down = true, .repeat = true});
    f.ctx.update(0);
    CHECK(escapes == 0);  // a repeat is no new press
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{.key = wb::Key::Escape, .down = true});
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{.key = wb::Key::Escape, .down = true});
    f.ctx.update(0);
    CHECK(escapes == 1);  // released by the first: the second reaches the focused widget
    CHECK_FALSE(InputBlockHook::blocked(f.w));
    CHECK(f.r.presses() == 1);  // the second press; the repeat and the first never reach it
}

TEST_CASE("input block: without a way out, Escape is dropped like any key") {
    BlockFixture f;
    InputBlockHook::block(f.w, f.owner);
    f.ctx.queueEvent(f.w.id(), wb::KeyEvent{.key = wb::Key::Escape, .down = true});
    f.ctx.update(0);
    CHECK(InputBlockHook::blocked(f.w));
    CHECK(f.r.presses() == 0);
}
