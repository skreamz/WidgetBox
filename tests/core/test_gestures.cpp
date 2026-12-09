// The recogniser framework (gesture.hpp): the per-window arena's arbitration, tap and long press.
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "gesture_arena.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/gesture.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using A = wb::PointerAction;
using wb::GestureState;
using wb::HapticFeedback;
using wb::PointerType;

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
    explicit TapLog(wb::TapRecognizer& r) {
        r.tapped.connect([this](const wb::TapGesture& g) { pos.push_back(g.pos); });
    }
    std::size_t count() const { return pos.size(); }
};

struct PressLog {
    std::vector<GestureState> states;
    std::vector<wb::Vec2> pos;
    explicit PressLog(wb::LongPressRecognizer& r) {
        r.longPressed.connect([this](const wb::LongPressGesture& g) {
            states.push_back(g.state);
            pos.push_back(g.pos);
        });
    }
};

// A custom recogniser with no slop and no deadline: it recognises at the Up, and records what
// it notifies.
struct Holder final : wb::GestureRecognizer {
    std::vector<GestureState> notified;

protected:
    void pointerUp(const Pointer&) override { recognize(); }
    void notify(GestureState s) override { notified.push_back(s); }
};

// Bubbles its Down (so the recognisers above join) and captures its own press again at every
// Move (old capturer == new capturer).
struct Grabber : wb::Widget {
    int captured = 0;
    Grabber() { setHitTestVisible(true); }
    bool handleEvent(const wb::Event& e) override {
        const auto* p = std::get_if<wb::PointerEvent>(&e);
        if (p && p->action == A::Move && capturePointer(*p)) ++captured;
        return false;
    }
};

bool dragSource(wb::DragData& d, wb::DragOptions&) {
    d.setText(std::string(wb::kTextFormat), "x");
    return true;
}

struct RecordingHaptics : wb::HapticsBackend {
    std::vector<HapticFeedback> performed;
    void perform(HapticFeedback f) override { performed.push_back(f); }
};

}  // namespace

TEST_CASE("a tap emits tapped at the Up in the widget's frame") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    auto& tap = p.addGesture<wb::TapRecognizer>();
    TapLog log(tap);
    f.ctx.update(0);
    CHECK(tap.widget() == &p);
    f.down({110, 60});
    CHECK(log.count() == 0);
    CHECK(tap.pointerCount() == 1);
    // The widget's own frame (mapFromWindow): the window's, as nothing in the chain is
    // transformed (bounds are window-relative).
    CHECK(tap.centroid() == wb::Vec2{110, 60});
    f.up({110, 60});
    REQUIRE(log.count() == 1);
    CHECK(log.pos[0] == wb::Vec2{110, 60});
    CHECK(tap.state() == GestureState::Possible);
    CHECK(tap.pointerCount() == 0);
}

TEST_CASE("a transformed widget's recogniser reports positions in its own frame") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    p.setRenderTransform({.translate = {50, 0}});
    TapLog log(p.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    f.tap({160, 60});  // drawn 50 to the right
    REQUIRE(log.count() == 1);
    CHECK(log.pos[0] == wb::Vec2{110, 60});
    p.setRenderTransform({.scale = {0, 0}});  // singular: never hit, nothing joins
    f.tap({160, 60});
    CHECK(log.count() == 1);
}

TEST_CASE("a movement past the touch slop fails a tap") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    TapLog log(p.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    f.down({110, 60});
    f.move({119, 60});  // 9 units, past the 8-unit slop
    f.up({119, 60});
    CHECK(log.count() == 0);
    f.down({110, 60});
    f.move({117, 60});  // within the slop
    f.up({117, 60});
    CHECK(log.count() == 1);
}

