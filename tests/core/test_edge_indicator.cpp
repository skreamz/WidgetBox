#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/render_plan.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/animation.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/theme.hpp"
#include "widgetbox/skin.hpp"
#include "widgetbox/world_anchor.hpp"

using doctest::Approx;
using wb::test::CountingLeaf;

namespace {

constexpr auto kSkinTex = static_cast<wb::TextureId>(7);

// World x and y are layout units of the 400x300 window; z is the distance (negative: behind).
std::optional<wb::Projection> project(wb::Vec3 p) {
    return wb::Projection{{p.x / 400, p.y / 300}, p.z < 0, std::abs(p.z)};
}

// A 400x300 window with a layer filling a Canvas; edge inset 24, so the clamp rect is
// {24, 24, 352, 252} with its centre at (200, 150).
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::WorldAnchorLayer& layer;

    Fixture()
        : win(ctx.createWindow({.size{400, 300}})), canvas(win.root().add<wb::Canvas>()),
          layer(canvas.add<wb::WorldAnchorLayer>()) {
        layer.layout().anchors = {0, 0, 1, 1};
        layer.setProjector(project).setEdgeInset(24);
        ctx.update(0);
    }
    CountingLeaf& edgeLeaf(wb::Vec3 at) {
        return layer.addAnchored<CountingLeaf>({.position = at, .offscreen = wb::Offscreen::Edge}, wb::Size{20, 20});
    }
    void frame() {
        layer.reproject();
        ctx.update(0);
    }
};

wb::Rect drawn(const wb::Widget& w) { return w.windowTransform().mapBounds(w.bounds()); }

float degrees(float y, float x) { return std::atan2(y, x) * 180.f / std::numbers::pi_v<float>; }

// The solid vertices (alpha 255) of every command drawing `tex`.
std::vector<wb::Vertex> solidVertices(const wb::DrawList& dl, wb::TextureId tex) {
    std::vector<wb::Vertex> out;
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.texture != tex) continue;
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
            if ((v.color >> 24) == 255) out.push_back(v);
        }
    }
    return out;
}

// The arrow's triangle: the first fan triangle of the white-texture command (its solid edge).
std::vector<wb::Vec2> arrowTriangle(const wb::DrawList& dl) {
    std::vector<wb::Vec2> out;
    for (const wb::DrawCmd& c : dl.commands)
        if (c.texture == wb::detail::kWhiteTexture && c.indexCount >= 3)
            for (std::uint32_t i = 0; i < 3; ++i) out.push_back(dl.vertices[dl.indices[c.indexOffset + i]].pos);
    return out;
}

// The vertex opposite the longest side (the arrow's base).
wb::Vec2 tipOf(const std::vector<wb::Vec2>& t) {
    std::size_t best = 0;
    float longest = -1;
    for (std::size_t i = 0; i < 3; ++i) {
        const wb::Vec2 a = t[(i + 1) % 3], b = t[(i + 2) % 3];
        if (const float len = std::hypot(a.x - b.x, a.y - b.y); len > longest) {
            longest = len;
            best = i;
        }
    }
    return t[best];
}

void checkInside(wb::Rect r, wb::Rect clamp) {
    CHECK(r.x >= clamp.x - 1e-3f);
    CHECK(r.y >= clamp.y - 1e-3f);
    CHECK(r.x + r.w <= clamp.x + clamp.w + 1e-3f);
    CHECK(r.y + r.h <= clamp.y + clamp.h + 1e-3f);
}

}  // namespace

TEST_CASE("an off-screen target clamps to the edge on the ray from the centre") {
    Fixture f;
    auto& leaf = f.edgeLeaf({800, 150, 5});
    f.frame();
    REQUIRE(leaf.parent()->visible());
    const wb::Rect r = drawn(leaf);
    CHECK(r.x + r.w / 2 == Approx(376 - 10));
    CHECK(r.y + r.h / 2 == Approx(150));
    CHECK(r.x + r.w == Approx(376));
    CHECK(f.layer.atEdge(leaf));
    CHECK_FALSE(f.layer.onScreen(leaf));
    CHECK(f.layer.edgeAngle(leaf) == Approx(0));
    // The pivot and offset are ignored at the edge.
    wb::WorldAnchor a = *f.layer.anchorOf(leaf);
    a.pivot = {0, 0};
    a.offset = {-30, 40};
    CHECK(f.layer.setAnchor(leaf, a));
    f.frame();
    const wb::Rect r2 = drawn(leaf);
    CHECK(r2.x == Approx(r.x));
    CHECK(r2.y == Approx(r.y));
}

