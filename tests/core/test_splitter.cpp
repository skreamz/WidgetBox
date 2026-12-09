#include <doctest/doctest.h>

#include <cmath>
#include <type_traits>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/splitter.hpp"
#include "widgetbox/text_field.hpp"
#include "widgetbox/widgets.hpp"

namespace {

using wb::PointerAction;
using wb::PointerType;
using Cursor = wb::PlatformBackend::Cursor;

int gSeq = 0;  // orders arrange calls against signal handlers

// Counts measure and arrange calls; measures a settable size.
struct Leaf : wb::Widget {
    wb::Size size{20, 10};
    int measures = 0, arranges = 0, lastArrange = 0;
    wb::Size measure(wb::Size) override {
        ++measures;
        return size;
    }
    void arrange(wb::Rect r) override {
        ++arranges;
        lastArrange = ++gSeq;
        Widget::arrange(r);
    }
};

// A pane that is a Tab stop.
struct FocusLeaf : Leaf {
    bool focusable() const override { return true; }
};

void pointer(wb::Context& c, wb::Window& w, PointerAction a, wb::Vec2 p, PointerType t = PointerType::Mouse) {
    c.queueEvent(w.id(), wb::PointerEvent{a, t, p, 0});
    c.update(0);
}

void drag(wb::Context& c, wb::Window& w, wb::Vec2 from, wb::Vec2 to, PointerType t = PointerType::Mouse) {
    pointer(c, w, PointerAction::Down, from, t);
    pointer(c, w, PointerAction::Move, to, t);
    pointer(c, w, PointerAction::Up, to, t);
}

// A window `width` x 100 whose root holds a Splitter.
struct Fixture {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    wb::Window& win;
    wb::Splitter& sp;

    explicit Fixture(float width = 306, wb::Orientation o = wb::Orientation::Horizontal)
        : ctx(), win(ctx.createWindow({.size = {width, 100}})), sp(win.root().add<wb::Splitter>(o)) {
        ctx.setPlatform(&plat);
    }
    ~Fixture() { ctx.setPlatform(nullptr); }
    std::vector<Leaf*> panes(int n) {
        std::vector<Leaf*> out;
        for (int i = 0; i < n; ++i) out.push_back(&sp.add<Leaf>());
        return out;
    }
};

void key(wb::Context& c, wb::Window& w, wb::Key k, wb::Modifiers m = {}) {
    c.queueEvent(w.id(), wb::KeyEvent{k, true, false, m});
    c.update(0);
}

void setMins(const std::vector<Leaf*>& p, float m = 50) {
    for (Leaf* l : p) l->layout().minSize = {m, 0};
}

bool near(float a, float b) { return std::abs(a - b) < 1e-3f; }

}  // namespace

TEST_CASE("a horizontal splitter gives panes their sizes and handles between them") {
    Fixture f;
    auto p = f.panes(2);
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    CHECK(f.sp.typeName() == "Splitter");
    CHECK(f.sp.role() == wb::Role::Splitter);
    CHECK(f.sp.handleThickness() == 6);
    CHECK(p[0]->bounds() == wb::Rect{0, 0, 100, 100});
    CHECK(p[1]->bounds().x == 106);
    CHECK(p[1]->bounds().w == 200);
    CHECK(f.sp.sizes() == std::vector<float>{100, 200});
}

TEST_CASE("a vertical splitter stacks its panes") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {100, 306}});
    auto& sp = win.root().add<wb::Splitter>(wb::Orientation::Vertical);
    auto& a = sp.add<Leaf>();
    auto& b = sp.add<Leaf>();
    sp.setSizes({100, 200});
    ctx.update(0);
    CHECK(a.bounds() == wb::Rect{0, 0, 100, 100});
    CHECK(b.bounds() == wb::Rect{0, 106, 100, 200});
    drag(ctx, win, {50, 103}, {50, 153});
    CHECK(sp.sizes() == std::vector<float>{150, 150});
}

TEST_CASE("dragging a handle moves it and clamps to min sizes") {
    Fixture f;
    auto p = f.panes(2);
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    std::vector<std::size_t> moved;
    int changed = 0;
    f.sp.handleMoved.connect([&](std::size_t i) { moved.push_back(i); });
    f.sp.sizesChanged.connect([&] { ++changed; });
    drag(f.ctx, f.win, {103, 50}, {153, 50});
    CHECK(f.sp.sizes() == std::vector<float>{150, 150});
    CHECK(p[0]->bounds().w == 150);
    CHECK(p[1]->bounds().x == 156);
    CHECK(moved == std::vector<std::size_t>{0});
    CHECK(changed == 1);  // at the end of the drag
    p[0]->layout().minSize.w = 40;
    drag(f.ctx, f.win, {153, 50}, {0, 50});
    CHECK(f.sp.sizes() == std::vector<float>{40, 260});
    CHECK(changed == 2);
    // And the other way, against pane 1's minimum.
    p[1]->layout().minSize.w = 50;
    drag(f.ctx, f.win, {43, 50}, {400, 50});
    CHECK(f.sp.sizes() == std::vector<float>{250, 50});
    // A press and release without movement changes nothing.
    drag(f.ctx, f.win, {253, 50}, {253, 50});
    CHECK(changed == 3);
}

TEST_CASE("only the dragged handle's neighbours change size") {
    Fixture f(312);
    auto p = f.panes(3);
    f.sp.setSizes({100, 100, 100});
    f.ctx.update(0);
    std::vector<std::size_t> moved;
    f.sp.handleMoved.connect([&](std::size_t i) { moved.push_back(i); });
    // Handle 1's centre: 100 + 6 + 100 + 3.
    drag(f.ctx, f.win, {209, 50}, {239, 50});
    CHECK(f.sp.sizes() == std::vector<float>{100, 130, 70});
    CHECK(moved == std::vector<std::size_t>{1});
    CHECK(p[2]->bounds().x == 242);
    drag(f.ctx, f.win, {103, 50}, {83, 50});
    CHECK(f.sp.sizes() == std::vector<float>{80, 150, 70});
}

TEST_CASE("a resize goes to stretch panes") {
    Fixture f;
    auto p = f.panes(2);
    p[1]->layout().stretch = 1;
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    f.win.resize({406, 100});
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{100, 300});
    f.win.resize({156, 100});
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{100, 50});
}

TEST_CASE("without stretch a resize scales every pane") {
    Fixture f;
    f.panes(2);
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    f.win.resize({406, 100});
    f.ctx.update(0);
    const auto s = f.sp.sizes();
    REQUIRE(s.size() == 2);
    CHECK(s[0] == doctest::Approx(133.333).epsilon(1e-4));
    CHECK(s[1] == doctest::Approx(266.667).epsilon(1e-4));
}

