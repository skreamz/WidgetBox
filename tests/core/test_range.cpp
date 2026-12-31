#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/splitter.hpp"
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

namespace {
// A Row that records the keys bubbling to it and consumes none.
struct KeySinkRow : wb::Row {
    std::vector<wb::Key> keys;
    bool handleEvent(const wb::Event& e) override {
        if (auto* k = std::get_if<wb::KeyEvent>(&e); k && k->down) keys.push_back(k->key);
        return false;
    }
};

struct SliderOnly : wb::Slider {
    using wb::Slider::Slider;
    void paint(wb::Painter& p) override { paintContent(p); }  // no focus ring
};
}  // namespace

TEST_CASE("an indeterminate progress bar sweeps and stops its timer when hidden") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& panel = w.root().add<wb::Column>();
    auto& b = panel.add<BarOnly>();
    b.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    CHECK(!b.indeterminate());
    CHECK(!ctx.timeUntilNextTimer());
    CHECK(wb::ProgressBar::kSweepSeconds == 1.2);
    CHECK(&b.setIndeterminate(true) == &b);
    CHECK(b.indeterminate());
    REQUIRE(ctx.timeUntilNextTimer());
    CHECK(*ctx.timeUntilNextTimer() == doctest::Approx(1.0 / 60));
    // The fill's left and right edges (the value is ignored while indeterminate).
    auto fillSpan = [&] {
        const auto dl = ctx.paintWindow(w);
        float lo = 1e9f, hi = -1e9f;
        for (const auto& v : dl.vertices) { lo = std::min(lo, v.pos.x); hi = std::max(hi, v.pos.x); }
        return std::pair{lo, hi};
    };
    ctx.update(0.3);
    const auto a = fillSpan();
    ctx.update(0.3);
    const auto c = fillSpan();
    CHECK(a.first != doctest::Approx(c.first));
    // At most 0.3 of the track's 160 wide, inside the track (give or take the 1-unit
    // anti-aliasing fringe of the rounded fill).
    CHECK(c.second - c.first <= 48 + 1.1f);
    CHECK(c.first >= b.bounds().x - 0.6f);
    CHECK(c.second <= b.bounds().x + b.bounds().w + 0.6f);
    REQUIRE(ctx.timeUntilNextTimer());  // it keeps repeating
    // Hidden (here through its parent): the timer stops at its next tick and stays stopped.
    panel.setVisible(false);
    ctx.update(0.02);
    CHECK(!ctx.timeUntilNextTimer());
    ctx.update(1);
    CHECK(!ctx.timeUntilNextTimer());
    // Shown again: the timer runs after the next update and the sweep resumes.
    panel.setVisible(true);
    ctx.update(0);
    REQUIRE(ctx.timeUntilNextTimer());
    const auto d = fillSpan();
    ctx.update(0.3);
    CHECK(fillSpan().first != doctest::Approx(d.first));
    // Turning it off cancels the timer and draws the value again.
    b.setIndeterminate(false);
    CHECK(!ctx.timeUntilNextTimer());
    b.setValue(0.25f);
    const auto e = fillSpan();
    CHECK(e.second - e.first == doctest::Approx(40).epsilon(0.05));
    // Removal cancels it.
    b.setIndeterminate(true);
    REQUIRE(ctx.timeUntilNextTimer());
    b.remove();
    CHECK(!ctx.timeUntilNextTimer());
}

TEST_CASE("an indeterminate progress bar hidden itself restarts when shown") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Column>().add<wb::ProgressBar>();
    b.setIndeterminate(true);  // before the first layout
    ctx.update(0);
    REQUIRE(ctx.timeUntilNextTimer());
    b.setVisible(false);
    ctx.update(0.02);
    CHECK(!ctx.timeUntilNextTimer());
    b.setVisible(true);
    ctx.update(0);
    CHECK(ctx.timeUntilNextTimer());
    // Made indeterminate while hidden: nothing runs until it is shown.
    b.setIndeterminate(false);
    b.setVisible(false);
    b.setIndeterminate(true);
    CHECK(!ctx.timeUntilNextTimer());
    ctx.update(0);
    CHECK(!ctx.timeUntilNextTimer());
    b.setVisible(true);
    ctx.update(0);
    CHECK(ctx.timeUntilNextTimer());
}

