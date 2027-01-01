// TestDriver's fingers (tap, longPress, swipe, pinch) and gamepads, against real widgets.
#include "widgetbox/test_driver.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/dialog.hpp"
#include "widgetbox/gesture.hpp"
#include "widgetbox/gesture_settings.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/table_view.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/text_edit.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::GestureState;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::TestDriver;
using wb::TestDriverError;
using wb::TestTarget;
using wb::Vec2;

void place(wb::Widget& w, Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

// A 400 x 300 window (platform units) filled by a Canvas, and its driver.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    TestDriver ui;

    explicit Fixture(float userScale = 1)
        : win(ctx.createWindow({.size = {400, 300}})), canvas(win.root().add<wb::Canvas>()), ui(win) {
        ctx.setAppleModifiers(false);
        ctx.setUserScale(userScale);
        ctx.update(0);
    }
    template <class T, class... Args>
    T& add(Rect r, Args&&... args) {
        T& w = canvas.add<T>(std::forward<Args>(args)...);
        place(w, r);
        return w;
    }
    wb::Button& button(std::string text, Rect r, int& clicks) {
        auto& b = add<wb::Button>(r, std::move(text));
        b.onClick([&clicks] { ++clicks; });
        return b;
    }
};

// What the call threw, or "" when it threw nothing.
std::string errorOf(const std::function<void()>& call) {
    try {
        call();
    } catch (const TestDriverError& e) {
        return e.what();
    }
    return {};
}

bool has(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

// Records the pointer events it gets, and may run something at one of them.
struct Recorder : wb::Widget {
    std::vector<wb::PointerEvent> pointers;
    std::function<void(const wb::PointerEvent&)> then;
    bool focusable() const override { return true; }
    bool handleEvent(const wb::Event& e) override {
        const auto* p = std::get_if<wb::PointerEvent>(&e);
        if (!p) return false;
        pointers.push_back(*p);
        if (then) then(*p);
        return true;
    }
    int count(PointerAction a) const {
        return static_cast<int>(std::ranges::count_if(pointers, [&](const auto& p) { return p.action == a; }));
    }
    // The fingers that came down here and have not gone up.
    int held() const { return count(PointerAction::Down) - count(PointerAction::Up) - count(PointerAction::Cancel); }
};

// A 200 x 200 ScrollArea at (0, 0) with 100 Buttons 40 high that count their clicks.
struct Scrolled : Fixture {
    wb::ScrollArea& area;
    std::vector<wb::Button*> buttons;
    int clicks = 0;

    Scrolled() : area(add<wb::ScrollArea>({0, 0, 200, 200})) {
        for (int i = 0; i < 100; ++i) {
            auto& b = area.add<wb::Button>("b" + std::to_string(i));
            b.layout().preferred.h = 40;
            b.onClick([this] { ++clicks; });
            buttons.push_back(&b);
        }
        ctx.update(0);
    }
};

void setLongPress(wb::Context& ctx, double seconds) {
    wb::GestureSettings g = ctx.gestureSettings();
    g.longPressSeconds = seconds;
    ctx.setGestureSettings(g);
}

}  // namespace