TEST_CASE("a splitter narrower than its minimums gives no pane a negative size") {
    Fixture f;
    auto p = f.panes(2);
    p[0]->layout().minSize.w = 100;
    p[1]->layout().minSize.w = 200;
    f.ctx.update(0);
    f.win.resize({106, 100});
    f.ctx.update(0);
    auto s = f.sp.sizes();
    REQUIRE(s.size() == 2);
    // Shrunk in proportion to the minimums.
    CHECK(s[0] == doctest::Approx(100.f / 3));
    CHECK(s[1] == doctest::Approx(200.f / 3));
    f.win.resize({3, 100});  // narrower than the handle
    f.ctx.update(0);
    s = f.sp.sizes();
    CHECK(s == std::vector<float>{0, 0});
    for (Leaf* l : p) CHECK(l->bounds().w >= 0);
    // A drag in that state leaves every size at 0 or more.
    drag(f.ctx, f.win, {1, 50}, {-50, 50});
    for (float v : f.sp.sizes()) CHECK(v >= 0);
    // Growing again gives the minimums back.
    f.win.resize({406, 100});
    f.ctx.update(0);
    s = f.sp.sizes();
    CHECK(s[0] >= 100);
    CHECK(s[1] >= 200);
    CHECK(near(s[0] + s[1], 400));
}

TEST_CASE("setSizes is scaled to fit the available space") {
    Fixture f;
    auto p = f.panes(2);
    f.sp.setSizes({1, 3});
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{75, 225});
    // Non-finite and negative entries count as 0, missing entries use the measured size.
    f.sp.setSizes({NAN});
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{0, 300});
    // A minimum still holds.
    p[0]->layout().minSize.w = 30;
    f.sp.setSizes({0, 100});
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{30, 270});
    // Extra entries are ignored; all zero shares equally.
    f.sp.setSizes({0, 0, 5});
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{150, 150});
}

TEST_CASE("sizesChanged after setSizes is emitted after the layout pass, not inside arrange") {
    Fixture f;
    auto p = f.panes(2);
    f.ctx.update(0);
    std::vector<float> seen;
    int when = 0, count = 0;
    f.sp.sizesChanged.connect([&] {
        seen = f.sp.sizes();
        when = ++gSeq;
        ++count;
    });
    f.sp.setSizes({100, 200});
    CHECK(count == 0);  // applied at the next layout
    f.ctx.update(0);
    CHECK(count == 1);
    CHECK(seen == std::vector<float>{100, 200});
    CHECK(when > p[0]->lastArrange);
    CHECK(when > p[1]->lastArrange);
    // A layout without setSizes (a resize) does not emit.
    f.win.resize({406, 100});
    f.ctx.update(0);
    CHECK(count == 1);
}

TEST_CASE("the cursor is ResizeH over a handle and Arrow over a pane") {
    Fixture f;
    auto p = f.panes(2);
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    pointer(f.ctx, f.win, PointerAction::Move, {103, 50});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    pointer(f.ctx, f.win, PointerAction::Move, {50, 50});
    CHECK(f.plat.cursor == Cursor::Arrow);
    pointer(f.ctx, f.win, PointerAction::Move, {104, 50});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    // A pane that is not hit-test visible leaves the splitter hit beside the handle: Arrow there.
    p[1]->setHitTestVisible(false);
    f.ctx.update(0);
    pointer(f.ctx, f.win, PointerAction::Move, {200, 50});
    CHECK(f.plat.cursor == Cursor::Arrow);
    pointer(f.ctx, f.win, PointerAction::Move, {103, 50});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    // A press there starts no drag.
    drag(f.ctx, f.win, {200, 50}, {250, 50});
    CHECK(f.sp.sizes() == std::vector<float>{100, 200});
}

TEST_CASE("a vertical splitter's handle cursor is ResizeV") {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    ctx.setPlatform(&plat);
    wb::Window& win = ctx.createWindow({.size = {100, 306}});
    auto& sp = win.root().add<wb::Splitter>(wb::Orientation::Vertical);
    sp.add<Leaf>();
    sp.add<Leaf>();
    sp.setSizes({100, 200});
    ctx.update(0);
    pointer(ctx, win, PointerAction::Move, {50, 103});
    CHECK(plat.cursor == Cursor::ResizeV);
    pointer(ctx, win, PointerAction::Move, {50, 50});
    CHECK(plat.cursor == Cursor::Arrow);
    ctx.setPlatform(nullptr);
}

TEST_CASE("a touch within 8 units of a handle grabs the handle") {
    Fixture f;
    f.panes(2);
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    // 7 units right of the centre line (103): inside pane 1, but the handle takes it.
    drag(f.ctx, f.win, {110, 50}, {160, 50}, PointerType::Touch);
    CHECK(f.sp.sizes() == std::vector<float>{150, 150});
    // A mouse there reaches the pane: no drag.
    drag(f.ctx, f.win, {160, 50}, {200, 50});
    CHECK(f.sp.sizes() == std::vector<float>{150, 150});
    // A touch further than 8 away reaches the pane too.
    drag(f.ctx, f.win, {162, 50}, {200, 50}, PointerType::Touch);
    CHECK(f.sp.sizes() == std::vector<float>{150, 150});
}

TEST_CASE("the hovered handle uses the hover part style and the others the resting style") {
    Fixture f(312);
    f.panes(3);
    f.sp.setSizes({100, 100, 100});
    f.ctx.update(0);
    const wb::Theme& th = f.ctx.theme();
    const wb::Style rest = th.resolve("Splitter", "", 0, "handle");
    const wb::Style hover = th.resolve("Splitter", "", wb::WidgetState::Hovered, "handle");
    CHECK(rest.background.a == 0);
    CHECK(rest.borderWidth == 1);
    CHECK(hover.background.a == 0x66);
    // The x extent of the vertices of each colour.
    auto xs = [&](wb::Color c) {
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        std::vector<float> out;
        for (const auto& v : dl.vertices)
            if (v.color == c.packABGR()) out.push_back(v.pos.x);
        return out;
    };
    // Resting: a centred line in both handles (x 103 and 209), no fill.
    {
        auto line = xs(rest.border);
        bool h0 = false, h1 = false;
        for (float x : line) {
            h0 |= x > 101 && x < 105;
            h1 |= x > 207 && x < 211;
        }
        CHECK(h0);
        CHECK(h1);
        CHECK(xs(hover.background).empty());
    }
    pointer(f.ctx, f.win, PointerAction::Move, {209, 50});
    f.ctx.update(1);  // past the transition
    auto fill = xs(hover.background);
    REQUIRE_FALSE(fill.empty());
    for (float x : fill) CHECK((x >= 205.5f && x <= 212.5f));  // handle 1 only
    // Pressing it shows the pressed style on that handle.
    pointer(f.ctx, f.win, PointerAction::Down, {209, 50});
    f.ctx.update(1);
    const wb::Style pressed = th.resolve("Splitter", "", wb::WidgetState::Hovered | wb::WidgetState::Pressed, "handle");
    auto pf = xs(pressed.background);
    REQUIRE_FALSE(pf.empty());
    for (float x : pf) CHECK((x >= 205.5f && x <= 212.5f));
    pointer(f.ctx, f.win, PointerAction::Up, {209, 50});
}

