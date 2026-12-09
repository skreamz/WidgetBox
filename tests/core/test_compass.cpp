#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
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

constexpr auto kIconTex = static_cast<wb::TextureId>(41);
constexpr wb::Color kTick{200, 10, 10, 255};
constexpr wb::Color kLabel{10, 200, 10, 255};
constexpr wb::Color kMarker{10, 10, 200, 255};
constexpr wb::Color kCentre{200, 200, 10, 255};
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr float kPerDegree = 240.f / 180.f;

// A 240x28 Compass with padding 0 (filling a 240x28 window): field of view 180, tick step 15.
// The part colours are distinct so the tests can find them.
struct Fixture {
    wb::Context ctx;
    wb::Window& win;
    wb::Canvas& canvas;
    wb::Compass& compass;

    explicit Fixture(wb::Size size = {240, 28}, float padding = 0)
        : win(makeWindow(ctx, size, padding)), canvas(win.root().add<wb::Canvas>()),
          compass(canvas.add<wb::Compass>()) {
        compass.layout().anchors = {0, 0, 1, 1};
        ctx.update(0);
    }
    static wb::Window& makeWindow(wb::Context& c, wb::Size size, float padding) {
        auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
        t->rule({"Compass"}, {.background = wb::Color{0, 0, 0, 0},
                              .border = wb::Color{0, 0, 0, 0},
                              .borderWidth = 0.f,
                              .padding = wb::Insets::all(padding)});
        t->rule({"Compass", "", {}, "tick"}, {.foreground = kTick});
        t->rule({"Compass", "", {}, "label"}, {.foreground = kLabel});
        t->rule({"Compass", "", {}, "marker"}, {.background = kMarker});
        t->rule({"Compass", "", {}, "center"}, {.foreground = kCentre});
        c.setTheme(t);
        return c.createWindow({.size = size});
    }
    const wb::DrawList& paint() {
        ctx.update(0);
        return ctx.paintWindow(win);
    }
};

// The axis-aligned quads (4 consecutive vertices) painted in `c`.
std::vector<wb::Rect> quads(const wb::DrawList& dl, wb::Color c) {
    std::vector<wb::Rect> out;
    const std::uint32_t want = c.packABGR();
    for (std::size_t i = 0; i + 3 < dl.vertices.size();) {
        if (dl.vertices[i].color != want) {
            ++i;
            continue;
        }
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (std::size_t j = i; j < i + 4; ++j) {
            x0 = std::min(x0, dl.vertices[j].pos.x);
            x1 = std::max(x1, dl.vertices[j].pos.x);
            y0 = std::min(y0, dl.vertices[j].pos.y);
            y1 = std::max(y1, dl.vertices[j].pos.y);
        }
        out.push_back({x0, y0, x1 - x0, y1 - y0});
        i += 4;
    }
    return out;
}

// The ticks' centre x positions, sorted.
std::vector<float> tickXs(const wb::DrawList& dl) {
    std::vector<float> xs;
    for (const wb::Rect& r : quads(dl, kTick)) xs.push_back(r.x + r.w * 0.5f);
    std::ranges::sort(xs);
    return xs;
}

// The horizontal centre of the ink drawn in the label colour (NaN when none).
float labelCentre(const wb::DrawList& dl) {
    float x0 = 1e9f, x1 = -1e9f;
    for (const wb::Rect& r : quads(dl, kLabel)) {
        x0 = std::min(x0, r.x);
        x1 = std::max(x1, r.x + r.w);
    }
    return x1 >= x0 ? (x0 + x1) * 0.5f : kNaN;
}

// The centre of the vertices drawing `tex`.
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

bool drawsTexture(const wb::DrawList& dl, wb::TextureId tex) {
    return std::ranges::any_of(dl.commands, [tex](const wb::DrawCmd& c) { return c.texture == tex && c.indexCount; });
}

bool allFinite(const wb::DrawList& dl) {
    return std::ranges::all_of(dl.vertices, [](const wb::Vertex& v) {
        return std::isfinite(v.pos.x) && std::isfinite(v.pos.y) && std::isfinite(v.uv.x) && std::isfinite(v.uv.y);
    });
}

