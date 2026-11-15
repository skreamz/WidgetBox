// wb::vulkan::Renderer's frame: declared targets, the two-call frame (prepare and draw), slots,
// texture ops across frames, steady-state allocation and a render thread.
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "alloc_counter.hpp"
#include "vk_support.hpp"
#include "widgetbox/hud.hpp"
#include "widgetbox/widgetbox.hpp"

namespace vt = wb::vulkan::test;
using vt::HostTarget;
using vt::Mode;
using vt::Px;
using vt::RenderFixture;
using vt::Submitted;
using wb::vulkan::Frame;
using wb::vulkan::RendererCreateInfo;
using wb::vulkan::TargetDesc;
using wb::vulkan::TargetId;

namespace {

constexpr wb::Rect kFull{0, 0, 64, 64};
constexpr wb::Rect kUnitUv{0, 0, 1, 1};
constexpr VkFormat kUnorm = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkExtent2D kExtent{64, 64};
constexpr wb::WindowId kWindow{1};

std::vector<std::byte> bytes(std::initializer_list<int> v) {
    std::vector<std::byte> out;
    for (int b : v) out.push_back(static_cast<std::byte>(b));
    return out;
}

// A list that draws texture `id` over the whole 64 x 64 target.
wb::DrawList imageList(wb::TextureId id) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.image(id, kFull, kUnitUv);
    return dl;
}

wb::DrawList fillList(wb::Color c) {
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    p.fillRect(kFull, c);
    return dl;
}

// Records one frame of `dl` (window 1) into `t`, prepared in `slot`, and submits it unwaited.
Submitted recordFrame(RenderFixture& f, const wb::DrawList& dl, const HostTarget& t, std::uint32_t slot) {
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, slot));
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, kWindow, cmd, {f.target(kUnorm, Mode::RenderPass), t.extent, slot}));
    f.endPass(cmd, Mode::RenderPass);
    return f.submit(cmd);
}

// Creates a new 1 x 1 texture on every paint (destroying the previous one) and draws it.
struct NewTextureEveryPaint : wb::Widget {
    wb::TextureId id = wb::TextureId::Invalid;
    int paints = 0;
    void paintContent(wb::Painter& p) override {
        if (id != wb::TextureId::Invalid) context()->destroyTexture(id);
        const auto px = bytes({(paints * 37) % 256, 0, 0, 255});
        ++paints;
        id = context()->createTexture({1, 1, wb::PixelFormat::RGBA8}, px);
        p.image(id, bounds(), kUnitUv);
    }
};

// Draws texture `id` over its bounds.
struct DrawsTexture : wb::Widget {
    wb::TextureId id = wb::TextureId::Invalid;
    void paintContent(wb::Painter& p) override { p.image(id, bounds(), kUnitUv); }
};

// The widgets the Context frame cases use: a Panel holding a Button, a Label, a Checkbox, a
// ProgressBar and a Counter.
struct Widgets {
    wb::ProgressBar* bar = nullptr;
    wb::Counter* counter = nullptr;

    // A new counter value and bar fraction for frame i. Any five consecutive frames show every
    // digit, so the 5 warm-up frames shape them all (a first-seen glyph is a text-cache miss).
    void step(int i) const {
        static constexpr std::int64_t kValues[]{123456, 789012, 345678, 901234, 567890};
        counter->setValue(kValues[i % 5]);
        bar->setValue(static_cast<float>(i % 100) / 100.0f);
    }
};

Widgets addWidgets(wb::Window& w) {
    auto& panel = w.root().add<wb::Panel>();
    panel.add<wb::Button>("OK");
    panel.add<wb::Label>("Score");
    panel.add<wb::Checkbox>("Sound", true);
    Widgets out;
    out.bar = &panel.add<wb::ProgressBar>();
    out.bar->setValue(0.5f);
    out.counter = &panel.add<wb::Counter>();
    out.counter->setReserveDigits(6).setSeconds(0);
    out.counter->setValueImmediate(100000);
    return out;
}

}  // namespace

