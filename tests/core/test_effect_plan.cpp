#include <doctest/doctest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/detail/effect_plan.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

using doctest::Approx;
using wb::detail::EffectPass;
using wb::detail::EffectPlan;
using wb::detail::LayerCacheState;
using Kind = wb::detail::EffectPass::Kind;

namespace {

// A Canvas that fills its bounds, so a layer has content.
struct Tile : wb::Canvas {
    void paintContent(wb::Painter& p) override { p.fillRoundedRect(bounds(), 6, {90, 140, 220, 255}); }
};

struct ClipTile : Tile {
    bool clipsChildren() const override { return true; }
};

void place(wb::Widget& w, wb::Rect r) { w.layout().offsets = {r.x, r.y, r.x + r.w, r.y + r.h}; }

// A layer entry with content at `rect`.
wb::DrawLayer layerAt(wb::IRect rect, std::uint64_t hash = 42, std::uint16_t parent = 0) {
    wb::DrawLayer l;
    l.key = 7;
    l.contentHash = hash;
    l.rect = rect;
    l.parent = parent;
    return l;
}

// A backdrop entry over `r` (window px) with a blur radius in pixels.
wb::DrawLayer backdropAt(wb::Rect r, float radiusPx, std::uint16_t parent = 0) {
    wb::DrawLayer l;
    l.rect = {static_cast<int>(std::floor(r.x)), static_cast<int>(std::floor(r.y)),
              static_cast<int>(std::ceil(r.x + r.w)) - static_cast<int>(std::floor(r.x)),
              static_cast<int>(std::ceil(r.y + r.h)) - static_cast<int>(std::floor(r.y))};
    l.parent = parent;
    l.fx.backdrop.radius = radiusPx;
    l.fx.backdropRect = r;
    return l;
}

wb::DrawCmd composite(wb::Effect e, std::uint16_t ref, std::uint16_t owner = 0) {
    wb::DrawCmd c;
    c.effect = e;
    c.ref = ref;
    c.layer = owner;
    c.clip = {0, 0, 300, 200};
    c.indexCount = 6;
    return c;
}

// Plans `dl` with every layer's texture key `key`.
EffectPlan planOf(const wb::DrawList& dl, int w, int h, std::span<const LayerCacheState> cached = {},
                  std::uint64_t key = 1) {
    const std::vector<std::uint64_t> keys(dl.layers.size(), key);
    EffectPlan p;
    wb::detail::planEffects(dl, w, h, cached, keys, p);
    return p;
}

// The cache a renderer holds after rendering `dl` with every texture key `key`, with its spread
// results unless `spreads` is false.
std::vector<LayerCacheState> cacheOf(const wb::DrawList& dl, std::uint64_t key, bool spreads = true) {
    std::vector<LayerCacheState> c;
    for (const wb::DrawLayer& l : dl.layers) {
        const wb::IRect t = wb::detail::layerTarget(l);
        LayerCacheState e{l.contentHash, t.w, t.h, key};
        if (spreads && l.fx.spread != 0xff) {
            e.spreadKind = l.fx.spread;
            e.spreadRadiusPx = wb::detail::spreadRadiusPx(l);
        }
        c.push_back(e);
    }
    return c;
}

int count(const EffectPlan& p, Kind k) {
    int n = 0;
    for (const EffectPass& e : p.passes) n += e.kind == k ? 1 : 0;
    return n;
}

bool isBackdropEntry(const wb::DrawList& dl, std::size_t i) {
    for (const wb::DrawCmd& c : dl.commands)
        if (c.effect == wb::Effect::Backdrop && c.ref == i + 1) return true;
    return false;
}

// The reference effect screen (plan, "Performance budget"): 4 glows, 2 shines, 2 wobbles, a
// backdrop, a dissolve and 2 isolated widgets.
struct ReferenceScreen {
    wb::Context ctx;
    wb::Window* win = nullptr;
    ReferenceScreen() {
        win = &ctx.createWindow({.size{640, 400}, .dpiScale = 1.5f});
        auto& canvas = win->root().add<wb::Canvas>();
        std::vector<Tile*> tiles;
        for (int i = 0; i < 12; ++i) {
            auto& t = canvas.add<Tile>();
            const float x = 20 + static_cast<float>(i % 4) * 150, y = 20 + static_cast<float>(i / 4) * 120;
            place(t, {x, y, 110, 70});
            t.add<wb::Label>("Effect");
            tiles.push_back(&t);
        }
        const wb::ColorEffect shine{.kind = wb::ColorEffectKind::Shine, .speed = 1};
        for (int i = 0; i < 4; ++i)
            tiles[static_cast<std::size_t>(i)]->setEffects(
                wb::Effects{.spread = wb::SpreadEffect{.radius = 4 + static_cast<float>(i)}});
        tiles[4]->setEffects(wb::Effects{.color = shine});
        tiles[5]->setEffects(wb::Effects{.spread = wb::SpreadEffect{}, .color = shine});
        tiles[6]->setEffects(wb::Effects{.deform = wb::DeformEffect{}});
        tiles[7]->setEffects(wb::Effects{.deform = wb::DeformEffect{.kind = wb::DeformKind::Ripple}});
        tiles[8]->setEffects(wb::Effects{.backdrop = wb::BackdropBlur{.tint = {0, 0, 0, 40}}});
        tiles[9]->setEffects(
            wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Dissolve, .amount = 0.3f}});
        tiles[10]->setEffects(wb::Effects{.isolate = true});
        tiles[11]->setEffects(wb::Effects{.isolate = true});
    }
};

}  // namespace

TEST_CASE("nested layers plan deepest first") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{300, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& outer = canvas.add<Tile>();
    place(outer, {20, 20, 200, 120});
    auto& inner = outer.add<Tile>();
    place(inner, {20, 20, 60, 40});
    outer.setEffects(wb::Effects{.spread = wb::SpreadEffect{.radius = 4}});
    inner.setEffects(wb::Effects{.color = wb::ColorEffect{.kind = wb::ColorEffectKind::Tint}});
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.layers.size() == 2);
    REQUIRE(dl.layers[0].key == inner.serial());
    const EffectPlan p = planOf(dl, 300, 200);
    CHECK(p.any);
    REQUIRE(p.passes.size() == 4);
    CHECK(p.passes[0].kind == Kind::LayerContent);
    CHECK(p.passes[0].layer == 0);  // inner
    CHECK(p.passes[0].target == dl.layers[0].rect);
    CHECK(p.passes[0].dst == wb::detail::kSlotLayer);
    CHECK(p.passes[1].kind == Kind::LayerContent);
    CHECK(p.passes[1].layer == 1);  // outer, after the layer composited inside it
    CHECK(p.passes[2].kind == Kind::BlurH);
    CHECK(p.passes[2].layer == 1);
    CHECK(p.passes[3].kind == Kind::BlurV);
    CHECK(p.layerNeedsRender == std::vector<std::uint8_t>{1, 1});

    // Record order: every layer after the layers inside it, and a window-level layer recorded
    // before a nested one stays first (a later Capture may need its composite).
    wb::DrawList h;
    h.layers = {layerAt({0, 0, 10, 10}, 1), layerAt({0, 0, 20, 20}, 2, 3), layerAt({0, 0, 40, 40}, 3)};
    h.layers[1].depth = 1;
    const EffectPlan q = planOf(h, 300, 200);
    REQUIRE(q.passes.size() == 3);
    CHECK(q.passes[0].layer == 0);
    CHECK(q.passes[1].layer == 1);
    CHECK(q.passes[2].layer == 2);
}