// Only one label shows: `text` at bearing index i (0 N, 2 E, ...).
std::array<std::string, 8> only(std::size_t i, std::string text) {
    std::array<std::string, 8> l;
    l[i] = std::move(text);
    return l;
}

// The label's ink is centred on x, within the pixel snap of its glyphs.
bool nearLabel(const wb::DrawList& dl, float x) { return std::fabs(labelCentre(dl) - x) <= 1.f; }

bool hasTickAt(const std::vector<float>& xs, float x) {
    return std::ranges::any_of(xs, [x](float t) { return std::fabs(t - x) < 1e-3f; });
}

}  // namespace

TEST_CASE("bearing maps to x") {
    Fixture f;
    REQUIRE(f.compass.bounds().w == 240);
    f.compass.setLabels(only(0, "N"));
    CHECK(nearLabel(f.paint(), 120));
    f.compass.setLabels(only(2, "E"));
    // At the right edge: the label is clipped by the scissor, not moved.
    CHECK(nearLabel(f.paint(), 240));
    const std::vector<float> xs = tickXs(f.paint());
    CHECK(hasTickAt(xs, 120));  // north
    CHECK(hasTickAt(xs, 240));  // east
    CHECK(hasTickAt(xs, 0));    // west
    f.compass.setHeading(90);
    CHECK(f.compass.heading() == 90);
    CHECK(nearLabel(f.paint(), 120));
    CHECK(hasTickAt(tickXs(f.paint()), 120));
}

TEST_CASE("labels move continuously across north") {
    Fixture f;
    f.compass.setLabels(only(0, "N"));
    float lastTick = kNaN, lastLabel = kNaN;
    for (int i = 0; i <= 10; ++i) {
        const float h = static_cast<float>((355 + i) % 360);
        f.compass.setHeading(h);
        const wb::DrawList& dl = f.paint();
        // Heading 355 puts north 5 degrees right of centre.
        const float want = 120 + static_cast<float>(5 - i) * kPerDegree;
        // North's tick: the nearest to where it should be (the others are 15 degrees away).
        float tick = kNaN;
        for (const wb::Rect& r : quads(dl, kTick)) {
            const float x = r.x + r.w * 0.5f;
            if (std::fabs(x - want) < 5) tick = x;
        }
        REQUIRE(std::isfinite(tick));
        const float label = labelCentre(dl);
        REQUIRE(std::isfinite(label));
        CHECK(tick == Approx(want).epsilon(1e-5));
        CHECK(std::fabs(label - tick) <= 1.f);  // the glyphs snap to pixels
        if (i > 0) {
            CHECK(lastTick - tick == Approx(kPerDegree).epsilon(1e-4));
            CHECK(std::fabs(lastLabel - label - kPerDegree) <= 1.f);
        }
        lastTick = tick;
        lastLabel = label;
    }
}

TEST_CASE("ticks at the step with longer majors") {
    Fixture f;
    // No labels: every major is 70% of the height (a label caps its own; see below).
    f.compass.setLabels({});
    const std::vector<wb::Rect> ticks = quads(f.paint(), kTick);
    REQUIRE(ticks.size() == 13);
    for (const wb::Rect& r : ticks) {
        const float x = r.x + r.w * 0.5f;
        const float b = (x - 120) / kPerDegree;  // -90..90
        CHECK(std::fabs(b / 15 - std::round(b / 15)) < 1e-4f);
        CHECK(r.w == Approx(1));
        CHECK(r.y + r.h == Approx(28));  // rising from the bottom edge
        const bool major = std::fabs(b / 45 - std::round(b / 45)) < 1e-4f;
        CHECK(r.h == Approx(major ? 28 * 0.7f : 28 * 0.4f));
    }
    // A step of 30 within the 180 field: -90..90 by 30.
    f.compass.setTickStep(30);
    CHECK(quads(f.paint(), kTick).size() == 7);
    // The centre mark: 2 wide, the full height, at the centre.
    const std::vector<wb::Rect> centre = quads(f.paint(), kCentre);
    REQUIRE(centre.size() == 1);
    CHECK(centre[0].x == Approx(119));
    CHECK(centre[0].w == Approx(2));
    CHECK(centre[0].h == Approx(28));
}