TEST_CASE("a hidden pane drops its handle") {
    Fixture f(312);
    auto p = f.panes(3);
    f.sp.setSizes({100, 100, 100});
    f.ctx.update(0);
    p[1]->setVisible(false);
    f.ctx.update(0);
    const auto s = f.sp.sizes();
    REQUIRE(s.size() == 2);
    CHECK(near(s[0] + s[1], 306));
    CHECK(near(p[2]->bounds().x, s[0] + 6));
    // Shown again, it comes back with a handle on each side.
    p[1]->setVisible(true);
    f.ctx.update(0);
    REQUIRE(f.sp.sizes().size() == 3);
    float sum = 0;
    for (float v : f.sp.sizes()) sum += v;
    CHECK(near(sum, 300));
}

TEST_CASE("removing a pane from a sizesChanged handler is safe") {
    Fixture f(312);
    auto p = f.panes(3);
    f.ctx.update(0);
    Leaf* victim = p[1];
    f.sp.sizesChanged.connect([&] {
        if (victim) victim->remove();
        victim = nullptr;
    });
    f.sp.setSizes({100, 100, 100});
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.sp.children().size() == 2);
    CHECK(f.sp.sizes().size() == 2);
    // At the end of a drag too, removing the dragged pane.
    victim = p[0];
    drag(f.ctx, f.win, {f.sp.sizes()[0] + 3, 50}, {f.sp.sizes()[0] + 30, 50});
    f.ctx.update(0);
    CHECK(f.sp.children().size() == 1);
    CHECK(f.sp.sizes().size() == 1);
    CHECK(near(f.sp.sizes()[0], 312));
}

TEST_CASE("a splitter drag survives the pointer leaving the window") {
    Fixture f;
    auto p = f.panes(2);
    p[0]->layout().minSize.w = 10;
    p[1]->layout().minSize.w = 20;
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    pointer(f.ctx, f.win, PointerAction::Down, {103, 50});
    pointer(f.ctx, f.win, PointerAction::Move, {-500, -40});
    CHECK(f.sp.sizes() == std::vector<float>{10, 290});
    f.ctx.queueEvent(f.win.id(), wb::PointerEvent{PointerAction::Leave, PointerType::Mouse, {-500, -40}, 0});
    pointer(f.ctx, f.win, PointerAction::Move, {5000, 400});
    CHECK(f.sp.sizes() == std::vector<float>{280, 20});
    pointer(f.ctx, f.win, PointerAction::Up, {5000, 400});
    CHECK(f.sp.sizes() == std::vector<float>{280, 20});
}

TEST_CASE("a pane removed or hidden mid-drag ends the drag") {
    Fixture f(312);
    auto p = f.panes(3);
    f.sp.setSizes({100, 100, 100});
    f.ctx.update(0);
    int changed = 0;
    f.sp.sizesChanged.connect([&] { ++changed; });
    pointer(f.ctx, f.win, PointerAction::Down, {103, 50});
    pointer(f.ctx, f.win, PointerAction::Move, {123, 50});
    CHECK(f.sp.sizes() == std::vector<float>{120, 80, 100});
    p[1]->remove();  // outside dispatch: immediate
    pointer(f.ctx, f.win, PointerAction::Move, {143, 50});
    pointer(f.ctx, f.win, PointerAction::Up, {143, 50});
    CHECK(changed == 1);  // the drag ended with the sizes it had changed
    auto s = f.sp.sizes();
    REQUIRE(s.size() == 2);
    CHECK(near(s[0] + s[1], 306));
    // Hiding the other neighbour mid-drag.
    pointer(f.ctx, f.win, PointerAction::Down, {s[0] + 3, 50});
    pointer(f.ctx, f.win, PointerAction::Move, {s[0] + 13, 50});
    p[2]->setVisible(false);
    f.ctx.update(0);
    pointer(f.ctx, f.win, PointerAction::Move, {s[0] + 50, 50});
    pointer(f.ctx, f.win, PointerAction::Up, {s[0] + 50, 50});
    CHECK(f.sp.sizes() == std::vector<float>{312});  // one pane left: no handle
}

TEST_CASE("hiding another pane mid-drag keeps the drag on its two panes") {
    Fixture f(312);
    auto p = f.panes(3);
    f.sp.setSizes({100, 100, 100});
    f.ctx.update(0);
    pointer(f.ctx, f.win, PointerAction::Down, {209, 50});  // handle 1: panes 1 and 2
    pointer(f.ctx, f.win, PointerAction::Move, {219, 50});
    CHECK(f.sp.sizes() == std::vector<float>{100, 110, 90});
    p[0]->setVisible(false);
    f.ctx.update(0);
    auto s = f.sp.sizes();
    REQUIRE(s.size() == 2);
    CHECK(near(s[0] + s[1], 306));
    std::vector<std::size_t> moved;
    f.sp.handleMoved.connect([&](std::size_t i) { moved.push_back(i); });
    pointer(f.ctx, f.win, PointerAction::Move, {229, 50});  // 10 further
    pointer(f.ctx, f.win, PointerAction::Up, {229, 50});
    CHECK(moved == std::vector<std::size_t>{0});
    CHECK(f.sp.sizes()[0] == doctest::Approx(s[0] + 10));
    CHECK(near(f.sp.sizes()[0] + f.sp.sizes()[1], 306));
}

TEST_CASE("a splitter moved or destroyed mid-drag") {
    SUBCASE("moved: the drag follows the pointer") {
        Fixture f;
        auto& col = f.win.root().add<wb::Column>();
        f.sp.layout().stretch = 1;
        f.panes(2);
        f.sp.setSizes({100, 200});
        f.ctx.update(0);
        pointer(f.ctx, f.win, PointerAction::Down, {103, 50});
        pointer(f.ctx, f.win, PointerAction::Move, {113, 50});
        CHECK(f.sp.moveTo(col));
        f.ctx.update(0);
        pointer(f.ctx, f.win, PointerAction::Move, {133, 50});
        pointer(f.ctx, f.win, PointerAction::Up, {133, 50});
        CHECK(f.sp.sizes() == std::vector<float>{130, 170});
    }
    SUBCASE("destroyed from handleMoved") {
        Fixture f;
        f.panes(2);
        f.sp.setSizes({100, 200});
        f.ctx.update(0);
        wb::Splitter* sp = &f.sp;
        f.sp.handleMoved.connect([&](std::size_t) {
            if (sp) sp->remove();
            sp = nullptr;
        });
        pointer(f.ctx, f.win, PointerAction::Down, {103, 50});
        pointer(f.ctx, f.win, PointerAction::Move, {113, 50});
        pointer(f.ctx, f.win, PointerAction::Move, {123, 50});
        pointer(f.ctx, f.win, PointerAction::Up, {123, 50});
        CHECK(f.win.root().children().empty());
    }
    SUBCASE("destroyed from sizesChanged at the end of the drag") {
        Fixture f;
        f.panes(2);
        f.sp.setSizes({100, 200});
        f.ctx.update(0);
        bool armed = false;
        f.sp.sizesChanged.connect([&] {
            if (armed) f.sp.remove();
            armed = false;
        });
        f.ctx.update(0);
        armed = true;
        drag(f.ctx, f.win, {103, 50}, {123, 50});
        CHECK(f.win.root().children().empty());
    }
    SUBCASE("hidden mid-drag: the drag ends and sizesChanged follows once it is shown") {
        Fixture f;
        f.panes(2);
        f.sp.setSizes({100, 200});
        f.ctx.update(0);
        int changed = 0;
        f.sp.sizesChanged.connect([&] { ++changed; });
        pointer(f.ctx, f.win, PointerAction::Down, {103, 50});
        pointer(f.ctx, f.win, PointerAction::Move, {123, 50});
        f.sp.setVisible(false);
        f.ctx.update(0);
        pointer(f.ctx, f.win, PointerAction::Move, {143, 50});
        pointer(f.ctx, f.win, PointerAction::Up, {143, 50});
        f.sp.setVisible(true);
        f.ctx.update(0);
        CHECK(changed == 1);
        CHECK(f.sp.sizes() == std::vector<float>{120, 180});
        // A new drag works.
        drag(f.ctx, f.win, {123, 50}, {133, 50});
        CHECK(f.sp.sizes() == std::vector<float>{130, 170});
        CHECK(changed == 2);
    }
}

