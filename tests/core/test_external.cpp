#include <cstddef>
#include <vector>

#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/context.hpp"

namespace {
std::vector<std::byte> bytes(std::size_t n) { return std::vector<std::byte>(n, std::byte{7}); }
constexpr wb::TextureDesc kDesc{8, 8, wb::PixelFormat::RGBA8};
}  // namespace

TEST_CASE("external textures are never uploaded, updated or replayed") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    const int base = r.createCalls;
    const auto id = ctx.createExternalTexture(kDesc);
    REQUIRE(id != wb::TextureId::Invalid);
    CHECK(r.createCalls == base);
    CHECK(r.textureCalls() == base);

    ctx.updateTexture(id, 0, 0, 1, 1, bytes(4));
    CHECK(r.updateCalls == 0);

    ctx.deviceLost();
    ctx.resume();
    CHECK(r.createCalls == base + static_cast<int>(wb::test::registeredTextures(ctx)) - 1);
    CHECK_FALSE(r.textures.contains(id));

    const int calls = r.textureCalls();
    ctx.suspend();
    ctx.updateTexture(id, 0, 0, 1, 1, bytes(4));
    ctx.resume();
    CHECK(r.textureCalls() == calls);

    ctx.suspend();
    const auto late = ctx.createExternalTexture(kDesc);  // created while suspended: nothing to replay
    REQUIRE(late != wb::TextureId::Invalid);
    ctx.resume();
    CHECK(r.textureCalls() == calls);

    wb::test::RecordingRenderer second; ctx.setRenderer(&second);
    CHECK(second.createCalls == static_cast<int>(wb::test::registeredTextures(ctx)) - 2);
    CHECK_FALSE(second.textures.contains(id));
    CHECK_FALSE(second.textures.contains(late));
}

TEST_CASE("createExternalTexture rejects a non-positive size") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    const auto before = wb::test::registeredTextures(ctx);
    CHECK(ctx.createExternalTexture({0, 8, wb::PixelFormat::RGBA8}) == wb::TextureId::Invalid);
    CHECK(ctx.createExternalTexture({8, -1, wb::PixelFormat::RGBA8}) == wb::TextureId::Invalid);
    CHECK(wb::test::registeredTextures(ctx) == before);
    CHECK(r.textureCalls() == 1);  // only the built-in white texture
}

TEST_CASE("destroying an external texture tells the renderer and requests a redraw") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    const auto id = ctx.createExternalTexture(kDesc);
    const auto before = wb::test::registeredTextures(ctx);
    wb::test::clearRedraw(ctx);
    ctx.destroyTexture(id);
    CHECK(ctx.needsRedraw());
    CHECK(r.destroyCalls == 1);
    CHECK(wb::test::registeredTextures(ctx) == before - 1);
    ctx.destroyTexture(id);  // unknown now
    CHECK(r.destroyCalls == 1);
}

TEST_CASE("an external texture destroyed while suspended is forgotten by the renderer on resume") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);

    SUBCASE("created before the suspension") {
        const auto id = ctx.createExternalTexture(kDesc);
        ctx.suspend();
        ctx.destroyTexture(id);
        CHECK(r.destroyCalls == 0);
        ctx.resume();
        CHECK(r.destroyCalls == 1);
    }
    SUBCASE("created and destroyed within one suspension") {
        ctx.suspend();
        const auto id = ctx.createExternalTexture(kDesc);
        ctx.destroyTexture(id);  // the host may have bound it on the renderer meanwhile
        CHECK(r.destroyCalls == 0);
        ctx.resume();
        CHECK(r.destroyCalls == 1);
    }
    SUBCASE("destroyed during deviceLost") {
        const auto id = ctx.createExternalTexture(kDesc);
        ctx.deviceLost();
        ctx.destroyTexture(id);
        CHECK(r.destroyCalls == 0);
        const int creates = r.createCalls;
        ctx.resume();  // the full-upload path still unbinds it
        CHECK(r.destroyCalls == 1);
        CHECK(r.createCalls == creates + static_cast<int>(wb::test::registeredTextures(ctx)));
    }
    SUBCASE("destroyed while suspended and device-lost") {
        const auto id = ctx.createExternalTexture(kDesc);
        ctx.suspend();
        ctx.deviceLost();
        ctx.destroyTexture(id);
        ctx.resume();
        CHECK(r.destroyCalls == 1);
    }
}

TEST_CASE("an external texture destroyed while detached is forgotten when a renderer is attached again") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    const auto id = ctx.createExternalTexture(kDesc);

    SUBCASE("detach, destroy, re-attach") {
        ctx.setRenderer(nullptr);
        ctx.destroyTexture(id);
        CHECK(r.destroyCalls == 0);
        ctx.setRenderer(&r);
        CHECK(r.destroyCalls == 1);
        ctx.suspend(); ctx.resume();  // sent once only
        CHECK(r.destroyCalls == 1);
    }
    SUBCASE("suspend, detach, destroy, resume, re-attach") {
        ctx.suspend();
        ctx.setRenderer(nullptr);
        ctx.destroyTexture(id);
        ctx.resume();  // no renderer: the destroy is kept
        CHECK(r.destroyCalls == 0);
        ctx.setRenderer(&r);
        CHECK(r.destroyCalls == 1);
        ctx.suspend(); ctx.resume();
        CHECK(r.destroyCalls == 1);
    }
}
