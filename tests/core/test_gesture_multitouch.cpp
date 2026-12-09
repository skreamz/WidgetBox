// The pinch and rotate recognisers (gesture.hpp), the pan-pinch link and rule 6's ScrollArea
// forget.
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/gesture.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::GestureState;
using wb::PointerType;

constexpr double kFrame = 1.0 / 60;
/// Radians to degrees, for the rotate checks (the gesture reports degrees).
constexpr double deg(double radians) { return radians * 180 / std::numbers::pi; }

void touch(wb::Context& ctx, wb::Window& win, A a, wb::Vec2 p, std::uint64_t id) {
    ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, id});
    ctx.update(0);
}
void hold(wb::Context& ctx, double seconds) { ctx.update(seconds); }

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

// A 400 x 300 window with a Canvas filling it, so widgets are placed by window rects.
struct Rig {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    Rig() : win(ctx.createWindow({.size = {400, 300}})), canvas(win.root().add<wb::Canvas>()) {}
    wb::Panel& panel(wb::Rect r) {
        auto& p = canvas.add<wb::Panel>();
        place(p, r);
        return p;
    }
    void down(wb::Vec2 p, std::uint64_t id) { touch(ctx, win, A::Down, p, id); }
    void move(wb::Vec2 p, std::uint64_t id) { touch(ctx, win, A::Move, p, id); }
    void up(wb::Vec2 p, std::uint64_t id) { touch(ctx, win, A::Up, p, id); }
};

// A Panel that records the pointer ids of the Downs it is the target of (it consumes none).
struct DownProbe : wb::Panel {
    std::vector<std::uint64_t> downs;
    bool handleEvent(const wb::Event& e) override {
        if (const auto* p = std::get_if<wb::PointerEvent>(&e); p && p->action == A::Down)
            downs.push_back(p->pointerId);
        return false;
    }
};

struct PinchLog {
    std::vector<wb::PinchGesture> got;
    explicit PinchLog(wb::PinchRecognizer& r) {
        r.pinched.connect([this](const wb::PinchGesture& g) { got.push_back(g); });
    }
    std::vector<GestureState> states() const {
        std::vector<GestureState> s;
        for (const wb::PinchGesture& g : got) s.push_back(g.state);
        return s;
    }
};

struct RotateLog {
    std::vector<wb::RotateGesture> got;
    explicit RotateLog(wb::RotateRecognizer& r) {
        r.rotated.connect([this](const wb::RotateGesture& g) { got.push_back(g); });
    }
};

struct PanLog {
    std::vector<wb::PanGesture> got;
    explicit PanLog(wb::PanRecognizer& r) {
        r.panned.connect([this](const wb::PanGesture& g) { got.push_back(g); });
    }
};

// Two fingers at c +- (r cos a, r sin a): finger 1 at the minus end, finger 2 at the plus end.
wb::Vec2 at(wb::Vec2 c, float r, float a, float sign) {
    return {c.x + sign * r * std::cos(a), c.y + sign * r * std::sin(a)};
}
void turnTo(Rig& f, wb::Vec2 c, float r, float a) {
    f.move(at(c, r, a, -1), 1);
    f.move(at(c, r, a, 1), 2);
}

}  // namespace

// ---- Pinch ----

TEST_CASE("a pinch begins when the span changes past the slop and scales from the second finger's landing") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& pinch = p.addGesture<wb::PinchRecognizer>();
    PinchLog log(pinch);
    f.ctx.update(0);
    f.down({100, 150}, 1);
    f.down({200, 150}, 2);
    f.move({95, 150}, 1);  // span 105: within the slop
    CHECK(log.got.empty());
    f.move({205, 150}, 2);  // span 110
    REQUIRE(log.got.size() == 1);
    CHECK(log.got[0].state == GestureState::Began);
    CHECK(std::abs(log.got[0].scale - 1.1f) < 1e-4f);
    f.move({50, 150}, 1);
    f.move({250, 150}, 2);
    REQUIRE(log.got.size() == 3);
    CHECK(log.got.back().state == GestureState::Changed);
    CHECK(std::abs(log.got.back().scale - 2.f) < 1e-4f);
    f.up({50, 150}, 1);
    f.up({250, 150}, 2);
    CHECK(log.got.back().state == GestureState::Ended);
    CHECK(pinch.state() == GestureState::Possible);
}

