#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <string_view>
#include <vector>

#include "glyph_atlas.hpp"
#include "text_support.hpp"
#include "widgetbox/text.hpp"
#include "test_support.hpp"

namespace {

// Every texel of the 1-texel ring around the w*h glyph at `slot` is zero, on all 4 sides and corners.
void checkBorder(const std::vector<std::byte>& page, int pageSize, const wb::text::detail::AtlasSlot& slot, int w,
                 int h) {
    const auto ps = static_cast<float>(pageSize);
    const int x0 = static_cast<int>(std::lround(slot.uv.x * ps));
    const int y0 = static_cast<int>(std::lround(slot.uv.y * ps));
    for (int y = y0 - 1; y <= y0 + h; ++y)
        for (int x = x0 - 1; x <= x0 + w; ++x) {
            const bool inside = x >= x0 && x < x0 + w && y >= y0 && y < y0 + h;
            if (!inside) CHECK(page[static_cast<std::size_t>(y * pageSize + x)] == std::byte{0});
        }
}

}  // namespace

TEST_CASE("ShelfPacker fills shelves left to right then opens a new shelf") {
    wb::text::detail::ShelfPacker p(64);
    CHECK(p.insert(30, 10)->x == 0);
    auto b = p.insert(30, 8);
    REQUIRE(b);
    CHECK(b->x == 30);
    CHECK(b->y == 0);
    auto c = p.insert(10, 12);
    REQUIRE(c);
    CHECK(c->y == 10);
    CHECK_FALSE(p.insert(70, 1));
    CHECK_FALSE(p.insert(0, 5));
}

TEST_CASE("ShelfPacker rejects a full page and reset reopens it") {
    wb::text::detail::ShelfPacker p(16);
    CHECK_FALSE(p.insert(5, -1));
    CHECK_FALSE(p.insert(17, 1));
    REQUIRE(p.insert(16, 16));
    CHECK_FALSE(p.insert(1, 1));
    p.reset();
    auto a = p.insert(1, 1);
    REQUIRE(a);
    CHECK(a->x == 0);
    CHECK(a->y == 0);
}

TEST_CASE("GlyphAtlas uploads through the registry and adds pages when full") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::detail::GlyphAtlas a(ctx, 64);
    CHECK(a.pages().size() == 1);
    CHECK(a.pageSize() == 64);
    std::vector<std::byte> px(20 * 20, std::byte{255});
    auto first = a.add(20, 20, px);
    REQUIRE(first);
    CHECK(r.textures.at(first->page).desc.format == wb::PixelFormat::R8);
    CHECK(r.textures.at(first->page).desc.width == 64);
    CHECK(first->uv.x == doctest::Approx(1.f / 64));
    CHECK(first->uv.w == doctest::Approx(20.f / 64));
    // inner texel is coverage 255, border texel is 0
    CHECK(r.textures.at(first->page).pixels[1 * 64 + 1] == std::byte{255});
    CHECK(r.textures.at(first->page).pixels[0] == std::byte{0});
    for (int i = 0; i < 9; ++i) REQUIRE(a.add(20, 20, px));  // 22x22 slots: 4 per 64x64 page
    CHECK(a.pages().size() == 3);
    CHECK(r.textures.at(first->page).pixels[1 * 64 + 1] == std::byte{255});  // earlier page untouched
    CHECK_FALSE(a.add(63, 10, std::vector<std::byte>(630)));
    auto p2 = a.pages()[1], p3 = a.pages()[2];
    a.reset();
    CHECK(a.pages().size() == 1);
    CHECK_FALSE(r.textures.contains(p2));
    CHECK_FALSE(r.textures.contains(p3));
}