TEST_CASE("a corner target clamps to the corner region") {
    Fixture f;
    auto& leaf = f.edgeLeaf({800, 600, 5});
    f.frame();
    CHECK(f.layer.atEdge(leaf));
    CHECK(std::fabs(f.layer.edgeAngle(leaf) - degrees(450, 600)) < 0.01f);
    checkInside(drawn(leaf), {24, 24, 352, 252});
    // The edge point (368, 276) shifted inside: the leaf's centre at (366, 266).
    const wb::Rect r = drawn(leaf);
    CHECK(r.x + r.w / 2 == Approx(366));
    CHECK(r.y + r.h / 2 == Approx(266));
    // Huge coordinates clamp the same way.
    f.layer.setProjector([](wb::Vec3) { return std::optional<wb::Projection>({{1e30f, 1e30f}, false, 5}); });
    f.frame();
    CHECK(f.layer.atEdge(leaf));
    CHECK(f.layer.edgeAngle(leaf) == Approx(degrees(1, 1)));
    checkInside(drawn(leaf), {24, 24, 352, 252});
    f.layer.setProjector([](wb::Vec3) {
        constexpr float inf = std::numeric_limits<float>::infinity();
        return std::optional<wb::Projection>({{-inf, 0.5f}, false, 5});
    });
    f.frame();
    CHECK(f.layer.atEdge(leaf));
    CHECK(f.layer.edgeAngle(leaf) == Approx(180));
    CHECK(drawn(leaf).x == Approx(24));
}

TEST_CASE("a behind-camera target is never on screen and clamps to the bottom edge") {
    Fixture f;
    // Behind, at the centre: straight down.
    auto& leaf = f.edgeLeaf({200, 150, -5});
    f.frame();
    REQUIRE(leaf.parent()->visible());
    CHECK(f.layer.atEdge(leaf));
    CHECK_FALSE(f.layer.onScreen(leaf));
    CHECK(f.layer.edgeAngle(leaf) == Approx(90));
    wb::Rect r = drawn(leaf);
    CHECK(r.y + r.h == Approx(276));
    CHECK(r.x + r.w / 2 == Approx(200));
    // Behind, left of centre: down, keeping the side. d = (-50, 0 + 252).
    f.layer.setAnchorPosition(leaf, {150, 150, -5});
    f.frame();
    CHECK(f.layer.atEdge(leaf));
    CHECK(f.layer.edgeAngle(leaf) == Approx(degrees(252, -50)));
    r = drawn(leaf);
    CHECK(r.y + r.h == Approx(276));
    CHECK(r.x + r.w / 2 == Approx(175));
    // Behind and inside the clamp rect is never drawn mid-screen.
    for (const float x : {30.f, 100.f, 200.f, 300.f, 370.f})
        for (const float y : {30.f, 100.f, 150.f, 200.f, 270.f}) {
            CAPTURE(x);
            CAPTURE(y);
            f.layer.setAnchorPosition(leaf, {x, y, -1});
            f.frame();
            CHECK(f.layer.atEdge(leaf));
            CHECK(drawn(leaf).y + drawn(leaf).h == Approx(276));
            CHECK(f.layer.edgeAngle(leaf) > 0);
            CHECK(f.layer.edgeAngle(leaf) < 180);
        }
    // Crossing from in front to behind in one frame.
    f.layer.setAnchorPosition(leaf, {100, 80, 5});
    f.frame();
    CHECK(f.layer.onScreen(leaf));
    f.layer.setAnchorPosition(leaf, {100, 80, -0.001f});
    f.frame();
    CHECK_FALSE(f.layer.onScreen(leaf));
    CHECK(f.layer.atEdge(leaf));
    CHECK(drawn(leaf).y + drawn(leaf).h == Approx(276));
}