TEST_CASE("the mouse reaches a recogniser only with setAcceptsMouse and only with button 0") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    auto& tap = p.addGesture<wb::TapRecognizer>();
    TapLog log(tap);
    auto& menu = f.win.overlay().add<wb::Menu>();
    menu.addAction("Cut", [] {});
    p.setContextMenu(&menu);
    f.ctx.update(0);
    CHECK_FALSE(tap.acceptsMouse());
    touch(f.ctx, f.win, A::Down, {110, 60}, 0, PointerType::Mouse);
    touch(f.ctx, f.win, A::Up, {110, 60}, 0, PointerType::Mouse);
    CHECK(log.count() == 0);
    tap.setAcceptsMouse(true);
    CHECK(tap.acceptsMouse());
    touch(f.ctx, f.win, A::Down, {110, 60}, 0, PointerType::Mouse);
    touch(f.ctx, f.win, A::Up, {110, 60}, 0, PointerType::Mouse);
    CHECK(log.count() == 1);
    touch(f.ctx, f.win, A::Down, {120, 70}, 0, PointerType::Mouse, 2);
    CHECK(menu.isOpen());
    touch(f.ctx, f.win, A::Up, {120, 70}, 0, PointerType::Mouse, 2);
    CHECK(log.count() == 1);
}

TEST_CASE("a pen taps by default") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    TapLog log(p.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    touch(f.ctx, f.win, A::Down, {110, 60}, 3, PointerType::Pen);
    touch(f.ctx, f.win, A::Up, {110, 60}, 3, PointerType::Pen);
    CHECK(log.count() == 1);
}

TEST_CASE("a long press begins after the setting's delay on the frame clock with a Medium haptic") {
    Rig f;
    RecordingHaptics h;
    f.ctx.setHaptics(&h);
    auto& p = f.panel({100, 50, 100, 100});
    auto& lp = p.addGesture<wb::LongPressRecognizer>();
    PressLog log(lp);
    CHECK(lp.haptic() == HapticFeedback::Medium);
    f.ctx.update(0);
    f.down({110, 60});
    hold(f.ctx, 0.49);
    CHECK(log.states.empty());
    const std::optional<double> next = f.ctx.timeUntilNextTimer();
    REQUIRE(next);
    CHECK(*next == doctest::Approx(0.01));
    hold(f.ctx, 0.02);
    CHECK(log.states == std::vector{GestureState::Began});
    CHECK(log.pos.back() == wb::Vec2{110, 60});
    CHECK(lp.state() == GestureState::Began);
    CHECK(h.performed == std::vector{HapticFeedback::Medium});
    f.move({140, 60});
    CHECK(log.states == std::vector{GestureState::Began, GestureState::Changed});
    CHECK(log.pos.back() == wb::Vec2{140, 60});
    f.up({140, 60});
    CHECK(log.states == std::vector{GestureState::Began, GestureState::Changed, GestureState::Ended});
    CHECK(lp.state() == GestureState::Possible);

    lp.setHaptic(std::nullopt);
    CHECK_FALSE(lp.haptic());
    f.down({110, 60});
    hold(f.ctx, 0.6);
    f.up({110, 60});
    CHECK(log.states.size() == 5);
    CHECK(h.performed.size() == 1);
}

TEST_CASE("a recognised long press cancels the child's press with no click") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 100});
    auto& b = p.add<wb::Button>("OK");
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    PressLog log(p.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    const wb::Vec2 c = b.bounds().center();
    f.down(c);
    CHECK((b.state() & wb::WidgetState::Pressed) != 0);
    hold(f.ctx, 0.6);
    CHECK(log.states == std::vector{GestureState::Began});
    CHECK((b.state() & wb::WidgetState::Pressed) == 0);
    f.up(c);
    CHECK(clicks == 0);
    CHECK(log.states.back() == GestureState::Ended);
    f.tap(c);  // the button still clicks on a quick tap
    CHECK(clicks == 1);
}