TEST_CASE("texture uploads made between frames reach the GPU before the draw") {
    RenderFixture f;
    f.renderer->createTexture(wb::TextureId{2}, {2, 1, wb::PixelFormat::RGBA8},
                              bytes({255, 0, 0, 255, 255, 0, 0, 255}));
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    const wb::Rect dst[]{{0, 0, 32, 64}, {32, 0, 32, 64}};
    const wb::Rect uv[]{{0.25f, 0, 0, 1}, {0.75f, 0, 0, 1}};
    for (int i = 0; i < 2; ++i) p.image(wb::TextureId{2}, dst[i], uv[i]);

    const auto first = f.renderList(dl);
    CHECK(f.px(first, 16, 32) == Px{255, 0, 0, 255});
    CHECK(f.px(first, 48, 32) == Px{255, 0, 0, 255});

    f.renderer->updateTexture(wb::TextureId{2}, 1, 0, 1, 1, bytes({0, 0, 255, 255}));  // partial
    const auto second = f.renderList(dl);
    CHECK(f.px(second, 16, 32) == Px{255, 0, 0, 255});
    CHECK(f.px(second, 48, 32) == Px{0, 0, 255, 255});

    f.renderer->updateTexture(wb::TextureId{2}, 0, 0, 2, 1, bytes({0, 255, 0, 255, 0, 255, 0, 255}));  // full
    const auto third = f.renderList(dl);
    CHECK(f.px(third, 16, 32) == Px{0, 255, 0, 255});
    CHECK(f.px(third, 48, 32) == Px{0, 255, 0, 255});
}

TEST_CASE("a full-texture update after a draw does not change the earlier frame") {
    RenderFixture f;
    f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 255}));
    const wb::DrawList dl = imageList(wb::TextureId{2});
    const HostTarget a = f.makeTarget(), b = f.makeTarget();

    Submitted first = recordFrame(f, dl, a, 0);  // not waited on
    f.renderer->updateTexture(wb::TextureId{2}, 0, 0, 1, 1, bytes({0, 255, 0, 255}));
    Submitted second = recordFrame(f, dl, b, 1);
    f.wait(first);
    f.wait(second);
    CHECK(f.px(f.read(a), 32, 32) == Px{255, 0, 0, 255});
    CHECK(f.px(f.read(b), 32, 32) == Px{0, 255, 0, 255});
}

TEST_CASE("no pipeline is created after create or addTarget") {
    RenderFixture f;
    const TargetId target = f.target(kUnorm, Mode::RenderPass);
    const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
    CHECK(pipelines >= 1);

    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto& w = ctx.createWindow({.size{64, 64}});
    addWidgets(w);
    auto& maker = w.root().add<NewTextureEveryPaint>();
    const HostTarget t = f.makeTarget();
    for (int i = 0; i < 60; ++i) {
        ctx.update(1.0 / 60);
        ctx.render();
        Frame frame = f.renderer->takeFrame();
        REQUIRE_FALSE(frame.empty());
        const std::uint32_t slot = static_cast<std::uint32_t>(i % 2);
        VkCommandBuffer cmd = f.begin();
        CHECK(f.renderer->prepare(frame, cmd, slot));
        f.beginPass(cmd, t, Mode::RenderPass);
        CHECK(f.renderer->draw(frame, w.id(), cmd, {target, kExtent, slot}));
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
    }
    CHECK(maker.paints == 60);
    CHECK(f.renderer->stats().imagesCreated >= 60);
    CHECK(f.renderer->stats().pipelinesCreated == pipelines);
    ctx.setRenderer(nullptr);
}

