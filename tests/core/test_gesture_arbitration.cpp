// Arbitration between the recognisers and the built-in touch paths (gesture.hpp, rule 7):
// ScrollArea panning and fling, drag and drop, touch controls and world-screen UI.
#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/gesture.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/touch_controls.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

namespace {

using A = wb::PointerAction;
using wb::GestureState;
using wb::PointerType;

constexpr double kFrame = 1.0 / 60;

void touch(wb::Context& ctx, wb::Window& win, A a, wb::Vec2 p, std::uint64_t id = 1,
           PointerType t = PointerType::Touch, double dt = 0) {
    ctx.queueEvent(win.id(), wb::PointerEvent{a, t, p, 0, id});
    ctx.update(dt);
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
    void down(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Down, p, id); }
    void move(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Move, p, id); }
    void up(wb::Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Up, p, id); }
};

// A vertical ScrollArea filling `host`, holding a 400 x 100 row at the top and a tall filler
// (content 2100 high).
struct Area {
    wb::ScrollArea& area;
    wb::Panel& row;
    wb::Panel& filler;
    explicit Area(wb::Widget& host)
        : area(host.add<wb::ScrollArea>()), row(area.add<wb::Panel>()), filler(area.add<wb::Panel>()) {
        area.layout().stretch = 1;
        row.layout().preferred = wb::Size{400, 100};
        filler.layout().preferred = wb::Size{400, 2000};
    }
};

struct PressLog {
    std::vector<GestureState> states;
    explicit PressLog(wb::LongPressRecognizer& r) {
        r.longPressed.connect([this](const wb::LongPressGesture& g) { states.push_back(g.state); });
    }
    bool began() const { return !states.empty() && states.front() == GestureState::Began; }
};

struct PanLog {
    std::vector<GestureState> states;
    explicit PanLog(wb::PanRecognizer& r) {
        r.panned.connect([this](const wb::PanGesture& g) { states.push_back(g.state); });
    }
    bool began() const { return !states.empty() && states.front() == GestureState::Began; }
};

struct PinchLog {
    std::vector<GestureState> states;
    explicit PinchLog(wb::PinchRecognizer& r) {
        r.pinched.connect([this](const wb::PinchGesture& g) { states.push_back(g.state); });
    }
};

bool dragSource(wb::DragData& d, wb::DragOptions&) {
    d.setText(std::string(wb::kTextFormat), "x");
    return true;
}

}  // namespace

// ---- ScrollArea ----

TEST_CASE("a Slider in a ScrollArea: its touch drag is one edit and nothing pans") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    auto& s = a.row.add<wb::Slider>(0.f, 100.f, 0.f);
    std::vector<std::string> log;
    s.onEditBegun([&] { log.push_back("begin"); });
    s.onEditEnded([&](bool committed) { log.push_back(committed ? "end 1" : "end 0"); });
    f.ctx.update(0);
    const wb::Vec2 c = s.bounds().center();
    f.down(c);
    f.move({c.x + 20, c.y - 40});
    f.move({c.x + 20, c.y - 80});
    CHECK(log == std::vector<std::string>{"begin"});
    f.up({c.x + 20, c.y - 80});
    CHECK(log == std::vector<std::string>{"begin", "end 1"});
    CHECK(a.area.scrollOffset().y == 0);

    SUBCASE("nor after Escape, while the finger is still down") {
        log.clear();
        f.down(c);
        f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Escape, true});
        f.ctx.update(0);
        f.move({c.x, c.y - 40});
        f.move({c.x, c.y - 80});
        f.up({c.x, c.y - 80});
        CHECK(log == std::vector<std::string>{"begin", "end 0"});
        CHECK(a.area.scrollOffset().y == 0);
    }
}

TEST_CASE("a recogniser that takes a Slider's finger commits its edit") {
    Rig f;
    auto& s = f.canvas.add<wb::Slider>(0.f, 100.f, 0.f);
    place(s, {50, 50, 216, 20});
    PressLog press(s.addGesture<wb::LongPressRecognizer>());
    std::vector<std::string> log;
    s.onEditBegun([&] { log.push_back("begin"); });
    s.onEditEnded([&](bool committed) { log.push_back(committed ? "end 1" : "end 0"); });
    f.ctx.update(0);
    f.down(s.bounds().center());
    CHECK(log == std::vector<std::string>{"begin"});
    hold(f.ctx, 1);
    CHECK(press.began());
    CHECK(log == std::vector<std::string>{"begin", "end 1"});
    CHECK_FALSE(s.editing());
    f.up(s.bounds().center());
    CHECK(log.size() == 2);
}