TEST_CASE("dragging a splitter handle does not re-measure or re-arrange widgets outside the splitter") {
    wb::Context ctx;
    wb::Window& win = ctx.createWindow({.size = {346, 100}});  // the splitter gets 306
    auto& row = win.root().add<wb::Row>();
    auto& before = row.add<Leaf>();
    auto& sp = row.add<wb::Splitter>();
    auto& after = row.add<Leaf>();
    sp.layout().stretch = 1;
    auto& a = sp.add<Leaf>();
    auto& b = sp.add<Leaf>();
    sp.setSizes({100, 200});
    ctx.update(0);
    REQUIRE(sp.bounds().x == 20);
    for (Leaf* l : {&before, &after, &a, &b}) l->measures = l->arranges = 0;
    drag(ctx, win, {123, 50}, {173, 50});
    CHECK(sp.sizes() == std::vector<float>{150, 150});
    CHECK(before.measures == 0);
    CHECK(before.arranges == 0);
    CHECK(after.measures == 0);
    CHECK(after.arranges == 0);
    CHECK(a.measures == 0);  // the panes are re-arranged, not re-measured
    CHECK(b.measures == 0);
    CHECK(a.arranges == 1);
    CHECK(b.arranges == 1);
}

TEST_CASE("a splitter at high DPI with fractional sizes") {
    Fixture f(307);
    f.ctx.setUserScale(1.25f);
    f.win.setDpiScale(1.5f);
    auto p = f.panes(2);
    p[0]->layout().minSize.w = 10.5f;
    f.ctx.update(0);
    const float main = f.win.layoutSize().w - 6;  // 239.6
    auto s = f.sp.sizes();
    REQUIRE(s.size() == 2);
    CHECK(near(s[0] + s[1], main));
    // Pointer positions are logical units: layout * 1.25.
    const float h = s[0] + 3;
    drag(f.ctx, f.win, {h * 1.25f, 50}, {(h + 17.3f) * 1.25f, 50});
    s = f.sp.sizes();
    CHECK(s[0] == doctest::Approx(main / 2 + 17.3f).epsilon(1e-4));
    CHECK(near(s[0] + s[1], main));
    CHECK(near(p[1]->bounds().x, s[0] + 6));
    drag(f.ctx, f.win, {(s[0] + 3) * 1.25f, 50}, {-3.7f, 50});
    s = f.sp.sizes();
    CHECK(s[0] == doctest::Approx(10.5f));
    for (float v : s) CHECK(std::isfinite(v));
}

TEST_CASE("setHandleThickness changes the gap and ignores bad values") {
    Fixture f;
    auto p = f.panes(2);
    f.sp.setHandleThickness(10).setSizes({100, 196});
    f.ctx.update(0);
    CHECK(p[1]->bounds().x == 110);
    f.sp.setHandleThickness(NAN);
    CHECK(f.sp.handleThickness() == 0);
    f.sp.setHandleThickness(-3);
    CHECK(f.sp.handleThickness() == 0);
    f.ctx.update(0);
    CHECK(near(p[1]->bounds().x, p[0]->bounds().w));
    // A zero-thickness handle can still be grabbed by the mouse within 3 of its line.
    const float x = p[0]->bounds().w;
    drag(f.ctx, f.win, {x + 2, 50}, {x + 22, 50});
    CHECK(near(f.sp.sizes()[0], x + 20));
}

// Fix round 1.

TEST_CASE("shrinking a splitter below its minimums and growing it back restores the proportions") {
    Fixture f;
    auto p = f.panes(2);
    p[0]->layout().minSize.w = 50;
    p[1]->layout().minSize.w = 50;
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    f.win.resize({56, 100});
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{25, 25});  // the minimums, scaled down
    f.win.resize({3, 100});
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{0, 0});
    f.win.resize({306, 100});
    f.ctx.update(0);
    auto s = f.sp.sizes();
    REQUIRE(s.size() == 2);
    CHECK(s[0] == doctest::Approx(100));
    CHECK(s[1] == doctest::Approx(200));
    // Partly clamped (a minimum holds one pane), then back.
    p[0]->layout().minSize.w = 150;
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{150, 150});
    p[0]->layout().minSize.w = 50;
    f.ctx.update(0);
    s = f.sp.sizes();
    CHECK(s[0] == doctest::Approx(100));
    CHECK(s[1] == doctest::Approx(200));
    // With a stretch pane too.
    p[1]->layout().stretch = 1;
    f.win.resize({106, 100});
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{50, 50});
    f.win.resize({306, 100});
    f.ctx.update(0);
    s = f.sp.sizes();
    CHECK(s[0] == doctest::Approx(100));
    CHECK(s[1] == doctest::Approx(200));
}

TEST_CASE("a drag held at a minimum keeps its overshoot when the layout moves the panes") {
    Fixture f;
    auto p = f.panes(2);
    p[0]->layout().minSize.w = 50;
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    pointer(f.ctx, f.win, PointerAction::Down, {103, 50});
    pointer(f.ctx, f.win, PointerAction::Move, {0, 50});  // 53 past the minimum
    CHECK(f.sp.sizes() == std::vector<float>{50, 250});
    f.win.resize({206, 100});  // pane 1 shrinks, pane 0 stays at its minimum
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{50, 150});
    // Coming back part of the way leaves the handle where it is.
    pointer(f.ctx, f.win, PointerAction::Move, {40, 50});
    CHECK(f.sp.sizes() == std::vector<float>{50, 150});
    // It moves only once the pointer passes the point where the clamping began.
    pointer(f.ctx, f.win, PointerAction::Move, {63, 50});
    CHECK(f.sp.sizes() == std::vector<float>{60, 140});
    pointer(f.ctx, f.win, PointerAction::Up, {63, 50});
}

