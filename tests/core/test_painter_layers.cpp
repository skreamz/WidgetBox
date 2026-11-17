#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <variant>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/detail/effect_plan.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/painter.hpp"
#include "widgetbox/widget.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;

namespace {

// Places w on a Canvas at r (anchors 0, offsets as the rect).
void place(wb::Widget& w, wb::Rect r) {
    auto& lp = w.layout();
    lp.offsets = {r.x, r.y, r.x + r.w, r.y + r.h};
}

// Fills its bounds with a rounded rect (anti-aliased, so its vertices reach half a pixel out) or,
// with aa off, a plain rect; records the pointer presses it receives; places its children by
// their offsets, as a Canvas does.
struct Box : wb::Canvas {
    wb::Color color{200, 120, 40, 255};
    bool aa = true;
    int presses = 0;
    Box() { setHitTestVisible(true); }
    void paintContent(wb::Painter& p) override {
        if (aa) p.fillRoundedRect(bounds(), 4, color);
        else p.fillRect(bounds(), color);
    }
    bool handleEvent(const wb::Event& e) override {
        const auto* pe = std::get_if<wb::PointerEvent>(&e);
        if (pe && pe->action == wb::PointerAction::Down) ++presses;
        return pe != nullptr;
    }
};

// A Box that clips its children to its bounds.
struct ClipBox : Box {
    bool clipsChildren() const override { return true; }
};

bool sameVertex(const wb::Vertex& a, const wb::Vertex& b) {
    return a.pos == b.pos && a.uv == b.uv && a.color == b.color;
}

bool sameCmd(const wb::DrawCmd& a, const wb::DrawCmd& b) {
    return a.texture == b.texture && a.effect == b.effect && a.clip == b.clip &&
           a.indexOffset == b.indexOffset && a.indexCount == b.indexCount &&
           a.shadowParams == b.shadowParams && a.shadowRect == b.shadowRect && a.layer == b.layer &&
           a.ref == b.ref && a.filter == b.filter;
}

bool isComposite(const wb::DrawCmd& c) { return c.effect == wb::Effect::Layer || c.effect == wb::Effect::Backdrop; }

// The vertices drawn by the content (non-composite) commands, in draw order.
std::vector<wb::Vertex> contentVertices(const wb::DrawList& dl) {
    std::vector<wb::Vertex> out;
    for (const wb::DrawCmd& c : dl.commands) {
        if (isComposite(c)) continue;
        for (std::uint32_t i = 0; i < c.indexCount; ++i) out.push_back(dl.vertices[dl.indices[c.indexOffset + i]]);
    }
    return out;
}

// The device bounds {x0, y0, x1, y1} of the vertices drawn by commands of layer `layer`.
struct Bounds {
    float x0 = std::numeric_limits<float>::max(), y0 = std::numeric_limits<float>::max();
    float x1 = std::numeric_limits<float>::lowest(), y1 = std::numeric_limits<float>::lowest();
};
Bounds layerContentBounds(const wb::DrawList& dl, std::uint16_t layer) {
    Bounds b;
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.layer != layer) continue;
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const wb::Vec2 p = dl.vertices[dl.indices[c.indexOffset + i]].pos;
            b.x0 = std::min(b.x0, p.x);
            b.y0 = std::min(b.y0, p.y);
            b.x1 = std::max(b.x1, p.x);
            b.y1 = std::max(b.y1, p.y);
        }
    }
    return b;
}

int countEffect(const wb::DrawList& dl, wb::Effect e) {
    return static_cast<int>(std::ranges::count_if(dl.commands, [e](const wb::DrawCmd& c) { return c.effect == e; }));
}

const wb::DrawCmd* firstOf(const wb::DrawList& dl, wb::Effect e) {
    for (const wb::DrawCmd& c : dl.commands)
        if (c.effect == e) return &c;
    return nullptr;
}

wb::Effects glow(float radius = 8) { return wb::Effects{.spread = wb::SpreadEffect{.radius = radius}}; }

}  // namespace