TEST_CASE("test driver taps") {
    SUBCASE("a button, at every zoom") {
        for (const float zoom : {1.f, 1.5f}) {
            CAPTURE(zoom);
            Fixture f(zoom);
            int clicks = 0;
            auto& b = f.button("Save", {20, 20, 80, 30}, clicks);
            f.ui.tap(b);
            CHECK(clicks == 1);
            CHECK(f.ctx.time() == 0);
            CHECK(f.ctx.inputFamily() == wb::InputFamily::Touch);
            CHECK_FALSE(b.state().has(wb::WidgetState::Pressed));
            f.ui.tap(Vec2{60, 35});
            f.ui.tap(f.ui.find("Save"));
            CHECK(clicks == 3);
        }
    }
    SUBCASE("with a finger of its own and no mouse") {
        Fixture f;
        auto& r = f.add<Recorder>({10, 10, 100, 50});
        f.ui.tap(r);
        REQUIRE(r.pointers.size() == 2);
        CHECK(r.pointers[0].action == PointerAction::Down);
        CHECK(r.pointers[1].action == PointerAction::Up);
        for (const wb::PointerEvent& p : r.pointers) {
            CHECK(p.type == PointerType::Touch);
            CHECK(p.pointerId != 0);
            CHECK(p.pos == Vec2{60, 35});
        }
    }
    SUBCASE("two are not a double tap") {
        for (const double apart : {0.3, 0.8}) {
            CAPTURE(apart);
            Fixture f;
            wb::GestureSettings g;
            g.doubleTapSeconds = apart;
            f.ctx.setGestureSettings(g);
            auto& card = f.add<wb::Panel>({10, 10, 200, 100});
            int taps = 0, doubles = 0;
            card.addGesture<wb::TapRecognizer>().tapped.connect([&](const wb::TapGesture&) { ++taps; });
            card.addGesture<wb::DoubleTapRecognizer>().doubleTapped.connect([&](const wb::TapGesture&) { ++doubles; });
            f.ui.tap(card);
            CHECK(f.ctx.time() == 0);
            f.ui.tap(card);
            CHECK(f.ctx.time() > apart);
            CHECK(f.ctx.time() < apart + 0.05);
            f.ui.wait(apart);
            CHECK(taps == 2);
            CHECK(doubles == 0);
            f.ui.tap(Vec2{30, 30});
            f.ui.tap(Vec2{180, 90});
            f.ui.wait(apart);
            CHECK(taps == 4);
            CHECK(doubles == 0);
        }
    }
    SUBCASE("two apart, on something enlarged") {
        // The recogniser measures in its widget's own units.
        for (const float scale : {1.f, 1.5f, 3.f}) {
            CAPTURE(scale);
            Fixture f;
            auto& card = f.add<wb::Panel>({100, 100, 60, 60});
            card.setRenderTransform({.scale = {scale, scale}});
            int doubles = 0;
            card.addGesture<wb::DoubleTapRecognizer>().doubleTapped.connect([&](const wb::TapGesture&) { ++doubles; });
            f.ctx.update(0);
            f.ui.tap(Vec2{110, 130});
            f.ui.tap(Vec2{130, 130});
            CHECK(doubles == 0);
        }
    }
    SUBCASE("two on something that the first enlarges") {
        Fixture f;
        auto& card = f.add<wb::Panel>({100, 100, 60, 60});
        int doubles = 0;
        card.addGesture<wb::DoubleTapRecognizer>().doubleTapped.connect([&](const wb::TapGesture&) { ++doubles; });
        f.ctx.update(0);
        f.ui.tap(Vec2{110, 130});
        card.setRenderTransform({.scale = {3, 3}});
        f.ui.tap(Vec2{70, 130});  // the same place on the card
        CHECK(doubles == 0);
    }
    SUBCASE("two buttons take no time") {
        Fixture f;
        int clicks = 0;
        auto& a = f.button("One", {20, 20, 80, 30}, clicks);
        auto& b = f.button("Two", {20, 70, 80, 30}, clicks);
        f.ui.tap(a);
        f.ui.tap(b);
        CHECK(clicks == 2);
        CHECK(f.ctx.time() == 0);
    }
    SUBCASE("nor a long press and a tap") {
        Fixture f;
        auto& card = f.add<wb::Panel>({10, 10, 200, 100});
        int doubles = 0;
        card.addGesture<wb::DoubleTapRecognizer>().doubleTapped.connect([&](const wb::TapGesture&) { ++doubles; });
        f.ui.longPress(card);
        f.ui.tap(card);
        f.ui.longPress(card);
        CHECK(doubles == 0);
    }
    SUBCASE("nor in a field") {
        Fixture f;
        auto& field = f.add<wb::TextField>({10, 10, 300, 30});
        field.setText("alpha beta gamma");
        int doubles = 0;
        field.doubleClicked.connect([&](Vec2) { ++doubles; });
        f.ui.tap(field);
        CHECK(f.win.focusedWidget() == &field);
        f.ui.tap(field);
        CHECK(doubles == 0);
        CHECK(field.selectedText().empty());
    }
    SUBCASE("scrolls to its target") {
        Scrolled f;
        f.ui.tap(*f.buttons[60]);
        CHECK(f.clicks == 1);
        CHECK(f.area.scrollOffset().y > 0);
    }
    SUBCASE("under a scroll bar, which takes the mouse only") {
        Fixture f;
        auto& area = f.add<wb::ScrollArea>({0, 0, 200, 200});
        auto& page = area.add<wb::Canvas>();
        page.layout().preferred.h = 1000;
        auto& b = page.add<wb::Button>("");
        b.setAccessibleName("Edge");
        int clicks = 0;
        b.onClick([&] { ++clicks; });
        place(b, {190, 50, 10, 30});
        f.ctx.update(0);
        CHECK(errorOf([&] { f.ui.click(b); }) == "Edge is covered by ScrollArea");
        f.ui.tap(b);
        CHECK(clicks == 1);
    }
    SUBCASE("a column header, whose edges are wider for a finger") {
        Fixture f;
        auto& table = f.add<wb::TableView>({10, 10, 300, 200});
        for (int c = 0; c < 8; ++c) table.addColumn({.title = "Column " + std::to_string(c), .width = 60});
        table.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"a", "b"}));
        int resized = 0, tapped = 0;
        table.columnResized.connect([&](std::size_t) { ++resized; });
        for (int step = 0; step < 40; ++step) {
            for (std::size_t c = 0; c < 8; ++c) {
                CAPTURE(step);
                CAPTURE(c);
                table.setSort(0, wb::SortOrder::Unsorted);
                table.body().setScrollOffset({static_cast<float>(step) * 4.5f, 0});
                f.ctx.update(0);
                const std::string error = errorOf([&] { f.ui.tap(f.ui.find("Column " + std::to_string(c))); });
                if (error.empty()) CHECK(table.sortColumn() == std::optional<std::size_t>(c));
                else CHECK_FALSE(table.sortColumn());
                tapped += error.empty();
            }
        }
        CHECK(resized == 0);
        CHECK(tapped > 120);
    }
    SUBCASE("beside a button in a row") {
        Fixture f;
        auto& list = f.add<wb::ListView>({10, 10, 300, 200});
        int deleted = 0;
        list.setDelegate({.create = [&](wb::ViewItem& item) -> wb::Widget& {
                              auto& row = item.add<wb::Canvas>();
                              auto& b = row.add<wb::Button>("Delete");
                              place(b, {120, 0, 60, 24});
                              b.onClick([&] { ++deleted; });
                              return row;
                          },
                          .bind = {}});
        list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"One", "Two"}));
        f.ctx.update(0);
        f.ui.tap(f.ui.find("Two"));
        CHECK(deleted == 0);
        CHECK(list.current() == std::optional<wb::ItemKey>(1));
    }
}

