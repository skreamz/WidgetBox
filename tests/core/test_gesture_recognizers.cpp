// The double tap, pan and swipe recognisers (gesture.hpp) and the tap/double-tap link.
#include <doctest/doctest.h>

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/gesture.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::GestureState;
using wb::PointerType;

constexpr double kFrame = 1.0 / 60;

void touch(wb::Context& ctx, wb::Window& win, A a, wb::Vec2 p, std::uint64_t id = 1,
           PointerType t = PointerType::Touch, int button = 0) {
    ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, button, id});
    ctx.update(0);
}
void hold(wb::Context& ctx, double seconds) { ctx.update(seconds); }

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

// A Canvas that records every pointer event its handleEvent sees (it consumes none).
struct Probe : wb::Canvas {
    std::vector<A> got;
    Probe() { setHitTestVisible(true); }
    bool handleEvent(const wb::Event& e) override {
        if (const auto* p = std::get_if<wb::PointerEvent>(&e)) got.push_back(p->action);
        return false;
    }
};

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
    void down(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Down, p, id); }
    void move(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Move, p, id); }
    void up(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Up, p, id); }
    void tap(wb::Vec2 p, std::uint64_t id = 1) {
        down(p, id);
        up(p, id);
    }
};

struct TapLog {
    std::vector<wb::Vec2> pos;
    explicit TapLog(wb::Signal<const wb::TapGesture&>& s) {
        s.connect([this](const wb::TapGesture& g) { pos.push_back(g.pos); });
    }
    std::size_t count() const { return pos.size(); }
};

struct PanLog {
    std::vector<wb::PanGesture> got;
    explicit PanLog(wb::PanRecognizer& r) {
        r.panned.connect([this](const wb::PanGesture& g) { got.push_back(g); });
    }
    std::vector<GestureState> states() const {
        std::vector<GestureState> s;
        for (const wb::PanGesture& g : got) s.push_back(g.state);
        return s;
    }
};

struct SwipeLog {
    std::vector<wb::SwipeGesture> got;
    explicit SwipeLog(wb::SwipeRecognizer& r) {
        r.swiped.connect([this](const wb::SwipeGesture& g) { got.push_back(g); });
    }
};

// Down at `from`, then `steps` Moves of `step` one frame apart, then the Up where it ended.
void flick(Rig& f, wb::Vec2 from, wb::Vec2 step, int steps) {
    f.down(from);
    wb::Vec2 at = from;
    for (int i = 0; i < steps; ++i) {
        hold(f.ctx, kFrame);
        at = at + step;
        f.move(at);
    }
    f.up(at);
}

}  // namespace

// ---- Double tap ----

TEST_CASE("two taps within the interval and slop double tap at the second Up") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& dt = p.addGesture<wb::DoubleTapRecognizer>();
    TapLog log(dt.doubleTapped);
    f.ctx.update(0);
    f.tap({110, 60});
    CHECK(log.count() == 0);
    hold(f.ctx, 0.1);
    f.down({118, 66});
    CHECK(log.count() == 0);
    f.up({118, 66});
    REQUIRE(log.count() == 1);
    CHECK(log.pos[0] == wb::Vec2{110, 60});
    CHECK(dt.state() == GestureState::Possible);
    hold(f.ctx, 5);
    CHECK(log.count() == 1);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
}

TEST_CASE("a slow second tap, a far second tap and a moved tap do not double tap") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& dt = p.addGesture<wb::DoubleTapRecognizer>();
    TapLog log(dt.doubleTapped);
    f.ctx.update(0);
    SUBCASE("slow") {
        f.tap({110, 60});
        hold(f.ctx, 0.31);
        f.tap({110, 60});
    }
    SUBCASE("far") {
        f.tap({110, 60});
        hold(f.ctx, 0.1);
        f.tap({127, 60});  // 17 units: past doubleTapSlop
    }
    SUBCASE("moved") {
        f.down({110, 60});
        f.move({119, 60});  // 9 units: past touchSlop
        f.up({119, 60});
        hold(f.ctx, 0.1);
        f.tap({110, 60});
    }
    CHECK(log.count() == 0);
    // Nothing is left over: a fresh pair double taps.
    hold(f.ctx, 1);
    f.tap({150, 100});
    hold(f.ctx, 0.1);
    f.tap({150, 100});
    CHECK(log.count() == 1);
}