TEST_CASE("a scroll versus a long press: a pan past the slop scrolls and the long press never fires") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    PressLog log(a.row.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    f.down({50, 50});
    f.move({50, 30});
    CHECK(a.area.scrollOffset().y > 0);
    hold(f.ctx, 1);
    CHECK(log.states.empty());
    f.up({50, 30});
    CHECK(log.states.empty());
}

TEST_CASE("a scroll versus a long press: holding still long-presses and the ScrollArea never pans") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    PressLog log(a.row.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    f.down({50, 50});
    hold(f.ctx, 0.6);
    REQUIRE(log.states == std::vector{GestureState::Began});
    for (int i = 1; i <= 4; ++i) touch(f.ctx, f.win, A::Move, {50, 50.f - 40.f * static_cast<float>(i)}, 1,
                                       PointerType::Touch, kFrame);
    CHECK(log.states.size() == 5);
    CHECK(log.states.back() == GestureState::Changed);
    CHECK(a.area.scrollOffset() == wb::Vec2{0, 0});
    touch(f.ctx, f.win, A::Up, {50, -110}, 1, PointerType::Touch, kFrame);
    CHECK(log.states.back() == GestureState::Ended);
    CHECK_FALSE(a.area.flinging());
    hold(f.ctx, 0.5);
    CHECK(a.area.scrollOffset() == wb::Vec2{0, 0});
}

TEST_CASE("a pinch versus a scroll: two fingers on a pinchable child never scroll") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    a.row.layout().preferred = wb::Size{400, 300};
    PinchLog log(a.row.addGesture<wb::PinchRecognizer>());
    f.ctx.update(0);
    f.down({100, 150}, 1);
    f.down({300, 150}, 2);
    // Both fingers move up (as a scroll would) and apart (a pinch).
    for (int i = 1; i <= 4; ++i) {
        const float k = static_cast<float>(i);
        f.move({100 - 10 * k, 150 - 15 * k}, 1);
        f.move({300 + 10 * k, 150 - 15 * k}, 2);
        CHECK(a.area.scrollOffset().y == 0);
    }
    REQUIRE_FALSE(log.states.empty());
    CHECK(log.states.front() == GestureState::Began);
    f.up({340, 90}, 2);
    f.move({50, 40}, 1);
    f.up({50, 40}, 1);
    CHECK(a.area.scrollOffset().y == 0);
    CHECK(log.states.back() == GestureState::Ended);
}

TEST_CASE("a one-finger pan scrolls even with a pinch attached and a late second finger starts no pinch") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    a.row.layout().preferred = wb::Size{400, 300};
    PinchLog log(a.row.addGesture<wb::PinchRecognizer>());
    f.ctx.update(0);
    f.down({100, 200}, 1);
    f.move({100, 180}, 1);
    const float scrolled = a.area.scrollOffset().y;
    CHECK(scrolled > 0);
    f.down({300, 200}, 2);
    f.move({340, 220}, 2);
    f.move({380, 240}, 2);
    f.move({100, 150}, 1);
    CHECK(log.states.empty());
    CHECK(a.area.scrollOffset().y > scrolled);
    f.up({380, 240}, 2);
    f.up({100, 150}, 1);
    CHECK(log.states.empty());
}

TEST_CASE("a double tap versus a tap") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    auto& tap = a.row.addGesture<wb::TapRecognizer>();
    auto& dbl = a.row.addGesture<wb::DoubleTapRecognizer>();
    int taps = 0, doubles = 0;
    tap.tapped.connect([&](const wb::TapGesture&) { ++taps; });
    dbl.doubleTapped.connect([&](const wb::TapGesture&) { ++doubles; });
    f.ctx.update(0);
    SUBCASE("a double tap") {
        f.down({50, 50});
        f.up({50, 50});
        hold(f.ctx, 0.1);
        f.down({52, 50});
        f.up({52, 50});
        CHECK(doubles == 1);
        hold(f.ctx, 1);
        CHECK(taps == 0);
        CHECK(a.area.scrollOffset().y == 0);
    }
    SUBCASE("one tap fires at the deadline") {
        f.down({50, 50});
        f.up({50, 50});
        CHECK(taps == 0);
        hold(f.ctx, 0.31);
        CHECK(taps == 1);
        CHECK(doubles == 0);
    }
    SUBCASE("a tap and drag scrolls only") {
        f.down({50, 80});
        f.move({50, 60});
        f.move({50, 40});
        f.up({50, 40});
        CHECK(a.area.scrollOffset().y > 0);
        hold(f.ctx, 1);
        CHECK(taps == 0);
        CHECK(doubles == 0);
    }
}

