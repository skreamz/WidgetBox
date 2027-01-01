// A touch drag that starts on a disabled widget scrolls the ScrollArea around it, and nothing else:
// a tap there stays dead for the widget and for everything around it. The wheel follows the rule.
#include <doctest/doctest.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/native_dialog.hpp"
#include "widgetbox/drag_drop.hpp"
#include "widgetbox/gesture.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/menu.hpp"
#include "widgetbox/number_field.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

// Out of line: CI's gcc at -O3 inlines an override into the plain base widget too, and then warns.
#if defined(__GNUC__) && !defined(__clang__)
#define WB_TEST_NOINLINE __attribute__((noinline))
#else
#define WB_TEST_NOINLINE
#endif

namespace {

using wb::PointerType;
using wb::Vec2;
using A = wb::PointerAction;

void touch(wb::Context& c, wb::Window& w, A a, Vec2 p, std::uint64_t id = 1, double dt = 0,
           PointerType type = PointerType::Touch) {
    c.queueEvent(w.id(), wb::PointerEvent{a, type, p, 0, id});
    c.update(dt);
}

void wheel(wb::Context& c, wb::Window& w, Vec2 p, Vec2 delta) {
    c.queueEvent(w.id(), wb::ScrollEvent{p, delta});
    c.update(0);
}

// What the pressed button is.
enum class Press { Enabled, Disabled, InDisabledRow };

// A 300 x 200 window filled by a ScrollArea of 100 rows 40 high, each a Column with one Button.
struct Rows {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ScrollArea& area = win.root().add<wb::ScrollArea>();
    std::vector<wb::Column*> rows;
    std::vector<wb::Button*> buttons;
    int clicks = 0;

    explicit Rows(Press all = Press::Disabled) {
        for (int i = 0; i < 100; ++i) {
            auto& row = area.add<wb::Column>();
            auto& b = row.add<wb::Button>("b");
            b.layout().preferred.h = 40;
            b.onClick([this] { ++clicks; });
            if (all == Press::Disabled) b.setEnabled(false);
            if (all == Press::InDisabledRow) row.setEnabled(false);
            rows.push_back(&row);
            buttons.push_back(&b);
        }
        ctx.update(0);
    }
    float y() const { return area.scrollOffset().y; }
    void down(Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Down, p, id); }
    void move(Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Move, p, id); }
    void up(Vec2 p, std::uint64_t id = 1) { touch(ctx, win, A::Up, p, id); }
    // Up by 100 in 0.05 s, which flings.
    void swipe() {
        touch(ctx, win, A::Down, {100, 150}, 1, 0.01);
        for (int i = 1; i <= 5; ++i) touch(ctx, win, A::Move, {100, 150 - 20.f * static_cast<float>(i)}, 1, 0.01);
        touch(ctx, win, A::Up, {100, 50}, 1, 0.01);
    }
};

// An enabled widget that counts the input events that reach it, and consumes none.
struct Counter : wb::Column {
    int events = 0;
    WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
        if (std::holds_alternative<wb::PointerEvent>(e) || std::holds_alternative<wb::ScrollEvent>(e)) ++events;
        return false;
    }
};

}  // namespace

TEST_CASE("a touch drag from a disabled widget scrolls as one from an enabled widget") {
    std::vector<float> want;
    for (const Press press : {Press::Enabled, Press::Disabled, Press::InDisabledRow}) {
        CAPTURE(static_cast<int>(press));
        Rows f(press);
        std::vector<float> got;
        f.down({100, 150});
        for (const float to : {145.f, 120.f, 60.f, 90.f}) {
            f.move({100, to});
            got.push_back(f.y());
        }
        f.up({100, 90});
        got.push_back(f.y());
        f.swipe();
        got.push_back(f.y());
        CHECK(f.area.flinging());
        for (int i = 0; i < 20; ++i) {
            f.ctx.update(0.05);
            got.push_back(f.y());
        }
        CHECK(got[0] == 0);  // inside the slop
        CHECK(got[2] == doctest::Approx(90));
        CHECK(got.back() > 300);
        if (press == Press::Enabled) want = got;
        CHECK(got == want);
        CHECK(f.clicks == 0);
        CHECK_FALSE(f.area.state().has(wb::WidgetState::Pressed));
        CHECK_FALSE(f.area.state().has(wb::WidgetState::Hovered));
    }
}