TEST_CASE("two fingers landing together do not double tap") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& dt = p.addGesture<wb::DoubleTapRecognizer>();
    TapLog log(dt.doubleTapped);
    f.ctx.update(0);
    f.down({110, 60}, 1);
    f.down({114, 60}, 2);  // a second finger cancels it
    f.up({110, 60}, 1);
    f.up({114, 60}, 2);
    CHECK(log.count() == 0);
    hold(f.ctx, 0.1);
    f.tap({110, 60});  // a first tap again
    CHECK(log.count() == 0);
}

TEST_CASE("a double tap on a Button inside the card clicks the Button and not the card") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& b = p.add<wb::Button>("Go");
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    TapLog log(p.addGesture<wb::DoubleTapRecognizer>().doubleTapped);
    f.ctx.update(0);
    const wb::Vec2 c = b.bounds().center();
    f.tap(c);
    hold(f.ctx, 0.1);
    f.tap(c);
    CHECK(clicks == 2);
    CHECK(log.count() == 0);
}

TEST_CASE("with both attached the tap waits for the double-tap deadline") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    wb::TapRecognizer* tap = nullptr;
    wb::DoubleTapRecognizer* dt = nullptr;
    SUBCASE("tap added first") {
        tap = &p.addGesture<wb::TapRecognizer>();
        dt = &p.addGesture<wb::DoubleTapRecognizer>();
    }
    SUBCASE("double tap added first") {
        dt = &p.addGesture<wb::DoubleTapRecognizer>();
        tap = &p.addGesture<wb::TapRecognizer>();
    }
    TapLog taps(tap->tapped);
    TapLog doubles(dt->doubleTapped);
    f.ctx.update(0);
    f.tap({110, 60});
    CHECK(taps.count() == 0);
    hold(f.ctx, 0.29);
    CHECK(taps.count() == 0);
    hold(f.ctx, 0.02);
    REQUIRE(taps.count() == 1);
    CHECK(taps.pos[0] == wb::Vec2{110, 60});
    CHECK(doubles.count() == 0);
    hold(f.ctx, 5);
    CHECK(taps.count() == 1);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
}

TEST_CASE("with both attached a double tap emits no tap") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    TapLog taps(p.addGesture<wb::TapRecognizer>().tapped);
    TapLog doubles(p.addGesture<wb::DoubleTapRecognizer>().doubleTapped);
    f.ctx.update(0);
    f.tap({110, 60});
    hold(f.ctx, 0.1);
    f.tap({112, 62});
    CHECK(doubles.count() == 1);
    CHECK(taps.count() == 0);
    hold(f.ctx, 1);
    CHECK(taps.count() == 0);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    // The next lone tap taps (at the deadline).
    f.tap({110, 60});
    hold(f.ctx, 0.31);
    CHECK(taps.count() == 1);
}

TEST_CASE("a far second tap emits both taps") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    TapLog taps(p.addGesture<wb::TapRecognizer>().tapped);
    TapLog doubles(p.addGesture<wb::DoubleTapRecognizer>().doubleTapped);
    f.ctx.update(0);
    f.tap({110, 60});
    hold(f.ctx, 0.1);
    f.down({200, 150});  // past doubleTapSlop: the first tap fires
    CHECK(taps.count() == 1);
    f.up({200, 150});
    hold(f.ctx, 0.31);
    REQUIRE(taps.count() == 2);
    CHECK(taps.pos[0] == wb::Vec2{110, 60});
    CHECK(taps.pos[1] == wb::Vec2{200, 150});
    CHECK(doubles.count() == 0);
}

TEST_CASE("a pending tap fires when the next touch lands elsewhere") {
    Rig f;
    auto& card = f.panel({100, 50, 100, 100});
    auto& other = f.canvas.add<Probe>();
    place(other, {250, 50, 100, 100});
    auto& tap = card.addGesture<wb::TapRecognizer>();
    card.addGesture<wb::DoubleTapRecognizer>();
    std::vector<std::size_t> otherSawAtTap;
    tap.tapped.connect([&](const wb::TapGesture&) { otherSawAtTap.push_back(other.got.size()); });
    f.ctx.update(0);
    f.tap({110, 60});
    hold(f.ctx, 0.1);
    CHECK(otherSawAtTap.empty());
    f.down({300, 100});
    REQUIRE(otherSawAtTap.size() == 1);
    CHECK(otherSawAtTap[0] == 0);  // before the other widget's Down
    CHECK(other.got == std::vector{A::Down});
    f.up({300, 100});
    hold(f.ctx, 1);
    CHECK(otherSawAtTap.size() == 1);
}