TEST_CASE("GlyphAtlas reset re-zeroes the first page so a reused slot has a zero border") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::detail::GlyphAtlas a(ctx, 64);
    REQUIRE(a.add(30, 30, std::vector<std::byte>(30 * 30, std::byte{255})));
    a.reset();
    auto small = a.add(10, 10, std::vector<std::byte>(10 * 10, std::byte{200}));
    REQUIRE(small);
    CHECK(small->page == a.pages()[0]);
    CHECK(small->uv.x == doctest::Approx(1.f / 64));
    CHECK(small->uv.y == doctest::Approx(1.f / 64));
    // Every texel of the old 32x32 padded slot outside the new 10x10 glyph is zero again.
    const auto& px = r.textures.at(a.pages()[0]).pixels;
    int nonZero = 0;
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            const bool inner = x >= 1 && x <= 10 && y >= 1 && y <= 10;
            const auto v = px[static_cast<std::size_t>(y * 64 + x)];
            if (inner) CHECK(v == std::byte{200});
            else if (v != std::byte{0}) ++nonZero;
        }
    CHECK(nonZero == 0);
}

TEST_CASE("GlyphAtlas ignores empty glyphs and destroys its pages") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::TextureId page;
    {
        wb::text::detail::GlyphAtlas a(ctx, 32);
        page = a.pages()[0];
        CHECK_FALSE(a.add(0, 5, {}));
        CHECK_FALSE(a.add(5, 0, {}));
        CHECK(a.pages().size() == 1);
        CHECK(r.updateCalls == 0);
        CHECK(r.textures.contains(page));
    }
    CHECK_FALSE(r.textures.contains(page));
}

TEST_CASE("a 1x1 glyph keeps a zero border on all 4 sides") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::detail::GlyphAtlas a(ctx, 16);
    auto slot = a.add(1, 1, std::vector<std::byte>{std::byte{200}});
    REQUIRE(slot);
    CHECK(slot->uv.x == doctest::Approx(1.f / 16));
    CHECK(slot->uv.y == doctest::Approx(1.f / 16));
    CHECK(slot->uv.w == doctest::Approx(1.f / 16));
    CHECK(slot->uv.h == doctest::Approx(1.f / 16));
    const auto& page = r.textures.at(slot->page).pixels;
    CHECK(page[1 * 16 + 1] == std::byte{200});
    checkBorder(page, 16, *slot, 1, 1);
}

TEST_CASE("w and h of page minus 2 fit exactly, page minus 1 is rejected") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::detail::GlyphAtlas a(ctx, 32);
    auto fit = a.add(30, 30, std::vector<std::byte>(30 * 30, std::byte{255}));
    REQUIRE(fit);
    CHECK(fit->uv.x == doctest::Approx(1.f / 32));
    CHECK(fit->uv.w == doctest::Approx(30.f / 32));
    const auto& fitPage = r.textures.at(fit->page).pixels;
    CHECK(fitPage[15 * 32 + 15] == std::byte{255});  // an interior texel of the 30x30 glyph
    checkBorder(fitPage, 32, *fit, 30, 30);
    CHECK_FALSE(a.add(31, 1, std::vector<std::byte>(31, std::byte{255})));
    CHECK_FALSE(a.add(1, 31, std::vector<std::byte>(31, std::byte{255})));
    CHECK(a.pages().size() == 1);
    CHECK(a.add(1, 1, std::vector<std::byte>(1, std::byte{255})));
    CHECK(a.pages().size() == 2);
}

TEST_CASE("a coverage span shorter than w*h is rejected without an upload") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::detail::GlyphAtlas a(ctx, 32);
    const int updatesBefore = r.updateCalls;
    CHECK_FALSE(a.add(4, 4, std::vector<std::byte>(15, std::byte{255})));
    CHECK(r.updateCalls == updatesBefore);
    CHECK(a.pages().size() == 1);

    // 17 bytes: only the first 16 (values 1..16) are used; the trailing 99 must never land.
    std::vector<std::byte> cov(17, std::byte{99});
    for (std::size_t i = 0; i < 16; ++i) cov[i] = static_cast<std::byte>(i + 1);
    auto slot = a.add(4, 4, cov);
    REQUIRE(slot);
    CHECK(r.updateCalls == updatesBefore + 1);
    const auto& page = r.textures.at(slot->page).pixels;
    const int x0 = static_cast<int>(std::lround(slot->uv.x * 32.f));
    const int y0 = static_cast<int>(std::lround(slot->uv.y * 32.f));
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            CHECK(page[static_cast<std::size_t>((y0 + y) * 32 + x0 + x)] == cov[static_cast<std::size_t>(y * 4 + x)]);
    checkBorder(page, 32, *slot, 4, 4);
}