TEST_CASE("a tap that stops a fling over disabled widgets does nothing else") {
    Rows f;
    f.rows[10]->setInteractive(true);
    f.swipe();
    f.ctx.update(0.1);
    REQUIRE(f.area.flinging());
    int activated = 0;
    for (wb::Column* row : f.rows) {
        row->setInteractive(true);
        row->activated.connect([&] { ++activated; });
    }
    f.down({100, 100});
    CHECK_FALSE(f.area.flinging());
    const float at = f.y();
    f.up({100, 100});
    f.ctx.update(1);
    CHECK(f.y() == at);
    CHECK(activated == 0);
    CHECK(f.clicks == 0);
    // And a scroll animation stops where it is, as under a finger on an enabled widget.
    f.area.scrollTo({0, 2000}, {});
    f.ctx.update(0.05);
    f.down({100, 100});
    const float stopped = f.y();
    f.ctx.update(1);
    CHECK(f.y() == stopped);
    CHECK(stopped < 2000);
    f.up({100, 100});
}

TEST_CASE("a tap, a double tap and a hold on a disabled widget are dead for everything around it") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& area = win.root().add<wb::ScrollArea>();
    auto& field = area.add<wb::TextField>();
    auto& under = area.add<Counter>();
    under.setInteractive(true);
    auto& row = under.add<Counter>();
    row.setInteractive(true);
    auto& b = row.add<wb::Button>("b");
    b.layout().preferred.h = 60;
    b.setEnabled(false);
    area.add<wb::Widget>().layout().preferred.h = 1000;

    int got = 0;
    for (wb::Widget* w : {static_cast<wb::Widget*>(&b), static_cast<wb::Widget*>(&row),
                          static_cast<wb::Widget*>(&under), static_cast<wb::Widget*>(&area)}) {
        w->activated.connect([&] { ++got; });
        w->doubleClicked.connect([&](Vec2) { ++got; });
        w->secondaryClicked.connect([&](Vec2) { ++got; });
        w->focused.connect([&] { ++got; });
        // The area is hovered while it pans, as under any finger.
        if (w != &area) w->hoverChanged.connect([&](bool) { ++got; });
        w->addGesture<wb::TapRecognizer>().tapped.connect([&](const wb::TapGesture&) { ++got; });
        w->addGesture<wb::DoubleTapRecognizer>().doubleTapped.connect([&](const wb::TapGesture&) { ++got; });
        w->addGesture<wb::LongPressRecognizer>().longPressed.connect([&](const wb::LongPressGesture&) { ++got; });
        w->addGesture<wb::PanRecognizer>().panned.connect([&](const wb::PanGesture&) { ++got; });
    }
    auto& menu = win.overlay().add<wb::Menu>();
    menu.addAction("Cut", [] {});
    row.setContextMenu(&menu);
    row.setDragSource([&](wb::DragData& data, wb::DragOptions&) {
        ++got;
        data.setText(std::string(wb::kTextFormat), "x");
        return true;
    });
    b.setDragSource([&](wb::DragData&, wb::DragOptions&) {
        ++got;
        return true;
    });
    ctx.feedback.connect([&](wb::UiFeedback, wb::Widget*) { ++got; });
    ctx.update(0);
    field.focus();
    got = 0;
    under.events = row.events = 0;
    const Vec2 at = b.bounds().center();
    const auto nothing = [&] {
        CHECK(got == 0);
        CHECK(row.events == 0);
        CHECK(under.events == 0);
        CHECK_FALSE(menu.isOpen());
        CHECK_FALSE(ctx.dragActive());
        CHECK(win.focusedWidget() == &field);  // the field keeps the focus
        for (const wb::Widget* w : {static_cast<const wb::Widget*>(&b), static_cast<const wb::Widget*>(&row),
                                    static_cast<const wb::Widget*>(&under), static_cast<const wb::Widget*>(&area)}) {
            CHECK_FALSE(w->state().has(wb::WidgetState::Pressed));
            CHECK_FALSE(w->state().has(wb::WidgetState::Hovered));
        }
    };
    touch(ctx, win, A::Down, at);
    nothing();
    touch(ctx, win, A::Up, at);
    touch(ctx, win, A::Down, at, 2, 0.05);
    nothing();
    touch(ctx, win, A::Up, at, 2);
    ctx.update(1);
    nothing();
    touch(ctx, win, A::Down, at, 3);
    ctx.update(2);
    nothing();
    // After the hold the finger still scrolls, and starts no drag and drop.
    touch(ctx, win, A::Move, at - Vec2{0, 50}, 3);
    CHECK(area.scrollOffset().y == doctest::Approx(50));
    CHECK(got == 0);
    CHECK(row.events == 0);
    CHECK_FALSE(ctx.dragActive());
    CHECK_FALSE(menu.isOpen());
    touch(ctx, win, A::Up, at - Vec2{0, 50}, 3);
    CHECK(got == 0);
    CHECK(win.focusedWidget() == &field);
}