TEST_CASE("without a double tap the tap fires at once") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    auto& sibling = f.panel({250, 50, 100, 100});
    TapLog taps(p.addGesture<wb::TapRecognizer>().tapped);
    sibling.addGesture<wb::DoubleTapRecognizer>();  // across widgets the link is the app's
    f.ctx.update(0);
    f.tap({110, 60});
    CHECK(taps.count() == 1);
}

TEST_CASE("removing the widget while its tap waits emits nothing and cancels the deadline") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    TapLog taps(p.addGesture<wb::TapRecognizer>().tapped);
    TapLog doubles(p.addGesture<wb::DoubleTapRecognizer>().doubleTapped);
    f.ctx.update(0);
    f.tap({110, 60});
    p.remove(wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    hold(f.ctx, 1);
    CHECK(taps.count() == 0);
    CHECK(doubles.count() == 0);
}

TEST_CASE("suspend fails a waiting tap") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    auto& tap = p.addGesture<wb::TapRecognizer>();
    auto& dt = p.addGesture<wb::DoubleTapRecognizer>();
    TapLog taps(tap.tapped);
    TapLog doubles(dt.doubleTapped);
    f.ctx.update(0);
    f.tap({110, 60});
    f.ctx.suspend();
    hold(f.ctx, 1);
    f.ctx.resume();
    hold(f.ctx, 1);
    CHECK(taps.count() == 0);
    CHECK(doubles.count() == 0);
    CHECK(tap.state() == GestureState::Possible);
    CHECK(dt.state() == GestureState::Possible);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
}

// ---- Pan ----

TEST_CASE("a pan begins past the slop and reports translation from the Down and velocity") {
    Rig f;
    auto& p = f.panel({100, 50, 250, 200});
    auto& pan = p.addGesture<wb::PanRecognizer>();
    PanLog log(pan);
    f.ctx.update(0);
    f.down({110, 100});
    f.move({114, 100});
    CHECK(log.got.empty());
    f.move({122, 100});
    REQUIRE(log.got.size() == 1);
    CHECK(log.got[0].state == GestureState::Began);
    CHECK(log.got[0].translation == wb::Vec2{12, 0});
    CHECK(log.got[0].pos == wb::Vec2{122, 100});
    CHECK(log.got[0].pointers == 1);
    f.move({130, 100});
    REQUIRE(log.got.size() == 2);
    CHECK(log.got[1].state == GestureState::Changed);
    CHECK(log.got[1].translation == wb::Vec2{20, 0});
    hold(f.ctx, 0.05);  // a rest that leaves the earlier samples out of the window
    float x = 130;
    for (int i = 0; i < 6; ++i) {
        hold(f.ctx, kFrame);
        x += 10;
        f.move({x, 100});
    }
    f.up({x, 100});
    const wb::PanGesture& last = log.got.back();
    CHECK(last.state == GestureState::Ended);
    CHECK(last.translation == wb::Vec2{80, 0});
    CHECK(last.velocity.x == doctest::Approx(600).epsilon(0.05));
    CHECK(last.velocity.y == doctest::Approx(0));
    CHECK(pan.state() == GestureState::Possible);
}

TEST_CASE("a pan's Ended carries the Up's position in its translation") {
    Rig f;
    auto& p = f.panel({100, 50, 250, 200});
    auto& pan = p.addGesture<wb::PanRecognizer>();
    PanLog log(pan);
    f.ctx.update(0);
    f.down({110, 100});
    f.move({130, 100});
    REQUIRE(log.states() == std::vector{GestureState::Began});
    f.up({150, 110});  // the Up lands away from the last Move
    REQUIRE(log.got.back().state == GestureState::Ended);
    CHECK(log.got.back().translation == wb::Vec2{40, 10});
    CHECK(log.got.back().pos == wb::Vec2{150, 110});
    SUBCASE("and with a second finger that joined the begun pan") {
        pan.setPointers(1, 2);
        f.down({110, 100}, 1);
        f.move({130, 100}, 1);
        REQUIRE(log.got.back().state == GestureState::Began);
        f.down({130, 160}, 2);  // the centroid is {130, 130}: the translation stays {20, 0}
        f.move({134, 100}, 1);  // {132, 130}
        CHECK(log.got.back().translation == wb::Vec2{22, 0});
        CHECK(log.got.back().pos == wb::Vec2{132, 130});
        f.up({134, 100}, 1);
        f.up({140, 160}, 2);  // lifted 10 to the right of where it was
        CHECK(log.got.back().state == GestureState::Ended);
        CHECK(log.got.back().translation == wb::Vec2{32, 0});
        CHECK(log.got.back().pos == wb::Vec2{140, 160});
    }
}

