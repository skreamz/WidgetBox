#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "widgetbox/context.hpp"
#include "widgetbox/layout.hpp"
#include "widgetbox/text_cache.hpp"
#include "widgetbox/text_field.hpp"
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
    const wb::Rect first = a->dst[0];
    REQUIRE(first.w > 0);
    c.shape(f, "xy", "", 10, 1, {});
    c.shape(f, "abc", "", 10, 1, {});
    CHECK(c.misses() == 3);
    CHECK(a->dst.size() == n);
    CHECK(a->dst[0].x == first.x);
    CHECK(a->dst[0].y == first.y);
    CHECK(a->dst[0].w == first.w);
    CHECK(a->dst[0].h == first.h);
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

TEST_CASE("the byte budget evicts the least recently used entries") {
    CountingFont f;
    wb::TextCache c;
    CHECK(c.byteBudget() == wb::TextCache::kDefaultByteBudget);
    CHECK(wb::TextCache::kDefaultByteBudget == 16u * 1024 * 1024);
    c.shape(f, std::string(100, 'a'), "", 10, 1, {});
    const std::size_t one = c.bytes();
    REQUIRE(one > 100);
    // Room for two such entries, not three.
    c.setByteBudget(2 * one + one / 2);
    CHECK(c.byteBudget() == 2 * one + one / 2);
    c.shape(f, std::string(100, 'b'), "", 10, 1, {});
    c.shape(f, std::string(100, 'c'), "", 10, 1, {});
    CHECK(c.size() == 2);
    CHECK(c.bytes() <= c.byteBudget());
    c.shape(f, std::string(100, 'a'), "", 10, 1, {});  // evicted first
    CHECK(c.misses() == 4);
    CHECK(c.hits() == 0);
    // Lowering the budget evicts at once.
    c.setByteBudget(one);
    CHECK(c.size() == 1);
    CHECK(c.bytes() <= one);
    c.clear();
    CHECK(c.bytes() == 0);
}

TEST_CASE("an entry larger than the byte budget is returned but not kept") {
    CountingFont f;
    wb::TextCache c;
    c.setByteBudget(1);
    const auto run = c.shape(f, "abc", "", 10, 1, {});
    REQUIRE(run);
    CHECK(run->dst.size() == 3);
    CHECK(c.size() == 0);
    CHECK(c.bytes() == 0);
}

TEST_CASE("long text is not cached") {
    CountingFont f;
    wb::TextCache c;
    const std::string text(3000, 'x');
    const auto a = c.shape(f, text, "", 10, 1, {});
    const auto b = c.shape(f, text, "", 10, 1, {});
    CHECK(f.shapes == 2);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->dst.size() == 3000);
    c.measure(f, text, "", 10, 1, {});
    c.measure(f, text, "", 10, 1, {});
    CHECK(f.measures == 2);
    CHECK(c.size() == 0);
    // At the limit it is still cached.
    const std::string limit(wb::TextCache::kMaxCachedTextBytes, 'y');
    CHECK(wb::TextCache::kMaxCachedTextBytes == 2048);
    c.shape(f, limit, "", 10, 1, {});
    c.shape(f, limit, "", 10, 1, {});
    CHECK(f.shapes == 3);
}

TEST_CASE("bytes stay bounded under a typing loop") {
    CountingFont f;
    wb::TextCache c;
    c.setByteBudget(1024 * 1024);
    std::string text(1000, 'k');
    std::size_t peak = 0;
    for (int i = 0; i < 1000; ++i) {
        text.push_back(static_cast<char>('a' + i % 26));
        c.shape(f, text, "", 14, 2, {});
        c.measure(f, text, "", 14, 2, {});
        peak = std::max(peak, c.bytes());
    }
    CHECK(peak <= c.byteBudget());
    CHECK(c.size() < 100);  // the byte budget, not the 4096 entry cap, is what bounds it
}

TEST_CASE("a TextField paints its text through the cache") {
    wb::Context ctx;
    CountingFont* font = Labels::install(ctx);
    auto& win = ctx.createWindow({.size = {400, 300}});
    auto& tf = win.root().add<wb::Column>().add<wb::TextField>("hello");
    ctx.update(0);
    const int before = font->shapes;
    ctx.paintWindow(win);
    ctx.paintWindow(win);
    CHECK(font->shapes == before + 1);
    tf.setText("hello!");
    ctx.update(0);
    ctx.paintWindow(win);
    ctx.paintWindow(win);
    CHECK(font->shapes == before + 2);
}

