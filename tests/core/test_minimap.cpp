#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/minimap.hpp"
#include "widgetbox/theme.hpp"

using doctest::Approx;

namespace {

constexpr auto kMapTex = static_cast<wb::TextureId>(40);
constexpr auto kIconTex = static_cast<wb::TextureId>(41);
constexpr wb::Color kMarkerRed{250, 10, 20, 255};
constexpr wb::Color kPlayerBlue{10, 20, 250, 255};
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

// A 100x100 Minimap with padding 0 (filling a 100x100 window) of map kMapTex over world
// (0, 0, 1000, 1000), centred on (500, 500) at heading 0, range 100: 100 world units span the
// 50-unit radius. The part colours are distinct so the tests can find them.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::Minimap& map;

    explicit Fixture(wb::Size size = {100, 100}, float padding = 0)
        : win(makeWindow(ctx, size, padding)), canvas(win.root().add<wb::Canvas>()), map(canvas.add<wb::Minimap>()) {
        map.layout().anchors = {0, 0, 1, 1};
        map.setMap(kMapTex, {0, 0, 1000, 1000}).setView({500, 500}, 0).setRange(100);
        ctx.update(0);
    }
    static wb::Window& makeWindow(wb::Context& c, wb::Size size, float padding) {
        auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
        t->rule({"Minimap"}, {.background = wb::Color{0, 0, 0, 0},
                              .border = wb::Color{0, 0, 0, 0},
                              .borderWidth = 0.f,
                              .padding = wb::Insets::all(padding)});
        t->rule({"Minimap", "", {}, "marker"}, {.background = kMarkerRed});
        t->rule({"Minimap", "", {}, "player"}, {.background = kPlayerBlue});
        c.setTheme(t);
        return c.createWindow({.size = size});
    }
    const wb::DrawList& paint() {
        ctx.update(0);
        return ctx.paintWindow(win);
    }
};

// The polygon points of the imagePolygon calls drawing `tex`: each call emits n inset solid
// vertices, then n fringe vertices pushed out by the same half pixel, so a point is the midpoint
// of its pair, and its uv is the fringe vertex's (the edge point's own). One entry per command (each test draws one polygon per texture).
struct PolyPoint {
    wb::Vec2 pos, uv;
};
std::vector<std::vector<PolyPoint>> polygons(const wb::DrawList& dl, wb::TextureId tex) {
    std::vector<std::vector<PolyPoint>> out;
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.texture != tex || c.indexCount == 0) continue;
        std::uint32_t lo = std::numeric_limits<std::uint32_t>::max(), hi = 0;
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            lo = std::min(lo, dl.indices[c.indexOffset + i]);
            hi = std::max(hi, dl.indices[c.indexOffset + i]);
        }
        const std::uint32_t n = (hi - lo + 1) / 2;
        auto& poly = out.emplace_back();
        for (std::uint32_t i = 0; i < n; ++i) {
            const wb::Vertex& a = dl.vertices[lo + i];
            const wb::Vertex& b = dl.vertices[lo + n + i];
            poly.push_back({{(a.pos.x + b.pos.x) * 0.5f, (a.pos.y + b.pos.y) * 0.5f}, b.uv});
        }
    }
    return out;
}

bool drawsTexture(const wb::DrawList& dl, wb::TextureId tex) {
    return std::ranges::any_of(dl.commands, [tex](const wb::DrawCmd& c) { return c.texture == tex && c.indexCount; });
}

// The vertices drawing `tex` (in index order of first use), their centre.
wb::Vec2 centreOf(const wb::DrawList& dl, wb::TextureId tex) {
    float sx = 0, sy = 0;
    int n = 0;
    for (const wb::DrawCmd& c : dl.commands) {
        if (c.texture != tex) continue;
        for (std::uint32_t i = 0; i < c.indexCount; ++i) {
            const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
            sx += v.pos.x;
            sy += v.pos.y;
            ++n;
        }
    }
    return n ? wb::Vec2{sx / static_cast<float>(n), sy / static_cast<float>(n)} : wb::Vec2{kNaN, kNaN};
}

