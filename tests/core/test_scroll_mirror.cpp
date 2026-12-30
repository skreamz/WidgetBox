// ScrollArea in a right-to-left layout: the offset counts from the right, input goes the way it points,
// and the vertical bar is at the left. Most cases drive a left-to-right area and its reflection side by
// side; the ones with literal numbers say where the reflection itself stands.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "mirror.hpp"
#include "test_support.hpp"
#include "widgetbox/test_driver.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

using wb::GamepadButton;
using wb::Key;
using wb::LayoutDirection;
using wb::Overscroll;
using wb::PointerAction;
using wb::PointerType;
using wb::Rect;
using wb::RevealAlign;
using wb::ScrollArea;
using wb::ScrollbarGutter;
using wb::Vec2;
constexpr LayoutDirection kLtr = LayoutDirection::LeftToRight, kRtl = LayoutDirection::RightToLeft;
constexpr double kFrame = 1.0 / 60;
constexpr float kInset = 20;  // beside the area, at the side where the layout starts

bool near(float a, float b, float tolerance = 0.02f) { return std::abs(a - b) <= tolerance; }
bool near(Rect a, Rect b) { return near(a.x, b.x) && near(a.y, b.y) && near(a.w, b.w) && near(a.h, b.h); }

struct Area : ScrollArea {
    using ScrollArea::childrenPaintTransform;
    using ScrollArea::claimsPointerAt;
    using ScrollArea::contentBox;
    using ScrollArea::contentViewport;
    using ScrollArea::contentViewportIn;
    using ScrollArea::placementOffset;
};

// A 320 x 200 window with an area 300 wide, whose content is a row of blocks of uneven widths.
struct Rig {
    wb::Context ctx;
    wb::Window& win;
    Area* area = nullptr;
    wb::Row* row = nullptr;
    std::vector<wb::Widget*> blocks;
    std::vector<Vec2> emitted;

    explicit Rig(LayoutDirection d, int n = 20, bool vertical = false, float width = 320)
        : win(ctx.createWindow({.size{width, 200}})) {
        ctx.setLayoutDirection(d);
        ctx.setAppleModifiers(false);
        area = &win.root().add<wb::Column>().add<Area>();
        area->layout().margin.left = kInset;
        area->layout().stretch = 1;
        area->setDirections(true, vertical);
        row = &area->add<wb::Row>();
        for (int i = 0; i < n; ++i) {
            auto& b = row->add<wb::Widget>();
            b.layout().preferred = wb::Size{static_cast<float>(40 + 10 * (i % 3)), vertical ? 600.f : 60.f};
            blocks.push_back(&b);
        }
        area->onScrolled([this](Vec2 o) { emitted.push_back(o); });
        ctx.update(0);
    }
    float x() const { return area->scrollOffset().x; }
    void wheel(Vec2 p, Vec2 delta) {
        ctx.queueEvent(win.id(), wb::ScrollEvent{p, delta});
        ctx.update(0);
    }
    void pointer(PointerAction a, Vec2 p, PointerType type = PointerType::Mouse, double dt = kFrame) {
        ctx.queueEvent(win.id(), wb::PointerEvent{a, type, p, 0, 1});
        ctx.update(dt);
    }
    void touch(PointerAction a, Vec2 p, double dt = kFrame) { pointer(a, p, PointerType::Touch, dt); }
};

// The same thing done left to right and, reflected, right to left. Everything is given as for left to
// right, and same() compares the two.
struct Twins {
    Rig l, r;
    explicit Twins(int n = 20, bool vertical = false) : l(kLtr, n, vertical), r(kRtl, n, vertical) {}

    Rect window() const { return {0, 0, l.win.layoutSize().w, 0}; }
    Vec2 across(Vec2 p) const { return {window().w - p.x, p.y}; }
    void each(const std::function<void(Rig&)>& f) {
        f(l);
        f(r);
        l.ctx.update(0);
        r.ctx.update(0);
    }
    void frame(double dt = kFrame) {
        l.ctx.update(dt);
        r.ctx.update(dt);
    }
    void wheel(Vec2 p, Vec2 delta) {
        l.wheel(p, delta);
        r.wheel(across(p), {-delta.x, delta.y});
    }
    void pointer(PointerAction a, Vec2 p, PointerType type = PointerType::Mouse, double dt = kFrame) {
        l.pointer(a, p, type, dt);
        r.pointer(a, across(p), type, dt);
    }
    void touch(PointerAction a, Vec2 p, double dt = kFrame) { pointer(a, p, PointerType::Touch, dt); }
    void key(Key k) {
        l.ctx.queueEvent(l.win.id(), wb::KeyEvent{k, true, false, {}});
        r.ctx.queueEvent(r.win.id(), wb::KeyEvent{wb::detail::sided(k, true), true, false, {}});
        frame(0);
    }
    void pad(GamepadButton b) {
        l.ctx.queueEvent(l.win.id(), wb::GamepadEvent{b, true});
        r.ctx.queueEvent(r.win.id(), wb::GamepadEvent{wb::detail::sided(b, true), true});
        frame(0);
    }
    // One is the reflection of the other, with the same offset.
    void same(const std::string& when) const {
        CAPTURE(when);
        const auto turned = [&](Rect a) { return wb::detail::mirrorIn(window(), a); };
        CHECK(near(l.area->scrollOffset().x, r.area->scrollOffset().x));
        CHECK(near(l.area->scrollOffset().y, r.area->scrollOffset().y));
        CHECK(near(l.area->overscroll().x, r.area->overscroll().x));
        CHECK(near(l.area->placementOffset().x, r.area->placementOffset().x));
        CHECK(near(turned(l.area->contentViewport()), r.area->contentViewport()));
        CHECK(near(turned(l.area->contentBox()), r.area->contentBox()));
        CHECK(l.emitted.size() == r.emitted.size());
        CHECK(l.area->flinging() == r.area->flinging());
        std::size_t wrong = 0;
        for (std::size_t i = 0; i < l.blocks.size(); ++i)
            wrong += near(turned(l.blocks[i]->bounds()), r.blocks[i]->bounds()) ? 0u : 1u;
        CHECK(wrong == 0);
        const auto a = l.area->childrenPaintTransform(), b = r.area->childrenPaintTransform();
        REQUIRE(a.has_value() == b.has_value());
        if (a) CHECK(near(turned(a->mapBounds(l.blocks[3]->bounds())), b->mapBounds(r.blocks[3]->bounds())));
    }
};

}  // namespace

