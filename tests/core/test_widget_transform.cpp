#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/scroll_area.hpp"
#include "widgetbox/transform.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;
using wb::RenderTransform;

namespace {

// Fills its bounds with one colour (fillRect: no anti-aliasing fringe).
struct Swatch : wb::Widget {
    wb::Color color;
    explicit Swatch(wb::Color c) : color(c) {}
    void paint(wb::Painter& p) override { p.fillRect(bounds(), color); }
};

// Places w on a Canvas at r (anchors 0, offsets as the rect).
void place(wb::Widget& w, wb::Rect r) {
    auto& lp = w.layout();
    lp.offsets = {r.x, r.y, r.x + r.w, r.y + r.h};
}

std::uint32_t rgbOf(std::uint32_t abgr) { return abgr & 0xFFFFFFu; }
std::uint8_t alphaOf(std::uint32_t abgr) { return static_cast<std::uint8_t>(abgr >> 24); }

struct Extent {
    int count = 0;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
};

// The bounds of the vertices drawn with c's RGB (the anti-aliasing fringe keeps the RGB).
Extent extentOf(const wb::DrawList& dl, wb::Color c) {
    Extent e;
    for (const auto& v : dl.vertices) {
        if (rgbOf(v.color) != rgbOf(c.packABGR())) continue;
        ++e.count;
        e.x0 = std::min(e.x0, v.pos.x);
        e.y0 = std::min(e.y0, v.pos.y);
        e.x1 = std::max(e.x1, v.pos.x);
        e.y1 = std::max(e.y1, v.pos.y);
    }
    return e;
}

}  // namespace

TEST_CASE("transform and opacity repaint without relayout") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{600, 100}});
    auto& row = win.root().add<wb::Row>();
    std::vector<wb::test::CountingLeaf*> leaves;
    for (int i = 0; i < 20; ++i) leaves.push_back(&row.add<wb::test::CountingLeaf>());
    ctx.update(0);
    for (auto* l : leaves) {
        REQUIRE(l->measures >= 1);
        l->reset();
    }
    for (int i = 0; i < 60; ++i) {
        wb::test::clearRedraw(ctx);
        leaves[7]->setRenderTransform({.translate = {static_cast<float>(i + 1), 0}});
        CHECK(ctx.needsRedraw());
        wb::test::clearRedraw(ctx);
        leaves[7]->setOpacity(static_cast<float>(i % 10) / 10.f);
        CHECK(ctx.needsRedraw());
        ctx.update(1.0f / 60);
        ctx.paintWindow(win);
    }
    for (auto* l : leaves) {
        CHECK(l->measures == 0);
        CHECK(l->arranges == 0);
    }
}

TEST_CASE("renderTransform defaults to identity and non-finite components are ignored") {
    wb::Widget w;
    CHECK(w.renderTransform() == RenderTransform{});
    CHECK(w.opacity() == 1.f);
    w.setRenderTransform({.translate = {NAN, 1}});
    CHECK(w.renderTransform() == RenderTransform{});
    w.setRenderTransform({.scale = {1, INFINITY}});
    CHECK(w.renderTransform() == RenderTransform{});
    w.setRenderTransform({.rotate = NAN});
    CHECK(w.renderTransform() == RenderTransform{});
    w.setRenderTransform({.origin = {0, -INFINITY}});
    CHECK(w.renderTransform() == RenderTransform{});
    w.setRenderTransform({.translate = {3, 4}, .rotate = 10});
    CHECK(w.renderTransform() == RenderTransform{.translate = {3, 4}, .rotate = 10});
    w.setRenderTransform({.translate = {NAN, 1}});
    CHECK(w.renderTransform() == RenderTransform{.translate = {3, 4}, .rotate = 10});
    w.setOpacity(NAN);
    CHECK(w.opacity() == 1.f);
    w.setOpacity(-1);
    CHECK(w.opacity() == 0.f);
    w.setOpacity(3);
    CHECK(w.opacity() == 1.f);
    w.setOpacity(0.25f);
    w.setOpacity(NAN);
    CHECK(w.opacity() == 0.25f);
}