TEST_CASE("an indeterminate progress bar scaled to nothing rests, and sweeps again when it is scaled up") {
    for (const bool itself : {true, false}) {
        CAPTURE(itself);
        wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
        auto& panel = w.root().add<wb::Column>();
        auto& b = panel.add<wb::ProgressBar>();
        b.setIndeterminate(true);
        ctx.update(0);
        ctx.paintWindow(w);
        REQUIRE(ctx.timeUntilNextTimer());
        wb::Widget& scaled = itself ? static_cast<wb::Widget&>(b) : panel;
        scaled.setRenderTransform({.scale = {0, 0}});
        for (int i = 0; i < 3; ++i) {
            ctx.update(0.02);
            ctx.paintWindow(w);
        }
        CHECK(!ctx.timeUntilNextTimer());
        wb::test::clearRedraw(ctx);
        ctx.update(1);
        CHECK(!ctx.needsRedraw());
        CHECK(!ctx.timeUntilNextTimer());
        // Scaled up: nothing is laid out, the frame that shows it starts the sweep.
        scaled.setRenderTransform({});
        CHECK(ctx.needsRedraw());
        ctx.update(0);
        ctx.paintWindow(w);
        CHECK(ctx.timeUntilNextTimer());
        // A bar turned on while it is scaled to nothing.
        b.setIndeterminate(false);
        scaled.setRenderTransform({.scale = {0, 0}});
        b.setIndeterminate(true);
        ctx.update(0.02);
        CHECK(!ctx.timeUntilNextTimer());
        scaled.setRenderTransform({});
        ctx.update(0);
        ctx.paintWindow(w);
        CHECK(ctx.timeUntilNextTimer());
    }
}

TEST_CASE("an indeterminate progress bar moved to another window keeps sweeping") {
    wb::Context ctx;
    auto& w1 = ctx.createWindow({.size{400, 100}});
    auto& w2 = ctx.createWindow({.size{400, 100}});
    auto& b = w1.root().add<wb::Column>().add<wb::ProgressBar>();
    auto& dest = w2.root().add<wb::Column>();
    ctx.update(0);
    b.setIndeterminate(true);
    REQUIRE(ctx.timeUntilNextTimer());
    REQUIRE(b.moveTo(dest));
    ctx.update(0.02);
    CHECK(ctx.timeUntilNextTimer());
    ctx.update(0.02);
    CHECK(ctx.timeUntilNextTimer());
}

