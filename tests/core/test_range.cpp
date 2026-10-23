#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kInf = std::numeric_limits<float>::infinity();

void ptr(wb::Context& c, wb::Window& w, wb::PointerAction a, wb::Vec2 p,
         wb::PointerType t = wb::PointerType::Mouse, std::uint64_t id = 1) {
    c.queueEvent(w.id(), wb::PointerEvent{a, t, p, 0, id});
    c.update(0);
}

void key(wb::Context& c, wb::Window& w, wb::Key k) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true});
    c.update(0);
}

// A Slider 0..100 whose bounds are x 0..216, so its thumb centres span 8..208.
struct Fixture {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{400, 200}});
    wb::Column& col = win.root().add<wb::Column>();
    wb::Slider& s = col.add<wb::Slider>(0, 100, 0);
    wb::Button& below = col.add<wb::Button>("below");
    Fixture() {
        s.layout().preferred.w = 216;
        s.layout().crossAlign = wb::Align::Start;
        below.layout().preferred.w = 216;
        below.layout().crossAlign = wb::Align::Start;
        ctx.update(0);
    }
};

struct BarOnly : wb::ProgressBar {
    void paint(wb::Painter& p) override { paintContent(p); }  // the fill alone, no track
};

}  // namespace

TEST_CASE("pressing on the track jumps the value and dragging follows the pointer") {
    Fixture f;
    CHECK(f.s.bounds().x == doctest::Approx(0));
    CHECK(f.s.bounds().w == doctest::Approx(216));
    const float y = f.s.bounds().y + 10;
    ptr(f.ctx, f.win, wb::PointerAction::Down, {108, y});
    CHECK(f.s.value() == doctest::Approx(50));
    ptr(f.ctx, f.win, wb::PointerAction::Move, {208, y});
    CHECK(f.s.value() == doctest::Approx(100));
    ptr(f.ctx, f.win, wb::PointerAction::Move, {400, y + 150});
    CHECK(f.s.value() == doctest::Approx(100));
    ptr(f.ctx, f.win, wb::PointerAction::Move, {-50, y});
    CHECK(f.s.value() == doctest::Approx(0));
    ptr(f.ctx, f.win, wb::PointerAction::Up, {-50, y});
    ptr(f.ctx, f.win, wb::PointerAction::Move, {108, y});
    CHECK(f.s.value() == doctest::Approx(0));  // released: no longer tracking
}

TEST_CASE("touch drag on a Slider tracks outside the widget") {
    Fixture f;
    const float y = f.s.bounds().y + 10;
    ptr(f.ctx, f.win, wb::PointerAction::Down, {58, y}, wb::PointerType::Touch);
    CHECK(f.s.value() == doctest::Approx(25));
    ptr(f.ctx, f.win, wb::PointerAction::Move, {158, y + 100}, wb::PointerType::Touch);
    CHECK(f.s.value() == doctest::Approx(75));
    ptr(f.ctx, f.win, wb::PointerAction::Up, {158, y + 100}, wb::PointerType::Touch);
}

TEST_CASE("keyboard and D-pad step the focused slider while Up and Down still navigate") {
    Fixture f;
    f.s.setValue(50);
    f.s.focus();
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.s.value() == doctest::Approx(51));
    key(f.ctx, f.win, wb::Key::PageUp);
    CHECK(f.s.value() == doctest::Approx(61));
    key(f.ctx, f.win, wb::Key::PageDown);
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(f.s.value() == doctest::Approx(50));
    f.ctx.queueEvent(f.win.id(), wb::GamepadEvent{wb::GamepadButton::DPadRight, true});
    f.ctx.update(0);
    CHECK(f.s.value() == doctest::Approx(51));
    key(f.ctx, f.win, wb::Key::Home);
    CHECK(f.s.value() == doctest::Approx(0));
    key(f.ctx, f.win, wb::Key::End);
    CHECK(f.s.value() == doctest::Approx(100));
    CHECK(f.below.bounds().y >= f.s.bounds().y + f.s.bounds().h);
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(f.below.hasFocus());
    CHECK(f.s.value() == doctest::Approx(100));
}

