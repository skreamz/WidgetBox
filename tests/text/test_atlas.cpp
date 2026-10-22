#include <doctest/doctest.h>

#include <vector>

#include "glyph_atlas.hpp"
#include "test_support.hpp"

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