TEST_CASE("a list without effects is byte-identical to before") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}, .dpiScale = 1.5f});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& a = canvas.add<Box>();
    place(a, {10, 10, 80, 30});
    auto& b = canvas.add<wb::Label>("Hello");
    place(b, {20, 60, 100, 20});
    ctx.update(0);
    const wb::DrawList plain = ctx.paintWindow(win);
    REQUIRE_FALSE(plain.commands.empty());
    CHECK(plain.layers.empty());
    for (const wb::DrawCmd& c : plain.commands) {
        CHECK(c.layer == 0);
        CHECK(c.ref == 0);
        CHECK_FALSE(isComposite(c));
    }
    // An empty effect override is no effect at all.
    a.setEffects(wb::Effects{});
    b.setEffects(wb::Effects{});
    ctx.update(0);
    const wb::DrawList& again = ctx.paintWindow(win);
    CHECK(again.layers.empty());
    REQUIRE(plain.vertices.size() == again.vertices.size());
    REQUIRE(plain.commands.size() == again.commands.size());
    CHECK(plain.indices == again.indices);
    for (std::size_t i = 0; i < plain.vertices.size(); ++i) CHECK(sameVertex(plain.vertices[i], again.vertices[i]));
    for (std::size_t i = 0; i < plain.commands.size(); ++i) CHECK(sameCmd(plain.commands[i], again.commands[i]));
}

TEST_CASE("a layer's content is contiguous and its composite follows in the parent") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& before = canvas.add<Box>();
    place(before, {0, 0, 20, 20});
    auto& x = canvas.add<Box>();
    place(x, {40, 40, 100, 40});
    auto& child = x.add<wb::Label>("Hi");
    place(child, {0, 0, 50, 20});
    auto& after = canvas.add<Box>();
    place(after, {200, 0, 20, 20});
    x.setEffects(glow());
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.layers.size() == 1);
    CHECK(dl.layers[0].key == x.serial());
    CHECK(dl.layers[0].parent == 0);
    CHECK(dl.layers[0].fx.spread == static_cast<std::uint8_t>(wb::SpreadKind::Glow));
    CHECK(dl.layers[0].fx.color == 0xff);
    CHECK(dl.layers[0].fx.deform == 0xff);
    // before (layer 0), then x's content (layer 1, contiguous), its composite (layer 0), after.
    std::size_t first = dl.commands.size(), last = 0, composite = dl.commands.size();
    for (std::size_t i = 0; i < dl.commands.size(); ++i) {
        const wb::DrawCmd& c = dl.commands[i];
        if (c.layer == 1) {
            first = std::min(first, i);
            last = i;
            CHECK_FALSE(isComposite(c));
        }
        if (c.effect == wb::Effect::Layer) {
            composite = i;
            CHECK(c.layer == 0);
            CHECK(c.ref == 1);
        }
    }
    REQUIRE(first < dl.commands.size());
    CHECK(first > 0);                   // before's command comes first
    CHECK(dl.commands[0].layer == 0);
    CHECK(last - first + 1 >= 2);       // the box and the label's glyphs
    for (std::size_t i = first; i <= last; ++i) CHECK(dl.commands[i].layer == 1);
    CHECK(composite == last + 1);
    REQUIRE(composite + 1 < dl.commands.size());
    CHECK(dl.commands[composite + 1].layer == 0);  // after
    CHECK(countEffect(dl, wb::Effect::Layer) == 1);
}

TEST_CASE("skipping Layer and Backdrop commands reproduces the plain list") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}, .dpiScale = 2});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& x = canvas.add<Box>();
    place(x, {12.5f, 7, 100, 40});
    auto& label = x.add<wb::Label>("Layered");
    place(label, {4, 4, 80, 20});
    auto& y = canvas.add<Box>();
    place(y, {130, 20, 50, 50});
    ctx.update(0);
    const std::vector<wb::Vertex> plain = contentVertices(ctx.paintWindow(win));
    x.setEffects(wb::Effects{.isolate = true});
    y.setEffects(wb::Effects{.backdrop = wb::BackdropBlur{}, .isolate = true});
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    CHECK(countEffect(dl, wb::Effect::Layer) == 2);
    CHECK(countEffect(dl, wb::Effect::Backdrop) == 1);
    const std::vector<wb::Vertex> layered = contentVertices(dl);
    REQUIRE(plain.size() == layered.size());
    for (std::size_t i = 0; i < plain.size(); ++i) CHECK(sameVertex(plain[i], layered[i]));
}