TEST_CASE("setDirections(true, false) ignores a vertical drag") {
    Rig f;
    auto& p = f.panel({100, 50, 250, 200});
    auto& pan = p.addGesture<wb::PanRecognizer>();
    pan.setDirections(true, false);
    PanLog log(pan);
    f.ctx.update(0);
    f.down({150, 100});
    f.move({151, 110});
    f.move({152, 140});
    f.move({160, 160});
    f.up({160, 160});
    CHECK(log.got.empty());
    f.down({150, 100});
    f.move({162, 102});
    CHECK(log.states() == std::vector{GestureState::Began});
    f.up({162, 102});
}

TEST_CASE("setPointers(2, 2) needs two fingers and reports the centroid") {
    Rig f;
    auto& p = f.panel({100, 50, 250, 200});
    auto& pan = p.addGesture<wb::PanRecognizer>();
    pan.setPointers(2, 2);
    PanLog log(pan);
    f.ctx.update(0);
    f.down({110, 100}, 1);
    f.move({125, 100}, 1);
    f.move({140, 100}, 1);
    CHECK(log.got.empty());  // one finger: no pan
    f.down({110, 160}, 2);   // the centroid is now {125, 130}
    f.move({146, 100}, 1);   // {128, 130}: within the slop
    CHECK(log.got.empty());
    f.move({160, 100}, 1);  // {135, 130}
    REQUIRE(log.got.size() == 1);
    CHECK(log.got[0].state == GestureState::Began);
    CHECK(log.got[0].pos == wb::Vec2{135, 130});
    CHECK(log.got[0].translation == wb::Vec2{10, 0});
    CHECK(log.got[0].pointers == 2);
    f.move({130, 160}, 2);  // {145, 130}
    CHECK(log.got.back().state == GestureState::Changed);
    CHECK(log.got.back().translation == wb::Vec2{20, 0});
    f.up({130, 160}, 2);  // fewer than two: it ends
    CHECK(log.got.back().state == GestureState::Ended);
    const std::size_t n = log.got.size();
    f.move({200, 100}, 1);
    f.up({200, 100}, 1);
    CHECK(log.got.size() == n);
    CHECK(pan.state() == GestureState::Possible);
}

TEST_CASE("a second finger fails a possible one-finger pan, a begun one keeps going and ignores it") {
    Rig f;
    auto& p = f.panel({100, 50, 250, 200});
    auto& pan = p.addGesture<wb::PanRecognizer>();
    PanLog log(pan);
    f.ctx.update(0);
    SUBCASE("possible") {
        f.down({110, 100}, 1);
        f.down({200, 100}, 2);
        CHECK(pan.state() == GestureState::Failed);
        f.move({150, 100}, 1);
        f.up({150, 100}, 1);
        f.up({200, 100}, 2);
        CHECK(log.got.empty());
        CHECK(pan.state() == GestureState::Possible);
    }
    SUBCASE("begun") {
        f.down({110, 100}, 1);
        f.move({130, 100}, 1);
        REQUIRE(log.states() == std::vector{GestureState::Began});
        f.down({200, 150}, 2);
        f.move({220, 150}, 2);
        CHECK(log.got.size() == 1);
        CHECK(pan.pointerCount() == 1);
        f.move({140, 100}, 1);
        CHECK(log.got.back().state == GestureState::Changed);
        CHECK(log.got.back().translation == wb::Vec2{30, 0});
        CHECK(log.got.back().pointers == 1);
        f.up({220, 150}, 2);
        CHECK(log.got.size() == 2);
        f.up({140, 100}, 1);
        CHECK(log.got.back().state == GestureState::Ended);
    }
}