TEST_CASE("a press on a disabled widget does not reach what lies under it") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& area = win.root().add<wb::ScrollArea>();
    auto& canvas = area.add<wb::Canvas>();
    canvas.layout().preferred = wb::Size{300, 1000};
    auto& below = canvas.add<Counter>();
    below.layout().offsets = {0, 0, 300, 100};
    auto& above = canvas.add<wb::Button>("b");
    above.layout().offsets = {0, 0, 300, 100};
    above.setEnabled(false);
    ctx.update(0);
    CHECK(win.widgetAt({50, 50}, PointerType::Touch) == &above);  // what a host asks
    touch(ctx, win, A::Down, {50, 50});
    touch(ctx, win, A::Up, {50, 50});
    touch(ctx, win, A::Down, {50, 50});
    touch(ctx, win, A::Move, {50, 20});
    touch(ctx, win, A::Up, {50, 20});
    CHECK(below.events == 0);
    CHECK(area.scrollOffset().y == doctest::Approx(30));
}

TEST_CASE("a drag from a disabled widget picks the nested area by its axis") {
    for (const bool enabled : {true, false}) {
        CAPTURE(enabled);
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        auto& pager = win.root().add<wb::ScrollArea>();
        pager.setDirections(true, false);
        auto& pages = pager.add<wb::Row>();
        wb::ScrollArea* list = nullptr;
        for (int i = 0; i < 3; ++i) {
            auto& page = pages.add<wb::ScrollArea>();
            page.layout().preferred = wb::Size{300, 200};
            if (!list) list = &page;
            for (int k = 0; k < 20; ++k) {
                auto& b = page.add<wb::Button>("b");
                b.layout().preferred = wb::Size{300, 40};
                b.setEnabled(enabled);
            }
        }
        ctx.update(0);
        touch(ctx, win, A::Down, {200, 100});
        touch(ctx, win, A::Move, {150, 97});
        CHECK(pager.scrollOffset().x == doctest::Approx(50));
        touch(ctx, win, A::Move, {140, 40});  // one area has the finger now
        CHECK(pager.scrollOffset().x == doctest::Approx(60));
        CHECK(list->scrollOffset().y == 0);
        touch(ctx, win, A::Cancel, {140, 40});
        pager.setScrollOffset({0, 0});
        ctx.update(0);
        touch(ctx, win, A::Down, {200, 100}, 2);
        touch(ctx, win, A::Move, {197, 50}, 2);
        CHECK(list->scrollOffset().y == doctest::Approx(50));
        touch(ctx, win, A::Move, {100, 50}, 2);
        CHECK(pager.scrollOffset().x == 0);
        touch(ctx, win, A::Cancel, {100, 50}, 2);
        CHECK(list->scrollOffset().y == doctest::Approx(50));
    }
}

