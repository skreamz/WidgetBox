// Custom shaders on wb::vulkan::Renderer (3c, Decisions "Custom shaders"): the test shader
// tests/shaders/custom_tint.frag (the layer times params[0..3] times textures[0], through
// wbOutput, times the vertex colour's alpha), on 128 x 128 targets cleared to transparent black,
// in both host pass modes; validation is an assertion in every case (vt::RenderFixture).
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include "alloc_counter.hpp"
#include "renderer_detail.hpp"
#include "shaders.hpp"
#include "vk_support.hpp"
#include "widgetbox/effects.hpp"
#include "widgetbox/sdl3.hpp"
#include "widgetbox/widgetbox.hpp"

namespace wb::vulkan::test {
// tests/shaders/compiled/custom_tint.frag.spv, embedded by tests/CMakeLists.txt.
extern const unsigned char custom_tint_frag_spv[];
extern const std::size_t custom_tint_frag_spv_size;
}  // namespace wb::vulkan::test

namespace vt = wb::vulkan::test;
using vt::Mode;
using vt::Px;
using vt::RenderFixture;

namespace {

using Image = std::vector<std::uint8_t>;

constexpr VkFormat kUnorm = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kSrgb = VK_FORMAT_R8G8B8A8_SRGB;
constexpr VkExtent2D kExtent{128, 128};
constexpr VkClearColorValue kClear{{0, 0, 0, 0}};
constexpr wb::Color kWhite{255, 255, 255, 255};

#define WB_CHECK_PX(actual, expected, tolerance) \
    CHECK_MESSAGE(vt::pxNear((actual), (expected), (tolerance)), "got " << vt::str(actual) << ", want " << vt::str(expected))

std::vector<std::uint32_t> tintSpirv() {
    std::vector<std::uint32_t> words(vt::custom_tint_frag_spv_size / 4);
    std::memcpy(words.data(), vt::custom_tint_frag_spv, words.size() * 4);
    return words;
}

wb::ShaderId registerTint(wb::vulkan::Renderer& r) {
    std::string error;
    const wb::ShaderId id = r.registerShader(tintSpirv(), &error);
    REQUIRE_MESSAGE(id != wb::ShaderId::Invalid, error);
    CHECK(error.empty());
    return id;
}

// The tint shader `id` with params[0..3] = rgba and textures[0] = `tex`.
wb::CustomShader tint(wb::ShaderId id, std::array<float, 4> rgba, wb::TextureId tex = wb::TextureId::Invalid) {
    wb::CustomShader s;
    s.id = id;
    for (std::size_t i = 0; i < 4; ++i) s.params[i] = rgba[i];
    s.textures[0] = tex;
    return s;
}

wb::Rect viewport() { return {0, 0, 128, 128}; }

// A white 32 px square at (48, 48), or `r`, through a layer with `fx`.
wb::DrawList squareWith(const wb::Effects& fx, wb::Color c = kWhite, wb::Rect r = {48, 48, 32, 32}) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport());
    p.beginLayer(fx, r, 1);
    p.fillRect(r, c);
    p.endLayer();
    return dl;
}

// Opaque and translucent shapes, some anti-aliased, through one layer with `fx` over the target.
wb::DrawList sceneWith(const wb::Effects& fx) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, viewport());
    p.beginLayer(fx, {8, 8, 112, 112}, 1);
    p.fillRect({10, 10, 50, 40}, {200, 100, 50, 255});
    p.fillRoundedRect({60, 20, 50, 60}, 9, {40, 160, 230, 150});
    p.fillRoundedRect({20, 70, 40, 40}, 12, {250, 240, 20, 255});
    p.fillRect({70, 90, 40, 20}, {10, 200, 90, 90});
    p.endLayer();
    return dl;
}

Image render(RenderFixture& f, const wb::DrawList& dl, Mode mode, VkFormat format = kUnorm) {
    return f.renderList(dl, format, mode, kClear, kExtent);
}

}  // namespace