TEST_CASE("fingers landing all but together pinch from where they first part a layout unit") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& pinch = p.addGesture<wb::PinchRecognizer>();
    PinchLog log(pinch);
    f.ctx.update(0);
    f.down({200, 150}, 1);
    f.down({200.01f, 150}, 2);
    f.move({199.8f, 150}, 1);  // span 0.21: too close to measure from
    f.move({190, 150}, 1);     // span 10.01: the scale is measured from here
    CHECK(log.got.empty());
    f.move({210, 150}, 2);  // span 20
    REQUIRE(log.got.size() == 1);
    CHECK(log.got[0].state == GestureState::Began);
    CHECK(log.got[0].scale == doctest::Approx(20 / 10.01f));
    f.up({190, 150}, 1);
    f.up({210, 150}, 2);
    CHECK(pinch.state() == GestureState::Possible);
}

TEST_CASE("the pinch focus is the centroid in the widget's frame") {
    Rig f;
    auto& p = f.panel({100, 50, 200, 200});
    PinchLog log(p.addGesture<wb::PinchRecognizer>());
    f.ctx.update(0);
    f.down({150, 100}, 1);
    f.down({250, 100}, 2);
    f.move({130, 100}, 1);
    f.move({270, 120}, 2);
    REQUIRE(log.got.size() == 2);
    // The window centroid (200, 110) in the widget's frame (handleEvent's: the window's for an
    // untransformed widget).
    const wb::Vec2 c = p.mapFromWindow({200, 110}).value();
    CHECK(log.got.back().focus.x == doctest::Approx(c.x));
    CHECK(log.got.back().focus.y == doctest::Approx(c.y));
    CHECK(c == wb::Vec2{200, 110});
}

TEST_CASE("one finger never pinches") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& pinch = p.addGesture<wb::PinchRecognizer>();
    PinchLog log(pinch);
    f.ctx.update(0);
    f.down({100, 150}, 1);
    for (int i = 1; i <= 10; ++i) f.move({100.f + 20.f * static_cast<float>(i), 150}, 1);
    f.up({300, 150}, 1);
    CHECK(log.got.empty());
    CHECK(pinch.state() == GestureState::Possible);
}

TEST_CASE("lifting one of two fingers ends the pinch and a third finger is ignored") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& pinch = p.addGesture<wb::PinchRecognizer>();
    PinchLog log(pinch);
    f.ctx.update(0);
    f.down({100, 150}, 1);
    f.down({200, 150}, 2);
    f.move({50, 150}, 1);
    REQUIRE(log.states() == std::vector{GestureState::Began});
    f.down({300, 50}, 3);
    CHECK(pinch.pointerCount() == 2);
    f.move({380, 50}, 3);
    f.move({390, 60}, 3);
    CHECK(log.got.size() == 1);
    f.up({200, 150}, 2);
    CHECK(log.states() == std::vector{GestureState::Began, GestureState::Ended});
    CHECK(std::abs(log.got.back().scale - 1.5f) < 1e-4f);
    f.move({40, 150}, 1);
    f.up({40, 150}, 1);
    f.up({390, 60}, 3);
    CHECK(log.got.size() == 2);
    CHECK(pinch.state() == GestureState::Possible);
}

TEST_CASE("a third finger on a possible pinch fails it") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& pinch = p.addGesture<wb::PinchRecognizer>();
    PinchLog log(pinch);
    f.ctx.update(0);
    f.down({100, 150}, 1);
    f.down({200, 150}, 2);
    f.down({300, 150}, 3);
    f.move({20, 150}, 1);
    f.move({280, 150}, 2);
    CHECK(log.got.empty());
    f.up({20, 150}, 1);
    f.up({280, 150}, 2);
    f.up({300, 150}, 3);
    CHECK(pinch.state() == GestureState::Possible);
}

TEST_CASE("a platform Cancel cancels a begun pinch") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    PinchLog log(p.addGesture<wb::PinchRecognizer>());
    f.ctx.update(0);
    f.down({100, 150}, 1);
    f.down({200, 150}, 2);
    f.move({50, 150}, 1);
    touch(f.ctx, f.win, A::Cancel, {50, 150}, 2);
    CHECK(log.states() == std::vector{GestureState::Began, GestureState::Cancelled});
}