TEST_CASE("the layer rect is the content's pixel bounds padded by the spread") {
    for (const float scale : {1.f, 1.5f, 2.f, 3.f}) {
        CAPTURE(scale);
        wb::Context ctx;
        auto& win = ctx.createWindow({.size{300, 200}, .dpiScale = scale});
        auto& canvas = win.root().add<wb::Canvas>();
        auto& x = canvas.add<Box>();
        place(x, {10.5f, 7.25f, 100, 40});
        x.setEffects(glow(8));
        ctx.update(0);
        const wb::DrawList& dl = ctx.paintWindow(win);
        REQUIRE(dl.layers.size() == 1);
        const Bounds b = layerContentBounds(dl, 1);
        // Glow's reach is radius * 3 + |offset| = 24 logical pixels.
        const int pad = static_cast<int>(std::ceil(24 * scale));
        const int x0 = static_cast<int>(std::floor(b.x0)), y0 = static_cast<int>(std::floor(b.y0));
        const int x1 = static_cast<int>(std::ceil(b.x1)), y1 = static_cast<int>(std::ceil(b.y1));
        const wb::IRect r = dl.layers[0].rect;
        CHECK(r.x == x0 - pad);
        CHECK(r.y == y0 - pad);
        CHECK(r.w == x1 - x0 + 2 * pad);
        CHECK(r.h == y1 - y0 + 2 * pad);
        CHECK(dl.layers[0].fx.scale == scale);
        CHECK(dl.layers[0].fx.spreadFx.radius == Approx(8 * scale));
        // The composite is a quad over the rect with uv 0..1.
        const wb::DrawCmd* comp = firstOf(dl, wb::Effect::Layer);
        REQUIRE(comp != nullptr);
        REQUIRE(comp->indexCount == 6);
        const wb::Vertex& tl = dl.vertices[dl.indices[comp->indexOffset]];
        CHECK(tl.pos == wb::Vec2{static_cast<float>(r.x), static_cast<float>(r.y)});
        CHECK(tl.uv == wb::Vec2{0, 0});
    }
}

TEST_CASE("a wobbling widget hit-tests on its undeformed rect") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& x = canvas.add<Box>();
    place(x, {50, 50, 100, 40});
    x.setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Wobble, .amplitude = 10}});
    ctx.update(0.3);
    const wb::DrawList& dl = ctx.paintWindow(win);
    const wb::DrawCmd* comp = firstOf(dl, wb::Effect::Layer);
    REQUIRE(comp != nullptr);
    // The mesh's top-left corner has moved away from the rect's corner...
    const wb::Vec2 corner = dl.vertices[dl.indices[comp->indexOffset]].pos;
    const wb::Vec2 undeformed{static_cast<float>(dl.layers[0].rect.x), static_cast<float>(dl.layers[0].rect.y)};
    CHECK((corner.x != undeformed.x || corner.y != undeformed.y));
    // ...but a press just inside the rect's corner still hits the widget,
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {51, 51}});
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {51, 51}});
    ctx.update(0);
    CHECK(x.presses == 1);
    // and a press just outside it, where the mesh may bulge, does not.
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Down, {}, {48, 70}});
    ctx.queueEvent(win.id(), wb::PointerEvent{wb::PointerAction::Up, {}, {48, 70}});
    ctx.update(0);
    CHECK(x.presses == 1);
}