TEST_CASE("a tap on a Button inside a tappable card clicks the Button and not the card") {
    Rig f;
    auto& card = f.panel({100, 50, 150, 100});
    auto& b = card.add<wb::Button>("OK");
    int clicks = 0;
    b.onClick([&] { ++clicks; });
    TapLog log(card.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    f.tap(b.bounds().center());
    CHECK(clicks == 1);
    CHECK(log.count() == 0);
}

TEST_CASE("a tap on a Label inside the card taps the card") {
    Rig f;
    auto& card = f.panel({100, 50, 150, 100});
    auto& l = card.add<wb::Label>("Title");
    l.setHitTestVisible(true);
    TapLog log(card.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    f.tap(l.bounds().center());
    CHECK(log.count() == 1);
}

TEST_CASE("a Down consumed by a child reaches no recogniser above it") {
    Rig f;
    auto& p = f.panel({0, 100, 300, 100});
    auto& s = p.add<wb::Slider>(0.f, 10.f, 0.f);
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    TapLog taps(p.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    const wb::Rect r = s.bounds();
    const wb::Vec2 start{r.x + 2, r.y + r.h / 2};
    f.down(start);
    hold(f.ctx, 1);
    f.move({r.x + r.w / 2, start.y});
    f.up({r.x + r.w / 2, start.y});
    CHECK(press.states.empty());
    CHECK(taps.count() == 0);
    CHECK(s.value() > 0);
}

TEST_CASE("innermost first: a child's tap wins over its parent's") {
    Rig f;
    auto& parent = f.panel({100, 50, 150, 150});
    auto& child = parent.add<wb::Panel>();
    child.layout().preferred = wb::Size{50, 50};
    TapLog outer(parent.addGesture<wb::TapRecognizer>());
    TapLog inner(child.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    f.tap(child.bounds().center());
    CHECK(inner.count() == 1);
    CHECK(outer.count() == 0);
}

TEST_CASE("requireToFail makes the parent's tap wait for the child's long press") {
    Rig f;
    auto& parent = f.panel({100, 50, 150, 150});
    auto& child = parent.add<wb::Panel>();
    child.layout().preferred = wb::Size{50, 50};
    auto& tap = parent.addGesture<wb::TapRecognizer>();
    auto& lp = child.addGesture<wb::LongPressRecognizer>();
    tap.requireToFail(lp);
    TapLog taps(tap);
    PressLog press(lp);
    f.ctx.update(0);
    const wb::Vec2 c = child.bounds().center();
    f.down(c);
    hold(f.ctx, 0.1);
    f.up(c);  // the long press fails at the Up and the tap fires in the same update
    CHECK(taps.count() == 1);
    CHECK(press.states.empty());
    f.down(c);
    hold(f.ctx, 0.6);
    CHECK(press.states == std::vector{GestureState::Began});
    f.up(c);
    CHECK(taps.count() == 1);
    CHECK(press.states.back() == GestureState::Ended);
}

TEST_CASE("requireToFail works whichever recogniser is offered first") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& tap = p.addGesture<wb::TapRecognizer>();  // attached first: offered the Up first
    auto& lp = p.addGesture<wb::LongPressRecognizer>();
    tap.requireToFail(lp);
    TapLog taps(tap);
    f.ctx.update(0);
    f.tap({120, 70});
    CHECK(taps.count() == 1);
    CHECK(tap.state() == GestureState::Possible);
    hold(f.ctx, 5);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
}

TEST_CASE("recognizeWith lets two recognisers win one finger") {
    Rig f;
    auto& parent = f.panel({100, 50, 150, 150});
    auto& child = parent.add<wb::Panel>();
    child.layout().preferred = wb::Size{50, 50};
    auto& outer = parent.addGesture<wb::LongPressRecognizer>();
    auto& inner = child.addGesture<wb::LongPressRecognizer>();
    inner.recognizeWith(outer);
    PressLog a(outer), b(inner);
    f.ctx.update(0);
    const wb::Vec2 c = child.bounds().center();
    f.down(c);
    hold(f.ctx, 0.6);
    CHECK(a.states == std::vector{GestureState::Began});
    CHECK(b.states == std::vector{GestureState::Began});
    f.up(c);
    CHECK(a.states.back() == GestureState::Ended);
    CHECK(b.states.back() == GestureState::Ended);

    SUBCASE("unlinked, only the inner one wins") {
        Rig g;
        auto& gp = g.panel({100, 50, 150, 150});
        auto& gc = gp.add<wb::Panel>();
        gc.layout().preferred = wb::Size{50, 50};
        PressLog ga(gp.addGesture<wb::LongPressRecognizer>());
        PressLog gb(gc.addGesture<wb::LongPressRecognizer>());
        g.ctx.update(0);
        g.down(gc.bounds().center());
        hold(g.ctx, 0.6);
        CHECK(ga.states.empty());
        CHECK(gb.states == std::vector{GestureState::Began});
        g.up(gc.bounds().center());
    }
}

TEST_CASE("a second finger fails a one-finger recogniser that has not won") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    TapLog taps(p.addGesture<wb::TapRecognizer>());
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    f.down({110, 60}, 1);
    f.down({150, 100}, 2);
    hold(f.ctx, 1);
    f.up({110, 60}, 1);
    f.up({150, 100}, 2);
    CHECK(taps.count() == 0);
    CHECK(press.states.empty());
    f.tap({110, 60}, 3);  // reset: the next sequence taps
    CHECK(taps.count() == 1);
}

TEST_CASE("a won long press ignores a second finger") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& lp = p.addGesture<wb::LongPressRecognizer>();
    PressLog press(lp);
    f.ctx.update(0);
    f.down({110, 60}, 1);
    hold(f.ctx, 0.6);
    REQUIRE(press.states == std::vector{GestureState::Began});
    f.down({150, 100}, 2);
    CHECK(lp.pointerCount() == 1);
    f.move({160, 100}, 2);
    f.move({170, 100}, 2);
    CHECK(press.states == std::vector{GestureState::Began});
    f.up({170, 100}, 2);
    CHECK(press.states == std::vector{GestureState::Began});
    f.up({110, 60}, 1);
    CHECK(press.states == std::vector{GestureState::Began, GestureState::Ended});
}

TEST_CASE("a disabled recogniser takes part in nothing") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& tap = p.addGesture<wb::TapRecognizer>();
    auto& lp = p.addGesture<wb::LongPressRecognizer>();
    TapLog taps(tap);
    PressLog press(lp);
    lp.setEnabled(false);
    CHECK_FALSE(lp.enabled());
    f.ctx.update(0);
    f.down({110, 60});
    CHECK(lp.pointerCount() == 0);
    hold(f.ctx, 0.6);
    f.up({110, 60});
    CHECK(press.states.empty());
    CHECK(taps.count() == 1);  // the long press did not win the finger
    tap.setEnabled(false);
    f.tap({110, 60});
    CHECK(taps.count() == 1);
    SUBCASE("disabled mid gesture it fails at once") {
        tap.setEnabled(true);
        f.down({110, 60});
        tap.setEnabled(false);
        f.up({110, 60});
        CHECK(taps.count() == 1);
    }
}