TEST_CASE("test driver touches a found row that changes") {
    // Something in the row that says it can be activated only from its second description on, or at
    // every second one.
    struct Shifty : wb::Panel {
        bool always = false;
        mutable int asked = 0;
        void describeAccessibility(wb::AccessInfo& out) const override {
            Panel::describeAccessibility(out);
            ++asked;
            if (always ? asked % 2 == 0 : asked >= 2) out.actions.add(wb::AccessAction::Activate);
        }
    };
    Fixture f;
    auto& list = f.add<wb::ListView>({10, 10, 300, 200});
    Shifty* shifty = nullptr;
    list.setDelegate({.create = [&](wb::ViewItem& item) -> wb::Widget& {
                          auto& row = item.add<wb::Canvas>();
                          shifty = &row.add<Shifty>();
                          shifty->setHitTestVisible(true);
                          place(*shifty, {120, 0, 60, 24});
                          return row;
                      },
                      .bind = {}});
    list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>{"One"}));
    f.ctx.update(0);
    const TestTarget t = f.ui.find("One");
    REQUIRE(f.win.widgetAt(list.itemRect(0).center(), PointerType::Touch) == shifty);
    bool pressed = false;
    f.ui.setFrame([&](double dt) {
        f.ctx.update(dt);
        pressed = pressed || shifty->state().has(wb::WidgetState::Pressed);
    });
    shifty->asked = 0;
    SUBCASE("once") {
        SUBCASE("tap") {
            f.ui.tap(t);
            CHECK(list.current() == std::optional<wb::ItemKey>(0));
        }
        SUBCASE("long press") { f.ui.longPress(t); }
        SUBCASE("swipe") { f.ui.swipe(t, Vec2{200, 150}); }
    }
    SUBCASE("each time") {
        shifty->always = true;
        CHECK(errorOf([&] { f.ui.tap(t); }) == "a press on One would miss it: it changes each time it is looked at");
        CHECK_FALSE(list.current());
    }
    CHECK_FALSE(pressed);
}

TEST_CASE("test driver long press") {
    for (const double seconds : {0.5, 1.2}) {
        CAPTURE(seconds);
        Fixture f;
        setLongPress(f.ctx, seconds);
        int clicks = 0;
        auto& b = f.button("File", {20, 20, 80, 30}, clicks);
        SUBCASE("opens a context menu") {
            auto& menu = f.win.overlay().add<wb::Menu>();
            int copied = 0;
            menu.addAction("Copy", [&] { ++copied; });
            b.setContextMenu(&menu);
            f.ui.longPress(b);
            CHECK(menu.isOpen());
            CHECK(f.ctx.time() == doctest::Approx(seconds));
            CHECK(clicks == 0);
            f.ui.tap(f.ui.find("Copy"));
            CHECK(copied == 1);
            CHECK_FALSE(menu.isOpen());
        }
        SUBCASE("a recogniser") {
            std::vector<GestureState> states;
            b.addGesture<wb::LongPressRecognizer>().longPressed.connect(
                [&](const wb::LongPressGesture& g) { states.push_back(g.state); });
            f.ui.longPress(b);
            CHECK(states == std::vector{GestureState::Began, GestureState::Ended});
            CHECK(clicks == 0);
            f.ui.tap(b);
            CHECK(clicks == 1);
        }
    }
}

