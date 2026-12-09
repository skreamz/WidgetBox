// Context::trimMemory (4d): text layouts, reloadable texture copies and the renderer's share.
// The glyph-page cases need the real FontSystem and live in tests/text/test_memory_trim.cpp.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/theme_file.hpp"
#include "widgetbox/widgets.hpp"

namespace {

// A 4x4 RGBA8 texture whose bytes are 0, 1, 2, ... (so a reload is easy to compare).
constexpr wb::TextureDesc kDesc{4, 4, wb::PixelFormat::RGBA8};
std::vector<std::byte> pattern() {
    std::vector<std::byte> px(4 * 4 * 4);
    for (std::size_t i = 0; i < px.size(); ++i) px[i] = static_cast<std::byte>(i + 1);
    return px;
}

// Counts its calls and returns pattern().
struct CountingReloader {
    int* calls;
    std::optional<std::vector<std::byte>> operator()() const {
        ++*calls;
        return pattern();
    }
};

// A renderer that reports a fixed number of freed bytes and counts the trims.
struct TrimRenderer : wb::test::RecordingRenderer {
    int trims = 0;
    std::size_t trimMemory() override {
        ++trims;
        return 1000;
    }
};

}  // namespace

TEST_CASE("trimMemory frees text layouts and reports them") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto& w = ctx.createWindow({.size{400, 200}});
    auto& col = w.root().add<wb::Column>();
    col.add<wb::Label>("One");
    col.add<wb::Label>("Two");
    col.add<wb::Label>("Three");
    ctx.update(0);
    ctx.render();
    const std::size_t held = ctx.textCache().bytes();
    REQUIRE(held > 0);
    const wb::MemoryTrimReport report = ctx.trimMemory();
    CHECK(report.textLayoutBytes == held);
    CHECK(ctx.textCache().bytes() == 0);
    CHECK(report.total() >= report.textLayoutBytes);
}

TEST_CASE("trimMemory adds the renderer's bytes only while the renderer is usable") {
    TrimRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    CHECK(ctx.trimMemory().rendererBytes == 1000);
    CHECK(r.trims == 1);
    ctx.deviceLost();
    CHECK(ctx.trimMemory().rendererBytes == 0);
    CHECK(r.trims == 1);
}

TEST_CASE("a reloadable texture's CPU copy is dropped and reloaded on device loss") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    const wb::TextureId id = ctx.createTexture(kDesc, pattern());
    int reloads = 0;
    ctx.setTextureReloader(id, CountingReloader{&reloads});
    const wb::MemoryTrimReport report = ctx.trimMemory();
    CHECK(report.imagePixelBytes == pattern().size());
    CHECK(wb::TestAccess::texturePixels(ctx, id).empty());
    CHECK(reloads == 0);
    ctx.deviceLost();
    r.textures.clear();
    ctx.resume();
    CHECK(reloads == 1);
    REQUIRE(r.textures.contains(id));
    CHECK(r.textures.at(id).pixels == pattern());
    CHECK(wb::TestAccess::texturePixels(ctx, id) == pattern());
}

TEST_CASE("a dropped copy is reloaded for setRenderer and for a texture changed while suspended") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    const wb::TextureId id = ctx.createTexture(kDesc, pattern());
    int reloads = 0;
    ctx.setTextureReloader(id, CountingReloader{&reloads});
    CHECK(ctx.trimMemory().imagePixelBytes == pattern().size());
    ctx.setRenderer(&r);  // uploadAllTextures
    CHECK(reloads == 1);
    CHECK(r.textures.at(id).pixels == pattern());

    // Created while suspended, so resume() replays it from the registry (no device loss).
    ctx.suspend();
    const wb::TextureId late = ctx.createTexture(kDesc, pattern());
    int lateReloads = 0;
    ctx.setTextureReloader(late, CountingReloader{&lateReloads});
    CHECK(ctx.trimMemory().imagePixelBytes == 2 * pattern().size());
    ctx.resume();
    CHECK(lateReloads == 1);
    CHECK(r.textures.at(late).pixels == pattern());
}

TEST_CASE("a partial updateTexture reloads a dropped copy first") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    const wb::TextureId id = ctx.createTexture(kDesc, pattern());
    int reloads = 0;
    ctx.setTextureReloader(id, CountingReloader{&reloads});
    ctx.trimMemory();
    const std::vector<std::byte> patch(4, std::byte{0xEE});
    ctx.updateTexture(id, 1, 2, 1, 1, patch);
    CHECK(reloads == 1);
    std::vector<std::byte> expected = pattern();
    for (std::size_t i = 0; i < 4; ++i) expected[(2 * 4 + 1) * 4 + i] = std::byte{0xEE};
    CHECK(wb::TestAccess::texturePixels(ctx, id) == expected);
    CHECK(r.textures.at(id).pixels == expected);

    // An update covering the whole texture needs no reload.
    ctx.trimMemory();
    const std::vector<std::byte> whole(pattern().size(), std::byte{7});
    ctx.updateTexture(id, 0, 0, 4, 4, whole);
    CHECK(reloads == 1);
    CHECK(wb::TestAccess::texturePixels(ctx, id) == whole);
}

