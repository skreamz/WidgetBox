// Overscroll (Layer 4a, Task 7): the rubber-band bounce and the paint-only stretch a touch pan or
// a fling shows past a ScrollArea's end.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/item_model.hpp"
#include "widgetbox/list_view.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::Overscroll;
using wb::PointerAction;
using wb::PointerType;
using wb::ScrollArea;

constexpr double kFrame = 1.0 / 60;

// The rubber band's displacement for a finger excess x on an axis of extent d.
float band(float x, float d) { return (1 - 1 / (x * ScrollArea::kOverscrollResistance / d + 1)) * d; }

void touch(wb::Context& c, wb::Window& w, PointerAction a, wb::Vec2 p, double dt = kFrame) {
    c.queueEvent(w.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
    c.update(dt);
}

// A 300 x 200 window filled by a ScrollArea holding `n` plain rows 40 high (content 1000 for 25).
struct Rig {
    wb::Context ctx;
    wb::Window& win;
    ScrollArea* sa = nullptr;
    std::vector<wb::Widget*> rows;
    int scrolls = 0;

    explicit Rig(Overscroll mode, int n = 25, float dpi = 1) : win(ctx.createWindow({.size{300, 200}, .dpiScale = dpi})) {
        ctx.setGestureSettings({.overscroll = mode});
        sa = &win.root().add<ScrollArea>();
        for (int i = 0; i < n; ++i) {
            auto& r = sa->add<wb::Widget>();
            r.layout().preferred.h = 40;
            rows.push_back(&r);
        }
        sa->onScrolled([this](wb::Vec2) { ++scrolls; });
        ctx.update(0);
    }
    void pt(PointerAction a, wb::Vec2 p, double dt = kFrame) { touch(ctx, win, a, p, dt); }
    // A touch pan from (100, 50) down by `by` (up when negative) in steps of 20, held there.
    void pull(float by) {
        float y = 50;
        pt(PointerAction::Down, {100, y});
        const float step = by > 0 ? 20.f : -20.f;
        while (std::abs(50 + by - y) > 20) pt(PointerAction::Move, {100, y += step});
        pt(PointerAction::Move, {100, 50 + by});
    }
    // A pull of `by`, the finger resting, then lifted: the spring is running.
    void pullAndRelease(float by) {
        pull(by);
        ctx.update(0.2);  // a rest: no fling velocity is left in the window
        pt(PointerAction::Up, {100, 50 + by});
    }
};

// A plain rectangle of one colour (no anti-aliasing fringe: an axis-aligned fillRect).
constexpr wb::Color kBlockColor{12, 34, 56, 255};
struct Block : wb::Widget {
    void paint(wb::Painter& p) override { p.fillRect(bounds(), kBlockColor); }
};

bool finite(wb::Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

}  // namespace

TEST_CASE("Off keeps today's clamp") {
    Rig r(Overscroll::Off);
    CHECK(r.sa->overscrollStyle() == Overscroll::Off);
    r.pull(100);
    CHECK(r.sa->scrollOffset().y == 0);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    CHECK(r.rows[0]->bounds().y == 0);
}

TEST_CASE("a bare Context's platform overscroll is Off") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& sa = win.root().add<ScrollArea>();
    sa.add<wb::Widget>().layout().preferred.h = 1000;
    ctx.update(0);
    CHECK(sa.style().overscroll == Overscroll::Platform);
    CHECK(sa.overscrollStyle() == Overscroll::Off);
}