// --- offset 0 shows the start ---

TEST_CASE("scroll mirror: offset 0 shows the start") {
    Rig r(kRtl);  // 40, 50, 60 by turns: 990 wide in an area from 0 to 300
    REQUIRE(r.area->contentSize().w == 990);
    REQUIRE(r.area->bounds() == Rect{0, 0, 300, 200});
    CHECK(r.area->contentBox() == Rect{-690, 0, 990, 200});
    CHECK(r.blocks[0]->bounds() == Rect{260, 0, 40, 60});
    CHECK(r.blocks[1]->bounds() == Rect{210, 0, 50, 60});
    r.area->setScrollOffset({100, 0});
    r.ctx.update(0);
    CHECK(r.x() == 100);
    CHECK(r.area->contentBox() == Rect{-590, 0, 990, 200});
    CHECK(r.blocks[0]->bounds().x == 360);
    r.area->setScrollOffset({5000, 0});  // the end, at the left
    r.ctx.update(0);
    CHECK(r.x() == 690);
    CHECK(r.blocks.back()->bounds().x == 0);
    REQUIRE(!r.emitted.empty());
    CHECK(r.emitted.back() == Vec2{690, 0});
}

TEST_CASE("scroll mirror: content narrower than the area stands at the start") {
    Rig r(kRtl, 2);
    CHECK(r.area->contentBox() == Rect{0, 0, 300, 200});
    CHECK(r.blocks[0]->bounds().x == 260);
    CHECK(r.blocks[1]->bounds().x == 210);
}

TEST_CASE("scroll mirror: reveals place the child from the start") {
    for (const RevealAlign align : {RevealAlign::Nearest, RevealAlign::Start, RevealAlign::Center, RevealAlign::End}) {
        CAPTURE(static_cast<int>(align));
        for (const ScrollbarGutter gutter : {ScrollbarGutter::Overlay, ScrollbarGutter::Stable}) {
            Twins t(20, true);
            t.each([&](Rig& g) { g.area->setScrollbarGutter(gutter); });
            for (const std::size_t i : {std::size_t{9}, std::size_t{2}, std::size_t{19}, std::size_t{10}, std::size_t{0}}) {
                t.each([&](Rig& g) { g.area->scrollToChild(*g.blocks[i], align); });
                t.same("scrollToChild " + std::to_string(i));
                t.each([&](Rig& g) { g.blocks[(i + 7) % 20]->scrollIntoView(align); });
                t.same("scrollIntoView " + std::to_string((i + 7) % 20));
            }
        }
    }
    // And where that is: block 9 is 40 wide, 450 from the start.
    Rig r(kRtl);
    r.area->scrollToChild(*r.blocks[9], RevealAlign::Start);
    r.ctx.update(0);
    CHECK(r.x() == 450);
    CHECK(r.blocks[9]->bounds().x == 260);
    r.area->scrollToChild(*r.blocks[9], RevealAlign::End);
    r.ctx.update(0);
    CHECK(r.x() == 190);
    CHECK(r.blocks[9]->bounds().x == 0);
}

TEST_CASE("scroll mirror: a reveal asked for before the first layout") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    ctx.setLayoutDirection(kRtl);
    auto& area = win.root().add<Area>();
    area.setDirections(true, false);
    auto& row = area.add<wb::Row>();
    for (int i = 0; i < 10; ++i) row.add<wb::Widget>().layout().preferred = wb::Size{100, 40};
    area.scrollToChild(*row.children()[5], RevealAlign::Start);
    ctx.update(0);
    CHECK(area.scrollOffset().x == 500);
    CHECK(row.children()[5]->bounds().x == 200);
}

TEST_CASE("scroll mirror: smooth scrolling and scrollTo") {
    Twins t;
    t.each([](Rig& g) { g.area->setSmoothScrolling(true); });
    t.each([](Rig& g) { g.area->scrollToChild(*g.blocks[12]); });
    REQUIRE(t.r.area->scrollAnimating());
    for (int i = 0; i < 20; ++i) {
        t.frame();
        t.same("on the way to the child, frame " + std::to_string(i));
    }
    CHECK(!t.r.area->scrollAnimating());
    CHECK(t.r.x() > 300);
    t.each([](Rig& g) { g.area->scrollTo({30, 0}, {.seconds = 0.2f}); });
    for (int i = 0; i < 15; ++i) {
        t.frame();
        t.same("scrollTo, frame " + std::to_string(i));
    }
    CHECK(t.r.x() == 30);
    CHECK(t.r.blocks[0]->bounds().x == 290);
}

TEST_CASE("scroll mirror: page keys, Home and End go by the content") {
    Twins t;
    t.each([](Rig& g) { g.area->focus(); });
    for (const Key k : {Key::PageDown, Key::PageDown, Key::PageUp, Key::End, Key::PageUp, Key::Home}) {
        t.key(k);
        t.same("key " + std::to_string(static_cast<int>(k)));
        if (k == Key::End) CHECK(t.r.x() == 690);
    }
    CHECK(t.r.x() == 0);
    t.key(Key::PageDown);
    CHECK(t.r.x() == 284);
}

TEST_CASE("scroll mirror: focus moved by Tab is revealed") {
    Twins t(0);
    t.each([](Rig& g) {
        for (int i = 0; i < 12; ++i) {
            auto& b = g.row->add<wb::Button>("Button " + std::to_string(i));
            b.layout().preferred.w = static_cast<float>(70 + 10 * (i % 4));
            g.blocks.push_back(&b);
        }
    });
    for (int i = 0; i < 14; ++i) {
        t.key(Key::Tab);
        t.same("Tab " + std::to_string(i));
        if (i == 11) CHECK(t.r.x() > 300);
    }
}