TEST_CASE("a velocity on Ended") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    PinchLog log(p.addGesture<wb::PinchRecognizer>());
    f.ctx.update(0);
    f.down({100, 150}, 1);
    f.down({200, 150}, 2);
    // Each frame both fingers move 5 outwards: the span grows 10 a frame, the scale 0.1 a
    // frame, 6 per second.
    float a = 100, b = 200;
    for (int i = 0; i < 12; ++i) {
        hold(f.ctx, kFrame);
        a -= 5;
        b += 5;
        f.move({a, 150}, 1);
        f.move({b, 150}, 2);
    }
    f.up({a, 150}, 1);
    REQUIRE(!log.got.empty());
    REQUIRE(log.got.back().state == GestureState::Ended);
    CHECK(std::abs(log.got.back().scale - 2.2f) < 1e-4f);
    CHECK(std::abs(log.got.back().velocity - 6.f) < 0.3f);
}

// ---- Rotate ----

TEST_CASE("a rotate begins past kSlopDegrees and reports degrees since the second finger landed") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& rot = p.addGesture<wb::RotateRecognizer>();
    RotateLog log(rot);
    f.ctx.update(0);
    const wb::Vec2 c{200, 150};
    f.down(at(c, 80, 0, -1), 1);
    f.down(at(c, 80, 0, 1), 2);
    turnTo(f, c, 80, 0.05f);
    CHECK(log.got.empty());
    turnTo(f, c, 80, 0.3f);
    REQUIRE(!log.got.empty());
    CHECK(log.got[0].state == GestureState::Began);
    CHECK(log.got.back().degrees == doctest::Approx(deg(0.3)).epsilon(0.01));
    CHECK(log.got.back().focus.x == doctest::Approx(200));
    CHECK(log.got.back().focus.y == doctest::Approx(150));
}

TEST_CASE("fingers landing all but together turn only once they are a layout unit apart") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& rot = p.addGesture<wb::RotateRecognizer>();
    RotateLog log(rot);
    f.ctx.update(0);
    f.down({200, 150}, 1);
    f.down({200.01f, 150}, 2);
    f.move({200, 150.01f}, 2);  // a quarter turn of a vector too short to have an angle
    f.move({200, 110}, 1);      // apart now, pointing down (+y)
    f.move({200, 190}, 2);
    CHECK(log.got.empty());
    turnTo(f, {200, 150}, 40, std::numbers::pi_v<float> / 2 + 0.3f);
    REQUIRE(!log.got.empty());
    CHECK(log.got.back().degrees == doctest::Approx(deg(0.3)).epsilon(0.01));
    f.up({0, 0}, 1);
    f.up({0, 0}, 2);
    CHECK(rot.state() == GestureState::Possible);
}

TEST_CASE("a rotate is clockwise positive and unwraps across pi") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    RotateLog log(p.addGesture<wb::RotateRecognizer>());
    f.ctx.update(0);
    const wb::Vec2 c{200, 150};
    // Finger 2 starts left of finger 1: the finger vector points at pi.
    f.down(at(c, 80, std::numbers::pi_v<float>, -1), 1);
    f.down(at(c, 80, std::numbers::pi_v<float>, 1), 2);
    // Clockwise on screen (y down): finger 2 heads up, through atan2's +-pi seam.
    for (int i = 1; i <= 8; ++i) turnTo(f, c, 80, std::numbers::pi_v<float> + 0.1f * static_cast<float>(i));
    REQUIRE(!log.got.empty());
    CHECK(log.got.back().degrees == doctest::Approx(deg(0.8)).epsilon(0.01));
    // And back past the start, counter-clockwise.
    for (int i = 7; i >= -4; --i) turnTo(f, c, 80, std::numbers::pi_v<float> + 0.1f * static_cast<float>(i));
    CHECK(log.got.back().degrees == doctest::Approx(deg(-0.4)).epsilon(0.01));
}

TEST_CASE("a rotate velocity on Ended") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    RotateLog log(p.addGesture<wb::RotateRecognizer>());
    f.ctx.update(0);
    const wb::Vec2 c{200, 150};
    f.down(at(c, 80, 0, -1), 1);
    f.down(at(c, 80, 0, 1), 2);
    for (int i = 1; i <= 12; ++i) {
        hold(f.ctx, kFrame);
        turnTo(f, c, 80, 0.05f * static_cast<float>(i));  // 3 rad/s
    }
    f.up(at(c, 80, 0.6f, 1), 2);
    REQUIRE(!log.got.empty());
    REQUIRE(log.got.back().state == GestureState::Ended);
    CHECK(std::abs(log.got.back().velocity - deg(3)) < deg(0.15));
}