TEST_CASE("step snaps values") {
    Fixture f;
    f.s.setStep(10);
    f.s.setValue(14);
    CHECK(f.s.value() == doctest::Approx(10));
    const float y = f.s.bounds().y + 10;
    ptr(f.ctx, f.win, wb::PointerAction::Down, {8 + 200 * 0.56f, y});
    CHECK(f.s.value() == doctest::Approx(60));
    ptr(f.ctx, f.win, wb::PointerAction::Up, {0, y});
    f.s.focus();
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(f.s.value() == doctest::Approx(70));
}

TEST_CASE("changed fires only for user changes that change the value") {
    Fixture f;
    std::vector<float> seen;
    f.s.onChange([&](float v) { seen.push_back(v); });
    f.s.setValue(50);
    CHECK(seen.empty());
    const float y = f.s.bounds().y + 10;
    ptr(f.ctx, f.win, wb::PointerAction::Down, {108, y});  // 50 again
    CHECK(seen.empty());
    ptr(f.ctx, f.win, wb::PointerAction::Move, {158, y});
    CHECK(seen == std::vector<float>{75});
    ptr(f.ctx, f.win, wb::PointerAction::Up, {158, y});
}

TEST_CASE("setRange swaps reversed bounds and ignores NaN") {
    wb::Slider s(0, 10, 5);
    s.setRange(20, 10);
    CHECK(s.minimum() == 10);
    CHECK(s.maximum() == 20);
    CHECK(s.value() == 10);
    s.setRange(kNaN, 5);
    s.setRange(0, kInf);
    s.setRange(-std::numeric_limits<float>::max(), std::numeric_limits<float>::max());
    CHECK(s.minimum() == 10);
    CHECK(s.maximum() == 20);
    s.setValue(kNaN);
    s.setValue(kInf);
    CHECK(s.value() == 20);
}

TEST_CASE("Slider survives hostile values") {
    wb::Slider a(kNaN, kInf, kNaN);
    CHECK(std::isfinite(a.value()));
    CHECK(a.minimum() == 0);
    CHECK(a.maximum() == 1);
    wb::Slider b(5, 5, 5);
    b.setStep(0);
    b.setStep(kNaN);
    b.setStep(-3);
    b.setValue(9);
    CHECK(b.value() == 5);
    wb::Slider c(0, 1, 0.5f);
    c.setStep(1e-30f);
    c.setValue(0.7f);
    CHECK(std::isfinite(c.value()));
    CHECK(c.value() >= 0);
    CHECK(c.value() <= 1);
    CHECK(c.typeName() == "Slider");
    CHECK(c.role() == wb::Role::Slider);
    CHECK(c.focusable());
}

TEST_CASE("a zero-width Slider and a zero range do not produce NaN") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 200}});
    auto& s = w.root().add<wb::Column>().add<wb::Slider>(3, 3, 3);
    s.layout().preferred.w = 10;
    s.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    ptr(ctx, w, wb::PointerAction::Down, {5, s.bounds().y + 5});
    CHECK(s.value() == 3);
    ptr(ctx, w, wb::PointerAction::Up, {5, s.bounds().y + 5});
    (void)ctx.paintWindow(w);
}

TEST_CASE("Slider measures 160 by 20 and paints track, fill and thumb") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 200}});
    auto& s = w.root().add<wb::Row>().add<wb::Slider>();
    ctx.update(0);
    CHECK(s.measure({400, 200}).w == doctest::Approx(160));
    CHECK(s.measure({400, 200}).h == doctest::Approx(20));
    const auto before = ctx.paintWindow(w).vertices;
    CHECK(before.size() > 0);
    s.setValue(0.5f);
    ctx.update(0);
    const auto after = ctx.paintWindow(w).vertices;
    REQUIRE(after.size() == before.size());
    float maxBefore = 0, maxAfter = 0;
    for (const auto& v : before) maxBefore = std::max(maxBefore, v.pos.x);
    for (const auto& v : after) maxAfter = std::max(maxAfter, v.pos.x);
    CHECK(maxAfter == doctest::Approx(maxBefore));  // the track is the same width; thumb and fill moved
    bool moved = false;
    for (std::size_t i = 0; i < before.size(); ++i) moved = moved || before[i].pos.x != after[i].pos.x;
    CHECK(moved);
}