// The first vertex index painted in `c` (solid), or -1.
long firstVertexOf(const wb::DrawList& dl, wb::Color c) {
    for (std::size_t i = 0; i < dl.vertices.size(); ++i)
        if (dl.vertices[i].color == c.packABGR()) return static_cast<long>(i);
    return -1;
}

// The bounding-box centre of the solid vertices painted in `c`.
wb::Vec2 boxCentreOf(const wb::DrawList& dl, wb::Color c) {
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (const wb::Vertex& v : dl.vertices) {
        if (v.color != c.packABGR()) continue;
        x0 = std::min(x0, v.pos.x);
        y0 = std::min(y0, v.pos.y);
        x1 = std::max(x1, v.pos.x);
        y1 = std::max(y1, v.pos.y);
    }
    return {(x0 + x1) * 0.5f, (y0 + y1) * 0.5f};
}

bool allFinite(const wb::DrawList& dl) {
    return std::ranges::all_of(dl.vertices, [](const wb::Vertex& v) {
        return std::isfinite(v.pos.x) && std::isfinite(v.pos.y) && std::isfinite(v.uv.x) && std::isfinite(v.uv.y);
    });
}

void checkAt(wb::Vec2 got, wb::Vec2 want) {
    CHECK(got.x == Approx(want.x).epsilon(1e-4));
    CHECK(got.y == Approx(want.y).epsilon(1e-4));
}

}  // namespace

TEST_CASE("worldToLocal follows heading and rotation") {
    Fixture f;
    REQUIRE(f.map.bounds().w == 100);
    REQUIRE(f.map.bounds().h == 100);
    // Heading 0: north is up, and 100 world units are the 50-unit radius.
    checkAt(f.map.worldToLocal({500, 400}), {50, 0});
    checkAt(f.map.worldToLocal({500, 450}), {50, 25});
    checkAt(f.map.worldToLocal({500, 500}), {50, 50});
    checkAt(f.map.worldToLocal({600, 500}), {100, 50});
    // Heading 90 (east) with rotation: east is up.
    f.map.setView({500, 500}, 90);
    checkAt(f.map.worldToLocal({600, 500}), {50, 0});
    checkAt(f.map.worldToLocal({500, 400}), {0, 50});  // north is to the left
    // Without rotation north stays up.
    f.map.setRotateWithHeading(false);
    checkAt(f.map.worldToLocal({600, 500}), {100, 50});
}

TEST_CASE("the map polygon is the circle clipped to the map") {
    Fixture f;
    f.map.setView({500, 500}, 30);
    const auto polys = polygons(f.paint(), kMapTex);
    REQUIRE(polys.size() == 1);
    // A 50-unit radius at scale 1: ceil(2 pi 50 / 6) = 53 segments.
    CHECK(polys[0].size() == 53);
    for (const PolyPoint& v : polys[0]) {
        CHECK(std::hypot(v.pos.x - 50, v.pos.y - 50) <= 50.5f);
        const wb::Vec2 world{v.uv.x * 1000, v.uv.y * 1000};
        const wb::Vec2 back = f.map.worldToLocal(world);
        CHECK(std::fabs(back.x - v.pos.x) < 1e-3f);
        CHECK(std::fabs(back.y - v.pos.y) < 1e-3f);
    }
}

TEST_CASE("near the map edge the polygon is clipped") {
    Fixture f;
    f.map.setView({20, 500}, 0);
    const auto polys = polygons(f.paint(), kMapTex);
    REQUIRE(polys.size() == 1);
    float minU = 1;
    for (const PolyPoint& v : polys[0]) {
        CHECK(v.uv.x >= -1e-6f);
        minU = std::min(minU, v.uv.x);
        // The map's west edge (world x 0) is 20 world units, 10 layout units, left of the centre.
        CHECK(v.pos.x >= 40 - 1e-3f);
    }
    CHECK(minU == Approx(0).epsilon(1e-6));
    // Rotated, the edge is still respected.
    f.map.setView({20, 500}, 37);
    const auto mapPolys1 = polygons(f.paint(), kMapTex);
    for (const PolyPoint& v : mapPolys1.at(0)) CHECK(v.uv.x >= -1e-6f);
}