TEST_CASE("bounce follows the finger past the edge on the rubber-band curve") {
    Rig r(Overscroll::Bounce);
    REQUIRE(r.sa->overscrollStyle() == Overscroll::Bounce);
    r.pull(100);
    const float expected = -(1 - 1 / (100 * 0.55f / 200 + 1)) * 200;
    CHECK(r.sa->scrollOffset().y == 0);
    CHECK(std::abs(r.sa->overscroll().y - expected) < 0.01f);
    CHECK(std::abs(r.sa->overscroll().y + 43.14f) < 0.01f);
    CHECK(r.sa->overscroll().x == 0);
    CHECK(std::abs(r.rows[0]->bounds().y - 43.14f) < 0.01f);
    CHECK(std::abs(r.rows[1]->bounds().y - 83.14f) < 0.01f);
    CHECK(r.scrolls == 0);
    // Past the end: positive, the content pulled up.
    Rig e(Overscroll::Bounce);
    e.sa->setScrollOffset({0, 800});
    e.ctx.update(0);
    e.pull(-100);
    CHECK(e.sa->scrollOffset().y == 800);
    CHECK(std::abs(e.sa->overscroll().y - 43.14f) < 0.01f);
    CHECK(std::abs(e.rows[0]->bounds().y - (-800 - 43.14f)) < 0.01f);
}

TEST_CASE("a bounce springs back on release and ends at rest") {
    Rig r(Overscroll::Bounce);
    r.pullAndRelease(100);
    float last = std::abs(r.sa->overscroll().y);
    REQUIRE(last > 40);
    REQUIRE(r.ctx.timeUntilNextTimer().has_value());
    int frames = 0;
    while (r.sa->overscroll().y != 0 && frames < 60) {
        r.ctx.update(kFrame);
        ++frames;
        const float now = std::abs(r.sa->overscroll().y);
        CHECK(now <= last);
        CHECK(std::abs(r.rows[0]->bounds().y - now) < 0.001f);
        last = now;
    }
    CHECK(frames < 60);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    CHECK(r.rows[0]->bounds().y == 0);
    CHECK(r.sa->scrollOffset().y == 0);
    CHECK_FALSE(r.ctx.timeUntilNextTimer().has_value());
    CHECK_FALSE(r.sa->flinging());
    CHECK(r.scrolls == 0);
}