TEST_CASE("removing the widget from its own handler is safe") {
    SUBCASE("tapped") {
        Rig f;
        auto& p = f.panel({100, 50, 100, 100});
        auto& b = f.canvas.add<wb::Button>("Other");
        place(b, {250, 50, 100, 40});
        int clicks = 0;
        b.onClick([&] { ++clicks; });
        auto& tap = p.addGesture<wb::TapRecognizer>();
        int taps = 0;
        tap.tapped.connect([&](const wb::TapGesture&) {
            ++taps;
            p.remove(wb::Transition::Immediate);
        });
        f.ctx.update(0);
        f.tap({110, 60});
        CHECK(taps == 1);
        CHECK(f.canvas.children().size() == 1);
        f.tap({110, 60});
        CHECK(taps == 1);
        f.tap({260, 60});
        CHECK(clicks == 1);
    }
    SUBCASE("longPressed Began") {
        Rig f;
        auto& p = f.panel({100, 50, 100, 100});
        auto& b = f.canvas.add<wb::Button>("Other");
        place(b, {250, 50, 100, 40});
        int clicks = 0;
        b.onClick([&] { ++clicks; });
        auto& lp = p.addGesture<wb::LongPressRecognizer>();
        std::vector<GestureState> states;
        lp.longPressed.connect([&](const wb::LongPressGesture& g) {
            states.push_back(g.state);
            if (g.state == GestureState::Began) p.remove(wb::Transition::Immediate);
        });
        f.ctx.update(0);
        f.down({110, 60});
        hold(f.ctx, 0.6);
        CHECK(states == std::vector{GestureState::Began});
        CHECK(f.canvas.children().size() == 1);
        f.move({130, 60});
        f.up({130, 60});
        CHECK(states == std::vector{GestureState::Began});
        f.tap({260, 60});
        CHECK(clicks == 1);
        hold(f.ctx, 5);
        CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    }
}