TEST_CASE("markers clamp to the edge or are skipped") {
    Fixture f;
    const wb::MarkerId id = f.map.addMarker({.world{500, 300}, .icon = kIconTex});
    CHECK(static_cast<std::uint32_t>(id) == 1);
    CHECK(f.map.markerCount() == 1);
    // 200 world units north is outside: clamped to radius 50 - 4 toward up.
    checkAt(centreOf(f.paint(), kIconTex), {50, 4});
    // Rotated to heading 90, north is to the left.
    f.map.setView({500, 500}, 90);
    checkAt(centreOf(f.paint(), kIconTex), {4, 50});
    // Not clamped, it is not drawn.
    REQUIRE(f.map.setMarker(id, {.world{500, 300}, .icon = kIconTex, .clampToEdge = false}));
    CHECK_FALSE(drawsTexture(f.paint(), kIconTex));
    // Inside, it is drawn at its point either way.
    REQUIRE(f.map.moveMarker(id, {460, 500}));
    checkAt(centreOf(f.paint(), kIconTex), {50, 70});  // west is down at heading 90
    // A dot (no icon) clamps too, in the part's colour; a larger one is inset by half its size.
    f.map.setView({500, 500}, 0);
    REQUIRE(f.map.setMarker(id, {.world{500, 300}, .size{12, 12}}));
    const wb::DrawList& dl = f.paint();
    CHECK_FALSE(drawsTexture(dl, kIconTex));
    REQUIRE(firstVertexOf(dl, kMarkerRed) >= 0);
    const wb::Vec2 dot = boxCentreOf(dl, kMarkerRed);
    CHECK(dot.x == Approx(50).epsilon(1e-3));
    CHECK(dot.y == Approx(6).epsilon(1e-3));
    // Unknown ids are refused; ids are not reused.
    CHECK_FALSE(f.map.moveMarker(static_cast<wb::MarkerId>(99), {0, 0}));
    CHECK(f.map.removeMarker(id));
    CHECK_FALSE(f.map.removeMarker(id));
    CHECK(f.map.markerCount() == 0);
    CHECK(static_cast<std::uint32_t>(f.map.addMarker({})) == 2);
    f.map.clearMarkers();
    CHECK(f.map.markerCount() == 0);
    CHECK(static_cast<std::uint32_t>(f.map.addMarker({})) == 3);
}

TEST_CASE("a centre marker sits under the player arrow") {
    Fixture f;
    f.map.addMarker({.world{500, 500}});
    const wb::DrawList& dl = f.paint();
    const long marker = firstVertexOf(dl, kMarkerRed), player = firstVertexOf(dl, kPlayerBlue);
    REQUIRE(marker >= 0);
    REQUIRE(player >= 0);
    CHECK(marker < player);
    const wb::Vec2 dot = boxCentreOf(dl, kMarkerRed);
    CHECK(dot.x == Approx(50).epsilon(1e-3));
    CHECK(dot.y == Approx(50).epsilon(1e-3));
    // The player triangle: 12 x 14 around the centre, pointing up.
    float y0 = 1e9f, y1 = -1e9f, x0 = 1e9f, x1 = -1e9f;
    for (const wb::Vertex& v : dl.vertices) {
        if (v.color != kPlayerBlue.packABGR()) continue;
        x0 = std::min(x0, v.pos.x);
        x1 = std::max(x1, v.pos.x);
        y0 = std::min(y0, v.pos.y);
        y1 = std::max(y1, v.pos.y);
    }
    // The solid vertices sit inside the anti-aliased fringe, so the extent is a little smaller.
    CHECK(std::fabs(x1 - x0 - 12) < 2);
    CHECK(std::fabs(y1 - y0 - 14) < 2);
    CHECK(y1 - y0 > x1 - x0);
    CHECK((x0 + x1) * 0.5f == Approx(50).epsilon(1e-3));
    // Without rotation the arrow turns to the heading: at 90 it is 14 wide and 12 tall.
    f.map.setRotateWithHeading(false).setView({500, 500}, 90);
    y0 = 1e9f, y1 = -1e9f, x0 = 1e9f, x1 = -1e9f;
    for (const wb::Vertex& v : f.paint().vertices) {
        if (v.color != kPlayerBlue.packABGR()) continue;
        x0 = std::min(x0, v.pos.x);
        x1 = std::max(x1, v.pos.x);
        y0 = std::min(y0, v.pos.y);
        y1 = std::max(y1, v.pos.y);
    }
    CHECK(std::fabs(x1 - x0 - 14) < 2);
    CHECK(std::fabs(y1 - y0 - 12) < 2);
    CHECK(x1 - x0 > y1 - y0);
}

