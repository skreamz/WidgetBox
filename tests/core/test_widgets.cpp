#include <doctest/doctest.h>

#include <algorithm>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

namespace {

constexpr wb::TextureId kGlyphAtlas{1};
constexpr wb::TextureId kPhoto{77};

void click(wb::Context& c, wb::Window& w, wb::Vec2 p) {
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Down, {}, p});
    c.queueEvent(w.id(), wb::PointerEvent{wb::PointerAction::Up, {}, p});
    c.update(0);
}

// A fixed-size widget that records the pointer actions it receives.
struct Probe : wb::Widget {
    wb::Size size;
    std::vector<wb::PointerAction> got;
    explicit Probe(wb::Size s = {16, 16}) : size(s) {}
    wb::Size measure(wb::Size) override { return size; }
    bool handleEvent(const wb::Event& e) override {
        if (auto* p = std::get_if<wb::PointerEvent>(&e)) got.push_back(p->action);
        return false;
    }
};

int glyphCount(const wb::DrawList& dl) {
    int n = 0;
    for (auto& c : dl.commands)
        if (c.texture == kGlyphAtlas) n += static_cast<int>(c.indexCount / 6);
    return n;
}

float firstGlyphX(const wb::DrawList& dl) {
    float x = 1e9f;
    for (auto& c : dl.commands)
        if (c.texture == kGlyphAtlas)
            for (unsigned i = 0; i < c.indexCount; ++i)
                x = std::min(x, dl.vertices[dl.indices[c.indexOffset + i]].pos.x);
    return x;
}

// The destination and uv rects of the single quad drawn with `tex`.
struct Quad { wb::Rect dst, uv; std::uint32_t color = 0; bool found = false; };
Quad quadOf(const wb::DrawList& dl, wb::TextureId tex) {
    Quad q;
    for (auto& c : dl.commands) {
        if (c.texture != tex || c.indexCount == 0) continue;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, u0 = 1e9f, v0 = 1e9f, u1 = -1e9f, v1 = -1e9f;
        for (unsigned i = 0; i < c.indexCount; ++i) {
            const wb::Vertex& v = dl.vertices[dl.indices[c.indexOffset + i]];
            x0 = std::min(x0, v.pos.x); y0 = std::min(y0, v.pos.y);
            x1 = std::max(x1, v.pos.x); y1 = std::max(y1, v.pos.y);
            u0 = std::min(u0, v.uv.x); v0 = std::min(v0, v.uv.y);
            u1 = std::max(u1, v.uv.x); v1 = std::max(v1, v.uv.y);
            q.color = v.color;
        }
        q.dst = {x0, y0, x1 - x0, y1 - y0};
        q.uv = {u0, v0, u1 - u0, v1 - v0};
        q.found = true;
    }
    return q;
}

float right(wb::Rect r) { return r.x + r.w; }

void checkRect(wb::Rect a, wb::Rect b) {
    CHECK(a.x == doctest::Approx(b.x));
    CHECK(a.y == doctest::Approx(b.y));
    CHECK(a.w == doctest::Approx(b.w));
    CHECK(a.h == doctest::Approx(b.h));
}

}  // namespace

// ---- Button ----

TEST_CASE("a Button has no children until the user adds some, and removing them is safe") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hello");
    CHECK(b.children().empty());
    ctx.update(0);
    const int before = glyphCount(ctx.paintWindow(w));
    CHECK(before == 5);
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    ctx.update(0);
    icon.remove();
    ctx.update(0);
    CHECK(b.children().empty());
    CHECK(glyphCount(ctx.paintWindow(w)) == before);
}

TEST_CASE("Button lays out added children before its text") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hi");
    b.layout().crossAlign = wb::Align::Start;
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    auto& icon2 = b.add<Probe>(wb::Size{10, 20});
    ctx.update(0);
    REQUIRE(b.style().padding.left == 12);
    // Width: 16 + 6 + 10 + 6 + text + padding. Height: max(20, 16.8) + 12.
    CHECK(b.bounds().w == doctest::Approx(16 + 6 + 10 + 6 + 2 * 0.6f * 14 + 24));
    CHECK(b.bounds().h == doctest::Approx(20 + 12));
    CHECK(icon.bounds().x == doctest::Approx(b.bounds().x + 12));
    CHECK(icon.bounds().w == doctest::Approx(16));
    CHECK(icon.bounds().h == doctest::Approx(16));
    // Vertically centred in the content box.
    CHECK(icon.bounds().y == doctest::Approx(b.bounds().y + 6 + (20 - 16) / 2.f));
    CHECK(icon2.bounds().x == doctest::Approx(right(icon.bounds()) + 6));
    CHECK(icon2.bounds().y == doctest::Approx(b.bounds().y + 6));
    CHECK_FALSE(icon.hitTestVisible());
    CHECK_FALSE(icon2.hitTestVisible());
    // The text starts exactly one gap after the last icon (whole pixels at scale 1).
    CHECK(firstGlyphX(ctx.paintWindow(w)) == doctest::Approx(right(icon2.bounds()) + 6));
}

