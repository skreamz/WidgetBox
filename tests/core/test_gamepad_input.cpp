#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// A focusable widget that records the gamepad events it receives.
struct PadProbe : wb::Widget {
    std::vector<wb::GamepadAxisEvent> axes;
    std::vector<wb::GamepadEvent> buttons;
    std::vector<std::size_t> padsSeen;  // gamepads().size() at each button event
    wb::Context* ctx = nullptr;
    bool consume = false;

    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* a = std::get_if<wb::GamepadAxisEvent>(&e)) {
            axes.push_back(*a);
            return consume;
        }
        if (auto* g = std::get_if<wb::GamepadEvent>(&e)) {
            buttons.push_back(*g);
            if (ctx) padsSeen.push_back(ctx->gamepads().size());
            return consume;
        }
        return false;
    }
};

wb::GamepadDeviceEvent added(int id, wb::GamepadType t, std::string name) {
    return {id, true, t, std::move(name)};
}

}  // namespace

TEST_CASE("a device event registers a pad with its type and name and removal forgets it") {
    wb::Context ctx;
    ctx.createWindow({.size{300, 300}});
    std::vector<int> connected, disconnected;
    std::vector<wb::GamepadType> types;
    auto c1 = ctx.gamepadConnected.connect([&](const wb::GamepadInfo& g) {
        connected.push_back(g.id);
        types.push_back(g.type);
    });
    auto c2 = ctx.gamepadDisconnected.connect([&](int id) { disconnected.push_back(id); });
    CHECK(ctx.gamepads().empty());

    ctx.queueGamepadDevice(added(4, wb::GamepadType::Xbox, "Pad A"));
    ctx.queueGamepadDevice(added(2, wb::GamepadType::PlayStation, "Pad B"));
    ctx.update(0);
    REQUIRE(ctx.gamepads().size() == 2);
    CHECK(ctx.gamepads()[0].id == 4);
    CHECK(ctx.gamepads()[0].type == wb::GamepadType::Xbox);
    CHECK(ctx.gamepads()[0].name == "Pad A");
    CHECK(ctx.gamepads()[1].id == 2);
    CHECK(ctx.gamepads()[1].type == wb::GamepadType::PlayStation);
    CHECK(connected == std::vector<int>{4, 2});

    // An "added" for a known id updates the type and name, silently.
    ctx.queueGamepadDevice(added(4, wb::GamepadType::Nintendo, "Renamed"));
    ctx.update(0);
    REQUIRE(ctx.gamepads().size() == 2);
    CHECK(ctx.gamepads()[0].type == wb::GamepadType::Nintendo);
    CHECK(ctx.gamepads()[0].name == "Renamed");
    CHECK(connected.size() == 2);

    // A removal of an unknown id is ignored.
    ctx.queueGamepadDevice({99, false, wb::GamepadType::Generic, {}});
    ctx.update(0);
    CHECK(ctx.gamepads().size() == 2);
    CHECK(disconnected.empty());

    ctx.queueGamepadDevice({4, false, wb::GamepadType::Generic, {}});
    ctx.update(0);
    REQUIRE(ctx.gamepads().size() == 1);
    CHECK(ctx.gamepads()[0].id == 2);
    CHECK(disconnected == std::vector<int>{4});
}

TEST_CASE("a device event is routed in queue order with the pad's buttons") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    auto& p = w.root().add<PadProbe>();
    p.ctx = &ctx;
    ctx.update(0);
    p.focus();
    ctx.queueGamepadDevice(added(1, wb::GamepadType::Xbox, "Pad"));
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::A, true, 1});
    ctx.queueGamepadDevice({1, false, wb::GamepadType::Generic, {}});
    ctx.update(0);
    REQUIRE(p.buttons.size() == 1);
    CHECK(p.padsSeen == std::vector<std::size_t>{1});
    CHECK(!p.buttons[0].repeat);
    CHECK(ctx.gamepads().empty());
}

TEST_CASE("axis events reach the focused widget and bubble while unhandled") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    auto& outer = w.root().add<PadProbe>();
    auto& inner = outer.add<PadProbe>();
    ctx.update(0);
    inner.focus();
    // The right stick: the left one would now also navigate (Task 3's synthesis) and move focus.
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightX, 0.5f, 3});
    ctx.update(0);
    REQUIRE(inner.axes.size() == 1);
    REQUIRE(outer.axes.size() == 1);
    CHECK(inner.axes[0].axis == wb::GamepadAxis::RightX);
    CHECK(inner.axes[0].value == 0.5f);
    CHECK(inner.axes[0].gamepadId == 3);
    inner.consume = true;
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightY, -0.25f});
    ctx.update(0);
    CHECK(inner.axes.size() == 2);
    CHECK(outer.axes.size() == 1);
}

TEST_CASE("axis values are clamped and NaN becomes zero") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    auto& p = w.root().add<PadProbe>();
    ctx.update(0);
    p.focus();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftX, 2.f});
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftY, -3.f});
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftTrigger, -0.5f});
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 7.f});
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightX, nan});
    ctx.update(0);
    REQUIRE(p.axes.size() == 5);
    CHECK(p.axes[0].value == 1.f);
    CHECK(p.axes[1].value == -1.f);
    CHECK(p.axes[2].value == 0.f);
    CHECK(p.axes[3].value == 1.f);
    CHECK(p.axes[4].value == 0.f);
}

TEST_CASE("kVirtualGamepadId never appears in gamepads()") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    auto& p = w.root().add<PadProbe>();
    ctx.update(0);
    p.focus();
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::A, true, wb::kVirtualGamepadId});
    ctx.queueGamepadDevice(added(wb::kVirtualGamepadId, wb::GamepadType::Xbox, "virtual"));
    ctx.update(0);
    CHECK(p.buttons.size() == 1);
    CHECK(ctx.gamepads().empty());
}