TEST_CASE("a drag held at a minimum at fractional sizes does not move until the pointer returns") {
    // Many fractional widths and minimums, so that the layout's float remainders vary.
    int checked = 0;
    for (int k = 0; k < 40; ++k) {
        CAPTURE(k);
        Fixture f(301.3f + 7.77f * static_cast<float>(k));
        f.ctx.setUserScale(1.25f);
        auto p = f.panes(3);
        const float minA = 10.1f + 1.37f * static_cast<float>(k);
        p[0]->layout().minSize.w = minA;
        f.sp.setSizes({1.1f, 1.7f, 0.9f});
        f.ctx.update(0);
        const float a = f.sp.sizes()[0];
        REQUIRE(a > minA + 5);
        const float h = a + 3;  // the handle's centre, layout units
        auto move = [&](float x) { pointer(f.ctx, f.win, PointerAction::Move, {x * 1.25f, 50}); };
        pointer(f.ctx, f.win, PointerAction::Down, {h * 1.25f, 50});
        move(h - (a - minA) - 40);  // 40 past the minimum
        CHECK(f.sp.sizes()[0] == doctest::Approx(minA));
        // Back in steps that stay 1 or more past the minimum, with a layout between each.
        for (float back = 39; back >= 1; back -= 3.7f) {
            f.sp.invalidateLayout();
            f.ctx.update(0);
            move(h - (a - minA) - back);
            CHECK(f.sp.sizes()[0] == doctest::Approx(minA));
            ++checked;
        }
        move(h - (a - minA) + 5);
        CHECK(f.sp.sizes()[0] == doctest::Approx(minA + 5).epsilon(1e-4));
        pointer(f.ctx, f.win, PointerAction::Up, {0, 50});
    }
    CHECK(checked > 0);
}

TEST_CASE("a pointer in the gap beside a non-hit-test-visible pane clears the handle hover and press styles") {
    Fixture f;
    auto p = f.panes(2);
    p[1]->setHitTestVisible(false);
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    const wb::Theme& th = f.ctx.theme();
    const wb::Color hover = th.resolve("Splitter", "", wb::WidgetState::Hovered, "handle").background;
    const wb::Color pressed = th.resolve("Splitter", "", wb::WidgetState::Hovered | wb::WidgetState::Pressed, "handle").background;
    auto count = [&](wb::Color c) {
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        int n = 0;
        for (const auto& v : dl.vertices) n += v.color == c.packABGR();
        return n;
    };
    pointer(f.ctx, f.win, PointerAction::Move, {103, 50});
    f.ctx.update(1);
    CHECK(count(hover) > 0);
    pointer(f.ctx, f.win, PointerAction::Move, {200, 50});  // the gap: still the splitter
    f.ctx.update(1);
    CHECK(count(hover) == 0);
    pointer(f.ctx, f.win, PointerAction::Down, {200, 50});
    f.ctx.update(1);
    CHECK(count(pressed) == 0);
    CHECK(count(hover) == 0);
    pointer(f.ctx, f.win, PointerAction::Up, {200, 50});
}

TEST_CASE("disabling or hiding a splitter mid-drag ends the drag at once") {
    for (bool disable : {true, false}) {
        CAPTURE(disable);
        Fixture f;
        auto& col = f.win.root().add<wb::Column>();
        f.sp.layout().stretch = 1;
        f.panes(2);
        CHECK(f.sp.moveTo(col));
        f.sp.setSizes({100, 200});
        f.ctx.update(0);
        int changed = 0;
        f.sp.sizesChanged.connect([&] { ++changed; });
        pointer(f.ctx, f.win, PointerAction::Down, {103, 50});
        pointer(f.ctx, f.win, PointerAction::Move, {123, 50});
        CHECK(f.plat.cursor == Cursor::ResizeH);
        // Through an ancestor.
        if (disable) col.setEnabled(false);
        else col.setVisible(false);
        CHECK(f.plat.cursor == Cursor::Arrow);
        CHECK(f.sp.cursor() == Cursor::Arrow);
        CHECK(changed == 0);  // no user code inside setEnabled / setVisible
        f.ctx.update(0);
        CHECK(changed == 1);  // from afterLayout, with no relayout needed
        CHECK(f.sp.sizes() == std::vector<float>{120, 180});
        f.ctx.update(0);
        CHECK(changed == 1);
        if (disable) col.setEnabled(true);
        else col.setVisible(true);
        f.ctx.update(0);
        drag(f.ctx, f.win, {123, 50}, {133, 50});
        CHECK(f.sp.sizes() == std::vector<float>{130, 170});
        CHECK(changed == 2);
    }
}

TEST_CASE("a drag that lost its capture ends while another pointer stays pressed elsewhere") {
    wb::test::FakePlatform plat;
    wb::Context ctx;
    ctx.setPlatform(&plat);
    wb::Window& win = ctx.createWindow({.size = {406, 100}});
    wb::Row& row = win.root().add<wb::Row>();
    wb::Splitter& sp = row.add<wb::Splitter>(wb::Orientation::Horizontal);
    sp.layout().stretch = 1;
    auto& a = sp.add<Leaf>();
    auto& b = sp.add<Leaf>();
    a.setHitTestVisible(false);
    b.setHitTestVisible(false);
    Leaf& leaf = row.add<Leaf>();
    leaf.size = {100, 100};
    sp.setSizes({100, 200});
    ctx.update(0);
    REQUIRE(leaf.bounds().x >= sp.bounds().x + sp.bounds().w);
    int changed = 0;
    sp.sizesChanged.connect([&] { ++changed; });
    pointer(ctx, win, PointerAction::Down, {103, 50});
    pointer(ctx, win, PointerAction::Move, {123, 50});
    const wb::Vec2 lp = leaf.bounds().center();
    ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Down, PointerType::Touch, lp, 0, 7});
    ctx.update(0);
    REQUIRE((leaf.state() & wb::WidgetState::Pressed) != 0);
    sp.setEnabled(false);
    sp.setEnabled(true);
    ctx.update(0);
    CHECK(changed == 1);
    CHECK((leaf.state() & wb::WidgetState::Pressed) != 0);
    ctx.queueEvent(win.id(), wb::PointerEvent{PointerAction::Up, PointerType::Touch, lp, 0, 7});
    ctx.update(0);
    CHECK(changed == 1);
}

TEST_CASE("a second touch on a handle during a touch drag is ignored") {
    Fixture f(312);
    f.panes(3);
    f.sp.setSizes({100, 100, 100});
    f.ctx.update(0);
    auto touch = [&](PointerAction a, wb::Vec2 pos, std::uint64_t id) {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{a, PointerType::Touch, pos, 0, id});
        f.ctx.update(0);
    };
    std::vector<std::size_t> moved;
    f.sp.handleMoved.connect([&](std::size_t i) { moved.push_back(i); });
    touch(PointerAction::Down, {103, 50}, 0);
    touch(PointerAction::Move, {113, 50}, 0);
    touch(PointerAction::Down, {209, 50}, 1);  // handle 1
    touch(PointerAction::Move, {259, 50}, 1);
    touch(PointerAction::Move, {123, 50}, 0);
    touch(PointerAction::Up, {259, 50}, 1);
    touch(PointerAction::Move, {133, 50}, 0);
    touch(PointerAction::Up, {133, 50}, 0);
    CHECK(f.sp.sizes() == std::vector<float>{130, 70, 100});
    CHECK(moved == std::vector<std::size_t>{0, 0, 0});
}