TEST_CASE("matrix pivots on the origin") {
    const wb::Affine2 s = RenderTransform{.scale = {2, 2}}.matrix({10, 10, 20, 20});
    CHECK(s.map({20, 20}) == wb::Vec2{20, 20});
    CHECK(s.map({10, 10}) == wb::Vec2{0, 0});
    const wb::Vec2 r = RenderTransform{.rotate = 90}.matrix({10, 10, 20, 20}).map({30, 20});
    CHECK(std::abs(r.x - 20.f) <= 1e-4f);
    CHECK(std::abs(r.y - 30.f) <= 1e-4f);
}

TEST_CASE("a transformed widget paints its subtree through the transform") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& outer = canvas.add<wb::Panel>();
    place(outer, {0, 0, 100, 50});
    auto& inner = outer.add<wb::Panel>();
    inner.layout().preferred = wb::Size{40, 20};
    ctx.update(0);
    REQUIRE(outer.style().background.a > 0);
    REQUIRE(inner.style().background.a > 0);
    const std::vector<wb::Vertex> before = ctx.paintWindow(win).vertices;
    REQUIRE_FALSE(before.empty());
    outer.setRenderTransform({.translate = {30, 0}});
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.vertices.size() == before.size());
    for (std::size_t i = 0; i < before.size(); ++i) {
        CAPTURE(i);
        CHECK(dl.vertices[i].pos.x == before[i].pos.x + 30);
        CHECK(dl.vertices[i].pos.y == before[i].pos.y);
        CHECK(dl.vertices[i].color == before[i].color);
    }
}

TEST_CASE("opacity propagates to descendants") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& parent = canvas.add<wb::Canvas>();
    place(parent, {0, 0, 100, 100});
    const wb::Color c{10, 200, 30, 255};
    auto& child = parent.add<Swatch>(c);
    place(child, {10, 10, 50, 50});
    parent.setOpacity(0.5f);
    child.setOpacity(0.5f);
    ctx.update(0);
    CHECK(child.effectiveOpacity() == 0.25f);
    const wb::DrawList& dl = ctx.paintWindow(win);
    int n = 0;
    for (const auto& v : dl.vertices) {
        if (rgbOf(v.color) != rgbOf(c.packABGR())) continue;
        ++n;
        CHECK(alphaOf(v.color) == 64);
    }
    CHECK(n > 0);
}

TEST_CASE("an effective opacity of 0 culls painting") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{200, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& outer = canvas.add<wb::Panel>();
    place(outer, {0, 0, 100, 50});
    outer.add<wb::Panel>().layout().preferred = wb::Size{40, 20};
    ctx.update(0);
    REQUIRE_FALSE(ctx.paintWindow(win).vertices.empty());
    outer.setOpacity(0);
    ctx.update(0);
    CHECK(ctx.paintWindow(win).vertices.empty());
    CHECK(ctx.paintWindow(win).commands.empty());
}

TEST_CASE("the focus ring follows the transform") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& b = canvas.add<wb::Button>("x");
    place(b, {100, 120, 80, 30});
    ctx.update(0);
    ctx.queueEvent(win.id(), wb::KeyEvent{wb::Key::Tab, true, false, {}});
    ctx.update(1.0);
    REQUIRE(b.hasFocus());
    REQUIRE(win.focusVisible());
    const wb::Color ring = ctx.theme().tokens().palette.focusRing;
    const Extent flat = extentOf(ctx.paintWindow(win), ring);
    REQUIRE(flat.count > 0);
    b.setRenderTransform({.rotate = 90});
    ctx.update(0);
    const Extent rot = extentOf(ctx.paintWindow(win), ring);
    REQUIRE(rot.count > 0);
    const wb::Vec2 c = b.bounds().center();
    // Rotating a box 90 degrees about c swaps its half-extents.
    const float hw = (flat.x1 - flat.x0) / 2, hh = (flat.y1 - flat.y0) / 2;
    CHECK(std::abs(rot.x0 - (c.x - hh)) <= 1.f);
    CHECK(std::abs(rot.x1 - (c.x + hh)) <= 1.f);
    CHECK(std::abs(rot.y0 - (c.y - hw)) <= 1.f);
    CHECK(std::abs(rot.y1 - (c.y + hw)) <= 1.f);
}