namespace {

// One isolate layer at {10, 10, 50, 40} with content hash 42, composited into the window.
wb::DrawList cachedLayerList() {
    wb::DrawList dl;
    dl.layers = {layerAt({10, 10, 50, 40}, 42)};
    dl.commands = {composite(wb::Effect::Layer, 1)};
    return dl;
}

// Whether planning cachedLayerList() against `c` with texture key `key` plans exactly its
// content pass.
void checkMisses(LayerCacheState c, std::uint64_t key) {
    const wb::DrawList dl = cachedLayerList();
    const std::vector<LayerCacheState> cached{c};
    const EffectPlan q = planOf(dl, 300, 200, cached, key);
    REQUIRE(q.passes.size() == 1);
    CHECK(q.passes[0].kind == Kind::LayerContent);
    CHECK(q.passes[0].layer == 0);
    CHECK(q.layerNeedsRender == std::vector<std::uint8_t>{1});
}

// A Textured command of `owner` (layer index + 1, 0 for the window) sampling `tex`.
wb::DrawCmd sampling(std::uint32_t tex, std::uint16_t owner) {
    wb::DrawCmd c;
    c.effect = wb::Effect::Textured;
    c.texture = static_cast<wb::TextureId>(tex);
    c.layer = owner;
    c.clip = {0, 0, 300, 200};
    c.indexCount = 6;
    return c;
}

}  // namespace

TEST_CASE("planEffects plans no content pass when hash, size and texture key match") {
    const wb::DrawList dl = cachedLayerList();
    const std::vector<LayerCacheState> hit{{42, 50, 40, 7}};
    const EffectPlan p = planOf(dl, 300, 200, hit, 7);
    CHECK(p.passes.empty());
    CHECK(p.any);
    CHECK(p.layerNeedsRender == std::vector<std::uint8_t>{0});
    // A layer missing from the cache or the keys is not cached.
    CHECK(planOf(dl, 300, 200, {}, 7).passes.size() == 1);
    checkMisses({}, 7);
    EffectPlan q;
    wb::detail::planEffects(dl, 300, 200, hit, {}, q);
    CHECK(q.passes.size() == 1);
}

TEST_CASE("planEffects plans a content pass when the hash differs") { checkMisses({43, 50, 40, 7}, 7); }

TEST_CASE("planEffects plans a content pass when the size differs") {
    checkMisses({42, 51, 40, 7}, 7);
    checkMisses({42, 50, 39, 7}, 7);
}

TEST_CASE("planEffects plans a content pass when the texture key differs") {
    checkMisses({42, 50, 40, 7}, 8);
    // An uncacheable key never hits, not even an entry that recorded it.
    checkMisses({42, 50, 40, wb::detail::kUncacheableTextures}, wb::detail::kUncacheableTextures);
}

TEST_CASE("layerTextureKeys changes only for layers that sample the bumped id") {
    // inner (inside outer) samples 5; outer samples 6 and holds inner; side samples 7; the window
    // samples 5 too.
    wb::DrawList dl;
    dl.layers = {layerAt({20, 20, 20, 20}, 1, 2), layerAt({10, 10, 60, 60}, 2), layerAt({100, 10, 40, 40}, 3)};
    dl.layers[0].depth = 1;
    dl.commands = {sampling(5, 1), composite(wb::Effect::Layer, 1, 2), sampling(6, 2), composite(wb::Effect::Layer, 2),
                   sampling(7, 3), composite(wb::Effect::Layer, 3), sampling(5, 0)};
    wb::detail::TextureGenerations g;
    for (std::uint32_t id : {5u, 6u, 7u}) g.bump(static_cast<wb::TextureId>(id));
    std::vector<std::uint64_t> before, after;
    wb::detail::layerTextureKeys(dl, g, before);
    REQUIRE(before.size() == 3);
    CHECK(before[0] != before[1]);
    CHECK(before[1] != before[2]);
    // Stable while nothing changes.
    wb::detail::layerTextureKeys(dl, g, after);
    CHECK(after == before);

    const auto bumped = [&](std::uint32_t id) {
        g.bump(static_cast<wb::TextureId>(id));
        wb::detail::layerTextureKeys(dl, g, after);
        std::vector<bool> changed;
        for (std::size_t i = 0; i < before.size(); ++i) changed.push_back(after[i] != before[i]);
        before = after;
        return changed;
    };
    CHECK(bumped(5) == std::vector<bool>{true, true, false});   // inner, and outer around it
    CHECK(bumped(6) == std::vector<bool>{false, true, false});  // outer only
    CHECK(bumped(7) == std::vector<bool>{false, false, true});  // side only
    CHECK(bumped(9) == std::vector<bool>{false, false, false});  // sampled by none

    // A forgotten (destroyed) id changes its samplers' keys, and so does creating it again, to a
    // key never seen before.
    const std::vector<std::uint64_t> live = before;
    g.forget(static_cast<wb::TextureId>(7));
    wb::detail::layerTextureKeys(dl, g, after);
    CHECK(after[2] != live[2]);
    CHECK(after[0] == live[0]);
    g.bump(static_cast<wb::TextureId>(7));
    wb::detail::layerTextureKeys(dl, g, after);
    CHECK(after[2] != live[2]);
    CHECK(g.of(static_cast<wb::TextureId>(7)) != 0);
    CHECK(g.of(static_cast<wb::TextureId>(8)) == 0);

    // A custom shader's composite samples its textures in its parent's pass.
    wb::DrawList custom;
    custom.layers = {layerAt({20, 20, 20, 20}, 1, 2), layerAt({10, 10, 60, 60}, 2)};
    custom.layers[0].fx.shader = static_cast<wb::ShaderId>(3);
    custom.layers[0].fx.shaderTextures = {static_cast<wb::TextureId>(6), wb::TextureId::Invalid};
    custom.commands = {sampling(5, 1), composite(wb::Effect::Layer, 1, 2), composite(wb::Effect::Layer, 2)};
    wb::detail::layerTextureKeys(custom, g, before);
    g.bump(static_cast<wb::TextureId>(6));
    wb::detail::layerTextureKeys(custom, g, after);
    CHECK(after[0] == before[0]);
    CHECK(after[1] != before[1]);
}

