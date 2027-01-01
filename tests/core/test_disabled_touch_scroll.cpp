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
#include "widgetbox/text_edit.hpp"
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
    Counter() { setHitTestVisible(true); }  // hit where it is empty too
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

// ---- a press that lost its capture leaves nothing behind ------------------------------------------

namespace {

// Consumes the presses, and nothing else of a pointer.
struct TakesDown : wb::Widget {
    WB_TEST_NOINLINE wb::Size measure(wb::Size available) override { return {available.w, 20}; }
    WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
        const auto* p = std::get_if<wb::PointerEvent>(&e);
        return p && p->action == A::Down;
    }
};

// A 300 x 200 window filled by a drag-enabled list of 20-unit rows: 0 to 4 hold an enabled label,
// 8 and 9 an enabled widget that consumes its Down, the others a disabled button.
struct DragList {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::ListView& list = win.root().add<wb::ListView>();
    std::vector<wb::Widget*> inner = std::vector<wb::Widget*>(1000, nullptr);
    int drags = 0, selections = 0;

    explicit DragList(bool mixed = true) {
        list.setRowHeight(20).setSelectionMode(wb::SelectionMode::Multi).setDragEnabled(true);
        list.setDelegate({.create = [](wb::ViewItem& item) -> wb::Widget& {
                              auto& w = item.add<wb::Column>();
                              w.add<wb::Label>("row").layout().preferred = wb::Size{300, 20};
                              auto& b = w.add<wb::Button>("b");
                              b.layout().preferred = wb::Size{300, 20};
                              b.setEnabled(false);
                              w.add<TakesDown>();
                              return w;
                          },
                          .bind = [this, mixed](wb::ViewItem& item, wb::Widget& w) {
                              const std::size_t i = item.index();
                              const auto kids = w.children();
                              for (const auto& c : kids) {
                                  const bool label = dynamic_cast<wb::Label*>(c.get()) != nullptr;
                                  const bool button = dynamic_cast<wb::Button*>(c.get()) != nullptr;
                                  const bool wanted = !mixed || i < 5         ? label
                                                      : i < 8 || i >= 10 ? button
                                                                              : !label && !button;
                                  c->setVisible(wanted, wb::Transition::Immediate);
                                  if (wanted) inner[i] = c.get();
                              }
                          }});
        list.setModel(std::make_shared<wb::StringListModel>(std::vector<std::string>(1000, "a")));
        list.dragStarting.connect([this](auto&&...) { ++drags; });
        list.selectionChanged.connect([this] { ++selections; });
        ctx.update(0);
        ctx.update(0);
    }
    static Vec2 at(int row) { return {50, 20.f * static_cast<float>(row) + 10}; }
    void send(A a, Vec2 p, PointerType type = PointerType::Touch, int button = 0) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, type, p, button, 1});
        ctx.update(0);
    }
};

struct Loss {
    const char* name;
    std::function<void(wb::Window&, wb::Widget&)> take, giveBack;
};

// What takes a press from the widget that holds it.
std::vector<Loss> losses() {
    const auto owner = std::make_shared<int>(1);
    const auto nothing = [](wb::Window&, wb::Widget&) {};
    return {{"disabled", [](wb::Window&, wb::Widget& w) { w.setEnabled(false); },
             [](wb::Window&, wb::Widget& w) { w.setEnabled(true); }},
            {"hidden", [](wb::Window&, wb::Widget& w) { w.setVisible(false, wb::Transition::Immediate); },
             [](wb::Window&, wb::Widget& w) { w.setVisible(true, wb::Transition::Immediate); }},
            {"removed", [](wb::Window&, wb::Widget& w) { w.remove(wb::Transition::Immediate); }, nothing},
            {"moved", [](wb::Window& win, wb::Widget& w) { CHECK(w.moveTo(win.overlay())); },
             [](wb::Window&, wb::Widget& w) { w.remove(wb::Transition::Immediate); }},
            {"input block", [owner](wb::Window& win, wb::Widget&) { wb::detail::InputBlockHook::block(win, owner); },
             [owner](wb::Window& win, wb::Widget&) { wb::detail::InputBlockHook::release(win, owner.get()); }},
            {"modal",
             [](wb::Window& win, wb::Widget&) {
                 auto& m = win.overlay().add<wb::Panel>();
                 win.context().update(0);
                 win.pushModal(m);
             },
             [](wb::Window& win, wb::Widget&) { win.overlay().children().back()->remove(wb::Transition::Immediate); }}};
}

}  // namespace