TEST_CASE("test driver swipes") {
    SUBCASE("a slow one scrolls by its length") {
        Scrolled f;
        f.ui.swipe(Vec2{100, 180}, Vec2{100, 80}, 2);
        CHECK(f.ctx.time() == doctest::Approx(2));
        CHECK(f.area.scrollOffset().y == doctest::Approx(100));
        CHECK_FALSE(f.area.flinging());
        f.ui.wait(1);
        CHECK(f.area.scrollOffset().y == doctest::Approx(100));
        CHECK(f.clicks == 0);
    }
    SUBCASE("a quick one goes on") {
        Scrolled f;
        f.ui.swipe(Vec2{100, 180}, Vec2{100, 80});
        CHECK(f.ctx.time() == doctest::Approx(0.2));
        CHECK(f.area.scrollOffset().y == doctest::Approx(100));
        CHECK(f.area.flinging());
        // A tap on something in it waits until it rests: before, it would only stop it.
        f.ui.tap(*f.buttons[8]);
        CHECK(f.clicks == 1);
        CHECK(f.ctx.time() > 0.5);
        CHECK_FALSE(f.area.flinging());
    }
    SUBCASE("one that goes on for more than 2 s") {
        Scrolled f;
        f.ui.swipe(Vec2{100, 195}, Vec2{100, 5}, 0.03);
        f.ui.tap(*f.buttons[30]);
        CHECK(f.clicks == 1);
        CHECK(f.ctx.time() > 2);
        f.ui.swipe(f.area, Vec2{100, 5});
        REQUIRE(f.area.flinging());
        f.ui.tap(f.area);  // on the area itself: that stops it
        CHECK_FALSE(f.area.flinging());
        CHECK(f.clicks == 1);
    }
    SUBCASE("from widget to widget") {
        Scrolled f;
        f.ui.swipe(*f.buttons[4], *f.buttons[1], 3);
        CHECK(f.area.scrollOffset().y == doctest::Approx(f.buttons[4]->bounds().y - f.buttons[1]->bounds().y));
        CHECK(f.clicks == 0);
        // Where it goes may be disabled and covered: the finger presses nothing there.
        f.area.setScrollOffset({0, 0});
        f.buttons[1]->setEnabled(false);
        f.add<Recorder>({0, 40, 200, 40});
        f.ui.swipe(*f.buttons[4], *f.buttons[1], 3);
        CHECK(f.area.scrollOffset().y > 100);
        CHECK(errorOf([&] { f.ui.swipe(*f.buttons[0], *f.buttons[50]); }) ==
              "b50 does not show at the same time as b0, so no finger can go from one to the other");
    }
    SUBCASE("from a disabled widget, where a ScrollArea around it scrolls") {
        Scrolled f;
        for (wb::Button* b : f.buttons) b->setEnabled(false);
        f.ui.swipe(*f.buttons[4], *f.buttons[1], 3);
        CHECK(f.area.scrollOffset().y == doctest::Approx(f.buttons[4]->bounds().y - f.buttons[1]->bounds().y));
        f.area.setScrollOffset({0, 0});
        f.ctx.update(0);
        f.ui.swipe(f.area, Vec2{100, 20}, 3);  // its middle is a disabled button
        CHECK(f.area.scrollOffset().y == doctest::Approx(80));
        CHECK(f.clicks == 0);
        CHECK(errorOf([&] { f.ui.tap(*f.buttons[4]); }) == "b4 is disabled");
        CHECK(errorOf([&] { f.ui.longPress(*f.buttons[4]); }) == "b4 is disabled");
        CHECK(errorOf([&] { f.ui.pinch(*f.buttons[4], 2); }) == "b4 is disabled");
        f.area.setAccessibleName("List");
        f.area.setEnabled(false);
        CHECK(errorOf([&] { f.ui.swipe(*f.buttons[4], Vec2{100, 20}); }) ==
              "b4 is disabled, because List around it is disabled");
    }
    SUBCASE("from a disabled field of a find bar, which shields its editor") {
        Fixture f;
        auto& te = f.add<wb::TextEdit>({0, 0, 400, 300});
        te.openFind();
        auto& field = te.findBar()->findField();
        field.setAccessibleName("Find");
        field.setEnabled(false);
        f.ctx.update(0);
        CHECK(errorOf([&] { f.ui.swipe(field, Vec2{100, 250}); }) == "Find is disabled");
    }
    SUBCASE("in every direction, at a zoom") {
        Fixture f(1.25f);
        auto& pad = f.add<wb::Panel>({10, 10, 200, 200});
        std::vector<wb::SwipeDirection> seen;
        pad.addGesture<wb::SwipeRecognizer>().swiped.connect(
            [&](const wb::SwipeGesture& g) { seen.push_back(g.direction); });
        const Vec2 middle{110, 110};
        f.ui.swipe(pad, Vec2{210, 110});
        f.ui.swipe(pad, Vec2{10, 110});
        f.ui.swipe(middle, Vec2{110, 10});
        f.ui.swipe(middle, Vec2{110, 210});
        CHECK(seen == std::vector{wb::SwipeDirection::Right, wb::SwipeDirection::Left, wb::SwipeDirection::Up,
                                  wb::SwipeDirection::Down});
        f.ui.swipe(middle, Vec2{210, 110}, 1);  // too slow for one
        CHECK(seen.size() == 4);
    }
    SUBCASE("at its own speed, also in a last frame that is shorter") {
        Fixture f;
        auto& pad = f.add<wb::Panel>({0, 0, 400, 300});
        std::vector<float> speeds;
        pad.addGesture<wb::SwipeRecognizer>().swiped.connect(
            [&](const wb::SwipeGesture& g) { speeds.push_back(g.velocity.x); });
        f.ctx.update(0);
        f.ui.swipe(Vec2{50, 100}, Vec2{154, 100}, 0.21);  // 495 units/s: too slow for one
        CHECK(speeds.empty());
        for (const double seconds : {0.2, 0.2001, 0.21, 0.234}) {
            CAPTURE(seconds);
            speeds.clear();
            f.ui.swipe(Vec2{50, 200}, Vec2{250, 200}, seconds);
            REQUIRE(speeds.size() == 1);
            CHECK(speeds[0] == doctest::Approx(200 / seconds).epsilon(0.005));
        }
    }
    SUBCASE("two in a row take no time between them") {
        Scrolled f;
        f.ui.swipe(Vec2{100, 180}, Vec2{100, 80});
        f.ui.swipe(Vec2{100, 180}, Vec2{100, 80});
        CHECK(f.ctx.time() == doctest::Approx(0.4));
        CHECK(f.area.scrollOffset().y == doctest::Approx(200));
    }
    SUBCASE("one too short to be more than a tap is one") {
        for (const float scale : {1.f, 3.f}) {
            CAPTURE(scale);
            Fixture f;
            auto& card = f.add<wb::Panel>({100, 100, 60, 60});
            card.setRenderTransform({.scale = {scale, scale}});
            int doubles = 0;
            card.addGesture<wb::DoubleTapRecognizer>().doubleTapped.connect([&](const wb::TapGesture&) { ++doubles; });
            f.ctx.update(0);
            f.ui.swipe(Vec2{120, 130}, Vec2{120 + 6 * scale, 130}, 0.1);
            f.ui.tap(Vec2{120, 130});
            CHECK(doubles == 0);
        }
    }
    SUBCASE("in no time") {
        Scrolled f;
        f.ui.swipe(Vec2{100, 180}, Vec2{100, 80}, 0);
        CHECK(f.ctx.time() == 0);
        CHECK(f.area.scrollOffset().y == doctest::Approx(100));
        CHECK_FALSE(f.area.flinging());
        CHECK(has(errorOf([&] { f.ui.swipe(f.area, Vec2{1, 1}, -1); }), "swipe needs a time"));
    }
    SUBCASE("in frames of 1/60 s") {
        Fixture f;
        auto& r = f.add<Recorder>({0, 0, 400, 300});
        std::vector<double> frames;
        f.ui.setFrame([&](double dt) {
            frames.push_back(dt);
            f.ctx.update(dt);
        });
        f.ui.swipe(Vec2{100, 100}, Vec2{200, 100}, 0.1);
        CHECK(std::ranges::count_if(frames, [](double dt) { return dt > 0; }) == 6);
        CHECK(r.count(PointerAction::Move) == 6);
        CHECK(r.pointers.back().pos == Vec2{200, 100});
        CHECK(r.pointers.back().action == PointerAction::Up);
    }
}