TEST_CASE("a registered custom shader shades the layer with its params and textures") {
    WB_VK_EACH_MODE(mode);
    RenderFixture f;
    if (!f.supports(mode)) return;
    const wb::ShaderId id = registerTint(*f.renderer);
    CHECK(f.renderer->stats().customShadersLive == 1);
    const wb::TextureId tex{50};
    const std::byte magenta[4]{std::byte{255}, std::byte{128}, std::byte{255}, std::byte{255}};
    f.renderer->createTexture(tex, {1, 1, wb::PixelFormat::RGBA8}, magenta);
    const Image img = render(f, squareWith(wb::Effects{.shader = tint(id, {0.5f, 1, 1, 1}, tex)}), mode);
    WB_CHECK_PX(f.px(img, 64, 64), (Px{128, 128, 255, 255}), 1);
    WB_CHECK_PX(f.px(img, 49, 49), (Px{128, 128, 255, 255}), 1);
    CHECK(f.px(img, 40, 40) == Px{0, 0, 0, 0});
    const Image half = render(f, squareWith(wb::Effects{.shader = tint(id, {0.5f, 0.5f, 0.5f, 0.5f})}), mode);
    WB_CHECK_PX(f.px(half, 64, 64), (Px{128, 128, 128, 128}), 1);
    wb::DrawList faded;
    {
        wb::Painter p(faded, 1, viewport());
        p.pushOpacity(0.5f);
        p.beginLayer(wb::Effects{.shader = tint(id, {1, 1, 1, 1})}, {48, 48, 32, 32}, 1);
        p.fillRect({48, 48, 32, 32}, kWhite);
        p.endLayer();
        p.popOpacity();
    }
    WB_CHECK_PX(f.px(render(f, faded, mode), 64, 64), (Px{128, 128, 128, 128}), 1);
}

TEST_CASE("a custom shader on an sRGB target matches the built-in composite within 1") {
    WB_VK_EACH_MODE(mode);
    RenderFixture f;
    if (!f.supports(mode)) return;
    const wb::ShaderId id = registerTint(*f.renderer);
    for (const VkFormat format : {kUnorm, kSrgb}) {
        CAPTURE(static_cast<int>(format));
        const Image builtIn = render(f, sceneWith(wb::Effects{.isolate = true}), mode, format);
        const Image custom = render(f, sceneWith(wb::Effects{.shader = tint(id, {1, 1, 1, 1})}), mode, format);
        const vt::PixelDiff d = vt::maxDiff(builtIn, custom, kExtent.width);
        CHECK_MESSAGE(d.diff <= 1, vt::str(d));
        WB_CHECK_PX(f.px(custom, 20, 20), (Px{200, 100, 50, 255}), 1);
    }
}

TEST_CASE("shader params changed over frames change the output") {
    // The params change from frame to frame (an AnimProperty::ShaderParam track writes the same
    // draw data: tests/core/test_effect_animation.cpp) and the layer's content stays cached.
    RenderFixture f;
    const wb::ShaderId id = registerTint(*f.renderer);
    std::vector<int> reds;
    const std::uint64_t hitsBefore = f.renderer->stats().layerCacheHits;
    for (int frame = 0; frame < 4; ++frame) {
        const float red = 0.2f + 0.2f * static_cast<float>(frame);
        const Image img = render(f, squareWith(wb::Effects{.shader = tint(id, {red, 1, 1, 1})}), Mode::RenderPass);
        reds.push_back(f.px(img, 64, 64)[0]);
        CHECK(f.px(img, 64, 64)[1] == 255);
        CHECK(reds.back() == doctest::Approx(red * 255).epsilon(0.01));
    }
    for (std::size_t i = 1; i < reds.size(); ++i) CHECK(reds[i] > reds[i - 1]);
    CHECK(f.renderer->stats().layerCacheHits >= hitsBefore + 3);
}

