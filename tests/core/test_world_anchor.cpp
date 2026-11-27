#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_anchor.hpp"

using doctest::Approx;
using wb::test::CountingLeaf;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

// World x and y are layout units of the 400x300 window; z is the distance (negative: behind).
std::optional<wb::Projection> project(wb::Vec3 p) {
    return wb::Projection{{p.x / 400, p.y / 300}, p.z < 0, std::abs(p.z)};
}

// A 400x300 window: a Canvas holding two CountingLeaf siblings and a layer filling it.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    CountingLeaf& sibA;
    CountingLeaf& sibB;
    wb::WorldAnchorLayer& layer;

    Fixture()
        : win(ctx.createWindow({.size{400, 300}})), canvas(win.root().add<wb::Canvas>()),
          sibA(canvas.add<CountingLeaf>(wb::Size{30, 10})), sibB(canvas.add<CountingLeaf>(wb::Size{30, 10})),
          layer(canvas.add<wb::WorldAnchorLayer>()) {
        sibB.layout().offsets = {0, 200, 0, 0};
        layer.layout().anchors = {0, 0, 1, 1};
        layer.setProjector(project);
        ctx.update(0);
    }
    void frame() {
        layer.reproject();
        ctx.update(0);
    }
};

wb::Rect drawn(const wb::Widget& w) { return w.windowTransform().mapBounds(w.bounds()); }

void checkRect(wb::Rect r, wb::Rect e) {
    CHECK(r.x == Approx(e.x));
    CHECK(r.y == Approx(e.y));
    CHECK(r.w == Approx(e.w));
    CHECK(r.h == Approx(e.h));
}

bool shown(const wb::Widget& w) { return w.visible() && w.parent() && w.parent()->visible(); }

// Fills its bounds with one colour.
struct Swatch : wb::Widget {
    wb::Color color{10, 200, 30, 255};
    wb::Size size{40, 20};
    wb::Size measure(wb::Size) override { return size; }
    void paint(wb::Painter& p) override { p.fillRect(bounds(), color); }
};

std::uint32_t rgbOf(std::uint32_t abgr) { return abgr & 0xFFFFFFu; }
std::uint8_t alphaOf(std::uint32_t abgr) { return static_cast<std::uint8_t>(abgr >> 24); }

}  // namespace

TEST_CASE("an anchor sits with its pivot on the projected point") {
    Fixture f;
    auto& leaf = f.layer.addAnchored<CountingLeaf>({.position{100, 80, 5}}, wb::Size{40, 20});
    CHECK(f.layer.anchorCount() == 1);
    CHECK_FALSE(shown(leaf));  // not projected yet
    f.frame();
    CHECK(shown(leaf));
    checkRect(drawn(leaf), {80, 60, 40, 20});
    CHECK(f.layer.onScreen(leaf));
    CHECK_FALSE(f.layer.atEdge(leaf));
    CHECK(std::isnan(f.layer.edgeAngle(leaf)));
    // Placed by reproject() alone, before any layout runs.
    auto& second = f.layer.addAnchored<CountingLeaf>({.position{200, 100, 5}, .pivot{0, 0}}, wb::Size{10, 10});
    f.layer.reproject();
    checkRect(drawn(second), {200, 100, 10, 10});
    REQUIRE(f.layer.anchorOf(second) != nullptr);
    CHECK(f.layer.anchorOf(second)->pivot == wb::Vec2{0, 0});
}

TEST_CASE("moving anchors repaints without relayout") {
    Fixture f;
    auto& a = f.layer.addAnchored<CountingLeaf>({.position{100, 80, 5}}, wb::Size{40, 20});
    auto& b = f.layer.addAnchored<CountingLeaf>({.position{200, 80, 5}, .offset{3, 4}}, wb::Size{20, 20});
    f.frame();
    a.reset();
    b.reset();
    f.sibA.reset();
    f.sibB.reset();
    const std::uint64_t before = wb::test::measureCalls();
    for (int i = 0; i < 60; ++i) {
        wb::test::clearRedraw(f.ctx);
        const float t = static_cast<float>(i + 1);
        CHECK(f.layer.setAnchorPosition(a, {100 + t, 80 + t, 5}));
        CHECK(f.layer.setAnchorPosition(b, {200 - t, 80 + t * 0.5f, 5}));
        f.layer.reproject();
        CHECK(f.ctx.needsRedraw());
        f.ctx.update(1.f / 60);
        checkRect(drawn(a), {80 + t, 60 + t, 40, 20});
        checkRect(drawn(b), {200 - t - 10 + 3, 80 + t * 0.5f - 20 + 4, 20, 20});
    }
    CHECK(a.measures == 0);
    CHECK(b.measures == 0);
    CHECK(f.sibA.measures == 0);
    CHECK(f.sibB.measures == 0);
    CHECK(wb::test::measureCalls() == before);
}

