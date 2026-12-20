// The active pad (Context::activeGamepad) and rumble (Context::rumble).
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"

namespace {

wb::GamepadDeviceEvent added(int id) { return {id, true, wb::GamepadType::Xbox, "Pad"}; }

// Records every rumble call and answers `answer`.
struct RumblePlatform : wb::test::FakePlatform {
    struct Call {
        int id;
        float low, high;
        std::uint32_t ms;
    };
    std::vector<Call> calls;
    bool answer = true;
    bool rumbleGamepad(int id, float low, float high, std::uint32_t ms) override {
        calls.push_back({id, low, high, ms});
        return answer;
    }
};

}  // namespace

TEST_CASE("a pad's button down makes it the active pad, emitted once") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    std::vector<int> seen;
    auto c = ctx.activeGamepadChanged.connect([&](int id) { seen.push_back(id); });
    CHECK(!ctx.activeGamepad());

    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::X, true, 3});
    ctx.update(0);
    CHECK(ctx.activeGamepad() == 3);
    CHECK(seen == std::vector<int>{3});

    // Its repeat, its up and another down from the same pad change nothing.
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::X, true, 3, true});
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::X, false, 3});
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::Y, true, 3});
    ctx.update(0);
    CHECK(seen == std::vector<int>{3});

    // A repeat or an up from another pad does not switch either; its down does.
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::X, true, 5, true});
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::X, false, 5});
    ctx.update(0);
    CHECK(ctx.activeGamepad() == 3);
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::X, true, 5});
    ctx.update(0);
    CHECK(ctx.activeGamepad() == 5);
    CHECK(seen == std::vector<int>{3, 5});
}

TEST_CASE("a stick or trigger at 0.5 or more makes its pad active, below does not") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    std::vector<int> seen;
    auto c = ctx.activeGamepadChanged.connect([&](int id) { seen.push_back(id); });
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightX, 0.3f, 2});
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::LeftTrigger, 0.49f, 2});
    ctx.update(0);
    CHECK(!ctx.activeGamepad());
    CHECK(seen.empty());
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightY, -0.5f, 2});
    ctx.update(0);
    CHECK(ctx.activeGamepad() == 2);
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightTrigger, 0.7f, 4});
    ctx.update(0);
    CHECK(ctx.activeGamepad() == 4);
    CHECK(seen == std::vector<int>{2, 4});
}

TEST_CASE("the virtual pad never becomes the active pad") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    int emitted = 0;
    auto c = ctx.activeGamepadChanged.connect([&](int) { ++emitted; });
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::A, true, wb::kVirtualGamepadId});
    ctx.queueEvent(w.id(), wb::GamepadAxisEvent{wb::GamepadAxis::RightX, 1.f, wb::kVirtualGamepadId});
    ctx.update(0);
    CHECK(!ctx.activeGamepad());
    CHECK(emitted == 0);
}

TEST_CASE("disconnecting the active pad clears it without an emission") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.size{300, 300}});
    std::vector<int> seen;
    auto c = ctx.activeGamepadChanged.connect([&](int id) { seen.push_back(id); });
    ctx.queueGamepadDevice(added(1));
    ctx.queueGamepadDevice(added(2));
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::A, true, 1});
    ctx.update(0);
    REQUIRE(ctx.activeGamepad() == 1);
    // Another pad leaving changes nothing.
    ctx.queueGamepadDevice({2, false, wb::GamepadType::Generic, {}});
    ctx.update(0);
    CHECK(ctx.activeGamepad() == 1);
    ctx.queueGamepadDevice({1, false, wb::GamepadType::Generic, {}});
    ctx.update(0);
    CHECK(!ctx.activeGamepad());
    CHECK(seen == std::vector<int>{1});
    // The same pad coming back and pressing becomes active again, with the signal.
    ctx.queueGamepadDevice(added(1));
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::A, true, 1});
    ctx.update(0);
    CHECK(ctx.activeGamepad() == 1);
    CHECK(seen == std::vector<int>{1, 1});
}

TEST_CASE("rumble clamps, converts to milliseconds and asks the platform") {
    wb::Context ctx;
    RumblePlatform p;
    ctx.setPlatform(&p);
    ctx.createWindow({.size{300, 300}});
    ctx.queueGamepadDevice(added(7));
    ctx.update(0);

    CHECK(ctx.rumble(7, 0.25f, 0.75f, 0.5));
    REQUIRE(p.calls.size() == 1);
    CHECK(p.calls[0].id == 7);
    CHECK(p.calls[0].low == 0.25f);
    CHECK(p.calls[0].high == 0.75f);
    CHECK(p.calls[0].ms == 500);

    const float nanF = std::numeric_limits<float>::quiet_NaN();
    const double nanD = std::numeric_limits<double>::quiet_NaN();
    CHECK(ctx.rumble(7, -1.f, 4.f, 60.0));
    REQUIRE(p.calls.size() == 2);
    CHECK(p.calls[1].low == 0.f);
    CHECK(p.calls[1].high == 1.f);
    CHECK(p.calls[1].ms == 10000);

    CHECK(ctx.rumble(7, nanF, nanF, nanD));
    REQUIRE(p.calls.size() == 3);
    CHECK(p.calls[2].low == 0.f);
    CHECK(p.calls[2].high == 0.f);
    CHECK(p.calls[2].ms == 0);

    CHECK(ctx.rumble(7, 1.f, 1.f, -3.0));
    REQUIRE(p.calls.size() == 4);
    CHECK(p.calls[3].ms == 0);
    CHECK(ctx.rumble(7, 1.f, 1.f, std::numeric_limits<double>::infinity()));
    REQUIRE(p.calls.size() == 5);
    CHECK(p.calls[4].ms == 10000);
}

TEST_CASE("rumble is false for an unknown id, the virtual pad, a refusing platform or none") {
    wb::Context ctx;
    RumblePlatform p;
    ctx.createWindow({.size{300, 300}});
    ctx.queueGamepadDevice(added(7));
    ctx.update(0);
    CHECK(!ctx.rumble(7, 1.f, 1.f, 1.0));  // no platform
    ctx.setPlatform(&p);
    CHECK(!ctx.rumble(8, 1.f, 1.f, 1.0));
    CHECK(!ctx.rumble(wb::kVirtualGamepadId, 1.f, 1.f, 1.0));
    CHECK(p.calls.empty());
    p.answer = false;
    CHECK(!ctx.rumble(7, 1.f, 1.f, 1.0));
    CHECK(p.calls.size() == 1);
    // The default PlatformBackend::rumbleGamepad answers false.
    wb::test::FakePlatform plain;
    ctx.setPlatform(&plain);
    CHECK(!ctx.rumble(7, 1.f, 1.f, 1.0));
}