TEST_CASE("a pure move keeps the content hash and a changed label changes it") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& x = canvas.add<wb::Label>("Hello");
    place(x, {20, 20, 100, 30});
    x.setEffects(glow());
    ctx.update(0);
    const wb::DrawList& a = ctx.paintWindow(win);
    REQUIRE(a.layers.size() == 1);
    const std::uint64_t h0 = a.layers[0].contentHash;
    const wb::IRect r0 = a.layers[0].rect;
    CHECK(h0 != 0);

    place(x, {57, 83, 100, 30});
    ctx.update(0);
    const wb::DrawList& b = ctx.paintWindow(win);
    REQUIRE(b.layers.size() == 1);
    CHECK(b.layers[0].rect.x == r0.x + 37);
    CHECK(b.layers[0].rect.y == r0.y + 63);
    CHECK(b.layers[0].contentHash == h0);

    x.setText("Goodbye");  // the test font draws every glyph alike: change the length
    ctx.update(0);
    const wb::DrawList& c = ctx.paintWindow(win);
    REQUIRE(c.layers.size() == 1);
    CHECK(c.layers[0].contentHash != h0);
}

TEST_CASE("a layer's content hash covers the texture filter") {
    // A cached layer must re-render when its image switches between Linear and Nearest.
    const auto hashWith = [](wb::TextureFilter filter) {
        wb::DrawList dl;
        wb::Painter p(dl, 1, {0, 0, 200, 200});
        p.beginLayer(wb::Effects{.isolate = true}, {20, 20, 40, 40}, 1);
        p.image(static_cast<wb::TextureId>(5), {20, 20, 40, 40}, {0, 0, 1, 1}, {255, 255, 255, 255}, filter);
        p.endLayer();
        REQUIRE(dl.layers.size() == 1);
        return dl.layers[0].contentHash;
    };
    CHECK(hashWith(wb::TextureFilter::Linear) != hashWith(wb::TextureFilter::Nearest));
    CHECK(hashWith(wb::TextureFilter::Nearest) == hashWith(wb::TextureFilter::Nearest));
}

TEST_CASE("a wholly clipped layer emits nothing") {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 100, 100});
    p.fillRect({0, 0, 10, 10}, {255, 0, 0, 255});
    const std::size_t cmds = dl.commands.size(), verts = dl.vertices.size(), idx = dl.indices.size();
    p.pushClip({200, 200, 10, 10});  // outside the viewport: an empty clip
    p.beginLayer(glow(), {0, 0, 50, 50}, 7);
    p.fillRect({0, 0, 50, 50}, {0, 255, 0, 255});
    p.endLayer();
    p.popClip();
    CHECK(dl.layers.empty());
    CHECK(dl.commands.size() == cmds);
    CHECK(dl.vertices.size() == verts);
    CHECK(dl.indices.size() == idx);
}

TEST_CASE("a zero-size widget with an effect emits nothing") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& x = canvas.add<Box>();
    place(x, {50, 50, 0, 0});
    x.setEffects(glow());
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    CHECK(dl.layers.empty());
    CHECK(countEffect(dl, wb::Effect::Layer) == 0);
    for (const wb::DrawCmd& c : dl.commands) CHECK(c.layer == 0);
}

TEST_CASE("a layer inside a clipped parent keeps the parent clip on its composite") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& parent = canvas.add<ClipBox>();
    place(parent, {20, 20, 100, 60});
    auto& x = parent.add<Box>();
    x.aa = false;
    place(x, {60, 30, 100, 40});  // overflows the parent's right and bottom edges
    x.setEffects(glow());
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    const wb::DrawCmd* comp = firstOf(dl, wb::Effect::Layer);
    REQUIRE(comp != nullptr);
    CHECK(comp->clip == wb::Rect{20, 20, 100, 60});
    // The content is clipped exactly as without the layer.
    for (const wb::DrawCmd& c : dl.commands)
        if (c.layer == 1) CHECK(c.clip == wb::Rect{20, 20, 100, 60});
    // The rect is the clipped content, padded by the spread.
    REQUIRE(dl.layers.size() == 1);
    const wb::IRect r = dl.layers[0].rect;
    CHECK(r.x == 80 - 24);
    CHECK(r.y == 50 - 24);
    CHECK(r.x + r.w == 120 + 24);
    CHECK(r.y + r.h == 80 + 24);
}