TEST_CASE("Hide mode hides off-screen and behind targets") {
    Fixture f;
    auto& leaf = f.layer.addAnchored<CountingLeaf>({.position{100, 80, 5}}, wb::Size{40, 20});
    f.frame();
    REQUIRE(shown(leaf));
    const wb::Rect before = drawn(leaf);
    f.layer.setAnchorPosition(leaf, {500, 80, 5});
    f.frame();
    CHECK_FALSE(shown(leaf));
    CHECK_FALSE(f.layer.onScreen(leaf));
    f.layer.setAnchorPosition(leaf, {100, 80, -1});
    f.frame();
    CHECK_FALSE(shown(leaf));
    CHECK_FALSE(f.layer.onScreen(leaf));
    f.layer.setAnchorPosition(leaf, {100, 80, 5});
    f.layer.reproject();
    CHECK(shown(leaf));
    checkRect(drawn(leaf), before);
    f.ctx.update(0);
    checkRect(drawn(leaf), before);
}

TEST_CASE("showing and hiding re-arranges only the layer") {
    Fixture f;
    auto& leaf = f.layer.addAnchored<CountingLeaf>({.position{100, 80, 5}}, wb::Size{40, 20});
    f.frame();
    leaf.reset();
    f.sibA.reset();
    f.sibB.reset();
    for (int i = 0; i < 10; ++i) {
        f.layer.setAnchorPosition(leaf, {-50, 80, 5});
        f.frame();
        CHECK_FALSE(shown(leaf));
        f.layer.setAnchorPosition(leaf, {100, 80, 5});
        f.frame();
        CHECK(shown(leaf));
    }
    CHECK(f.sibA.measures == 0);
    CHECK(f.sibB.measures == 0);
    CHECK(leaf.measures == 0);  // its own size never changed
}

TEST_CASE("distance fade and scale") {
    Fixture f;
    wb::WorldAnchor a{.position{100, 80, 15}};
    a.fadeNear = 10;
    a.fadeFar = 20;
    a.scaleNear = 10;
    a.scaleFar = 20;
    a.minScale = 0.5f;
    auto& leaf = f.layer.addAnchored<CountingLeaf>(a, wb::Size{40, 20});
    f.frame();
    REQUIRE(shown(leaf));
    CHECK(leaf.effectiveOpacity() == Approx(0.5f));
    checkRect(drawn(leaf), {85, 65, 30, 15});  // 0.75 about the pivot: (100, 80) stays put
    CHECK(leaf.windowTransform().map({20, 20}).x == Approx(100));
    CHECK(leaf.windowTransform().map({20, 20}).y == Approx(80));
    f.layer.setAnchorPosition(leaf, {100, 80, 25});
    f.frame();
    CHECK(shown(leaf));
    CHECK(leaf.effectiveOpacity() == 0.f);
    checkRect(drawn(leaf), {90, 70, 20, 10});
    f.layer.setAnchorPosition(leaf, {100, 80, 5});
    f.frame();
    CHECK(leaf.effectiveOpacity() == 1.f);
    checkRect(drawn(leaf), {80, 60, 40, 20});
    a.maxDistance = 30;
    a.position = {100, 80, 31};
    CHECK(f.layer.setAnchor(leaf, a));
    f.frame();
    CHECK_FALSE(shown(leaf));
    f.layer.setAnchorPosition(leaf, {100, 80, 29});
    f.frame();
    CHECK(shown(leaf));
    // A pair that is not increasing, or not finite, is off.
    a.position = {100, 80, 15};
    a.fadeNear = 20;
    a.fadeFar = 10;
    a.scaleNear = kNaN;
    CHECK(f.layer.setAnchor(leaf, a));
    f.frame();
    CHECK(leaf.effectiveOpacity() == 1.f);
    checkRect(drawn(leaf), {80, 60, 40, 20});
}