TEST_CASE("a disabled scroll area does not scroll and the enabled one around it does") {
    Rows f(Press::Enabled);
    auto& inner = f.rows[0]->add<wb::ScrollArea>();
    inner.layout().preferred = wb::Size{300, 100};
    for (int i = 0; i < 10; ++i) inner.add<wb::Button>("i").layout().preferred.h = 40;
    inner.setEnabled(false);
    f.ctx.update(0);
    const Vec2 at = inner.bounds().center();
    f.down(at);
    f.move(at - Vec2{0, 30});
    CHECK(f.y() == doctest::Approx(30));
    CHECK(inner.scrollOffset().y == 0);
    f.up(at - Vec2{0, 30});
    f.area.stopFling();
    wheel(f.ctx, f.win, inner.bounds().center(), {0, -1});
    CHECK(f.y() == doctest::Approx(30 + wb::ScrollArea::kWheelStep));
    CHECK(inner.scrollOffset().y == 0);
    f.area.setEnabled(false);
    const float y = f.y();
    f.down({100, 150});
    f.move({100, 100});
    f.up({100, 100});
    wheel(f.ctx, f.win, {100, 150}, {0, -1});
    CHECK(f.y() == y);
}

TEST_CASE("a drag from a disabled widget that changes meanwhile") {
    struct Change {
        const char* name;
        std::function<void(Rows&)> run;
        bool before;  // goes on when it comes before the drag leaves the slop
        bool after;   // and when the area scrolls already
    };
    const std::vector<Change> changes{
        {"enabled", [](Rows& f) { f.buttons[3]->setEnabled(true); }, true, true},
        {"its row disabled", [](Rows& f) { f.rows[3]->setEnabled(false); }, true, true},
        {"hidden", [](Rows& f) { f.buttons[3]->setVisible(false); }, false, true},
        {"removed", [](Rows& f) { f.buttons[3]->remove(wb::Transition::Immediate); }, false, true},
        {"its row removed", [](Rows& f) { f.rows[3]->remove(wb::Transition::Immediate); }, false, true},
        {"to another window",
         [](Rows& f) {
             auto& other = f.ctx.createWindow({.size{100, 100}});
             CHECK(f.buttons[3]->moveTo(other.root()));
         },
         false, true},
        {"the area disabled", [](Rows& f) { f.area.setEnabled(false); }, false, false},
        {"the area hidden", [](Rows& f) { f.area.setVisible(false); }, false, false},
        {"a modal opened",
         [](Rows& f) {
             auto& m = f.win.overlay().add<wb::Panel>();
             f.ctx.update(0);
             f.win.pushModal(m);
         },
         false, false},
        {"suspended", [](Rows& f) { f.ctx.suspend(); f.ctx.resume(); }, false, true},
    };
    for (const Change& c : changes) {
        for (const bool started : {false, true}) {
            CAPTURE(std::string(c.name));
            CAPTURE(started);
            Rows f;
            f.down({100, 140});
            if (started) f.move({100, 120});
            const float was = f.y();
            REQUIRE(was == (started ? 20.f : 0.f));
            c.run(f);
            f.ctx.update(0);
            f.move({100, 100});
            const bool scrolled = f.y() > was;
            CHECK(scrolled == (started ? c.after : c.before));
            f.up({100, 100});
            f.ctx.update(1);
            CHECK(f.clicks == 0);
            CHECK_FALSE(f.area.state().has(wb::WidgetState::Pressed));
        }
    }
}

TEST_CASE("a drag from a disabled widget ends with its area, its window or an input block") {
    for (const bool started : {false, true}) {
        CAPTURE(started);
        const auto begin = [&](Rows& f) {
            f.down({100, 140});
            if (started) f.move({100, 120});
        };
        {
            Rows f;
            begin(f);
            f.area.remove(wb::Transition::Immediate);
            f.move({100, 60});
            f.up({100, 60});
        }
        {
            Rows f;
            begin(f);
            f.ctx.destroyWindow(f.win);
            f.ctx.update(0);
        }
        Rows f;
        begin(f);
        const float was = f.y();
        const auto owner = std::make_shared<int>(1);
        wb::detail::InputBlockHook::block(f.win, owner);
        f.move({100, 60});
        CHECK(f.y() == was);
        wb::detail::InputBlockHook::release(f.win, owner.get());
        f.move({100, 50});
        CHECK(f.y() == was);
        f.up({100, 50});
        f.down({100, 140});
        f.move({100, 120});
        CHECK(f.y() == was + 20);
    }
}