TEST_CASE("nested layers record deepest first") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& outer = canvas.add<Box>();
    place(outer, {20, 20, 200, 120});
    auto& inner = outer.add<Box>();
    place(inner, {20, 20, 60, 40});
    outer.setEffects(glow(4));
    inner.setEffects(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Tint}});
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.layers.size() == 2);
    // The inner layer is recorded first; its parent is the outer layer (index 1, so ref 2).
    CHECK(dl.layers[0].key == inner.serial());
    CHECK(dl.layers[1].key == outer.serial());
    CHECK(dl.layers[0].parent == 2);
    CHECK(dl.layers[1].parent == 0);
    CHECK(dl.layers[0].depth == 1);
    CHECK(dl.layers[1].depth == 0);
    // The inner composite is content of the outer layer; the outer composite is the window's.
    int composites = 0;
    for (std::size_t i = 0; i < dl.commands.size(); ++i) {
        const wb::DrawCmd& c = dl.commands[i];
        if (c.effect != wb::Effect::Layer) continue;
        ++composites;
        if (c.ref == 1) CHECK(c.layer == 2);
        if (c.ref == 2) CHECK(c.layer == 0);
    }
    CHECK(composites == 2);
    // Nested ranges: inner content, inner composite, outer's remaining content, outer composite.
    std::size_t lastInner = 0, innerComposite = 0, outerComposite = 0;
    for (std::size_t i = 0; i < dl.commands.size(); ++i) {
        const wb::DrawCmd& c = dl.commands[i];
        if (c.layer == 1) lastInner = i;
        if (c.effect == wb::Effect::Layer && c.ref == 1) innerComposite = i;
        if (c.effect == wb::Effect::Layer && c.ref == 2) outerComposite = i;
    }
    CHECK(innerComposite == lastInner + 1);
    CHECK(outerComposite == dl.commands.size() - 1);
}

TEST_CASE("the widget's opacity goes to the composite, not the content") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& x = canvas.add<Box>();
    place(x, {20, 20, 100, 40});
    x.setEffects(wb::Effects{.isolate = true});
    x.setOpacity(0.5f);
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.layers.size() == 1);
    CHECK(dl.layers[0].fx.opacity == 0.5f);
    bool sawContent = false;
    for (const wb::DrawCmd& c : dl.commands) {
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const std::uint32_t alpha = dl.vertices[dl.indices[c.indexOffset + i]].color >> 24;
            if (c.layer == 1) {
                sawContent = true;
                CHECK((alpha == 255 || alpha == 0));  // the solid colour, or a fringe
            }
            if (c.effect == wb::Effect::Layer) CHECK(alpha == 128);  // white times 0.5
        }
    }
    CHECK(sawContent);
}