TEST_CASE("a row press that lost its capture starts no row drag later") {
    for (const Loss& l : losses()) {
        for (const int next : {7, 8}) {  // a disabled row, and an enabled one the list hears no Down of
            CAPTURE(std::string(l.name));
            CAPTURE(next);
            DragList f;
            wb::Widget& pressed = *f.inner[1];
            f.send(A::Down, DragList::at(1));
            f.ctx.update(0.1);
            l.take(f.win, pressed);
            f.send(A::Up, DragList::at(1));
            l.giveBack(f.win, pressed);
            f.ctx.update(1);
            f.ctx.update(0);
            f.send(A::Down, DragList::at(next));
            f.send(A::Move, DragList::at(next) - Vec2{0, 60});
            CHECK(f.drags == 0);
            CHECK_FALSE(f.ctx.dragActive());
            CHECK(f.selections == 0);
            CHECK(f.list.selection().empty());
            // The list cannot pan a finger whose Down a child kept.
            CHECK(f.list.scrollOffset().y == doctest::Approx(next == 7 ? 60 : 0));
            f.send(A::Up, DragList::at(next) - Vec2{0, 60});
            CHECK(f.selections == 0);
        }
    }
}

TEST_CASE("a row press whose Up a child kept starts no row drag later") {
    DragList f;
    struct KeepsUp : wb::Widget {
        WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
            const auto* p = std::get_if<wb::PointerEvent>(&e);
            return p && p->action == A::Up;
        }
    };
    auto& w = f.inner[1]->parent()->add<KeepsUp>();
    f.inner[1]->setVisible(false, wb::Transition::Immediate);
    w.layout().preferred = wb::Size{300, 20};
    f.ctx.update(0);
    f.send(A::Down, DragList::at(1));
    f.send(A::Up, DragList::at(1));
    f.ctx.update(1);
    f.send(A::Down, DragList::at(7));
    f.send(A::Move, DragList::at(7) - Vec2{0, 60});
    CHECK(f.drags == 0);
    CHECK(f.list.scrollOffset().y == doctest::Approx(60));
}

TEST_CASE("a row press that a widget around the list took leaves nothing behind") {
    struct Takes : wb::Column {
        WB_TEST_NOINLINE bool handleEvent(const wb::Event& e) override {
            const auto* p = std::get_if<wb::PointerEvent>(&e);
            return p && p->action == A::Move && capturePointer(*p);
        }
    };
    DragList f(false);
    auto& outer = f.win.root().add<Takes>();
    REQUIRE(f.list.moveTo(outer));
    f.list.layout().preferred = wb::Size{300, 200};
    f.ctx.update(0);
    f.ctx.update(0);
    f.send(A::Down, DragList::at(1), PointerType::Mouse);
    f.send(A::Move, DragList::at(1) + Vec2{1, 0}, PointerType::Mouse);
    REQUIRE(outer.state().has(wb::WidgetState::Pressed));
    f.send(A::Up, DragList::at(1), PointerType::Mouse);
    const wb::Rect b = f.list.bounds();
    f.send(A::Down, {b.x + b.w - 3, 4}, PointerType::Mouse);
    f.send(A::Move, {b.x + b.w - 3, 60}, PointerType::Mouse);
    CHECK(f.drags == 0);
    CHECK(f.list.scrollOffset().y > 100);
    f.send(A::Up, {b.x + b.w - 3, 60}, PointerType::Mouse);
}