TEST_CASE("behind a modal a drag from a disabled widget scrolls nothing") {
    Rows f;
    auto& m = f.win.overlay().add<wb::ScrollArea>();
    m.layout().preferred = wb::Size{100, 100};
    f.ctx.update(0);
    f.win.pushModal(m);
    f.ctx.update(0);
    f.down({250, 150});
    f.move({250, 50});
    f.up({250, 50});
    wheel(f.ctx, f.win, {250, 150}, {0, -1});
    CHECK(f.y() == 0);
}

TEST_CASE("two fingers, one on a disabled and one on an enabled widget") {
    Rows f;
    f.buttons[1]->setEnabled(true);
    SUBCASE("the enabled button still clicks") {
        f.down({100, 140}, 1);
        f.down({100, 60}, 2);
        f.up({100, 60}, 2);
        CHECK(f.clicks == 1);
        f.move({100, 110}, 1);
        CHECK(f.y() == doctest::Approx(30));
        f.up({100, 110}, 1);
        CHECK(f.clicks == 1);
    }
    SUBCASE("the first to leave the slop scrolls alone") {
        f.down({100, 140}, 1);
        f.down({100, 60}, 2);
        f.move({100, 110}, 1);
        CHECK(f.y() == doctest::Approx(30));
        f.move({100, 20}, 2);
        CHECK(f.y() == doctest::Approx(30));
        f.up({100, 110}, 1);
        f.up({100, 190}, 2);  // off its button, which it held
        CHECK(f.clicks == 0);
    }
    SUBCASE("the enabled one scrolls first") {
        f.down({100, 140}, 1);
        f.down({100, 60}, 2);
        f.move({100, 30}, 2);
        CHECK(f.y() == doctest::Approx(30));
        f.move({100, 20}, 1);
        CHECK(f.y() == doctest::Approx(30));
        f.up({100, 20}, 1);
        f.move({100, 10}, 2);
        CHECK(f.y() == doctest::Approx(50));
        f.up({100, 10}, 2);
    }
    SUBCASE("a double click beside a resting finger") {
        int doubles = 0;
        f.buttons[1]->doubleClicked.connect([&](Vec2) { ++doubles; });
        f.down({100, 140}, 1);
        for (const std::uint64_t id : {2u, 3u}) {
            f.down({100, 60}, id);
            f.up({100, 60}, id);
        }
        CHECK(doubles == 1);  // as before: a finger on a disabled widget holds nothing
        f.up({100, 140}, 1);
    }
}

TEST_CASE("a mouse or pen press on a disabled widget scrolls nothing") {
    for (const PointerType type : {PointerType::Mouse, PointerType::Pen}) {
        for (const Press press : {Press::Enabled, Press::Disabled}) {
            Rows f(press);
            touch(f.ctx, f.win, A::Down, {100, 150}, 0, 0, type);
            touch(f.ctx, f.win, A::Move, {100, 50}, 0, 0, type);
            touch(f.ctx, f.win, A::Up, {100, 50}, 0, 0, type);
            CHECK(f.y() == 0);
            CHECK(f.win.focusedWidget() != &f.area);
        }
    }
}

