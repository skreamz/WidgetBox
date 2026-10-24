#include <doctest/doctest.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// Counts provider shape and measure calls; both generations are settable.
struct CountingFont : wb::MonoTestFont {
    int shapes = 0, measures = 0;
    std::uint64_t atlas = 0, faces = 0;
    wb::Size measure(std::string_view utf8, std::string_view family, float size, float scale,
                     const wb::TextOptions& opts) override {
        ++measures;
        // Qualified (non-virtual): not counted as a shape.
        return MonoTestFont::shape(utf8, family, size, scale, opts).size;
    }
    wb::GlyphRun shape(std::string_view utf8, std::string_view family, float size, float scale,
                       const wb::TextOptions& opts) override {
        ++shapes;
        return MonoTestFont::shape(utf8, family, size, scale, opts);
    }
    std::uint64_t atlasGeneration() const override { return atlas; }
    std::uint64_t fontsGeneration() const override { return faces; }
};

// 100 Labels with distinct text in a Column, laid out once.
struct Labels {
    wb::Context ctx;
    CountingFont* font;
    wb::Window& win;
    std::vector<wb::Label*> labels;

    Labels() : font(install(ctx)), win(ctx.createWindow({.size = {400, 3000}})) {
        auto& col = win.root().add<wb::Column>();
        for (int i = 0; i < 100; ++i) labels.push_back(&col.add<wb::Label>("label " + std::to_string(i)));
        ctx.update(0);
    }
    static CountingFont* install(wb::Context& c) {
        auto owner = std::make_unique<CountingFont>();
        CountingFont* f = owner.get();
        c.setFontProvider(std::move(owner));
        return f;
    }
};

}  // namespace

TEST_CASE("painting the same labels twice shapes each once") {
    Labels t;
    t.ctx.paintWindow(t.win);
    t.ctx.paintWindow(t.win);
    CHECK(t.font->shapes == 100);
}

TEST_CASE("changing one label reshapes only that label") {
    Labels t;
    t.ctx.paintWindow(t.win);
    t.labels[42]->setText("changed");
    t.ctx.update(0);
    t.ctx.paintWindow(t.win);
    CHECK(t.font->shapes == 101);
}

TEST_CASE("an atlas generation change reshapes everything once") {
    Labels t;
    t.ctx.paintWindow(t.win);
    REQUIRE(t.font->shapes == 100);
    t.font->atlas = 1;
    t.ctx.paintWindow(t.win);
    t.ctx.paintWindow(t.win);
    CHECK(t.font->shapes == 200);
}

TEST_CASE("a fonts generation change clears measures and shapes") {
    Labels t;
    const int firstLayout = t.font->measures;
    REQUIRE(firstLayout >= 100);
    t.ctx.paintWindow(t.win);
    REQUIRE(t.font->shapes == 100);
    t.font->faces = 1;
    t.ctx.update(0);
    CHECK(t.font->measures == 2 * firstLayout);
    t.ctx.paintWindow(t.win);
    t.ctx.paintWindow(t.win);
    CHECK(t.font->shapes == 200);
}

TEST_CASE("setFontProvider clears the cache") {
    Labels t;
    t.ctx.paintWindow(t.win);
    REQUIRE(t.ctx.textCache().size() > 0);
    t.ctx.setFontProvider(std::make_unique<wb::MonoTestFont>());
    CHECK(t.ctx.textCache().size() == 0);
}

TEST_CASE("capacity evicts the least recently used entry") {
    CountingFont f;
    wb::TextCache c;
    c.setCapacity(2);
    CHECK(c.capacity() == 2);
    for (const char* s : {"a", "b", "a", "c", "b"}) c.shape(f, s, "", 10, 1, {});
    CHECK(c.misses() == 4);
    CHECK(c.hits() == 1);
    CHECK(c.size() == 2);
    CHECK(f.shapes == 4);

    c.setCapacity(0);
    CHECK(c.capacity() == 1);
    CHECK(c.size() == 1);
    c.clear();
    CHECK(c.size() == 0);
}

TEST_CASE("a returned run stays valid after eviction") {
    CountingFont f;
    wb::TextCache c(1);
    const std::shared_ptr<const wb::GlyphRun> a = c.shape(f, "abc", "", 10, 1, {});
    REQUIRE(a);
    const std::size_t n = a->dst.size();
    REQUIRE(n == 3);
    c.shape(f, "xy", "", 10, 1, {});
    c.shape(f, "abc", "", 10, 1, {});
    CHECK(c.misses() == 3);
    CHECK(a->dst.size() == n);
}

TEST_CASE("different options, sizes or scales are different entries") {
    CountingFont f;
    wb::TextCache c;
    const auto all = [&] {
        c.shape(f, "t", "", 10, 1, {});
        c.shape(f, "t", "other", 10, 1, {});
        c.shape(f, "t", "", 11, 1, {});
        c.shape(f, "t", "", 10, 2, {});
        c.shape(f, "t", "", 10, 1, {.maxWidth = 50});
        c.shape(f, "t", "", 10, 1, {.maxWidth = 50, .wrap = true});
        c.shape(f, "t", "", 10, 1, {.maxWidth = 50, .elide = true});
        c.shape(f, "u", "", 10, 1, {});
        c.measure(f, "t", "", 10, 1, {});
        c.measure(f, "t", "", 10, 2, {});
    };
    all();
    CHECK(c.misses() == 10);
    CHECK(c.hits() == 0);
    CHECK(c.size() == 10);
    CHECK(f.shapes == 8);
    CHECK(f.measures == 2);
    all();
    CHECK(c.misses() == 10);
    CHECK(c.hits() == 10);
    CHECK(f.shapes == 8);
    CHECK(f.measures == 2);
    CHECK(c.measure(f, "t", "", 10, 2, {}).w == doctest::Approx(6));
}

TEST_CASE("relayout measures text through the cache") {
    Labels t;
    t.ctx.setUserScale(2);
    t.ctx.update(0);
    t.ctx.setUserScale(1);
    t.ctx.update(0);
    const int measures = t.font->measures;
    t.ctx.setUserScale(2);
    t.ctx.update(0);
    t.ctx.setUserScale(1);
    t.ctx.update(0);
    CHECK(t.font->measures == measures);
}
