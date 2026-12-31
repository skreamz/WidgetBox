// The game on wb::App of docs/guides/game-ui.md, section 3, on Vulkan: the listing there is the code
// between the markers (tests/core/test_game_ui_guide.cpp compares them), and it runs here.
#include "app_vk_support.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

#include <SDL3/SDL_vulkan.h>

#include "widgetbox/hud.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

namespace {

constexpr bool kDebugBuild = true;

// The least a game brings: its state, and what draws it with Vulkan (a clear of the image).
struct World {
    int updates = 0, draws = 0, withTerminal = 0, prepares = 0;
    bool gateOpen = false;
    VkExtent2D size{};
    PFN_vkCmdPipelineBarrier barrier = nullptr;
    PFN_vkCmdClearColorImage clear = nullptr;

    void update(double) { ++updates; }
    bool over() const { return draws >= 5 || updates >= 2000; }
    std::int64_t score() const { return updates; }
    bool click(float, float) { return false; }
    void openGate() { gateOpen = true; }

    void resize(wb::vulkan::Device& device, VkExtent2D extent) {
        ++prepares;
        size = extent;
        if (barrier) return;
        const auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
        barrier = reinterpret_cast<PFN_vkCmdPipelineBarrier>(get(device.instance(), "vkCmdPipelineBarrier"));
        clear = reinterpret_cast<PFN_vkCmdClearColorImage>(get(device.instance(), "vkCmdClearColorImage"));
    }
    void draw(const wb::vulkan::SceneFrame& f, const wb::vulkan::WorldImage& terminal) {
        REQUIRE(f.extent.width == size.width);
        REQUIRE(f.extent.height == size.height);
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = f.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier(f.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                nullptr, 1, &b);
        const VkClearColorValue sky{{0.4f, 0.5f, 0.7f, 1}};
        clear(f.cmd, f.image, b.newLayout, &sky, 1, &b.subresourceRange);
        std::swap(b.oldLayout, b.newLayout);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        barrier(f.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                nullptr, 1, &b);
        ++draws;
        withTerminal += terminal.view != VK_NULL_HANDLE;
    }
    void release() { barrier = nullptr; }
};

// guide: begin
int playOnVulkan(World& world) {
    wb::App app(wb::AppOptions{.title = "My game",
                               .keepAwake = true,
                               .renderer = wb::vulkan::appRenderer({.validation = kDebugBuild})});
    wb::vulkan::Device* device = wb::vulkan::deviceOf(app);  // both null in a headless App
    wb::vulkan::Presenter* presenter = wb::vulkan::presenterOf(app);

    // The UI: a score over the world, and a terminal that stands in it.
    auto& score = app.window().root().add<wb::Counter>();
    wb::WorldScreen terminal(app.context(), {.size = {320, 200}});
    terminal.content().add<wb::Button>("Open gate").onClick([&] { world.openGate(); });

    // The world, under the UI.
    if (presenter) {
        presenter->setWorldScreen(terminal);
        presenter->setScene(app.window().id(), {
            .prepare = [&](VkExtent2D size) { world.resize(*device, size); },
            .record = [&](const wb::vulkan::SceneFrame& f) {
                world.draw(f, f.presenter.worldTexture(terminal.window().id()));
            },
            .deviceLost = [&] { world.release(); },
        });
    }

    // The loop.
    app.setEventFilter([&](const SDL_Event& e) {
        return e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && world.click(e.button.x, e.button.y);
    });
    app.setUpdateHandler([&](double dt) {
        world.update(std::min(dt, 0.1));
        score.setValue(world.score());
        if (world.over()) app.quit();
    });
    app.setContinuous(true);
    const int code = app.run();
    if (presenter) presenter->waitIdle();
    world.release();  // the App still has its device
    return code;
}
// guide: end

}  // namespace

TEST_CASE("the game UI guide's game on Vulkan runs") {
    using namespace wb::vulkan::test;
    needWindows();
    const SdlLog log;  // validation messages come here
    World world;
    CHECK(playOnVulkan(world) == 0);
    CHECK(world.draws >= 5);
    CHECK(world.withTerminal == world.draws);
    CHECK(world.prepares >= 5);
    CHECK(world.updates < 2000);
    for (const SdlLog::Line& l : log.lines) FAIL_CHECK("SDL's log: " << l.text);
}

TEST_CASE("the game UI guide's game on Vulkan runs headless, without its scene") {
    REQUIRE(SDL_setenv_unsafe("WIDGETBOX_APP_HEADLESS", "1", 1) == 0);
    World world;
    const int code = playOnVulkan(world);
    SDL_unsetenv_unsafe("WIDGETBOX_APP_HEADLESS");
    CHECK(code == 0);
    CHECK(world.draws == 0);
    CHECK(world.updates == 2000);
}