TEST_CASE("an enabled widget around a disabled one gets no part of the drag or the wheel") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& area = win.root().add<wb::ScrollArea>();
    auto& card = area.add<Counter>();
    int pans = 0;
    card.addGesture<wb::PanRecognizer>().panned.connect([&](const wb::PanGesture&) { ++pans; });
    auto& b = card.add<wb::Button>("b");
    b.layout().preferred.h = 1000;
    b.setEnabled(false);
    ctx.update(0);
    touch(ctx, win, A::Down, {100, 150});
    touch(ctx, win, A::Move, {100, 147});
    touch(ctx, win, A::Move, {100, 100});
    touch(ctx, win, A::Move, {100, 90});
    touch(ctx, win, A::Up, {100, 90});
    CHECK(area.scrollOffset().y == doctest::Approx(60));
    area.stopFling();
    wheel(ctx, win, {100, 100}, {0, -1});
    CHECK(area.scrollOffset().y == doctest::Approx(60 + wb::ScrollArea::kWheelStep));
    CHECK(card.events == 0);
    CHECK(pans == 0);
}

TEST_CASE("the wheel over a disabled widget scrolls the area around it") {
    Rows f;
    auto& number = f.rows[1]->add<wb::NumberField>();
    number.setValue(5);
    number.setEnabled(false);
    f.ctx.update(0);
    wheel(f.ctx, f.win, {100, 20}, {0, -1});
    CHECK(f.y() == doctest::Approx(wb::ScrollArea::kWheelStep));
    f.area.setScrollOffset({0, 0});
    f.ctx.update(0);
    wheel(f.ctx, f.win, number.bounds().center(), {0, -1});
    CHECK(f.y() == doctest::Approx(wb::ScrollArea::kWheelStep));
    CHECK(number.value() == 5);
}

TEST_CASE("the wheel over a disabled widget goes on to the outer area at the inner one's end") {
    Rows f(Press::Enabled);
    auto& inner = f.rows[0]->add<wb::ScrollArea>();
    inner.layout().preferred = wb::Size{300, 100};
    auto& b = inner.add<wb::Button>("i");
    b.layout().preferred.h = 110;
    b.setEnabled(false);
    f.ctx.update(0);
    wheel(f.ctx, f.win, inner.bounds().center(), {0, -1});
    CHECK(inner.scrollOffset().y == doctest::Approx(10));
    CHECK(f.y() == 0);
    wheel(f.ctx, f.win, inner.bounds().center(), {0, -1});
    CHECK(inner.scrollOffset().y == doctest::Approx(10));
    CHECK(f.y() == doctest::Approx(wb::ScrollArea::kWheelStep));
}

TEST_CASE("a list recycles the pressed disabled row while it scrolls") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& list = win.root().add<wb::ListView>();
    list.setRowHeight(20);
    list.setDelegate({.create = [](wb::ViewItem& item) -> wb::Widget& {
                          auto& b = item.add<wb::Button>("b");
                          b.setEnabled(false);
                          return b;
                      },
                      .bind = {}});
    std::vector<std::string> names(1000, "a");
    list.setModel(std::make_shared<wb::StringListModel>(std::move(names)));
    int selections = 0;
    list.selectionChanged.connect([&] { ++selections; });
    ctx.update(0);
    ctx.update(0);
    const wb::Widget* const hit = win.widgetAt({100, 150}, PointerType::Touch);
    REQUIRE(hit);
    REQUIRE_FALSE(hit->enabled());
    touch(ctx, win, A::Down, {100, 150});
    touch(ctx, win, A::Up, {100, 150});
    CHECK(selections == 0);
    CHECK_FALSE(list.hasFocus());
    touch(ctx, win, A::Down, {100, 150});
    float y = 150;
    for (int i = 0; i < 40; ++i) touch(ctx, win, A::Move, {100, y -= 50});  // off the window too
    CHECK(list.scrollOffset().y == doctest::Approx(2000));
    touch(ctx, win, A::Cancel, {100, y});
    CHECK(list.scrollOffset().y == doctest::Approx(2000));
    CHECK(selections == 0);
}

TEST_CASE("a pull to refresh starts on a disabled widget") {
    Rows f;
    f.area.setPullToRefresh(true);
    int refreshes = 0;
    f.area.refreshRequested.connect([&] { ++refreshes; });
    f.down({100, 20});
    f.move({100, 60});
    f.move({100, 190});
    f.up({100, 190});
    CHECK(refreshes == 1);
}