TEST_CASE("a label sits above its major tick, which is capped under it") {
    Fixture f;
    f.compass.setLabels(only(0, "N"));
    const wb::DrawList& dl = f.paint();
    float inkTop = 1e9f, inkBottom = -1e9f;
    for (const wb::Rect& r : quads(dl, kLabel)) {
        inkTop = std::min(inkTop, r.y);
        inkBottom = std::max(inkBottom, r.y + r.h);
    }
    REQUIRE(inkBottom > inkTop);
    float northTop = kNaN, northEastH = kNaN;
    for (const wb::Rect& r : quads(dl, kTick)) {
        const float x = r.x + r.w * 0.5f;
        if (std::fabs(x - 120) < 1e-3f) northTop = r.y;
        if (std::fabs(x - 180) < 1e-3f) northEastH = r.h;
    }
    REQUIRE(std::isfinite(northTop));
    CHECK(inkTop >= 0);              // inside the content box
    CHECK(inkBottom <= northTop + 1e-3f);  // never into the tick
    CHECK(28 - northTop <= 28 * 0.7f + 1e-3f);
    // An unlabelled major (NE here) keeps 70%.
    CHECK(northEastH == Approx(28 * 0.7f));
    // Without the label the tick is 70% again.
    f.compass.setLabels({});
    for (const wb::Rect& r : quads(f.paint(), kTick))
        if (std::fabs(r.x + r.w * 0.5f - 120) < 1e-3f) CHECK(r.h == Approx(28 * 0.7f));
}

TEST_CASE("a part skin on marker draws a dot marker") {
    constexpr auto kSkinTex = static_cast<wb::TextureId>(7);
    Fixture f;
    f.compass.setSkin("marker", {}, wb::PartSkin{.skin = wb::NineSlice{.texture = kSkinTex, .textureSize{6, 6}}});
    f.compass.addMarker({.bearing = 30});
    const wb::DrawList& dl = f.paint();
    CHECK(drawsTexture(dl, kSkinTex));
    CHECK(quads(dl, kMarker).empty());
    const wb::Vec2 at = centreOf(dl, kSkinTex);
    CHECK(at.x == Approx(120 + 30 * kPerDegree));
    CHECK(at.y == Approx(14));
}

TEST_CASE("markers clamp to the ends or are skipped") {
    Fixture f;
    const wb::MarkerId id = f.compass.addMarker({.bearing = 120, .icon = kIconTex});
    CHECK(static_cast<std::uint32_t>(id) == 1);
    CHECK(f.compass.markerCount() == 1);
    wb::Vec2 at = centreOf(f.paint(), kIconTex);
    CHECK(at.x == Approx(240 - 5));
    CHECK(at.y == Approx(14));
    // Behind and to the left: the left end.
    REQUIRE(f.compass.setMarkerBearing(id, 200));
    CHECK(centreOf(f.paint(), kIconTex).x == Approx(5));
    // Inside, it sits on its bearing.
    REQUIRE(f.compass.setMarkerBearing(id, 30));
    CHECK(centreOf(f.paint(), kIconTex).x == Approx(120 + 30 * kPerDegree));
    // Not clamped, outside, it is not drawn.
    REQUIRE(f.compass.setMarker(id, {.bearing = 120, .icon = kIconTex, .clampToEdge = false}));
    CHECK_FALSE(drawsTexture(f.paint(), kIconTex));
    // A dot without an icon: 6 units in the part's colour, at the end inset by 3.
    REQUIRE(f.compass.setMarker(id, {.bearing = 120}));
    const std::vector<wb::Rect> dot = quads(f.paint(), kMarker);
    REQUIRE_FALSE(dot.empty());
    float x0 = 1e9f, x1 = -1e9f;
    for (const wb::Rect& r : dot) {
        x0 = std::min(x0, r.x);
        x1 = std::max(x1, r.x + r.w);
    }
    CHECK((x0 + x1) * 0.5f == Approx(237).epsilon(1e-3));
    CHECK(x1 - x0 <= 6.5f);
    // A NaN bearing is skipped; unknown ids are refused; ids are not reused.
    REQUIRE(f.compass.setMarker(id, {.bearing = kNaN, .icon = kIconTex}));
    const wb::DrawList& dl = f.paint();
    CHECK_FALSE(drawsTexture(dl, kIconTex));
    CHECK(allFinite(dl));
    CHECK_FALSE(f.compass.setMarkerBearing(static_cast<wb::MarkerId>(99), 0));
    CHECK(f.compass.marker(static_cast<wb::MarkerId>(99)) == nullptr);
    REQUIRE(f.compass.marker(id) != nullptr);
    CHECK(f.compass.removeMarker(id));
    CHECK_FALSE(f.compass.removeMarker(id));
    CHECK(f.compass.markerCount() == 0);
    CHECK(static_cast<std::uint32_t>(f.compass.addMarker({})) == 2);
    f.compass.clearMarkers();
    CHECK(f.compass.markerCount() == 0);
    CHECK(static_cast<std::uint32_t>(f.compass.addMarker({})) == 3);
}