TEST_CASE("a gesture inside a ScrollArea inside a touch-controls layer") {
    Rig f;
    f.ctx.setInputFamily(wb::InputFamily::Touch);
    auto& layer = f.canvas.add<wb::TouchControls>();
    place(layer, {0, 0, 400, 300});
    auto& stick = layer.add<wb::VirtualStick>();
    place(stick, {0, 150, 150, 150});
    auto& host = layer.add<wb::Panel>();
    place(host, {200, 0, 200, 300});
    Area a(host);
    PanLog log(a.row.addGesture<wb::PanRecognizer>().setDirections(false, true));
    f.ctx.update(0);
    // Finger 1 drives the stick.
    f.down({75, 225}, 1);
    f.move({105, 225}, 1);
    CHECK(stick.active());
    CHECK(stick.value().x != 0);
    // Finger 2 pans the child vertically: the child's pan wins over its ScrollArea.
    f.down({300, 80}, 2);
    f.move({300, 60}, 2);
    f.move({300, 40}, 2);
    CHECK(log.began());
    CHECK(a.area.scrollOffset().y == 0);
    f.up({300, 40}, 2);
    CHECK(log.states.back() == GestureState::Ended);
    CHECK(stick.active());
    CHECK(stick.value().x != 0);
    CHECK(f.ctx.inputFamily() == wb::InputFamily::Touch);
    f.up({105, 225}, 1);
    CHECK_FALSE(stick.active());
}

TEST_CASE("a second finger cancelling") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    PressLog log(a.row.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    f.down({50, 50}, 1);
    f.down({300, 50}, 2);  // a second finger: the long press fails
    hold(f.ctx, 0.6);
    CHECK(log.states.empty());
    // Finger 1's later Move, within the slop: no pan and no long press.
    f.move({50, 46}, 1);
    CHECK(a.area.scrollOffset().y == 0);
    hold(f.ctx, 0.6);
    CHECK(log.states.empty());
    f.up({300, 50}, 2);
    f.up({50, 46}, 1);
    CHECK(log.states.empty());
    CHECK(a.area.scrollOffset().y == 0);
}

TEST_CASE("a destroyed widget mid-gesture inside a ScrollArea") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    auto& pan = a.row.addGesture<wb::PanRecognizer>().setDirections(false, true);
    int began = 0;
    pan.panned.connect([&](const wb::PanGesture& g) {
        if (g.state == GestureState::Began) {
            ++began;
            a.row.remove(wb::Transition::Immediate);
        }
    });
    f.ctx.update(0);
    f.down({50, 50});
    f.move({50, 30});
    CHECK(began == 1);
    f.ctx.update(0);
    for (int i = 1; i <= 3; ++i) f.move({50, 30.f - 20.f * static_cast<float>(i)});
    CHECK(a.area.scrollOffset().y == 0);
    f.up({50, -30});
    CHECK(a.area.scrollOffset().y == 0);
    // The next pan scrolls.
    f.down({50, 150}, 2);
    f.move({50, 130}, 2);
    f.move({50, 110}, 2);
    CHECK(a.area.scrollOffset().y > 0);
    f.up({50, 110}, 2);
}

TEST_CASE("an inner pan recogniser wins over its ScrollArea") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);  // a page with a map in it
    PanLog log(a.row.addGesture<wb::PanRecognizer>());
    f.ctx.update(0);
    f.down({50, 50});
    f.move({50, 30});  // past both slops at once
    CHECK(log.began());
    CHECK(a.area.scrollOffset().y == 0);
    f.move({50, 0});
    CHECK(a.area.scrollOffset().y == 0);
    f.up({50, 0});
    CHECK(log.states.back() == GestureState::Ended);
}

TEST_CASE("an outer horizontal pan wins when the vertical ScrollArea cannot scroll that way") {
    Rig f;
    auto& pager = f.panel({0, 0, 400, 300});
    PanLog log(pager.addGesture<wb::PanRecognizer>().setDirections(true, false));
    Area a(pager);
    f.ctx.update(0);
    f.down({200, 150});
    f.move({170, 150});
    CHECK(log.began());
    f.move({140, 120});
    CHECK(a.area.scrollOffset().y == 0);
    f.up({140, 120});
    CHECK(log.states.back() == GestureState::Ended);
}