TEST_CASE("a drag from a disabled widget in a scaled area under a user scale") {
    for (const bool enabled : {true, false}) {
        CAPTURE(enabled);
        Rows f(enabled ? Press::Enabled : Press::Disabled);
        f.ctx.setUserScale(1.25f);
        f.area.setRenderTransform({.scale = {0.5f, 0.5f}});
        f.ctx.update(0);
        const Vec2 at = f.area.mapToWindow(f.area.bounds().center()) * 1.25f;
        f.down(at);
        f.move(at - Vec2{0, 25});
        CHECK(f.y() == doctest::Approx(40));  // 25 / 1.25 / 0.5
        f.up(at - Vec2{0, 25});
    }
}

TEST_CASE("a finger on a world screen scrolls from a disabled widget") {
    wb::Context ctx;
    wb::WorldScreen screen(ctx, {.size = {200, 200}});
    auto& area = screen.content().add<wb::ScrollArea>();
    area.layout().offsets = {0, 0, 200, 200};
    for (int i = 0; i < 20; ++i) {
        auto& b = area.add<wb::Button>("b");
        b.layout().preferred.h = 40;
        b.setEnabled(false);
    }
    ctx.update(0);
    screen.pointerMove(Vec2{0.5f, 0.75f}, 1, PointerType::Touch);
    screen.pointerDown(0, 1);
    ctx.update(0);
    screen.pointerMove(Vec2{0.5f, 0.5f}, 1, PointerType::Touch);
    ctx.update(0);
    CHECK(area.scrollOffset().y == doctest::Approx(50));
    screen.pointerUp(0, 1);
    ctx.update(0);
}

TEST_CASE("a ScrollArea that keeps the Moves for itself is not scrolled from a disabled widget") {
    struct Keeps : wb::ScrollArea {
        int downs = 0;
        WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
            if (const auto* p = std::get_if<wb::PointerEvent>(&e)) {
                downs += p->action == A::Down ? 1 : 0;
                return true;
            }
            return wb::ScrollArea::handleEvent(e);
        }
    };
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& area = win.root().add<Keeps>();
    auto& b = area.add<wb::Button>("b");
    b.layout().preferred.h = 1000;
    b.setEnabled(false);
    ctx.update(0);
    touch(ctx, win, A::Down, {100, 150});
    touch(ctx, win, A::Move, {100, 50});
    touch(ctx, win, A::Move, {100, 40});
    touch(ctx, win, A::Up, {100, 40});
    CHECK(area.scrollOffset().y == 0);
    CHECK(area.downs == 0);
    CHECK_FALSE(area.state().has(wb::WidgetState::Pressed));
}

TEST_CASE("a press on a disabled widget still closes a popup around which it lies") {
    Rows f;
    auto& popup = f.win.overlay().add<wb::Popup>();
    popup.add<wb::Label>("p");
    popup.openAt(*f.rows[0], {200, 10});
    f.ctx.update(0);
    REQUIRE(popup.isOpen());
    f.down({20, 190});
    CHECK_FALSE(popup.isOpen());
    f.move({20, 100});
    f.up({20, 100});
    CHECK(f.clicks == 0);
}

TEST_CASE("a long menu scrolls from a disabled item and stays open") {
    Rows f;
    auto& menu = f.win.overlay().add<wb::Menu>();
    int chosen = 0;
    for (int i = 0; i < 40; ++i) menu.addAction("Item", [&] { ++chosen; }).setEnabled(false);
    menu.showAt(*f.rows[0], {10, 10});
    f.ctx.update(0);
    f.ctx.update(0);
    const wb::Widget* hit = f.win.widgetAt({40, 150}, PointerType::Touch);
    REQUIRE(hit);
    REQUIRE_FALSE(hit->enabled());
    const float before = hit->bounds().y;
    f.down({40, 150});
    f.move({40, 100});
    f.up({40, 100});
    CHECK(hit->bounds().y == doctest::Approx(before - 50));
    CHECK(menu.isOpen());
    CHECK(chosen == 0);
    CHECK(f.y() == 0);
}