TEST_CASE("removing the recogniser from its own handler is safe") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    auto& tap = p.addGesture<wb::TapRecognizer>();
    int taps = 0;
    tap.tapped.connect([&](const wb::TapGesture&) {
        ++taps;
        p.removeGesture(tap);
    });
    f.ctx.update(0);
    REQUIRE(p.gestures().size() == 1);
    f.tap({110, 60});
    CHECK(taps == 1);
    CHECK(p.gestures().empty());
    f.tap({110, 60});
    CHECK(taps == 1);

    SUBCASE("outside a dispatch it goes at once, and a stranger's is ignored") {
        auto& q = f.panel({250, 50, 100, 100});
        auto& lp = q.addGesture<wb::LongPressRecognizer>();
        p.removeGesture(lp);  // not p's
        CHECK(q.gestures().size() == 1);
        q.removeGesture(lp);
        CHECK(q.gestures().empty());
        CHECK_THROWS_AS(q.addGesture(std::unique_ptr<wb::GestureRecognizer>{}), std::invalid_argument);
    }
    SUBCASE("mid long press it stops silently") {
        auto& lp = p.addGesture<wb::LongPressRecognizer>();
        PressLog press(lp);
        f.down({110, 60});
        p.removeGesture(lp);
        hold(f.ctx, 0.6);
        f.up({110, 60});
        CHECK(press.states.empty());
        hold(f.ctx, 5);
        CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    }
}

TEST_CASE("a destroyed widget mid long press emits nothing and its finger's Up is ignored") {
    Rig f;
    auto& probe = f.canvas.add<Probe>();
    place(probe, {50, 20, 300, 250});
    auto& p = probe.add<wb::Panel>();
    place(p, {50, 30, 100, 100});
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    const wb::Vec2 c = p.bounds().center();
    f.down(c);
    probe.got.clear();
    f.ctx.addTimer(0.2, [&] { p.remove(wb::Transition::Immediate); });
    hold(f.ctx, 0.3);
    hold(f.ctx, 0.5);
    CHECK(press.states.empty());
    f.up(c);
    CHECK(probe.got.empty());
    hold(f.ctx, 5);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
}

TEST_CASE("a down for a pointer id already tracked cancels the stale sequence first") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    f.down({110, 60}, 0);
    hold(f.ctx, 0.6);
    REQUIRE(press.states == std::vector{GestureState::Began});
    f.down({200, 150}, 0);  // no Up for the first
    CHECK(press.states == std::vector{GestureState::Began, GestureState::Cancelled});
    hold(f.ctx, 0.6);
    CHECK(press.states ==
          std::vector{GestureState::Began, GestureState::Cancelled, GestureState::Began});
    CHECK(press.pos.back() == wb::Vec2{200, 150});
    f.up({200, 150}, 0);
    CHECK(press.states.back() == GestureState::Ended);
}

TEST_CASE("a platform Cancel cancels a begun recogniser and fails the others") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    TapLog taps(p.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    f.down({110, 60});
    touch(f.ctx, f.win, A::Cancel, {110, 60});
    hold(f.ctx, 0.6);
    CHECK(press.states.empty());
    f.down({110, 60});
    hold(f.ctx, 0.6);
    touch(f.ctx, f.win, A::Cancel, {110, 60});
    CHECK(press.states == std::vector{GestureState::Began, GestureState::Cancelled});
    CHECK(taps.count() == 0);
}

TEST_CASE("suspend cancels tracked gestures and pending deadlines") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& lp = p.addGesture<wb::LongPressRecognizer>();
    PressLog press(lp);
    TapLog taps(p.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    f.down({110, 60});
    f.ctx.suspend();
    hold(f.ctx, 1);
    f.ctx.resume();
    f.up({110, 60});
    CHECK(press.states.empty());
    CHECK(taps.count() == 0);
    hold(f.ctx, 5);  // style transitions settle
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    SUBCASE("a begun one is cancelled") {
        f.down({110, 60});
        hold(f.ctx, 0.6);
        f.ctx.suspend();
        CHECK(press.states == std::vector{GestureState::Began, GestureState::Cancelled});
        f.ctx.resume();
        f.up({110, 60});
        CHECK(press.states.size() == 2);
        CHECK(lp.state() == GestureState::Possible);
    }
}