TEST_CASE("a NaN or nullopt projection hides the anchor in both modes") {
    for (const auto mode : {wb::Offscreen::Hide, wb::Offscreen::Edge}) {
        CAPTURE(static_cast<int>(mode));
        Fixture f;
        auto& leaf = f.layer.addAnchored<CountingLeaf>({.position{100, 80, 5}, .offscreen = mode}, wb::Size{40, 20});
        f.frame();
        REQUIRE(shown(leaf));
        auto finite = [&] {
            const wb::Widget& slot = *leaf.parent();
            const wb::RenderTransform t = slot.renderTransform();
            CHECK(std::isfinite(t.translate.x));
            CHECK(std::isfinite(t.translate.y));
            CHECK(std::isfinite(t.scale.x));
            CHECK(std::isfinite(t.scale.y));
            CHECK(std::isfinite(slot.opacity()));
        };
        const wb::Projection bad[] = {
            {{kNaN, 0.5f}, false, 5}, {{0.5f, kNaN}, false, 5}, {{0.5f, 0.5f}, false, kNaN},
            {{1e30f, 0.5f}, false, 5}, {{-1e30f, 1e30f}, false, 5},
        };
        for (const wb::Projection& p : bad) {
            f.layer.setProjector([p](wb::Vec3) { return std::optional<wb::Projection>(p); });
            f.frame();
            if (std::isnan(p.viewport.x) || std::isnan(p.viewport.y) || std::isnan(p.distance) ||
                mode == wb::Offscreen::Hide)
                CHECK_FALSE(shown(leaf));
            CHECK_FALSE(f.layer.onScreen(leaf));
            finite();
            f.layer.setProjector(project);
            f.frame();
            REQUIRE(shown(leaf));
        }
        f.layer.setProjector([](wb::Vec3) { return std::optional<wb::Projection>(); });
        f.frame();
        CHECK_FALSE(shown(leaf));
        finite();
        f.layer.setProjector({});  // no projector: everything hides
        f.frame();
        CHECK_FALSE(shown(leaf));
        f.layer.setProjector(project);
        f.frame();
        CHECK(shown(leaf));
        // A target at the camera (distance 0) shows; one crossing behind in a frame hides.
        f.layer.setAnchorPosition(leaf, {100, 80, 0});
        f.frame();
        CHECK(shown(leaf));
        f.layer.setAnchorPosition(leaf, {100, 80, -0.001f});
        f.frame();
        CHECK_FALSE(f.layer.onScreen(leaf));
        if (mode == wb::Offscreen::Hide) CHECK_FALSE(shown(leaf));
        finite();
    }
}

TEST_CASE("a resize re-places anchors from the cached projection without projecting") {
    Fixture f;
    int calls = 0;
    f.layer.setProjector([&](wb::Vec3 p) {
        ++calls;
        return project(p);
    });
    auto& leaf = f.layer.addAnchored<CountingLeaf>({.position{100, 80, 5}}, wb::Size{40, 20});
    auto& off = f.layer.addAnchored<CountingLeaf>({.position{500, 80, 5}}, wb::Size{40, 20});
    f.frame();
    CHECK(calls == 2);
    CHECK_FALSE(shown(off));
    calls = 0;
    f.win.resize({800, 600});
    f.ctx.update(0);
    CHECK(calls == 0);
    REQUIRE(shown(leaf));
    checkRect(drawn(leaf), {180, 140, 40, 20});  // viewport (0.25, 0.267) of 800x600
    CHECK_FALSE(shown(off));  // viewport x 1.25 is off any width
    f.win.resize({400, 300});
    f.ctx.update(0);
    CHECK(calls == 0);
    CHECK_FALSE(shown(off));
    checkRect(drawn(leaf), {80, 60, 40, 20});
    // A layout that shrinks the layer hides a target now outside it, and shows it again.
    f.layer.layout().anchors = {0, 0, 0.2f, 1};
    f.ctx.update(0);
    CHECK(calls == 0);
    CHECK_FALSE(shown(leaf));
    f.layer.layout().anchors = {0, 0, 1, 1};
    f.ctx.update(0);
    CHECK(calls == 0);
    CHECK(shown(leaf));
    checkRect(drawn(leaf), {80, 60, 40, 20});
}