TEST_CASE("a layer sampling an external is never cached") {
    // inner (inside outer) samples 5, side samples 6.
    wb::DrawList dl;
    dl.layers = {layerAt({20, 20, 20, 20}, 1, 2), layerAt({10, 10, 60, 60}, 2), layerAt({100, 10, 40, 40}, 3)};
    dl.layers[0].depth = 1;
    dl.commands = {sampling(5, 1), composite(wb::Effect::Layer, 1, 2), composite(wb::Effect::Layer, 2),
                   sampling(6, 3), composite(wb::Effect::Layer, 3)};
    wb::detail::TextureGenerations g;
    g.bump(static_cast<wb::TextureId>(5));
    g.bump(static_cast<wb::TextureId>(6));
    g.setExternal(static_cast<wb::TextureId>(5), true);
    CHECK(g.external(static_cast<wb::TextureId>(5)));
    CHECK_FALSE(g.external(static_cast<wb::TextureId>(6)));
    std::vector<std::uint64_t> keys;
    wb::detail::layerTextureKeys(dl, g, keys);
    REQUIRE(keys.size() == 3);
    CHECK(keys[0] == wb::detail::kUncacheableTextures);
    CHECK(keys[1] == wb::detail::kUncacheableTextures);  // encloses it
    CHECK(keys[2] != wb::detail::kUncacheableTextures);

    // Even a cache entry recorded with the same keys re-renders the external's layers only.
    std::vector<LayerCacheState> cached;
    for (std::size_t i = 0; i < dl.layers.size(); ++i) {
        const wb::IRect t = wb::detail::layerTarget(dl.layers[i]);
        cached.push_back({dl.layers[i].contentHash, t.w, t.h, keys[i]});
    }
    EffectPlan p;
    wb::detail::planEffects(dl, 300, 200, cached, keys, p);
    CHECK(p.layerNeedsRender == std::vector<std::uint8_t>{1, 1, 0});

    // Unbound, it is cacheable again; a forgotten id is not external.
    g.setExternal(static_cast<wb::TextureId>(5), false);
    wb::detail::layerTextureKeys(dl, g, keys);
    CHECK(keys[0] != wb::detail::kUncacheableTextures);
    g.setExternal(static_cast<wb::TextureId>(6), true);
    g.forget(static_cast<wb::TextureId>(6));
    CHECK_FALSE(g.external(static_cast<wb::TextureId>(6)));
}

TEST_CASE("layerTextureKeys reuses its output") {
    ReferenceScreen s;
    s.ctx.update(0);
    const wb::DrawList& dl = s.ctx.paintWindow(*s.win);
    REQUIRE_FALSE(dl.layers.empty());
    wb::detail::TextureGenerations g;
    g.bump(static_cast<wb::TextureId>(1));
    std::vector<std::uint64_t> keys;
    wb::detail::layerTextureKeys(dl, g, keys);
    CHECK(keys.size() == dl.layers.size());
    const std::size_t capacity = keys.capacity();
    const std::uint64_t* data = keys.data();
    const std::vector<std::uint64_t> first = keys;
    wb::detail::layerTextureKeys(dl, g, keys);
    CHECK(keys.capacity() == capacity);
    CHECK(keys.data() == data);
    CHECK(keys == first);
    // An empty list clears it and keeps the capacity.
    wb::detail::layerTextureKeys(wb::DrawList{}, g, keys);
    CHECK(keys.empty());
    CHECK(keys.capacity() == capacity);
}

TEST_CASE("a layer containing a backdrop is always re-rendered") {
    // backdrop (inside inner), inner (inside outer), outer, and a plain sibling layer.
    wb::DrawList dl;
    dl.layers = {backdropAt({30, 30, 20, 20}, 6, 2), layerAt({20, 20, 50, 50}, 11, 3),
                 layerAt({10, 10, 100, 100}, 12), layerAt({150, 10, 40, 40}, 13)};
    dl.commands = {composite(wb::Effect::Backdrop, 1, 2), composite(wb::Effect::Layer, 2, 3),
                   composite(wb::Effect::Layer, 3), composite(wb::Effect::Layer, 4)};
    const std::vector<LayerCacheState> cached = cacheOf(dl, 5);
    const EffectPlan p = planOf(dl, 300, 200, cached, 5);
    CHECK(p.layerNeedsRender == std::vector<std::uint8_t>{0, 1, 1, 0});
    REQUIRE(p.passes.size() == 5);
    CHECK(p.passes[0].kind == Kind::Capture);
    CHECK(p.passes[1].kind == Kind::BlurH);
    CHECK(p.passes[2].kind == Kind::BlurV);
    CHECK(p.passes[3].kind == Kind::LayerContent);
    CHECK(p.passes[3].layer == 1);
    CHECK(p.passes[4].kind == Kind::LayerContent);
    CHECK(p.passes[4].layer == 2);
}

TEST_CASE("glow plans BlurH then BlurV and outline plans one Dilate") {
    wb::DrawList dl;
    dl.layers = {layerAt({10, 10, 80, 60}), layerAt({100, 10, 80, 60}), layerAt({10, 100, 80, 60}),
                 layerAt({100, 100, 80, 60})};
    dl.layers[0].fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::Glow);
    dl.layers[0].fx.spreadFx = {.kind = wb::SpreadKind::Glow, .radius = 12};
    dl.layers[1].fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::Outline);
    dl.layers[1].fx.spreadFx = {.kind = wb::SpreadKind::Outline, .radius = 3};
    dl.layers[2].fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::DropShadow);
    dl.layers[2].fx.spreadFx = {.kind = wb::SpreadKind::DropShadow, .radius = 500};  // capped
    dl.layers[3].fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::Glow);
    dl.layers[3].fx.spreadFx = {.kind = wb::SpreadKind::Glow, .radius = std::nanf("")};
    for (std::uint16_t i = 1; i <= 4; ++i) dl.commands.push_back(composite(wb::Effect::Layer, i));
    // Every layer's content cached, but no spread result: the spreads run.
    const std::vector<LayerCacheState> cached = cacheOf(dl, 1, false);
    const EffectPlan p = planOf(dl, 300, 200, cached, 1);
    REQUIRE(p.passes.size() == 7);
    const wb::IRect r0{10, 10, 80, 60};
    CHECK(p.passes[0].kind == Kind::BlurH);
    CHECK(p.passes[0].layer == 0);
    CHECK(p.passes[0].src == 0);
    CHECK(p.passes[0].dst == 1);
    CHECK(p.passes[0].radiusPx == 12);
    CHECK(p.passes[0].target == r0);
    CHECK(p.passes[1].kind == Kind::BlurV);
    CHECK(p.passes[1].src == 1);
    CHECK(p.passes[1].dst == 2);
    CHECK(p.passes[1].radiusPx == 12);
    CHECK(p.passes[2].kind == Kind::Dilate);
    CHECK(p.passes[2].layer == 1);
    CHECK(p.passes[2].src == 0);
    CHECK(p.passes[2].dst == 1);
    CHECK(p.passes[2].radiusPx == 3);
    CHECK(p.passes[3].kind == Kind::BlurH);
    CHECK(p.passes[3].layer == 2);
    CHECK(p.passes[3].radiusPx == wb::detail::kMaxBlurRadiusPx);
    CHECK(p.passes[4].kind == Kind::BlurV);
    CHECK(p.passes[5].radiusPx == 0);  // NaN is 0
    CHECK(p.passes[6].kind == Kind::BlurV);

    wb::detail::BlurUniforms u{};
    wb::detail::blurUniforms(p.passes[0], u);
    CHECK(u.dir[0] == 1);
    CHECK(u.dir[1] == 0);
    CHECK(u.sigma == 6);
    CHECK(u.radius == 12);
    CHECK(u.mode == 0);
    CHECK(u.taps == 1 + 9);  // 3 sigma = 18 texels, in 9 linear pairs
    CHECK(u.srcRect[0] == 0);
    CHECK(u.srcRect[1] == 0);
    CHECK(u.srcRect[2] == 80);
    CHECK(u.srcRect[3] == 60);
    wb::detail::blurUniforms(p.passes[1], u);
    CHECK(u.dir[0] == 0);
    CHECK(u.dir[1] == 1);
    wb::detail::blurUniforms(p.passes[2], u);
    CHECK(u.mode == 1);
    CHECK(u.taps == 3);
    CHECK(u.dir[0] == 0);
    CHECK(u.dir[1] == 0);
    wb::detail::blurUniforms(p.passes[3], u);
    CHECK(u.sigma == 32);
    CHECK(u.taps == 49);
    wb::detail::blurUniforms(p.passes[5], u);
    CHECK(u.sigma == 0);
    CHECK(u.taps == 1);
}