TEST_CASE("a vertical slider measures 20 by 160 and steps with Up and Down") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 300}});
    auto& row = w.root().add<KeySinkRow>();
    auto& s = row.add<SliderOnly>(0, 1, 0.5f);
    CHECK(s.orientation() == wb::Orientation::Horizontal);
    CHECK(&s.setOrientation(wb::Orientation::Vertical) == &s);
    CHECK(s.orientation() == wb::Orientation::Vertical);
    s.setStep(0.1f);
    s.layout().crossAlign = wb::Align::Start;
    std::vector<float> seen;
    s.onChange([&](float v) { seen.push_back(v); });
    ctx.update(0);
    CHECK(s.measure({400, 300}).w == doctest::Approx(20));
    CHECK(s.measure({400, 300}).h == doctest::Approx(160));
    CHECK(s.bounds().w == doctest::Approx(20));
    CHECK(s.bounds().h == doctest::Approx(160));
    s.focus();
    REQUIRE(s.hasFocus());
    key(ctx, w, wb::Key::Up);
    CHECK(s.value() == doctest::Approx(0.6f));
    key(ctx, w, wb::Key::Down);
    CHECK(s.value() == doctest::Approx(0.5f));
    key(ctx, w, wb::Key::Left);
    key(ctx, w, wb::Key::Right);
    CHECK(s.value() == doctest::Approx(0.5f));
    CHECK(row.keys == std::vector<wb::Key>{wb::Key::Left, wb::Key::Right});
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::DPadUp, true});
    ctx.update(0);
    CHECK(s.value() == doctest::Approx(0.6f));
    ctx.queueEvent(w.id(), wb::GamepadEvent{wb::GamepadButton::DPadDown, true});
    ctx.update(0);
    CHECK(s.value() == doctest::Approx(0.5f));
    // The minimum is at the bottom: a press at the top sets the maximum, a drag to the bottom
    // the minimum, and the middle is half way.
    const float x = s.bounds().x + 10;
    ptr(ctx, w, wb::PointerAction::Down, {x, s.bounds().y + 1});
    CHECK(s.value() == doctest::Approx(1));
    ptr(ctx, w, wb::PointerAction::Move, {x + 100, s.bounds().y + s.bounds().h + 50});
    CHECK(s.value() == doctest::Approx(0));
    ptr(ctx, w, wb::PointerAction::Move, {x, s.bounds().y + s.bounds().h * 0.5f});
    CHECK(s.value() == doctest::Approx(0.5f));
    ptr(ctx, w, wb::PointerAction::Up, {x, s.bounds().y + s.bounds().h * 0.5f});
    CHECK(seen == std::vector<float>{0.6f, 0.5f, 0.6f, 0.5f, 1.f, 0.f, 0.5f});
    // It paints along the y axis: the track spans its 160 height (give or take the
    // anti-aliasing fringe) in a column about 20 wide (the thumb's shadow spreads a little).
    const auto dl = ctx.paintWindow(w);
    const float sc = ctx.userScale() * w.dpiScale();
    float lo = 1e9f, hi = -1e9f, top = 1e9f, bottom = -1e9f;
    for (const auto& v : dl.vertices) {
        lo = std::min(lo, v.pos.x); hi = std::max(hi, v.pos.x);
        top = std::min(top, v.pos.y); bottom = std::max(bottom, v.pos.y);
    }
    CHECK(hi - lo <= 30 * sc);
    CHECK(top == doctest::Approx(s.bounds().y * sc).epsilon(0.01).scale(160));
    CHECK(bottom == doctest::Approx((s.bounds().y + 160) * sc).epsilon(0.01));
}

namespace {
// Counts its afterLayout() calls.
struct CountingBar : wb::ProgressBar {
    int afterLayouts = 0;
    void afterLayout() override {
        ++afterLayouts;
        ProgressBar::afterLayout();
    }
};

// Hides the bar's parent, runs 10 updates, then shows it: no afterLayout while hidden, and the
// sweep restarts in the first update after the show.
void checkHiddenSpell(wb::Context& ctx, wb::Widget& parent, CountingBar& bar) {
    ctx.update(0);
    REQUIRE(ctx.timeUntilNextTimer());
    parent.setVisible(false);
    ctx.update(0.02);  // the tick that finds it hidden
    CHECK(!ctx.timeUntilNextTimer());
    ctx.update(0);     // the one layout pass its hide asked for
    bar.afterLayouts = 0;
    for (int i = 0; i < 10; ++i) ctx.update(0.1);
    CHECK(bar.afterLayouts == 0);
    CHECK(!ctx.timeUntilNextTimer());
    parent.setVisible(true);
    ctx.update(0);
    CHECK(ctx.timeUntilNextTimer());
}
}  // namespace

TEST_CASE("a hidden indeterminate progress bar under a Column does no work per update") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& col = w.root().add<wb::Column>();
    auto& panel = col.add<wb::Column>();
    auto& bar = panel.add<CountingBar>();
    bar.setIndeterminate(true);
    checkHiddenSpell(ctx, panel, bar);
    // A second spell behaves the same.
    checkHiddenSpell(ctx, panel, bar);
}

TEST_CASE("a hidden indeterminate progress bar in a Splitter pane does no work per update") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& split = w.root().add<wb::Splitter>();
    split.layout().stretch = 1;
    split.add<wb::Label>("left");
    auto& pane = split.add<wb::Column>();
    auto& bar = pane.add<CountingBar>();
    bar.setIndeterminate(true);
    checkHiddenSpell(ctx, pane, bar);
    // The bar hidden itself, too.
    ctx.update(0);
    checkHiddenSpell(ctx, bar, bar);
}