TEST_CASE("a projector that removes its anchor or the layer is safe") {
    SUBCASE("the anchored widget") {
        Fixture f;
        auto& a = f.layer.addAnchored<CountingLeaf>({.position{10, 10, 5}}, wb::Size{10, 10});
        auto& b = f.layer.addAnchored<CountingLeaf>({.position{20, 20, 5}}, wb::Size{10, 10});
        auto& c = f.layer.addAnchored<CountingLeaf>({.position{30, 30, 5}}, wb::Size{10, 10});
        wb::Widget* victim = &b;
        f.layer.setProjector([&](wb::Vec3 p) {
            if (p.x == 20 && victim) std::exchange(victim, nullptr)->remove(wb::Transition::Immediate);
            return project(p);
        });
        f.frame();
        CHECK(f.layer.anchorCount() == 2);
        CHECK(shown(a));
        CHECK(shown(c));
        CHECK(f.layer.children().size() == 2);
        f.frame();
        CHECK(shown(c));
    }
    SUBCASE("the anchored widget's slot") {
        Fixture f;
        auto& a = f.layer.addAnchored<CountingLeaf>({.position{10, 10, 5}}, wb::Size{10, 10});
        auto& b = f.layer.addAnchored<CountingLeaf>({.position{20, 20, 5}}, wb::Size{10, 10});
        auto& c = f.layer.addAnchored<CountingLeaf>({.position{30, 30, 5}}, wb::Size{10, 10});
        wb::Widget* victim = b.parent();
        f.layer.setProjector([&](wb::Vec3 p) {
            if (p.x == 20 && victim) std::exchange(victim, nullptr)->remove(wb::Transition::Immediate);
            return project(p);
        });
        f.frame();
        CHECK(f.layer.anchorCount() == 2);
        CHECK(shown(a));
        CHECK(shown(c));
    }
    SUBCASE("the layer") {
        Fixture f;
        f.layer.addAnchored<CountingLeaf>({.position{10, 10, 5}}, wb::Size{10, 10});
        f.layer.addAnchored<CountingLeaf>({.position{20, 20, 5}}, wb::Size{10, 10});
        f.layer.addAnchored<CountingLeaf>({.position{30, 30, 5}}, wb::Size{10, 10});
        wb::Widget* victim = &f.layer;
        int calls = 0;
        f.layer.setProjector([&](wb::Vec3 p) {
            ++calls;
            if (p.x == 20 && victim) std::exchange(victim, nullptr)->remove(wb::Transition::Immediate);
            return project(p);
        });
        f.layer.reproject();
        CHECK(calls == 2);
        CHECK(f.canvas.children().size() == 2);
        f.ctx.update(0);
    }
    SUBCASE("adding an anchor") {
        Fixture f;
        f.layer.addAnchored<CountingLeaf>({.position{10, 10, 5}}, wb::Size{10, 10});
        CountingLeaf* added = nullptr;
        f.layer.setProjector([&](wb::Vec3 p) {
            if (!added) added = &f.layer.addAnchored<CountingLeaf>({.position{50, 50, 5}}, wb::Size{10, 10});
            return project(p);
        });
        f.frame();
        REQUIRE(added);
        CHECK_FALSE(shown(*added));  // placed at the next reproject()
        f.frame();
        CHECK(shown(*added));
        checkRect(drawn(*added), {45, 40, 10, 10});
    }
    SUBCASE("replacing the projector") {
        Fixture f;
        f.layer.addAnchored<CountingLeaf>({.position{10, 10, 5}}, wb::Size{10, 10});
        auto& b = f.layer.addAnchored<CountingLeaf>({.position{20, 20, 5}}, wb::Size{10, 10});
        int calls = 0;
        f.layer.setProjector([&, keep = std::vector<int>(64, 1)](wb::Vec3 p) {
            ++calls;
            f.layer.setProjector([](wb::Vec3) { return std::optional<wb::Projection>(); });
            CHECK(keep[63] == 1);  // the running projector is still alive
            return project(p);
        });
        f.frame();
        CHECK(calls == 2);  // the running one finishes this reproject()
        CHECK(shown(b));
        f.frame();
        CHECK_FALSE(shown(b));
    }
}

TEST_CASE("a throwing projector leaves the rest placed as before") {
    Fixture f;
    auto& a = f.layer.addAnchored<CountingLeaf>({.position{10, 10, 5}}, wb::Size{10, 10});
    auto& b = f.layer.addAnchored<CountingLeaf>({.position{20, 20, 5}}, wb::Size{10, 10});
    auto& c = f.layer.addAnchored<CountingLeaf>({.position{30, 30, 5}}, wb::Size{10, 10});
    f.frame();
    const wb::Rect b0 = drawn(b), c0 = drawn(c);
    f.layer.setAnchorPosition(a, {110, 110, 5});
    f.layer.setAnchorPosition(b, {120, 120, 5});
    f.layer.setAnchorPosition(c, {130, 130, 5});
    f.layer.setProjector([](wb::Vec3 p) {
        if (p.x == 120) throw std::runtime_error("projector");
        return project(p);
    });
    CHECK_THROWS_AS(f.layer.reproject(), std::runtime_error);
    f.ctx.update(0);
    checkRect(drawn(a), {105, 100, 10, 10});
    checkRect(drawn(b), b0);
    checkRect(drawn(c), c0);
    CHECK(shown(b));
    CHECK(shown(c));
    f.layer.setProjector(project);
    f.frame();
    checkRect(drawn(c), {125, 120, 10, 10});
}