TEST_CASE("invalid range and heading keep the last good value") {
    Fixture f;
    f.map.setRange(50);
    f.map.setRange(0);
    f.map.setRange(kNaN);
    f.map.setRange(-3);
    f.map.setRange(std::numeric_limits<float>::infinity());
    CHECK(f.map.range() == 50);
    checkAt(f.map.worldToLocal({500, 450}), {50, 0});
    f.map.setView({500, 500}, 45);
    f.map.setView({kNaN, 0}, kNaN);
    CHECK(f.map.heading() == 45);
    CHECK(f.map.center().x == 500);
    CHECK(f.map.center().y == 500);
    // A good centre with a NaN heading moves the centre only.
    f.map.setView({600, 500}, kNaN);
    CHECK(f.map.heading() == 45);
    CHECK(f.map.center().x == 600);
    const wb::DrawList& dl = f.paint();
    CHECK(allFinite(dl));
    CHECK(drawsTexture(dl, kMapTex));
}

TEST_CASE("no map draws background and markers only") {
    Fixture f;
    f.map.addMarker({.world{520, 500}, .icon = kIconTex});
    f.map.setMap(wb::TextureId::Invalid, {0, 0, 1000, 1000});
    const wb::DrawList& dl = f.paint();
    CHECK(f.map.map() == wb::TextureId::Invalid);
    CHECK_FALSE(drawsTexture(dl, kMapTex));
    CHECK(drawsTexture(dl, kIconTex));
    CHECK(firstVertexOf(dl, kPlayerBlue) >= 0);
    // Bounds of no area mean no map too.
    f.map.setMap(kMapTex, {0, 0, 0, 1000});
    CHECK_FALSE(drawsTexture(f.paint(), kMapTex));
    f.map.setMap(kMapTex, {0, 0, 1000, 1000});
    CHECK(drawsTexture(f.paint(), kMapTex));
}

TEST_CASE("Rect shape clips to the content box") {
    Fixture f;
    f.map.setShape(wb::MinimapShape::Rect).setView({500, 500}, 30);
    const auto polys = polygons(f.paint(), kMapTex);
    REQUIRE(polys.size() == 1);
    REQUIRE(polys[0].size() == 4);
    for (const PolyPoint& v : polys[0]) {
        CHECK((v.pos.x == Approx(0).epsilon(1e-4) || v.pos.x == Approx(100).epsilon(1e-4)));
        CHECK((v.pos.y == Approx(0).epsilon(1e-4) || v.pos.y == Approx(100).epsilon(1e-4)));
        const wb::Vec2 back = f.map.worldToLocal({v.uv.x * 1000, v.uv.y * 1000});
        CHECK(std::fabs(back.x - v.pos.x) < 1e-3f);
        CHECK(std::fabs(back.y - v.pos.y) < 1e-3f);
    }
    // A marker beyond a corner's diagonal clamps onto the box inset by half its size.
    f.map.setView({500, 500}, 0);
    f.map.addMarker({.world{700, 500}, .icon = kIconTex});
    checkAt(centreOf(f.paint(), kIconTex), {96, 50});
    f.map.setMarker(static_cast<wb::MarkerId>(1), {.world{900, 700}, .icon = kIconTex});
    // (250, 150) from the centre... along the ray: x reaches 46 first, at y 50 + 46 * 0.5.
    checkAt(centreOf(f.paint(), kIconTex), {96, 73});
}