TEST_CASE("suspend cancels a settle scheduled for a waiter whose blocker was hidden") {
    Rig f;
    auto& parent = f.panel({100, 50, 150, 150});
    auto& child = parent.add<wb::Panel>();
    child.layout().preferred = wb::Size{50, 50};
    auto& tap = parent.addGesture<wb::TapRecognizer>();
    auto& dbl = child.addGesture<wb::DoubleTapRecognizer>();
    tap.requireToFail(dbl);
    TapLog taps(tap);
    f.ctx.update(0);
    const wb::Vec2 c = child.bounds().center();
    f.tap(c);  // the double tap waits for a second tap, the tap waits for the double tap
    REQUIRE(taps.count() == 0);
    child.setVisible(false);  // the double tap stops silently: the tap settles in the next update
    REQUIRE(f.ctx.timeUntilNextTimer() == std::optional<double>{0.0});
    f.ctx.suspend();
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
    f.ctx.update(0);
    CHECK(taps.count() == 0);
    f.ctx.resume();
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("suspend forgets every tracked pointer, won ones too") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& lp = p.addGesture<wb::LongPressRecognizer>();
    PressLog press(lp);
    auto& other = f.panel({300, 50, 80, 80});
    auto& otherLp = other.addGesture<wb::LongPressRecognizer>();
    PressLog otherPress(otherLp);
    f.ctx.update(0);
    f.down({110, 60}, 1);
    hold(f.ctx, 0.6);
    REQUIRE(press.states == std::vector{GestureState::Began});
    f.down({310, 60}, 2);  // not yet won
    f.ctx.suspend();
    const wb::detail::GestureArena* arena = wb::TestAccess::gestureArena(f.win);
    REQUIRE(arena);
    CHECK_FALSE(arena->tracking());
    f.ctx.resume();
    // The old fingers' later events reach no recogniser.
    f.move({140, 60}, 1);
    f.up({140, 60}, 1);
    hold(f.ctx, 0.6);
    f.up({310, 60}, 2);
    CHECK(press.states == std::vector{GestureState::Began, GestureState::Cancelled});
    CHECK(otherPress.states.empty());
    CHECK(lp.state() == GestureState::Possible);
    CHECK(otherLp.state() == GestureState::Possible);
    CHECK_FALSE(arena->tracking());
    CHECK_FALSE(f.ctx.timeUntilNextTimer());
}

TEST_CASE("a modal pushed mid long press stops it silently") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    auto& dlg = f.panel({250, 50, 100, 100});
    TapLog taps(dlg.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    f.down({110, 60});
    hold(f.ctx, 0.2);
    f.win.pushModal(dlg);
    hold(f.ctx, 0.5);
    CHECK(press.states.empty());
    f.up({110, 60});
    CHECK(press.states.empty());
    f.tap({260, 60});
    CHECK(taps.count() == 1);
}

TEST_CASE("hiding, disabling or moving the widget mid gesture stops it silently") {
    Rig f;
    auto& other = f.ctx.createWindow({.size = {200, 200}});
    auto& p = f.panel({100, 50, 100, 100});
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    auto& fresh = f.panel({250, 50, 100, 100});
    TapLog taps(fresh.addGesture<wb::TapRecognizer>());
    f.ctx.update(0);
    f.down({110, 60});
    hold(f.ctx, 0.2);
    SUBCASE("hidden") { p.setVisible(false); }
    SUBCASE("disabled") { p.setEnabled(false); }
    SUBCASE("moved to another window") { CHECK(p.moveTo(other.root())); }
    hold(f.ctx, 0.5);
    CHECK(press.states.empty());
    f.up({110, 60});
    CHECK(press.states.empty());
    f.tap({260, 60});
    CHECK(taps.count() == 1);
    hold(f.ctx, 5);  // style transitions settle
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
}

TEST_CASE("a hidden begun long press emits nothing more and its finger is ignored until its Up") {
    Rig f;
    auto& probe = f.canvas.add<Probe>();
    place(probe, {50, 20, 300, 250});
    auto& p = probe.add<wb::Panel>();
    place(p, {50, 30, 100, 100});
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    const wb::Vec2 c = p.bounds().center();
    f.down(c);
    hold(f.ctx, 0.6);
    REQUIRE(press.states == std::vector{GestureState::Began});
    p.setVisible(false);
    probe.got.clear();
    f.move({c.x + 10, c.y});
    f.up({c.x + 10, c.y});
    CHECK(press.states == std::vector{GestureState::Began});
    CHECK(probe.got.empty());
    f.down(c);  // the next Down routes as usual
    CHECK(probe.got == std::vector{A::Down});
    f.up(c);
}