TEST_CASE("a mouse press on a row that lost its capture leaves nothing behind") {
    for (const Loss& l : losses()) {
        for (const bool several : {false, true}) {
            CAPTURE(std::string(l.name));
            CAPTURE(several);
            DragList f(false);
            wb::ItemSelection rows;
            rows.add(1, several ? 999 : 1);
            f.list.setSelection(rows);
            f.ctx.update(0);
            const std::size_t selected = f.list.selection().count();
            f.selections = 0;
            wb::Widget& pressed = *f.inner[1];
            f.send(A::Down, DragList::at(1), PointerType::Mouse);
            l.take(f.win, pressed);
            f.send(A::Up, DragList::at(1), PointerType::Mouse);
            l.giveBack(f.win, pressed);
            f.ctx.update(0);
            // The scrollbar: the list holds that press itself, and its rows do not.
            const wb::Rect b = f.list.bounds();
            f.send(A::Down, {b.x + b.w - 3, 4}, PointerType::Mouse);
            f.send(A::Move, {b.x + b.w - 3, 60}, PointerType::Mouse);
            CHECK(f.drags == 0);
            CHECK(f.list.scrollOffset().y > 100);
            f.send(A::Up, {b.x + b.w - 3, 60}, PointerType::Mouse);
            CHECK(f.selections == 0);
            CHECK(f.list.selection().count() == selected);
        }
    }
}

TEST_CASE("a text editor's touch hold that lost its capture leaves nothing behind") {
    for (const bool tap : {false, true}) {
        CAPTURE(tap);
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        auto& te = win.root().add<wb::TextEdit>();
        std::string text;
        for (int i = 0; i < 100; ++i) text += "word word word word\n";
        te.setText(text);
        auto& b = te.add<wb::Button>("b");  // an app's own child, over the text
        b.setEnabled(false);
        ctx.update(0);
        b.arrange({100, 100, 100, 40});
        te.focus();
        ctx.update(0);
        REQUIRE(win.widgetAt({150, 120}, PointerType::Touch) == &b);
        touch(ctx, win, A::Down, {30, 30});
        if (!tap) ctx.update(1);  // the hold selects a word
        const auto owner = std::make_shared<int>(1);
        wb::detail::InputBlockHook::block(win, owner);
        touch(ctx, win, A::Up, {30, 30});
        wb::detail::InputBlockHook::release(win, owner.get());
        ctx.update(0);
        REQUIRE(te.hasFocus());
        const auto before = te.selections();
        const std::vector<wb::TextSelection> was(before.begin(), before.end());
        touch(ctx, win, A::Down, {150, 120});
        touch(ctx, win, A::Move, {150, 60});
        CHECK(te.scrollOffset().y == doctest::Approx(60));
        touch(ctx, win, A::Up, {150, 60});
        const auto after = te.selections();
        CHECK(std::vector<wb::TextSelection>(after.begin(), after.end()) == was);
    }
}

TEST_CASE("a press that a handler takes from its row leaves nothing behind") {
    for (const bool several : {false, true}) {
        CAPTURE(several);
        DragList f(false);
        wb::ItemSelection rows;
        rows.add(1, several ? 999 : 1);
        f.list.setSelection(rows);
        f.ctx.update(0);
        const std::size_t selected = f.list.selection().count();
        const auto owner = std::make_shared<int>(1);
        f.list.focused.connect([&] { wb::detail::InputBlockHook::block(f.win, owner); });
        f.send(A::Down, DragList::at(1), PointerType::Mouse);
        f.send(A::Up, DragList::at(1), PointerType::Mouse);
        wb::detail::InputBlockHook::release(f.win, owner.get());
        f.ctx.update(0);
        const wb::Rect b = f.list.bounds();
        f.send(A::Down, {b.x + b.w - 3, 4}, PointerType::Mouse);
        f.send(A::Move, {b.x + b.w - 3, 60}, PointerType::Mouse);
        CHECK(f.drags == 0);
        CHECK(f.list.scrollOffset().y > 100);
        f.send(A::Up, {b.x + b.w - 3, 60}, PointerType::Mouse);
        CHECK(f.list.selection().count() == selected);
    }
}