TEST_CASE("test driver pinches") {
    struct Pinched : Fixture {
        std::vector<wb::PinchGesture> got;
        explicit Pinched(float zoom = 1) : Fixture(zoom) {}
        wb::Panel& panel(Rect r) {
            auto& p = add<wb::Panel>(r);
            p.addGesture<wb::PinchRecognizer>().pinched.connect(
                [this](const wb::PinchGesture& g) { got.push_back(g); });
            ctx.update(0);
            return p;
        }
        void check(const TestTarget& at, float scale) {
            got.clear();
            ui.pinch(at, scale);
            REQUIRE(got.size() > 2);
            CHECK(got.front().state == GestureState::Began);
            CHECK(got.back().state == GestureState::Ended);
            CHECK(got.back().scale == doctest::Approx(scale).epsilon(0.02));
        }
    };
    SUBCASE("in and out, at every zoom") {
        for (const float zoom : {1.f, 1.25f}) {
            CAPTURE(zoom);
            Pinched f(zoom);
            auto& map = f.panel({10, 10, 300, 220});
            f.check(map, 2);
            CHECK(f.ctx.time() == doctest::Approx(0.3));
            f.check(map, 0.5f);
            f.check(Vec2{150, 100}, 2);
            CHECK(std::abs(f.got.back().focus.x - 150) < 0.1f);
        }
    }
    SUBCASE("at its own speed, also in a last frame that is shorter") {
        Pinched f;
        auto& map = f.panel({10, 10, 300, 220});
        for (const double seconds : {0.3, 0.3001, 0.21}) {
            CAPTURE(seconds);
            f.got.clear();
            f.ui.pinch(map, 2, seconds);
            REQUIRE_FALSE(f.got.empty());
            CHECK(f.got.back().velocity == doctest::Approx(1 / seconds).epsilon(0.005));
        }
    }
    SUBCASE("two fingers, 50 units from the centre") {
        Fixture f;
        auto& r = f.add<Recorder>({0, 0, 400, 300});
        f.ui.pinch(r, 2);
        REQUIRE(r.pointers.size() > 4);
        CHECK(r.pointers[0].pos == Vec2{150, 150});
        CHECK(r.pointers[1].pos == Vec2{250, 150});
        CHECK(r.pointers[1].action == PointerAction::Down);
        CHECK(r.pointers[0].pointerId != r.pointers[1].pointerId);
        CHECK(r.held() == 0);
        CHECK(r.pointers.back().pos == Vec2{300, 150});
    }
    SUBCASE("on something small, near the window's edges, narrow or far apart") {
        Pinched f;
        f.check(f.panel({200, 100, 30, 30}), 2);
        f.check(f.panel({0, 60, 24, 24}), 3);
        f.check(f.panel({380, 280, 20, 20}), 0.2f);
        f.check(f.panel({100, 20, 12, 120}), 2);  // one above the other
        f.check(f.panel({10, 200, 180, 90}), 8);
    }
    SUBCASE("the fingers stay in the window") {
        Fixture f;
        auto& r = f.add<Recorder>({0, 0, 400, 300});
        f.ctx.update(0);
        for (const Vec2 at : {Vec2{30, 150}, Vec2{390, 150}, Vec2{200, 150}, Vec2{200, 290}}) {
            r.pointers.clear();
            CAPTURE(at.x);
            CAPTURE(at.y);
            f.ui.pinch(at, 6);
            CHECK(r.held() == 0);
            for (const wb::PointerEvent& p : r.pointers) {
                CAPTURE(p.pos.x);
                CAPTURE(p.pos.y);
                CHECK(p.pos.x >= -0.01f);
                CHECK(p.pos.x <= 400.01f);
                CHECK(p.pos.y >= -0.01f);
                CHECK(p.pos.y <= 300.01f);
            }
        }
    }
    SUBCASE("no room") {
        Pinched f;
        auto& dot = f.panel({100, 100, 4, 4});
        dot.setAccessibleName("Dot");
        CHECK(errorOf([&] { f.ui.pinch(dot, 2); }) ==
              "Dot has no room around it for the two fingers of a pinch by 2");
        CHECK(has(errorOf([&] { f.ui.pinch(Vec2{0, 0}, 2); }), "the point has no room"));
        CHECK(f.got.empty());
    }
    SUBCASE("a scale too near to 1 is no pinch, on something small too") {
        Pinched f;
        for (const Rect at : {Rect{10, 10, 300, 200}, Rect{350, 250, 30, 30}}) {
            f.ui.pinch(f.panel(at), 1.02f);
            CHECK(f.got.empty());
        }
    }
    SUBCASE("a scale that is none") {
        Pinched f;
        auto& map = f.panel({10, 10, 300, 200});
        using Limits = std::numeric_limits<float>;
        for (const float bad : {0.f, -1.f, Limits::quiet_NaN(), Limits::infinity()})
            CHECK(has(errorOf([&] { f.ui.pinch(map, bad); }), "pinch needs a scale that is finite and above 0, not "));
        CHECK(has(errorOf([&] { f.ui.pinch(map, 2, -1); }), "pinch needs a time"));
        CHECK(f.got.empty());
        CHECK(f.ctx.time() == 0);
    }
}