TEST_CASE("scroll mirror: a test driver brings in what it clicks") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    ctx.setLayoutDirection(kRtl);
    auto& area = win.root().add<Area>();
    area.setDirections(true, false);
    auto& row = area.add<wb::Row>();
    std::vector<int> clicked;
    for (int i = 0; i < 10; ++i)
        row.add<wb::Button>("Button " + std::to_string(i)).onClick([&clicked, i] { clicked.push_back(i); }).layout().preferred.w = 100;
    wb::TestDriver ui(win);
    ui.click(*row.children()[8]);
    CHECK(area.scrollOffset().x > 500);
    ui.click(*row.children()[1]);
    CHECK(clicked == std::vector<int>{8, 1});
    ui.wheel(area, {-1, 0});  // to the left, toward the end
    CHECK(area.scrollOffset().x > 100);
}

// --- input goes the way it points ---

TEST_CASE("scroll mirror: input goes the way it points, the wheel") {
    Twins t(20, true);
    for (const Vec2 d : {Vec2{1, 0}, Vec2{2.5f, -1}, Vec2{-1, 0}, Vec2{-9, 2}, Vec2{40, 0}, Vec2{1, 0}, Vec2{-1, -1}}) {
        t.wheel({100, 50}, d);
        t.same("wheel " + std::to_string(d.x));
    }
    Rig r(kRtl);
    r.wheel({100, 50}, {1, 0});  // to the right: at the start already
    CHECK(r.x() == 0);
    r.wheel({100, 50}, {-1, 0});
    CHECK(r.x() == ScrollArea::kWheelStep);
    CHECK(r.blocks[0]->bounds().x == 260 + ScrollArea::kWheelStep);  // the content went right
}

TEST_CASE("scroll mirror: input goes the way it points, arrow keys and the D-pad") {
    Twins t(20, true);
    t.each([](Rig& g) { g.area->focus(); });
    for (const Key k : {Key::Right, Key::Right, Key::Left, Key::Down, Key::Up, Key::Right}) {
        t.key(k);
        t.same("key " + std::to_string(static_cast<int>(k)));
    }
    CHECK(t.r.x() == 2 * ScrollArea::kLineStep);
    for (const GamepadButton b : {GamepadButton::DPadRight, GamepadButton::DPadDown, GamepadButton::DPadLeft}) {
        t.pad(b);
        t.same("pad " + std::to_string(static_cast<int>(b)));
    }
    Rig r(kRtl);
    r.area->focus();
    r.ctx.queueEvent(r.win.id(), wb::KeyEvent{Key::Left, true, false, {}});
    r.ctx.update(0);
    CHECK(r.x() == ScrollArea::kLineStep);
    r.ctx.queueEvent(r.win.id(), wb::GamepadEvent{GamepadButton::DPadLeft, true});
    r.ctx.update(0);
    CHECK(r.x() == 2 * ScrollArea::kLineStep);
    r.ctx.queueEvent(r.win.id(), wb::GamepadEvent{GamepadButton::DPadRight, true});
    r.ctx.update(0);
    CHECK(r.x() == ScrollArea::kLineStep);
}

TEST_CASE("scroll mirror: input goes the way it points, a touch pan and its fling") {
    Rig r(kRtl);
    r.touch(PointerAction::Down, {50, 50});
    for (const float x : {70.f, 90.f, 110.f}) {
        r.touch(PointerAction::Move, {x, 50});
        CHECK(r.x() == x - 50);                              // toward the end
        CHECK(r.blocks[0]->bounds().x == 260 + (x - 50));  // the content follows the finger
    }
    r.touch(PointerAction::Up, {110, 50});
    REQUIRE(r.area->flinging());
    const float was = r.x();
    r.ctx.update(kFrame);
    CHECK(r.x() > was);  // and goes on the same way

    Twins t(20, true);
    t.touch(PointerAction::Down, {250, 90});
    for (int i = 1; i <= 6; ++i) {
        t.touch(PointerAction::Move, {250.f - 20 * static_cast<float>(i), 90.f - 9 * static_cast<float>(i)});
        t.same("pan " + std::to_string(i));
    }
    t.touch(PointerAction::Up, {130, 36});
    REQUIRE(t.r.area->flinging());
    for (int i = 0; i < 240 && t.l.area->flinging(); ++i) {
        t.frame();
        t.same("fling " + std::to_string(i));
    }
    CHECK(!t.r.area->flinging());
}

TEST_CASE("scroll mirror: input goes the way it points, bounce and stretch at both ends") {
    for (const Overscroll mode : {Overscroll::Bounce, Overscroll::Stretch}) {
        CAPTURE(static_cast<int>(mode));
        for (const float from : {0.f, 690.f}) {
            CAPTURE(from);
            Twins t;
            t.each([&](Rig& g) {
                g.ctx.setGestureSettings({.overscroll = mode});
                g.area->setScrollOffset({from, 0});
            });
            const float way = from > 0 ? -1.f : 1.f;  // the finger's: past the end it goes left
            t.touch(PointerAction::Down, {160, 50});
            for (int i = 1; i <= 5; ++i) {
                t.touch(PointerAction::Move, {160 + way * 20 * static_cast<float>(i), 50});
                t.same("held " + std::to_string(i));
            }
            CHECK(t.r.area->overscroll().x * way < -20);
            if (mode == Overscroll::Bounce) {
                // Off the edge where the content starts (or ends), toward the finger.
                const float gap = from > 0 ? t.r.blocks.back()->bounds().x
                                           : 300 - t.r.blocks[0]->bounds().x - t.r.blocks[0]->bounds().w;
                CHECK(near(gap, std::abs(t.r.area->overscroll().x)));
            } else {
                // The pulled edge stays, and the content is drawn wider from there.
                const auto m = t.r.area->childrenPaintTransform();
                REQUIRE(m.has_value());
                CHECK(m->a > 1);
                const float edge = from > 0 ? 0.f : 300.f;
                CHECK(near(m->a * edge + m->tx, edge));
            }
            t.frame(0.2);
            t.touch(PointerAction::Up, {160 + way * 100, 50});
            for (int i = 0; i < 120 && t.l.area->flinging(); ++i) {
                t.frame();
                t.same("springing " + std::to_string(i));
            }
            CHECK(t.r.area->overscroll() == Vec2{});
            // A fling into the end hands its speed to the spring.
            t.each([&](Rig& g) { g.area->setScrollOffset({from > 0 ? 640.f : 50.f, 0}); });
            t.touch(PointerAction::Down, {160, 50});
            t.touch(PointerAction::Move, {160 + way * 15, 50});
            t.touch(PointerAction::Move, {160 + way * 30, 50});
            t.touch(PointerAction::Up, {160 + way * 30, 50});
            float most = 0;
            for (int i = 0; i < 200 && t.l.area->flinging(); ++i) {
                t.frame();
                t.same("flung into the end " + std::to_string(i));
                most = std::max(most, std::abs(t.r.area->overscroll().x));
            }
            CHECK(most > 5);
            // Caught in the middle of its spring, it goes on from there.
            t.touch(PointerAction::Down, {160, 50});
            t.touch(PointerAction::Move, {160 + way * 90, 50});
            t.frame(0.2);
            t.touch(PointerAction::Up, {160 + way * 90, 50});
            t.frame();
            t.touch(PointerAction::Down, {100, 50});
            t.touch(PointerAction::Move, {100 + way * 10, 50});
            t.same("caught");
        }
    }
}