TEST_CASE("a touch hold whose finger a handler took leaves no drag in a text editor") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    auto& te = win.root().add<wb::TextEdit>();
    std::string text;
    for (int i = 0; i < 100; ++i) text += "word word word word\n";
    te.setText(text);
    auto& b = te.add<wb::Button>("b");
    b.setEnabled(false);
    ctx.update(0);
    b.arrange({100, 100, 100, 40});
    te.focus();
    ctx.update(0);
    const auto owner = std::make_shared<int>(1);
    int blocks = 0;
    te.selectionChanged.connect([&] {
        if (!blocks++) wb::detail::InputBlockHook::block(win, owner);
    });
    touch(ctx, win, A::Down, {30, 30});
    ctx.update(1);
    CHECK(blocks == 1);
    touch(ctx, win, A::Up, {30, 30});
    wb::detail::InputBlockHook::release(win, owner.get());
    ctx.update(0);
    touch(ctx, win, A::Down, {150, 120});
    touch(ctx, win, A::Move, {150, 60});
    CHECK(te.scrollOffset().y == doctest::Approx(60));
    CHECK(blocks == 1);
    touch(ctx, win, A::Up, {150, 60});
}

// ---- a press on a disabled widget is the window's until it lifts ----------------------------------

namespace {

// Three Counters side by side in a window, the first with a disabled button over all of it.
// With `area`, they lie in a ScrollArea that scrolls.
struct Dead {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size{300, 200}});
    wb::Window& other = ctx.createWindow({.size{300, 200}});
    wb::ScrollArea* area = nullptr;
    wb::Canvas* canvas = nullptr;
    Counter *first = nullptr, *second = nullptr, *outside = nullptr;
    wb::Button* button = nullptr;
    int hovers = 0;

    explicit Dead(bool scrolls) {
        wb::Widget* parent = &win.root();
        if (scrolls) parent = area = &win.root().add<wb::ScrollArea>();
        canvas = &parent->add<wb::Canvas>();
        canvas->layout().preferred = wb::Size{300, 1000};
        const auto make = [&](wb::Widget& p, float x) {
            auto& c = p.add<Counter>();
            c.layout().offsets = {x, 0, x + 100, 200};
            return &c;
        };
        first = make(*canvas, 0);
        second = make(*canvas, 100);
        button = &first->add<wb::Button>("b");
        button->layout().preferred = wb::Size{100, 200};
        button->setEnabled(false);
        auto& c = other.root().add<wb::Canvas>();
        outside = make(c, 0);
        for (Counter* w : {first, second, outside}) w->hoverChanged.connect([this](bool) { ++hovers; });
        ctx.update(0);
    }
    int heard() const { return first->events + second->events + outside->events; }
};

}  // namespace

TEST_CASE("no widget hears the rest of a press on a disabled widget") {
    for (const bool scrolls : {false, true}) {
        for (const PointerType type : {PointerType::Touch, PointerType::Pen}) {
            for (const A end : {A::Up, A::Cancel}) {
                CAPTURE(scrolls);
                CAPTURE(static_cast<int>(type));
                CAPTURE(static_cast<int>(end));
                Dead f(scrolls);
                const auto send = [&](A a, Vec2 p, wb::Window* w = nullptr) {
                    touch(f.ctx, w ? *w : f.win, a, p, 1, 0, type);
                };
                send(A::Down, {98, 100});
                send(A::Move, {102, 100});  // onto the card beside it, inside the slop
                send(A::Move, {150, 100});  // sideways, which scrolls nothing
                send(A::Move, {250, 100});  // the canvas
                send(A::Move, {50, 100}, &f.other);
                send(A::Move, {150, 100});
                f.canvas->add<wb::Label>("x");  // a layout looks up again what a resting pen is over
                f.ctx.update(0);
                CHECK(f.hovers == 0);
                f.button->setEnabled(true);
                send(A::Move, {50, 100});
                f.ctx.update(0);
                CHECK(f.heard() == 0);
                CHECK(f.hovers == 0);
                CHECK_FALSE(f.button->state().has(wb::WidgetState::Hovered));
                int clicks = 0;
                f.button->onClick([&] { ++clicks; });
                send(end, {150, 100});
                CHECK(f.heard() == 0);
                CHECK(clicks == 0);
                // The next press is an ordinary one.
                send(A::Down, {150, 100});
                send(A::Up, {150, 100});
                CHECK(f.second->events == 2);
                if (type == PointerType::Pen) {
                    const int was = f.second->events;
                    send(A::Move, {151, 100});
                    CHECK(f.second->events == was + 1);
                    CHECK(f.second->state().has(wb::WidgetState::Hovered));
                }
            }
        }
    }
}