TEST_CASE("a fling into the edge hands its velocity to the bounce") {
    Rig r(Overscroll::Bounce);
    r.sa->setScrollOffset({0, 39});
    r.ctx.update(0);
    r.pt(PointerAction::Down, {100, 50}, 0.01);
    for (float y : {59.f, 64.f, 69.f}) r.pt(PointerAction::Move, {100, y}, 0.01);
    r.pt(PointerAction::Up, {100, 69}, 0.01);
    REQUIRE(r.sa->scrollOffset().y == doctest::Approx(20));
    REQUIRE(r.sa->flinging());
    REQUIRE(r.sa->overscroll().y == 0);
    float prev = r.sa->scrollOffset().y, v = 0, peak = 0;
    bool reached = false, returned = false;
    int frames = 0;
    for (; frames < 240 && r.ctx.timeUntilNextTimer(); ++frames) {
        r.ctx.update(kFrame);
        const float off = r.sa->scrollOffset().y, o = r.sa->overscroll().y;
        CHECK(finite(r.sa->overscroll()));
        if (!reached) {
            if (off == 0) {
                reached = true;
                // The speed of the frame before (an upper bound of the speed at the edge).
                CHECK(v > 0);
            } else {
                v = (prev - off) / static_cast<float>(kFrame);
                CHECK(o == 0);
            }
        } else {
            CHECK(off == 0);
            if (returned) CHECK(o == 0);
            CHECK(o <= 0);  // one sign: past the start
            if (o == 0 && peak > 0) returned = true;
            peak = std::max(peak, -o);
        }
        prev = off;
    }
    CHECK(reached);
    CHECK(peak > 0);
    CHECK(peak <= v / (12 * std::exp(1.f)) + 1);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    CHECK_FALSE(r.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("a fling into the edge with overscroll Off still stops there") {
    Rig r(Overscroll::Off);
    r.sa->setScrollOffset({0, 39});
    r.ctx.update(0);
    r.pt(PointerAction::Down, {100, 50}, 0.01);
    for (float y : {59.f, 64.f, 69.f}) r.pt(PointerAction::Move, {100, y}, 0.01);
    r.pt(PointerAction::Up, {100, 69}, 0.01);
    REQUIRE(r.sa->flinging());
    r.ctx.update(0.5);
    r.ctx.update(0.5);
    CHECK(r.sa->scrollOffset().y == 0);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    CHECK_FALSE(r.sa->flinging());
}

TEST_CASE("catching a bounce continues from where it is") {
    Rig r(Overscroll::Bounce);
    r.pullAndRelease(100);
    for (int i = 0; i < 5; ++i) r.ctx.update(kFrame);
    const float caught = r.sa->overscroll().y;
    REQUIRE(caught < -5);
    REQUIRE(caught > -43);
    r.pt(PointerAction::Down, {100, 100}, 0);
    CHECK(r.sa->overscroll().y == caught);
    r.ctx.update(kFrame);
    CHECK(r.sa->overscroll().y == caught);  // held
    // The pan restarts from the excess that gives `caught`.
    const float x0 = -caught / (ScrollArea::kOverscrollResistance * (1 + caught / 200));
    r.pt(PointerAction::Move, {100, 110});
    float last = r.sa->overscroll().y;
    CHECK(last < caught);
    CHECK(std::abs(-last - band(x0 + 10, 200)) < 0.01f);
    for (float y = 111; y <= 115; ++y) {
        r.pt(PointerAction::Move, {100, y});
        CHECK(r.sa->overscroll().y < last);
        last = r.sa->overscroll().y;
    }
    // Released: it springs back.
    r.pt(PointerAction::Up, {100, 115});
    for (int i = 0; i < 90; ++i) r.ctx.update(kFrame);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    CHECK_FALSE(r.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("a tap during a bounce holds it, and the lift springs it back") {
    Rig r(Overscroll::Bounce);
    r.pullAndRelease(100);
    r.ctx.update(kFrame);
    const float caught = r.sa->overscroll().y;
    r.pt(PointerAction::Down, {100, 100}, 0);
    r.pt(PointerAction::Up, {100, 100});
    for (int i = 0; i < 90; ++i) r.ctx.update(kFrame);
    CHECK(caught != 0);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    CHECK_FALSE(r.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("stretch scales the painted content about the pulled edge and leaves bounds alone") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}, .dpiScale = 2});
    ctx.setGestureSettings({.overscroll = Overscroll::Stretch});
    auto& sa = win.root().add<ScrollArea>();
    sa.add<wb::Widget>().layout().preferred.h = 100;
    auto& panel = sa.add<Block>();
    panel.layout().preferred.h = 50;
    sa.add<wb::Widget>().layout().preferred.h = 850;
    ctx.update(0);
    REQUIRE(sa.overscrollStyle() == Overscroll::Stretch);
    // band(x) = 40 for x = 40 / (0.55 * (1 - 40 / 200)).
    const float x = 40 / (ScrollArea::kOverscrollResistance * 0.8f);
    touch(ctx, win, PointerAction::Down, {100, 20});
    touch(ctx, win, PointerAction::Move, {100, 20 + x});
    REQUIRE(std::abs(sa.overscroll().y + 40) < 0.01f);
    CHECK(sa.scrollOffset().y == 0);
    CHECK(panel.bounds().y == 100);
    CHECK(panel.bounds().h == 50);
    const std::uint32_t color = kBlockColor.packABGR();
    const wb::DrawList& dl = ctx.paintWindow(win);
    float lo = std::numeric_limits<float>::infinity(), hi = -lo;
    for (const auto& v : dl.vertices) {
        if (v.color != color) continue;
        lo = std::min(lo, v.pos.y);
        hi = std::max(hi, v.pos.y);
    }
    REQUIRE(std::isfinite(lo));
    // Layout units: the vertices are in pixels (dpi 2).
    CHECK(std::abs(lo / 2 - 105) < 0.01f);
    CHECK(std::abs(hi / 2 - 157.5f) < 0.01f);
    // Released: the stretch springs back and the paint returns to the bounds.
    touch(ctx, win, PointerAction::Up, {100, 20 + x}, 0.2);
    for (int i = 0; i < 90; ++i) ctx.update(kFrame);
    CHECK(sa.overscroll() == wb::Vec2{0, 0});
    CHECK_FALSE(ctx.timeUntilNextTimer().has_value());
    const wb::DrawList& rest = ctx.paintWindow(win);
    lo = std::numeric_limits<float>::infinity();
    for (const auto& v : rest.vertices)
        if (v.color == color) lo = std::min(lo, v.pos.y);
    CHECK(std::abs(lo / 2 - 100) < 0.01f);
}

TEST_CASE("wheel, keys and thumb drags never overscroll") {
    Rig r(Overscroll::Bounce);
    r.ctx.queueEvent(r.win.id(), wb::ScrollEvent{{100, 100}, {0, 5}});
    r.ctx.update(0);
    CHECK(r.sa->scrollOffset().y == 0);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    r.ctx.queueEvent(r.win.id(), wb::ScrollEvent{{100, 100}, {0, -100}});
    r.ctx.update(0);
    CHECK(r.sa->scrollOffset().y == 800);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    // Keys, with the viewport focused.
    r.ctx.queueEvent(r.win.id(), wb::KeyEvent{wb::Key::Tab, true, false, {}});
    r.ctx.update(0);
    REQUIRE(r.sa->hasFocus());
    for (wb::Key k : {wb::Key::PageDown, wb::Key::End, wb::Key::Down, wb::Key::Home, wb::Key::Up, wb::Key::PageUp}) {
        r.ctx.queueEvent(r.win.id(), wb::KeyEvent{k, true, false, {}});
        r.ctx.update(kFrame);
        CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    }
    CHECK(r.sa->scrollOffset().y == 0);
    // A mouse thumb drag up past the top, then down past the end.
    r.ctx.queueEvent(r.win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Mouse, {295, 10}, 0, 0});
    r.ctx.update(0);
    r.ctx.queueEvent(r.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, {295, -100}, 0, 0});
    r.ctx.update(0);
    CHECK(r.sa->scrollOffset().y == 0);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    r.ctx.queueEvent(r.win.id(), wb::PointerEvent{PointerAction::Move, PointerType::Mouse, {295, 400}, 0, 0});
    r.ctx.update(0);
    CHECK(r.sa->scrollOffset().y == 800);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    r.ctx.queueEvent(r.win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Mouse, {295, 400}, 0, 0});
    r.ctx.update(0);
    CHECK(r.rows[0]->bounds().y == -800);
    CHECK_FALSE(r.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("only an overflowing scrollable axis overscrolls") {
    SUBCASE("content shorter than the viewport") {
        Rig r(Overscroll::Bounce, 3);
        r.pull(100);
        CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
        CHECK(r.rows[0]->bounds().y == 0);
    }
    SUBCASE("a horizontal pull on a vertical area") {
        Rig r(Overscroll::Bounce);
        r.pt(PointerAction::Down, {50, 100});
        r.pt(PointerAction::Move, {150, 100});
        r.pt(PointerAction::Move, {250, 100});
        CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
        CHECK(r.rows[0]->bounds().x == 0);
        // A diagonal pull overscrolls the vertical axis only.
        r.pt(PointerAction::Move, {250, 200});
        CHECK(r.sa->overscroll().x == 0);
        CHECK(r.sa->overscroll().y < 0);
    }
}

TEST_CASE("an item view overscrolls its rows") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    ctx.setGestureSettings({.overscroll = Overscroll::Bounce});
    auto& list = win.root().add<wb::ListView>();
    list.setRowHeight(20);
    std::vector<std::string> names;
    for (int i = 0; i < 100; ++i) names.push_back("r" + std::to_string(i));
    list.setModel(std::make_shared<wb::StringListModel>(std::move(names)));
    ctx.update(0);
    REQUIRE(list.itemAt(0));
    REQUIRE(list.itemAt(0)->bounds().y == 0);
    touch(ctx, win, PointerAction::Down, {100, 50});
    for (float y = 70; y <= 150; y += 20) touch(ctx, win, PointerAction::Move, {100, y});
    CHECK(list.scrollOffset().y == 0);
    CHECK(std::abs(list.overscroll().y + 43.14f) < 0.01f);
    REQUIRE(list.itemAt(0));
    CHECK(std::abs(list.itemAt(0)->bounds().y - 43.14f) < 0.01f);
    CHECK(std::abs(list.itemRect(0).y - 43.14f) < 0.01f);
    REQUIRE(list.itemAt(1));
    CHECK(std::abs(list.itemAt(1)->bounds().y - 63.14f) < 0.01f);
    touch(ctx, win, PointerAction::Up, {100, 150}, 0.2);
    for (int i = 0; i < 90; ++i) ctx.update(kFrame);
    CHECK(list.overscroll() == wb::Vec2{0, 0});
    CHECK(list.itemAt(0)->bounds().y == 0);
}