TEST_CASE("scroll mirror: input goes the way it points, auto-scroll at an edge") {
    Twins t(20, true);
    const auto step = [&](Vec2 p) {
        const bool a = t.l.area->autoScroll(p, 0.05f), b = t.r.area->autoScroll(t.across(p), 0.05f);
        t.frame(0);
        CHECK(a == b);
        CHECK(t.l.area->nearAutoScrollEdge(p) == t.r.area->nearAutoScrollEdge(t.across(p)));
        t.same("auto-scroll at " + std::to_string(p.x));
    };
    for (const Vec2 p : {Vec2{310, 100}, Vec2{319, 190}, Vec2{25, 100}, Vec2{170, 100}, Vec2{10, 5}, Vec2{25, 100}}) step(p);
    Rig r(kRtl);
    CHECK_FALSE(r.area->autoScroll({299, 100}, 0.05f));  // at the start already
    CHECK(r.area->autoScroll({1, 100}, 0.05f));
    CHECK(r.x() > 50);
}

TEST_CASE("scroll mirror: input goes the way it points, the thumb and the track") {
    Rig r(kRtl);
    // The track is 2 to 298, the thumb 300 * 300 / 990 = 90.9 long, at the right.
    r.pointer(PointerAction::Down, {290, 195});
    r.pointer(PointerAction::Move, {290 - 102.55f, 195});  // half of the 205.1 it can travel
    CHECK(near(r.x(), 345, 0.2f));
    r.pointer(PointerAction::Move, {-50, 195});
    CHECK(r.x() == 690);
    r.pointer(PointerAction::Move, {290, 195});
    CHECK(near(r.x(), 0));
    r.pointer(PointerAction::Up, {290, 195});
    r.pointer(PointerAction::Down, {10, 195});  // the track at the left: a page toward the press
    r.pointer(PointerAction::Up, {10, 195});
    CHECK(r.x() == 284);

    Twins t(20, true);
    for (const auto& [from, to] : {std::pair<Vec2, Vec2>{{40, 195}, {90, 190}},
                                   {{300, 195}, {300, 195}},
                                   {{24, 195}, {24, 195}},
                                   {{316, 10}, {310, 60}},
                                   {{316, 180}, {316, 180}}}) {
        t.pointer(PointerAction::Down, from);
        t.same("down at " + std::to_string(from.x));
        t.pointer(PointerAction::Move, (from + to) * 0.5f);
        t.pointer(PointerAction::Move, to);
        t.same("moved to " + std::to_string(to.x));
        t.pointer(PointerAction::Up, to);
        t.same("up at " + std::to_string(to.x));
    }
}

// --- the vertical bar is at the left ---