TEST_CASE("moving markers repaints only") {
    Fixture f;
    const wb::MarkerId id = f.map.addMarker({.world{500, 500}, .icon = kIconTex});
    f.paint();
    const std::uint64_t before = wb::test::measureCalls();
    for (int i = 0; i < 60; ++i) {
        REQUIRE(f.map.moveMarker(id, {500.f + static_cast<float>(i), 500}));
        f.map.setView({500, 500}, static_cast<float>(i));
        f.paint();
    }
    CHECK(wb::test::measureCalls() == before);
    // The last move shows.
    const wb::Vec2 at = f.map.worldToLocal({559, 500});
    checkAt(centreOf(f.paint(), kIconTex), at);
}

TEST_CASE("a minimap too small for its padding draws no NaN") {
    Fixture f({1, 1}, 4);
    f.map.addMarker({.world{500, 500}});
    f.map.addMarker({.world{900, 900}, .icon = kIconTex});
    const wb::DrawList& dl = f.paint();
    CHECK(allFinite(dl));
    CHECK_FALSE(drawsTexture(dl, kMapTex));
    const wb::Vec2 c = f.map.worldToLocal({0, 0});
    CHECK(std::isfinite(c.x));
    CHECK(std::isfinite(c.y));
}

TEST_CASE("the minimap measures 160 square plus the padding and names its parts") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& row = win.root().add<wb::Row>();
    auto& map = row.add<wb::Minimap>();
    ctx.update(0);
    CHECK(map.measure({400, 300}).w == 168);
    CHECK(map.measure({400, 300}).h == 168);
    CHECK(map.typeName() == "Minimap");
    CHECK(map.role() == wb::Role::Image);
    const auto parts = wb::TestAccess::styleParts(map);
    REQUIRE(parts.size() == 2);
    CHECK(parts[0] == "player");
    CHECK(parts[1] == "marker");
    // The built-in theme: a $surface disc with a $border ring (round in Circle shape).
    CHECK(map.style().borderWidth == 1);
    CHECK(map.style().padding.left == 4);
}

namespace {
constexpr wb::Color kBackground{30, 200, 40, 255};
constexpr wb::Color kBorder{200, 40, 190, 255};

// A 100x100 minimap (no map) whose background and border have distinct colours and the given
// style radius.
struct LookFixture {
    wb::Context ctx;
    wb::Window* win = nullptr;
    wb::Minimap* map = nullptr;
    explicit LookFixture(float radius) {
        auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
        t->rule({"Minimap"}, {.background = kBackground, .border = kBorder, .borderWidth = 2.f,
                              .radius = radius, .padding = wb::Insets::all(0)});
        ctx.setTheme(t);
        win = &ctx.createWindow({.size{100, 100}});
        map = &win->root().add<wb::Canvas>().add<wb::Minimap>();
        map->layout().anchors = {0, 0, 1, 1};
        ctx.update(0);
    }
    // The least distance from a box corner to a vertex in `c`, and whether any vertex is in it.
    float cornerGap(wb::Color c) {
        ctx.update(0);
        const wb::DrawList& dl = ctx.paintWindow(*win);
        float gap = 1e9f;
        for (const wb::Vertex& v : dl.vertices) {
            if (v.color != c.packABGR()) continue;
            for (const wb::Vec2 k : {wb::Vec2{0, 0}, wb::Vec2{100, 0}, wb::Vec2{100, 100}, wb::Vec2{0, 100}})
                gap = std::min(gap, std::hypot(v.pos.x - k.x, v.pos.y - k.y));
        }
        return gap;
    }
};
}  // namespace

TEST_CASE("a Circle minimap paints a round background and border whatever its tag and radius") {
    for (const char* tag : {"", "mine", "rect"}) {
        CAPTURE(tag);
        LookFixture f(0);  // a square style radius is ignored in Circle shape
        f.map->setTag(tag);
        // The disc of radius 50 comes no closer to a corner than 50 * (sqrt 2 - 1), about 20.7.
        CHECK(f.cornerGap(kBackground) > 19);
        CHECK(f.cornerGap(kBackground) < 1e8f);
        CHECK(f.cornerGap(kBorder) > 19);
        CHECK(f.cornerGap(kBorder) < 1e8f);
    }
}