TEST_CASE("removing the anchored widget removes its slot") {
    Fixture f;
    auto& a = f.layer.addAnchored<CountingLeaf>({.position{10, 10, 5}}, wb::Size{10, 10});
    auto& b = f.layer.addAnchored<CountingLeaf>({.position{20, 20, 5}}, wb::Size{10, 10});
    f.frame();
    CHECK(f.layer.anchorCount() == 2);
    b.remove(wb::Transition::Immediate);
    CHECK(f.layer.anchorCount() == 1);
    f.ctx.update(0);
    CHECK(f.layer.children().size() == 1);
    // A widget not added through addAnchored is refused.
    CHECK_FALSE(f.layer.setAnchorPosition(f.sibA, {1, 1, 1}));
    CHECK_FALSE(f.layer.setAnchor(f.sibA, {}));
    CHECK(f.layer.anchorOf(f.sibA) == nullptr);
    CHECK_FALSE(f.layer.setAnchorPosition(*a.parent(), {1, 1, 1}));  // nor the slot itself
    CHECK(f.layer.setAnchorPosition(a, {50, 50, 5}));
    f.frame();
    CHECK(shown(a));
    // Moving the widget out of its slot also removes the slot.
    REQUIRE(a.moveTo(f.canvas));
    CHECK(f.layer.anchorCount() == 0);
    CHECK_FALSE(f.layer.setAnchorPosition(a, {1, 1, 1}));
    f.ctx.update(0);
    CHECK(f.layer.children().empty());
    f.frame();
}

TEST_CASE("the user's own transform and opacity are kept") {
    Fixture f;
    wb::WorldAnchor a{.position{100, 80, 15}};
    a.fadeNear = 10;
    a.fadeFar = 20;
    auto& sw = f.layer.addAnchored<Swatch>(a);
    sw.setOpacity(0.5f);
    sw.setRenderTransform({.translate{10, 0}});
    f.frame();
    CHECK(sw.opacity() == 0.5f);
    CHECK(sw.renderTransform().translate == wb::Vec2{10, 0});
    CHECK(sw.effectiveOpacity() == Approx(0.25f));
    checkRect(drawn(sw), {90, 60, 40, 20});
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    int n = 0;
    for (const auto& v : dl.vertices) {
        if (rgbOf(v.color) != rgbOf(sw.color.packABGR())) continue;
        ++n;
        CHECK(alphaOf(v.color) == 64);
    }
    CHECK(n > 0);
}

TEST_CASE("an anchor at exactly the fade's far distance is transparent but shown") {
    Fixture f;
    wb::WorldAnchor a{.position{100, 80, 20}};
    a.fadeNear = 10;
    a.fadeFar = 20;
    auto& leaf = f.layer.addAnchored<CountingLeaf>(a, wb::Size{40, 20});
    f.frame();
    CHECK(shown(leaf));
    CHECK(f.layer.onScreen(leaf));
    CHECK(leaf.effectiveOpacity() == 0.f);
}