TEST_CASE("scroll mirror: the vertical bar is at the left") {
    const auto area = [](Rig& r, ScrollbarGutter g) {
        r.area->setScrollbarGutter(g);
        r.ctx.update(0);
        return r.area;
    };
    SUBCASE("a one-sided gutter") {
        for (const ScrollbarGutter g : {ScrollbarGutter::Stable, ScrollbarGutter::Auto}) {
            Rig r(kRtl, 20, true);
            const Area* a = area(r, g);
            CHECK(a->contentViewport() == Rect{10, 0, 290, 190});
            CHECK(a->contentBox() == Rect{300 - 990, 0, 990, 600});
            CHECK(r.blocks[0]->bounds().x == 260);
            CHECK(r.area->contentViewportIn({0, 0, 300, 200}) == Rect{10, 0, 290, 190});
            CHECK(r.area->contentViewportIn({50, 0, 200, 200}) == Rect{60, 0, 190, 190});
        }
    }
    SUBCASE("a gutter on both sides") {
        Rig r(kRtl, 20, true);
        const Area* a = area(r, ScrollbarGutter::StableBothEdges);
        CHECK(a->contentViewport() == Rect{10, 10, 280, 180});
        CHECK(a->contentBox() == Rect{290 - 990, 10, 990, 600});
        CHECK(r.area->contentViewportIn({0, 0, 300, 200}) == Rect{10, 10, 280, 180});
    }
    SUBCASE("content that does not scroll across leaves the bar's room at the left") {
        Rig r(kRtl, 3, true);
        r.area->setDirections(false, true);
        const Area* a = area(r, ScrollbarGutter::Auto);
        CHECK(a->contentBox() == Rect{10, 0, 290, 600});
        CHECK(r.blocks[0]->bounds().x == 260);
    }
    SUBCASE("the bars' places, and the corner between them") {
        Rig r(kRtl, 20, true);
        const auto on = [&](Vec2 p) { return r.area->claimsPointerAt(p, PointerType::Mouse); };
        CHECK(on({5, 50}));
        CHECK_FALSE(on({295, 50}));
        CHECK(on({295, 195}));   // the horizontal track starts at the right edge
        CHECK(on({13, 195}));    // and ends beside the vertical bar
        CHECK_FALSE(on({5, 195}));  // the corner
        CHECK_FALSE(on({9.5f, 195}));
        Twins t(20, true);
        for (const ScrollbarGutter g : {ScrollbarGutter::Overlay, ScrollbarGutter::Stable, ScrollbarGutter::StableBothEdges}) {
            t.each([&](Rig& q) { q.area->setScrollbarGutter(g).setScrollOffset({100, 60}); });
            t.same("gutter");
            std::size_t wrong = 0;
            for (int x = 0; x < 320; ++x)
                for (int y = 0; y < 200; ++y) {
                    const Vec2 p{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                    wrong += t.l.area->claimsPointerAt(p, PointerType::Mouse) ==
                                     t.r.area->claimsPointerAt(t.across(p), PointerType::Mouse)
                                 ? 0u
                                 : 1u;
                }
            CHECK(wrong == 0);
        }
    }
    SUBCASE("a drag of the vertical thumb") {
        Rig r(kRtl, 20, true);
        r.pointer(PointerAction::Down, {5, 10});
        r.pointer(PointerAction::Move, {5, 60});
        CHECK(r.area->scrollOffset().y > 100);
        CHECK(r.x() == 0);
    }
}

// --- a resize keeps the start ---

TEST_CASE("scroll mirror: a resize keeps the start") {
    Rig r(kRtl);
    r.area->setScrollOffset({200, 0});
    r.ctx.update(0);
    const auto fromStart = [&](std::size_t i) {
        const Rect v = r.area->contentViewport(), b = r.blocks[i]->bounds();
        return v.x + v.w - (b.x + b.w);
    };
    const float at = fromStart(5);
    REQUIRE(r.emitted.size() == 1);
    r.win.resize({417, 200});
    r.ctx.update(0);
    CHECK(r.area->bounds().w == 397);
    CHECK(r.x() == 200);
    CHECK(fromStart(5) == at);
    r.win.resize({250, 200});
    r.blocks.back()->layout().preferred.w = 333;  // after what shows
    r.blocks.back()->invalidateLayout();
    r.ctx.update(0);
    CHECK(r.x() == 200);
    CHECK(fromStart(5) == at);
    CHECK(r.emitted.size() == 1);
}

TEST_CASE("scroll mirror: children moved without a layout end where a fresh one puts them") {
    std::mt19937 rng(7);
    const auto pick = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    Rig r(kRtl, 20, true);
    r.area->setScrollbarGutter(ScrollbarGutter::Auto);
    float width = 320;
    std::vector<float> widths;
    for (const wb::Widget* b : r.blocks) widths.push_back(b->bounds().w);
    std::size_t wrong = 0, moved = 0;
    for (int i = 0; i < 300; ++i) {
        const Vec2 before = r.area->scrollOffset();
        switch (pick(0, 6)) {
        case 0: r.wheel({100, 50}, {static_cast<float>(pick(-30, 20)) * 0.1f, static_cast<float>(pick(-3, 3))}); break;
        case 1: r.area->setScrollOffset({static_cast<float>(pick(0, 9000)) * 0.1f, static_cast<float>(pick(0, 400))}); break;
        case 2:
            width = static_cast<float>(pick(120, 700));
            r.win.resize({width, 200});
            break;
        case 3: {
            const auto k = static_cast<std::size_t>(pick(0, 19));
            widths[k] = static_cast<float>(pick(10, 90));
            r.blocks[k]->layout().preferred.w = widths[k];
            r.blocks[k]->invalidateLayout();
            break;
        }
        case 4: r.area->scrollToChild(*r.blocks[static_cast<std::size_t>(pick(0, 19))]); break;
        case 5: {
            const auto d = static_cast<float>(pick(-60, 60));
            r.touch(PointerAction::Down, {60, 50});
            r.touch(PointerAction::Move, {60 + d * 0.5f, 50});
            r.touch(PointerAction::Move, {60 + d, 50}, 0.3);
            r.touch(PointerAction::Up, {60 + d, 50}, 0.3);
            break;
        }
        default: r.area->autoScroll({static_cast<float>(pick(0, 1)) * r.area->bounds().w, 100}, 0.03f); break;
        }
        r.ctx.update(0);
        moved += r.area->scrollOffset() != before ? 1u : 0u;
        Rig fresh(kRtl, 20, true, width);
        fresh.area->setScrollbarGutter(ScrollbarGutter::Auto);
        for (std::size_t k = 0; k < widths.size(); ++k) fresh.blocks[k]->layout().preferred.w = widths[k];
        fresh.row->invalidateLayout();
        for (wb::Widget* b : fresh.blocks) b->invalidateLayout();
        fresh.area->setScrollOffset(r.area->scrollOffset());
        fresh.ctx.update(0);
        CHECK(fresh.area->scrollOffset() == r.area->scrollOffset());
        CHECK(near(fresh.area->contentBox(), r.area->contentBox()));
        const Rect v = r.area->contentViewport(), first = r.blocks[0]->bounds();
        CHECK(near(first.x + first.w, v.x + v.w + r.x()));  // from the right
        for (std::size_t k = 0; k < widths.size(); ++k)
            wrong += near(fresh.blocks[k]->bounds(), r.blocks[k]->bounds()) ? 0u : 1u;
    }
    CHECK(wrong == 0);
    CHECK(moved > 100);
}

TEST_CASE("scroll mirror: a scroll arranges no child") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    ctx.setLayoutDirection(kRtl);
    auto& area = win.root().add<Area>();
    area.setDirections(true, false);
    auto& leaf = area.add<wb::test::CountingLeaf>(wb::Size{900, 40});
    leaf.layout().crossAlign = wb::Align::Start;
    ctx.update(0);
    REQUIRE(leaf.bounds().x == -600);
    const int arranges = leaf.arranges, measures = leaf.measures;
    ctx.queueEvent(win.id(), wb::ScrollEvent{{100, 50}, {-1, 0}});
    ctx.update(0);
    CHECK(leaf.bounds().x == -552);
    CHECK(leaf.arranges == arranges);
    CHECK(leaf.measures == measures);
}

