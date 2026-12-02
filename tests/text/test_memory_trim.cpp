// Context::trimMemory with the real FontSystem (4d): glyph pages the last painted frame does not
// use are dropped; the ones it uses keep their ids and uvs. The core cases are in
// tests/core/test_memory_trim.cpp.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "text_support.hpp"
#include "widgetbox/widgetbox.hpp"

namespace {

void checkSameDrawList(const wb::DrawList& a, const wb::DrawList& b) {
    REQUIRE(a.vertices.size() == b.vertices.size());
    for (std::size_t i = 0; i < a.vertices.size(); ++i) {
        CHECK(a.vertices[i].pos == b.vertices[i].pos);
        CHECK(a.vertices[i].uv == b.vertices[i].uv);
        CHECK(a.vertices[i].color == b.vertices[i].color);
    }
    CHECK(a.indices == b.indices);
    REQUIRE(a.commands.size() == b.commands.size());
    for (std::size_t i = 0; i < a.commands.size(); ++i) {
        CHECK(a.commands[i].texture == b.commands[i].texture);
        CHECK(a.commands[i].effect == b.commands[i].effect);
        CHECK(a.commands[i].clip == b.commands[i].clip);
        CHECK(a.commands[i].indexOffset == b.commands[i].indexOffset);
        CHECK(a.commands[i].indexCount == b.commands[i].indexCount);
    }
}

}  // namespace

TEST_CASE("glyph pages no glyph in the last frame uses are dropped") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto th = std::make_shared<wb::Theme>(ctx.theme());
    th->rule({"Label"}, {.fontSize = 60});
    th->rule({"Button"}, {.fontSize = 60, .fontFamily = std::string("Inter SemiBold")});
    ctx.setTheme(th);
    constexpr int kPage = 128;
    auto& fs = wb::text::install(ctx, {.pageSize = kPage, .maxPages = 64});
    auto& w = ctx.createWindow({.size{2400, 400}});
    auto& col = w.root().add<wb::Column>();
    col.add<wb::Label>("Hello");
    auto& other = col.add<wb::Button>("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    ctx.update(0);
    ctx.render();
    const std::size_t pagesBoth = fs.pageCount();
    REQUIRE(pagesBoth > 2);
    const std::vector<wb::TextureId> oldPages(fs.pages().begin(), fs.pages().end());

    // Only the Label is drawn now.
    other.setVisible(false);
    ctx.update(0);
    ctx.render();
    const wb::DrawList before = r.renderCalls.back()[0].drawList;
    const std::uint64_t generation = fs.atlasGeneration();
    const wb::MemoryTrimReport report = ctx.trimMemory();
    CHECK(report.glyphPages >= 1);
    CHECK(report.glyphBytes == report.glyphPages * kPage * kPage);
    CHECK(fs.atlasGeneration() != generation);
    CHECK(fs.pageCount() == pagesBoth - report.glyphPages);
    // Every page the last frame drew from survives.
    for (const wb::DrawCmd& c : before.commands)
        if (std::ranges::find(oldPages, c.texture) != oldPages.end()) CHECK(std::ranges::find(fs.pages(), c.texture) != fs.pages().end());

    // The visible text keeps its pages and uvs: the next frame is the same draw list.
    ctx.update(0);
    ctx.render();
    checkSameDrawList(before, r.renderCalls.back()[0].drawList);

    // Nothing more to drop.
    const std::uint64_t kept = fs.atlasGeneration();
    const wb::MemoryTrimReport again = ctx.trimMemory();
    CHECK(again.glyphPages == 0);
    CHECK(again.glyphBytes == 0);
    CHECK(fs.atlasGeneration() == kept);

    // The hidden text draws again, rasterised into fresh pages.
    other.setVisible(true);
    ctx.update(0);
    ctx.render();
    CHECK(fs.pageCount() >= pagesBoth - report.glyphPages + 1);
    for (const wb::DrawCmd& c : r.renderCalls.back()[0].drawList.commands)
        if (c.texture != wb::TextureId::Invalid) CHECK(r.textures.contains(c.texture));
}