TEST_CASE("the rest of a press on a disabled widget that lifts in another window") {
    for (const PointerType type : {PointerType::Touch, PointerType::Pen}) {
        for (const bool gone : {false, true}) {
            CAPTURE(static_cast<int>(type));
            CAPTURE(gone);
            Dead f(true);
            touch(f.ctx, f.win, A::Down, {50, 100}, 1, 0, type);
            if (gone) f.ctx.destroyWindow(f.win);
            f.ctx.update(0);
            touch(f.ctx, f.other, A::Move, {50, 100}, 1, 0, type);
            touch(f.ctx, f.other, A::Up, {50, 100}, 1, 0, type);
            CHECK(f.outside->events == 0);
            touch(f.ctx, f.other, A::Move, {51, 100}, 1, 0, type);  // as before: a pen hovers again
            CHECK(f.outside->events == 1);
        }
    }
}

TEST_CASE("the release that its destroyed window gets ends a press on a disabled widget") {
    Dead f(true);
    const wb::WindowId id = f.win.id();
    touch(f.ctx, f.win, A::Down, {50, 100}, 1, 0, PointerType::Pen);
    f.ctx.destroyWindow(f.win);
    f.ctx.update(0);
    f.ctx.queueEvent(id, wb::PointerEvent{A::Up, PointerType::Pen, {50, 100}, 0, 1});
    touch(f.ctx, f.other, A::Move, {50, 100}, 1, 0, PointerType::Pen);
    CHECK(f.outside->events == 1);
}

TEST_CASE("another window hears nothing of a finger whose pan runs") {
    Dead f(true);
    touch(f.ctx, f.win, A::Down, {50, 100});
    touch(f.ctx, f.win, A::Move, {50, 60});
    CHECK(f.area->scrollOffset().y == doctest::Approx(40));
    touch(f.ctx, f.other, A::Move, {50, 50});
    CHECK(f.outside->events == 0);
    touch(f.ctx, f.win, A::Move, {50, 50});
    CHECK(f.area->scrollOffset().y == doctest::Approx(50));
    touch(f.ctx, f.win, A::Up, {50, 50});
    CHECK(f.heard() == 0);
}

TEST_CASE("a dead press stays dead when its widget, a modal or an input block ends the scrolling") {
    for (const Loss& l : losses()) {
        if (std::string(l.name) == "disabled") continue;
        for (const PointerType type : {PointerType::Touch, PointerType::Pen}) {
            CAPTURE(std::string(l.name));
            CAPTURE(static_cast<int>(type));
            Dead f(true);
            touch(f.ctx, f.win, A::Down, {50, 100}, 1, 0, type);
            wb::Widget& b = *f.button;
            l.take(f.win, b);
            l.giveBack(f.win, b);
            f.ctx.update(0);
            touch(f.ctx, f.win, A::Move, {150, 100}, 1, 0, type);
            touch(f.ctx, f.win, A::Up, {150, 100}, 1, 0, type);
            CHECK(f.heard() == 0);
            CHECK(f.area->scrollOffset().y == 0);
        }
    }
    // The Up that an input block keeps ends the press all the same.
    Dead f(true);
    touch(f.ctx, f.win, A::Down, {50, 100}, 1, 0, PointerType::Pen);
    const auto owner = std::make_shared<int>(1);
    wb::detail::InputBlockHook::block(f.win, owner);
    touch(f.ctx, f.win, A::Up, {50, 100}, 1, 0, PointerType::Pen);
    wb::detail::InputBlockHook::release(f.win, owner.get());
    touch(f.ctx, f.win, A::Move, {150, 100}, 1, 0, PointerType::Pen);
    CHECK(f.second->events == 1);
}