// --- the direction changes ---

TEST_CASE("scroll mirror: a change of direction keeps the offset") {
    Rig r(kLtr);
    r.area->setScrollOffset({200, 0});
    r.ctx.update(0);
    REQUIRE(r.blocks[0]->bounds().x == kInset - 200);
    r.ctx.setLayoutDirection(kRtl);
    r.ctx.update(0);
    CHECK(r.x() == 200);
    CHECK(r.blocks[0]->bounds().x == 460);
    CHECK(r.emitted.size() == 1);
    r.area->setLayoutDirection(kLtr);  // of the area alone
    r.ctx.update(0);
    CHECK(r.x() == 200);
    CHECK(r.blocks[0]->bounds().x == -200);
}

TEST_CASE("scroll mirror: a pan goes on through a change of direction") {
    for (const LayoutDirection first : {kLtr, kRtl}) {
        CAPTURE(static_cast<int>(first));
        Rig r(first);
        r.area->setScrollOffset({200, 0});
        r.ctx.update(0);
        const float way = first == kLtr ? -1.f : 1.f;  // the finger's, toward the end
        r.touch(PointerAction::Down, {150, 50});
        r.touch(PointerAction::Move, {150 + way * 60, 50});
        CHECK(r.x() == 260);
        // A Move already on its way belongs to the layout that shows.
        r.ctx.setLayoutDirection(first == kLtr ? kRtl : kLtr);
        r.touch(PointerAction::Move, {150 + way * 70, 50});
        CHECK(r.x() == 270);
        r.touch(PointerAction::Move, {150 + way * 70, 50});
        CHECK(r.x() == 270);  // no jump
        const float was = r.blocks[0]->bounds().x;
        r.touch(PointerAction::Move, {150 + way * 40, 50});
        CHECK(r.x() == 300);
        CHECK(r.blocks[0]->bounds().x == was - way * 30);  // the content follows the finger
        r.touch(PointerAction::Up, {150 + way * 40, 50}, 0);
    }
}

TEST_CASE("scroll mirror: the content stays under a finger that pans while the window is resized") {
    for (const LayoutDirection d : {kLtr, kRtl})
        for (const bool started : {true, false}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(started);  // the pan, before the first resize
            Rig r(d);
            r.area->setScrollOffset({300, 0});
            r.ctx.update(0);
            const float way = d == kLtr ? -1.f : 1.f;  // the finger's, toward the end
            float at = 150;
            r.touch(PointerAction::Down, {at, 50});
            if (started) r.touch(PointerAction::Move, {at += way * 40, 50});
            const float held = r.blocks[5]->bounds().x - at;
            for (const float width : {400.f, 280.f, 350.f}) {
                CAPTURE(width);
                r.win.resize({width, 200});
                r.ctx.update(0);
                CHECK_FALSE(r.area->flinging());
                if (!started && width == 400) {
                    const float offset = r.x();
                    r.touch(PointerAction::Move, {at + way, 50});  // within the slop: no pan yet
                    CHECK(r.x() == offset);
                }
                at += way * 30;
                r.touch(PointerAction::Move, {at, 50});
                CHECK(near(r.blocks[5]->bounds().x - at, held));
            }
            r.touch(PointerAction::Up, {at, 50}, 0);
        }
}

TEST_CASE("scroll mirror: a pull past the start goes on through a change of direction") {
    Rig r(kLtr);
    r.ctx.setGestureSettings({.overscroll = Overscroll::Bounce});
    r.touch(PointerAction::Down, {100, 50});
    r.touch(PointerAction::Move, {160, 50});
    const float over = r.area->overscroll().x;
    REQUIRE(over < -10);
    r.ctx.setLayoutDirection(kRtl);
    r.ctx.update(0);
    r.touch(PointerAction::Move, {160, 50});
    CHECK(near(r.area->overscroll().x, over));
    r.touch(PointerAction::Move, {220, 50});  // back over what was pulled
    CHECK(near(r.area->overscroll().x, 0));
    CHECK(near(r.x(), 0));
    r.touch(PointerAction::Move, {240, 50});
    CHECK(near(r.x(), 20));
}

TEST_CASE("scroll mirror: a thumb drag goes on through a change of direction") {
    Rig r(kLtr);
    r.pointer(PointerAction::Down, {40, 195});
    r.pointer(PointerAction::Move, {90, 195});
    const float was = r.x();
    REQUIRE(was > 100);
    r.ctx.setLayoutDirection(kRtl);
    r.ctx.update(0);
    r.pointer(PointerAction::Move, {90, 195});
    CHECK(near(r.x(), was));  // no jump
    r.pointer(PointerAction::Move, {80, 195});
    CHECK(near(r.x(), was + 10 * was / 50, 0.1f));  // to the left is toward the end now
    r.pointer(PointerAction::Up, {80, 195});
    CHECK(near(r.x(), was + 10 * was / 50, 0.1f));
}

TEST_CASE("scroll mirror: a fling and a scroll animation go on through a change of direction") {
    Rig r(kLtr), plain(kLtr);
    for (Rig* g : {&r, &plain}) {
        g->touch(PointerAction::Down, {250, 50});
        for (const float x : {230.f, 210.f, 190.f}) g->touch(PointerAction::Move, {x, 50});
        g->touch(PointerAction::Up, {190, 50});
        REQUIRE(g->area->flinging());
    }
    r.ctx.setLayoutDirection(kRtl);
    for (int i = 0; i < 200; ++i) {
        for (Rig* g : {&r, &plain}) g->ctx.update(kFrame);
        CHECK(near(r.x(), plain.x()));
    }
    CHECK(!r.area->flinging());
    CHECK(r.blocks[0]->bounds().x == doctest::Approx(260 + r.x()));
    r.area->scrollTo({400, 0}, {.seconds = 0.2f});
    r.ctx.update(0.1);
    r.ctx.setLayoutDirection(kLtr);
    r.ctx.update(0.05);
    CHECK(r.area->scrollAnimating());
    r.ctx.update(0.1);
    CHECK(r.x() == 400);
    CHECK(r.blocks[0]->bounds().x == kInset - 400);
}