TEST_CASE("a mouse-accepting pan pans with button 0 only and a right click still opens the context menu") {
    Rig f;
    auto& p = f.panel({100, 50, 250, 200});
    auto& pan = p.addGesture<wb::PanRecognizer>();
    PanLog log(pan);
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Cut", [] {});
    p.setContextMenu(&menu);
    f.ctx.update(0);
    // Not accepting the mouse: nothing.
    touch(f.ctx, f.win, A::Down, {110, 100}, 0, PointerType::Mouse);
    touch(f.ctx, f.win, A::Move, {150, 100}, 0, PointerType::Mouse);
    touch(f.ctx, f.win, A::Up, {150, 100}, 0, PointerType::Mouse);
    CHECK(log.got.empty());
    pan.setAcceptsMouse(true);
    touch(f.ctx, f.win, A::Down, {110, 100}, 0, PointerType::Mouse);
    touch(f.ctx, f.win, A::Move, {150, 100}, 0, PointerType::Mouse);
    touch(f.ctx, f.win, A::Up, {150, 100}, 0, PointerType::Mouse);
    CHECK(log.states() == std::vector{GestureState::Began, GestureState::Ended});
    // A right-button drag does not pan, and the context menu opens.
    touch(f.ctx, f.win, A::Down, {110, 100}, 0, PointerType::Mouse, 2);
    CHECK(menu.isOpen());
    touch(f.ctx, f.win, A::Move, {150, 100}, 0, PointerType::Mouse, 2);
    touch(f.ctx, f.win, A::Up, {150, 100}, 0, PointerType::Mouse, 2);
    CHECK(log.got.size() == 2);
}

// ---- Swipe ----

TEST_CASE("a fast flick swipes in its dominant direction") {
    Rig f;
    auto& p = f.panel({50, 20, 300, 260});
    auto& sw = p.addGesture<wb::SwipeRecognizer>();
    SwipeLog log(sw);
    f.ctx.update(0);
    SUBCASE("right") {
        flick(f, {100, 150}, {20, 0}, 4);
        REQUIRE(log.got.size() == 1);
        CHECK(log.got[0].direction == wb::SwipeDirection::Right);
        CHECK(log.got[0].velocity.x > 500);
        CHECK(log.got[0].pos == wb::Vec2{100, 150});
    }
    SUBCASE("up, with some sideways travel") {
        flick(f, {200, 250}, {5, -20}, 4);
        REQUIRE(log.got.size() == 1);
        CHECK(log.got[0].direction == wb::SwipeDirection::Up);
        CHECK(log.got[0].velocity.y < -500);
    }
    SUBCASE("left") {
        flick(f, {300, 150}, {-20, 0}, 4);
        REQUIRE(log.got.size() == 1);
        CHECK(log.got[0].direction == wb::SwipeDirection::Left);
    }
    CHECK(sw.state() == GestureState::Possible);
}

TEST_CASE("a slow drag does not swipe") {
    Rig f;
    auto& p = f.panel({50, 20, 300, 260});
    SwipeLog log(p.addGesture<wb::SwipeRecognizer>());
    f.ctx.update(0);
    SUBCASE("slow") { flick(f, {100, 150}, {5, 0}, 10); }   // 300 units/s
    SUBCASE("short") { flick(f, {100, 150}, {12, 0}, 2); }  // fast, 24 units
    SUBCASE("a rest before lifting") {
        f.down({100, 150});
        for (int i = 0; i < 4; ++i) {
            hold(f.ctx, kFrame);
            f.move({120.f + 20.f * static_cast<float>(i), 150});
        }
        hold(f.ctx, 0.2);
        f.up({180, 150});
    }
    CHECK(log.got.empty());
}

TEST_CASE("a disallowed direction does not swipe") {
    Rig f;
    auto& p = f.panel({50, 20, 300, 260});
    auto& sw = p.addGesture<wb::SwipeRecognizer>();
    sw.setDirections(false, true);
    SwipeLog log(sw);
    f.ctx.update(0);
    flick(f, {100, 150}, {20, 0}, 4);
    CHECK(log.got.empty());
    flick(f, {100, 100}, {0, 20}, 4);
    REQUIRE(log.got.size() == 1);
    CHECK(log.got[0].direction == wb::SwipeDirection::Down);
}

TEST_CASE("a pan on the same widget wins over a swipe") {
    Rig f;
    auto& p = f.panel({50, 20, 300, 260});
    SwipeLog swipes(p.addGesture<wb::SwipeRecognizer>());
    PanLog pans(p.addGesture<wb::PanRecognizer>());
    f.ctx.update(0);
    flick(f, {100, 150}, {20, 0}, 4);
    CHECK(swipes.got.empty());
    REQUIRE_FALSE(pans.got.empty());
    CHECK(pans.got.front().state == GestureState::Began);
    CHECK(pans.got.back().state == GestureState::Ended);
    CHECK(pans.got.back().velocity.x > 500);
}