TEST_CASE("a reloader returning nullopt gives a transparent texture and one warning") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    const wb::TextureId failing = ctx.createTexture(kDesc, pattern());
    const wb::TextureId wrongSize = ctx.createTexture(kDesc, pattern());
    const wb::TextureId throwing = ctx.createTexture(kDesc, pattern());
    ctx.setTextureReloader(failing, [] { return std::optional<std::vector<std::byte>>{}; });
    ctx.setTextureReloader(wrongSize, [] { return std::optional<std::vector<std::byte>>(std::vector<std::byte>(3)); });
    ctx.setTextureReloader(throwing, []() -> std::optional<std::vector<std::byte>> { throw 1; });
    std::vector<wb::TextureId> warned;
    ctx.textureReloadFailed.connect([&](wb::TextureId id) { warned.push_back(id); });
    const std::vector<std::byte> transparent(pattern().size(), std::byte{0});
    for (int round = 0; round < 2; ++round) {
        CAPTURE(round);
        ctx.trimMemory();
        ctx.deviceLost();
        ctx.resume();
        for (wb::TextureId id : {failing, wrongSize, throwing}) {
            REQUIRE(r.textures.contains(id));
            CHECK(r.textures.at(id).desc.width == 4);
            CHECK(r.textures.at(id).pixels == transparent);
        }
        CHECK(warned.size() == static_cast<std::size_t>(round) * 3);  // reported in update(), not here
        ctx.update(0);
        CHECK(warned.size() == 3);  // once per texture, however often it fails
    }
    CHECK(std::ranges::find(warned, failing) != warned.end());
    CHECK(std::ranges::find(warned, wrongSize) != warned.end());
    CHECK(std::ranges::find(warned, throwing) != warned.end());
}

TEST_CASE("a trimmed context renders the same frame") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    const wb::TextureId id = ctx.createTexture(kDesc, pattern());
    int reloads = 0;
    ctx.setTextureReloader(id, CountingReloader{&reloads});
    auto& w = ctx.createWindow({.size{400, 200}});
    auto& col = w.root().add<wb::Column>();
    col.add<wb::Label>("Score");
    col.add<wb::Button>("OK");
    col.add<wb::Image>(id, wb::Size{4, 4});
    ctx.update(0);
    ctx.render();
    const std::uint64_t before = w.contentHash();
    const wb::DrawList first = r.renderCalls.back()[0].drawList;
    const wb::MemoryTrimReport report = ctx.trimMemory();
    CHECK(report.total() > 0);
    CHECK(ctx.needsRedraw());
    ctx.update(0);
    ctx.render();
    CHECK(w.contentHash() == before);
    const wb::DrawList& second = r.renderCalls.back()[0].drawList;
    CHECK(second.vertices.size() == first.vertices.size());
    CHECK(second.indices == first.indices);
    REQUIRE(second.commands.size() == first.commands.size());
    for (std::size_t i = 0; i < first.commands.size(); ++i) CHECK(second.commands[i].texture == first.commands[i].texture);
    CHECK(reloads == 0);  // the renderer still holds the texture: nothing needed the pixels
    CHECK(r.textures.at(id).pixels == pattern());
}

TEST_CASE("a second trim frees nothing") {
    wb::test::RecordingRenderer r;  // the default RendererBackend::trimMemory frees nothing
    wb::Context ctx;
    ctx.setRenderer(&r);
    const wb::TextureId id = ctx.createTexture(kDesc, pattern());
    int reloads = 0;
    ctx.setTextureReloader(id, CountingReloader{&reloads});
    auto& w = ctx.createWindow({.size{400, 200}});
    w.root().add<wb::Label>("Hello");
    ctx.update(0);
    ctx.render();
    const wb::MemoryTrimReport first = ctx.trimMemory();
    CHECK(first.textLayoutBytes > 0);
    CHECK(first.imagePixelBytes == pattern().size());
    CHECK(first.rendererBytes == 0);
    const wb::MemoryTrimReport second = ctx.trimMemory();
    CHECK(second.total() == 0);
    CHECK(second.textLayoutBytes == 0);
    CHECK(second.glyphPages == 0);
    CHECK(second.imagePixelBytes == 0);
    CHECK(reloads == 0);
}

