#include <algorithm>

#include <doctest/doctest.h>

#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/widgets.hpp"

TEST_CASE("Label measures through the font provider") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    auto& row = w.root().add<wb::Row>();
    auto& l = row.add<wb::Label>("Hello");
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(5 * 0.6f * 14));
}
TEST_CASE("Label paints glyphs with atlas texture in foreground color") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    auto& l = w.root().add<wb::Label>("Hi");
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    auto it = std::ranges::find_if(dl.commands, [](auto& c){ return c.texture == wb::TextureId{1}; });
    REQUIRE(it != dl.commands.end());
    CHECK(it->indexCount == 2 * 6);
    CHECK(dl.vertices.front().color == l.style().foreground.packABGR());
}
TEST_CASE("Label glyphs are placed in the padded content box, vertically centered") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{400,100}});
    w.root().add<wb::Label>("A");
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    // Label fills the window (100 tall); glyph is 16.8 tall, centered.
    float minY = 1e9f; for (auto& v : dl.vertices) minY = std::min(minY, v.pos.y);
    CHECK(minY == doctest::Approx((100 - 16.8f) / 2).epsilon(0.01));
}
TEST_CASE("Panel paints an opaque background") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,200}});
    w.root().add<wb::Panel>();
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    CHECK_FALSE(dl.commands.empty());
    CHECK(std::ranges::any_of(dl.vertices, [](auto& v){ return (v.color >> 24) == 0xFF; }));
}
TEST_CASE("paint scales by dpi times user scale") {
    wb::Context ctx; ctx.setUserScale(1.5f);
    auto& w = ctx.createWindow({.size{100,100}, .dpiScale = 2.0f});
    w.root().add<wb::Panel>();
    ctx.update(0);
    auto& dl = ctx.paintWindow(w);
    float maxX = 0; for (auto& v : dl.vertices) maxX = std::max(maxX, v.pos.x);
    CHECK(maxX == doctest::Approx(300).epsilon(0.01));
}
TEST_CASE("hidden subtree emits nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<wb::Panel>().setVisible(false);
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.empty());
}
TEST_CASE("plain containers and transparent colors emit nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<wb::Row>().add<wb::Column>();
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.empty());
}
TEST_CASE("zero-sized window paints nothing") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{0,0}});
    w.root().add<wb::Panel>().add<wb::Label>("x");
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.empty());
}
TEST_CASE("clear background fills the window when enabled") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{50,50}});
    ctx.update(0);
    CHECK(ctx.paintWindow(w).vertices.empty());
    w.setClearBackground(true);
    CHECK_FALSE(ctx.paintWindow(w).vertices.empty());
}
TEST_CASE("Panel lays out children as a Column inside its padding and clips them") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{200,200}});
    auto& p = w.root().add<wb::Panel>();
    auto& a = p.add<wb::Label>("a");
    auto& b = p.add<wb::Label>("b");
    ctx.update(0);
    auto pad = p.style().padding;
    CHECK(a.bounds().x == doctest::Approx(pad.left));
    CHECK(a.bounds().y == doctest::Approx(pad.top));
    CHECK(b.bounds().y == doctest::Approx(a.bounds().y + a.bounds().h));
}
TEST_CASE("paintWindow reuses the window's list") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    w.root().add<wb::Panel>();
    ctx.update(0);
    auto n = ctx.paintWindow(w).vertices.size();
    CHECK(ctx.paintWindow(w).vertices.size() == n);
}
TEST_CASE("setFontProvider swaps the font") {
    struct Wide : wb::FontProvider {
        wb::Size measure(std::string_view, std::string_view, float, float) override { return {99, 10}; }
        wb::GlyphRun shape(std::string_view, std::string_view, float, float) override { return {}; }
    };
    wb::Context ctx; ctx.setFontProvider(std::make_unique<Wide>());
    auto& w = ctx.createWindow({.size{400,100}});
    auto& l = w.root().add<wb::Row>().add<wb::Label>("x");
    ctx.update(0);
    CHECK(l.bounds().w == doctest::Approx(99));
}