TEST_CASE("a custom shader with a wobble deform is displaced") {
    RenderFixture f;
    const wb::ShaderId id = registerTint(*f.renderer);
    const wb::Rect r{32, 32, 64, 64};
    const wb::DeformEffect wobble{.kind = wb::DeformKind::Wobble, .amplitude = 4, .frequency = 1.5f, .speed = 0};
    const Image img =
        render(f, squareWith(wb::Effects{.deform = wobble, .shader = tint(id, {1, 0, 0, 1})}, kWhite, r), Mode::RenderPass);
    const Image flat = render(f, squareWith(wb::Effects{.shader = tint(id, {1, 0, 0, 1})}, kWhite, r), Mode::RenderPass);
    int differing = 0;
    for (int y = 32; y < 96; ++y)
        if (f.px(img, 33, y) != f.px(flat, 33, y)) ++differing;
    CHECK(differing > 0);
    CHECK(f.px(img, 64, 64) == Px{255, 0, 0, 255});
}

TEST_CASE("an unknown shader id composites plainly") {
    RenderFixture f;
    const Image plain = render(f, squareWith(wb::Effects{.isolate = true}, {200, 100, 50, 255}), Mode::RenderPass);
    const wb::CustomShader unknown = tint(wb::ShaderId{0x7ffffff0u}, {0.5f, 0.5f, 0.5f, 0.5f});
    const Image img = render(f, squareWith(wb::Effects{.shader = unknown}, {200, 100, 50, 255}), Mode::RenderPass);
    CHECK(vt::maxDiff(plain, img, kExtent.width).diff == 0);
    WB_CHECK_PX(f.px(img, 64, 64), (Px{200, 100, 50, 255}), 0);
    CHECK(f.renderer->stats().customShadersLive == 0);
}

TEST_CASE("registering an empty blob fails with a message") {
    RenderFixture f;
    std::string error;
    CHECK(f.renderer->registerShader({}, &error) == wb::ShaderId::Invalid);
    CHECK(error.find("registerShader") != std::string::npos);
    CHECK(f.renderer->stats().customShadersLive == 0);
    CHECK(f.renderer->registerShader({}) == wb::ShaderId::Invalid);
}

TEST_CASE("registering bytecode of the wrong stage fails with a message") {
    RenderFixture f;
    f.target(kUnorm, Mode::RenderPass);
    const std::span<const std::uint32_t> vertex = wb::vulkan::detail::spirv(wb::vulkan::detail::ShaderStage::Vertex);
    const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
    std::string error;
    CHECK(f.renderer->registerShader(vertex, &error) == wb::ShaderId::Invalid);
    CHECK(error.find("fragment") != std::string::npos);
    MESSAGE("wrong-stage message: " << error);
    CHECK(f.renderer->stats().customShadersLive == 0);
    CHECK(f.renderer->stats().pipelinesCreated == pipelines);
    // Not SPIR-V at all.
    const std::array<std::uint32_t, 8> junk{1, 2, 3, 4, 5, 6, 7, 8};
    error.clear();
    CHECK(f.renderer->registerShader(junk, &error) == wb::ShaderId::Invalid);
    CHECK(!error.empty());
}

TEST_CASE("a custom shader whose pipeline fails for a later target logs once, naming both") {
    RenderFixture f;
    render(f, squareWith(wb::Effects{.isolate = true}), Mode::RenderPass);
    const wb::ShaderId id = registerTint(*f.renderer);
    auto& state = wb::vulkan::detail::RendererAccess::state(*f.renderer);
    std::vector<std::string> warnings;
    state.warnings = &warnings;
    state.injectedCustomPipelineFailures = 1;
    // A target added later: its built-in pipelines are made, the shader's fails.
    f.target(kSrgb, Mode::RenderPass);
    state.warnings = nullptr;
    REQUIRE(warnings.size() == 1);
    const std::string& m = warnings.front();
    CAPTURE(m);
    CHECK(m.find("custom shader " + std::to_string(static_cast<std::uint32_t>(id))) != std::string::npos);
    CHECK(m.find("format " + std::to_string(static_cast<int>(kSrgb))) != std::string::npos);
    // Its layers composite plainly there: as an isolate layer.
    const Image shaded = render(f, squareWith(wb::Effects{.shader = tint(id, {1, 1, 1, 1})}, {200, 100, 50, 255}),
                                Mode::RenderPass, kSrgb);
    const Image plain = render(f, squareWith(wb::Effects{.isolate = true}, {200, 100, 50, 255}), Mode::RenderPass,
                               kSrgb);
    CHECK(vt::maxDiff(shaded, plain, 128).diff == 0);
}