TEST_CASE("a word breaker that measures through the cache leaves its caller's key alone") {
    wb::Context ctx;
    CountingFont* font = Labels::install(ctx);
    wb::TextCache& c = ctx.textCache();
    int asked = 0;
    ctx.setWordBreaker([&](std::string_view word, std::vector<std::uint32_t>& breaks) {
        ++asked;
        // As a breaker that balances its lines would: long enough to move the scratch key.
        c.measure(*font, std::string(200, 'w') + std::string(word), "", 10, 1, {});
        breaks.push_back(3);
    });
    const std::string thai = "\u0E01\u0E02\u0E03\u0E04\u0E05\u0E06";
    const wb::TextOptions narrow{.maxWidth = 30, .wrap = true};
    const wb::TextRun run{.utf8 = thai, .size = 10};
    const auto twice = [&](auto&& ask) {
        const int before = asked;
        const auto first = ask();
        CHECK(asked == before + 1);
        const std::uint64_t misses = c.misses();
        const auto again = ask();
        CHECK(asked == before + 1);
        CHECK(c.misses() == misses);
        CHECK(first == again);
    };
    twice([&] { return c.measure(*font, thai, "", 10, 1, narrow); });
    twice([&] { return c.shape(*font, thai, "", 10, 1, narrow); });
    twice([&] { return c.shapeRuns(*font, {&run, 1}, 1, narrow); });
    // Nor does the outer answer stand under the inner key.
    std::string inner = std::string(200, 'w') + thai;
    CHECK(c.measure(*font, inner, "", 10, 1, {}) == font->measure(inner, "", 10, 1, {}));
}

TEST_CASE("an answer made before the cache was cleared by its own word breaker is not stored") {
    wb::Context ctx;
    CountingFont* font = Labels::install(ctx);
    wb::TextCache& c = ctx.textCache();
    const std::string thai = "\u0E01\u0E02\u0E03\u0E04\u0E05\u0E06";
    const wb::TextOptions narrow{.maxWidth = 30, .wrap = true};
    const wb::TextRun run{.utf8 = thai, .size = 10};
    SUBCASE("the breaker replaces itself") {
        const auto breakAt = [&](std::uint32_t at) {
            return [&c, font, at](std::string_view, std::vector<std::uint32_t>& breaks) {
                c.measure(*font, "x", "", 10, 1, {});
                breaks.push_back(at);
            };
        };
        const auto replaced = [&](auto&& ask) {
            ctx.setWordBreaker([&](std::string_view, std::vector<std::uint32_t>& breaks) {
                // The call may end this breaker's own life, so nothing captured is read after it.
                wb::TextCache& cache = c;
                CountingFont* f = font;
                ctx.setWordBreaker(breakAt(6));
                cache.measure(*f, "x", "", 10, 1, {});
                breaks.push_back(12);
            });
            ask();
            return ask();
        };
        // Asked first: `==` leaves open which side runs first, and the reference needs the new breaker.
        const auto plain = replaced([&] { return c.shape(*font, thai, "", 10, 1, narrow); });
        CHECK(plain->dst == font->shape(thai, "", 10, 1, narrow).dst);
        const auto rich = replaced([&] { return c.shapeRuns(*font, {&run, 1}, 1, narrow); });
        CHECK(rich->dst == font->shapeRunsFor({&run, 1}, 1, narrow).dst);
    }
    SUBCASE("the breaker measures with another font") {
        CountingFont other;
        bool asked = false;
        ctx.setWordBreaker([&](std::string_view, std::vector<std::uint32_t>& breaks) {
            c.measure(other, "x", "", 10, 1, {});
            asked = true;
            breaks.push_back(3);
        });
        c.measure(*font, thai, "", 10, 1, narrow);
        CHECK(asked);
        const std::uint64_t misses = c.misses();
        c.measure(other, thai, "", 10, 1, narrow);
        CHECK(c.misses() == misses + 1);
    }
}