TEST_CASE("a Button with empty text and two icons has no trailing gap and draws no glyph") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("");
    b.layout().crossAlign = wb::Align::Start;
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    auto& icon2 = b.add<Probe>(wb::Size{10, 20});
    ctx.update(0);
    CHECK(b.bounds().w == doctest::Approx(16 + 6 + 10 + 24));
    CHECK(b.bounds().h == doctest::Approx(20 + 12));
    CHECK(icon.bounds().x == doctest::Approx(b.bounds().x + 12));
    CHECK(right(icon2.bounds()) == doctest::Approx(right(b.bounds()) - 12));
    CHECK(glyphCount(ctx.paintWindow(w)) == 0);
}

TEST_CASE("clicking a Button's icon clicks the Button") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hi");
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    int n = 0;
    b.onClick([&] { ++n; });
    ctx.update(0);
    click(ctx, w, icon.bounds().center());
    CHECK(icon.got.empty());
    CHECK(n == 1);
}

TEST_CASE("Button makes its icons non-hit-testable again on each arrange") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hi");
    auto& icon = b.add<Probe>(wb::Size{16, 16});
    ctx.update(0);
    CHECK_FALSE(icon.hitTestVisible());
    // A user who re-enables hit-testing on an icon gets it back on the next arrange.
    icon.setHitTestVisible(true);
    b.invalidateLayout();
    ctx.update(0);
    CHECK_FALSE(icon.hitTestVisible());
}

TEST_CASE("Button text is drawn in its content box and setText re-lays out") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& b = w.root().add<wb::Row>().add<wb::Button>("Hi");
    ctx.update(0);
    CHECK(glyphCount(ctx.paintWindow(w)) == 2);
    const float before = b.bounds().w;
    b.setText("Hello");
    ctx.update(0);
    CHECK(b.bounds().w == doctest::Approx(before + 3 * 0.6f * 14));
    CHECK(glyphCount(ctx.paintWindow(w)) == 5);
    CHECK(firstGlyphX(ctx.paintWindow(w)) == doctest::Approx(b.bounds().x + 12));
}

// ---- Spacer ----

TEST_CASE("Spacer with no size stretches in a Row") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400, 100}});
    auto& row = w.root().add<wb::Row>();
    auto& a = row.add<Probe>(wb::Size{50, 10});
    auto& s = row.add<wb::Spacer>();
    auto& b = row.add<Probe>(wb::Size{30, 10});
    ctx.update(0);
    CHECK(s.typeName() == "Spacer");
    CHECK_FALSE(s.hitTestVisible());
    CHECK(s.layout().stretch == 1);
    CHECK(s.measure({400, 100}).w == 0);
    CHECK(s.measure({400, 100}).h == 0);
    CHECK(a.bounds().x == 0);
    CHECK(s.bounds().w == doctest::Approx(320));
    CHECK(right(b.bounds()) == doctest::Approx(400));
}

TEST_CASE("Spacer with no size stretches in a Column") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 300}});
    auto& col = w.root().add<wb::Column>();
    auto& a = col.add<Probe>(wb::Size{10, 50});
    auto& s = col.add<wb::Spacer>();
    auto& b = col.add<Probe>(wb::Size{10, 30});
    ctx.update(0);
    CHECK(a.bounds().y == 0);
    CHECK(s.bounds().y == doctest::Approx(50));
    CHECK(s.bounds().h == doctest::Approx(220));
    CHECK(b.bounds().y == doctest::Approx(270));
    CHECK(b.bounds().y + b.bounds().h == doctest::Approx(300));
}

TEST_CASE("Spacer(8) measures 8 by 8") {
    wb::Spacer s(8);
    CHECK(s.measure({400, 100}).w == 8);
    CHECK(s.measure({400, 100}).h == 8);
    CHECK(s.layout().stretch == 0);
    CHECK_FALSE(s.hitTestVisible());
}

// ---- Separator ----

TEST_CASE("Separator paints a border-coloured line one unit thick across its width") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 100}});
    auto& col = w.root().add<wb::Column>();
    auto& sep = col.add<wb::Separator>();
    ctx.update(0);
    CHECK(sep.typeName() == "Separator");
    CHECK(sep.role() == wb::Role::Separator);
    CHECK_FALSE(sep.hitTestVisible());
    CHECK(sep.style().borderWidth == 1);
    CHECK(sep.style().border.packABGR() == ctx.theme().tokens().palette.border.packABGR());
    CHECK(sep.bounds().w == doctest::Approx(200));
    CHECK(sep.bounds().h == doctest::Approx(1));
    auto& dl = ctx.paintWindow(w);
    const std::uint32_t c = sep.style().border.packABGR();
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    int n = 0;
    for (auto& v : dl.vertices) {
        if (v.color != c) continue;
        ++n;
        x0 = std::min(x0, v.pos.x); y0 = std::min(y0, v.pos.y);
        x1 = std::max(x1, v.pos.x); y1 = std::max(y1, v.pos.y);
    }
    REQUIRE(n > 0);
    CHECK(n == static_cast<int>(dl.vertices.size()));  // nothing but the line
    CHECK(x0 == doctest::Approx(0));
    CHECK(x1 == doctest::Approx(200));
    CHECK(y1 - y0 == doctest::Approx(1));
}