TEST_CASE("a second finger beside a dead press") {
    for (const bool scrolls : {false, true}) {
        CAPTURE(scrolls);
        Dead f(scrolls);
        touch(f.ctx, f.win, A::Down, {50, 100}, 1);
        touch(f.ctx, f.win, A::Down, {150, 100}, 2);
        touch(f.ctx, f.win, A::Move, {151, 100}, 2);
        touch(f.ctx, f.win, A::Move, {150, 100}, 1);
        touch(f.ctx, f.win, A::Up, {151, 100}, 2);
        CHECK(f.second->events == 3);
        touch(f.ctx, f.win, A::Up, {150, 100}, 1);
        CHECK(f.second->events == 3);
        CHECK(f.first->events == 0);
    }
}

TEST_CASE("a pen's second button joins its dead press") {
    Dead f(true);
    const auto send = [&](A a, Vec2 p, int button) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Pen, p, button, 1});
        f.ctx.update(0);
    };
    send(A::Down, {50, 100}, 0);
    send(A::Down, {150, 100}, 2);
    send(A::Up, {150, 100}, 0);
    send(A::Move, {150, 110}, 0);
    send(A::Up, {150, 100}, 2);
    CHECK(f.heard() == 0);
    send(A::Move, {150, 110}, 0);
    CHECK(f.second->events == 1);
}

TEST_CASE("a sticky drag does not take a pen's dead press") {
    Dead f(true);
    touch(f.ctx, f.win, A::Down, {50, 100}, 1, 0, PointerType::Pen);
    wb::DragData data;
    data.setText(std::string(wb::kTextFormat), "x");
    int overs = 0;
    f.second->setDropHandler({.over = [&](const wb::DragEvent&) {
                                  ++overs;
                                  return wb::DropAction::Copy;
                              },
                              .leave = {},
                              .drop = {}});
    REQUIRE(f.ctx.startStickyDrag(*f.second, std::move(data), {}));
    touch(f.ctx, f.win, A::Move, {150, 100}, 1, 0, PointerType::Pen);
    touch(f.ctx, f.win, A::Up, {150, 100}, 1, 0, PointerType::Pen);
    CHECK(f.ctx.dragActive());
    CHECK(overs == 0);
    CHECK(f.heard() == 0);
    touch(f.ctx, f.win, A::Move, {150, 100}, 1, 0, PointerType::Pen);  // it lifted, and hovers
    CHECK(overs > 0);
    f.ctx.cancelDrag();
}

TEST_CASE("a mouse that was pressed on a disabled widget is heard as before") {
    Dead f(true);
    touch(f.ctx, f.win, A::Down, {50, 100}, 0, 0, PointerType::Mouse);
    touch(f.ctx, f.win, A::Move, {150, 100}, 0, 0, PointerType::Mouse);
    CHECK(f.second->events == 1);
    CHECK(f.second->state().has(wb::WidgetState::Hovered));
    touch(f.ctx, f.win, A::Up, {150, 100}, 0, 0, PointerType::Mouse);
    CHECK(f.second->events == 2);
}

TEST_CASE("a world screen's pointer is another than the window's of the same number") {
    Dead f(true);
    wb::WorldScreen screen(f.ctx, {.size = {200, 200}});
    auto& c = screen.content().add<Counter>();
    c.layout().offsets = {0, 0, 200, 200};
    f.ctx.update(0);
    touch(f.ctx, f.win, A::Down, {50, 100});
    screen.pointerMove(Vec2{0.5f, 0.5f}, 1, PointerType::Touch);
    screen.pointerDown(0, 1);
    screen.pointerUp(0, 1);
    f.ctx.update(0);
    CHECK(c.events >= 2);
    touch(f.ctx, f.win, A::Move, {150, 100});
    touch(f.ctx, f.win, A::Up, {150, 100});
    CHECK(f.heard() == 0);
}