TEST_CASE("a pane added after another was removed starts at its own preferred size") {
    Fixture f;
    auto p = f.panes(2);
    p[1]->layout().stretch = 1;
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    p[0]->remove();
    f.ctx.update(0);
    auto& fresh = f.sp.insert<Leaf>(0);
    fresh.size = {40, 10};
    f.ctx.update(0);
    // The new pane keeps its preferred 40; the stretch pane gives way.
    CHECK(f.sp.sizes() == std::vector<float>{40, 260});
}

TEST_CASE("the only stretch pane hidden and shown again comes back at its earlier size") {
    Fixture f;
    auto p = f.panes(2);
    p[1]->layout().stretch = 1;
    f.sp.setSizes({100, 200});
    f.ctx.update(0);
    REQUIRE(f.sp.sizes() == std::vector<float>{100, 200});
    p[1]->setVisible(false);
    f.ctx.update(0);
    CHECK(f.sp.sizes() == std::vector<float>{306});  // the other pane fills the room meanwhile

    SUBCASE("shown again at the same room") {
        p[1]->setVisible(true);
        f.ctx.update(0);
        CHECK(f.sp.sizes() == std::vector<float>{100, 200});
    }
    SUBCASE("a resize while it is hidden: it comes back at its size and the other pane takes the resize") {
        f.win.resize({406, 100});
        f.ctx.update(0);
        CHECK(f.sp.sizes() == std::vector<float>{406});
        p[1]->setVisible(true);
        f.ctx.update(0);
        CHECK(f.sp.sizes() == std::vector<float>{200, 200});
    }
}

TEST_CASE("maximizing a pane by hiding the others and restoring them gives the earlier sizes back") {
    for (bool withStretch : {true, false}) {
        for (int keep : {0, 1}) {
            CAPTURE(withStretch);
            CAPTURE(keep);
            Fixture f(318);  // 306 of room for three panes
            auto p = f.panes(3);
            if (withStretch) p[1]->layout().stretch = 1;
            f.sp.setSizes({100, 106, 100});
            f.ctx.update(0);
            REQUIRE(f.sp.sizes() == std::vector<float>{100, 106, 100});
            for (int i = 0; i < 3; ++i)
                if (i != keep) p[i]->setVisible(false);
            f.ctx.update(0);
            CHECK(f.sp.sizes() == std::vector<float>{318});
            for (int i = 0; i < 3; ++i) p[i]->setVisible(true);
            f.ctx.update(0);
            const auto s = f.sp.sizes();
            REQUIRE(s.size() == 3);
            CHECK(near(s[0], 100));
            CHECK(near(s[1], 106));
            CHECK(near(s[2], 100));
        }
    }
}

TEST_CASE("a pane removed or hidden mid-drag before any move emits no sizesChanged") {
    for (int how : {0, 1, 2}) {  // removed, hidden, hidden then the capture dropped
        CAPTURE(how);
        Fixture f(312);
        auto p = f.panes(3);
        f.sp.setSizes({100, 100, 100});
        f.ctx.update(0);
        f.ctx.update(0);
        int changed = 0;
        f.sp.sizesChanged.connect([&] { ++changed; });
        pointer(f.ctx, f.win, PointerAction::Down, {103, 50});  // handle 0, not moved
        if (how == 0) p[2]->remove();
        else p[2]->setVisible(false);
        f.ctx.update(0);
        REQUIRE(f.sp.sizes().size() == 2);  // refilled: not a drag change
        if (how == 2) {
            f.sp.setEnabled(false);
            f.ctx.update(0);
        } else {
            pointer(f.ctx, f.win, PointerAction::Up, {103, 50});
        }
        f.ctx.update(0);
        CHECK(changed == 0);
    }
}

TEST_CASE("the onX helpers connect and chain") {
    Fixture f;
    f.panes(2);
    int sizes = 0;
    std::size_t handle = 99;
    CHECK(&f.sp.onSizesChanged([&] { ++sizes; }) == &f.sp);
    CHECK(&f.sp.onHandleMoved([&](std::size_t i) { handle = i; }) == &f.sp);
    f.sp.sizesChanged.emit();
    f.sp.handleMoved.emit(3);
    CHECK(sizes == 1);
    CHECK(handle == 3);
}

TEST_CASE("focusHandle then the arrows move that handle") {
    Fixture f(406);
    auto p = f.panes(2);
    setMins(p);
    f.sp.setSizes({200, 200});
    f.ctx.update(0);
    int moved = 0, changed = 0;
    std::size_t last = 99;
    f.sp.onHandleMoved([&](std::size_t h) {
        ++moved;
        last = h;
    });
    f.sp.onSizesChanged([&] { ++changed; });
    changed = 0;
    REQUIRE(f.sp.focusHandle(0));
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(near(f.sp.sizes()[0], 208));
    CHECK(moved == 1);
    CHECK(last == 0);
    CHECK(changed == 1);
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(near(f.sp.sizes()[0], 200));
    key(f.ctx, f.win, wb::Key::PageDown);
    CHECK(near(f.sp.sizes()[0], 264));
    key(f.ctx, f.win, wb::Key::PageUp);
    CHECK(near(f.sp.sizes()[0], 200));
    f.ctx.update(0);
    CHECK(near(p[0]->bounds().w, 200));  // laid out at the new size
    key(f.ctx, f.win, wb::Key::End);
    CHECK(near(f.sp.sizes()[1], 50));
    moved = changed = 0;
    key(f.ctx, f.win, wb::Key::End);
    key(f.ctx, f.win, wb::Key::Right);
    key(f.ctx, f.win, wb::Key::PageDown);
    CHECK(moved == 0);
    CHECK(changed == 0);
    key(f.ctx, f.win, wb::Key::Home);
    CHECK(near(f.sp.sizes()[0], 50));
    CHECK(moved == 1);
    key(f.ctx, f.win, wb::Key::Left);
    CHECK(moved == 1);
    f.ctx.update(0);
    CHECK(near(p[0]->bounds().w, 50));
}

TEST_CASE("a vertical splitter is moved by Up and Down, not Left and Right") {
    Fixture f(100, wb::Orientation::Vertical);
    f.win.resize({100, 306});
    auto p = f.panes(2);
    setMins(p, 0);
    for (Leaf* l : p) l->layout().minSize = {0, 50};
    f.sp.setSizes({150, 150});
    f.ctx.update(0);
    REQUIRE(f.sp.focusHandle(0));
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(near(f.sp.sizes()[0], 150));
    key(f.ctx, f.win, wb::Key::Down);
    CHECK(near(f.sp.sizes()[0], 158));
    key(f.ctx, f.win, wb::Key::Up);
    CHECK(near(f.sp.sizes()[0], 150));
}