TEST_CASE("the clamp rect respects the safe area") {
    for (const bool respect : {true, false}) {
        CAPTURE(respect);
        Fixture f;
        f.win.setRespectSafeArea(respect);
        f.win.setSafeInsets({40, 0, 0, 0});
        f.ctx.update(0);
        auto& leaf = f.edgeLeaf({-500, 150, 5});
        f.frame();
        CHECK(f.layer.atEdge(leaf));
        CHECK(f.layer.edgeAngle(leaf) == Approx(180));
        CHECK(drawn(leaf).x == Approx(64));
        checkInside(drawn(leaf), {64, 24, 312, 252});
    }
}

TEST_CASE("the arrow is drawn rotated at the inflated boundary") {
    Fixture f;
    auto& leaf = f.edgeLeaf({800, 150, 5});
    f.frame();
    REQUIRE(f.layer.atEdge(leaf));
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    const std::vector<wb::Vec2> tri = arrowTriangle(dl);
    REQUIRE(tri.size() == 3);
    const wb::Vec2 c{(tri[0].x + tri[1].x + tri[2].x) / 3, (tri[0].y + tri[1].y + tri[2].y) / 3};
    CHECK(std::fabs(c.x - 388) < 0.5f);
    CHECK(std::fabs(c.y - 150) < 0.5f);
    // It points along +x: the tip (opposite the base, the longest side) lies straight right.
    const wb::Vec2 tip = tipOf(tri);
    CHECK(tip.x > c.x + 3);
    CHECK(std::fabs(tip.y - c.y) < 0.5f);
    // A corner target rotates it.
    f.layer.setAnchorPosition(leaf, {800, 600, 5});
    f.frame();
    const std::vector<wb::Vec2> t2 = arrowTriangle(f.ctx.paintWindow(f.win));
    REQUIRE(t2.size() == 3);
    const wb::Vec2 c2{(t2[0].x + t2[1].x + t2[2].x) / 3, (t2[0].y + t2[1].y + t2[2].y) / 3};
    const wb::Vec2 tip2 = tipOf(t2);
    CHECK(degrees(tip2.y - c2.y, tip2.x - c2.x) == Approx(f.layer.edgeAngle(leaf)).epsilon(0.02));
    // At the boundary of the clamp rect inflated by 12: t' = min(188 / 600, 138 / 450).
    CHECK(c2.x == Approx(200 + 600 * (138.f / 450)).epsilon(0.005));
    CHECK(c2.y == Approx(288).epsilon(0.005));
}

TEST_CASE("a part skin replaces the arrow") {
    Fixture f;
    f.layer.setSkin("arrow", {}, wb::PartSkin{.skin = wb::NineSlice{.texture = kSkinTex, .textureSize{12, 12}}});
    // d = (450, 450): 45 degrees; the arrow at t' = 138 / 450, so at (338, 288).
    auto& leaf = f.edgeLeaf({650, 600, 5});
    f.frame();
    REQUIRE(f.layer.atEdge(leaf));
    CHECK(f.layer.edgeAngle(leaf) == Approx(45));
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    CHECK(arrowTriangle(dl).empty());
    const std::vector<wb::Vertex> vs = solidVertices(dl, kSkinTex);
    REQUIRE_FALSE(vs.empty());
    // The texture's top-left corner: (-6, -6) about (338, 288) turned 45 degrees is (0, -8.49).
    const wb::Vertex* topLeft = &vs[0];
    for (const wb::Vertex& v : vs)
        if (v.uv.x + v.uv.y < topLeft->uv.x + topLeft->uv.y) topLeft = &v;
    CHECK(topLeft->uv.x == Approx(0));
    CHECK(topLeft->uv.y == Approx(0));
    CHECK(std::fabs(topLeft->pos.x - 338) < 1.f);
    CHECK(std::fabs(topLeft->pos.y - (288 - 6 * std::numbers::sqrt2_v<float>)) < 1.f);
    for (const wb::Vertex& v : vs) CHECK(std::hypot(v.pos.x - 338, v.pos.y - 288) < 6 * std::numbers::sqrt2_v<float> + 1);
}