TEST_CASE("a 360 field of view draws each label once") {
    Fixture f;
    f.compass.setLabels({"A", "B", "C", "D", "E", "F", "G", "H"});
    // 180: W, NW, N, NE and E show.
    CHECK(quads(f.paint(), kLabel).size() == 5);
    f.compass.setFieldOfView(360);
    CHECK(f.compass.fieldOfView() == 360);
    CHECK(quads(f.paint(), kLabel).size() == 8);
    // 24 ticks: 180 opposite the heading once, at the right edge.
    const std::vector<float> xs = tickXs(f.paint());
    CHECK(xs.size() == 24);
    CHECK(hasTickAt(xs, 240));
    CHECK_FALSE(hasTickAt(xs, 0));
    f.compass.setLabels(only(4, "S"));
    CHECK(nearLabel(f.paint(), 240));
    // Turned a little, south moves in from the right edge... and wraps to the left.
    f.compass.setHeading(10);
    CHECK(nearLabel(f.paint(), 120 + 170 * 240.f / 360.f));
    f.compass.setHeading(350);
    CHECK(nearLabel(f.paint(), 120 - 170 * 240.f / 360.f));
}

TEST_CASE("bearing() is clockwise from north") {
    CHECK(wb::Compass::bearing({0, 0}, {0, -1}) == Approx(0));
    CHECK(wb::Compass::bearing({0, 0}, {1, 0}) == Approx(90));
    CHECK(wb::Compass::bearing({0, 0}, {0, 1}) == Approx(180));
    CHECK(wb::Compass::bearing({0, 0}, {-1, 0}) == Approx(270));
    CHECK(wb::Compass::bearing({5, 5}, {6, 4}) == Approx(45));
    CHECK(wb::Compass::bearing({3, 4}, {3, 4}) == 0);
    // Just west of north stays below 360.
    const float nw = wb::Compass::bearing({0, 0}, {-1e-6f, -1e6f});
    CHECK(nw >= 0);
    CHECK(nw < 360);
    CHECK(wb::Compass::bearing({0, 0}, {kNaN, 1}) == 0);
}

TEST_CASE("invalid values are ignored") {
    Fixture f;
    f.compass.setHeading(30);
    f.compass.setHeading(kNaN);
    f.compass.setHeading(std::numeric_limits<float>::infinity());
    CHECK(f.compass.heading() == 30);
    // Wrapped into [0, 360).
    f.compass.setHeading(-90);
    CHECK(f.compass.heading() == Approx(270));
    f.compass.setHeading(720);
    CHECK(f.compass.heading() == 0);
    f.compass.setHeading(-1e-9f);
    CHECK(f.compass.heading() >= 0);
    CHECK(f.compass.heading() < 360);
    f.compass.setHeading(0);
    // The field of view is clamped to [10, 360]; NaN keeps it.
    f.compass.setFieldOfView(5);
    CHECK(f.compass.fieldOfView() == 10);
    f.compass.setFieldOfView(kNaN);
    CHECK(f.compass.fieldOfView() == 10);
    f.compass.setTickStep(1);
    CHECK(quads(f.paint(), kTick).size() == 11);  // -5..5
    f.compass.setFieldOfView(1000);
    CHECK(f.compass.fieldOfView() == 360);
    // The tick step is clamped to [1, 90]; NaN keeps it.
    f.compass.setTickStep(0);
    CHECK(f.compass.tickStep() == 1);
    f.compass.setTickStep(500);
    CHECK(f.compass.tickStep() == 90);
    f.compass.setTickStep(kNaN);
    CHECK(f.compass.tickStep() == 90);
    CHECK(quads(f.paint(), kTick).size() == 4);
    CHECK(allFinite(f.paint()));
}