TEST_CASE("a wide outline dilates in passes of at most 8 px") {
    // Radius r: one pass up to 8 px, else ceil((r + 1) / 8) passes of 8 px each, so a disc of
    // radius r + 1 / 2 is covered with a pixel to spare; the last one writes slot 1 (the result),
    // the others ping-pong between slots 1 and 2.
    struct Want {
        float radius;
        int passes;
    };
    for (const Want w : {Want{3, 1}, Want{8, 1}, Want{8.5f, 2}, Want{15, 2}, Want{16, 3}, Want{20, 3},
                         Want{37.5f, 5}, Want{64, 9}, Want{500, 9}}) {
        CAPTURE(w.radius);
        wb::DrawList dl;
        dl.layers = {layerAt({10, 10, 80, 60})};
        dl.layers[0].fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::Outline);
        dl.layers[0].fx.spreadFx = {.kind = wb::SpreadKind::Outline, .radius = w.radius};
        dl.commands = {composite(wb::Effect::Layer, 1)};
        const EffectPlan p = planOf(dl, 300, 200);
        REQUIRE(p.passes.size() == static_cast<std::size_t>(1 + w.passes));
        CHECK(p.passes[0].kind == Kind::LayerContent);
        const float r = std::min(w.radius, wb::detail::kMaxBlurRadiusPx);
        std::uint8_t src = 0;
        for (int k = 0; k < w.passes; ++k) {
            CAPTURE(k);
            const EffectPass& e = p.passes[static_cast<std::size_t>(1 + k)];
            CHECK(e.kind == Kind::Dilate);
            CHECK(e.radiusPx == r);  // the whole radius: each pass weighs by it
            CHECK(e.step == k);
            CHECK(e.steps == w.passes);
            CHECK(e.src == src);
            CHECK(e.dst != e.src);
            CHECK((e.dst == 1 || e.dst == 2));
            if (k == w.passes - 1) CHECK(e.dst == 1);
            src = e.dst;
            wb::detail::BlurUniforms u{};
            wb::detail::blurUniforms(e, u);
            CHECK(u.mode == 1);
            CHECK(u.radius == r);
            CHECK(u.taps == (w.passes == 1 ? static_cast<int>(std::ceil(r)) : 8));
            CHECK(u.taps <= 8);
            CHECK(u.first == (k == 0 ? 1 : 0));
            CHECK(u.last == (k == w.passes - 1 ? 1 : 0));
        }
    }
}

TEST_CASE("a backdrop plans Capture, BlurH, BlurV") {
    wb::DrawList dl;
    dl.layers = {backdropAt({40, 60, 200, 80}, 12), backdropAt({5.5f, 4, 30, 20}, 6)};
    dl.commands = {composite(wb::Effect::Backdrop, 1), composite(wb::Effect::Backdrop, 2)};
    const EffectPlan p = planOf(dl, 300, 200);
    CHECK(p.layerNeedsRender == std::vector<std::uint8_t>{0, 0});
    REQUIRE(p.passes.size() == 6);
    // sigma 6, so padded by 18 px.
    const wb::IRect t{22, 42, 236, 116};
    CHECK(p.passes[0].kind == Kind::Capture);
    CHECK(p.passes[0].layer == 0);
    CHECK(p.passes[0].src == wb::detail::kSlotWindow);
    CHECK(p.passes[0].dst == 3);
    CHECK(p.passes[0].target == t);
    CHECK(p.passes[1].kind == Kind::BlurH);
    CHECK(p.passes[1].src == 3);
    CHECK(p.passes[1].dst == 1);
    CHECK(p.passes[1].radiusPx == 12);
    CHECK(p.passes[1].target == t);
    CHECK(p.passes[2].kind == Kind::BlurV);
    CHECK(p.passes[2].src == 1);
    CHECK(p.passes[2].dst == 3);
    CHECK(p.passes[2].target == t);
    // Near the corner: sigma 3, padded by 9 px, clamped to the target.
    CHECK(p.passes[3].kind == Kind::Capture);
    CHECK(p.passes[3].layer == 1);
    CHECK(p.passes[3].target == wb::IRect{0, 0, 36 + 9, 24 + 9});

    // The composite samples slot 3 from the captured rect's origin.
    wb::detail::LayerUniforms u{};
    dl.layers[1].fx.backdropRadiusPx = 5;
    dl.layers[1].fx.backdrop.tint = {255, 0, 0, 51};
    wb::detail::layerUniforms(dl.layers[1], wb::detail::OutputMode::Linear, 1.f, u);
    CHECK(u.mode == static_cast<std::int32_t>(wb::detail::LayerMode::Backdrop));
    CHECK(u.rect[0] == 5.5f);
    CHECK(u.rect[1] == 4);
    CHECK(u.rect[2] == 35.5f);
    CHECK(u.rect[3] == 24);
    CHECK(u.params[0] == 5);
    CHECK(u.params[1] == 0);
    CHECK(u.params[2] == 0);
    CHECK(u.color[0] == 1);
    CHECK(u.color[3] == Approx(0.2f));
    CHECK(u.colorKind == -1);
    CHECK(u.spreadKind == -1);
    // The captured size bounds the lookups: the padded rect from its clamped origin (the target
    // clip on the right and bottom never matters to a fragment inside the target).
    CHECK(u.params3[1] == 36 + 9);
    CHECK(u.params3[2] == 24 + 9);
    wb::detail::layerUniforms(dl.layers[0], wb::detail::OutputMode::Linear, 1.f, u);
    CHECK(u.params[1] == 22);
    CHECK(u.params[2] == 42);
    CHECK(u.params3[1] == 236);
    CHECK(u.params3[2] == 116);
}

