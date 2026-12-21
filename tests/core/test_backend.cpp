#include <algorithm>
#include <cmath>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "dock_detail.hpp"
#include "test_support.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/painter.hpp"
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

TEST_CASE("setTitle and setScreenRect forward to the platform for any window") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& w = ctx.createWindow({.title = "a"});
    CHECK(w.title() == "a");
    w.setTitle("b"); w.setScreenRect({10, 20, 300, 200});
    CHECK(w.title() == "b"); CHECK(p.titles.back().second == "b"); CHECK(p.titles.back().first == w.id());
    CHECK(p.rects.back().second.w == 300); CHECK(p.rects.back().second.x == 10);
    CHECK(w.size().w == 300); CHECK(w.size().h == 200);
}
TEST_CASE("setTitle and setScreenRect work without a platform") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.title = "a"});
    w.setTitle("z"); w.setScreenRect({0, 0, 120, 90});
    CHECK(w.title() == "z"); CHECK(w.size().w == 120); CHECK(w.size().h == 90);
}
TEST_CASE("setPlatform moves detached windows to the new platform") {
    wb::Context ctx; wb::test::FakePlatform a, b; ctx.setPlatform(&a);
    auto& w = ctx.createWindow({.title = "t", .size{320, 240}, .detached = true});
    w.setTitle("renamed"); w.resize({400, 300});
    auto& plain = ctx.createWindow({});
    ctx.setPlatform(&b);
    CHECK(a.destroyed == std::vector{w.id()}); CHECK(b.created == std::vector{w.id()});
    REQUIRE(b.createdDescs.size() == 1);
    CHECK(b.createdDescs[0].title == "renamed");
    CHECK(b.createdDescs[0].size.w == 400); CHECK(b.createdDescs[0].size.h == 300);
    CHECK(b.createdDescs[0].detached);
    CHECK_FALSE(w.isFallbackFloating());
    CHECK_FALSE(plain.isFallbackFloating());
    ctx.destroyWindow(w);
    CHECK(b.destroyed.size() == 1); CHECK(a.destroyed.size() == 1);
}
TEST_CASE("setPlatform from a handler while a window is destroyed is refused") {
    wb::Context ctx; wb::test::FakePlatform a, b; ctx.setPlatform(&a);
    ctx.createWindow({});
    auto& det = ctx.createWindow({.detached = true});
    const auto id = det.id();
    bool threw = false;
    wb::ScopedConnection c = wb::detail::WindowGoingHook::of(ctx).connect([&](wb::Window&) {
        try {
            ctx.setPlatform(&b);
        } catch (const std::logic_error&) {
            threw = true;
        }
    });
    ctx.destroyWindow(det);
    CHECK(threw);
    CHECK(ctx.platform() == &a);
    CHECK(a.destroyed == std::vector{id});  // the platform that created it destroys it
    CHECK(b.destroyed.empty());
    c.disconnect();
    ctx.setPlatform(&b);  // allowed again afterwards
    CHECK(ctx.platform() == &b);
}
TEST_CASE("setPlatform to a single-window platform floats detached windows, and back again") {
    wb::Context ctx; wb::test::FakePlatform a, single, c; single.multi = false;
    ctx.setPlatform(&a);
    auto& w = ctx.createWindow({.detached = true});
    ctx.setPlatform(&single);
    CHECK(a.destroyed == std::vector{w.id()}); CHECK(single.created.empty());
    CHECK(w.isFallbackFloating());
    ctx.setPlatform(&c);
    CHECK(c.created == std::vector{w.id()}); CHECK(single.destroyed.empty());
    CHECK_FALSE(w.isFallbackFloating());
}
TEST_CASE("setPlatform(nullptr) releases detached windows and floats them, same platform is a no-op") {
    wb::Context ctx; wb::test::FakePlatform a; ctx.setPlatform(&a);
    auto& w = ctx.createWindow({.detached = true});
    ctx.setPlatform(&a);
    CHECK(a.destroyed.empty()); CHECK(a.created.size() == 1); CHECK_FALSE(w.isFallbackFloating());
    ctx.setPlatform(nullptr);
    CHECK(a.destroyed == std::vector{w.id()});
    CHECK(w.isFallbackFloating());
    ctx.destroyWindow(w);
    CHECK(a.destroyed.size() == 1);  // no platform window left to destroy
}
TEST_CASE("a throwing createWindow during setPlatform leaves the window floating") {
    wb::Context ctx; wb::test::FakePlatform a, b; ctx.setPlatform(&a);
    auto& w = ctx.createWindow({.detached = true});
    auto& w2 = ctx.createWindow({.detached = true});
    b.throwOnCreate = true;
    CHECK_NOTHROW(ctx.setPlatform(&b));
    CHECK(w.isFallbackFloating()); CHECK(w2.isFallbackFloating());
    CHECK(ctx.windows().size() == 2);
    ctx.destroyWindow(w);
    CHECK(b.destroyed.empty());
}
TEST_CASE("a throwing platform destroyWindow still tears the window down, then rethrows") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& det = ctx.createWindow({.detached = true});
    int destroyed = 0;
    det.root().destroyed.connect([&] { ++destroyed; });
    det.root().add<wb::Widget>().destroyed.connect([&] { ++destroyed; });
    p.throwOnDestroy = true;
    CHECK_THROWS_AS(ctx.destroyWindow(det), std::runtime_error);
    CHECK(destroyed == 2);
    CHECK(ctx.windows().empty());
    CHECK(wb::test::ownedWindows(ctx) == 0);
    CHECK(p.destroyed.size() == 1);
}
TEST_CASE("setPlatform swallows a throwing destroyWindow on the old platform and re-homes the window") {
    wb::Context ctx; wb::test::FakePlatform a, b; ctx.setPlatform(&a);
    auto& w = ctx.createWindow({.detached = true});
    a.throwOnDestroy = true;
    CHECK_NOTHROW(ctx.setPlatform(&b));
    CHECK(a.destroyed == std::vector{w.id()});
    CHECK(b.created == std::vector{w.id()});
    CHECK_FALSE(w.isFallbackFloating());
    ctx.setPlatform(nullptr);
}
TEST_CASE("platform windows clear their background by default, others do not, desc overrides") {
    wb::Context ctx; wb::test::FakePlatform p;
    CHECK_FALSE(ctx.createWindow({}).clearBackground());
    CHECK_FALSE(ctx.createWindow({.detached = true}).clearBackground());  // no platform: floats
    ctx.setPlatform(&p);
    CHECK_FALSE(ctx.createWindow({}).clearBackground());
    auto& det = ctx.createWindow({.detached = true});
    CHECK(det.clearBackground());
    CHECK_FALSE(ctx.createWindow({.detached = true, .clearBackground = false}).clearBackground());
    CHECK(ctx.createWindow({.clearBackground = true}).clearBackground());
    // resolved once: a platform swap does not change it
    wb::test::FakePlatform single; single.multi = false;
    ctx.setPlatform(&single);
    CHECK(det.clearBackground());
}
TEST_CASE("destroyTexture requests a redraw") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    auto id = ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    wb::test::clearRedraw(ctx);
    ctx.destroyTexture(wb::TextureId{99});
    CHECK_FALSE(ctx.needsRedraw());
    ctx.destroyTexture(id);
    CHECK(ctx.needsRedraw());
}
TEST_CASE("deviceLost alone stops renderer calls until resume re-creates every texture") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    ctx.createWindow({});
    ctx.deviceLost();
    const auto frames = r.renderCalls.size();
    ctx.render();
    CHECK(r.renderCalls.size() == frames);
    const int before = r.createCalls;
    ctx.createTexture({1, 1, wb::PixelFormat::R8}, bytes(1));
    CHECK(r.createCalls == before);
    ctx.resume();
    CHECK(r.createCalls - before == static_cast<int>(wb::test::registeredTextures(ctx)));
    CHECK(wb::test::registeredTextures(ctx) == 3);
    ctx.render();
    CHECK(r.renderCalls.size() == frames + 1);
}
TEST_CASE("resize and setDpiScale are no-ops for unchanged values") {
    wb::Context ctx; auto& w = ctx.createWindow({.size{100, 80}, .dpiScale = 2});
    ctx.update(0); ctx.render();
    CHECK_FALSE(ctx.needsRedraw());
    w.resize({100, 80}); w.setDpiScale(2);
    CHECK_FALSE(ctx.needsRedraw());
    w.resize({-5, std::nanf("")});  // cleans to {0, 0}, a change
    ctx.update(0);
    CHECK(ctx.needsRedraw());
    ctx.render(); w.resize({0, 0});
    CHECK_FALSE(ctx.needsRedraw());
    w.setDpiScale(0);  // invalid
    CHECK_FALSE(ctx.needsRedraw());
    w.setDpiScale(3);
    ctx.update(0);
    CHECK(ctx.needsRedraw());
}