TEST_CASE("a Rect minimap paints its box with the style radius") {
    for (const char* tag : {"", "mine"}) {
        CAPTURE(tag);
        LookFixture f(6);
        f.map->setTag(tag);
        f.map->setShape(wb::MinimapShape::Rect);
        // Corners of radius 6 come within 6 * (sqrt 2 - 1) + a fringe of the box corner.
        const float gap = f.cornerGap(kBackground);
        CHECK(gap > 1.5f);
        CHECK(gap < 4);
        LookFixture sharp(0);
        sharp.map->setShape(wb::MinimapShape::Rect);
        CHECK(sharp.cornerGap(kBackground) < 1.f);
    }
}

TEST_CASE("setShape never touches the widget's tag") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& map = win.root().add<wb::Row>().add<wb::Minimap>();
    ctx.update(0);
    map.setShape(wb::MinimapShape::Rect);
    CHECK(map.tag().empty());
    map.setShape(wb::MinimapShape::Circle);
    CHECK(map.tag().empty());
    for (const char* tag : {"mine", "rect"}) {
        map.setTag(tag);
        map.setShape(wb::MinimapShape::Rect);
        CHECK(map.tag() == tag);
        map.setShape(wb::MinimapShape::Circle);
        CHECK(map.tag() == tag);
    }
    // The built-in Minimap rule has the ordinary corner radius in either shape.
    map.setTag("");
    ctx.update(0);
    CHECK(map.style().radius == ctx.theme().tokens().radiusMd);
    map.setShape(wb::MinimapShape::Rect);
    ctx.update(0);
    CHECK(map.style().radius == ctx.theme().tokens().radiusMd);
}

TEST_CASE("worldToLocal matches the painted marker with an offset and padding") {
    Fixture f({300, 200}, 6);
    // At (70, 40), 112 x 112: the content box is (76, 46, 100, 100), centred on (126, 96).
    f.map.layout().anchors = {0, 0, 0, 0};
    f.map.layout().offsets = {70, 40, 70 + 112, 40 + 112};
    f.map.setView({500, 500}, 25);
    f.map.addMarker({.world{530, 470}, .icon = kIconTex});
    const wb::DrawList& dl = f.paint();
    REQUIRE(f.map.bounds().x == 70);
    REQUIRE(f.map.bounds().y == 40);
    REQUIRE(f.map.bounds().w == 112);
    checkAt(f.map.worldToLocal({500, 500}), {126, 96});
    // The window is the map's parent frame here (the canvas fills it at the origin).
    REQUIRE(f.canvas.bounds().x == 0);
    checkAt(centreOf(dl, kIconTex), f.map.worldToLocal({530, 470}));
    const auto mapPolys2 = polygons(dl, kMapTex);
    for (const PolyPoint& v : mapPolys2.at(0)) {
        CHECK(std::hypot(v.pos.x - 126, v.pos.y - 96) <= 50.5f);
        const wb::Vec2 back = f.map.worldToLocal({v.uv.x * 1000, v.uv.y * 1000});
        CHECK(std::fabs(back.x - v.pos.x) < 1e-3f);
        CHECK(std::fabs(back.y - v.pos.y) < 1e-3f);
    }
}

TEST_CASE("the circle's segment count is clamped to 24 and 128") {
    {
        Fixture f({30, 30});  // radius 15: ceil(2 pi 15 / 6) = 16, raised to 24
        const auto polys = polygons(f.paint(), kMapTex);
        REQUIRE(polys.size() == 1);
        CHECK(polys[0].size() == 24);
    }
    {
        Fixture f({600, 600});  // radius 300: 315, lowered to 128
        const auto polys = polygons(f.paint(), kMapTex);
        REQUIRE(polys.size() == 1);
        CHECK(polys[0].size() == 128);
    }
}