TEST_CASE("layerUniforms carries the raster scale for the dissolve's logical-px cells") {
    wb::DrawLayer l = layerAt({10, 20, 100, 50});
    l.fx.color = static_cast<std::uint8_t>(wb::ColorEffectKind::Dissolve);
    l.fx.colorFx = {.kind = wb::ColorEffectKind::Dissolve, .amount = 0.5f};
    l.fx.scale = 2.5f;
    wb::detail::LayerUniforms u{};
    wb::detail::layerUniforms(l, wb::detail::OutputMode::Encoded, 1.f, u);
    CHECK(u.params3[0] == 2.5f);
    CHECK(u.params3[1] == 0);
    CHECK(u.params3[2] == 0);
    CHECK(u.params3[3] == 0);
    l.fx.scale = std::nanf("");
    wb::detail::layerUniforms(l, wb::detail::OutputMode::Encoded, 1.f, u);
    CHECK(u.params3[0] == 1);
    l.fx.scale = 0;
    wb::detail::layerUniforms(l, wb::detail::OutputMode::Encoded, 1.f, u);
    CHECK(u.params3[0] == 1);
    // A backdrop carries it too.
    wb::DrawLayer b = backdropAt({40, 60, 200, 80}, 12);
    b.fx.scale = 3;
    wb::detail::layerUniforms(b, wb::detail::OutputMode::Encoded, 1.f, u);
    CHECK(u.params3[0] == 3);
}

TEST_CASE("an oversize layer is clamped to the clip and the cap") {
    // A 20000 px widget with a glow (reach 3 x 4 px) inside a 9500 x 300 clip.
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{10000, 400}});
    auto& canvas = win.root().add<wb::Canvas>();
    auto& clip = canvas.add<ClipTile>();
    place(clip, {0, 0, 9500, 300});
    auto& huge = clip.add<Tile>();
    place(huge, {0, 0, 20000, 20000});
    huge.setEffects(wb::Effects{.spread = wb::SpreadEffect{.radius = 4}});
    ctx.update(0);
    const wb::DrawList& dl = ctx.paintWindow(win);
    REQUIRE(dl.layers.size() == 1);
    const EffectPlan p = planOf(dl, 10000, 400);
    REQUIRE(p.passes.size() == 3);
    CHECK(p.passes[0].kind == Kind::LayerContent);
    CHECK(p.passes[0].target == wb::IRect{-12, -12, wb::kMaxLayerExtent, 300 + 24});
    CHECK(p.passes[1].target == p.passes[0].target);

    // A hand-built entry beyond the cap is clamped too; an empty one plans nothing.
    wb::DrawList h;
    h.layers = {layerAt({5, 6, 20000, 9000}), layerAt({5, 6, 0, 9000})};
    h.commands = {composite(wb::Effect::Layer, 1), composite(wb::Effect::Layer, 2)};
    const EffectPlan q = planOf(h, 300, 200);
    REQUIRE(q.passes.size() == 1);
    CHECK(q.passes[0].target == wb::IRect{5, 6, wb::kMaxLayerExtent, wb::kMaxLayerExtent});
    CHECK(q.layerNeedsRender == std::vector<std::uint8_t>{1, 0});
    wb::detail::LayerUniforms u{};
    wb::detail::layerUniforms(h.layers[0], wb::detail::OutputMode::Encoded, 1.f, u);
    CHECK(u.rect[0] == 5);
    CHECK(u.rect[2] == 5 + wb::kMaxLayerExtent);
    CHECK(u.rect[3] == 6 + wb::kMaxLayerExtent);
}

TEST_CASE("the uniform blocks have their std140 sizes and offsets") {
    using wb::detail::BlurUniforms;
    using wb::detail::CustomUniforms;
    using wb::detail::LayerUniforms;
    static_assert(sizeof(LayerUniforms) == 128);
    static_assert(sizeof(BlurUniforms) == 48);
    static_assert(sizeof(CustomUniforms) == 176);
    static_assert(wb::detail::kCustomShaderAbi == 1);
    CHECK(offsetof(LayerUniforms, rect) == 0);
    CHECK(offsetof(LayerUniforms, color) == 16);
    CHECK(offsetof(LayerUniforms, spreadColor) == 32);
    CHECK(offsetof(LayerUniforms, params) == 48);
    CHECK(offsetof(LayerUniforms, params2) == 64);
    CHECK(offsetof(LayerUniforms, mode) == 80);
    CHECK(offsetof(LayerUniforms, output) == 84);
    CHECK(offsetof(LayerUniforms, colorKind) == 88);
    CHECK(offsetof(LayerUniforms, spreadKind) == 92);
    CHECK(offsetof(LayerUniforms, params3) == 96);
    CHECK(offsetof(LayerUniforms, frame) == 112);
    CHECK(offsetof(BlurUniforms, dir) == 0);
    CHECK(offsetof(BlurUniforms, sigma) == 8);
    CHECK(offsetof(BlurUniforms, radius) == 12);
    CHECK(offsetof(BlurUniforms, srcRect) == 16);
    CHECK(offsetof(BlurUniforms, mode) == 32);
    CHECK(offsetof(BlurUniforms, taps) == 36);
    CHECK(offsetof(CustomUniforms, rect) == 0);
    CHECK(offsetof(CustomUniforms, layerRect) == 16);
    CHECK(offsetof(CustomUniforms, time) == 32);
    CHECK(offsetof(CustomUniforms, opacity) == 36);
    CHECK(offsetof(CustomUniforms, scale) == 40);
    CHECK(offsetof(CustomUniforms, state) == 44);
    CHECK(offsetof(CustomUniforms, params) == 48);
    CHECK(offsetof(CustomUniforms, version) == 112);
    CHECK(offsetof(CustomUniforms, output) == 116);
    CHECK(offsetof(CustomUniforms, sdrWhiteScale) == 120);
    CHECK(offsetof(CustomUniforms, pad) == 124);
    CHECK(offsetof(CustomUniforms, pad2) == 128);
}