TEST_CASE("the splitter is not a Tab stop unless setTabStop(true)") {
    Fixture f(412);
    auto p = f.panes(2);
    auto& after = f.sp.add<FocusLeaf>();
    p.push_back(&after);
    setMins(p);
    f.sp.setSizes({100, 100, 200});
    f.ctx.update(0);
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(after.hasFocus());  // the splitter is passed over
    CHECK_FALSE(f.sp.hasFocus());
    CHECK_FALSE(f.sp.tabStop());
    CHECK(f.sp.skipsTab());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK_FALSE(f.sp.hasFocus());
    f.sp.setTabStop(true);
    CHECK(f.sp.tabStop());
    key(f.ctx, f.win, wb::Key::Tab);
    REQUIRE(f.sp.hasFocus());
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(0));
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(f.sp.hasFocus());
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(1));
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK_FALSE(f.sp.hasFocus());
    CHECK(after.hasFocus());
    key(f.ctx, f.win, wb::Key::Tab, {.shift = true});
    CHECK(f.sp.hasFocus());
    key(f.ctx, f.win, wb::Key::Tab, {.shift = true});
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(0));
    CHECK(f.sp.hasFocus());
}

TEST_CASE("focusHandle focuses that handle and refuses an out-of-range one") {
    Fixture f(412);
    CHECK_FALSE(f.sp.focusHandle(0));  // no panes yet
    auto p = f.panes(3);
    f.sp.setSizes({100, 100, 200});
    f.ctx.update(0);
    CHECK_FALSE(f.sp.focusHandle(2));
    CHECK_FALSE(f.sp.hasFocus());
    CHECK(f.sp.focusHandle(1));
    CHECK(f.sp.hasFocus());
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(1));
    CHECK_FALSE(f.sp.focusHandle(5));
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(1));
    CHECK(f.sp.focusable());
}

TEST_CASE("a handle press keeps focus where it was and makes that handle current") {
    Fixture f(412);
    auto& field = f.sp.add<wb::TextField>("x");
    field.layout().minSize = {50, 0};
    auto& b = f.sp.add<Leaf>();
    auto& c = f.sp.add<Leaf>();
    b.layout().minSize = {50, 0};
    c.layout().minSize = {50, 0};
    f.sp.setSizes({100, 100, 200});
    f.ctx.update(0);
    field.focus();
    REQUIRE(field.hasFocus());
    drag(f.ctx, f.win, {209, 50}, {229, 50});
    CHECK(field.hasFocus());
    CHECK_FALSE(f.sp.hasFocus());
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(1));
    CHECK(near(f.sp.sizes()[1], 120));
    f.sp.setTabStop(true);
    // The splitter comes before its panes in tree order: Tab wraps round to it.
    key(f.ctx, f.win, wb::Key::Tab);
    REQUIRE(f.sp.hasFocus());
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(1));
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(near(f.sp.sizes()[1], 128));
    CHECK(near(f.sp.sizes()[0], 100));
}

TEST_CASE("a pane shown again gets its desired size back after a drag while it was hidden") {
    Fixture f(412);
    auto p = f.panes(3);
    setMins(p, 20);
    p[1]->layout().stretch = 1;
    f.sp.setSizes({100, 200, 100});
    f.ctx.update(0);
    REQUIRE(f.sp.sizes() == std::vector<float>{100, 200, 100});
    p[1]->setVisible(false);
    f.ctx.update(0);
    REQUIRE(f.sp.sizes().size() == 2);
    const float edge = f.sp.sizes()[0];
    drag(f.ctx, f.win, {edge + 3, 50}, {edge + 53, 50});
    const float a = f.sp.sizes()[0], c = f.sp.sizes()[1];
    CHECK(near(a, edge + 50));
    p[1]->setVisible(true);
    f.ctx.update(0);
    REQUIRE(f.sp.sizes().size() == 3);
    CHECK(near(f.sp.sizes()[1], 200));
    CHECK(f.sp.sizes()[0] >= 20);
    CHECK(f.sp.sizes()[2] >= 20);
    CHECK(near(f.sp.sizes()[0] + f.sp.sizes()[2], 200));
    // The others gave way in proportion to their sizes.
    CHECK(near(f.sp.sizes()[0] / f.sp.sizes()[2], a / c));
}

TEST_CASE("setSizes while a stretch pane is hidden keeps its size for when it is shown") {
    Fixture f(412);
    auto p = f.panes(3);
    setMins(p, 20);
    p[1]->layout().stretch = 1;
    f.sp.setSizes({100, 200, 100});
    f.ctx.update(0);
    p[1]->setVisible(false);
    f.ctx.update(0);
    f.sp.setSizes({300, 100});
    f.ctx.update(0);
    p[1]->setVisible(true);
    f.ctx.update(0);
    REQUIRE(f.sp.sizes().size() == 3);
    CHECK(near(f.sp.sizes()[1], 200));
    CHECK(near(f.sp.sizes()[0], 150));
    CHECK(near(f.sp.sizes()[2], 50));
}

TEST_CASE("an un-hovered handle fades out") {
    Fixture f(406);
    auto p = f.panes(2);
    setMins(p);
    f.sp.setSizes({200, 200});
    f.ctx.update(0);
    const wb::Theme& th = f.ctx.theme();
    const wb::Style hover = th.resolve("Splitter", "", wb::WidgetState::Hovered, "handle");
    const float T = th.resolve("Splitter", "", 0, "handle").transitionSeconds;
    REQUIRE(T > 0);
    const wb::Color border = th.resolve("Splitter", "", 0, "handle").border;
    // The strongest fill alpha inside the handle (x 200..206), ignoring the border line.
    auto fillAlpha = [&] {
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        int best = 0;
        for (const auto& v : dl.vertices)
            if (v.pos.x >= 199.5f && v.pos.x <= 206.5f && v.color != border.packABGR())
                best = std::max(best, static_cast<int>(v.color >> 24));
        return best;
    };
    CHECK(fillAlpha() == 0);
    pointer(f.ctx, f.win, PointerAction::Move, {203, 50});
    f.ctx.update(T * 3);
    CHECK(fillAlpha() == hover.background.a);
    pointer(f.ctx, f.win, PointerAction::Move, {50, 50});
    f.ctx.update(T * 0.4f);
    const int mid = fillAlpha();
    CHECK(mid > 0);
    CHECK(mid < hover.background.a);
    f.ctx.update(T * 3);
    CHECK(fillAlpha() == 0);
}