// --- areas of two directions ---

TEST_CASE("scroll mirror: scroll areas of two directions, one in the other") {
    for (const LayoutDirection outside : {kRtl, kLtr}) {
        CAPTURE(static_cast<int>(outside));
        const LayoutDirection inside = outside == kRtl ? kLtr : kRtl;
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{300, 200}});
        ctx.setLayoutDirection(outside);
        auto& outer = win.root().add<Area>();
        outer.setDirections(true, false);
        auto& row = outer.add<wb::Row>();
        auto& inner = row.add<Area>();
        inner.setLayoutDirection(inside);
        inner.setDirections(true, false);
        inner.layout().preferred = wb::Size{200, 100};
        inner.add<wb::Widget>().layout().preferred = wb::Size{260, 50};
        row.add<wb::Widget>().layout().preferred = wb::Size{700, 50};
        ctx.update(0);
        const float right = outside == kRtl ? 1.f : -1.f;  // the way to the inner area's end
        const Vec2 in = inner.bounds().center();
        REQUIRE(inner.contentBox().x == (inside == kLtr ? inner.bounds().x : inner.bounds().x - 60));
        const auto wheel = [&](float x) {
            ctx.queueEvent(win.id(), wb::ScrollEvent{in, {x, 0}});
            ctx.update(0);
        };
        wheel(right);
        CHECK(inner.scrollOffset().x == 48);
        wheel(right);
        CHECK(inner.scrollOffset().x == 60);  // its end
        CHECK(outer.scrollOffset().x == 0);
        wheel(right);  // the outer one's turn, which is at its start: the same way is out of it
        CHECK(outer.scrollOffset().x == 0);
        wheel(-2 * right);
        CHECK(inner.scrollOffset().x == 0);
        CHECK(outer.scrollOffset().x == 0);
        wheel(-right);
        CHECK(inner.scrollOffset().x == 0);
        CHECK(outer.scrollOffset().x == 48);
        wheel(right);  // the inner one takes it again
        CHECK(inner.scrollOffset().x == 48);
        CHECK(outer.scrollOffset().x == 48);
        outer.setScrollOffset({0, 0});
        ctx.update(0);
        // A pan stays with the area under the finger, whose content follows it.
        const auto touch = [&](PointerAction a, Vec2 p) {
            ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, p, 0, 1});
            ctx.update(0.2);
        };
        const float was = inner.contentBox().x;
        touch(PointerAction::Down, in);
        touch(PointerAction::Move, in + Vec2{20 * right, 0});
        CHECK(inner.contentBox().x == was + 20 * right);
        CHECK(inner.scrollOffset().x == 28);
        touch(PointerAction::Move, in + Vec2{90 * right, 0});
        CHECK(inner.scrollOffset().x == 0);
        CHECK(outer.scrollOffset().x == 0);
        touch(PointerAction::Up, in + Vec2{90 * right, 0});
        // Beside it, the outer one pans its own way.
        const Vec2 beside{outside == kRtl ? 30.f : 270.f, 50};
        touch(PointerAction::Down, beside);
        touch(PointerAction::Move, beside + Vec2{25 * right, 0});
        CHECK(outer.scrollOffset().x == 25);
        CHECK(inner.scrollOffset().x == 0);
        touch(PointerAction::Up, beside + Vec2{25 * right, 0});
    }
}

// --- the views that place their own content ---

TEST_CASE("scroll mirror: lists, grids and trees scroll their rows from the right") {
    struct Model : wb::ListModel {
        std::size_t rowCount() const override { return 200; }
        std::string text(std::size_t row, std::size_t) const override { return "Row " + std::to_string(row); }
    };
    // Rows wider than the view.
    struct WideList : wb::ListView {
        wb::Size contentExtent(wb::Size v) const override { return {std::max(v.w, 500.f), ListView::contentExtent(v).h}; }
    };
    const auto run = [](auto kind, const auto& setModel, bool wide) {
        using View = typename decltype(kind)::type;
        CAPTURE(wide);
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{300, 200}});
        ctx.setLayoutDirection(kRtl);
        auto& view = win.root().add<View>();
        view.setDirections(wide, true);
        setModel(view);
        for (const ScrollbarGutter g : {ScrollbarGutter::Overlay, ScrollbarGutter::Auto, ScrollbarGutter::StableBothEdges}) {
            CAPTURE(static_cast<int>(g));
            view.setScrollbarGutter(g);
            view.setScrollOffset({});
            ctx.update(0);
            const auto right = [&] { return view.itemRect(0).x + view.itemRect(0).w; };
            const auto bound = [&] {  // the widgets stand where the view says
                std::size_t n = 0;
                for (std::size_t i = 0; i < view.count(); ++i)
                    if (const wb::ViewItem* item = view.itemAt(i)) {
                        CHECK(near(item->bounds(), view.itemRect(i)));
                        ++n;
                    }
                CHECK(n > 0);
            };
            const float rest = right();
            const Rect v = view.contentViewport();
            CHECK(v.x == (g == ScrollbarGutter::Overlay ? 0.f : ScrollArea::kGutterSize));  // the bar is at the left
            if (!std::is_same_v<View, wb::GridView>) CHECK(rest == doctest::Approx(v.x + v.w));
            else CHECK(rest < v.x + v.w);  // the padding
            CHECK(rest > v.x + v.w - 30);
            // The wheel towards the left shows what the rows have there.
            ctx.queueEvent(win.id(), wb::ScrollEvent{{150, 100}, {-1, -2}});
            ctx.update(kFrame);
            ctx.update(1);
            ctx.update(1);
            CHECK((view.scrollOffset().x > 0) == wide);
            CHECK(view.scrollOffset().y > 0);
            CHECK(right() == doctest::Approx(rest + view.scrollOffset().x));
            bound();
            // A finger takes the rows with it.
            view.setScrollOffset({});
            ctx.update(kFrame);
            for (const auto& [a, x] : {std::pair{PointerAction::Down, 100.f}, std::pair{PointerAction::Move, 130.f},
                                       std::pair{PointerAction::Move, 170.f}}) {
                ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, {x, 150}, 0, 1});
                ctx.update(kFrame);
            }
            CHECK((view.scrollOffset().x > 20) == wide);
            CHECK(right() == doctest::Approx(rest + view.scrollOffset().x));
            bound();
            ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, {170, 150}, 0, 1});
            ctx.update(kFrame);
            ctx.update(2);
            // Turned to the other direction and back.
            const float x = view.scrollOffset().x, now = right();
            ctx.setLayoutDirection(kLtr);
            ctx.update(kFrame);
            CHECK(view.scrollOffset().x == x);
            CHECK(view.itemRect(0).x == doctest::Approx(300 - now));
            bound();
            ctx.setLayoutDirection(kRtl);
            ctx.update(kFrame);
            CHECK(right() == doctest::Approx(now));
            bound();
            ctx.paintWindow(win);
        }
    };
    const auto rows = std::make_shared<Model>();
    const auto items = std::make_shared<wb::TreeStore>();
    for (int i = 0; i < 100; ++i) items->add(wb::kRootItem, "Item " + std::to_string(i));
    run(std::type_identity<wb::ListView>{}, [&](wb::ListView& v) { v.setModel(rows); }, false);
    run(std::type_identity<WideList>{}, [&](wb::ListView& v) { v.setModel(rows); }, true);
    run(std::type_identity<wb::GridView>{}, [&](wb::GridView& v) { v.setModel(rows); }, false);
    run(std::type_identity<wb::TreeView>{}, [&](wb::TreeView& v) { v.setModel(items); }, false);
}