TEST_CASE("customUniforms fills the custom-shader ABI block") {
    wb::DrawLayer l = layerAt({10, 20, 100, 50});
    l.fx.shader = wb::ShaderId{9};
    for (std::size_t i = 0; i < l.fx.shaderParams.size(); ++i) l.fx.shaderParams[i] = static_cast<float>(i) * 0.5f;
    l.fx.opacity = 0.25f;
    l.fx.time = 3.5f;
    l.fx.scale = 2;
    wb::detail::CustomUniforms u{};
    wb::detail::customUniforms(l, wb::detail::OutputMode::LinearScaled, 2.5f, u);
    CHECK(u.rect[0] == 10);
    CHECK(u.rect[1] == 20);
    CHECK(u.rect[2] == 110);
    CHECK(u.rect[3] == 70);
    for (std::size_t i = 0; i < 4; ++i) CHECK(u.layerRect[i] == u.rect[i]);
    CHECK(u.time == 3.5f);
    CHECK(u.opacity == 0.25f);
    CHECK(u.scale == 2);
    CHECK(u.state == 0);
    for (std::size_t i = 0; i < 16; ++i) CHECK(u.params[i] == static_cast<float>(i) * 0.5f);
    CHECK(u.version == wb::detail::kCustomShaderAbi);
    CHECK(u.output == static_cast<std::uint32_t>(wb::detail::OutputMode::LinearScaled));
    CHECK(u.sdrWhiteScale == 2.5f);
    CHECK(u.pad == 0);
    for (const float v : u.pad2) CHECK(v == 0);
    // rect is the widget's unclipped frame; layerRect stays the (clipped) texture rect.
    l.fx.frame = {4.5f, -30, 120, 80};
    wb::detail::customUniforms(l, wb::detail::OutputMode::Encoded, 1.f, u);
    CHECK(u.rect[0] == 4.5f);
    CHECK(u.rect[1] == -30);
    CHECK(u.rect[2] == 124.5f);
    CHECK(u.rect[3] == 50);
    CHECK(u.layerRect[0] == 10);
    CHECK(u.layerRect[1] == 20);
    CHECK(u.layerRect[2] == 110);
    CHECK(u.layerRect[3] == 70);
    wb::detail::LayerUniforms lu{};
    wb::detail::layerUniforms(l, wb::detail::OutputMode::Encoded, 1.f, lu);
    CHECK(lu.frame[0] == 4.5f);
    CHECK(lu.frame[3] == 50);
    CHECK(lu.rect[1] == 20);
    l.fx.frame = {};
    // A non-finite or non-positive white scale and raster scale are 1.
    l.fx.scale = -1;
    wb::detail::customUniforms(l, wb::detail::OutputMode::Encoded, std::nanf(""), u);
    CHECK(u.output == static_cast<std::uint32_t>(wb::detail::OutputMode::Encoded));
    CHECK(u.sdrWhiteScale == 1);
    CHECK(u.scale == 1);
}

TEST_CASE("isFragmentSpirv accepts only a fragment entry point named main") {
    // A minimal module: the header, OpEntryPoint <model> %1 "main" (or "mian"), nothing else the
    // check reads.
    const auto module = [](std::uint32_t model, const char* name) {
        std::vector<std::uint32_t> w{0x07230203u, 0x00010000u, 0u, 2u, 0u};
        std::uint32_t nameWord = 0;
        std::memcpy(&nameWord, name, 4);
        // OpEntryPoint: 4 words + the name (4 chars, then a NUL word).
        w.insert(w.end(), {(5u << 16) | 15u, model, 1u, nameWord, 0u});
        return w;
    };
    CHECK(wb::detail::isFragmentSpirv(module(4, "main")));
    CHECK_FALSE(wb::detail::isFragmentSpirv(module(0, "main")));  // Vertex
    CHECK_FALSE(wb::detail::isFragmentSpirv(module(4, "mian")));
    CHECK_FALSE(wb::detail::isFragmentSpirv({}));
    std::vector<std::uint32_t> bad = module(4, "main");
    bad[0] = 0x12345678u;
    CHECK_FALSE(wb::detail::isFragmentSpirv(bad));
    bad = module(4, "main");
    bad[5] = (40u << 16) | 15u;  // a word count past the end
    CHECK_FALSE(wb::detail::isFragmentSpirv(bad));
}

TEST_CASE("layerUniforms fills the colour and spread effects") {
    wb::DrawLayer l = layerAt({10, 20, 100, 50});
    l.fx.color = static_cast<std::uint8_t>(wb::ColorEffectKind::Shine);
    l.fx.colorFx = {.kind = wb::ColorEffectKind::Shine, .color = {255, 0, 51, 255}, .amount = 0.25f, .angle = 90,
                    .width = 36, .speed = 0.5f, .seed = 0xdeadbeefu};
    l.fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::DropShadow);
    l.fx.spreadFx = {.kind = wb::SpreadKind::DropShadow, .color = {0, 0, 0, 102}, .offset = {3, 4}, .strength = 2};
    l.fx.time = 3.5f;
    wb::detail::LayerUniforms u{};
    wb::detail::layerUniforms(l, wb::detail::OutputMode::LinearScaled, 2.5f, u);
    CHECK(u.mode == static_cast<std::int32_t>(wb::detail::LayerMode::Layer));
    CHECK(u.output == static_cast<std::int32_t>(wb::detail::OutputMode::LinearScaled));
    CHECK(u.rect[0] == 10);
    CHECK(u.rect[1] == 20);
    CHECK(u.rect[2] == 110);
    CHECK(u.rect[3] == 70);
    CHECK(u.colorKind == static_cast<std::int32_t>(wb::ColorEffectKind::Shine));
    CHECK(u.spreadKind == static_cast<std::int32_t>(wb::SpreadKind::DropShadow));
    CHECK(u.color[0] == 1);
    CHECK(u.color[1] == 0);
    CHECK(u.color[2] == Approx(0.2f));
    CHECK(u.spreadColor[3] == Approx(0.8f));  // 0.4 times strength 2
    CHECK(u.params[0] == 0.25f);
    CHECK(u.params[1] == 36);
    CHECK(u.params[2] == Approx(0.75f));  // fract(3.5 * 0.5)
    CHECK(std::bit_cast<std::uint32_t>(u.params[3]) == 0xdeadbeefu);
    CHECK(u.params2[0] == 2.5f);
    CHECK(u.params2[1] == Approx(1.5707964f));
    CHECK(u.params2[2] == 3);
    CHECK(u.params2[3] == 4);
    // Speed 0 holds the band at `amount`.
    l.fx.colorFx.speed = 0;
    wb::detail::layerUniforms(l, wb::detail::OutputMode::Encoded, std::nanf(""), u);
    CHECK(u.params[2] == 0.25f);
    CHECK(u.params2[0] == 1);
    // No effects at all, and a deform.
    wb::DrawLayer plain = layerAt({0, 0, 8, 8});
    plain.fx.deform = static_cast<std::uint8_t>(wb::DeformKind::Wobble);
    wb::detail::layerUniforms(plain, wb::detail::OutputMode::Encoded, 1.f, u);
    CHECK(u.mode == static_cast<std::int32_t>(wb::detail::LayerMode::LayerDeformed));
    CHECK(u.colorKind == -1);
    CHECK(u.spreadKind == -1);
}