TEST_CASE("culling uses the transformed ink bounds") {
    SUBCASE("a widget laid out outside the window is painted when moved in") {
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{300, 200}});
        auto& canvas = win.root().add<wb::Canvas>();
        auto& p = canvas.add<wb::Panel>();
        place(p, {-200, 0, 100, 50});
        ctx.update(0);
        REQUIRE(p.bounds().x == -200);
        CHECK(ctx.paintWindow(win).vertices.empty());
        p.setRenderTransform({.translate = {250, 0}});
        ctx.update(0);
        const wb::DrawList& dl = ctx.paintWindow(win);
        CHECK_FALSE(dl.vertices.empty());
        for (const auto& v : dl.vertices) CHECK(v.pos.x >= 49.f);
    }
    SUBCASE("a widget inside the window is culled when moved out") {
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{300, 200}});
        auto& canvas = win.root().add<wb::Canvas>();
        auto& p = canvas.add<wb::Panel>();
        place(p, {10, 10, 100, 50});
        ctx.update(0);
        CHECK_FALSE(ctx.paintWindow(win).vertices.empty());
        p.setRenderTransform({.translate = {-1000, 0}});
        ctx.update(0);
        CHECK(ctx.paintWindow(win).vertices.empty());
    }
}

TEST_CASE("a clipping widget under scale clips to its scaled rect") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 400}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& sa = canvas.add<wb::ScrollArea>();
    place(sa, {20, 10, 100, 80});
    const wb::Color c{1, 2, 250, 255};
    auto& content = sa.add<Swatch>(c);
    content.layout().preferred = wb::Size{100, 300};
    sa.setRenderTransform({.scale = {2, 2}, .origin = {0, 0}});
    ctx.update(0);
    const wb::Rect clip = wb::TestAccess::childClipRect(sa);
    REQUIRE(clip.w > 0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    int seen = 0;
    for (const auto& cmd : dl.commands) {
        if (cmd.indexCount == 0) continue;
        if (rgbOf(dl.vertices[dl.indices[cmd.indexOffset]].color) != rgbOf(c.packABGR())) continue;
        ++seen;
        // Scaled 2 about the area's top-left (bounds().x, bounds().y), at base scale 1.
        const wb::Rect b = sa.bounds();
        CHECK(cmd.clip.x == Approx(b.x + 2 * (clip.x - b.x)));
        CHECK(cmd.clip.y == Approx(b.y + 2 * (clip.y - b.y)));
        CHECK(cmd.clip.w == Approx(2 * clip.w));
        CHECK(cmd.clip.h == Approx(2 * clip.h));
    }
    CHECK(seen > 0);
}

TEST_CASE("mapping composes ancestors") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& parent = win.root().add<wb::Canvas>();
    auto& child = parent.add<Swatch>(wb::Color{1, 1, 1, 255});
    place(child, {0, 0, 20, 20});
    ctx.update(0);
    REQUIRE(child.bounds() == wb::Rect{0, 0, 20, 20});
    CHECK(child.windowTransform() == wb::Affine2{});
    parent.setRenderTransform({.translate = {10, 0}});
    child.setRenderTransform({.scale = {2, 2}, .origin = {0, 0}});
    CHECK(child.mapToWindow({5, 5}) == wb::Vec2{20, 10});
    const std::optional<wb::Vec2> back = child.mapFromWindow({20, 10});
    REQUIRE(back.has_value());
    CHECK(*back == wb::Vec2{5, 5});
    CHECK(child.mapRectToWindow(child.bounds()) == wb::Rect{10, 0, 40, 40});
    CHECK(parent.mapToWindow({5, 5}) == wb::Vec2{15, 5});
    child.setRenderTransform({.scale = {0, 1}});
    CHECK_FALSE(child.mapFromWindow({20, 10}).has_value());
    CHECK(parent.mapFromWindow({20, 10}).has_value());
}