// ---- what shields the area under it ---------------------------------------------------------------

TEST_CASE("a pen's cancelled dead press hovers what is under the pen") {
    for (const bool enabledMeanwhile : {false, true}) {
        CAPTURE(enabledMeanwhile);
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{300, 200}});
        auto& b = win.root().add<wb::Button>("b");
        ctx.update(0);
        b.setEnabled(false);
        const Vec2 at = b.bounds().center();
        touch(ctx, win, A::Down, at, 1, 0, PointerType::Pen);
        if (enabledMeanwhile) b.setEnabled(true);
        ctx.update(0);
        CHECK_FALSE(b.state().has(wb::WidgetState::Hovered));
        touch(ctx, win, A::Cancel, at, 1, 0, PointerType::Pen);
        CHECK(b.state().has(wb::WidgetState::Hovered) == enabledMeanwhile);
    }
}

TEST_CASE("a find bar with disabled parts shields its editor from a finger, and lets the wheel through") {
    for (const bool whole : {false, true}) {
        CAPTURE(whole);
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{600, 300}});
        auto& te = win.root().add<wb::TextEdit>();
        std::string text;
        for (int i = 0; i < 100; ++i) text += "word\n";
        te.setText(text);
        ctx.update(0);
        te.openFind();
        ctx.update(0);
        ctx.update(0);
        wb::TextFindBar& bar = *te.findBar();
        if (whole) bar.setEnabled(false);
        else bar.findField().setEnabled(false);
        te.setScrollOffset({0, 0});
        ctx.update(0);
        const Vec2 at = bar.findField().bounds().center();
        const wb::Widget* const hit = win.widgetAt(at, PointerType::Touch);
        REQUIRE(hit);
        REQUIRE_FALSE(hit->enabled());
        for (const PointerType type : {PointerType::Touch, PointerType::Pen}) {
            touch(ctx, win, A::Down, at, 1, 0, type);
            touch(ctx, win, A::Move, at + Vec2{0, 100}, 1, 0, type);
            touch(ctx, win, A::Move, at - Vec2{0, 60}, 1, 0, type);
            touch(ctx, win, A::Up, at - Vec2{0, 60}, 1, 0, type);
            CHECK(te.scrollOffset().y == 0);
        }
        wheel(ctx, win, at, {0, -1});
        const float y = te.scrollOffset().y;
        CHECK(y > 0);
        te.setScrollOffset({0, 0});
        bar.setEnabled(true);
        bar.findField().setEnabled(true);
        ctx.update(0);
        wheel(ctx, win, at, {0, -1});
        CHECK(te.scrollOffset().y == y);  // as over an enabled part
    }
}

TEST_CASE("an overscroll that springs back is caught over disabled widgets as over enabled ones") {
    std::vector<float> want;
    for (const Press press : {Press::Enabled, Press::Disabled}) {
        CAPTURE(static_cast<int>(press));
        Rows f(press);
        wb::GestureSettings g = f.ctx.gestureSettings();
        g.overscroll = wb::Overscroll::Bounce;
        f.ctx.setGestureSettings(g);
        std::vector<float> got;
        const auto note = [&] { got.push_back(f.buttons[0]->bounds().y); };
        f.down({100, 50});
        f.move({100, 150});
        f.ctx.update(0);
        note();
        f.up({100, 150});
        f.ctx.update(0.05);
        note();
        f.down({100, 60}, 2);
        f.move({100, 90}, 2);
        f.ctx.update(0);
        note();
        f.up({100, 90}, 2);
        for (int i = 0; i < 60; ++i) f.ctx.update(0.05);
        note();
        CHECK(got[0] > 0);
        CHECK(got.back() == doctest::Approx(0));
        if (press == Press::Enabled) want = got;
        CHECK(got == want);
        CHECK(f.clicks == 0);
    }
}