TEST_CASE("test driver touch says what is wrong") {
    Fixture f;
    int clicks = 0;
    auto& b = f.button("Save", {20, 20, 80, 30}, clicks);
    f.ctx.update(0);
    const auto each = [&](const std::string& error, const TestTarget& at) {
        CHECK(errorOf([&] { f.ui.tap(at); }) == error);
        CHECK(errorOf([&] { f.ui.longPress(at); }) == error);
        CHECK(errorOf([&] { f.ui.swipe(at, Vec2{200, 200}); }) == error);
        CHECK(errorOf([&] { f.ui.pinch(at, 2); }) == error);
        CHECK(clicks == 0);
    };
    SUBCASE("covered") {
        auto& cover = f.add<Recorder>({0, 0, 200, 100});
        cover.setAccessibleName("Cover");
        each("Save is covered by Cover", b);
        CHECK(cover.pointers.empty());
    }
    SUBCASE("disabled") {
        b.setEnabled(false);
        each("Save is disabled", b);
    }
    SUBCASE("hidden") {
        b.setVisible(false);
        each("Save is hidden", b);
    }
    SUBCASE("something disabled in the middle of it") {
        auto& card = f.add<wb::Panel>({100, 100, 100, 100});
        card.setAccessibleName("Card");
        auto& off = card.add<wb::Button>("Off");
        off.setEnabled(false);
        f.ctx.update(0);
        off.arrange({120, 120, 60, 60});
        CHECK(errorOf([&] { f.ui.tap(card); }) == "a press on Card lands on Off in it, which is disabled");
        CHECK(errorOf([&] { f.ui.swipe(card, Vec2{200, 200}); }) ==
              "a press on Card lands on Off in it, which is disabled");
    }
    SUBCASE("a point outside the window") {
        auto& r = f.add<Recorder>({0, 0, 400, 300});
        const std::string error = "the point to touch, (450, 20), is outside the window, which is 400 x 300";
        each(error, Vec2{450, 20});
        CHECK(errorOf([&] { f.ui.swipe(r, Vec2{450, 20}); }) == error);
        CHECK(r.pointers.empty());
        f.ui.swipe(r, Vec2{400, 300});  // its very corner
        CHECK(r.held() == 0);
    }
}