TEST_CASE("a focused handle uses the Focused part style") {
    Fixture f(406);
    auto p = f.panes(2);
    setMins(p);
    f.sp.setSizes({200, 200});
    f.ctx.update(0);
    const wb::Style focus = f.ctx.theme().resolve("Splitter", "", wb::WidgetState::Focused, "handle");
    CHECK(focus.background.a == 0x66);
    auto fill = [&](wb::Color c) {
        const wb::DrawList& dl = f.ctx.paintWindow(f.win);
        int n = 0;
        for (const auto& v : dl.vertices)
            if (v.color == c.packABGR() && v.pos.x >= 199.5f && v.pos.x <= 206.5f) ++n;
        return n;
    };
    CHECK(fill(focus.background) == 0);
    REQUIRE(f.sp.focusHandle(0));
    f.ctx.update(1);
    CHECK(fill(focus.background) > 0);
}

TEST_CASE("the cursor stays ResizeH while a handle drag leaves the splitter") {
    Fixture f(406);
    auto p = f.panes(2);
    f.sp.setSizes({200, 200});
    f.ctx.update(0);
    pointer(f.ctx, f.win, PointerAction::Down, {203, 50});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    pointer(f.ctx, f.win, PointerAction::Move, {203, 500});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    pointer(f.ctx, f.win, PointerAction::Move, {900, 500});
    CHECK(f.plat.cursor == Cursor::ResizeH);
    pointer(f.ctx, f.win, PointerAction::Up, {900, 500});
}

TEST_CASE("removing the splitter from a sizesChanged handler after a key is safe") {
    Fixture f(406);
    auto p = f.panes(2);
    setMins(p);
    f.sp.setSizes({200, 200});
    f.ctx.update(0);
    wb::Widget& parent = f.win.root();
    f.sp.onSizesChanged([&] { f.sp.remove(); });
    REQUIRE(f.sp.focusHandle(0));
    key(f.ctx, f.win, wb::Key::Right);
    f.ctx.update(0);
    CHECK(parent.children().empty());
}

TEST_CASE("a splitter is a spatial navigation target only with a tab stop, and a limit key goes on") {
    Fixture f(412);
    auto& left = f.sp.add<FocusLeaf>();
    auto& right = f.sp.add<FocusLeaf>();
    setMins({&left, &right});
    f.sp.setSizes({200, 200});
    f.ctx.update(0);
    left.focus();
    REQUIRE(left.hasFocus());
    CHECK_FALSE(f.sp.focusable());
    key(f.ctx, f.win, wb::Key::Right);
    CHECK(right.hasFocus());
    // Focused by focusHandle at a limit: the arrow is not consumed, navigation moves on.
    REQUIRE(f.sp.focusHandle(0));
    key(f.ctx, f.win, wb::Key::End);
    CHECK(f.sp.hasFocus());
    key(f.ctx, f.win, wb::Key::Right);  // at the limit
    CHECK(right.hasFocus());
    // With a tab stop it is a candidate: from the left leaf, Right picks the nearer one.
    f.sp.setTabStop(true);
    CHECK(f.sp.focusable());
}

TEST_CASE("Tab without a tab stop leaves the splitter at once") {
    Fixture f(412);
    auto p = f.panes(2);
    auto& after = f.sp.add<FocusLeaf>();
    p.push_back(&after);
    setMins(p);
    f.sp.setSizes({100, 100, 200});
    f.ctx.update(0);
    REQUIRE(f.sp.focusHandle(0));
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(after.hasFocus());
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(0));
}

TEST_CASE("Shift+Tab into a tab-stop splitter starts at the last handle") {
    Fixture f(412);
    auto p = f.panes(2);
    auto& after = f.sp.add<FocusLeaf>();
    p.push_back(&after);
    setMins(p);
    f.sp.setTabStop(true);
    f.sp.setSizes({100, 100, 200});
    f.ctx.update(0);
    after.focus();
    REQUIRE(f.sp.currentHandle() == std::optional<std::size_t>(0));
    key(f.ctx, f.win, wb::Key::Tab, {.shift = true});
    REQUIRE(f.sp.hasFocus());
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(1));
    key(f.ctx, f.win, wb::Key::Tab, {.shift = true});
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(0));
}

TEST_CASE("a partial re-show stays stable across later layouts") {
    Fixture f(512);
    auto p = f.panes(3);
    setMins(p, 20);
    p[1]->layout().stretch = 1;
    p[2]->layout().stretch = 1;
    f.sp.setSizes({100, 200, 200});
    f.ctx.update(0);
    p[1]->setVisible(false);
    p[2]->setVisible(false);
    f.ctx.update(0);
    f.sp.setSizes({300});
    f.ctx.update(0);
    p[1]->setVisible(true);
    f.ctx.update(0);
    const std::vector<float> shown = f.sp.sizes();
    REQUIRE(shown.size() == 2);
    CHECK(near(shown[1], 200));
    f.sp.invalidateLayout();
    f.ctx.update(0);
    CHECK(f.sp.sizes() == shown);
}

TEST_CASE("focusHandle works while a handle is held, and Tab leaves a held splitter") {
    Fixture f(412);
    auto p = f.panes(2);
    auto& after = f.sp.add<FocusLeaf>();
    p.push_back(&after);
    setMins(p);
    f.sp.setTabStop(true);
    f.sp.setSizes({100, 100, 200});
    f.ctx.update(0);
    pointer(f.ctx, f.win, PointerAction::Down, {209, 50});  // handle 1, held
    CHECK_FALSE(f.sp.hasFocus());
    CHECK(f.sp.focusHandle(1));
    CHECK(f.sp.hasFocus());
    key(f.ctx, f.win, wb::Key::Tab);
    CHECK(after.hasFocus());
    pointer(f.ctx, f.win, PointerAction::Up, {209, 50});
}

TEST_CASE("the current handle follows its pane when panes are hidden or removed") {
    Fixture f(412);
    auto p = f.panes(3);
    setMins(p);
    f.sp.setSizes({100, 100, 200});
    f.ctx.update(0);
    REQUIRE(f.sp.focusHandle(1));
    p[0]->setVisible(false);
    f.ctx.update(0);
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(0));  // still between panes 1 and 2
    p[0]->setVisible(true);
    f.ctx.update(0);
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(1));
    p[2]->remove();
    f.ctx.update(0);
    f.ctx.update(0);
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(0));  // clamped
}

TEST_CASE("a refused focusHandle leaves the current handle alone") {
    Fixture f(412);
    auto p = f.panes(3);
    f.sp.setSizes({100, 100, 200});
    f.ctx.update(0);
    REQUIRE(f.sp.focusHandle(0));
    f.sp.setEnabled(false);
    CHECK_FALSE(f.sp.focusHandle(1));
    CHECK(f.sp.currentHandle() == std::optional<std::size_t>(0));
    f.sp.setEnabled(true);
}

TEST_CASE("Splitter::setTooltip returns the Splitter for fluent chains") {
    static_assert(std::is_same_v<decltype(std::declval<wb::Splitter&>().setTooltip("")), wb::Splitter&>);
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 100}});
    auto& split = win.root().add<wb::Splitter>();
    CHECK(&split.setTooltip("Drag to resize").setHandleThickness(4) == &split);
    CHECK(split.tooltip() == "Drag to resize");
}
