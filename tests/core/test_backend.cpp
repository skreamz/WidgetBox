#include <algorithm>
#include <stdexcept>
#include <vector>

#include <doctest/doctest.h>

#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/widgets.hpp"

namespace {
std::vector<std::byte> bytes(std::size_t n, std::byte v = std::byte{7}) { return std::vector<std::byte>(n, v); }
}  // namespace

TEST_CASE("render sends one call with every window") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    ctx.createWindow({.size{100,100}}); ctx.createWindow({.size{50,50}, .dpiScale = 2});
    ctx.update(0); ctx.render();
    REQUIRE(r.renderCalls.size() == 1);
    REQUIRE(r.renderCalls[0].size() == 2);
    CHECK(r.renderCalls[0][1].pixelSize.w == 100);
    CHECK_FALSE(ctx.needsRedraw());
}
TEST_CASE("render output follows windows() order and includes userScale") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    auto& a = ctx.createWindow({.size{10,20}}); auto& b = ctx.createWindow({.size{30,40}, .dpiScale = 2});
    ctx.setUserScale(1.5f);
    ctx.update(0); ctx.render();
    REQUIRE(r.renderCalls[0].size() == 2);
    CHECK(r.renderCalls[0][0].window == a.id());
    CHECK(r.renderCalls[0][1].window == b.id());
    CHECK(r.renderCalls[0][1].scale == doctest::Approx(3.f));
    // pixelSize is size * dpiScale: userScale zooms the content, not the window.
    CHECK(r.renderCalls[0][1].pixelSize.w == doctest::Approx(60.f));
    CHECK(r.renderCalls[0][1].pixelSize.h == doctest::Approx(80.f));
    CHECK(r.renderCalls[0][0].drawList.vertices.empty());  // empty windows are still sent
}
TEST_CASE("userScale shrinks layout space but not the window's pixels") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    ctx.setUserScale(2.0f);
    auto& w = ctx.createWindow({.size{400, 300}});
    auto& panel = w.root().add<wb::Panel>();
    ctx.update(0); ctx.render();
    CHECK(panel.bounds().w == doctest::Approx(200));
    CHECK(panel.bounds().h == doctest::Approx(150));
    REQUIRE(r.renderCalls.size() == 1);
    CHECK(r.renderCalls[0][0].pixelSize.w == doctest::Approx(400));
    CHECK(r.renderCalls[0][0].pixelSize.h == doctest::Approx(300));
    CHECK(r.renderCalls[0][0].scale == doctest::Approx(2));
    CHECK(r.lastMaxVertexX() == doctest::Approx(400).epsilon(0.01));
}
TEST_CASE("dpi change re-lays out and rescales next frame") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    auto& w = ctx.createWindow({.size{100,100}}); w.root().add<wb::Panel>();
    ctx.update(0); ctx.render();
    CHECK(r.lastMaxVertexX() == doctest::Approx(100).epsilon(0.01));
    w.setDpiScale(2.0f); CHECK(ctx.needsRedraw());
    ctx.update(0); ctx.render();
    CHECK(r.lastMaxVertexX() == doctest::Approx(200).epsilon(0.01));
}
TEST_CASE("resize requests a redraw") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100,100}});
    ctx.update(0); ctx.render();
    w.resize({200, 100}); CHECK(ctx.needsRedraw());
}
TEST_CASE("render clears the redraw flag") {
    wb::Context ctx; ctx.createWindow({});
    CHECK(ctx.needsRedraw());
    ctx.render();
    CHECK_FALSE(ctx.needsRedraw());
}
TEST_CASE("textures are re-uploaded after device loss and resume") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    std::vector<std::byte> px(4 * 4 * 4);
    auto id = ctx.createTexture({4, 4, wb::PixelFormat::RGBA8}, px);
    CHECK(static_cast<std::uint32_t>(id) >= 2);
    ctx.suspend(); ctx.deviceLost();
    r.textures.clear();
    ctx.update(0); ctx.render(); CHECK(r.renderCalls.empty());   // suspended
    CHECK_FALSE(ctx.needsRedraw());
    ctx.resume();
    CHECK(r.textures.contains(id));
    CHECK(r.textures.contains(wb::TextureId{1}));
    CHECK(ctx.needsRedraw());
}
TEST_CASE("resume without changes or deviceLost makes no texture calls") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    auto id = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    int calls = r.textureCalls();
    ctx.suspend(); ctx.resume();
    CHECK(r.textureCalls() == calls);
    CHECK(r.createCalls == 2);
    CHECK(r.textures.contains(id));
    CHECK(r.textures.size() == 2);
    CHECK(ctx.needsRedraw());
}
TEST_CASE("resume replays textures destroyed while suspended") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    auto id = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    auto updated = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    auto keep = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    ctx.suspend();
    ctx.destroyTexture(id);
    ctx.updateTexture(updated, 0, 0, 1, 1, bytes(1, std::byte{5}));
    ctx.destroyTexture(updated);  // updated, then destroyed: only the destroy is replayed
    int creates = r.createCalls;
    CHECK(r.destroyCalls == 0);
    ctx.resume();
    CHECK(r.destroyCalls == 2);
    CHECK(r.createCalls == creates);
    CHECK_FALSE(r.textures.contains(id));
    CHECK_FALSE(r.textures.contains(updated));
    CHECK(r.textures.contains(keep));
}
TEST_CASE("resume replaces only textures created or updated while suspended") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    auto untouched = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    auto updated = ctx.createTexture({2, 1, wb::PixelFormat::R8}, bytes(2));
    ctx.suspend();
    ctx.updateTexture(updated, 1, 0, 1, 1, bytes(1, std::byte{9}));
    ctx.updateTexture(updated, 0, 0, 1, 1, bytes(1, std::byte{8}));
    auto fresh = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1, std::byte{4}));
    auto transient = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    ctx.destroyTexture(transient);  // never reached the renderer: nothing to replay
    int creates = r.createCalls, destroys = r.destroyCalls;
    ctx.resume();
    CHECK(r.createCalls == creates + 2);
    CHECK(r.destroyCalls == destroys);
    REQUIRE(r.textures.contains(updated));
    CHECK(r.textures[updated].pixels == std::vector<std::byte>{std::byte{8}, std::byte{9}});
    REQUIRE(r.textures.contains(fresh));
    CHECK(r.textures[fresh].pixels[0] == std::byte{4});
    CHECK(r.textures.contains(untouched));
    CHECK_FALSE(r.textures.contains(transient));
}
TEST_CASE("suspend, deviceLost, resume re-creates every texture") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    ctx.suspend(); ctx.deviceLost();
    int creates = r.createCalls;
    ctx.resume();
    CHECK(r.createCalls == creates + 3);  // the built-in white texture and both user textures
}
TEST_CASE("a renderer attached while suspended gets every texture on resume") {
    wb::Context ctx;
    auto id = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    ctx.suspend();
    wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    CHECK(r.textureCalls() == 0);
    ctx.resume();
    CHECK(r.textures.contains(id));
    CHECK(r.textures.contains(wb::TextureId{1}));
}
TEST_CASE("suspended texture changes touch only the registry") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    ctx.suspend();
    int calls = r.textureCalls();
    auto id = ctx.createTexture({2, 2, wb::PixelFormat::R8}, bytes(4));
    ctx.updateTexture(id, 0, 0, 1, 1, bytes(1, std::byte{9}));
    auto gone = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    ctx.destroyTexture(gone);
    ctx.render();
    CHECK(r.textureCalls() == calls);
    CHECK(r.renderCalls.empty());
    ctx.resume();
    REQUIRE(r.textures.contains(id));
    CHECK_FALSE(r.textures.contains(gone));
    CHECK(r.textures[id].pixels[0] == std::byte{9});
    CHECK(r.textures[id].pixels[1] == std::byte{7});
}
TEST_CASE("built-in white texture 1 exists and cannot be destroyed") {
    wb::Context ctx; wb::test::RecordingRenderer r;
    ctx.setRenderer(&r);  // a late renderer gets everything
    REQUIRE(r.textures.contains(wb::TextureId{1}));
    auto& t = r.textures[wb::TextureId{1}];
    CHECK(t.desc.width == 1); CHECK(t.desc.height == 1);
    CHECK(t.desc.format == wb::PixelFormat::RGBA8);
    CHECK(t.pixels == bytes(4, std::byte{255}));
    ctx.destroyTexture(wb::TextureId{1});
    CHECK(r.textures.contains(wb::TextureId{1}));
    CHECK(r.destroyCalls == 0);
}
TEST_CASE("setRenderer uploads existing textures and null detaches") {
    wb::Context ctx;
    auto id = ctx.createTexture({2, 1, wb::PixelFormat::RGBA8}, bytes(8));
    CHECK(static_cast<std::uint32_t>(id) == 2);
    wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    CHECK(r.textures.contains(id));
    ctx.setRenderer(nullptr);
    ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    ctx.render();
    CHECK(r.createCalls == 2);
    CHECK(r.renderCalls.empty());
}
TEST_CASE("texture validation") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    int base = r.createCalls;
    CHECK(ctx.createTexture({0, 4, wb::PixelFormat::R8}, bytes(0)) == wb::TextureId::Invalid);
    CHECK(ctx.createTexture({4, -1, wb::PixelFormat::R8}, bytes(0)) == wb::TextureId::Invalid);
    CHECK(ctx.createTexture({2, 2, wb::PixelFormat::RGBA8}, bytes(4)) == wb::TextureId::Invalid);
    CHECK(ctx.createTexture({2, 2, wb::PixelFormat::R8}, bytes(5)) == wb::TextureId::Invalid);
    CHECK(r.createCalls == base);
    auto id = ctx.createTexture({2, 2, wb::PixelFormat::R8}, bytes(4));
    REQUIRE(id != wb::TextureId::Invalid);
    int up = r.updateCalls;
    ctx.updateTexture(id, 1, 1, 2, 1, bytes(2));   // out of bounds
    ctx.updateTexture(id, -1, 0, 1, 1, bytes(1));
    ctx.updateTexture(id, 0, 0, 1, 1, bytes(2));   // wrong size
    ctx.updateTexture(id, 0, 0, 0, 1, bytes(0));
    ctx.updateTexture(wb::TextureId{99}, 0, 0, 1, 1, bytes(1));
    CHECK(r.updateCalls == up);
    ctx.updateTexture(id, 1, 1, 1, 1, bytes(1, std::byte{3}));
    CHECK(r.updateCalls == up + 1);
    int d = r.destroyCalls;
    ctx.destroyTexture(wb::TextureId{99});
    CHECK(r.destroyCalls == d);
    ctx.destroyTexture(id);
    CHECK(r.destroyCalls == d + 1);
    CHECK_FALSE(r.textures.contains(id));
}
TEST_CASE("detached window asks platform, falls back when unsupported") {
    wb::Context ctx; wb::test::FakePlatform p; p.multi = false; ctx.setPlatform(&p);
    auto& w = ctx.createWindow({.detached = true});
    CHECK(w.isFallbackFloating()); CHECK(p.created.empty());
    p.multi = true; auto& w2 = ctx.createWindow({.detached = true});
    CHECK_FALSE(w2.isFallbackFloating()); CHECK(p.created.size() == 1);
}
TEST_CASE("non-detached windows never reach the platform, no platform means fallback") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& host = ctx.createWindow({});
    CHECK_FALSE(host.isFallbackFloating()); CHECK(p.created.empty());
    ctx.setPlatform(nullptr);
    CHECK(ctx.createWindow({.detached = true}).isFallbackFloating());
}
TEST_CASE("a throwing platform createWindow leaves no window behind") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& host = ctx.createWindow({});
    p.throwOnCreate = true;
    CHECK_THROWS_AS(ctx.createWindow({.detached = true}), std::runtime_error);
    CHECK(ctx.windows().size() == 1);
    CHECK(ctx.windows()[0] == &host);
    CHECK(wb::test::ownedWindows(ctx) == 1);
    CHECK(p.destroyed.empty());
    p.throwOnCreate = false;
    auto& det = ctx.createWindow({.detached = true});
    CHECK(ctx.windows().size() == 2);
    CHECK(wb::test::ownedWindows(ctx) == 2);
    ctx.update(0); ctx.render();
    ctx.destroyWindow(det);
    CHECK(p.destroyed.size() == 1);
}
TEST_CASE("destroying a platform window destroys it on the platform") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& host = ctx.createWindow({});
    auto& det = ctx.createWindow({.detached = true});
    auto id = det.id();
    ctx.destroyWindow(host);
    CHECK(p.destroyed.empty());
    ctx.destroyWindow(det);
    REQUIRE(p.destroyed.size() == 1);
    CHECK(p.destroyed[0] == id);
}
TEST_CASE("renderer destroying a window mid-render is deferred") {
    struct Killer : wb::test::RecordingRenderer {
        wb::Context* ctx = nullptr;
        void render(std::span<const wb::FrameOutput> o) override {
            ctx->destroyWindow(*ctx->windows()[0]);
            wb::test::RecordingRenderer::render(o);
            CHECK(o[0].drawList != nullptr);
            CHECK(ctx->windows().size() == 2);
        }
    } k;
    wb::Context ctx; k.ctx = &ctx; ctx.setRenderer(&k);
    ctx.createWindow({}); ctx.createWindow({});
    ctx.update(0); ctx.render();
    CHECK(ctx.windows().size() == 1);
}
TEST_CASE("headless: no renderer, render() still paints and clears redraw") {
    wb::Context ctx; ctx.createWindow({}); ctx.update(0); ctx.render();
    CHECK_FALSE(ctx.needsRedraw());
}