TEST_CASE("a non-finite pointer position fails the recogniser and never emits NaN") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    TapLog taps(p.addGesture<wb::TapRecognizer>());
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    f.down({110, 60});
    f.move({nan, 60});
    hold(f.ctx, 0.6);
    f.up({110, 60});
    CHECK(taps.count() == 0);
    CHECK(press.states.empty());
    f.down({110, 60});
    hold(f.ctx, 0.6);
    f.move({110, nan});
    f.up({110, 60});
    CHECK(press.states == std::vector{GestureState::Began, GestureState::Cancelled});
    for (const wb::Vec2 v : press.pos) CHECK((std::isfinite(v.x) && std::isfinite(v.y)));
}

TEST_CASE("no recogniser on the path creates no arena") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    auto& q = f.panel({250, 50, 100, 100});
    q.addGesture<wb::TapRecognizer>();
    f.ctx.update(0);
    f.down({110, 60});
    f.move({120, 70});
    f.up({120, 70});
    CHECK_FALSE(wb::TestAccess::hasGestureArena(f.win));
    CHECK(p.gestures().empty());
    f.tap({260, 60});
    CHECK(wb::TestAccess::hasGestureArena(f.win));
}

TEST_CASE("an idle recogniser schedules nothing") {
    Rig f;
    auto& p = f.panel({100, 50, 100, 100});
    p.addGesture<wb::TapRecognizer>();
    p.addGesture<wb::LongPressRecognizer>();
    f.ctx.update(0);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    f.tap({110, 60});
    hold(f.ctx, 5);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
    f.down({110, 60});
    hold(f.ctx, 0.7);
    f.up({110, 60});
    hold(f.ctx, 5);
    CHECK(f.ctx.timeUntilNextTimer() == std::nullopt);
}

TEST_CASE("a capturer re-capturing a tracked pointer claims it") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& holder = p.addGesture<Holder>();
    PressLog press(p.addGesture<wb::LongPressRecognizer>());
    auto& g = p.add<Grabber>();
    g.layout().preferred = wb::Size{50, 50};
    f.ctx.update(0);
    const wb::Vec2 c = g.bounds().center();
    f.down(c);
    REQUIRE(holder.pointerCount() == 1);
    f.move({c.x + 3, c.y});  // within the slop: only the claim fails them
    CHECK(g.captured == 1);
    CHECK(holder.pointerCount() == 0);
    hold(f.ctx, 0.6);
    f.up({c.x + 3, c.y});
    CHECK(press.states.empty());
    CHECK(holder.notified.empty());
    f.down(c);  // a fresh sequence joins again
    CHECK(holder.pointerCount() == 1);
    f.up(c);
    CHECK(holder.notified == std::vector{GestureState::Ended});
}

TEST_CASE("a ScrollArea taking the pan from a child claims the pointer") {
    Rig f;
    auto& p = f.panel({0, 0, 400, 300});
    auto& holder = p.addGesture<Holder>();
    auto& area = p.add<wb::ScrollArea>();
    area.layout().stretch = 1;
    area.add<wb::Panel>().layout().preferred = wb::Size{100, 2000};
    f.ctx.update(0);
    const wb::Vec2 c{50, 150};
    f.down(c);
    REQUIRE(holder.pointerCount() == 1);
    f.move({c.x, c.y - 20});
    f.move({c.x, c.y - 40});
    CHECK(area.scrollOffset().y > 0);
    CHECK(holder.pointerCount() == 0);
    f.up({c.x, c.y - 40});
    CHECK(holder.notified.empty());
}

TEST_CASE("a touch drag start claims the pointer") {
    Rig f;
    auto& p = f.panel({100, 50, 150, 150});
    auto& holder = p.addGesture<Holder>();
    auto& src = p.add<wb::Panel>();
    src.layout().preferred = wb::Size{60, 60};
    src.setDragSource(dragSource);
    f.ctx.update(0);
    const wb::Vec2 c = src.bounds().center();
    f.down(c);
    REQUIRE(holder.pointerCount() == 1);
    hold(f.ctx, 0.6);
    f.move({c.x + 20, c.y});
    REQUIRE(f.ctx.dragActive());
    CHECK(holder.pointerCount() == 0);
    CHECK(holder.state() == GestureState::Possible);
    f.ctx.cancelDrag();
    f.up({c.x + 20, c.y});
    CHECK(holder.notified.empty());
}