TEST_CASE("layerUniforms does not carry the composite opacity") {
    wb::DrawLayer l = layerAt({10, 20, 100, 50});
    l.fx.color = static_cast<std::uint8_t>(wb::ColorEffectKind::Tint);
    l.fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::Glow);
    wb::detail::LayerUniforms opaque{}, faded{};
    wb::detail::layerUniforms(l, wb::detail::OutputMode::Linear, 1.f, opaque);
    l.fx.opacity = 0.5f;
    wb::detail::layerUniforms(l, wb::detail::OutputMode::Linear, 1.f, faded);
    // The opacity lives only in the composite's vertex colour.
    CHECK(std::memcmp(&opaque, &faded, sizeof opaque) == 0);
}

TEST_CASE("the pass count is at most layers + 2 blurred spreads + 9 outlines + 3 backdrops") {
    ReferenceScreen s;
    s.ctx.update(0);
    const wb::DrawList& dl = s.ctx.paintWindow(*s.win);
    int layers = 0, spreads = 0, outlines = 0, backdrops = 0;
    for (std::size_t i = 0; i < dl.layers.size(); ++i) {
        if (isBackdropEntry(dl, i)) {
            ++backdrops;
            continue;
        }
        ++layers;
        if (dl.layers[i].fx.spread == static_cast<std::uint8_t>(wb::SpreadKind::Outline)) ++outlines;
        else if (dl.layers[i].fx.spread != 0xff) ++spreads;
    }
    CHECK(layers == 11);
    CHECK(spreads == 5);
    CHECK(outlines == 0);
    CHECK(backdrops == 1);
    const EffectPlan first = planOf(dl, 640, 400);
    CHECK(static_cast<int>(first.passes.size()) <= layers + 2 * spreads + 9 * outlines + 3 * backdrops);

    // The widest outline, 64 px, is 9 passes of at most 8 px each.
    wb::DrawList wide;
    wide.layers = {layerAt({10, 10, 80, 60})};
    wide.layers[0].fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::Outline);
    wide.layers[0].fx.spreadFx = {.kind = wb::SpreadKind::Outline, .radius = 64};
    wide.commands = {composite(wb::Effect::Layer, 1)};
    CHECK(planOf(wide, 300, 200).passes.size() == 1 + 9);
    CHECK(count(first, Kind::LayerContent) == 11);
    CHECK(count(first, Kind::Capture) == 1);

    // Only time moves: every layer is a cache hit (wobble and shine animate their composites).
    const std::vector<LayerCacheState> cached = cacheOf(dl, 1);
    s.ctx.update(0.5);
    const wb::DrawList& next = s.ctx.paintWindow(*s.win);
    REQUIRE(next.layers.size() == dl.layers.size());
    const EffectPlan steady = planOf(next, 640, 400, cached, 1);
    CHECK(count(steady, Kind::LayerContent) == 0);
    // The spread results are cached with their layers: only the backdrop runs.
    CHECK(steady.passes.size() == 3);
    CHECK(count(steady, Kind::Capture) == 1);

    // One glow's content re-renders: its spread re-runs with it, and nothing else.
    std::vector<LayerCacheState> stale = cached;
    std::size_t glow = 0;
    while (next.layers[glow].fx.spread == 0xff || isBackdropEntry(next, glow)) ++glow;
    stale[glow].hash ^= 1;
    const EffectPlan one = planOf(next, 640, 400, stale, 1);
    CHECK(one.passes.size() == 1 + 2 + 3);
    CHECK(count(one, Kind::LayerContent) == 1);
    CHECK(count(one, Kind::BlurH) == 1 + 1);
    for (const EffectPass& e : one.passes)
        if (e.kind != Kind::Capture && e.layer != glow) CHECK(isBackdropEntry(next, e.layer));
}

TEST_CASE("planEffects reuses its output") {
    ReferenceScreen s;
    s.ctx.update(0);
    const wb::DrawList& dl = s.ctx.paintWindow(*s.win);
    EffectPlan p;
    wb::detail::planEffects(dl, 640, 400, {}, {}, p);
    REQUIRE_FALSE(p.passes.empty());
    const std::size_t passCapacity = p.passes.capacity(), flagCapacity = p.layerNeedsRender.capacity();
    const EffectPass* passData = p.passes.data();
    const std::uint8_t* flagData = p.layerNeedsRender.data();
    const std::vector<EffectPass> passes = p.passes;
    const std::vector<std::uint8_t> flags = p.layerNeedsRender;
    wb::detail::planEffects(dl, 640, 400, {}, {}, p);
    CHECK(p.passes.capacity() == passCapacity);
    CHECK(p.layerNeedsRender.capacity() == flagCapacity);
    CHECK(p.passes.data() == passData);
    CHECK(p.layerNeedsRender.data() == flagData);
    REQUIRE(p.passes.size() == passes.size());
    for (std::size_t i = 0; i < passes.size(); ++i) {
        CHECK(p.passes[i].kind == passes[i].kind);
        CHECK(p.passes[i].layer == passes[i].layer);
        CHECK(p.passes[i].target == passes[i].target);
        CHECK(p.passes[i].src == passes[i].src);
        CHECK(p.passes[i].dst == passes[i].dst);
        CHECK(p.passes[i].radiusPx == passes[i].radiusPx);
    }
    CHECK(p.layerNeedsRender == flags);
    // An empty list clears it and keeps the capacity.
    wb::detail::planEffects(wb::DrawList{}, 640, 400, {}, {}, p);
    CHECK(p.passes.empty());
    CHECK_FALSE(p.any);
    CHECK(p.passes.capacity() == passCapacity);
}