TEST_CASE("a compass too small for its padding draws no NaN") {
    Fixture f({1, 1}, 4);
    f.compass.addMarker({.bearing = 10});
    f.compass.addMarker({.bearing = 90, .icon = kIconTex});
    const wb::DrawList& dl = f.paint();
    CHECK(allFinite(dl));
    CHECK(quads(dl, kTick).empty());
    CHECK_FALSE(drawsTexture(dl, kIconTex));
}

TEST_CASE("turning repaints only") {
    Fixture f;
    f.compass.addMarker({.bearing = 45, .icon = kIconTex});
    f.paint();
    const std::uint64_t before = wb::test::measureCalls();
    for (int i = 0; i < 360; ++i) {
        f.compass.setHeading(static_cast<float>(i));
        f.paint();
    }
    CHECK(wb::test::measureCalls() == before);
    // Every label has been shaped by now: a second turn shapes nothing.
    auto& cache = f.ctx.textCache();
    const std::uint64_t misses = cache.misses();
    for (int i = 0; i < 360; ++i) {
        f.compass.setHeading(static_cast<float>(i) + 0.5f);
        f.paint();
    }
    CHECK(cache.misses() == misses);
}

TEST_CASE("the compass measures 240 by 28 plus the padding and names its parts") {
    wb::Context ctx;
    auto& win = ctx.createWindow({.size{400, 300}});
    auto& row = win.root().add<wb::Row>();
    auto& compass = row.add<wb::Compass>();
    ctx.update(0);
    CHECK(compass.measure({400, 300}).w == 256);
    CHECK(compass.measure({400, 300}).h == 36);
    CHECK(compass.typeName() == "Compass");
    CHECK(compass.role() == wb::Role::Generic);
    const auto parts = wb::TestAccess::styleParts(compass);
    REQUIRE(parts.size() == 4);
    CHECK(parts[0] == "tick");
    CHECK(parts[1] == "label");
    CHECK(parts[2] == "marker");
    CHECK(parts[3] == "center");
    // The built-in theme.
    const auto& p = ctx.theme().tokens().palette;
    wb::Color bg = p.surface;
    bg.a = 0xCC;
    CHECK(compass.style().background == bg);
    CHECK(compass.style().padding.top == 4);
    CHECK(compass.style().padding.left == 8);
    CHECK(compass.labels()[0] == "N");
    CHECK(compass.labels()[7] == "NW");
    CHECK(compass.fieldOfView() == 180);
    CHECK(compass.tickStep() == 15);
}

namespace {
// MonoTestFont that records the family of every shape call.
struct ShapeFamilies : wb::MonoTestFont {
    std::vector<std::string>* shapes = nullptr;
    wb::GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                       const wb::TextOptions& opts) override {
        shapes->emplace_back(family);
        return MonoTestFont::shape(utf8, family, size, scale, opts);
    }
};
}  // namespace

TEST_CASE("compass labels use the label part's font family, else the widget's") {
    for (const bool partFamily : {false, true}) {
        CAPTURE(partFamily);
        std::vector<std::string> shapes;
        wb::Context ctx;
        auto font = std::make_unique<ShapeFamilies>();
        font->shapes = &shapes;
        ctx.setFontProvider(std::move(font));
        auto t = std::make_shared<wb::Theme>(*wb::themes::dark());
        t->rule({"Compass"}, {.fontFamily = std::string("WidgetFamily")});
        // A part resolves the token family unless a rule sets one; an empty family falls back to
        // the widget's (its style's, else the theme's).
        t->rule({"Compass", "", {}, "label"}, {.fontFamily = std::string(partFamily ? "PartFamily" : "")});
        ctx.setTheme(t);
        auto& win = ctx.createWindow({.size{240, 28}});
        auto& compass = win.root().add<wb::Canvas>().add<wb::Compass>();
        compass.layout().anchors = {0, 0, 1, 1};
        ctx.update(0);
        (void)ctx.paintWindow(win);
        REQUIRE_FALSE(shapes.empty());
        for (const std::string& f : shapes) CHECK(f == (partFamily ? "PartFamily" : "WidgetFamily"));
    }
}