TEST_CASE("ProgressBar fill width follows the value and clamps") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<BarOnly>();
    b.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(b.bounds().w == doctest::Approx(160));
    CHECK(b.bounds().h == doctest::Approx(6));
    auto fillWidth = [&] {
        const auto dl = ctx.paintWindow(w);
        float lo = 1e9f, hi = -1e9f;
        for (const auto& v : dl.vertices) { lo = std::min(lo, v.pos.x); hi = std::max(hi, v.pos.x); }
        return dl.vertices.empty() ? 0.f : hi - lo;
    };
    CHECK(fillWidth() == doctest::Approx(0).epsilon(0.01));
    b.setValue(0.25f);
    CHECK(b.value() == doctest::Approx(0.25f));
    CHECK(fillWidth() == doctest::Approx(40).epsilon(0.05));
    b.setValue(1.5f);
    CHECK(b.value() == 1);
    CHECK(fillWidth() == doctest::Approx(160).epsilon(0.02));
    b.setValue(kNaN);
    CHECK(b.value() == 1);
    CHECK(fillWidth() == doctest::Approx(160).epsilon(0.02));
    b.setValue(-4);
    CHECK(b.value() == 0);
    CHECK(b.typeName() == "ProgressBar");
    CHECK(b.role() == wb::Role::ProgressBar);
}

TEST_CASE("a drag interrupted by disabling does not resume when the Slider is enabled again") {
    Fixture f;
    const float y = f.s.bounds().y + 10;
    ptr(f.ctx, f.win, wb::PointerAction::Down, {108, y});
    CHECK(f.s.value() == doctest::Approx(50));
    f.s.setEnabled(false);
    f.ctx.update(0);
    f.s.setEnabled(true);
    f.ctx.update(0);
    // Buttonless hover moves, from the dropped pointer and from another one.
    ptr(f.ctx, f.win, wb::PointerAction::Move, {208, y});
    ptr(f.ctx, f.win, wb::PointerAction::Move, {208, y}, wb::PointerType::Mouse, 2);
    ptr(f.ctx, f.win, wb::PointerAction::Move, {208, y}, wb::PointerType::Mouse, 0);
    CHECK(f.s.value() == doctest::Approx(50));
}

TEST_CASE("step snapping is anchored at the minimum") {
    wb::Slider s(5, 25, 5);
    s.setStep(10);
    s.setValue(14);
    CHECK(s.value() == doctest::Approx(15));
    s.setValue(20);
    CHECK(s.value() == doctest::Approx(25));
    s.setValue(9);
    CHECK(s.value() == doctest::Approx(5));
}

TEST_CASE("a second touch cannot hijack a Slider drag and only the first finger's Up ends it") {
    Fixture f;
    const float y = f.s.bounds().y + 10;
    const auto T = wb::PointerType::Touch;
    ptr(f.ctx, f.win, wb::PointerAction::Down, {58, y}, T, 1);
    CHECK(f.s.value() == doctest::Approx(25));
    ptr(f.ctx, f.win, wb::PointerAction::Down, {158, y}, T, 2);
    ptr(f.ctx, f.win, wb::PointerAction::Move, {158, y}, T, 2);
    CHECK(f.s.value() == doctest::Approx(25));
    ptr(f.ctx, f.win, wb::PointerAction::Up, {158, y}, T, 2);
    ptr(f.ctx, f.win, wb::PointerAction::Move, {108, y}, T, 1);
    CHECK(f.s.value() == doctest::Approx(50));  // still dragging with the first finger
    ptr(f.ctx, f.win, wb::PointerAction::Up, {108, y}, T, 1);
    ptr(f.ctx, f.win, wb::PointerAction::Move, {208, y}, T, 1);
    CHECK(f.s.value() == doctest::Approx(50));
}

TEST_CASE("Slider inkBounds covers the thumb shadow") {
    Fixture f;
    const wb::Rect b = f.s.bounds(), ink = f.s.inkBounds();
    // elevation1: offset {0, 1}, blur 3, so the quad grows by 4.5 on every side of the thumb.
    CHECK(ink.x == doctest::Approx(b.x - 4.5f));
    CHECK(ink.x + ink.w == doctest::Approx(b.x + b.w + 4.5f));
    CHECK(ink.y + ink.h == doctest::Approx(b.y + b.h * 0.5f + 8 + 1 + 4.5f));
}