TEST_CASE("untouched widgets allocate no visual block") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& row = win.root().add<wb::Row>();
    auto& b = row.add<wb::Button>("x");
    auto& p = row.add<wb::Panel>();
    ctx.update(0);
    ctx.paintWindow(win);
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Move, {}, b.bounds().center()});
    ctx.update(0);
    REQUIRE((b.state() & wb::WidgetState::Hovered) != 0);  // the move was hit-tested
    ctx.paintWindow(win);
    // The readers and identity setters allocate nothing either.
    (void)b.windowTransform();
    (void)b.mapFromWindow({1, 1});
    (void)b.effectiveOpacity();
    b.setOpacity(1);
    b.setRenderTransform({});
    CHECK_FALSE(wb::TestAccess::hasVisual(b));
    CHECK_FALSE(wb::TestAccess::hasVisual(p));
    CHECK_FALSE(wb::TestAccess::hasVisual(row));
    CHECK_FALSE(wb::TestAccess::hasVisual(win.root()));
    b.setOpacity(0.5f);
    CHECK(wb::TestAccess::hasVisual(b));
    CHECK_FALSE(wb::TestAccess::hasVisual(p));
}

namespace {

// Records the Painter's raster scale each time it paints.
struct ScaleProbe : wb::Widget {
    float seen = 0;
    void paint(wb::Painter& p) override {
        seen = p.scale();
        p.fillRect(bounds(), wb::Color{9, 9, 9, 255});
    }
};

}  // namespace

TEST_CASE("a transformed child inside a ScrollArea is clipped, culled and hit through both") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& sa = canvas.add<wb::ScrollArea>();
    place(sa, {20, 20, 200, 100});
    auto& col = sa.add<wb::Column>();
    const wb::Color c{3, 250, 4, 255};
    auto& sw = col.add<Swatch>(c);
    sw.layout().preferred = wb::Size{100, 40};
    sw.layout().crossAlign = wb::Align::Start;
    auto& filler = col.add<wb::Widget>();
    filler.layout().preferred = wb::Size{100, 400};
    ctx.update(0);
    sa.setScrollOffset({0, 10});
    ctx.update(0);
    const wb::Rect clip = wb::TestAccess::childClipRect(sa);
    REQUIRE(clip.w > 0);
    REQUIRE(sw.bounds().y == Approx(sa.bounds().y - 10));  // scrolled: partly above the viewport
    // Translated 50 right: drawn inside the viewport, clipped to it.
    sw.setRenderTransform({.translate = {50, 0}});
    ctx.update(0);
    {
        const wb::DrawList& dl = ctx.paintWindow(win);
        int seen = 0;
        for (const auto& cmd : dl.commands) {
            if (cmd.indexCount == 0) continue;
            if (rgbOf(dl.vertices[dl.indices[cmd.indexOffset]].color) != rgbOf(c.packABGR())) continue;
            ++seen;
            CHECK(cmd.clip.x == Approx(clip.x));
            CHECK(cmd.clip.y == Approx(clip.y));
            CHECK(cmd.clip.w == Approx(clip.w));
            CHECK(cmd.clip.h == Approx(clip.h));
        }
        CHECK(seen > 0);
        CHECK(extentOf(dl, c).x0 == Approx(sw.bounds().x + 50));
    }
    // Hit where drawn and visible; not in the part scrolled above the viewport; not at the
    // layout place the translation left.
    const wb::Vec2 inside = sw.mapToWindow({sw.bounds().x + 40, sw.bounds().y + 20});
    CHECK(sw.visibleAt(inside));
    const wb::Vec2 above = sw.mapToWindow({sw.bounds().x + 40, sw.bounds().y + 5});
    CHECK_FALSE(sw.visibleAt(above));
    CHECK_FALSE(sw.visibleAt({sw.bounds().x + 20, sw.bounds().y + 20}));
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Move, {}, inside});
    ctx.update(0);
    CHECK((sw.state() & wb::WidgetState::Hovered) != 0);
    // The visible part in its own frame: the viewport mapped back by the translation.
    const wb::Rect vb = sw.visibleBounds();
    CHECK(vb.y == Approx(clip.y));
    CHECK(vb.x == Approx(sw.bounds().x));
    CHECK(vb.x + vb.w == Approx(std::min(sw.bounds().x + sw.bounds().w, clip.x + clip.w - 50)));
    // Translated below the viewport: culled, and nothing there is hit.
    sw.setRenderTransform({.translate = {0, 500}});
    ctx.update(0);
    CHECK(extentOf(ctx.paintWindow(win), c).count == 0);
    CHECK(sw.visibleBounds().empty());
    CHECK_FALSE(sw.visibleAt(sw.mapToWindow(sw.bounds().center())));
}

