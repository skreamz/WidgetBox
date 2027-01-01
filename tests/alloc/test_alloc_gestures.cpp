// Gestures in steady state (Layer 4a, Decision D7): touch sequences through every recogniser, the
// per-window arena and a ScrollArea's overscroll spring allocate nothing. 3a's convention: the
// whole scripted cycle runs once as warm-up (growth to the peak: the first arena, the first time
// a vector reaches its size), then the second, identical cycle is counted.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include <doctest/doctest.h>

#include "alloc_counter.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/gesture.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;

constexpr double kFrame = 1.0 / 60;

// A haptics backend over a fixed array: recording it never allocates.
class FixedHaptics final : public wb::HapticsBackend {
public:
    void perform(wb::HapticFeedback f) override {
        if (count < log.size()) log[count] = f;
        ++count;
    }
    std::array<wb::HapticFeedback, 64> log{};
    std::size_t count = 0;
};

struct Rig {
    wb::Context ctx;
    FixedHaptics haptics;
    wb::Window& win;
    wb::ScrollArea* sa = nullptr;
    wb::Widget* panel = nullptr;
    int taps = 0, doubles = 0, longs = 0, pans = 0, swipes = 0, pinches = 0, rotates = 0;
    std::size_t sink = 0;
    float maxOver = 0;

    Rig() : win(ctx.createWindow({.size{300, 400}})) {
        // Overscroll through the settings: a bare Context reads Off, and Style::overscroll is
        // Platform unless a theme rule sets it, which then reads GestureSettings::overscroll.
        ctx.setGestureSettings({.overscroll = wb::Overscroll::Bounce});
        ctx.setHaptics(&haptics);
        sa = &win.root().add<wb::ScrollArea>();
        panel = &sa->add<wb::Widget>();
        panel->layout().preferred.w = 300;
        panel->layout().preferred.h = 200;
        // The swipe has a pad of its own: on the pan's widget the pan would win the pointer.
        auto& pad = sa->add<wb::Widget>();
        pad.layout().preferred.w = 300;
        pad.layout().preferred.h = 100;
        pad.addGesture<wb::SwipeRecognizer>().swiped.connect([this](const wb::SwipeGesture&) { ++swipes; });
        auto& filler = sa->add<wb::Widget>();
        filler.layout().preferred.w = 300;
        filler.layout().preferred.h = 600;
        panel->addGesture<wb::TapRecognizer>().tapped.connect([this](const wb::TapGesture&) { ++taps; });
        panel->addGesture<wb::DoubleTapRecognizer>().doubleTapped.connect(
            [this](const wb::TapGesture&) { ++doubles; });
        panel->addGesture<wb::LongPressRecognizer>().longPressed.connect(
            [this](const wb::LongPressGesture&) { ++longs; });
        panel->addGesture<wb::PanRecognizer>().panned.connect([this](const wb::PanGesture&) { ++pans; });
        auto& pinch = panel->addGesture<wb::PinchRecognizer>();
        pinch.pinched.connect([this](const wb::PinchGesture&) { ++pinches; });
        auto& rot = panel->addGesture<wb::RotateRecognizer>();
        rot.rotated.connect([this](const wb::RotateGesture&) { ++rotates; });
        pinch.recognizeWith(rot);
        ctx.update(0);
    }