TEST_CASE("the theme overrides the settings") {
    Rig r(Overscroll::Stretch);
    CHECK(r.sa->overscrollStyle() == Overscroll::Stretch);
    auto none = std::make_shared<wb::Theme>(*wb::themes::dark());
    none->rule({"ScrollArea"}, {.overscroll = Overscroll::Off});
    r.ctx.setTheme(none);
    r.ctx.update(0);
    CHECK(r.sa->overscrollStyle() == Overscroll::Off);
    r.pull(100);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    r.pt(PointerAction::Up, {100, 150});
    auto platform = std::make_shared<wb::Theme>(*wb::themes::dark());
    platform->rule({"ScrollArea"}, {.overscroll = Overscroll::Platform});
    r.ctx.setTheme(platform);
    r.ctx.update(0);
    CHECK(r.sa->overscrollStyle() == Overscroll::Stretch);
    auto bounce = std::make_shared<wb::Theme>(*wb::themes::dark());
    bounce->rule({"ScrollArea"}, {.overscroll = Overscroll::Bounce});
    r.ctx.setTheme(bounce);
    r.ctx.update(0);
    CHECK(r.sa->overscrollStyle() == Overscroll::Bounce);
}

TEST_CASE("setScrollOffset during a bounce snaps the overscroll to 0") {
    Rig r(Overscroll::Bounce);
    r.pullAndRelease(100);
    for (int i = 0; i < 3; ++i) r.ctx.update(kFrame);
    REQUIRE(r.sa->overscroll().y < -10);
    r.sa->setScrollOffset({0, 100});
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    r.ctx.update(0);
    CHECK(r.sa->scrollOffset().y == 100);
    CHECK(r.rows[0]->bounds().y == -100);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    CHECK_FALSE(r.ctx.timeUntilNextTimer().has_value());
}