TEST_CASE("pinch and rotate are exclusive unless recognizeWith links them") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& pinch = p.addGesture<wb::PinchRecognizer>();
    auto& rot = p.addGesture<wb::RotateRecognizer>();
    PinchLog pl(pinch);
    RotateLog rl(rot);
    f.ctx.update(0);
    const wb::Vec2 c{200, 150};
    SUBCASE("unlinked: the pinch passes its slop first") {
        f.down(at(c, 50, 0, -1), 1);
        f.down(at(c, 50, 0, 1), 2);
        turnTo(f, c, 70, 0);     // spread: the pinch begins
        turnTo(f, c, 70, 0.5f);  // then turn: the rotate failed
        CHECK(!pl.got.empty());
        CHECK(rl.got.empty());
        CHECK(rot.state() == GestureState::Failed);
    }
    SUBCASE("unlinked: the rotate passes its slop first") {
        f.down(at(c, 50, 0, -1), 1);
        f.down(at(c, 50, 0, 1), 2);
        turnTo(f, c, 50, 0.3f);
        turnTo(f, c, 90, 0.3f);
        CHECK(!rl.got.empty());
        CHECK(pl.got.empty());
        CHECK(pinch.state() == GestureState::Failed);
    }
    SUBCASE("linked: both begin") {
        pinch.recognizeWith(rot);
        f.down(at(c, 50, 0, -1), 1);
        f.down(at(c, 50, 0, 1), 2);
        turnTo(f, c, 70, 0);
        turnTo(f, c, 70, 0.5f);
        REQUIRE(!pl.got.empty());
        REQUIRE(!rl.got.empty());
        CHECK(pl.got[0].state == GestureState::Began);
        CHECK(rl.got[0].state == GestureState::Began);
        CHECK(rl.got.back().degrees == doctest::Approx(deg(0.5)).epsilon(0.01));
        CHECK(std::abs(pl.got.back().scale - 1.4f) < 1e-3f);
    }
}

// ---- The pan link ----

TEST_CASE("a pan and a pinch on one widget are linked: a second finger during a begun pan begins the pinch") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    wb::PanRecognizer* pan = nullptr;
    wb::PinchRecognizer* pinch = nullptr;
    SUBCASE("pan added first") {
        pan = &p.addGesture<wb::PanRecognizer>();
        pinch = &p.addGesture<wb::PinchRecognizer>();
    }
    SUBCASE("pinch added first") {
        pinch = &p.addGesture<wb::PinchRecognizer>();
        pan = &p.addGesture<wb::PanRecognizer>();
    }
    PanLog panLog(*pan);
    PinchLog pinchLog(*pinch);
    f.ctx.update(0);
    f.down({100, 150}, 1);
    f.move({120, 150}, 1);
    REQUIRE(panLog.got.size() == 1);
    CHECK(panLog.got[0].state == GestureState::Began);
    f.down({220, 150}, 2);
    CHECK(pan->pointerCount() == 1);
    CHECK(pinch->pointerCount() == 2);
    f.move({240, 150}, 2);  // span 120: the pinch begins
    REQUIRE(pinchLog.states() == std::vector{GestureState::Began});
    CHECK(std::abs(pinchLog.got[0].scale - 1.2f) < 1e-4f);
    f.move({110, 150}, 1);
    CHECK(panLog.got.back().state == GestureState::Changed);
    CHECK(pinchLog.got.back().state == GestureState::Changed);
    CHECK(pan->state() == GestureState::Changed);
    f.up({110, 150}, 1);
    f.up({240, 150}, 2);
    REQUIRE(!pinchLog.got.empty());
    CHECK(panLog.got.back().state == GestureState::Ended);
    CHECK(pinchLog.got.back().state == GestureState::Ended);
}

TEST_CASE("a pan and a rotate on one widget are linked the same way") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& rot = p.addGesture<wb::RotateRecognizer>();
    auto& pan = p.addGesture<wb::PanRecognizer>();
    PanLog panLog(pan);
    RotateLog rotLog(rot);
    f.ctx.update(0);
    const wb::Vec2 c{200, 150};
    f.down(at(c, 80, 0, -1), 1);
    f.move({100, 150}, 1);  // 20 units: the pan begins
    REQUIRE(!panLog.got.empty());
    f.down({280, 150}, 2);
    f.move({280, 210}, 2);  // atan2(60, 180): about 0.32 rad
    REQUIRE(!rotLog.got.empty());
    CHECK(rotLog.got[0].state == GestureState::Began);
    CHECK(pan.state() == GestureState::Began);
}