TEST_CASE("a wobble composite is a gridX x gridY mesh displaced by deformOffset") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}, .dpiScale = 1.5f});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& x = canvas.add<Box>();
    place(x, {40, 40, 100, 40});
    const wb::DeformEffect d{.kind = wb::DeformKind::Wobble, .amplitude = 6, .gridX = 8, .gridY = 4};
    x.setEffects(wb::Effects{.deform = d});
    ctx.update(0.37);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.layers.size() == 1);
    CHECK(dl.layers[0].fx.deform == static_cast<std::uint8_t>(wb::DeformKind::Wobble));
    CHECK(dl.layers[0].fx.time == Approx(static_cast<float>(ctx.time())));
    const wb::DrawCmd* comp = firstOf(dl, wb::Effect::Layer);
    REQUIRE(comp != nullptr);
    CHECK(comp->indexCount == 8u * 4u * 6u);
    std::uint32_t lo = std::numeric_limits<std::uint32_t>::max(), hi = 0;
    for (std::uint32_t i = 0; i < comp->indexCount; ++i) {
        lo = std::min(lo, dl.indices[comp->indexOffset + i]);
        hi = std::max(hi, dl.indices[comp->indexOffset + i]);
    }
    CHECK(hi - lo + 1 == 9u * 5u);
    const wb::IRect r = dl.layers[0].rect;
    const wb::Size size{static_cast<float>(r.w), static_cast<float>(r.h)};
    // The deform is laid out over the frame: the widget's device bounds (60, 60, 150 x 60).
    const wb::Rect f = dl.layers[0].fx.frame;
    CHECK(f == wb::Rect{60, 60, 150, 60});
    // Row-major from the top-left: vertex (i, j) is lo + j * (gridX + 1) + i.
    auto check = [&](int i, int j) {
        CAPTURE(i);
        CAPTURE(j);
        const wb::Vec2 uv{static_cast<float>(i) / 8, static_cast<float>(j) / 4};
        const wb::Vec2 at{static_cast<float>(r.x) + uv.x * size.w, static_cast<float>(r.y) + uv.y * size.h};
        const wb::Vec2 over{(at.x - f.x) / f.w, (at.y - f.y) / f.h};
        const wb::Vec2 off =
            wb::detail::deformOffset(d, over, {f.w, f.h}, static_cast<float>(ctx.time()), 1.5f);
        const wb::Vertex& v = dl.vertices[lo + static_cast<std::uint32_t>(j * 9 + i)];
        CHECK(v.uv.x == Approx(uv.x));
        CHECK(v.uv.y == Approx(uv.y));
        CHECK(v.pos.x == Approx(at.x + off.x));
        CHECK(v.pos.y == Approx(at.y + off.y));
    };
    check(0, 0);
    check(5, 3);
}

TEST_CASE("a 10000-cell grid paints at most 64 x 64 cells") {
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 300, 300});
    wb::Effects fx{.deform = wb::DeformEffect{.gridX = 100, .gridY = 100}};
    p.beginLayer(fx, {10, 10, 100, 100}, 3);
    p.fillRect({10, 10, 100, 100}, {255, 255, 255, 255});
    p.endLayer();
    const wb::DrawCmd* comp = firstOf(dl, wb::Effect::Layer);
    REQUIRE(comp != nullptr);
    CHECK(comp->indexCount == 64u * 64u * 6u);
}

TEST_CASE("a backdrop emits a Backdrop command before the widget's own paint") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}, .dpiScale = 2});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& x = canvas.add<Box>();
    place(x, {20, 30, 100, 40});
    const wb::BackdropBlur blur{.radius = 6, .tint = {0, 0, 0, 64}, .cornerRadius = 5};
    x.setEffects(wb::Effects{.backdrop = blur});
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.layers.size() == 1);
    REQUIRE(countEffect(dl, wb::Effect::Backdrop) == 1);
    const wb::DrawCmd* c = firstOf(dl, wb::Effect::Backdrop);
    CHECK(c->layer == 0);
    CHECK(c->ref == 1);
    // The box (from x 40 at scale 2, less its fringe) is the next command.
    const auto at = static_cast<std::size_t>(c - dl.commands.data());
    REQUIRE(at + 1 < dl.commands.size());
    const wb::DrawCmd& next = dl.commands[at + 1];
    CHECK(next.effect == wb::Effect::Solid);
    CHECK(dl.vertices[dl.indices[next.indexOffset]].pos.x >= 39);
    for (std::size_t i = 0; i < at; ++i) CHECK(dl.vertices[dl.indices[dl.commands[i].indexOffset]].pos.x < 39);
    const wb::LayerFx& fx = dl.layers[0].fx;
    CHECK(fx.backdropRect == wb::Rect{40, 60, 200, 80});
    CHECK(fx.backdropRadiusPx == 10);
    CHECK(fx.backdrop.radius == 12);  // in pixels
    CHECK(fx.backdrop.tint == wb::Color{0, 0, 0, 64});
    CHECK(countEffect(dl, wb::Effect::Layer) == 0);
}

namespace {

// Where layer.frag evaluates Dissolve and Shine for the window pixel `at`: vUv runs 0..1 over
// u.rect, px = vUv * the rect's size, offset into the frame (u.frame).
wb::Vec2 patternPx(const wb::detail::LayerUniforms& u, wb::Vec2 at) {
    const float w = u.rect[2] - u.rect[0], h = u.rect[3] - u.rect[1];
    const wb::Vec2 uv{(at.x - u.rect[0]) / w, (at.y - u.rect[1]) / h};
    return {uv.x * w + (u.rect[0] - u.frame[0]), uv.y * h + (u.rect[1] - u.frame[1])};
}

}  // namespace