TEST_CASE("a cached spread result plans no spread pass until its kind or radius changes") {
    wb::DrawList dl;
    dl.layers = {layerAt({10, 10, 80, 60})};
    dl.layers[0].fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::Glow);
    dl.layers[0].fx.spreadFx = {.kind = wb::SpreadKind::Glow, .radius = 12};
    dl.commands = {composite(wb::Effect::Layer, 1)};
    std::vector<LayerCacheState> cached = cacheOf(dl, 1);
    CHECK(cached[0].spreadKind == static_cast<std::uint8_t>(wb::SpreadKind::Glow));
    CHECK(cached[0].spreadRadiusPx == 12);
    CHECK(planOf(dl, 300, 200, cached, 1).passes.empty());

    SUBCASE("colour, strength and offset are applied at composite") {
        dl.layers[0].fx.spreadFx.color = {1, 2, 3, 4};
        dl.layers[0].fx.spreadFx.strength = 3;
        dl.layers[0].fx.spreadFx.offset = {5, 6};
        CHECK(planOf(dl, 300, 200, cached, 1).passes.empty());
    }
    SUBCASE("a changed radius re-runs the spread only") {
        dl.layers[0].fx.spreadFx.radius = 13;
        const EffectPlan p = planOf(dl, 300, 200, cached, 1);
        REQUIRE(p.passes.size() == 2);
        CHECK(p.passes[0].kind == Kind::BlurH);
        CHECK(p.passes[1].kind == Kind::BlurV);
        CHECK(p.layerNeedsRender == std::vector<std::uint8_t>{0});
    }
    SUBCASE("a radius beyond the cap matches the capped cache") {
        dl.layers[0].fx.spreadFx.radius = 500;
        cached = cacheOf(dl, 1);
        CHECK(cached[0].spreadRadiusPx == wb::detail::kMaxBlurRadiusPx);
        dl.layers[0].fx.spreadFx.radius = 600;
        CHECK(planOf(dl, 300, 200, cached, 1).passes.empty());
    }
    SUBCASE("a changed kind re-runs the spread only") {
        dl.layers[0].fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::Outline);
        dl.layers[0].fx.spreadFx.kind = wb::SpreadKind::Outline;
        const EffectPlan p = planOf(dl, 300, 200, cached, 1);
        REQUIRE(p.passes.size() == 2);  // a 12 px outline dilates in two 8 px passes
        CHECK(p.passes[0].kind == Kind::Dilate);
        CHECK(p.passes[1].kind == Kind::Dilate);
        CHECK(p.layerNeedsRender == std::vector<std::uint8_t>{0});
    }
    SUBCASE("a re-rendered layer re-runs its spread") {
        cached[0].hash ^= 1;
        const EffectPlan p = planOf(dl, 300, 200, cached, 1);
        REQUIRE(p.passes.size() == 3);
        CHECK(p.passes[0].kind == Kind::LayerContent);
        CHECK(p.passes[1].kind == Kind::BlurH);
        CHECK(p.passes[2].kind == Kind::BlurV);
    }
}

TEST_CASE("a layer whose parent is a cache hit plans nothing") {
    // child (inside parent, which is inside grand), parent, grand; child has a glow.
    wb::DrawList dl;
    dl.layers = {layerAt({20, 20, 20, 20}, 1, 2), layerAt({10, 10, 50, 50}, 2, 3), layerAt({0, 0, 80, 80}, 3)};
    dl.layers[0].fx.spread = static_cast<std::uint8_t>(wb::SpreadKind::Glow);
    dl.layers[0].fx.spreadFx = {.kind = wb::SpreadKind::Glow, .radius = 4};
    dl.commands = {composite(wb::Effect::Layer, 1, 2), composite(wb::Effect::Layer, 2, 3),
                   composite(wb::Effect::Layer, 3)};
    std::vector<LayerCacheState> cached = cacheOf(dl, 1, false);
    cached[0] = {};  // the child is not cached
    SUBCASE("the parent is cached") {
        const EffectPlan p = planOf(dl, 300, 200, cached, 1);
        CHECK(p.passes.empty());
        CHECK(p.layerNeedsRender == std::vector<std::uint8_t>{0, 0, 0});
    }
    SUBCASE("the grandparent is cached") {
        cached[1] = {};
        const EffectPlan p = planOf(dl, 300, 200, cached, 1);
        CHECK(p.passes.empty());
    }
    SUBCASE("every ancestor renders") {
        cached[1] = {};
        cached[2] = {};
        const EffectPlan p = planOf(dl, 300, 200, cached, 1);
        REQUIRE(p.passes.size() == 5);
        CHECK(p.passes[0].layer == 0);
        CHECK(p.passes[1].kind == Kind::BlurH);
        CHECK(p.passes[3].layer == 1);
        CHECK(p.passes[4].layer == 2);
        CHECK(p.layerNeedsRender == std::vector<std::uint8_t>{1, 1, 1});
    }
}

TEST_CASE("a backdrop with radius 0 plans only its Capture") {
    wb::DrawList dl;
    dl.layers = {backdropAt({40, 60, 100, 50}, 0)};
    dl.commands = {composite(wb::Effect::Backdrop, 1)};
    const EffectPlan p = planOf(dl, 300, 200);
    REQUIRE(p.passes.size() == 1);
    CHECK(p.passes[0].kind == Kind::Capture);
    CHECK(p.passes[0].dst == wb::detail::kSlotBackdrop);
    CHECK(p.passes[0].target == wb::IRect{40, 60, 100, 50});
}

TEST_CASE("captureCommands lists the earlier window commands of a window-level backdrop") {
    wb::DrawList dl;
    dl.layers = {layerAt({0, 0, 10, 10}), backdropAt({0, 0, 50, 50}, 4), backdropAt({50, 50, 50, 50}, 4)};
    wb::DrawCmd window = composite(wb::Effect::Solid, 0);
    wb::DrawCmd inLayer = composite(wb::Effect::Solid, 0, 1);
    dl.commands = {window, inLayer, composite(wb::Effect::Layer, 1), composite(wb::Effect::Backdrop, 2), window,
                   composite(wb::Effect::Backdrop, 3), window};
    std::vector<std::uint32_t> out{99};
    wb::detail::captureCommands(dl, 5, out);
    CHECK(out == std::vector<std::uint32_t>{0, 2, 4});
    wb::detail::captureCommands(dl, 3, out);
    CHECK(out == std::vector<std::uint32_t>{0, 2});
    // Not a Backdrop command, or out of range: nothing.
    wb::detail::captureCommands(dl, 4, out);
    CHECK(out.empty());
    wb::detail::captureCommands(dl, 70, out);
    CHECK(out.empty());
}

TEST_CASE("captureCommands of a nested backdrop includes its ancestors' earlier content") {
    // Layers: S (window), T (inside outer), the backdrop (inside inner), inner (inside outer),
    // outer (window).
    wb::DrawList dl;
    dl.layers = {layerAt({0, 0, 10, 10}), layerAt({0, 0, 10, 10}, 1, 5), backdropAt({20, 20, 30, 30}, 4, 4),
                 layerAt({10, 10, 60, 60}, 1, 5), layerAt({0, 0, 100, 100})};
    auto solid = [](std::uint16_t owner) { return composite(wb::Effect::Solid, 0, owner); };
    dl.commands = {
        solid(0),                                 // 0: window
        solid(1),                                 // 1: S content
        composite(wb::Effect::Layer, 1),          // 2: S composite
        solid(5),                                 // 3: outer background
        solid(2),                                 // 4: T content
        composite(wb::Effect::Layer, 2, 5),       // 5: T composite, in outer
        solid(4),                                 // 6: inner background
        composite(wb::Effect::Backdrop, 3, 4),    // 7: the backdrop
        solid(4),                                 // 8: inner, after
        composite(wb::Effect::Layer, 4, 5),       // 9: inner composite
        composite(wb::Effect::Layer, 5),          // 10: outer composite
        solid(0),                                 // 11: window, after
    };
    std::vector<std::uint32_t> out;
    out.reserve(32);
    const std::uint32_t* data = out.data();
    wb::detail::captureCommands(dl, 7, out);
    CHECK(out == std::vector<std::uint32_t>{0, 2, 3, 5, 6});
    CHECK(out.data() == data);
}