TEST_CASE("an unlinked pan and pinch on different widgets: a late second finger starts no pinch") {
    Rig f;
    auto& outer = f.panel({0, 0, 400, 300});
    auto& inner = outer.add<wb::Panel>();
    inner.layout().stretch = 1;
    PinchLog pinchLog(outer.addGesture<wb::PinchRecognizer>());
    auto& pan = inner.addGesture<wb::PanRecognizer>();
    PanLog panLog(pan);
    f.ctx.update(0);
    f.down({100, 150}, 1);
    f.move({120, 150}, 1);
    REQUIRE(!panLog.got.empty());
    f.down({220, 150}, 2);
    f.move({260, 150}, 2);
    CHECK(pinchLog.got.empty());
    f.up({120, 150}, 1);
    f.up({260, 150}, 2);
}

// ---- Frames and paths ----

TEST_CASE("a pinch under a 2x render transform reports the same scale and a local focus") {
    Rig f;
    wb::Panel* host = nullptr;
    SUBCASE("untransformed") { host = &f.panel({0, 0, 400, 300}); }
    SUBCASE("scaled 2x") {
        host = &f.panel({150, 100, 100, 100});  // drawn over (100, 50) - (300, 250)
        host->setRenderTransform({.scale = {2, 2}});
    }
    PinchLog log(host->addGesture<wb::PinchRecognizer>());
    f.ctx.update(0);
    f.down({175, 150}, 1);
    f.down({225, 150}, 2);
    f.move({150, 150}, 1);
    f.move({250, 160}, 2);
    REQUIRE(!log.got.empty());
    const float span = std::hypot(100.f, 10.f);
    CHECK(std::abs(log.got.back().scale - span / 50.f) < 1e-4f);
    const wb::Vec2 w = host->mapToWindow(log.got.back().focus);
    CHECK(w.x == doctest::Approx(200));
    CHECK(w.y == doctest::Approx(155));
}

TEST_CASE("two fingers whose Downs hit two different children both reach a pinch on the parent") {
    Rig f;
    auto& parent = f.canvas.add<wb::Canvas>();
    place(parent, {0, 0, 400, 300});
    auto& left = parent.add<DownProbe>();
    auto& right = parent.add<DownProbe>();
    place(left, {0, 0, 200, 300});
    place(right, {200, 0, 200, 300});
    auto& pinch = parent.addGesture<wb::PinchRecognizer>();
    PinchLog log(pinch);
    f.ctx.update(0);
    f.down({100, 150}, 1);
    f.down({300, 150}, 2);
    CHECK(left.downs == std::vector<std::uint64_t>{1});
    CHECK(right.downs == std::vector<std::uint64_t>{2});
    CHECK(pinch.pointerCount() == 2);
    f.move({50, 150}, 1);
    REQUIRE(!log.got.empty());
    CHECK(std::abs(log.got.back().scale - 1.25f) < 1e-4f);
}

// ---- Rule 6: the ScrollArea forget ----

TEST_CASE("a second finger on a possible pinch inside a ScrollArea makes it forget both fingers") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    auto& area = host.add<wb::ScrollArea>();
    area.layout().stretch = 1;
    auto& content = area.add<wb::Panel>();
    content.layout().preferred = wb::Size{400, 2000};
    auto& pinch = content.addGesture<wb::PinchRecognizer>();
    PinchLog log(pinch);
    f.ctx.update(0);
    f.down({50, 150}, 1);
    f.down({350, 150}, 2);
    // Finger 1 moves up past kTouchSlop; the span stays within the pinch's slop.
    f.move({50, 150 - wb::ScrollArea::kTouchSlop - 4}, 1);
    f.move({50, 150 - 2 * wb::ScrollArea::kTouchSlop}, 1);
    CHECK(area.scrollOffset().y == 0);
    f.up({350, 150}, 2);  // the pinch fails
    CHECK(log.got.empty());
    f.move({50, 90}, 1);
    f.move({50, 60}, 1);
    CHECK(area.scrollOffset().y == 0);
    f.up({50, 60}, 1);
    CHECK(area.scrollOffset().y == 0);
    // A fresh finger scrolls as usual.
    f.down({50, 150}, 3);
    f.move({50, 130}, 3);
    f.move({50, 110}, 3);
    CHECK(area.scrollOffset().y > 0);
    f.up({50, 110}, 3);
}