TEST_CASE("registration creates its pipelines at once and none later") {
    WB_VK_EACH_MODE(mode);
    RenderFixture f;
    if (!f.supports(mode)) return;
    // The target first: the shader then gets the offscreen pipeline and one for the target.
    render(f, squareWith(wb::Effects{.isolate = true}), mode);
    const std::uint64_t before = f.renderer->stats().pipelinesCreated;
    const wb::ShaderId id = registerTint(*f.renderer);
    const std::uint64_t registered = f.renderer->stats().pipelinesCreated;
    CHECK(registered == before + 2);
    // A target added later gets the shader's pipeline with its own.
    f.target(kSrgb, mode);
    CHECK(f.renderer->stats().pipelinesCreated == registered + vt::kPipelinesPerTarget + 1);
    const std::uint64_t withTargets = f.renderer->stats().pipelinesCreated;
    for (int frame = 0; frame < 60; ++frame) {
        const float red = static_cast<float>(frame % 10) / 10.f;
        // Composited into the window, and nested in an isolate layer (the offscreen pipeline).
        wb::DrawList dl;
        {
            wb::Painter p(dl, 1, viewport());
            p.beginLayer(wb::Effects{.shader = tint(id, {red, 1, 1, 1})}, {8, 8, 40, 40}, 1);
            p.fillRect({8, 8, 40, 40}, kWhite);
            p.endLayer();
            p.beginLayer(wb::Effects{.isolate = true}, {60, 60, 50, 50}, 2);
            p.beginLayer(wb::Effects{.shader = tint(id, {1, red, 1, 1})}, {64, 64, 40, 40}, 3);
            p.fillRect({64, 64, 40, 40}, kWhite);
            p.endLayer();
            p.endLayer();
        }
        const Image img = render(f, dl, mode, frame % 2 == 0 ? kUnorm : kSrgb);
        if (frame == 4) {
            WB_CHECK_PX(f.px(img, 20, 20), (Px{102, 255, 255, 255}), 1);
            WB_CHECK_PX(f.px(img, 80, 80), (Px{255, 102, 255, 255}), 1);
        }
    }
    CHECK(f.renderer->stats().pipelinesCreated == withTargets);
}