TEST_CASE("a ScrollArea's pan fails an outer recogniser on the same finger") {
    Rig f;
    auto& outer = f.panel({0, 0, 400, 300});
    PanLog log(outer.addGesture<wb::PanRecognizer>().setDirections(false, true));
    Area a(outer);
    f.ctx.update(0);
    f.down({200, 150});
    f.move({200, 130});  // past both slops at once
    CHECK(a.area.scrollOffset().y > 0);
    f.move({200, 100});
    f.up({200, 100});
    CHECK(a.area.scrollOffset().y > 0);
    CHECK(log.states.empty());
}

TEST_CASE("a ScrollArea's pan also takes its turn ahead of a recogniser on the ScrollArea itself") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    PanLog log(a.area.addGesture<wb::PanRecognizer>().setDirections(false, true));
    f.ctx.update(0);
    f.down({200, 150});
    f.move({200, 130});
    CHECK(a.area.scrollOffset().y > 0);
    f.up({200, 130});
    CHECK(log.states.empty());
}

TEST_CASE("a tap that stops a fling reaches only recognisers on the ScrollArea and above") {
    Rig f;
    auto& host = f.panel({0, 0, 400, 300});
    Area a(host);
    a.row.layout().preferred = wb::Size{400, 2000};  // under the finger wherever the fling stops
    int rowTaps = 0, areaTaps = 0;
    a.row.addGesture<wb::TapRecognizer>().tapped.connect([&](const wb::TapGesture&) { ++rowTaps; });
    a.area.addGesture<wb::TapRecognizer>().tapped.connect([&](const wb::TapGesture&) { ++areaTaps; });
    f.ctx.update(0);
    float y = 250;
    touch(f.ctx, f.win, A::Down, {100, y}, 1, PointerType::Touch, 0.01);
    for (int i = 0; i < 5; ++i) {
        y -= 20;
        touch(f.ctx, f.win, A::Move, {100, y}, 1, PointerType::Touch, 0.01);
    }
    touch(f.ctx, f.win, A::Up, {100, y}, 1, PointerType::Touch, 0.01);
    f.ctx.update(0.05);
    REQUIRE(a.area.flinging());
    f.down({100, 150}, 2);
    f.up({100, 150}, 2);
    CHECK_FALSE(a.area.flinging());
    CHECK(rowTaps == 0);
    CHECK(areaTaps == 1);
    // The next tap reaches the row.
    f.down({100, 150}, 3);
    f.up({100, 150}, 3);
    CHECK(areaTaps == 1);
    CHECK(rowTaps == 1);
}

// ---- Drag and drop ----

TEST_CASE("a long press around a touch drag source lets the drag win") {
    Rig f;
    auto& card = f.panel({100, 50, 150, 150});
    PressLog log(card.addGesture<wb::LongPressRecognizer>());
    auto& src = card.add<wb::Panel>();
    src.layout().preferred = wb::Size{60, 60};
    src.setDragSource(dragSource);
    f.ctx.update(0);
    const wb::Vec2 c = src.bounds().center();
    f.down(c);
    hold(f.ctx, 0.6);
    CHECK(log.states.empty());
    f.move({c.x + 20, c.y});
    CHECK(f.ctx.dragActive());
    CHECK(log.states.empty());
    f.up({c.x + 20, c.y});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(log.states.empty());
}

TEST_CASE("a long press on the drag source itself wins and no drag starts") {
    Rig f;
    auto& card = f.panel({100, 50, 150, 150});
    auto& src = card.add<wb::Panel>();
    src.layout().preferred = wb::Size{60, 60};
    src.setDragSource(dragSource);
    PressLog log(src.addGesture<wb::LongPressRecognizer>());
    f.ctx.update(0);
    const wb::Vec2 c = src.bounds().center();
    f.down(c);
    hold(f.ctx, 0.6);
    CHECK(log.states == std::vector{GestureState::Began});
    f.move({c.x + 20, c.y});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(log.states.back() == GestureState::Changed);
    f.up({c.x + 20, c.y});
    CHECK(log.states.back() == GestureState::Ended);
    CHECK_FALSE(f.ctx.dragActive());
}

TEST_CASE("a drag start fails mouse-accepting recognisers on its pointer") {
    Rig f;
    auto& card = f.panel({100, 50, 150, 150});
    auto& pan = card.addGesture<wb::PanRecognizer>();
    pan.setAcceptsMouse(true);
    PanLog log(pan);
    auto& src = card.add<wb::Panel>();
    src.layout().preferred = wb::Size{60, 60};
    src.setDragSource(dragSource);
    f.ctx.update(0);
    const wb::Vec2 c = src.bounds().center();
    touch(f.ctx, f.win, A::Down, c, 0, PointerType::Mouse);
    REQUIRE(pan.pointerCount() == 1);
    touch(f.ctx, f.win, A::Move, {c.x + 20, c.y}, 0, PointerType::Mouse);  // past both thresholds
    REQUIRE(f.ctx.dragActive());
    CHECK(pan.pointerCount() == 0);
    f.ctx.cancelDrag();
    touch(f.ctx, f.win, A::Up, {c.x + 20, c.y}, 0, PointerType::Mouse);
    CHECK(log.states.empty());
}