TEST_CASE("coming back on screen leaves the edge") {
    Fixture f;
    auto& leaf = f.edgeLeaf({800, 150, 5});
    f.frame();
    REQUIRE(f.layer.atEdge(leaf));
    REQUIRE(arrowTriangle(f.ctx.paintWindow(f.win)).size() == 3);
    f.layer.setAnchorPosition(leaf, {100, 80, 5});
    f.frame();
    CHECK(f.layer.onScreen(leaf));
    CHECK_FALSE(f.layer.atEdge(leaf));
    CHECK(std::isnan(f.layer.edgeAngle(leaf)));
    const wb::Rect r = drawn(leaf);
    CHECK(r.x == Approx(90));  // pivot (0.5, 1) on (100, 80) again
    CHECK(r.y == Approx(60));
    CHECK(arrowTriangle(f.ctx.paintWindow(f.win)).empty());
}

TEST_CASE("edge anchors fade and scale with distance, and the arrow fades with them") {
    Fixture f;
    wb::WorldAnchor a{.position{800, 150, 15}, .offscreen = wb::Offscreen::Edge};
    a.fadeNear = 10;
    a.fadeFar = 20;
    a.scaleNear = 10;
    a.scaleFar = 20;
    a.minScale = 0.5f;
    auto& leaf = f.layer.addAnchored<CountingLeaf>(a, wb::Size{20, 20});
    f.frame();
    REQUIRE(f.layer.atEdge(leaf));
    CHECK(leaf.effectiveOpacity() == Approx(0.5f));
    const wb::Rect r = drawn(leaf);
    CHECK(r.w == Approx(15));
    CHECK(r.x + r.w == Approx(376));  // the scaled box is what is kept inside
    const wb::DrawList& dl = f.ctx.paintWindow(f.win);
    bool found = false;
    for (const wb::DrawCmd& c : dl.commands)
        if (c.texture == wb::detail::kWhiteTexture) {
            found = true;
            CHECK((dl.vertices[dl.indices[c.indexOffset]].color >> 24) == 128);
        }
    CHECK(found);
}

TEST_CASE("the edge inset setter ignores bad values") {
    Fixture f;
    auto& leaf = f.edgeLeaf({800, 150, 5});
    f.frame();
    f.layer.setEdgeInset(-1).setEdgeInset(std::numeric_limits<float>::quiet_NaN());
    CHECK(f.layer.edgeInset() == 24);
    f.layer.setEdgeInset(0);
    f.ctx.update(0);  // re-places from the cached projection
    CHECK(drawn(leaf).x + drawn(leaf).w == Approx(400));
}

TEST_CASE("hiding the anchored widget at the edge removes its arrow") {
    Fixture f;
    auto& leaf = f.edgeLeaf({800, 150, 5});
    f.frame();
    REQUIRE(f.layer.atEdge(leaf));
    REQUIRE(arrowTriangle(f.ctx.paintWindow(f.win)).size() == 3);
    leaf.setVisible(false, wb::Transition::Immediate);
    f.ctx.update(0);
    CHECK_FALSE(f.layer.atEdge(leaf));
    CHECK(std::isnan(f.layer.edgeAngle(leaf)));
    CHECK(arrowTriangle(f.ctx.paintWindow(f.win)).empty());
    f.frame();  // reproject() skips it while hidden
    CHECK_FALSE(f.layer.atEdge(leaf));
    CHECK(arrowTriangle(f.ctx.paintWindow(f.win)).empty());
    leaf.setVisible(true, wb::Transition::Immediate);
    f.frame();
    CHECK(f.layer.atEdge(leaf));
    CHECK(f.layer.edgeAngle(leaf) == Approx(0));
    CHECK(arrowTriangle(f.ctx.paintWindow(f.win)).size() == 3);
}