TEST_CASE("a dissolve pattern stays fixed to the widget as a scroll clip cuts it") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}, .dpiScale = 1.5f});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& view = canvas.add<ClipBox>();  // a scroll view's clip
    place(view, {20, 20, 120, 80});
    auto& x = view.add<Box>();
    x.aa = false;
    x.setEffects(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = 0.4f}});

    // The widget scrolled fully into view, then 25 logical px up so the clip cuts its top.
    struct Seen {
        wb::IRect rect;
        wb::Rect frame;
        wb::detail::LayerUniforms u;
        float widgetY;  // the widget's top in window px
    };
    auto paintAt = [&](float y) {
        place(x, {10, y, 80, 40});
        ctx.update(0.016);
        const wb::DrawList& dl = ctx.paintWindow(win);
        REQUIRE(dl.layers.size() == 1);
        Seen s{dl.layers[0].rect, dl.layers[0].fx.frame, {}, (20 + y) * 1.5f};
        wb::detail::layerUniforms(dl.layers[0], wb::detail::OutputMode::Encoded, 1.f, s.u);
        return s;
    };
    const Seen in = paintAt(10);
    const Seen cut = paintAt(-15);
    // The texture rect is clipped; the frame is the whole widget wherever it is.
    CHECK(in.rect.y == 45);
    CHECK(cut.rect.y == 30);  // the clip's top
    CHECK(cut.rect.h < in.rect.h);
    CHECK(in.frame == wb::Rect{45, 45, 120, 60});
    CHECK(cut.frame == wb::Rect{45, 7.5f, 120, 60});
    CHECK(cut.widgetY == 7.5f);
    CHECK(cut.frame.w == in.frame.w);
    CHECK(cut.frame.h == in.frame.h);
    for (int k = 0; k < 4; ++k) {
        CHECK(in.u.frame[k] == (k == 0 ? in.frame.x : k == 1 ? in.frame.y : k == 2 ? in.frame.x + in.frame.w
                                                                                    : in.frame.y + in.frame.h));
    }
    // The same point of the widget evaluates the pattern at the same place, cut or not.
    for (const wb::Vec2 local : {wb::Vec2{30, 50}, wb::Vec2{100.5f, 59.5f}, wb::Vec2{3, 40}}) {
        CAPTURE(local.x);
        CAPTURE(local.y);
        const wb::Vec2 a = patternPx(in.u, {45 + local.x, in.widgetY + local.y});
        const wb::Vec2 b = patternPx(cut.u, {45 + local.x, cut.widgetY + local.y});
        CHECK(a.x == Approx(local.x));
        CHECK(a.y == Approx(local.y));
        CHECK(b.x == Approx(a.x));
        CHECK(b.y == Approx(a.y));
    }
}