TEST_CASE("a Rect minimap near the map edge is clipped") {
    Fixture f;
    f.map.setShape(wb::MinimapShape::Rect).setView({20, 500}, 0);
    const auto polys = polygons(f.paint(), kMapTex);
    REQUIRE(polys.size() == 1);
    CHECK(polys[0].size() == 4);
    float minX = 1e9f;
    for (const PolyPoint& v : polys[0]) {
        CHECK(v.uv.x >= -1e-6f);
        CHECK(v.pos.x >= 40 - 1e-3f);
        minX = std::min(minX, v.pos.x);
    }
    CHECK(minX == Approx(40).epsilon(1e-4));
    f.map.setView({20, 500}, 37);
    const auto mapPolys3 = polygons(f.paint(), kMapTex);
    for (const PolyPoint& v : mapPolys3.at(0)) {
        CHECK(v.uv.x >= -1e-6f);
        CHECK(v.pos.x >= -1e-3f);
        CHECK(v.pos.x <= 100 + 1e-3f);
    }
}

TEST_CASE("a huge map is still drawn") {
    Fixture f;
    f.map.setMap(kMapTex, {-1e20f, -1e20f, 2e20f, 2e20f}).setView({500, 500}, 30);
    const wb::DrawList& dl = f.paint();
    CHECK(allFinite(dl));
    const auto polys = polygons(dl, kMapTex);
    REQUIRE(polys.size() == 1);
    CHECK(polys[0].size() == 53);  // the whole circle
    for (const PolyPoint& v : polys[0]) {
        CHECK(v.uv.x == Approx(0.5).epsilon(1e-6));
        CHECK(v.uv.y == Approx(0.5).epsilon(1e-6));
    }
    // A big but not absurd map keeps exact uvs.
    f.map.setMap(kMapTex, {-1e6f, -1e6f, 2e6f, 2e6f});
    const auto mapPolys4 = polygons(f.paint(), kMapTex);
    for (const PolyPoint& v : mapPolys4.at(0)) {
        const wb::Vec2 back = f.map.worldToLocal({-1e6f + v.uv.x * 2e6f, -1e6f + v.uv.y * 2e6f});
        CHECK(std::fabs(back.x - v.pos.x) < 0.05f);
        CHECK(std::fabs(back.y - v.pos.y) < 0.05f);
    }
}

namespace {
struct FocusableMinimap : wb::Minimap {
    bool focusable() const override { return true; }
};
}  // namespace

TEST_CASE("a focusable Circle minimap paints a focus ring") {
    // The commands of one paint as (effect, clip) pairs; focused paints show the ring.
    using Cmds = std::vector<std::pair<wb::Effect, wb::Rect>>;
    const auto paintWith = [](wb::MinimapShape shape, bool focused) {
        wb::Context ctx;
        wb::Window& win = Fixture::makeWindow(ctx, {100, 100}, 0);
        auto& map = win.root().add<wb::Canvas>().add<FocusableMinimap>();
        map.layout().anchors = {0, 0, 1, 1};
        map.setMap(kMapTex, {0, 0, 1000, 1000}).setView({500, 500}, 0).setRange(100).setShape(shape);
        ctx.update(0);
        if (focused) {
            map.focus();
            ctx.queueEvent(win.id(), wb::GamepadEvent{wb::GamepadButton::DPadDown, true});
            ctx.update(0);
            REQUIRE(map.hasFocus());
            REQUIRE(win.focusVisible());
        }
        Cmds out;
        for (const wb::DrawCmd& c : ctx.paintWindow(win).commands) out.emplace_back(c.effect, c.clip);
        return out;
    };
    const Cmds plain = paintWith(wb::MinimapShape::Circle, false);
    const Cmds circle = paintWith(wb::MinimapShape::Circle, true);
    const Cmds rect = paintWith(wb::MinimapShape::Rect, true);
    REQUIRE(!circle.empty());
    REQUIRE(!rect.empty());
    CHECK(circle.size() > plain.size());  // the ring adds a command
    CHECK(circle.back().first == rect.back().first);
    CHECK(circle.back().second == rect.back().second);
}
