#include <doctest/doctest.h>

#include <cstddef>
#include <memory>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

using wb::test::coverageAt;
using wb::test::glyphQuadHeight;
using wb::test::texelsIn;

TEST_CASE("the installed FontSystem can be asked for") {
    struct OwnFont : wb::MonoTestFont {};
    wb::Context ctx;
    CHECK(wb::text::installed(ctx) == nullptr);  // MonoTestFont
    wb::text::FontSystem& first = wb::text::install(ctx);
    CHECK(wb::text::installed(ctx) == &first);
    wb::text::FontSystem& second = wb::text::install(ctx);
    CHECK(wb::text::installed(ctx) == &second);
    ctx.setFontProvider(std::make_unique<OwnFont>());
    CHECK(wb::text::installed(ctx) == nullptr);
    ctx.setFontProvider(nullptr);
    CHECK(wb::text::installed(ctx) == nullptr);
    static_assert(noexcept(wb::text::installed(ctx)));
}

TEST_CASE("atlas churn mid-frame never disturbs glyphs already queued") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx, {.pageSize = 64, .maxPages = 1});
    auto a = fs.shape("ABCDEFGH", "Inter", 24, 1, {});
    REQUIRE(!a.dst.empty());
    std::vector<std::vector<std::byte>> before;  // the bytes inside each of a's uv rects
    for (std::size_t i = 0; i < a.dst.size(); ++i) before.push_back(texelsIn(r, a.pages[i], a.uv[i], 64));
    fs.shape("IJKLMNOPQRSTUVWXYZ", "Inter", 24, 1, {});
    CHECK(fs.pageCount() > 1);  // soft limit: grew mid-frame
    for (std::size_t i = 0; i < a.dst.size(); ++i) CHECK(texelsIn(r, a.pages[i], a.uv[i], 64) == before[i]);
    auto extra = std::vector<wb::TextureId>(fs.pages().begin() + 1, fs.pages().end());
    fs.beginFrame();
    CHECK(fs.pageCount() == 1); CHECK(fs.cachedGlyphCount() == 0);
    for (auto id : extra) CHECK_FALSE(r.textures.contains(id));
    CHECK(fs.shape("A", "Inter", 24, 1, {}).dst.size() == 1);
}

TEST_CASE("render evicts only at frame start, and a frame under budget keeps the cache") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{400,100}}); w.root().add<wb::Label>("Hello");
    ctx.update(0); ctx.render(); auto n = fs.cachedGlyphCount();
    ctx.render();
    CHECK(fs.cachedGlyphCount() == n); CHECK(fs.pageCount() == 1);
}

TEST_CASE("render over budget evicts at frame start, then repaints into the first page") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx, {.pageSize = 64, .maxPages = 1});
    auto& w = ctx.createWindow({.size{400,100}}); w.root().add<wb::Label>("Hello");
    ctx.update(0); ctx.render();
    REQUIRE(fs.pageCount() == 1);
    const auto first = fs.pages()[0];
    fs.shape("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "Inter", 24, 1, {});  // outside a frame: soft limit
    REQUIRE(fs.pageCount() >= 2);
    const auto extra = std::vector<wb::TextureId>(fs.pages().begin() + 1, fs.pages().end());
    ctx.render();
    CHECK(fs.pageCount() == 1);
    CHECK(fs.pages()[0] == first);
    for (auto id : extra) CHECK_FALSE(r.textures.contains(id));
    CHECK(fs.cachedGlyphCount() == 5);  // only "Hello", re-rasterized after the eviction
    CHECK(glyphQuadHeight(r, fs) > 0);
}

TEST_CASE("a dpi change re-rasterizes glyphs at the new pixel size") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    auto& fs = wb::text::install(ctx);
    auto& w = ctx.createWindow({.size{400,100}}); w.root().add<wb::Label>("H");
    ctx.update(0); ctx.render(); float h1 = glyphQuadHeight(r, fs);
    w.setDpiScale(2); ctx.update(0); ctx.render(); float h2 = glyphQuadHeight(r, fs);
    CHECK(fs.cachedGlyphCount() == 2);
    CHECK(h2 >= 2 * h1 - 2); CHECK(h2 <= 2 * h1 + 2);
    ctx.setUserScale(1.5f); ctx.update(0); ctx.render();
    CHECK(fs.cachedGlyphCount() == 3);
}

TEST_CASE("glyphs added while suspended reach the renderer on resume, and survive device loss") {
    wb::test::RecordingRenderer r; wb::Context ctx; ctx.setRenderer(&r);
    wb::text::FontSystem fs(ctx);
    fs.shape("A", "Inter", 16, 1, {});
    ctx.suspend(); int updates = r.updateCalls;
    auto q = fs.shape("Q", "Inter", 16, 1, {});
    REQUIRE(q.dst.size() == 1);
    CHECK(r.updateCalls == updates);
    ctx.resume();
    CHECK(coverageAt(r, q.pages[0], q.uv[0], 1024) > 0);
    ctx.deviceLost(); r.textures.clear(); ctx.resume();
    CHECK(coverageAt(r, q.pages[0], q.uv[0], 1024) > 0);
}

TEST_CASE("replacing or destroying the FontSystem frees its pages without touching a dead renderer") {
    wb::test::RecordingRenderer r;
    {
        wb::Context ctx; ctx.setRenderer(&r);
        auto& fs = wb::text::install(ctx); fs.shape("A", "Inter", 16, 1, {});
        auto page = fs.pages()[0];
        ctx.setFontProvider(nullptr);
        CHECK_FALSE(r.textures.contains(page));
        wb::text::install(ctx).shape("B", "Inter", 16, 1, {});
        r.destroyCalls = 0;
    }
    CHECK(r.destroyCalls == 0);
}