TEST_CASE("adjacent glyphs each keep a zero border on all 4 sides") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::detail::GlyphAtlas a(ctx, 32);
    const std::vector<std::byte> px(5 * 5, std::byte{255});
    // Padded 7x7 slots: four fit side by side on the first shelf (x = 0, 7, 14, 21); the fifth
    // does not fit (35 > 32) and opens the next shelf.
    std::vector<wb::text::detail::AtlasSlot> slots;
    for (int i = 0; i < 5; ++i) {
        auto s = a.add(5, 5, px);
        REQUIRE(s);
        slots.push_back(*s);
    }
    CHECK(slots[4].uv.y > slots[0].uv.y);
    for (const auto& s : slots) {
        const auto& page = r.textures.at(s.page).pixels;
        const int x0 = static_cast<int>(std::lround(s.uv.x * 32.f));
        const int y0 = static_cast<int>(std::lround(s.uv.y * 32.f));
        CHECK(page[static_cast<std::size_t>((y0 + 2) * 32 + x0 + 2)] == std::byte{255});  // interior
        checkBorder(page, 32, s, 5, 5);
    }
}

namespace {
// 40 px capitals in 64 px pages: about four glyphs fit a page, so this needs three pages.
constexpr std::string_view kThreePages = "ABCDEFGHIJK";
}  // namespace

TEST_CASE("atlas generation increases exactly on eviction") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx, {.pageSize = 64, .maxPages = 1});
    wb::FontProvider& base = fs;
    CHECK(base.atlasGeneration() == 0);
    fs.beginFrame();
    fs.shape("Hi", "Inter", 16, 1, {});
    fs.beginFrame();  // one page: nothing to evict
    CHECK(base.atlasGeneration() == 0);
    fs.shape("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "Inter", 24, 1, {});
    REQUIRE(fs.pageCount() > 1);
    fs.beginFrame();
    CHECK(fs.pageCount() == 1);
    CHECK(base.atlasGeneration() == 1);
    fs.beginFrame();
    CHECK(base.atlasGeneration() == 1);
    CHECK(wb::MonoTestFont{}.atlasGeneration() == 0);
}

TEST_CASE("a frame needing more pages than maxPages raises the limit instead of thrashing") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx, {.pageSize = 64, .maxPages = 1});
    auto frame = [&] {
        fs.beginFrame();
        return fs.shape(kThreePages, "Inter", 40, 1, {});
    };
    frame();
    REQUIRE(fs.pageCount() == 3);
    CHECK(fs.effectiveMaxPages() == 1);
    // Frame 2 starts over the limit with pages that several frames may have filled, so it evicts
    // first. Frame 2 alone then needs three pages again.
    frame();
    CHECK(fs.atlasGeneration() == 1);
    REQUIRE(fs.pageCount() == 3);
    const auto glyphs = fs.cachedGlyphCount();
    const auto generation = fs.atlasGeneration();
    const auto run = frame();
    CHECK(fs.cachedGlyphCount() == glyphs);
    CHECK(fs.effectiveMaxPages() == 3);
    CHECK(fs.atlasGeneration() == generation);
    CHECK(fs.pageCount() == 3);
    for (std::size_t i = 0; i < run.pages.size(); ++i)
        CHECK(wb::test::coverageAt(r, run.pages[i], run.uv[i], 64) > 0);
    frame();
    CHECK(fs.atlasGeneration() == generation);
    CHECK(fs.effectiveMaxPages() == 3);
}

TEST_CASE("the raised page limit is capped at four times maxPages") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx, {.pageSize = 64, .maxPages = 1});
    auto frame = [&] {
        fs.beginFrame();
        fs.shape("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "Inter", 40, 1, {});
    };
    frame();
    REQUIRE(fs.pageCount() > 4);
    frame();
    frame();
    CHECK(fs.effectiveMaxPages() == 4);
    CHECK(fs.atlasGeneration() == 2);  // still over the cap: it evicts every frame
}