TEST_CASE("content shrinking or the viewport resizing during a bounce settles at rest in range") {
    Rig r(Overscroll::Bounce);
    r.sa->setScrollOffset({0, 800});
    r.ctx.update(0);
    r.pullAndRelease(-100);
    for (int i = 0; i < 3; ++i) r.ctx.update(kFrame);
    REQUIRE(r.sa->overscroll().y > 10);
    SUBCASE("all but one child removed") {
        for (std::size_t i = 1; i < r.rows.size(); ++i) r.rows[i]->remove();
    }
    SUBCASE("the viewport resized") { r.win.resize({300, 120}); }
    SUBCASE("the content shrinks below the viewport") {
        for (wb::Widget* w : r.rows) w->layout().preferred.h = 4;
    }
    for (int i = 0; i < 60; ++i) {
        r.ctx.update(kFrame);
        CHECK(finite(r.sa->overscroll()));
        CHECK(finite(r.sa->scrollOffset()));
        for (const auto& c : r.sa->children()) {
            const wb::Rect b = c->bounds();
            CHECK((std::isfinite(b.x) && std::isfinite(b.y) && std::isfinite(b.w) && std::isfinite(b.h)));
        }
    }
    const float range = std::max(0.f, r.sa->contentSize().h - r.sa->viewportSize().h);
    CHECK(r.sa->overscroll() == wb::Vec2{0, 0});
    CHECK(r.sa->scrollOffset().y >= 0);
    CHECK(r.sa->scrollOffset().y <= range);
    CHECK_FALSE(r.ctx.timeUntilNextTimer().has_value());
}