// Projections are fractions of the window (Decisions "World anchors"), not of the layer: a layer
// whose frame starts at (50, 50) still puts the pivot on the window point.
TEST_CASE("a layer inside an offset parent puts the pivot on the projected window point") {
    for (const auto mode : {wb::Offscreen::Hide, wb::Offscreen::Edge}) {
        CAPTURE(static_cast<int>(mode));
        wb::Context ctx;
        wb::Window& win = ctx.createWindow({.size{400, 300}});
        auto& outer = win.root().add<wb::Canvas>();
        auto& panel = outer.add<wb::Canvas>();
        panel.layout().anchors = {0, 0, 1, 1};
        panel.layout().offsets = {50, 50, -50, -50};
        auto& layer = panel.add<wb::WorldAnchorLayer>();
        layer.layout().anchors = {0, 0, 1, 1};
        layer.setProjector(project);
        ctx.update(0);
        REQUIRE(drawn(layer).x == Approx(50));
        REQUIRE(drawn(layer).y == Approx(50));
        auto& leaf = layer.addAnchored<CountingLeaf>({.position{100, 80, 5}, .offscreen = mode}, wb::Size{40, 20});
        layer.reproject();
        ctx.update(0);
        REQUIRE(shown(leaf));
        CHECK(layer.onScreen(leaf));
        checkRect(drawn(leaf), {80, 60, 40, 20});
        // The pivot (20, 20) of the leaf lands exactly on (100, 80).
        CHECK(leaf.windowTransform().map({leaf.bounds().x + 20, leaf.bounds().y + 20}).x == Approx(100));
        CHECK(leaf.windowTransform().map({leaf.bounds().x + 20, leaf.bounds().y + 20}).y == Approx(80));
        // Outside the layer (but inside the window): (30, 80) is left of x = 50.
        layer.setAnchorPosition(leaf, {30, 80, 5});
        layer.reproject();
        ctx.update(0);
        CHECK_FALSE(layer.onScreen(leaf));
        if (mode == wb::Offscreen::Hide) {
            CHECK_FALSE(shown(leaf));
        } else {
            // The clamp rect is the layer's {50, 50, 300, 200} inset by 24.
            REQUIRE(shown(leaf));
            CHECK(layer.atEdge(leaf));
            CHECK(drawn(leaf).x == Approx(74));
        }
        // An off-screen target: the edge of the layer's clamp rect, right side x = 326.
        layer.setAnchorPosition(leaf, {800, 150, 5});
        layer.reproject();
        ctx.update(0);
        if (mode == wb::Offscreen::Edge) {
            CHECK(layer.edgeAngle(leaf) == Approx(0));
            CHECK(drawn(leaf).x + drawn(leaf).w == Approx(326));
            CHECK(drawn(leaf).y + drawn(leaf).h / 2 == Approx(150));
        }
    }
}

TEST_CASE("re-shown content reappears from the cached projection at the next layout") {
    for (const auto mode : {wb::Offscreen::Hide, wb::Offscreen::Edge}) {
        CAPTURE(static_cast<int>(mode));
        Fixture f;
        int calls = 0;
        f.layer.setProjector([&](wb::Vec3 p) {
            ++calls;
            return project(p);
        });
        auto& leaf = f.layer.addAnchored<CountingLeaf>({.position{100, 80, 5}, .offscreen = mode}, wb::Size{40, 20});
        f.frame();
        REQUIRE(shown(leaf));
        leaf.setVisible(false, wb::Transition::Immediate);
        f.ctx.update(0);
        CHECK_FALSE(shown(leaf));
        CHECK_FALSE(f.layer.onScreen(leaf));
        calls = 0;
        leaf.setVisible(true, wb::Transition::Immediate);
        f.ctx.update(0);  // no reproject()
        CHECK(calls == 0);
        CHECK(shown(leaf));
        CHECK(f.layer.onScreen(leaf));
        checkRect(drawn(leaf), {80, 60, 40, 20});
    }
}

TEST_CASE("an anchor faded to opacity 0 takes no pointer and no focus") {
    Fixture f;
    wb::WorldAnchor a{.position{100, 80, 25}, .pivot{0.5f, 0.5f}};
    a.fadeNear = 10;
    a.fadeFar = 20;
    auto& button = f.layer.addAnchored<wb::Button>(a, "Go");
    int clicks = 0;
    button.clicked.connect([&] { ++clicks; });
    auto click = [&] {
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{.action = wb::PointerAction::Down, .pos{100, 80}});
        f.ctx.queueEvent(f.win.id(), wb::PointerEvent{.action = wb::PointerAction::Up, .pos{100, 80}});
        f.ctx.update(0);
    };
    f.frame();
    REQUIRE(shown(button));
    REQUIRE(button.effectiveOpacity() == 0.f);
    click();
    CHECK(clicks == 0);
    button.focus();
    CHECK_FALSE(button.hasFocus());
    f.ctx.queueEvent(f.win.id(), wb::KeyEvent{wb::Key::Tab, true});
    f.ctx.update(0);
    CHECK_FALSE(button.hasFocus());
    // Faded back in, it is a target again.
    f.layer.setAnchorPosition(button, {100, 80, 15});
    f.frame();
    REQUIRE(button.effectiveOpacity() > 0.f);
    click();
    CHECK(clicks == 1);
    button.focus();
    CHECK(button.hasFocus());
}