TEST_CASE("a vertical Separator measures its thickness by 0") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 100}});
    auto& sep = w.root().add<wb::Row>().add<wb::Separator>(wb::Orientation::Vertical);
    ctx.update(0);
    CHECK(sep.measure({200, 100}).w == 1);
    CHECK(sep.measure({200, 100}).h == 0);
    CHECK(sep.bounds().w == doctest::Approx(1));
    CHECK(sep.bounds().h == doctest::Approx(100));
}

// ---- Image ----

TEST_CASE("Image Contain letterboxes and centres") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& img = w.root().add<wb::Image>(kPhoto, wb::Size{100, 50});
    ctx.update(0);
    CHECK(img.typeName() == "Image");
    CHECK(img.role() == wb::Role::Image);
    CHECK(img.measure({100, 100}).w == 100);
    CHECK(img.measure({100, 100}).h == 50);
    Quad q = quadOf(ctx.paintWindow(w), kPhoto);
    REQUIRE(q.found);
    checkRect(q.dst, {0, 25, 100, 50});
    checkRect(q.uv, {0, 0, 1, 1});
    CHECK(q.color == wb::Color(255, 255, 255, 255).packABGR());
    img.setTint({255, 0, 0, 128});
    ctx.update(0);
    CHECK(quadOf(ctx.paintWindow(w), kPhoto).color == wb::Color(255, 0, 0, 128).packABGR());
}

TEST_CASE("Image Cover crops the uv") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& img = w.root().add<wb::Image>(kPhoto, wb::Size{100, 50});
    img.setFit(wb::ImageFit::Cover);
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    Quad q = quadOf(dl, kPhoto);
    REQUIRE(q.found);
    checkRect(q.dst, {0, 0, 100, 100});
    checkRect(q.uv, {0.25f, 0, 0.5f, 1});
    // A crop, never a clip: the quad is the only command and keeps the window's clip.
    for (auto& c : dl.commands)
        if (c.texture == kPhoto) CHECK(c.clip.w == doctest::Approx(100));
}

TEST_CASE("Image Natural (CSS none) keeps the natural size, cropping the uv when larger") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{60, 100}});
    // A sub-rect uv is cropped within itself.
    auto& img = w.root().add<wb::Image>(kPhoto, wb::Size{100, 50}, wb::Rect{0, 0, 0.5f, 1});
    img.setFit(wb::ImageFit::Natural);
    ctx.update(0);
    Quad q = quadOf(ctx.paintWindow(w), kPhoto);
    REQUIRE(q.found);
    checkRect(q.dst, {0, 25, 60, 50});
    checkRect(q.uv, {0.1f, 0, 0.3f, 1});
    img.setTexture(kPhoto, wb::Size{20, 10});
    ctx.update(0);
    q = quadOf(ctx.paintWindow(w), kPhoto);
    checkRect(q.dst, {20, 45, 20, 10});
    checkRect(q.uv, {0, 0, 1, 1});
}

TEST_CASE("Image Fill stretches") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& img = w.root().add<wb::Image>(kPhoto, wb::Size{100, 50});
    img.setFit(wb::ImageFit::Fill);
    ctx.update(0);
    Quad q = quadOf(ctx.paintWindow(w), kPhoto);
    REQUIRE(q.found);
    checkRect(q.dst, {0, 0, 100, 100});
    checkRect(q.uv, {0, 0, 1, 1});
}

// ---- Panel.frame ----

TEST_CASE("Panel.frame has a border and no background") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 100}});
    auto& p = w.root().add<wb::Panel>();
    p.setTag("frame");
    ctx.update(0);
    const auto& k = ctx.theme().tokens();
    CHECK(p.style().background.a == 0);
    CHECK(p.style().border.packABGR() == k.palette.border.packABGR());
    CHECK(p.style().borderWidth == k.borderWidth);
}

TEST_CASE("an Image with no texture or a fully transparent tint draws nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200, 200}});
    auto& col = w.root().add<wb::Column>();
    auto& none = col.add<wb::Image>(wb::TextureId::Invalid, wb::Size{20, 20});
    auto& clear = col.add<wb::Image>(kPhoto, wb::Size{20, 20});
    clear.setTint({255, 255, 255, 0});
    ctx.update(0);
    CHECK(none.bounds().h == doctest::Approx(20));  // it still takes its space
    const wb::DrawList& dl = ctx.paintWindow(w);
    CHECK_FALSE(quadOf(dl, kPhoto).found);
    for (auto& c : dl.commands) CHECK_FALSE((c.effect == wb::Effect::Textured && c.texture == wb::TextureId::Invalid));
    clear.setTint({255, 255, 255, 255});
    ctx.update(0);
    CHECK(quadOf(ctx.paintWindow(w), kPhoto).found);
}
