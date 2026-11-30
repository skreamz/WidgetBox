#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/tab_bar.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::HapticFeedback;
using wb::PointerType;

struct RecordingHaptics : wb::HapticsBackend {
    std::vector<HapticFeedback> performed;
    bool throwing = false;
    void perform(HapticFeedback f) override {
        performed.push_back(f);
        if (throwing) throw std::runtime_error("no motor");
    }
};

struct DefaultsPlatform : wb::test::FakePlatform {
    std::optional<wb::GestureSettings> defaults;
    std::optional<wb::GestureSettings> gestureDefaults() const override { return defaults; }
};

// A 400 x 300 window the test fills; pointer events are delivered one update(0) each.
struct Rig {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    Rig() : win(ctx.createWindow({.size = {400, 300}})) { ctx.setPlatform(&plat); }
    ~Rig() { ctx.setPlatform(nullptr); }
    void ptr(A act, wb::Vec2 p, PointerType t = PointerType::Mouse, std::uint64_t id = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{act, t, p, 0, id});
        ctx.update(0);
    }
    // A press held `seconds`, then moved 20 units along x.
    void holdAndMove(wb::Vec2 p, double seconds, std::uint64_t id = 1) {
        ptr(A::Down, p, PointerType::Touch, id);
        ctx.update(seconds);
        ptr(A::Move, {p.x + 20, p.y}, PointerType::Touch, id);
    }
};

bool dragSource(wb::DragData& d, wb::DragOptions&) {
    d.setText(std::string(wb::kTextFormat), "x");
    return true;
}

}  // namespace

TEST_CASE("gesture settings default to the Layer 3 constants") {
    const wb::GestureSettings s;
    CHECK(s.longPressSeconds == wb::kLongPressSeconds);
    CHECK(s.touchSlop == wb::ScrollArea::kTouchSlop);
    CHECK(s.doubleTapSlop == wb::Window::kDoubleClickTouchSlop);
    CHECK(s.doubleTapSeconds == 0.3);
    CHECK(s.overscroll == wb::Overscroll::Off);
    CHECK(s.haptics);
    CHECK(s.selectionHandles == wb::SelectionHandles::Teardrop);
    wb::Context ctx;
    CHECK(ctx.gestureSettings() == s);
}

TEST_CASE("setGestureSettings sanitises") {
    wb::Context ctx;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    ctx.setGestureSettings({.longPressSeconds = nan, .doubleTapSeconds = inf, .touchSlop = -1});
    CHECK(ctx.gestureSettings().longPressSeconds == 0.5);
    CHECK(ctx.gestureSettings().doubleTapSeconds == 0.3);
    CHECK(ctx.gestureSettings().touchSlop == 8);
    ctx.setGestureSettings({.longPressSeconds = 0, .doubleTapSeconds = 0, .doubleTapSlop = std::numeric_limits<float>::quiet_NaN()});
    CHECK(ctx.gestureSettings().longPressSeconds == 0.5);
    CHECK(ctx.gestureSettings().doubleTapSeconds == 0);  // zero is kept
    CHECK(ctx.gestureSettings().doubleTapSlop == 16);
    ctx.setGestureSettings({.touchSlop = 0, .overscroll = wb::Overscroll::Bounce, .haptics = false});
    CHECK(ctx.gestureSettings().touchSlop == 0);
    CHECK(ctx.gestureSettings().overscroll == wb::Overscroll::Bounce);
    CHECK_FALSE(ctx.gestureSettings().haptics);
}

TEST_CASE("setPlatform takes the platform's defaults until code sets its own") {
    DefaultsPlatform plat, other;
    plat.defaults = wb::GestureSettings{.longPressSeconds = 0.4, .overscroll = wb::Overscroll::Stretch};
    other.defaults = plat.defaults;
    wb::Context ctx;
    ctx.setPlatform(&plat);
    CHECK(ctx.gestureSettings().longPressSeconds == 0.4);
    CHECK(ctx.gestureSettings().overscroll == wb::Overscroll::Stretch);
    ctx.setPlatform(nullptr);
    wb::Context ctx2;
    ctx2.setGestureSettings({.longPressSeconds = 0.6});
    ctx2.setPlatform(&other);
    CHECK(ctx2.gestureSettings().longPressSeconds == 0.6);
    CHECK(ctx2.gestureSettings().overscroll == wb::Overscroll::Off);
    ctx2.setPlatform(nullptr);
    // A platform swap still follows the new platform while code never set any.
    other.defaults = wb::GestureSettings{.longPressSeconds = 0.7};
    ctx.setPlatform(&other);
    CHECK(ctx.gestureSettings().longPressSeconds == 0.7);
    ctx.setPlatform(nullptr);
}

TEST_CASE("a platform without defaults leaves the settings") {
    DefaultsPlatform plat;
    wb::Context ctx;
    ctx.setPlatform(&plat);
    CHECK(ctx.gestureSettings() == wb::GestureSettings{});
    ctx.setPlatform(nullptr);
}

TEST_CASE("haptic reaches the backend only when enabled") {
    wb::Context ctx;
    RecordingHaptics h;
    ctx.haptic(HapticFeedback::Light);  // no backend: nothing, no crash
    ctx.setHaptics(&h);
    CHECK(ctx.haptics() == &h);
    ctx.haptic(HapticFeedback::Medium);
    CHECK(h.performed == std::vector<HapticFeedback>{HapticFeedback::Medium});
    ctx.setGestureSettings({.haptics = false});
    ctx.haptic(HapticFeedback::Heavy);
    CHECK(h.performed.size() == 1);
    ctx.setGestureSettings({});
    ctx.setHaptics(nullptr);
    ctx.haptic(HapticFeedback::Heavy);
    CHECK(h.performed.size() == 1);
    ctx.setHaptics(&h);
    h.throwing = true;
    CHECK_NOTHROW(ctx.haptic(HapticFeedback::Selection));
    CHECK(h.performed.size() == 2);
}