TEST_CASE("scroll mirror: an editor scrolls from the right") {
    std::string text;
    for (int i = 0; i < 80; ++i) text += "a line of text that is wider than the editor it stands in, number " + std::to_string(i) + "\n";
    for (const bool wrap : {true, false}) {
        CAPTURE(wrap);
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{300, 200}});
        ctx.setLayoutDirection(kRtl);
        auto& edit = win.root().add<wb::TextEdit>();
        edit.setText(text);
        edit.setWrapMode(wrap ? wb::WrapMode::Viewport : wb::WrapMode::Off);
        for (const ScrollbarGutter g : {ScrollbarGutter::Overlay, ScrollbarGutter::Auto, ScrollbarGutter::StableBothEdges}) {
            edit.setScrollbarGutter(g);
            edit.setScrollOffset({});
            ctx.update(0);
            edit.focus();
            // The right edge of the first line's last letter, or of its first row's.
            const auto right = [&] {
                float x = -1e9f;
                const auto top = edit.rectAt({0, 0});
                REQUIRE(top);
                for (std::size_t c = 0; c < edit.document().lineLength(0); ++c)
                    if (const auto r = edit.rectAt({0, c}); r && r->y == top->y && edit.document().lineText(0)[c] != ' ')
                        x = std::max(x, r->x + r->w);
                return x;
            };
            const float rest = right();
            const float vertical = g == ScrollbarGutter::Overlay ? 0.f : 1.f;
            CHECK(rest <= 300);
            CHECK(rest > 270 - vertical * 20);
            // The wheel towards the left shows what the rows have there.
            ctx.queueEvent(win.id(), wb::ScrollEvent{{150, 100}, {-1, 0}});
            ctx.update(kFrame);
            ctx.update(1);
            ctx.update(1);
            const float x = edit.scrollOffset().x;
            if (wrap) CHECK(x == 0);
            else CHECK(x != 0);
            CHECK(right() == doctest::Approx(rest + x));
            // A finger takes the text with it.
            edit.setScrollOffset({});
            ctx.update(kFrame);
            for (const auto& [a, px] : {std::pair{PointerAction::Down, 100.f}, std::pair{PointerAction::Move, 130.f},
                                        std::pair{PointerAction::Move, 170.f}}) {
                ctx.queueEvent(win.id(), wb::PointerEvent{a, PointerType::Touch, {px, 100}, 0, 1});
                ctx.update(kFrame);
            }
            if (!wrap) CHECK(edit.scrollOffset().x > 20);
            CHECK(right() == doctest::Approx(rest + edit.scrollOffset().x));
            ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, {170, 100}, 0, 1});
            ctx.update(kFrame);
            ctx.update(2);
            ctx.paintWindow(win);
            // And turned to the other direction and back, with the caret out of view (one in view stays there).
            edit.setSelection({{80, 0}, {80, 0}});
            edit.setScrollOffset({});
            ctx.setLayoutDirection(kLtr);
            ctx.update(kFrame);
            REQUIRE(edit.rectAt({0, 0}));
            CHECK(edit.rectAt({0, 0})->x < 40);
            ctx.setLayoutDirection(kRtl);
            ctx.update(kFrame);
            CHECK(right() == doctest::Approx(rest));
        }
    }
}

TEST_CASE("an area says that it goes on to the left when it pages sideways right to left") {
    for (const LayoutDirection d : {kLtr, kRtl})
        for (const bool down : {false, true}) {
            CAPTURE(static_cast<int>(d));
            CAPTURE(down);
            wb::Context ctx;
            ctx.setLayoutDirection(d);
            wb::Window& win = ctx.createWindow({.size = {300, 200}});
            auto& area = win.root().add<ScrollArea>();
            area.setDirections(!down, down);
            area.layout().stretch = 1;
            area.add<wb::Panel>().layout().preferred = wb::Size{down ? 100.f : 900.f, down ? 900.f : 50.f};
            ctx.update(0);
            const auto told = [&area] {
                wb::AccessInfo info;
                area.describeAccessibilityInto(info);
                CHECK(info.actions.has(wb::AccessAction::ScrollForward));
                return info.scrollsFromRight;
            };
            CHECK(told() == (d == kRtl && !down));
            ctx.setLayoutDirection(d == kRtl ? kLtr : kRtl);
            ctx.update(0);
            CHECK(told() == (d == kLtr && !down));
        }
}
