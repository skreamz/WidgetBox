// Game input in steady state (Layer 3e, Global Constraints "Nothing allocates per steady-state
// frame"): a held D-pad whose repeats walk focus, a virtual stick driving a virtual pad (whose
// synthesised D-pad moves focus too), a held repeating touch button, and a bar of eight button
// prompts. Each case runs warm-up frames first (3a's convention: growth such as a first press or
// the scratch lists reaching their size happens there), then counts 120 frames of update and
// paint.
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "test_support.hpp"
#include "widgetbox/accessibility.hpp"
#include "widgetbox/button_prompt.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/strings.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr int kFrames = 120;

// A column of kButtons buttons in a remembering focus group that wraps vertically, inside an
// outer remembering group: every focus move updates both groups' memory, and the walk never
// stops at an end.
struct FocusColumn {
    static constexpr int kButtons = 12;
    std::array<wb::Button*, kButtons> buttons{};
    explicit FocusColumn(wb::Widget& parent) {
        auto& outer = parent.add<wb::Column>();
        outer.setFocusGroup(wb::FocusGroup{.remember = true});
        auto& col = outer.add<wb::Column>();
        col.setFocusGroup(wb::FocusGroup{.vertical = wb::FocusWrap::Wrap, .remember = true});
        for (auto*& b : buttons) b = &col.add<wb::Button>("Item");
    }
    int focusedIndex() const {
        for (int i = 0; i < kButtons; ++i)
            if (buttons[static_cast<std::size_t>(i)]->hasFocus()) return i;
        return -1;
    }
};

// Counts the focus moves (focusedIndex changes) over the frames `step` runs.
struct MoveCounter {
    int last = -1;
    int moves = 0;
    void observe(int now) {
        if (now != last) ++moves;
        last = now;
    }
};

}  // namespace

TEST_CASE("a steady frame with a held D-pad repeat allocates nothing") {
    wb::Context ctx;
    // A repeat every frame after the first 0.1 s: each one moves focus down the column.
    ctx.setNavRepeat(0.1, 1.0 / 60);
    auto& win = ctx.createWindow({.size{400, 600}});
    FocusColumn column(win.root());
    ctx.update(0);
    column.buttons[0]->focus();
    REQUIRE(column.focusedIndex() == 0);
    ctx.queueEvent(win.id(), wb::GamepadEvent{wb::GamepadButton::DPadDown, true, 0});
    MoveCounter counter;
    auto step = [&] {
        ctx.update(1.0 / 60);
        counter.observe(column.focusedIndex());
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < kFrames; ++i) step();
    REQUIRE(column.focusedIndex() >= 0);
    const int movesBefore = counter.moves;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < kFrames; ++i) step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(counter.moves - movesBefore >= kFrames - 1);  // focus moved on every repeat
}

TEST_CASE("a steady frame with a held D-pad repeat at the end of a list allocates nothing") {
    // A plain, non-wrapping column with focus on its last button: every repeat finds no move,
    // so it falls through to the button bindings (none match), which must allocate nothing.
    wb::Context ctx;
    ctx.setNavRepeat(0.1, 1.0 / 60);
    auto& win = ctx.createWindow({.size{400, 600}});
    auto& outer = win.root().add<wb::Column>();
    auto& col = outer.add<wb::Column>();
    std::array<wb::Button*, 4> buttons{};
    for (auto*& b : buttons) b = &col.add<wb::Button>("Item");
    ctx.update(0);
    buttons.back()->focus();
    REQUIRE(buttons.back()->hasFocus());
    ctx.queueEvent(win.id(), wb::GamepadEvent{wb::GamepadButton::DPadDown, true, 0});
    auto step = [&] {
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < kFrames; ++i) step();
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < kFrames; ++i) step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(buttons.back()->hasFocus());  // the walk stopped at the end
}

TEST_CASE("a steady frame dragging a virtual stick with a virtual pad allocates nothing") {
    wb::Context ctx;
    ctx.setNavRepeat(0.1, 1.0 / 30);
    auto& win = ctx.createWindow({.size{800, 600}});
    auto& row = win.root().add<wb::Row>();
    FocusColumn column(row);
    auto& canvas = row.add<wb::Canvas>();
    canvas.layout().stretch = 1;
    auto& controls = canvas.add<wb::TouchControls>();
    auto& stick = controls.add<wb::VirtualStick>();
    stick.layout().offsets = {0, 300, 300, 600};
    stick.setGamepadStick(wb::GamepadStick::Left);
    int moves = 0;
    stick.moved.connect([&](wb::Vec2) { ++moves; });
    ctx.setInputFamily(wb::InputFamily::Touch);
    ctx.update(0);
    column.buttons[0]->focus();
    using A = wb::PointerAction;
    constexpr auto T = wb::PointerType::Touch;
    const wb::Rect base = stick.mapRectToWindow(stick.bounds());
    const wb::Vec2 c = base.center();
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, T, c, 0, 1});
    MoveCounter counter;
    int frame = 0;
    auto step = [&] {
        // The finger stays pushed down (the synthesised D-pad holds and repeats, walking focus)
        // while wobbling sideways inside the cone, so the virtual axes change every frame.
        const float wobble = 10 * std::sin(static_cast<float>(frame) * 0.3f);
        ctx.queueEvent(win.id(), wb::PointerEvent{A::Move, T, {c.x + wobble, c.y + 60}, 0, 1});
        ++frame;
        ctx.update(1.0 / 60);
        counter.observe(column.focusedIndex());
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < kFrames; ++i) step();
    REQUIRE(stick.active());
    const int movesBefore = moves, focusMovesBefore = counter.moves;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < kFrames; ++i) step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(moves - movesBefore >= 100);
    CHECK(counter.moves - focusMovesBefore >= kFrames / 2 - 1);  // a repeat every other frame
}