TEST_CASE("two windows of one frame drawn into one slot both render") {
    RenderFixture f;
    const wb::DrawList red = fillList({255, 0, 0, 255}), blue = fillList({0, 0, 255, 255});
    const wb::FrameOutput outputs[]{RenderFixture::frame(red, wb::WindowId{1}),
                                    RenderFixture::frame(blue, wb::WindowId{2})};
    f.renderer->render(outputs);
    Frame frame = f.renderer->takeFrame();
    REQUIRE(frame.windows().size() == 2);
    const TargetId target = f.target(kUnorm, Mode::RenderPass);
    const HostTarget a = f.makeTarget(), b = f.makeTarget();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, a, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, wb::WindowId{1}, cmd, {target, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.beginPass(cmd, b, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, wb::WindowId{2}, cmd, {target, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(f.px(f.read(a), 32, 32) == Px{255, 0, 0, 255});
    CHECK(f.px(f.read(b), 32, 32) == Px{0, 0, 255, 255});
}

TEST_CASE("100 frames with no texture ops keep buffersGrown at 0 and drawCalls per frame constant") {
    RenderFixture f;
    const TargetId target = f.target(kUnorm, Mode::RenderPass);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto& w = ctx.createWindow({.size{64, 64}});
    addWidgets(w);
    const HostTarget t = f.makeTarget();
    std::uint64_t perFrame = 0;
    auto frameAt = [&](int i) {
        ctx.update(1.0 / 60);
        ctx.render();
        Frame frame = f.renderer->takeFrame();
        REQUIRE_FALSE(frame.empty());
        const std::uint32_t slot = static_cast<std::uint32_t>(i % 2);
        const std::uint64_t drawsBefore = f.renderer->stats().drawCalls;
        VkCommandBuffer cmd = f.begin();
        CHECK(f.renderer->prepare(frame, cmd, slot));
        f.beginPass(cmd, t, Mode::RenderPass);
        CHECK(f.renderer->draw(frame, w.id(), cmd, {target, kExtent, slot}));
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
        perFrame = f.renderer->stats().drawCalls - drawsBefore;
    };
    frameAt(0);  // creates the Context's white texture
    const std::uint64_t firstFrameDraws = perFrame;
    CHECK(firstFrameDraws > 0);
    const wb::vulkan::Renderer::Stats before = f.renderer->stats();
    int constant = 0;
    for (int i = 1; i <= 100; ++i) {
        frameAt(i);
        constant += perFrame == firstFrameDraws ? 1 : 0;
    }
    const wb::vulkan::Renderer::Stats& after = f.renderer->stats();
    CHECK(constant == 100);
    CHECK(after.framesPrepared == before.framesPrepared + 100);
    CHECK(after.buffersGrown == 0);
    CHECK(after.uploadBytes == before.uploadBytes);
    CHECK(after.imagesCreated == before.imagesCreated);
    ctx.setRenderer(nullptr);
}

TEST_CASE("declared targets get ids in order and addTarget the next") {
    RenderFixture f;
    const VkRenderPass unorm = f.renderPass(kUnorm), srgb = f.renderPass(VK_FORMAT_R8G8B8A8_SRGB);
    f.makeRenderer([&](RendererCreateInfo& info) {
        TargetDesc a, b;
        a.format = kUnorm;
        a.renderPass = unorm;
        b.format = VK_FORMAT_R8G8B8A8_SRGB;
        b.renderPass = srgb;
        info.targets = {a, b};
    });
    CHECK(f.renderer->stats().pipelinesCreated == vt::kSetupPipelines + 2 * vt::kPipelinesPerTarget);
    TargetDesc c;
    c.format = kUnorm;
    c.renderPass = unorm;
    std::string error;
    const std::optional<TargetId> added = f.renderer->addTarget(c, &error);
    REQUIRE_MESSAGE(added.has_value(), error);
    CHECK(*added == TargetId{2});
    CHECK(f.renderer->stats().pipelinesCreated == vt::kSetupPipelines + 3 * vt::kPipelinesPerTarget);

    const wb::DrawList red = fillList({255, 0, 0, 255});
    const HostTarget t0 = f.makeTarget(kUnorm), t1 = f.makeTarget(VK_FORMAT_R8G8B8A8_SRGB), t2 = f.makeTarget(kUnorm);
    const wb::FrameOutput fo = RenderFixture::frame(red);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    const std::pair<const HostTarget*, TargetId> draws[]{{&t0, TargetId{0}}, {&t1, TargetId{1}}, {&t2, *added}};
    for (const auto& [t, id] : draws) {
        f.beginPass(cmd, *t, Mode::RenderPass);
        CHECK(f.renderer->draw(frame, kWindow, cmd, {id, kExtent, 0}));
        f.endPass(cmd, Mode::RenderPass);
    }
    f.submitAndWait(cmd);
    for (const HostTarget* t : {&t0, &t1, &t2}) CHECK(f.px(f.read(*t), 32, 32) == Px{255, 0, 0, 255});
}

TEST_CASE("a target format without blend support fails with a message") {
    RenderFixture f;
    VkFormatProperties props{};
    f.fns.instance.vkGetPhysicalDeviceFormatProperties(f.dev.physicalDevice(), VK_FORMAT_R32G32B32A32_SFLOAT, &props);
    TargetDesc desc;
    desc.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    desc.renderPass = f.renderPass(desc.format);
    std::string error;
    const std::uint64_t pipelines = f.renderer->stats().pipelinesCreated;
    const std::optional<TargetId> id = f.renderer->addTarget(desc, &error);
    if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT) == 0) {
        CHECK_FALSE(id.has_value());
        CHECK(error.find("does not support blending") != std::string::npos);
        CHECK(f.renderer->stats().pipelinesCreated == pipelines);
    } else {
        MESSAGE("this device blends R32G32B32A32_SFLOAT: the missing-blend failure was not exercised");
        CHECK_MESSAGE(id.has_value(), error);
    }
}

TEST_CASE("a slot index at or beyond framesInFlight is refused") {
    RenderFixture f;
    f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 255}));
    const wb::DrawList dl = imageList(wb::TextureId{2});
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    const TargetId target = f.target(kUnorm, Mode::RenderPass);
    const HostTarget t = f.makeTarget();
    const wb::vulkan::Renderer::Stats before = f.renderer->stats();
    VkCommandBuffer cmd = f.begin();
    CHECK_FALSE(f.renderer->prepare(frame, cmd, 2));
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK_FALSE(f.renderer->draw(frame, kWindow, cmd, {target, kExtent, 2}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    const wb::vulkan::Renderer::Stats& after = f.renderer->stats();
    CHECK(after.framesPrepared == before.framesPrepared);
    CHECK(after.uploadBytes == before.uploadBytes);
    CHECK(after.imagesCreated == before.imagesCreated);
    CHECK(after.drawCalls == before.drawCalls);
    CHECK_FALSE(f.renderer->hasTexture(wb::TextureId{2}));
    CHECK(f.px(f.read(t), 32, 32) == Px{0, 0, 0, 255});
}

TEST_CASE("an unsupported target format fails create with a message") {
    RenderFixture f;
    RendererCreateInfo info = f.dev.rendererInfo(2);
    TargetDesc desc;
    desc.format = VK_FORMAT_R8_UNORM;
    info.targets = {desc};
    std::string error;
    CHECK(wb::vulkan::Renderer::create(info, &error) == nullptr);
    CHECK(error.find("unsupported target format") != std::string::npos);
    for (const VkFormat format : {VK_FORMAT_R8_UNORM, VK_FORMAT_D32_SFLOAT, VK_FORMAT_R8G8B8A8_UINT}) {
        desc.format = format;
        error.clear();
        CHECK_FALSE(f.renderer->addTarget(desc, &error).has_value());
        CHECK(error.find("unsupported target format") != std::string::npos);
    }
}

TEST_CASE("a zero extent, an unknown target or a window not in the frame draws nothing") {
    RenderFixture f;
    const wb::DrawList red = fillList({255, 0, 0, 255});
    const wb::FrameOutput fo = RenderFixture::frame(red);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    const TargetId target = f.target(kUnorm, Mode::RenderPass);
    const HostTarget t = f.makeTarget();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    const std::uint64_t drawCalls = f.renderer->stats().drawCalls;
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK_FALSE(f.renderer->draw(frame, kWindow, cmd, {target, {0, 64}, 0}));
    CHECK_FALSE(f.renderer->draw(frame, kWindow, cmd, {target, {64, 0}, 0}));
    CHECK_FALSE(f.renderer->draw(frame, kWindow, cmd, {TargetId{99}, kExtent, 0}));
    CHECK_FALSE(f.renderer->draw(frame, wb::WindowId{7}, cmd, {target, kExtent, 0}));
    CHECK_FALSE(f.renderer->draw(Frame{}, kWindow, cmd, {target, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(f.renderer->stats().drawCalls == drawCalls);
    CHECK(f.px(f.read(t), 32, 32) == Px{0, 0, 0, 255});
}

TEST_CASE("a null-renderPass target without dynamic rendering refuses draw") {
    RenderFixture f;
    f.makeRenderer([](RendererCreateInfo& info) { info.dynamicRendering = false; });
    TargetDesc desc;
    desc.format = kUnorm;
    std::string error;
    const std::optional<TargetId> id = f.renderer->addTarget(desc, &error);
    REQUIRE_MESSAGE(id.has_value(), error);
    CHECK(f.renderer->stats().renderPassesCreated == vt::kSetupRenderPasses + 1);  // its own pass, for renderToImage

    const wb::DrawList red = fillList({255, 0, 0, 255});
    const wb::FrameOutput fo = RenderFixture::frame(red);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    const HostTarget t = f.makeTarget();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    const std::uint64_t drawCalls = f.renderer->stats().drawCalls;
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK_FALSE(f.renderer->draw(frame, kWindow, cmd, {*id, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(f.renderer->stats().drawCalls == drawCalls);
    CHECK(f.px(f.read(t), 32, 32) == Px{0, 0, 0, 255});
}

TEST_CASE("destroying a texture used by a frame in flight defers the release") {
    RenderFixture f;
    f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 255}));
    const wb::DrawList dl = imageList(wb::TextureId{2});
    const HostTarget a = f.makeTarget(), b = f.makeTarget();

    Submitted first = recordFrame(f, dl, a, 0);  // samples texture 2, not waited on
    const std::uint64_t live = f.renderer->stats().imagesLive;
    CHECK(f.renderer->hasTexture(wb::TextureId{2}));
    f.renderer->destroyTexture(wb::TextureId{2});
    Submitted second = recordFrame(f, dl, b, 1);  // its prepare applies the destroy
    CHECK_FALSE(f.renderer->hasTexture(wb::TextureId{2}));
    CHECK(f.renderer->stats().imagesLive == live);

    f.wait(first);
    Submitted third = recordFrame(f, dl, a, 0);
    CHECK(f.renderer->stats().imagesLive == live);
    f.wait(second);
    Submitted fourth = recordFrame(f, dl, b, 1);  // slot 1 retired: the release happens
    CHECK(f.renderer->stats().imagesLive == live - 1);
    f.wait(third);
    f.wait(fourth);
    CHECK(f.px(f.read(a), 32, 32) == Px{0, 0, 0, 255});  // the texture is gone: skipped
}

TEST_CASE("two updates of one texture in one frame land in order") {
    RenderFixture f;
    f.renderer->createTexture(wb::TextureId{2}, {2, 1, wb::PixelFormat::RGBA8}, bytes({0, 0, 0, 255, 0, 0, 0, 255}));
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    const wb::Rect dst[]{{0, 0, 32, 64}, {32, 0, 32, 64}};
    const wb::Rect uv[]{{0.25f, 0, 0, 1}, {0.75f, 0, 0, 1}};
    for (int i = 0; i < 2; ++i) p.image(wb::TextureId{2}, dst[i], uv[i]);
    const auto black = f.renderList(dl);
    CHECK(f.px(black, 16, 32) == Px{0, 0, 0, 255});

    f.renderer->updateTexture(wb::TextureId{2}, 0, 0, 1, 1, bytes({255, 0, 0, 255}));
    f.renderer->updateTexture(wb::TextureId{2}, 0, 0, 2, 1, bytes({0, 255, 0, 255, 0, 255, 0, 255}));
    f.renderer->updateTexture(wb::TextureId{2}, 1, 0, 1, 1, bytes({0, 0, 255, 255}));
    const auto img = f.renderList(dl);
    CHECK(f.px(img, 16, 32) == Px{0, 255, 0, 255});
    CHECK(f.px(img, 48, 32) == Px{0, 0, 255, 255});
}

TEST_CASE("an upload larger than the staging buffer still lands") {
    RenderFixture f;
    f.makeRenderer([](RendererCreateInfo& info) { info.stagingBytesPerSlot = 64u << 10; });
    constexpr int kSize = 512;
    std::vector<std::byte> pixels(static_cast<std::size_t>(kSize) * kSize * 4);
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const bool right = x >= kSize / 2, bottom = y >= kSize / 2;
            const std::size_t i = (static_cast<std::size_t>(y) * kSize + static_cast<std::size_t>(x)) * 4;
            pixels[i + 0] = std::byte{static_cast<unsigned char>(!right || bottom ? 255 : 0)};
            pixels[i + 1] = std::byte{static_cast<unsigned char>(right ? 255 : 0)};
            pixels[i + 2] = std::byte{static_cast<unsigned char>(bottom ? 255 : 0)};
            pixels[i + 3] = std::byte{255};
        }
    }
    // Top-left red, top-right green, bottom-left magenta, bottom-right white.
    f.renderer->createTexture(wb::TextureId{2}, {kSize, kSize, wb::PixelFormat::RGBA8}, pixels);
    const auto img = f.renderList(imageList(wb::TextureId{2}));
    CHECK(f.px(img, 1, 1) == Px{255, 0, 0, 255});
    CHECK(f.px(img, 62, 1) == Px{0, 255, 0, 255});
    CHECK(f.px(img, 1, 62) == Px{255, 0, 255, 255});
    CHECK(f.px(img, 62, 62) == Px{255, 255, 255, 255});
    CHECK(f.renderer->stats().buffersGrown >= 1);
    CHECK(f.renderer->stats().uploadBytes >= pixels.size());
}

TEST_CASE("a frame taken but never prepared draws with the last prepared textures") {
    RenderFixture f;
    f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 255}));
    const wb::DrawList dl = imageList(wb::TextureId{2});
    CHECK(f.px(f.renderList(dl), 32, 32) == Px{255, 0, 0, 255});

    f.renderer->updateTexture(wb::TextureId{2}, 0, 0, 1, 1, bytes({0, 255, 0, 255}));
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame skipped = f.renderer->takeFrame();
    const HostTarget t = f.makeTarget();
    VkCommandBuffer cmd = f.begin();
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK(f.renderer->draw(skipped, kWindow, cmd, {f.target(kUnorm, Mode::RenderPass), kExtent, 1}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(f.px(f.read(t), 32, 32) == Px{255, 0, 0, 255});
    CHECK(f.renderer->stats().queuedOpBytes == 4);

    CHECK(f.px(f.renderList(dl), 32, 32) == Px{0, 255, 0, 255});
    CHECK(f.renderer->stats().queuedOpBytes == 0);
}

TEST_CASE("a frame prepared twice uploads once") {
    RenderFixture f;
    f.renderer->createTexture(wb::TextureId{2}, {1, 1, wb::PixelFormat::RGBA8}, bytes({255, 0, 0, 255}));
    const wb::DrawList dl = imageList(wb::TextureId{2});
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame older = f.renderer->takeFrame();
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    const HostTarget t = f.makeTarget();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    const wb::vulkan::Renderer::Stats once = f.renderer->stats();
    CHECK(once.uploadBytes >= 4);
    CHECK(f.renderer->prepare(frame, cmd, 0));
    CHECK(f.renderer->stats().uploadBytes == once.uploadBytes);
    CHECK(f.renderer->stats().framesPrepared == once.framesPrepared);
    CHECK_FALSE(f.renderer->prepare(older, cmd, 0));  // older than the last prepared frame
    f.beginPass(cmd, t, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, kWindow, cmd, {f.target(kUnorm, Mode::RenderPass), kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(f.px(f.read(t), 32, 32) == Px{255, 0, 0, 255});
}

namespace {

// 2000 small red rects: 160 KiB of vertices, so two draws overflow a slot's first vertex ring.
wb::DrawList busyList() {
    wb::DrawList dl;
    wb::Painter p(dl, 1, kFull);
    for (int i = 0; i < 2000; ++i)
        p.fillRect({static_cast<float>(i % 60), static_cast<float>((i / 60) % 60), 4, 4}, {255, 0, 0, 255});
    return dl;
}

// Draws `frame` (window 1) into `t` in `slot`, prepared first when `prepare`; submits and waits
// (the slot promise). False when a call refused.
bool redraw(RenderFixture& f, Frame& frame, const HostTarget& t, std::uint32_t slot, bool prepare) {
    VkCommandBuffer cmd = f.begin();
    bool ok = !prepare || f.renderer->prepare(frame, cmd, slot);
    f.beginPass(cmd, t, Mode::RenderPass);
    ok = f.renderer->draw(frame, kWindow, cmd, {f.target(kUnorm, Mode::RenderPass), t.extent, slot}) && ok;
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    return ok;
}

}  // namespace

TEST_CASE("one frame drawn again and again grows no buffer after warm-up") {
    // The idle path of an embedded engine: it draws the last Frame again while nothing changed.
    std::uint32_t slots = 2;
    bool prepareEach = false;
    SUBCASE("two slots, prepared once") {}
    SUBCASE("two slots, prepared before every draw") { prepareEach = true; }
    SUBCASE("one slot, prepared before every draw") {
        slots = 1;
        prepareEach = true;
    }
    RenderFixture f(vt::device(), [&](RendererCreateInfo& info) { info.framesInFlight = slots; });
    const wb::DrawList dl = busyList();
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    const HostTarget t = f.makeTarget();
    int refused = 0;
    for (int i = 0; i < 8; ++i) refused += redraw(f, frame, t, i % slots, i == 0 || prepareEach) ? 0 : 1;
    const wb::vulkan::Renderer::Stats warm = f.renderer->stats();
    for (int i = 8; i < 208; ++i) refused += redraw(f, frame, t, i % slots, prepareEach) ? 0 : 1;
    const wb::vulkan::Renderer::Stats& after = f.renderer->stats();
    CHECK(refused == 0);
    CHECK_MESSAGE(after.buffersGrown == warm.buffersGrown, "grown " << warm.buffersGrown << " -> "
                                                                    << after.buffersGrown);
    CHECK(after.framesPrepared == 1);
    CHECK(f.px(f.read(t), 1, 1) == Px{255, 0, 0, 255});
}

TEST_CASE("an older frame drawn after a newer one in the same slot keeps the newer one's geometry") {
    RenderFixture f;
    const wb::DrawList red = fillList({255, 0, 0, 255}), blue = fillList({0, 0, 255, 255});
    const wb::FrameOutput older = RenderFixture::frame(blue), newer = RenderFixture::frame(red);
    f.renderer->render({&older, 1});
    Frame olderFrame = f.renderer->takeFrame();
    f.renderer->render({&newer, 1});
    Frame newerFrame = f.renderer->takeFrame();
    const TargetId target = f.target(kUnorm, Mode::RenderPass);
    const HostTarget a = f.makeTarget(), b = f.makeTarget();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(newerFrame, cmd, 0));
    f.beginPass(cmd, a, Mode::RenderPass);
    CHECK(f.renderer->draw(newerFrame, kWindow, cmd, {target, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    // Same command buffer, same slot: the slot's work is not complete, so it must not be reset.
    f.beginPass(cmd, b, Mode::RenderPass);
    CHECK(f.renderer->draw(olderFrame, kWindow, cmd, {target, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(f.px(f.read(a), 32, 32) == Px{255, 0, 0, 255});
    CHECK(f.px(f.read(b), 32, 32) == Px{0, 0, 255, 255});
}

namespace {

// The steady-state scenario on `dev`: a Context window with widgets and a Counter changing every
// frame; per frame update, render, takeFrame, prepare, a host pass with draw, submit and wait.
// Returns the allocations counted around the WidgetBox calls of the 100 measured frames.
std::size_t steadyStateAllocations(wb::vulkan::Device& dev) {
    RenderFixture f(dev);
    const TargetId target = f.target(kUnorm, Mode::RenderPass);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto& w = ctx.createWindow({.size{64, 64}});
    const Widgets widgets = addWidgets(w);
    const HostTarget t = f.makeTarget();
    std::size_t counted = 0;
    auto frameAt = [&](int i) {
        const std::uint32_t slot = static_cast<std::uint32_t>(i % 2);
        VkCommandBuffer cmd = f.begin();  // the test's own Vulkan calls are not counted

        std::size_t before = wb::test::allocations();
        widgets.step(i);
        ctx.update(1.0 / 60);
        ctx.render();
        Frame frame = f.renderer->takeFrame();
        const bool prepared = f.renderer->prepare(frame, cmd, slot);
        counted += wb::test::allocations() - before;

        f.beginPass(cmd, t, Mode::RenderPass);
        before = wb::test::allocations();
        const bool drawn = f.renderer->draw(frame, w.id(), cmd, {target, kExtent, slot});
        counted += wb::test::allocations() - before;
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);

        before = wb::test::allocations();
        frame = Frame{};  // back to the pool
        counted += wb::test::allocations() - before;
        CHECK(prepared);
        CHECK(drawn);
    };
    for (int i = 0; i < 5; ++i) frameAt(i);
    counted = 0;
    const wb::vulkan::Renderer::Stats before = f.renderer->stats();
    for (int i = 5; i < 105; ++i) frameAt(i);
    const wb::vulkan::Renderer::Stats& after = f.renderer->stats();
    CHECK(after.buffersGrown == before.buffersGrown);
    CHECK(after.framesAllocated == before.framesAllocated);
    CHECK(after.framesPrepared == before.framesPrepared + 100);
    ctx.setRenderer(nullptr);
    return counted;
}

}  // namespace

namespace {

// Draws one frame of busyList() 100 times after 8 warm-up draws, over two slots, prepared before
// every draw (the idle path). Returns the allocations counted around prepare and draw.
std::size_t redrawAllocations(wb::vulkan::Device& dev) {
    RenderFixture f(dev);
    const TargetId target = f.target(kUnorm, Mode::RenderPass);
    const wb::DrawList dl = busyList();
    const wb::FrameOutput fo = RenderFixture::frame(dl);
    f.renderer->render({&fo, 1});
    Frame frame = f.renderer->takeFrame();
    const HostTarget t = f.makeTarget();
    for (int i = 0; i < 8; ++i) CHECK(redraw(f, frame, t, static_cast<std::uint32_t>(i % 2), true));
    std::size_t counted = 0;
    int refused = 0;
    for (int i = 0; i < 100; ++i) {
        const std::uint32_t slot = static_cast<std::uint32_t>(i % 2);
        VkCommandBuffer cmd = f.begin();
        std::size_t before = wb::test::allocations();
        const bool prepared = f.renderer->prepare(frame, cmd, slot);
        counted += wb::test::allocations() - before;
        f.beginPass(cmd, t, Mode::RenderPass);
        before = wb::test::allocations();
        const bool drawn = f.renderer->draw(frame, kWindow, cmd, {target, kExtent, slot});
        counted += wb::test::allocations() - before;
        f.endPass(cmd, Mode::RenderPass);
        f.submitAndWait(cmd);
        refused += prepared && drawn ? 0 : 1;
    }
    CHECK(refused == 0);
    return counted;
}

}  // namespace

TEST_CASE("drawing the last frame again allocates nothing") {
    {
        INFO("validated device, not counted");
        redrawAllocations(vt::device());
    }
    const vt::AllocationDevice alloc;
    REQUIRE(alloc.dev != nullptr);
    const std::size_t counted = redrawAllocations(*alloc.dev);
    CHECK_MESSAGE(counted == 0, "on " << alloc.dev->deviceName());
}

TEST_CASE("a steady-state frame allocates nothing") {
    {
        INFO("validated device, not counted");
        steadyStateAllocations(vt::device());
    }
    // The shared validated device is released while the allocation device lives (one device at
    // a time), so the validated scenario above has finished with it.
    const vt::AllocationDevice alloc;
    REQUIRE(alloc.dev != nullptr);
    const std::size_t counted = steadyStateAllocations(*alloc.dev);
    CHECK_MESSAGE(counted == 0, "on " << alloc.dev->deviceName());
}

TEST_CASE("a render thread records frames the UI thread takes") {
    RenderFixture f;
    const TargetId target = f.target(kUnorm, Mode::RenderPass);
    wb::Context ctx;
    ctx.setRenderer(f.renderer.get());
    auto& w = ctx.createWindow({.size{64, 64}});
    const Widgets widgets = addWidgets(w);
    auto& textured = w.root().add<DrawsTexture>();
    textured.id = ctx.createTexture({1, 1, wb::PixelFormat::RGBA8}, bytes({0, 0, 0, 255}));

    constexpr std::uint32_t kSlots = 2;
    constexpr int kFrames = 120;
    const HostTarget targets[kSlots]{f.makeTarget(), f.makeTarget()};

    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Frame> handoff;
    bool done = false;
    int lastSlot = -1;

    std::thread renderThread([&] {
        Submitted inFlight[kSlots]{};
        int index = 0;
        for (;;) {
            Frame frame;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [&] { return !handoff.empty() || done; });
                if (handoff.empty()) break;
                frame = std::move(handoff.front());
                handoff.pop_front();
            }
            cv.notify_all();
            const std::uint32_t slot = static_cast<std::uint32_t>(index++ % kSlots);
            if (inFlight[slot].fence) f.wait(inFlight[slot]);
            VkCommandBuffer cmd = f.begin();
            CHECK(f.renderer->prepare(frame, cmd, slot));
            f.beginPass(cmd, targets[slot], Mode::RenderPass);
            CHECK(f.renderer->draw(frame, w.id(), cmd, {target, kExtent, slot}));
            f.endPass(cmd, Mode::RenderPass);
            inFlight[slot] = f.submit(cmd);
            lastSlot = static_cast<int>(slot);
        }
        for (Submitted& s : inFlight)
            if (s.fence) f.wait(s);
    });

    for (int i = 0; i < kFrames; ++i) {
        widgets.step(i);
        ctx.updateTexture(textured.id, 0, 0, 1, 1, bytes({(i * 3) % 256, (i * 7) % 256, 255 - i, 255}));
        ctx.update(1.0 / 60);
        ctx.render();
        Frame frame = f.renderer->takeFrame();
        REQUIRE_FALSE(frame.empty());
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return handoff.size() < kSlots; });
        handoff.push_back(std::move(frame));
        lock.unlock();
        cv.notify_all();
    }
    {
        const std::lock_guard lock(mutex);
        done = true;
    }
    cv.notify_all();
    renderThread.join();
    REQUIRE(lastSlot >= 0);
    const auto threaded = f.read(targets[lastSlot]);

    // The same last frame, single-threaded: the Context paints it again unchanged.
    ctx.render();
    Frame frame = f.renderer->takeFrame();
    const HostTarget reference = f.makeTarget();
    VkCommandBuffer cmd = f.begin();
    CHECK(f.renderer->prepare(frame, cmd, 0));
    f.beginPass(cmd, reference, Mode::RenderPass);
    CHECK(f.renderer->draw(frame, w.id(), cmd, {target, kExtent, 0}));
    f.endPass(cmd, Mode::RenderPass);
    f.submitAndWait(cmd);
    CHECK(f.read(reference) == threaded);
    CHECK(f.renderer->stats().framesPrepared == static_cast<std::uint64_t>(kFrames) + 1);
    ctx.setRenderer(nullptr);
}