TEST_CASE("a wobble stays fixed to the widget as a scroll clip cuts it") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& view = canvas.add<ClipBox>();
    place(view, {20, 20, 200, 120});
    auto& x = view.add<Box>();
    x.aa = false;
    place(x, {10, 10, 120, 60});
    const wb::DeformEffect d{.kind = wb::DeformKind::Wobble, .amplitude = 5, .frequency = 1.3f, .gridX = 12,
                             .gridY = 6};
    x.setEffects(wb::Effects{.deform = d});
    ctx.update(0.4);
    const wb::DrawList& whole = ctx.paintWindow(win);
    REQUIRE(whole.layers.size() == 1);
    const wb::IRect f = whole.layers[0].rect;  // unclipped: the frame
    CHECK(whole.layers[0].fx.frame == wb::Rect{static_cast<float>(f.x), static_cast<float>(f.y),
                                               static_cast<float>(f.w), static_cast<float>(f.h)});

    // The view shrinks so its clip cuts the widget's right half; the widget does not move.
    place(view, {20, 20, 70, 120});
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.layers.size() == 1);
    const wb::IRect r = dl.layers[0].rect;
    CHECK(r.w < f.w);
    CHECK(dl.layers[0].fx.frame == whole.layers[0].fx.frame);
    const wb::DrawCmd* comp = firstOf(dl, wb::Effect::Layer);
    REQUIRE(comp != nullptr);
    // Each vertex is displaced as the unclipped widget's mesh would be at that point.
    const wb::Size size{static_cast<float>(f.w), static_cast<float>(f.h)};
    int checked = 0;
    for (std::uint32_t i = 0; i < comp->indexCount; ++i) {
        const wb::Vertex& v = dl.vertices[dl.indices[comp->indexOffset + i]];
        const wb::Vec2 at{static_cast<float>(r.x) + v.uv.x * static_cast<float>(r.w),
                          static_cast<float>(r.y) + v.uv.y * static_cast<float>(r.h)};
        const wb::Vec2 uv{(at.x - static_cast<float>(f.x)) / size.w, (at.y - static_cast<float>(f.y)) / size.h};
        const wb::Vec2 off = wb::detail::deformOffset(d, uv, size, static_cast<float>(ctx.time()), 1.f);
        CHECK(v.pos.x == Approx(at.x + off.x));
        CHECK(v.pos.y == Approx(at.y + off.y));
        ++checked;
    }
    CHECK(checked > 0);
}

TEST_CASE("a layer over a widget of about 2^31 px keeps its content") {
    // Its bounds round out to the toInt clamp on both sides: the rect's width and the intersect's
    // far edges must not overflow int.
    wb::DrawList dl;
    wb::Painter p(dl, 1, {0, 0, 300, 200});
    const wb::Rect huge{-1e10f, -1e10f, 2e10f, 2e10f};
    p.beginLayer(wb::Effects{.spread = wb::SpreadEffect{.radius = 4}}, huge, 3);
    p.fillRect(huge, {10, 20, 30, 255});
    p.endLayer();
    REQUIRE(dl.layers.size() == 1);
    // Clipped to the viewport padded by the glow's reach (12 px).
    CHECK(dl.layers[0].rect == wb::IRect{-12, -12, 300 + 24, 200 + 24});
    CHECK(countEffect(dl, wb::Effect::Layer) == 1);
}

TEST_CASE("a layer's composite carries its ancestors' opacity times its own (R6)") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& fading = canvas.add<Box>();  // translucent, not layered
    place(fading, {10, 10, 260, 160});
    fading.setOpacity(0.5f);
    auto& x = fading.add<Box>();
    place(x, {20, 20, 100, 60});
    x.setEffects(wb::Effects{.isolate = true});
    x.setOpacity(0.5f);
    // Nested: a layer inside x's layer, at 0.5 of its own.
    auto& inner = x.add<Box>();
    place(inner, {10, 10, 40, 20});
    inner.setEffects(wb::Effects{.isolate = true});
    inner.setOpacity(0.5f);
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.layers.size() == 2);
    const wb::DrawLayer& in = dl.layers[0];  // deepest first
    const wb::DrawLayer& out = dl.layers[1];
    CHECK(out.key == x.serial());
    CHECK(out.fx.opacity == Approx(0.25f));  // 0.5 x 0.5
    // Inside x's layer the opacity starts again at 1: the inner layer carries its own 0.5 only.
    CHECK(in.fx.opacity == Approx(0.5f));
    for (const wb::DrawCmd& c : dl.commands) {
        CAPTURE(c.layer);
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const std::uint32_t alpha = dl.vertices[dl.indices[c.indexOffset + i]].color >> 24;
            if (c.effect == wb::Effect::Layer && c.ref == 2) CHECK(alpha == 64);  // white times 0.25
            if (c.effect == wb::Effect::Layer && c.ref == 1) CHECK(alpha == 128);  // white times 0.5
            if (c.effect != wb::Effect::Layer && c.layer != 0) CHECK((alpha == 255 || alpha == 0));
        }
    }
}