TEST_CASE("nested scales compose into the raster scale") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& outer = canvas.add<wb::Canvas>();
    place(outer, {0, 0, 100, 100});
    auto& inner = outer.add<wb::Canvas>();
    place(inner, {0, 0, 50, 50});
    auto& probe = inner.add<ScaleProbe>();
    place(probe, {0, 0, 10, 10});
    ctx.update(0);
    ctx.paintWindow(win);
    CHECK(probe.seen == 1);
    outer.setRenderTransform({.scale = {2, 2}, .origin = {0, 0}});
    inner.setRenderTransform({.scale = {2, 2}, .origin = {0, 0}});
    ctx.update(0);
    ctx.paintWindow(win);
    CHECK(probe.seen == 4);  // shaped and rasterised at the drawn size
    CHECK(probe.mapRectToWindow(probe.bounds()) == wb::Rect{0, 0, 40, 40});
}

TEST_CASE("painting, mapping and hit-testing share one singularity rule") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& outer = canvas.add<wb::Canvas>();
    place(outer, {0, 0, 200, 200});
    const wb::Color c{200, 3, 7, 255};
    auto& sw = outer.add<Swatch>(c);
    place(sw, {0, 0, 200, 200});
    SUBCASE("two tiny scales, each invertible, draw and hit though their product is below 1e-12") {
        outer.setRenderTransform({.scale = {5e-4f, 5e-4f}, .origin = {0, 0}});
        sw.setRenderTransform({.scale = {5e-4f, 5e-4f}, .origin = {0, 0}});
        ctx.update(0);
        REQUIRE_FALSE(sw.windowTransform().inverted().has_value());  // the product is singular
        CHECK(sw.mapFromWindow({0, 0}).has_value());
        CHECK(sw.visibleAt(sw.mapToWindow({1, 1})));
        CHECK(extentOf(ctx.paintWindow(win), c).count > 0);
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Move, {}, sw.mapToWindow({1, 1})});
        ctx.update(0);
        CHECK((sw.state() & wb::WidgetState::Hovered) != 0);
    }
    SUBCASE("one singular level hides the subtree from all three") {
        outer.setRenderTransform({.scale = {0, 1}, .origin = {0, 0}});
        ctx.update(0);
        CHECK_FALSE(sw.mapFromWindow({0, 0}).has_value());
        CHECK_FALSE(sw.visibleAt({0, 10}));
        CHECK(sw.visibleBounds().empty());
        CHECK(extentOf(ctx.paintWindow(win), c).count == 0);
        ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Move, {}, {0, 10}});
        ctx.update(0);
        CHECK((sw.state() & wb::WidgetState::Hovered) == 0);
    }
}

TEST_CASE("opacity set and restored to 1 paints exactly as an untouched widget") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& row = win.root().add<wb::Row>();
    auto& b = row.add<wb::Button>("same");
    row.add<wb::Panel>().layout().preferred = wb::Size{40, 20};
    ctx.update(0);
    const wb::DrawList before = ctx.paintWindow(win);
    REQUIRE_FALSE(before.vertices.empty());
    b.setOpacity(0.5f);
    ctx.update(0);
    ctx.paintWindow(win);
    b.setOpacity(1);
    ctx.update(0);
    REQUIRE(wb::TestAccess::hasVisual(b));  // the block stays, at identity and opacity 1
    const wb::DrawList& after = ctx.paintWindow(win);
    REQUIRE(after.vertices.size() == before.vertices.size());
    for (std::size_t i = 0; i < before.vertices.size(); ++i) {
        CAPTURE(i);
        CHECK(after.vertices[i].pos == before.vertices[i].pos);
        CHECK(after.vertices[i].uv == before.vertices[i].uv);
        CHECK(after.vertices[i].color == before.vertices[i].color);
    }
    CHECK(after.indices == before.indices);
    REQUIRE(after.commands.size() == before.commands.size());
    for (std::size_t i = 0; i < before.commands.size(); ++i) {
        CAPTURE(i);
        CHECK(after.commands[i].clip == before.commands[i].clip);
        CHECK(after.commands[i].indexOffset == before.commands[i].indexOffset);
        CHECK(after.commands[i].indexCount == before.commands[i].indexCount);
        CHECK(after.commands[i].effect == before.commands[i].effect);
    }
}