TEST_CASE("render calls the font provider's beginFrame once per frame") {
    struct Counting : wb::MonoTestFont { int frames = 0; void beginFrame() override { ++frames; } };
    wb::Context ctx; auto c = std::make_unique<Counting>(); auto* raw = c.get();
    ctx.setFontProvider(std::move(c)); ctx.createWindow({});
    ctx.render(); ctx.render();
    CHECK(raw->frames == 2);
}
TEST_CASE("beginFrame is not called while suspended or device-lost") {
    struct Counting : wb::MonoTestFont { int frames = 0; void beginFrame() override { ++frames; } };
    wb::Context ctx; auto c = std::make_unique<Counting>(); auto* raw = c.get();
    ctx.setFontProvider(std::move(c)); ctx.createWindow({});
    ctx.suspend(); ctx.render();
    CHECK(raw->frames == 0);
    ctx.resume(); ctx.deviceLost(); ctx.render();
    CHECK(raw->frames == 0);
    ctx.resume(); ctx.render();
    CHECK(raw->frames == 1);
}
TEST_CASE("a font provider may destroy its textures in its destructor during ~Context") {
    wb::test::RecordingRenderer r;
    std::size_t registeredInDtor = 99, registeredAfterCreate = 0;
    struct Owning : wb::MonoTestFont {
        wb::Context& c; wb::TextureId t; std::size_t& seen;
        Owning(wb::Context& cx, std::size_t& s, std::size_t& afterCreate) : c(cx), seen(s) {
            std::byte px[1]{}; t = c.createTexture({1, 1, wb::PixelFormat::R8}, px);
            afterCreate = wb::test::registeredTextures(c);
        }
        ~Owning() override { seen = wb::test::registeredTextures(c); c.destroyTexture(t); }
    };
    {
        wb::Context ctx; ctx.setRenderer(&r);
        ctx.setFontProvider(std::make_unique<Owning>(ctx, registeredInDtor, registeredAfterCreate));
        r.destroyCalls = 0;
    }
    // The registry (holding the provider's texture) must still be alive when the provider dies.
    CHECK(registeredInDtor == registeredAfterCreate);
    CHECK(r.destroyCalls == 0);  // ~Context never calls the renderer
}