TEST_CASE("touch drags follow the long-press setting") {
    SUBCASE("a drag source") {
        for (const bool custom : {true, false}) {
            Rig f;
            auto& src = f.win.root().add<wb::Panel>();
            src.setDragSource(dragSource);
            if (custom) f.ctx.setGestureSettings({.longPressSeconds = 0.3});
            f.ctx.update(0);
            f.holdAndMove({100, 100}, 0.35);
            CHECK(f.ctx.dragActive() == custom);  // 0.35 s is a long press only under the 0.3 s setting
            f.ctx.cancelDrag();
            f.ptr(A::Up, {120, 100}, PointerType::Touch, 1);
        }
        Rig f;
        auto& src = f.win.root().add<wb::Panel>();
        src.setDragSource(dragSource);
        f.ctx.setGestureSettings({.longPressSeconds = 0.3});
        f.ctx.update(0);
        f.holdAndMove({100, 100}, 0.25);
        CHECK_FALSE(f.ctx.dragActive());
    }
    SUBCASE("a tab reorder") {
        for (const double held : {0.35, 0.25}) {
            Rig f;
            auto& bar = f.win.root().add<wb::TabBar>();
            bar.setDragOutEnabled(true);
            bar.onDragStarting([](std::size_t i, wb::DragData& d, wb::DragOptions&) {
                d.setText("test/tab", std::to_string(i));
            });
            for (int i = 0; i < 20; ++i) bar.addTab({.text = "Tab number " + std::to_string(i)});
            f.ctx.setGestureSettings({.longPressSeconds = 0.3});
            f.ctx.update(0);
            const wb::Rect r = bar.tabRect(1);
            f.holdAndMove({r.x + r.w * 0.5f, r.y + r.h * 0.5f}, held);
            CHECK(f.ctx.dragActive() == (held > 0.3));
        }
    }
    SUBCASE("a list row") {
        for (const double held : {0.35, 0.25}) {
            Rig f;
            auto& list = f.win.root().add<wb::ListView>();
            std::vector<std::string> v;
            for (int i = 0; i < 50; ++i) v.push_back("Row " + std::to_string(i));
            list.setModel(std::make_shared<wb::StringListModel>(std::move(v)))
                .setRowHeight(20)
                .setSelectionMode(wb::SelectionMode::Multi)
                .setDragEnabled(true);
            f.ctx.setGestureSettings({.longPressSeconds = 0.3});
            f.ctx.update(0);
            const wb::Rect r = list.itemRect(3);
            f.holdAndMove({r.x + 50, r.y + r.h * 0.5f}, held);
            CHECK(f.ctx.dragActive() == (held > 0.3));
        }
    }
}

TEST_CASE("a ScrollArea pans at the touch slop setting") {
    Rig f;
    auto& area = f.win.root().add<wb::ScrollArea>();
    area.add<wb::Panel>().layout().preferred = wb::Size{100, 2000};
    f.ctx.setGestureSettings({.touchSlop = 12});
    f.ctx.update(0);
    f.ptr(A::Down, {200, 250}, PointerType::Touch, 1);
    f.ptr(A::Move, {200, 240}, PointerType::Touch, 1);  // 10 units
    CHECK(area.scrollOffset().y == 0);
    f.ptr(A::Move, {200, 237}, PointerType::Touch, 1);  // 13 units
    CHECK(area.scrollOffset().y > 0);
    f.ptr(A::Up, {200, 237}, PointerType::Touch, 1);
}

TEST_CASE("a touch drag start ticks Medium") {
    Rig f;
    RecordingHaptics h;
    f.ctx.setHaptics(&h);
    auto& src = f.win.root().add<wb::Panel>();
    src.setDragSource(dragSource);
    f.ctx.update(0);
    // A mouse drag records nothing.
    f.ptr(A::Down, {100, 100});
    f.ptr(A::Move, {120, 100});
    REQUIRE(f.ctx.dragActive());
    CHECK(h.performed.empty());
    f.ctx.cancelDrag();
    f.ptr(A::Up, {120, 100});
    f.holdAndMove({100, 100}, 0.6, 2);
    REQUIRE(f.ctx.dragActive());
    CHECK(h.performed == std::vector<HapticFeedback>{HapticFeedback::Medium});
}

TEST_CASE("a touch-dragged Slider ticks Selection once per step") {
    const auto drag = [](PointerType t, bool stepped) {
        Rig f;
        RecordingHaptics h;
        f.ctx.setHaptics(&h);
        auto& s = f.win.root().add<wb::Slider>();
        s.setRange(0, 10);
        if (stepped) s.setStep(1);
        f.ctx.update(0);
        f.ptr(A::Down, {0, 150}, t, 1);
        for (const float x : {40.f, 80.f, 120.f}) f.ptr(A::Move, {x, 150}, t, 1);
        f.ptr(A::Up, {120, 150}, t, 1);
        return h.performed;
    };
    CHECK(drag(PointerType::Touch, true) == std::vector<HapticFeedback>(3, HapticFeedback::Selection));
    CHECK(drag(PointerType::Touch, false).empty());
    CHECK(drag(PointerType::Mouse, true).empty());
}

TEST_CASE("a bare context uses teardrop handles") {
    wb::Context ctx;
    CHECK(ctx.gestureSettings().selectionHandles == wb::SelectionHandles::Teardrop);
}