TEST_CASE("a NaN projection hides an edge anchor and its arrow") {
    Fixture f;
    auto& leaf = f.edgeLeaf({800, 150, 5});
    f.frame();
    REQUIRE(f.layer.atEdge(leaf));
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    f.layer.setProjector([](wb::Vec3) { return std::optional<wb::Projection>({{nan, 0.5f}, false, 5}); });
    f.frame();
    CHECK_FALSE(leaf.parent()->visible());
    CHECK_FALSE(f.layer.atEdge(leaf));
    CHECK(std::isnan(f.layer.edgeAngle(leaf)));
    CHECK(arrowTriangle(f.ctx.paintWindow(f.win)).empty());
}

namespace {

constexpr wb::Color kGhostRed{255, 0, 0, 255};

// A 20x20 red square whose style fades it out over 0.5 s when hidden (theme rule on its type).
struct Ghost : wb::Widget {
    wb::Size measure(wb::Size) override { return {20, 20}; }
    void paint(wb::Painter& p) override { p.fillRect(bounds(), kGhostRed); }
    std::string_view typeName() const override { return "Ghost"; }
};

std::shared_ptr<wb::Theme> ghostTheme() {
    auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
    auto out = std::make_shared<wb::Animation>();
    out->name = "out";
    out->tracks = {{.property = wb::AnimProperty::Opacity, .duration = 0.5f,
                    .keys = {wb::AnimationKey{.at = 0, .value = 1}, wb::AnimationKey{.at = 1, .value = 0}}}};
    t->rule({"Ghost"}, {.onDisappear = out});
    return t;
}

// The highest alpha painted in kGhostRed, -1 when none.
int redAlpha(wb::Context& ctx, wb::Window& win) {
    int best = -1;
    for (const wb::Vertex& v : ctx.paintWindow(win).vertices)
        if ((v.color & 0xFFFFFFu) == (kGhostRed.packABGR() & 0xFFFFFFu))
            best = std::max(best, static_cast<int>(v.color >> 24));
    return best;
}

}  // namespace

TEST_CASE("an animated hide of anchored content plays its exit, and an edge arrow goes at once") {
    for (const bool atEdge : {false, true}) {
        CAPTURE(atEdge);
        Fixture f;
        f.ctx.setTheme(ghostTheme());
        auto& g = f.layer.addAnchored<Ghost>(
            {.position = atEdge ? wb::Vec3{800, 150, 5} : wb::Vec3{100, 80, 5}, .offscreen = wb::Offscreen::Edge});
        f.frame();
        f.frame();
        REQUIRE(f.layer.atEdge(g) == atEdge);
        REQUIRE(redAlpha(f.ctx, f.win) == 255);
        g.setVisible(false);  // Animated: a 0.5 s fade-out ghost
        REQUIRE(g.exiting());
        CHECK_FALSE(f.layer.atEdge(g));
        CHECK_FALSE(f.layer.onScreen(g));
        CHECK(arrowTriangle(f.ctx.paintWindow(f.win)).empty());
        f.ctx.update(0);
        CHECK(redAlpha(f.ctx, f.win) == 255);
        f.frame();  // reproject() and layout keep the ghost
        CHECK(arrowTriangle(f.ctx.paintWindow(f.win)).empty());
        f.ctx.update(0.25f);
        CHECK(g.exiting());
        const int mid = redAlpha(f.ctx, f.win);
        CHECK(mid > 100);
        CHECK(mid < 160);
        f.layer.reproject();
        f.ctx.update(0.3f);
        CHECK_FALSE(g.exiting());
        CHECK(redAlpha(f.ctx, f.win) == -1);
        CHECK_FALSE(f.layer.atEdge(g));
        f.frame();
        CHECK_FALSE(g.parent()->visible());  // the slot hides once the exit has ended
        // Shown again: placed (and the arrow back) at once from the cached projection.
        g.setVisible(true, wb::Transition::Immediate);
        f.frame();
        CHECK(f.layer.atEdge(g) == atEdge);
        CHECK(f.layer.onScreen(g) == !atEdge);
        CHECK(arrowTriangle(f.ctx.paintWindow(f.win)).size() == (atEdge ? 3u : 0u));
    }
}