    void frame(double dt = kFrame) {
        ctx.update(dt);
        sink += ctx.paintWindow(win).vertices.size();
        maxOver = std::max(maxOver, std::abs(sa->overscroll().y));
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) frame();
    }
    void touch(PointerAction a, wb::Vec2 p, std::uint64_t id = 1) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, wb::PointerType::Touch, p, 0, id});
        frame();
    }
    void tap(wb::Vec2 p) {
        touch(PointerAction::Down, p);
        touch(PointerAction::Up, p);
    }

    // One cycle of the whole script.
    void cycle() {
        tap({50, 50});
        frames(30);  // past the double-tap window
        tap({50, 50});
        frames(3);
        tap({50, 50});
        frames(30);
        // A long press held 0.6 s with small Moves.
        touch(PointerAction::Down, {150, 100});
        for (int i = 0; i < 36; ++i) touch(PointerAction::Move, {150 + static_cast<float>(i % 2), 100});
        touch(PointerAction::Up, {151, 100});
        frames(10);
        // A one-finger pan, slowly.
        touch(PointerAction::Down, {50, 150});
        for (int i = 1; i <= 12; ++i) touch(PointerAction::Move, {50 + 5.f * static_cast<float>(i), 150});
        frames(20);
        touch(PointerAction::Up, {110, 150});
        frames(10);
        // A swipe: fast and far.
        touch(PointerAction::Down, {40, 250});
        for (int i = 1; i <= 6; ++i) touch(PointerAction::Move, {40 + 30.f * static_cast<float>(i), 250});
        touch(PointerAction::Up, {220, 250});
        frames(10);
        // A two-finger pinch and rotate.
        touch(PointerAction::Down, {120, 100}, 1);
        touch(PointerAction::Down, {180, 100}, 2);
        for (int i = 1; i <= 10; ++i) {
            const float t = static_cast<float>(i) * 0.1f;
            const float r = 30 + 30 * t, a = 1.0f * t;
            touch(PointerAction::Move, {150 - r * std::cos(a), 100 - r * std::sin(a)}, 1);
            touch(PointerAction::Move, {150 + r * std::cos(a), 100 + r * std::sin(a)}, 2);
        }
        touch(PointerAction::Up, {100, 100}, 2);
        touch(PointerAction::Up, {200, 100}, 1);
        frames(10);
        // A pull past the top of the scroll area (on the filler below the panel), released, and
        // the spring run to rest.
        touch(PointerAction::Down, {150, 350});
        for (int i = 1; i <= 8; ++i) touch(PointerAction::Move, {150, 350 + 15.f * static_cast<float>(i)});
        frames(12);
        touch(PointerAction::Up, {150, 350 + 120});
        frames(120);
    }
};

}  // namespace

TEST_CASE("touch sequences through every recogniser allocate nothing in steady state") {
    Rig rig;
    rig.cycle();  // warm-up: the whole measured script once
    // The script exercised each recogniser (cumulative counts only grow).
    CHECK(rig.taps > 0);
    CHECK(rig.doubles > 0);
    CHECK(rig.longs > 0);
    CHECK(rig.pans > 0);
    CHECK(rig.swipes > 0);
    CHECK(rig.pinches > 0);
    CHECK(rig.rotates > 0);
    const int taps = rig.taps, doubles = rig.doubles, longs = rig.longs, pans = rig.pans,
              swipes = rig.swipes, pinches = rig.pinches, rotates = rig.rotates;
    CHECK(rig.maxOver > 5);  // the pull really overscrolled
    rig.maxOver = 0;  // re-measured in the counted cycle
    const std::size_t hapticsBefore = rig.haptics.count;
    const std::size_t before = wb::test::allocations();
    rig.cycle();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    // The measured cycle did the same work as the warm-up.
    CHECK(rig.taps > taps);
    CHECK(rig.doubles > doubles);
    CHECK(rig.longs > longs);
    CHECK(rig.pans > pans);
    CHECK(rig.swipes > swipes);
    CHECK(rig.pinches > pinches);
    CHECK(rig.rotates > rotates);
    CHECK(rig.haptics.count > hapticsBefore);  // the long press ticks at its Began each cycle
    CHECK(rig.maxOver > 5);
    CHECK(rig.sa->overscroll().x == 0);
    CHECK(rig.sa->overscroll().y == 0);
    CHECK_FALSE(rig.ctx.timeUntilNextTimer());  // the spring and every deadline came to rest
}

TEST_CASE("an idle window with recognisers allocates nothing and schedules nothing") {
    Rig rig;
    rig.frames(10);
    const std::size_t before = wb::test::allocations();
    for (int i = 0; i < 120; ++i) rig.frame();
    const std::size_t after = wb::test::allocations();
    CHECK(after - before == 0);
    CHECK_FALSE(rig.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("a tap and a drag on a disabled widget allocate nothing in steady state") {
    Rig rig;
    rig.panel->setEnabled(false);
    for (const bool warm : {false, true}) {
        rig.sa->setScrollOffset({0, 0});  // it lays out again, which is not counted
        rig.frame();
        const std::size_t before = wb::test::allocations();
        rig.tap({50, 50});
        rig.frames(5);
        rig.touch(PointerAction::Down, {50, 150});
        rig.touch(PointerAction::Down, {150, 150}, 2);
        for (int i = 1; i <= 10; ++i) rig.touch(PointerAction::Move, {50, 150 - 10.f * static_cast<float>(i)});
        const float scrolled = rig.sa->scrollOffset().y;
        rig.touch(PointerAction::Up, {50, 50});
        rig.touch(PointerAction::Up, {150, 150}, 2);
        rig.frames(300);  // the fling to its rest
        const std::size_t after = wb::test::allocations();
        CHECK(scrolled == doctest::Approx(100));
        if (warm) CHECK(after - before == 0);
    }
    CHECK(rig.taps == 0);
}