TEST_CASE("item views keep their touch row drags with a long press on an ancestor") {
    Rig f;
    auto& card = f.panel({0, 0, 400, 300});
    PressLog log(card.addGesture<wb::LongPressRecognizer>());
    auto& list = card.add<wb::ListView>();
    list.layout().stretch = 1;
    std::vector<std::string> text;
    for (int i = 0; i < 40; ++i) text.push_back("Row " + std::to_string(i));
    list.setModel(std::make_shared<wb::StringListModel>(std::move(text)))
        .setRowHeight(20)
        .setSelectionMode(wb::SelectionMode::Single)
        .setDragEnabled(true);
    f.ctx.update(0);
    const wb::Rect r = list.itemRect(3);
    const wb::Vec2 c{r.x + 50, r.y + r.h / 2};
    f.down(c);
    hold(f.ctx, 0.6);
    CHECK(log.states.empty());
    f.move({c.x, c.y + 20});
    CHECK(f.ctx.dragActive());
    CHECK(list.scrollOffset().y == 0);
    f.up({c.x, c.y + 20});
    CHECK(log.states.empty());
}

TEST_CASE("a drag-enabled list inside a horizontal pager keeps its cross-axis row drag") {
    Rig f;
    auto& pager = f.panel({0, 0, 400, 300});
    PanLog log(pager.addGesture<wb::PanRecognizer>().setDirections(true, false));
    auto& list = pager.add<wb::ListView>();
    list.layout().stretch = 1;
    std::vector<std::string> text;
    for (int i = 0; i < 40; ++i) text.push_back("Row " + std::to_string(i));
    list.setModel(std::make_shared<wb::StringListModel>(std::move(text)))
        .setRowHeight(20)
        .setSelectionMode(wb::SelectionMode::Single)
        .setDragEnabled(true);
    f.ctx.update(0);
    const wb::Rect r = list.itemRect(3);
    const wb::Vec2 c{r.x + 50, r.y + r.h / 2};
    f.down(c);
    hold(f.ctx, 0.6);
    f.move({c.x + 20, c.y});  // sideways past both slops: the pager's axis
    CHECK(f.ctx.dragActive());
    CHECK(log.states.empty());
    f.move({c.x + 60, c.y});
    f.up({c.x + 60, c.y});
    CHECK_FALSE(f.ctx.dragActive());
    CHECK(log.states.empty());
    SUBCASE("a quick sideways drag still pages") {
        f.down(c);
        f.move({c.x + 20, c.y});
        CHECK_FALSE(f.ctx.dragActive());
        CHECK(log.began());
        f.up({c.x + 20, c.y});
        CHECK(log.states.back() == GestureState::Ended);
    }
}

// ---- World UI (RF3) ----

TEST_CASE("a world screen's injected pointers drive a pinch and cancelPointers cancels it") {
    wb::Context ctx;
    wb::WorldScreen s(ctx, {.size{200, 100}});
    auto& surface = s.content().add<wb::Canvas>();
    surface.setHitTestVisible(true);
    surface.layout().offsets = {0, 0, 200, 100};
    PinchLog log(surface.addGesture<wb::PinchRecognizer>());
    ctx.update(0);
    s.pointerMove(wb::Vec2{0.4f, 0.5f}, 1, PointerType::Touch);
    s.pointerDown(0, 1);
    s.pointerMove(wb::Vec2{0.6f, 0.5f}, 2, PointerType::Touch);
    s.pointerDown(0, 2);
    ctx.update(0);
    for (int i = 1; i <= 3; ++i) {
        const float k = 0.05f * static_cast<float>(i);
        s.pointerMove(wb::Vec2{0.4f - k, 0.5f}, 1, PointerType::Touch);
        s.pointerMove(wb::Vec2{0.6f + k, 0.5f}, 2, PointerType::Touch);
        ctx.update(0);
    }
    REQUIRE_FALSE(log.states.empty());
    CHECK(log.states.front() == GestureState::Began);
    s.cancelPointers();
    ctx.update(0);
    CHECK(log.states.back() == GestureState::Cancelled);
}