TEST_CASE("touch input is released after a throw") {
    Fixture f;
    auto& r = f.add<Recorder>({0, 0, 400, 300});
    f.ctx.update(0);
    SUBCASE("a swipe to a target that is gone puts no finger down") {
        auto& gone = f.add<wb::Panel>({300, 200, 50, 50});
        const TestTarget to(gone);
        gone.remove();
        CHECK(has(errorOf([&] { f.ui.swipe(r, to); }), " is gone"));
        CHECK(r.pointers.empty());
    }
    SUBCASE("a handler that throws") {
        const auto throwsAt = [&](PointerAction a, int nth) {
            r.pointers.clear();
            r.then = [&r, a, nth](const wb::PointerEvent& p) {
                if (p.action == a && r.count(a) == nth) throw std::runtime_error("no");
            };
        };
        throwsAt(PointerAction::Move, 3);
        CHECK_THROWS_WITH(f.ui.swipe(r, Vec2{390, 150}), "no");
        CHECK(r.pointers.back().action == PointerAction::Cancel);
        CHECK(r.pointers.back().pos == r.pointers[r.pointers.size() - 2].pos);
        CHECK(r.held() == 0);
        throwsAt(PointerAction::Down, 1);
        CHECK_THROWS_WITH(f.ui.longPress(r), "no");
        CHECK(r.held() == 0);
        for (const int nth : {1, 2}) {
            CAPTURE(nth);
            throwsAt(PointerAction::Down, nth);
            CHECK_THROWS_WITH(f.ui.pinch(r, 2), "no");
            CHECK(r.held() == 0);
            throwsAt(PointerAction::Move, nth);
            CHECK_THROWS_WITH(f.ui.pinch(r, 2), "no");
            CHECK(r.held() == 0);
            CHECK(r.count(PointerAction::Cancel) == 2);
            throwsAt(PointerAction::Up, nth);
            CHECK_THROWS_WITH(f.ui.pinch(r, 2), "no");
            CHECK_FALSE(r.state().has(wb::WidgetState::Pressed));
        }
        throwsAt(PointerAction::Up, 1);
        CHECK_THROWS_WITH(f.ui.tap(r), "no");
        CHECK_FALSE(r.state().has(wb::WidgetState::Pressed));
        r.then = nullptr;
        int clicks = 0;
        f.ui.tap(f.button("Save", {20, 20, 80, 30}, clicks));
        CHECK(clicks == 1);
    }
    SUBCASE("a handler that throws at every move and cancel") {
        r.then = [](const wb::PointerEvent& p) {
            if (p.action == PointerAction::Move || p.action == PointerAction::Cancel) throw std::runtime_error("no");
        };
        CHECK_THROWS_WITH(f.ui.pinch(r, 2), "no");
        CHECK(r.count(PointerAction::Cancel) == 2);
        CHECK(r.held() == 0);
    }
    SUBCASE("a frame function that throws half way") {
        int left = 5;
        f.ui.setFrame([&](double dt) {
            f.ctx.update(dt);
            if (dt > 0 && --left == 0) throw std::runtime_error("no");
        });
        CHECK_THROWS_WITH(f.ui.swipe(r, Vec2{390, 150}), "no");
        CHECK(r.held() == 0);
        CHECK(r.count(PointerAction::Cancel) == 1);
    }
}