TEST_CASE("a suspended trim does not render") {
    TrimRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    const wb::TextureId id = ctx.createTexture(kDesc, pattern());
    int reloads = 0;
    ctx.setTextureReloader(id, CountingReloader{&reloads});
    auto& w = ctx.createWindow({.size{400, 200}});
    w.root().add<wb::Label>("Hello");
    ctx.update(0);
    ctx.render();
    ctx.suspend();
    wb::test::clearRedraw(ctx);
    const int renders = r.renderCount, calls = r.textureCalls();
    const wb::MemoryTrimReport report = ctx.trimMemory();
    CHECK(report.textLayoutBytes > 0);
    CHECK(report.imagePixelBytes == pattern().size());
    CHECK(report.rendererBytes == 0);
    CHECK(r.trims == 0);
    CHECK_FALSE(ctx.needsRedraw());
    CHECK(r.renderCount == renders);
    CHECK(r.textureCalls() == calls);
    ctx.render();
    CHECK(r.renderCount == renders);
    // Resuming without a device loss replays nothing for an untouched texture: no reload.
    ctx.resume();
    CHECK(reloads == 0);
    CHECK(ctx.needsRedraw());
}

TEST_CASE("a texture without a reloader keeps its pixels") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    const wb::TextureId plain = ctx.createTexture(kDesc, pattern());
    // Unknown ids, the built-in white texture and external textures take no reloader.
    int reloads = 0;
    ctx.setTextureReloader(wb::TextureId{9999}, CountingReloader{&reloads});
    ctx.setTextureReloader(wb::TextureId{1}, CountingReloader{&reloads});
    const wb::TextureId external = ctx.createExternalTexture(kDesc);
    ctx.setTextureReloader(external, CountingReloader{&reloads});
    const wb::MemoryTrimReport report = ctx.trimMemory();
    CHECK(report.imagePixelBytes == 0);
    CHECK(wb::TestAccess::texturePixels(ctx, plain) == pattern());
    CHECK(wb::TestAccess::texturePixels(ctx, wb::TextureId{1}).size() == 4);

    // A reloader removed (an empty function) after a trim gives the copy back first.
    const wb::TextureId reloadable = ctx.createTexture(kDesc, pattern());
    ctx.setTextureReloader(reloadable, CountingReloader{&reloads});
    ctx.trimMemory();
    ctx.setTextureReloader(reloadable, {});
    CHECK(reloads == 1);
    CHECK(wb::TestAccess::texturePixels(ctx, reloadable) == pattern());
    CHECK(ctx.trimMemory().imagePixelBytes == 0);
}

TEST_CASE("a ThemeFile's file images reload through its read callback after a trim") {
    wb::test::RecordingRenderer r;
    wb::Context ctx;
    ctx.setRenderer(&r);
    auto files = std::make_shared<std::map<std::string, std::string>>();
    (*files)["t/skin.svg"] =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" height=\"4\"><rect width=\"4\" height=\"4\" "
        "fill=\"#ff0000\"/></svg>";
    (*files)["t/theme.wbtheme"] = "@base dark;\nButton { skin: nine-slice(image(\"skin.svg\"), 1); }";
    auto imageReads = std::make_shared<int>(0);
    wb::ThemeFileOptions opts;
    opts.read = [files, imageReads](const std::string& path) -> std::optional<std::string> {
        if (path == "t/skin.svg") ++*imageReads;
        const auto it = files->find(path);
        return it == files->end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    wb::ThemeFile f(ctx, "t/theme.wbtheme", opts);
    REQUIRE(f.ok());
    const auto skin = f.theme()->resolve("Button", "", {}).skin;
    REQUIRE(skin);
    const wb::TextureId id = skin->texture;
    const std::vector<std::byte> uploaded = r.textures.at(id).pixels;
    const int readsAfterParse = *imageReads;
    CHECK(ctx.trimMemory().imagePixelBytes == uploaded.size());
    CHECK(wb::TestAccess::texturePixels(ctx, id).empty());
    ctx.deviceLost();
    r.textures.clear();
    ctx.resume();
    CHECK(*imageReads == readsAfterParse + 1);
    CHECK(r.textures.at(id).pixels == uploaded);

    // The file gone: a transparent texture of the same size, and the warning.
    files->erase("t/skin.svg");
    int warnings = 0;
    ctx.textureReloadFailed.connect([&](wb::TextureId failed) { warnings += failed == id ? 1 : 100; });
    ctx.trimMemory();
    ctx.deviceLost();
    ctx.resume();
    ctx.update(0);
    CHECK(warnings == 1);
    CHECK(r.textures.at(id).pixels == std::vector<std::byte>(uploaded.size(), std::byte{0}));
}