namespace {
struct PaintCounter : wb::Widget {
    int* n;
    explicit PaintCounter(int* count) : n(count) {}
    void paintContent(wb::Painter&) override { ++*n; }
};
// Creates a texture on its first paint, then always draws it. Twin of MakesTexture in
// tests/sdl3/gpu/gpu_support.hpp (a separate executable).
struct MakesTexture : wb::Widget {
    wb::TextureId id = wb::TextureId::Invalid;
    void paintContent(wb::Painter& p) override {
        if (id == wb::TextureId::Invalid) {
            const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
            id = context()->createTexture({1, 1, wb::PixelFormat::RGBA8}, red);
        }
        p.image(id, bounds(), {0, 0, 1, 1});
    }
};
}  // namespace

TEST_CASE("prepareFrame paints every window once and render reuses it without painting") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    int n = 0;
    ctx.createWindow({.size{100, 100}}).root().add<PaintCounter>(&n);
    ctx.createWindow({.size{50, 50}, .dpiScale = 2}).root().add<PaintCounter>(&n);
    ctx.update(0);
    CHECK_FALSE(ctx.framePrepared());
    ctx.prepareFrame();
    CHECK(n == 2);
    CHECK(r.renderCalls.empty());
    CHECK(ctx.framePrepared());
    CHECK(ctx.needsRedraw());  // prepareFrame leaves the redraw flag alone
    ctx.render();
    CHECK(n == 2);
    REQUIRE(r.renderCalls.size() == 1);
    REQUIRE(r.renderCalls[0].size() == 2);
    CHECK(r.renderCalls[0][1].pixelSize.w == doctest::Approx(100.f));
    CHECK(r.renderCalls[0][1].scale == doctest::Approx(2.f));
    CHECK_FALSE(ctx.framePrepared());
    CHECK_FALSE(ctx.needsRedraw());
    ctx.render();  // consumed: the next render paints again
    CHECK(n == 4);
}
TEST_CASE("prepareFrame hands the renderer the frame it painted, and render does not") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    int n = 0;
    auto& a = ctx.createWindow({.size{100, 100}});
    a.root().add<PaintCounter>(&n);
    auto& b = ctx.createWindow({.size{50, 50}});
    ctx.update(0);
    ctx.prepareFrame();
    REQUIRE(r.prepareCalls.size() == 1);
    REQUIRE(r.prepareCalls[0].size() == 2);
    CHECK(r.prepareCalls[0][0].first == a.id());
    CHECK(r.prepareCalls[0][1].first == b.id());
    ctx.render();
    CHECK(r.prepareCalls.size() == 1);
    REQUIRE(r.renderCalls.size() == 1);
    CHECK(r.renderCalls[0][0].drawList.commands.size() == r.prepareCalls[0][0].second);
    ctx.render();  // no prepareFrame: render paints and draws, and the renderer prepares nothing
    CHECK(r.prepareCalls.size() == 1);
}
TEST_CASE("textures created while painting are created in prepareFrame, never in render") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    auto& m = ctx.createWindow({.size{100, 100}}).root().add<MakesTexture>();
    ctx.update(0);
    const int base = r.createCalls;
    ctx.prepareFrame();
    CHECK(r.createCalls == base + 1);
    ctx.render();
    CHECK(r.createCalls == base + 1);
    REQUIRE(r.renderCalls.size() == 1);
    const auto& cmds = r.renderCalls[0][0].drawList.commands;
    CHECK(std::any_of(cmds.begin(), cmds.end(), [&](const wb::DrawCmd& c) { return c.texture == m.id; }));
}
TEST_CASE("font beginFrame runs in prepareFrame and not again in render") {
    struct Counting : wb::MonoTestFont { int frames = 0; void beginFrame() override { ++frames; } };
    wb::Context ctx; auto c = std::make_unique<Counting>(); auto* raw = c.get();
    ctx.setFontProvider(std::move(c)); ctx.createWindow({});
    ctx.prepareFrame();
    CHECK(raw->frames == 1);
    ctx.render();
    CHECK(raw->frames == 1);
}
TEST_CASE("update and window changes discard a prepared frame") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    int n = 0;
    auto& w = ctx.createWindow({.size{100, 100}});
    w.root().add<PaintCounter>(&n);
    auto& second = ctx.createWindow({.size{100, 100}});
    second.root().add<PaintCounter>(&n);
    ctx.update(0);

    ctx.prepareFrame(); ctx.update(0); ctx.render();
    CHECK(n == 4);

    ctx.prepareFrame(); ctx.destroyWindow(second);
    CHECK_FALSE(ctx.framePrepared());
    ctx.render();
    CHECK(n == 7);  // prepareFrame painted 2, render repainted the remaining window
    CHECK(r.renderCalls.back().size() == 1);

    ctx.prepareFrame(); ctx.createWindow({}); ctx.render();
    CHECK(r.renderCalls.back().size() == 2);
    CHECK(n == 9);

    ctx.prepareFrame(); w.resize({120, 100});
    CHECK_FALSE(ctx.framePrepared());
    ctx.render();
    CHECK(n == 11);
    CHECK(r.renderCalls.back()[0].pixelSize.w == doctest::Approx(120.f));

    ctx.prepareFrame(); w.resize({120, 100});  // unchanged: the frame survives
    CHECK(ctx.framePrepared());
    w.setDpiScale(1.0f);
    CHECK(ctx.framePrepared());
    w.setDpiScale(2.0f);
    CHECK_FALSE(ctx.framePrepared());

    ctx.prepareFrame(); ctx.setUserScale(1.0f);
    CHECK(ctx.framePrepared());
    ctx.setUserScale(1.5f);
    CHECK_FALSE(ctx.framePrepared());

    ctx.prepareFrame(); ctx.setTheme(nullptr);
    CHECK_FALSE(ctx.framePrepared());
    ctx.prepareFrame(); ctx.setFontProvider(nullptr);
    CHECK_FALSE(ctx.framePrepared());
    ctx.prepareFrame(); ctx.suspend();
    CHECK_FALSE(ctx.framePrepared());
    ctx.resume();
    ctx.prepareFrame(); ctx.deviceLost();
    CHECK_FALSE(ctx.framePrepared());
}
TEST_CASE("a change between prepareFrame and render keeps its redraw request and shows next frame") {
    // Paints a bar `width` wide; changing it invalidates paint, as a setText would.
    struct Bar : wb::Widget {
        float width = 10;
        void set(float w) { width = w; invalidatePaint(); }
        void paintContent(wb::Painter& p) override { p.fillRect({0, 0, width, 10}, {255, 0, 0, 255}); }
    };
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    auto& bar = ctx.createWindow({.size{100, 100}}).root().add<Bar>();
    ctx.update(0);
    ctx.prepareFrame();
    bar.set(50);
    ctx.render();
    CHECK(r.lastMaxVertexX() == doctest::Approx(10).epsilon(0.01));  // the prepared frame
    CHECK(ctx.needsRedraw());
    ctx.update(0); ctx.render();
    CHECK(r.lastMaxVertexX() == doctest::Approx(50).epsilon(0.01));
    CHECK_FALSE(ctx.needsRedraw());

    ctx.prepareFrame(); ctx.render();  // no change in between: the flag clears
    CHECK_FALSE(ctx.needsRedraw());
}
TEST_CASE("prepareFrame does nothing while suspended or device-lost") {
    wb::Context ctx; wb::test::RecordingRenderer r; ctx.setRenderer(&r);
    int n = 0;
    ctx.createWindow({.size{100, 100}}).root().add<PaintCounter>(&n);
    ctx.update(0);
    ctx.suspend(); ctx.prepareFrame();
    CHECK(n == 0);
    CHECK_FALSE(ctx.framePrepared());
    ctx.resume(); ctx.deviceLost(); ctx.prepareFrame();
    CHECK(n == 0);
    CHECK_FALSE(ctx.framePrepared());
}
TEST_CASE("a throwing destroyWindow during a deferred flush propagates from update instead of terminating") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& a = ctx.createWindow({.detached = true});
    auto& b = ctx.createWindow({.detached = true});
    a.root().destroyed.connect([&] { ctx.destroyWindow(b); });
    p.throwOnDestroy = true;
    ctx.post([&] { ctx.destroyWindow(a); });
    CHECK_THROWS_AS(ctx.update(0), std::runtime_error);
    CHECK(ctx.windows().empty());
    CHECK(p.destroyed.size() == 2);  // the flush went on after the first throw
    CHECK_NOTHROW(ctx.update(0));
}
TEST_CASE("a deferred-flush error stored during render is rethrown by render") {
    struct Killer : wb::test::RecordingRenderer {
        wb::Context* ctx = nullptr;
        void render(std::span<const wb::FrameOutput> o) override {
            if (!ctx->windows().empty()) ctx->destroyWindow(*ctx->windows()[0]);
            wb::test::RecordingRenderer::render(o);
        }
    } k;
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    k.ctx = &ctx; ctx.setRenderer(&k);
    ctx.createWindow({.detached = true});
    p.throwOnDestroy = true;
    CHECK_THROWS_AS(ctx.render(), std::runtime_error);
    CHECK(ctx.windows().empty());
    CHECK_NOTHROW(ctx.render());
}
TEST_CASE("update called from a destroyed handler during ~Context does nothing") {
    bool ran = false;
    {
        wb::Context ctx;
        ctx.post([&] { ran = true; });
        auto& w = ctx.createWindow({});
        w.root().destroyed.connect([&] { ctx.update(0); });
    }
    CHECK_FALSE(ran);
}
TEST_CASE("a deferred-flush error stored while painting is rethrown by paintWindow and prepareFrame") {
    struct Destroyer : wb::Widget {
        wb::Window* victim = nullptr;
        void paintContent(wb::Painter&) override {
            if (auto* v = std::exchange(victim, nullptr)) context()->destroyWindow(*v);
        }
    };
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& host = ctx.createWindow({.size{100, 100}});
    auto& d = host.root().add<Destroyer>();
    ctx.update(0);
    p.throwOnDestroy = true;

    d.victim = &ctx.createWindow({.detached = true});
    CHECK_THROWS_AS(ctx.paintWindow(host), std::runtime_error);
    CHECK(ctx.windows().size() == 1);

    d.victim = &ctx.createWindow({.detached = true});
    CHECK_THROWS_AS(ctx.prepareFrame(), std::runtime_error);
    CHECK(ctx.windows().size() == 1);
    CHECK_FALSE(ctx.framePrepared());  // the destroyed window discarded the frame
    CHECK_NOTHROW(ctx.prepareFrame());
}
TEST_CASE("prepareFrame rethrows a stored deferred-flush error while suspended") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& det = ctx.createWindow({.detached = true});
    p.throwOnDestroy = true;
    {
        wb::Context::DispatchGuard guard(ctx);
        ctx.destroyWindow(det);  // deferred: the flush at the guard's end stores the error
    }
    CHECK(ctx.windows().empty());
    ctx.suspend();
    CHECK_THROWS_AS(ctx.prepareFrame(), std::runtime_error);
    CHECK_FALSE(ctx.framePrepared());
    CHECK_NOTHROW(ctx.prepareFrame());
}