TEST_CASE("a steady frame holding a repeating touch button allocates nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{800, 600}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& controls = canvas.add<wb::TouchControls>();
    auto& button = controls.add<wb::TouchButton>("A");
    button.layout().offsets = {500, 500, 600, 600};
    button.setGamepadButton(wb::GamepadButton::X).setHold(0.25).setRepeat(0.1, 1.0 / 60);
    int repeats = 0, held = 0;
    button.repeated.connect([&] { ++repeats; });
    button.held.connect([&] { ++held; });
    ctx.setInputFamily(wb::InputFamily::Touch);
    ctx.update(0);
    using A = wb::PointerAction;
    constexpr auto T = wb::PointerType::Touch;
    ctx.queueEvent(win.id(), wb::PointerEvent{A::Down, T, {550, 550}, 0, 2});
    auto step = [&] {
        ctx.update(1.0 / 60);
        return ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < kFrames; ++i) step();
    REQUIRE(button.down());
    REQUIRE(held == 1);
    const int repeatsBefore = repeats;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < kFrames; ++i) step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(repeats - repeatsBefore >= 100);
}

TEST_CASE("painting a bar of eight prompts allocates nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{900, 200}});
    auto& bar = win.root().add<wb::Row>();
    bar.setSpacing(12);
    const std::array<wb::GamepadButton, 6> pad{wb::GamepadButton::A, wb::GamepadButton::B,
                                               wb::GamepadButton::X, wb::GamepadButton::Y,
                                               wb::GamepadButton::LeftShoulder, wb::GamepadButton::RightShoulder};
    for (const wb::GamepadButton b : pad) bar.add<wb::ButtonPrompt>(b, "Label");
    // A pinned PlayStation prompt (shapes, not letters) and a keycap.
    bar.add<wb::ButtonPrompt>(wb::GamepadButton::Y, "Menu").setFamily(wb::InputFamily::PlayStation);
    bar.add<wb::ButtonPrompt>(wb::GamepadButton::Start, "Pause")
        .setKey(wb::Shortcut{wb::Key::Escape})
        .setFamily(wb::InputFamily::KeyboardMouse);
    ctx.setInputFamily(wb::InputFamily::Xbox);
    std::size_t vertices = 0;
    auto step = [&] {
        ctx.update(1.0 / 60);
        ctx.requestRedraw();
        vertices = ctx.paintWindow(win).vertices.size();
    };
    for (int i = 0; i < 30; ++i) step();
    REQUIRE(vertices > 0);
    const std::size_t first = vertices;
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < kFrames; ++i) step();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK(vertices == first);  // the same bar every frame
}

// The words of the prompts and their spoken names are read from Context::strings each time.
TEST_CASE("painting and describing translated prompts allocates nothing") {
    struct QuietBridge : wb::AccessibilityBridge {
        void accessibilityEvents(wb::AccessTree&, std::span<const wb::AccessEvent>) override {}
    } bridge;
    for (const bool translated : {false, true}) {
        CAPTURE(translated);
        wb::Context ctx;
        ctx.setAppleModifiers(false);
        if (translated) {
            wb::Strings s;
            for (const wb::StringId id :
                 {wb::StringId::PromptXboxMenu, wb::StringId::PromptCross, wb::StringId::PromptDpadUp,
                  wb::StringId::KeyCtrl})
                REQUIRE_FALSE(s.set(id, "a name that is too long for the small string buffer"));
            ctx.setStrings(std::move(s));
        }
        auto& win = ctx.createWindow({.size{1600, 200}});
        auto& bar = win.root().add<wb::Row>();
        bar.add<wb::ButtonPrompt>(wb::GamepadButton::Start).setFamily(wb::InputFamily::Xbox);
        bar.add<wb::ButtonPrompt>(wb::GamepadButton::A).setFamily(wb::InputFamily::PlayStation);
        bar.add<wb::ButtonPrompt>(wb::GamepadButton::DPadUp).setFamily(wb::InputFamily::Xbox);
        bar.add<wb::ButtonPrompt>(wb::Shortcut{.key = wb::Key::S, .primary = true});
        ctx.setAccessibilityBridge(&bridge);
        ctx.setScreenReaderActive(true);
        std::size_t vertices = 0;
        const auto step = [&] {
            ctx.requestRedraw();
            ctx.update(1.0 / 60);
            vertices += ctx.paintWindow(win).vertices.size();
        };
        for (int i = 0; i < 30; ++i) step();
        const std::size_t before = wb::test::allocations();
        for (int i = 0; i < kFrames; ++i) step();
        const std::size_t after = wb::test::allocations();
        CHECK(after - before == 0);
        CHECK(vertices > 0);
        ctx.setAccessibilityBridge(nullptr);
    }
}