TEST_CASE("releasing a shader used by a frame in flight is deferred") {
    RenderFixture f;
    const wb::ShaderId id = registerTint(*f.renderer);
    const wb::DrawList dl = squareWith(wb::Effects{.shader = tint(id, {1, 0, 1, 1})});
    const wb::vulkan::TargetId target = f.target(kUnorm, Mode::RenderPass);
    const vt::HostTarget t = f.makeTarget(kUnorm, kExtent);
    const wb::FrameOutput fo = RenderFixture::frame(dl, wb::WindowId{1}, 128, 128);
    f.renderer->render({&fo, 1});
    wb::vulkan::Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, t, Mode::RenderPass, kClear);
    CHECK(f.renderer->draw(frame, wb::WindowId{1}, cmd, {target, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    vt::Submitted submitted = f.submit(cmd);
    // Released while slot 0's work may still run: its pipelines wait for the slot's next use.
    f.renderer->releaseShader(id);
    const auto& state = wb::vulkan::detail::RendererAccess::state(*f.renderer);
    CHECK(f.renderer->stats().customShadersLive == 0);
    CHECK(state.retiredShaders.size() == 1);
    f.wait(submitted);
    WB_CHECK_PX(f.px(f.read(t), 64, 64), (Px{255, 0, 255, 255}), 1);
    // The next use of slot 0 destroys them; the layer now composites plainly.
    const Image plain = render(f, dl, Mode::RenderPass);
    CHECK(state.retiredShaders.empty());
    WB_CHECK_PX(f.px(plain, 64, 64), (Px{255, 255, 255, 255}), 0);
    f.renderer->releaseShader(id);
    f.renderer->releaseShader(wb::ShaderId::Invalid);
    // A shader no frame used goes at once.
    const wb::ShaderId unused = registerTint(*f.renderer);
    f.renderer->releaseShader(unused);
    CHECK(state.retiredShaders.empty());
}

TEST_CASE("registerShaderAs registers under the given id once") {
    RenderFixture f;
    const wb::ShaderId id = wb::detail::nextShaderId();
    std::string error;
    const std::vector<std::uint32_t> code = tintSpirv();
    CHECK(f.renderer->registerShaderAs(id, code, &error) == id);
    CHECK(error.empty());
    CHECK(f.renderer->registerShaderAs(id, code, &error) == wb::ShaderId::Invalid);
    CHECK(!error.empty());
    error.clear();
    CHECK(f.renderer->registerShaderAs(wb::ShaderId::Invalid, code, &error) == wb::ShaderId::Invalid);
    CHECK(!error.empty());
    CHECK(f.renderer->stats().customShadersLive == 1);
    WB_CHECK_PX(f.px(render(f, squareWith(wb::Effects{.shader = tint(id, {0, 1, 0, 1})}), Mode::RenderPass), 64, 64),
                (Px{0, 255, 0, 255}), 0);
}

TEST_CASE("a registered shader survives recreate") {
    RenderFixture f;
    const wb::ShaderId id = registerTint(*f.renderer);
    const wb::DrawList dl = squareWith(wb::Effects{.shader = tint(id, {0, 0, 1, 1})});
    WB_CHECK_PX(f.px(render(f, dl, Mode::RenderPass), 64, 64), (Px{0, 0, 255, 255}), 0);
    wb::vulkan::RendererCreateInfo info = f.dev.rendererInfo(2);
    wb::vulkan::TargetDesc desc;
    desc.format = kUnorm;
    desc.renderPass = f.renderPass(kUnorm);
    info.targets = {desc};
    std::string error;
    REQUIRE_MESSAGE(f.renderer->recreate(info, &error), error);
    CHECK(f.renderer->stats().customShadersLive == 1);
    WB_CHECK_PX(f.px(render(f, dl, Mode::RenderPass), 64, 64), (Px{0, 0, 255, 255}), 0);
}

TEST_CASE("one id registered on both renderers draws the same within 2") {
    const vt::ParitySession session;
    if (!session.run()) return;
    RenderFixture vf(*session.dev);
    vt::SdlReference sf(session.sdl);
    // SDL takes SPIR-V on its Vulkan device; the id comes from one counter for both.
    wb::sdl3::CustomShaderDesc desc;
    desc.spirv = {reinterpret_cast<const std::byte*>(vt::custom_tint_frag_spv), vt::custom_tint_frag_spv_size};
    std::string error;
    const wb::ShaderId id = sf.renderer->registerShader(desc, &error);
    REQUIRE_MESSAGE(id != wb::ShaderId::Invalid, error);
    REQUIRE_MESSAGE(vf.renderer->registerShaderAs(id, tintSpirv(), &error) == id, error);
    const wb::DeformEffect wobble{.kind = wb::DeformKind::Wobble, .amplitude = 3, .frequency = 1, .speed = 0};
    const std::array<wb::Effects, 3> cases{wb::Effects{.shader = tint(id, {1, 1, 1, 1})},
                                           wb::Effects{.shader = tint(id, {0.3f, 0.8f, 0.5f, 0.9f})},
                                           wb::Effects{.deform = wobble, .shader = tint(id, {1, 0.5f, 1, 1})}};
    for (std::size_t c = 0; c < cases.size(); ++c) {
        for (const VkFormat format : {kUnorm, kSrgb}) {
            CAPTURE(c);
            CAPTURE(static_cast<int>(format));
            const SDL_GPUTextureFormat sdlFormat =
                format == kUnorm ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
            const wb::DrawList dl = sceneWith(cases[c]);
            const Image a = sf.renderList(dl, sdlFormat, kExtent, {0, 0, 0, 0});
            const Image b = vf.renderList(dl, format, Mode::RenderPass, kClear, kExtent);
            const vt::PixelDiff d = vt::maxDiff(a, b, kExtent.width);
            CHECK_MESSAGE(d.diff <= 2, vt::str(d));
        }
    }
}

namespace {

// A Canvas that fills its bounds, so a layer has content.
struct Tile : wb::Canvas {
    void paintContent(wb::Painter& p) override { p.fillRoundedRect(bounds(), 6, {90, 140, 220, 255}); }
};

// A Context window of custom-shaded tiles on `dev`: plain, deformed, sampling a texture, and
// nested in an isolate layer, their params changing every frame. Per frame: update, render,
// takeFrame, prepare, a host pass with draw, submit and wait. Returns the allocations counted
// around the WidgetBox calls of the 120 measured frames (after 30 warm-up).
std::size_t customScreenAllocations(wb::vulkan::Device& dev) {
    RenderFixture f(dev);
    const wb::vulkan::TargetId target = f.target(kUnorm, Mode::RenderPass);
    const wb::ShaderId id = registerTint(*f.renderer);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto& win = ctx.createWindow({.size{400, 200}});
    auto& canvas = win.root().add<wb::Canvas>();
    std::vector<Tile*> tiles;
    for (int i = 0; i < 4; ++i) {
        auto& t = canvas.add<Tile>();
        const float x = 10 + static_cast<float>(i) * 95;
        t.layout().offsets = {x, 20, x + 80, 120};
        t.add<wb::Label>("Custom");
        tiles.push_back(&t);
    }
    const std::byte pixel[4]{std::byte{255}, std::byte{200}, std::byte{100}, std::byte{255}};
    const wb::TextureId tex = ctx.createTexture({1, 1, wb::PixelFormat::RGBA8}, pixel);
    tiles[3]->setEffects(wb::Effects{.isolate = true});
    auto& inner = tiles[3]->add<Tile>();
    inner.layout().offsets = {10, 10, 70, 90};
    constexpr VkExtent2D kScreen{400, 200};
    const vt::HostTarget t = f.makeTarget(kUnorm, kScreen);
    int frame = 0;
    std::size_t counted = 0;
    const auto step = [&] {
        const auto slot = static_cast<std::uint32_t>(frame % 2);
        VkCommandBuffer cmd = f.begin();
        std::size_t before = wb::test::allocations();
        const float v = static_cast<float>(frame % 24) / 24;
        tiles[0]->setEffects(wb::Effects{.shader = tint(id, {v, 1, 1, 1})});
        tiles[1]->setEffects(wb::Effects{.deform = wb::DeformEffect{}, .shader = tint(id, {1, v, 1, 1})});
        tiles[2]->setEffects(wb::Effects{.shader = tint(id, {1, 1, v, 1}, tex)});
        inner.setEffects(wb::Effects{.shader = tint(id, {v, v, 1, 1})});
        ++frame;
        ctx.update(1.0 / 60);
        ctx.render();
        wb::vulkan::Frame fr = f.renderer->takeFrame();
        const bool prepared = f.renderer->prepare(fr, cmd, slot);
        counted += wb::test::allocations() - before;
        f.beginPass(cmd, t, Mode::RenderPass);
        before = wb::test::allocations();
        const bool drawn = f.renderer->draw(fr, win.id(), cmd, {target, kScreen, slot});
        counted += wb::test::allocations() - before;
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
        before = wb::test::allocations();
        fr = wb::vulkan::Frame{};
        counted += wb::test::allocations() - before;
        CHECK(prepared);
        CHECK(drawn);
    };
    for (int i = 0; i < 30; ++i) step();
    counted = 0;
    const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
    for (int i = 0; i < 120; ++i) step();
    CHECK(f.renderer->stats().pipelinesCreated == pipelines);
    const Image img = f.read(t);
    CHECK(vt::nonZeroTexels(img) > 0);
    ctx.setRenderer(nullptr);
    return counted;
}

}  // namespace

TEST_CASE("custom-shaded layers prepare and draw without allocating per frame") {
    {
        INFO("validated device, not counted");
        customScreenAllocations(vt::device());
    }
    const vt::AllocationDevice alloc;
    REQUIRE(alloc.dev != nullptr);
    const std::size_t counted = customScreenAllocations(*alloc.dev);
    CHECK_MESSAGE(counted == 0, "on " << alloc.dev->deviceName());
}