namespace {
// Implements only the required calls: every optional capability keeps its default.
struct MinimalPlatform : wb::PlatformBackend {
    bool supportsMultipleWindows() const override { return true; }
    void createWindow(wb::WindowId, const wb::WindowDesc&) override {}
    void destroyWindow(wb::WindowId) override {}
    void setWindowRect(wb::WindowId, wb::Rect) override {}
    void setWindowTitle(wb::WindowId, std::string_view) override {}
    void setClipboardText(std::string_view) override {}
    std::string clipboardText() override { return {}; }
    void setCursor(Cursor) override {}
};
}  // namespace

TEST_CASE("the capability defaults are all off and the optional calls answer nothing") {
    MinimalPlatform p;
    const wb::PlatformCapabilities caps = p.capabilities();
    CHECK_FALSE(caps.windowPositions);
    CHECK_FALSE(caps.moveWindows);
    CHECK_FALSE(caps.raiseWindows);
    CHECK_FALSE(caps.previewWindows);
    CHECK_FALSE(caps.globalPointer);
    CHECK_FALSE(caps.pointerCapture);
    CHECK_FALSE(caps.displays);
    CHECK_FALSE(caps.windowStates);
    CHECK_FALSE(caps.windowLimits);
    const auto id = wb::WindowId{1};
    CHECK_FALSE(p.setWindowState(id, wb::WindowState::Maximized));
    CHECK_FALSE(p.setWindowFullscreen(id, true));
    CHECK_NOTHROW(p.setWindowLimits(id, {}));
    CHECK_FALSE(p.setWindowSize(id, {10, 10}));
    CHECK_FALSE(p.moveWindow(id, {10, 20}));
    CHECK_NOTHROW(p.raiseWindow(id));
    CHECK_FALSE(p.globalPointerPos());
    CHECK_FALSE(p.setPointerCapture(id, true));
    CHECK_FALSE(p.setPointerCapture(id, false));
    CHECK(p.displays().empty());
    CHECK_FALSE(p.windowOrigin(id));
    CHECK_FALSE(p.windowAt({0, 0}));
    // A WindowDesc defaults to a Normal window the platform places.
    const wb::WindowDesc d{};
    CHECK(d.kind == wb::WindowKind::Normal);
    CHECK_FALSE(d.desktopPos);
}
TEST_CASE("WindowDesc kind and desktopPos reach createWindow") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& ghost = ctx.createWindow({.title = "g", .size{200, 100}, .detached = true,
                                    .kind = wb::WindowKind::Preview, .desktopPos = wb::Vec2{30, 40}});
    auto& normal = ctx.createWindow({.detached = true});
    CHECK(ghost.kind() == wb::WindowKind::Preview);
    CHECK(normal.kind() == wb::WindowKind::Normal);
    CHECK(ctx.createWindow({}).kind() == wb::WindowKind::Normal);
    REQUIRE(p.createdDescs.size() == 2);
    CHECK(p.createdDescs[0].kind == wb::WindowKind::Preview);
    REQUIRE(p.createdDescs[0].desktopPos);
    CHECK(p.createdDescs[0].desktopPos->x == 30);
    CHECK(p.createdDescs[0].desktopPos->y == 40);
    CHECK(p.createdDescs[1].kind == wb::WindowKind::Normal);
    CHECK_FALSE(p.createdDescs[1].desktopPos);
}
TEST_CASE("requestClose runs the close handler in a dispatch scope and reports it") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.detached = true});
    auto& child = w.root().add<wb::Label>("x");
    bool childDuringHandler = false;
    int calls = 0;
    w.setCloseHandler([&] {
        ++calls;
        CHECK(ctx.dispatching());
        child.remove();
        // Deferred: still a child while the handler runs.
        childDuringHandler = w.root().children().size() == 1;
    });
    CHECK(w.requestClose());
    CHECK(calls == 1);
    CHECK(childDuringHandler);
    CHECK(w.root().children().empty());
    CHECK_FALSE(ctx.dispatching());
    CHECK(ctx.windows().size() == 1);  // the handler decides what closing means
}
TEST_CASE("a window without a close handler reports false") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.detached = true});
    CHECK_FALSE(w.requestClose());
    w.setCloseHandler([] {});
    CHECK(w.requestClose());
    w.setCloseHandler(nullptr);
    CHECK_FALSE(w.requestClose());
    CHECK(ctx.windows().size() == 1);
}
TEST_CASE("a close handler that destroys its own window is safe") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& w = ctx.createWindow({.detached = true});
    const wb::WindowId id = w.id();
    bool presentDuringHandler = false;
    // Heap-owning capture: the handler's state must outlive the destruction it requests.
    const std::string tag(64, 'x');
    w.setCloseHandler([&ctx, &w, &presentDuringHandler, tag] {
        ctx.destroyWindow(w);
        presentDuringHandler = ctx.windows().size() == 1;  // deferred until the handler returns
        CHECK(tag.size() == 64);
    });
    CHECK(w.requestClose());
    CHECK(presentDuringHandler);
    CHECK(ctx.windows().empty());
    CHECK(std::find(p.destroyed.begin(), p.destroyed.end(), id) != p.destroyed.end());
    CHECK_FALSE(ctx.dispatching());
    ctx.setPlatform(nullptr);
}
TEST_CASE("a close handler may replace or clear itself while it runs") {
    wb::Context ctx;
    auto& w = ctx.createWindow({.detached = true});
    std::vector<std::string> log;
    SUBCASE("replace") {
        const std::string first(64, 'a');
        w.setCloseHandler([&w, &log, first] {
            w.setCloseHandler([&log] { log.push_back("second"); });
            log.push_back(first.substr(0, 5));  // the running handler's captures are still alive
        });
        CHECK(w.requestClose());
        CHECK(w.requestClose());
        CHECK(log == std::vector<std::string>{"aaaaa", "second"});
    }
    SUBCASE("clear") {
        const std::string first(64, 'b');
        w.setCloseHandler([&w, &log, first] {
            w.setCloseHandler(nullptr);
            log.push_back(first.substr(0, 5));
        });
        CHECK(w.requestClose());
        CHECK_FALSE(w.requestClose());  // no handler any more
        CHECK(log == std::vector<std::string>{"bbbbb"});
    }
    CHECK(ctx.windows().size() == 1);
}
TEST_CASE("an exception from a close handler propagates after its scope ends") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& w = ctx.createWindow({.detached = true});
    SUBCASE("the window stays and the handler is kept") {
        auto& child = w.root().add<wb::Label>("x");
        int calls = 0;
        w.setCloseHandler([&] {
            if (++calls == 1) child.remove();
            throw std::runtime_error("close failed");
        });
        CHECK_THROWS_AS(w.requestClose(), std::runtime_error);
        CHECK_FALSE(ctx.dispatching());
        CHECK(w.root().children().empty());  // the removal it requested still happened
        CHECK(ctx.windows().size() == 1);
        CHECK_THROWS_AS(w.requestClose(), std::runtime_error);
        CHECK(calls == 2);
    }
    SUBCASE("a handler that destroys its window and then throws") {
        const wb::WindowId id = w.id();
        w.setCloseHandler([&] {
            ctx.destroyWindow(w);
            throw std::runtime_error("close failed");
        });
        CHECK_THROWS_AS(w.requestClose(), std::runtime_error);
        CHECK_FALSE(ctx.dispatching());
        CHECK(ctx.windows().empty());
        CHECK(std::find(p.destroyed.begin(), p.destroyed.end(), id) != p.destroyed.end());
    }
    ctx.setPlatform(nullptr);
}
TEST_CASE("a Preview window takes no focus") {
    wb::Context ctx; wb::test::FakePlatform p; ctx.setPlatform(&p);
    auto& ghost = ctx.createWindow({.detached = true, .kind = wb::WindowKind::Preview});
    auto& b = ghost.root().add<wb::Button>("b");
    ctx.update(0);
    b.focus();
    CHECK(ghost.focusedWidget() == nullptr);
    CHECK_FALSE(b.hasFocus());
    CHECK(p.textInput.empty());
    // The same widget in a Normal window takes it.
    auto& normal = ctx.createWindow({.detached = true});
    auto& b2 = normal.root().add<wb::Button>("b2");
    ctx.update(0);
    b2.focus();
    CHECK(normal.focusedWidget() == &b2);
}
TEST_CASE("setPlatform re-homes a window with its kind") {
    wb::Context ctx; wb::test::FakePlatform a, b; ctx.setPlatform(&a);
    auto& ghost = ctx.createWindow({.detached = true, .kind = wb::WindowKind::Preview, .desktopPos = wb::Vec2{5, 6}});
    SUBCASE("on a platform with preview windows") {
        b.caps.previewWindows = true;
        ctx.setPlatform(&b);
        REQUIRE(b.createdDescs.size() == 1);
        CHECK(b.created.back() == ghost.id());
        CHECK(b.createdDescs.back().kind == wb::WindowKind::Preview);
        CHECK_FALSE(b.createdDescs.back().desktopPos);  // the new platform places it
        CHECK(ghost.kind() == wb::WindowKind::Preview);
        CHECK_FALSE(ghost.isFallbackFloating());
    }
    SUBCASE("not on a platform without them") {
        ctx.setPlatform(&b);
        CHECK(b.createdDescs.empty());  // it would show as an ordinary window
        CHECK(ghost.kind() == wb::WindowKind::Preview);
        CHECK(ghost.isFallbackFloating());
    }
    ctx.setPlatform(nullptr);
}

TEST_CASE("hasClipboardText's default and the fake platform's override agree") {
    wb::test::FakePlatform p;
    for (const char* text : {"", "x", "a clipboard string longer than any small buffer"}) {
        p.clipboard = text;
        // The default reads clipboardText(); the override answers without a copy.
        CHECK(p.PlatformBackend::hasClipboardText() == !p.clipboard.empty());
        CHECK(p.hasClipboardText() == p.PlatformBackend::hasClipboardText());
    }
}