TEST_CASE("test driver touch survives destruction") {
    SUBCASE("of the button by its tap") {
        Fixture f;
        auto& b = f.add<wb::Button>({20, 20, 80, 30}, "Save");
        b.onClick([&] { b.remove(); });
        const TestTarget t(b);
        f.ui.tap(t);
        CHECK(t.widget() == nullptr);
        CHECK(errorOf([&] { f.ui.tap(t); }) == "Save is gone: it was destroyed or removed");
    }
    SUBCASE("of the target in the middle of a gesture") {
        Fixture f;
        auto& r = f.add<Recorder>({0, 0, 300, 200});
        r.then = [&](const wb::PointerEvent& p) {
            if (p.action == PointerAction::Move) r.remove();
        };
        const TestTarget t(r);
        SUBCASE("swipe") { f.ui.swipe(t, Vec2{200, 200}); }
        SUBCASE("pinch") { f.ui.pinch(t, 2); }
        CHECK(t.widget() == nullptr);
    }
    SUBCASE("of the window") {
        Fixture f;
        auto& r = f.add<Recorder>({0, 0, 400, 300});
        f.ctx.update(0);
        const auto closesAt = [&](PointerAction a) {
            r.then = [&f, a](const wb::PointerEvent& p) {
                if (p.action == a) f.ctx.destroyWindow(f.win);
            };
        };
        SUBCASE("tap") {
            closesAt(PointerAction::Down);
            f.ui.tap(r);
        }
        SUBCASE("long press") {
            closesAt(PointerAction::Down);
            f.ui.longPress(r);
        }
        SUBCASE("swipe") {
            closesAt(PointerAction::Move);
            f.ui.swipe(r, Vec2{390, 150});
        }
        SUBCASE("pinch") {
            closesAt(PointerAction::Move);
            f.ui.pinch(r, 2);
        }
        CHECK(f.ctx.windows().empty());
        CHECK(errorOf([&] { f.ui.tap(Vec2{5, 5}); }) == "the driven window is gone");
        CHECK(errorOf([&] { f.ui.pad(wb::GamepadButton::A); }) == "the driven window is gone");
        CHECK(errorOf([&] { f.ui.connectPad(wb::GamepadType::Xbox); }) == "the driven window is gone");
    }
}

TEST_CASE("test driver gamepad") {
    Fixture f;
    int first = 0, second = 0, third = 0;
    auto& a = f.button("One", {20, 20, 80, 30}, first);
    auto& b = f.button("Two", {20, 70, 80, 30}, second);
    auto& c = f.button("Three", {20, 120, 80, 30}, third);
    f.ctx.update(0);
    a.focus();
    SUBCASE("buttons") {
        f.ui.pad(wb::GamepadButton::A);
        CHECK(first == 1);
        CHECK(f.ctx.inputFamily() == wb::InputFamily::Gamepad);
        f.ui.pad(wb::GamepadButton::DPadDown);
        CHECK(f.win.focusedWidget() == &b);
        f.ui.pad(wb::GamepadButton::DPadDown);
        CHECK(f.win.focusedWidget() == &c);
        f.ui.wait(2);  // let go: it does not repeat
        f.ui.pad(wb::GamepadButton::A);
        CHECK(first + second == 1);
        CHECK(third == 1);
    }
    SUBCASE("a pad's type") {
        std::vector<int> connected;
        f.ctx.gamepadConnected.connect([&](const wb::GamepadInfo& g) { connected.push_back(g.id); });
        f.ui.connectPad(wb::GamepadType::PlayStation);
        CHECK(connected == std::vector<int>{0});
        f.ui.pad(wb::GamepadButton::A);
        CHECK(f.ctx.inputFamily() == wb::InputFamily::PlayStation);
        f.ui.connectPad(wb::GamepadType::Nintendo, 3);
        f.ui.pad(wb::GamepadButton::A, 3);
        CHECK(f.ctx.inputFamily() == wb::InputFamily::Nintendo);
        CHECK(f.ctx.activeGamepad() == std::optional<int>(3));
        CHECK(f.ctx.gamepads().size() == 2);
        CHECK(has(errorOf([&] { f.ui.connectPad(wb::GamepadType::Xbox, wb::kVirtualGamepadId); }), "id -1"));
    }
    SUBCASE("a stick") {
        f.ui.padAxis(wb::GamepadAxis::LeftY, 0.3f);
        CHECK(f.win.focusedWidget() == &a);
        f.ui.padAxis(wb::GamepadAxis::LeftY, 1);
        CHECK(f.win.focusedWidget() == &b);
        f.ui.padAxis(wb::GamepadAxis::LeftY, 0);
        f.ui.wait(2);
        CHECK(f.win.focusedWidget() == &b);
        f.ui.padAxis(wb::GamepadAxis::LeftY, 1);
        CHECK(f.win.focusedWidget() == &c);
        f.ui.padAxis(wb::GamepadAxis::LeftY, 0);
        f.ui.padAxis(wb::GamepadAxis::LeftY, -1);  // held: it goes on
        f.ui.wait(2);
        CHECK(f.win.focusedWidget() == &a);
        f.ui.padAxis(wb::GamepadAxis::LeftY, 0);
    }
    SUBCASE("a button is let go when its press throws") {
        struct Pad : Recorder {
            int downs = 0, ups = 0;
            bool handleEvent(const wb::Event& e) override {
                const auto* g = std::get_if<wb::GamepadEvent>(&e);
                if (!g) return false;
                ++(g->down ? downs : ups);
                if (g->down) throw std::runtime_error("no");
                return true;
            }
        };
        auto& p = f.add<Pad>({200, 20, 50, 50});
        f.ctx.update(0);
        p.focus();
        CHECK_THROWS_WITH(f.ui.pad(wb::GamepadButton::X), "no");
        CHECK(p.downs == 1);
        CHECK(p.ups == 1);
    }
}
