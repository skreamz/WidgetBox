// The phone lifecycle and device loss of wb::App on Vulkan. The Android steps run here too: the test
// says what each window's native window is (VulkanAppRenderer::followNativeWindows).
#include "on_vulkan.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <SDL3/SDL_vulkan.h>

#include "app_renderer_vulkan.hpp"
#include "renderer_detail.hpp"
#include "sdl_support.hpp"
#include "widgetbox/world_screen.hpp"

using namespace wb::vulkan::test;

using wb::Lifecycle;
using wb::WindowId;
using wb::sdl3::test::sendAppEvent;
using wb::vulkan::SceneFrame;
using wb::vulkan::detail::DeviceAccess;
using wb::vulkan::detail::PresenterAccess;
using wb::vulkan::detail::RendererAccess;
using wb::vulkan::detail::VulkanAppRenderer;
using Status = wb::vulkan::Presenter::Status;

namespace {

constexpr const char* kGivenUp = "wb::App: the GPU device was lost and could not be re-created: ";

// An App with two windows, a texture, and a scene in the main window, on a system that takes native
// windows away as Android does, or on one that does not.
struct Phone : OnVulkan {
  bool android;
  VulkanAppRenderer& r = static_cast<VulkanAppRenderer&>(inner());
  std::map<SDL_Window*, void*> native;
  std::uintptr_t made = 0;
  WindowId tool = open("tool").id();
  wb::TextureId texture{};
  int recorded = 0, scenesLost = 0;
  std::vector<Lifecycle> seen;

  explicit Phone(bool followsWindows = true) : android(followsWindows) {
    if (android) {
      newWindows();
      r.followNativeWindows([this](SDL_Window* w) {
        const auto it = native.find(w);
        return it == native.end() ? nullptr : it->second;
      });
    }
    const std::vector<std::byte> white(4 * 4 * 4, std::byte{255});
    texture = ctx.createTexture({.width = 4, .height = 4, .format = wb::PixelFormat::RGBA8}, white);
    presenter->setScene(main, scene());
    app.setLifecycleHandler([this](Lifecycle l) { seen.push_back(l); });
    step(3);
    REQUIRE(presented());
    REQUIRE(recorded == 3);
  }
  wb::vulkan::Scene scene() {
    return {.record = [this](const SceneFrame&) { ++recorded; }, .deviceLost = [this] { ++scenesLost; }};
  }
  bool presented() const {
    return presenter->status(main) == Status::Presented && presenter->status(tool) == Status::Presented;
  }
  // The system gives each window a new native window, or takes it away.
  void newWindow(WindowId id) { native[sdl(id)] = reinterpret_cast<void*>(++made * 16); }
  void newWindows() {
    newWindow(main);
    newWindow(tool);
  }
  void noWindow(WindowId id) { native[sdl(id)] = nullptr; }
  void noWindows() {
    noWindow(main);
    noWindow(tool);
  }
  bool hasSurface(WindowId id) const {
    CHECK((r.surface(id) != VK_NULL_HANDLE) == PresenterAccess::hasSurface(*presenter, id));
    return r.surface(id) != VK_NULL_HANDLE;
  }
  int resets() const { return static_cast<int>(std::ranges::count(seen, Lifecycle::DeviceReset)); }
  std::uint64_t swapchains() const { return presenter->stats().swapchainsCreated; }
  std::uint64_t shown() const { return presenter->stats().framesPresented; }
  static void background() {
    sendAppEvent(SDL_EVENT_WILL_ENTER_BACKGROUND);
    sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
  }
  static void foreground() {
    sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
    sendAppEvent(SDL_EVENT_DID_ENTER_FOREGROUND);
  }
};

void noLines(const SdlLog& log) {
  for (const SdlLog::Line& l : log.lines) FAIL_CHECK("SDL's log: " << l.text);
}

}  // namespace

TEST_CASE("lifecycle: background and return") {
  bool android = false;
  SUBCASE("Android") { android = true; }
  SUBCASE("a system that leaves the windows alone") {}
  Phone p(android);
  const SdlLog log;
  const std::uint64_t images = p.renderer->stats().imagesCreated;
  const VkDevice device = p.device->device();
  for (int i = 0; i < 20; ++i) {
    CAPTURE(i);
    p.step(2);  // the last ones are still in flight
    REQUIRE(p.presented());
    const std::uint64_t swapchains = p.swapchains(), shown = p.shown();
    Phone::background();
    CHECK(p.hasSurface(p.main) == !android);
    CHECK(p.hasSurface(p.tool) == !android);
    CHECK(p.presenter->target(p.tool).has_value() == !android);
    if (i % 2 == 1) sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);  // once more is nothing
    if (android) p.noWindows();
    const int recorded = p.recorded;
    p.step(2);
    CHECK(p.shown() == shown);
    CHECK(p.recorded == recorded);
    if (android) p.newWindows();
    Phone::foreground();
    CHECK(p.hasSurface(p.main));  // made on the way back, not in the first frame
    CHECK(p.hasSurface(p.tool));
    p.app.iterate(false);
    CHECK(p.presented());
    CHECK(p.recorded == recorded + 1);
    CHECK(p.shown() == shown + 2);
    CHECK(p.swapchains() == swapchains + (android ? 2 : 0));
  }
  CHECK(p.renderer->stats().imagesCreated == images);
  CHECK(p.renderer->hasTexture(p.texture));
  CHECK(p.device->device() == device);
  CHECK(p.resets() == 0);
  CHECK(p.scenesLost == 0);
  CHECK(p.r.failures() == 0);
  noLines(log);
}

TEST_CASE("lifecycle: the App ends in the background") {
  Phone p;
  p.step(2);
  Phone::background();
  SUBCASE("without its windows") { p.noWindows(); }
  SUBCASE("on the way back") {
    p.newWindows();
    sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  }
}

TEST_CASE("lifecycle: a surface lost during a frame, before the background event") {
  Phone p;
  const SdlLog log;
  // The system takes the native windows away once the frame has looked at them.
  const auto lose = [&](void (*inject)(wb::vulkan::Presenter&, std::uint32_t, PresenterAccess::Window)) {
    p.presenter->setScene(p.main, {.prepare =
                                       [&p, inject](VkExtent2D) {
                                         p.noWindows();
                                         inject(*p.presenter, 1, p.main);
                                         inject(*p.presenter, 1, p.tool);
                                       },
                                   .record = [&p](const SceneFrame&) { ++p.recorded; }});
  };
  SUBCASE("at acquire") { lose(&PresenterAccess::injectAcquireSurfaceLost); }
  SUBCASE("at present") { lose(&PresenterAccess::injectPresentSurfaceLost); }
  p.step();
  CHECK(p.presenter->status(p.main) == Status::SurfaceLost);
  CHECK(p.presenter->status(p.tool) == Status::SurfaceLost);
  CHECK_FALSE(p.hasSurface(p.main));
  p.presenter->setScene(p.main, p.scene());
  // It neither fails nor asks for frames until there is a window again.
  p.step(5);
  const std::uint64_t frames = p.app.frameCount(), swapchains = p.swapchains();
  p.still(0.1);
  CHECK(p.app.frameCount() == frames);
  CHECK(p.r.missedFrames() == 0);
  CHECK(p.r.failures() == 0);
  Phone::background();
  p.newWindows();
  Phone::foreground();
  p.app.iterate(false);
  CHECK(p.presented());
  CHECK(p.swapchains() == swapchains + 2);
  CHECK(p.resets() == 0);
  noLines(log);
}

TEST_CASE("lifecycle: a re-created activity") {
  Phone p;
  const SdlLog log;
  const std::uint64_t swapchains = p.swapchains();
  SUBCASE("with lifecycle events") {
    Phone::background();
    p.newWindows();
    Phone::foreground();
    p.app.iterate(false);
    CHECK(p.presented());
    CHECK(p.swapchains() == swapchains + 2);
  }
  SUBCASE("without") {
    p.newWindows();
    p.step();
    CHECK(p.presented());  // this very frame
    CHECK(p.swapchains() == swapchains + 2);
  }
  SUBCASE("without, and the UI is still") {
    REQUIRE_FALSE(p.ctx.needsRedraw());
    CHECK(p.r.missedFrames() == 0);
    p.newWindows();
    CHECK(p.r.missedFrames() == 1);
    p.app.iterate(false);  // the App sees to it
    CHECK(p.presented());
    CHECK(p.swapchains() == swapchains + 2);
    CHECK(p.r.missedFrames() == 0);
    const std::uint64_t frames = p.app.frameCount();
    p.still(0.1);
    CHECK(p.app.frameCount() == frames);  // once
  }
  SUBCASE("one window's only") {
    const VkSurfaceKHR other = p.r.surface(p.tool);
    p.newWindow(p.main);
    p.step();
    CHECK(p.presented());
    CHECK(p.swapchains() == swapchains + 1);
    CHECK(p.r.surface(p.tool) == other);
  }
  SUBCASE("a new size with it") {
    REQUIRE(SDL_SetWindowSize(p.sdl(p.main), 400, 300));
    p.newWindow(p.main);
    p.step();
    CHECK(p.presented());
    CHECK(sameExtent(p.presenter->extent(), 400, 300));
    CHECK(p.swapchains() == swapchains + 1);
  }
  SUBCASE("a window that goes for a while, without any event") {
    p.noWindow(p.main);
    p.step(3);
    CHECK_FALSE(p.hasSurface(p.main));
    CHECK(p.presenter->status(p.main) == Status::Skipped);
    CHECK(p.presenter->status(p.tool) == Status::Presented);
    CHECK(p.r.missedFrames() == 0);
    p.newWindow(p.main);
    p.app.iterate(false);  // the UI is still, and the App sees to it all the same
    CHECK(p.presented());
    CHECK(p.swapchains() == swapchains + 1);
  }
  p.step(3);
  CHECK(p.presented());
  CHECK(p.r.failures() == 0);
  noLines(log);
}

TEST_CASE("lifecycle: the foreground comes before the window") {
  Phone p;
  const SdlLog log;
  Phone::background();
  p.noWindows();
  Phone::foreground();
  CHECK_FALSE(p.app.suspended());
  const std::uint64_t shown = p.shown(), swapchains = p.swapchains();
  p.step(6);
  // A window opened meanwhile waits like the others.
  const WindowId late = p.open("late").id();
  p.step(2);
  CHECK(p.shown() == shown);
  CHECK(p.swapchains() == swapchains);
  CHECK_FALSE(p.hasSurface(p.main));
  CHECK_FALSE(p.has(late));
  // Also when nobody asks for the missed frames between them.
  for (int i = 0; i < 5; ++i) {
    p.ctx.requestRedraw();
    p.ctx.render();
    CHECK_FALSE(p.r.present());
  }
  CHECK(p.r.failures() == 0);
  CHECK(p.r.missedFrames() == 0);
  p.newWindow(p.tool);
  p.app.iterate(false);
  CHECK(p.presenter->status(p.tool) == Status::Presented);
  CHECK(p.presenter->status(p.main) == Status::Skipped);
  p.newWindow(p.main);
  p.newWindow(late);
  p.app.iterate(false);
  CHECK(p.presented());
  CHECK(p.presenter->status(late) == Status::Presented);
  CHECK(p.swapchains() == swapchains + 3);
  CHECK(p.resets() == 0);
  noLines(log);
}

TEST_CASE("lifecycle: a surface that cannot be made on the way back is made with a later frame") {
  Phone p;
  Phone::background();
  p.newWindows();
  PresenterAccess::injectFormatsSurfaceLost(*p.presenter, 1, p.tool);
  Phone::foreground();
  CHECK_FALSE(p.app.suspended());
  CHECK(p.hasSurface(p.main));
  CHECK_FALSE(p.hasSurface(p.tool));  // the injected loss hit it
  CHECK_NOTHROW(p.app.iterate(false));
  CHECK(p.presented());
  CHECK(p.r.failures() == 0);
}

TEST_CASE("lifecycle: the background comes while a scene runs the App's loop") {
  for (const bool android : {true, false}) {
    for (const bool inPrepare : {true, false}) {
      CAPTURE(android);
      CAPTURE(inPrepare);
      Phone p(android);
      bool once = true;
      const auto nest = [&] {
        if (!std::exchange(once, false)) return;
        std::thread([] { SDL_RunOnMainThread([](void*) { Phone::background(); }, nullptr, false); }).join();
        p.app.iterate(false);
        CHECK(p.presenter->paused());
        CHECK_FALSE(p.app.suspended());
        CHECK(p.hasSurface(p.main));  // the frame around it still draws into it
      };
      p.presenter->setScene(p.main, {.prepare = [&](VkExtent2D) { if (inPrepare) nest(); },
                                     .record = [&](const SceneFrame&) { if (!inPrepare) nest(); }});
      p.step();
      CHECK_FALSE(once);
      CHECK(p.app.suspended());
      CHECK(p.hasSurface(p.main) == !android);
      const std::uint64_t shown = p.shown();
      p.step(2);
      CHECK(p.shown() == shown);
      if (android) p.newWindows();
      Phone::foreground();
      p.app.iterate(false);
      CHECK(p.presented());
      CHECK(p.resets() == 0);
    }
  }
}

TEST_CASE("lifecycle: the background comes while the App is busy, outside a frame") {
  for (const bool android : {true, false}) {
    CAPTURE(android);
    Phone p(android);
    p.step(2);  // the last ones are still in flight
    bool once = true;
    p.app.setUpdateHandler([&](double) {
      if (!std::exchange(once, false)) return;
      DeviceAccess::injectLossAtNextWait(*p.device);
      Phone::background();
      CHECK(p.device->lost());  // it waited for the GPU before the watch returned
      CHECK(p.presenter->paused());
      CHECK_FALSE(p.app.suspended());
      CHECK(p.hasSurface(p.main));  // the rest comes at the step's end
    });
    p.app.iterate(false);
    REQUIRE_FALSE(once);
    CHECK(p.app.suspended());
    CHECK(p.hasSurface(p.main) == !android);
    CHECK(p.resets() == 0);
    if (android) p.newWindows();
    Phone::foreground();
    p.app.iterate(false);
    CHECK(p.resets() == 1);
    p.app.iterate(false);
    CHECK(p.presented());
  }
}

TEST_CASE("lifecycle: device loss") {
  Phone p;
  wb::WorldScreen screen(p.ctx, wb::WorldScreenDesc{.size{32, 24}, .pixelsPerUnit = 1});
  screen.content().add<Fill>();
  p.presenter->setWorldScreen(screen);
  const auto inWorld = [&] { return p.presenter->worldTexture(screen.window().id()).view != VK_NULL_HANDLE; };
  p.step(2);
  REQUIRE(inWorld());
  const auto lose = [&] { DeviceAccess::injectDeviceLost(*p.device); };
  const auto whole = [&] {
    CHECK(p.presented());
    CHECK(inWorld());
    CHECK(p.renderer->hasTexture(p.texture));
    CHECK(p.r.failures() == 0);
  };

  SUBCASE("each step in its place") {
    std::vector<std::string> steps;
    const VkDevice old = p.device->device();
    const auto sceneLost = [&](const char* name) {
      return [&, name] {
        steps.emplace_back(name);
        // The old device is there yet. (That the Context knows by then: "device loss steps", with the fake.)
        CHECK(p.device->device() == old);
        CHECK(p.renderer->hasTexture(p.texture));
        CHECK(p.presenter->target().has_value());
      };
    };
    p.presenter->setScene(p.main, {.record = [](const SceneFrame&) {}, .deviceLost = sceneLost("a scene")});
    p.presenter->setScene(p.tool, {.record = [](const SceneFrame&) {}, .deviceLost = sceneLost("a scene")});
    p.app.setLifecycleHandler([&](Lifecycle l) {
      REQUIRE(l == Lifecycle::DeviceReset);
      steps.emplace_back("the reset");
      CHECK(p.presenter->target().has_value());
      CHECK_FALSE(p.renderer->deviceLost());
      CHECK_FALSE(p.app.suspended());
      CHECK(p.ctx.needsRedraw());  // resumed
    });
    p.step(2);
    lose();
    p.step();
    CHECK(steps == std::vector<std::string>{"a scene", "a scene", "the reset"});
    p.app.iterate(false);
    whole();
  }
  SUBCASE("that fails twice") {
    RendererAccess::injectRecreateFailure(*p.renderer);
    lose();
    const double start = seconds();
    p.step();
    CHECK(p.resets() == 0);
    RendererAccess::injectRecreateFailure(*p.renderer);
    while (p.resets() == 0 && seconds() - start < 10) p.app.iterate(true);
    CHECK(seconds() - start >= 1.9);  // a second between the tries, as on SDL's renderer
    CHECK(p.resets() == 1);
    CHECK(p.scenesLost == 1);
    p.app.iterate(false);
    whole();
  }
  SUBCASE("that gives up") {
    // As with SDL's renderer: five devices that never showed a frame, and then no more.
    lose();
    for (int i = 1; i <= 5; ++i) {
      CHECK_NOTHROW(p.app.iterate(false));
      CHECK(p.resets() == i);
      lose();
    }
    std::string what;
    try {
      p.app.iterate(false);
    } catch (const std::runtime_error& e) {
      what = e.what();
    }
    CHECK(p.resets() == 5);
    CHECK_MESSAGE(what.starts_with(kGivenUp), what);
    CHECK_MESSAGE(what.size() > std::string_view(kGivenUp).size(), what);
  }
  SUBCASE("with windows that moved") {
    // No swapchain is tried on a surface whose native window is gone.
    const std::uint64_t swapchains = p.swapchains();
    lose();
    p.newWindows();
    p.step();
    CHECK(p.resets() == 1);
    CHECK(p.swapchains() == swapchains + 2);
    p.app.iterate(false);
    whole();
    CHECK(p.swapchains() == swapchains + 2);
  }
  SUBCASE("while the scene throws in every frame") {
    p.presenter->setScene(p.main, {.prepare = [](VkExtent2D) { throw std::runtime_error("scene"); },
                                   .record = [](const SceneFrame&) {}});
    CHECK_THROWS_WITH_AS(p.step(), "scene", std::runtime_error);
    CHECK(p.resets() == 0);
    // Nothing is submitted that would tell: the frame that throws has to ask.
    DeviceAccess::injectLossAtNextWait(*p.device);
    CHECK_THROWS_WITH_AS(p.step(), "scene", std::runtime_error);
    CHECK(p.resets() == 1);
    CHECK_THROWS_WITH_AS(p.step(), "scene", std::runtime_error);
    CHECK(p.resets() == 1);
    p.presenter->setScene(p.main, p.scene());
    p.step();
    whole();
  }
  SUBCASE("while a scene's deviceLost runs the App's loop, and the background comes") {
    p.presenter->setScene(p.main, {.record = [](const SceneFrame&) {},
                                   .deviceLost = [&] {
                                     std::thread([] {
                                       SDL_RunOnMainThread([](void*) { Phone::background(); }, nullptr, false);
                                     }).join();
                                     p.app.iterate(false);
                                     CHECK_FALSE(p.app.suspended());
                                   }});
    lose();
    p.step();
    p.app.iterate(false);
    CHECK(p.app.suspended());
    CHECK(p.ctx.suspended());
    CHECK_FALSE(p.hasSurface(p.main));
    p.presenter->setScene(p.main, p.scene());
    p.newWindows();
    Phone::foreground();
    p.app.iterate(false);
    CHECK(p.resets() == 1);
    whole();
  }
}

TEST_CASE("lifecycle: a device lost in the background is made again on the way back") {
  enum class Found { InTheLastFrame, OnTheWayThere, WhileThere };
  for (const Found how : {Found::InTheLastFrame, Found::OnTheWayThere, Found::WhileThere}) {
    for (const bool windowFirst : {true, false}) {
      CAPTURE(static_cast<int>(how));
      CAPTURE(windowFirst);
      Phone p;
      if (how == Found::InTheLastFrame) {
        p.presenter->setScene(p.main, {.record = [&](const SceneFrame&) {
                                         DeviceAccess::injectDeviceLost(*p.device);
                                         Phone::background();  // applied at the step's end
                                       }});
        p.step();
        p.presenter->setScene(p.main, p.scene());
      } else if (how == Found::OnTheWayThere) {
        DeviceAccess::injectLossAtNextWait(*p.device);
        Phone::background();
      } else {
        Phone::background();
        DeviceAccess::injectDeviceLost(*p.device);
      }
      CHECK(p.app.suspended());
      CHECK(p.device->lost());  // the App waited for the GPU
      p.noWindows();
      p.step(3);
      CHECK(p.resets() == 0);
      CHECK(p.device->lost());
      const std::uint64_t swapchains = p.swapchains();
      if (windowFirst) p.newWindows();
      Phone::foreground();
      p.app.iterate(false);
      CHECK(p.resets() == 1);
      if (!windowFirst) {
        p.app.iterate(false);
        CHECK_FALSE(p.hasSurface(p.main));
        p.newWindows();
      }
      p.app.iterate(false);
      CHECK(p.presented());
      CHECK(p.renderer->hasTexture(p.texture));
      CHECK(p.r.failures() == 0);
      CHECK(p.swapchains() == swapchains + 2);
    }
  }
}

namespace {

// The pixels of a window's last frame.
class Pixels {
 public:
  explicit Pixels(OnVulkan& app) : g_(app), fns_(RendererAccess::state(*app.renderer).dfn) {
    PresenterAccess::setCapabilities(*g_.presenter, [](VkSurfaceCapabilitiesKHR&) {});  // to copy from it
    const VkDevice d = g_.device->device();
    const auto instanceProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    const auto proc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
        instanceProc(g_.device->instance(), "vkGetDeviceProcAddr"));
    unmap_ = reinterpret_cast<PFN_vkUnmapMemory>(proc(d, "vkUnmapMemory"));
    copyImage_ = reinterpret_cast<PFN_vkCmdCopyImageToBuffer>(proc(d, "vkCmdCopyImageToBuffer"));
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = kBytes;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    REQUIRE(fns_.vkCreateBuffer(d, &bi, nullptr, &buffer_) == VK_SUCCESS);
    VkMemoryRequirements needs{};
    fns_.vkGetBufferMemoryRequirements(d, buffer_, &needs);
    const VkPhysicalDeviceMemoryProperties& memory = RendererAccess::state(*g_.renderer).memory;
    constexpr VkMemoryPropertyFlags kWanted =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = needs.size;
    while (ai.memoryTypeIndex < memory.memoryTypeCount &&
           ((needs.memoryTypeBits >> ai.memoryTypeIndex & 1u) == 0 ||
            (memory.memoryTypes[ai.memoryTypeIndex].propertyFlags & kWanted) != kWanted))
      ++ai.memoryTypeIndex;
    REQUIRE(ai.memoryTypeIndex < memory.memoryTypeCount);
    REQUIRE(fns_.vkAllocateMemory(d, &ai, nullptr, &memory_) == VK_SUCCESS);
    REQUIRE(fns_.vkBindBufferMemory(d, buffer_, memory_, 0) == VK_SUCCESS);
    PresenterAccess::onDrawn(*g_.presenter, [this](VkCommandBuffer cmd, VkImage image) { copy(cmd, image); });
  }
  ~Pixels() {
    PresenterAccess::onDrawn(*g_.presenter, {});
    g_.device->waitIdle();
    fns_.vkDestroyBuffer(g_.device->device(), buffer_, nullptr);
    fns_.vkFreeMemory(g_.device->device(), memory_, nullptr);
  }
  Pixels(const Pixels&) = delete;
  Pixels& operator=(const Pixels&) = delete;

  std::vector<std::byte> frame() {
    g_.step();
    REQUIRE(g_.presenter->status(g_.main) == Status::Presented);
    REQUIRE(sameExtent(g_.presenter->extent(), kWidth, kHeight));
    g_.device->waitIdle();
    void* at = nullptr;
    REQUIRE(fns_.vkMapMemory(g_.device->device(), memory_, 0, VK_WHOLE_SIZE, 0, &at) == VK_SUCCESS);
    const auto* bytes = static_cast<const std::byte*>(at);
    std::vector<std::byte> out(bytes, bytes + kBytes);
    unmap_(g_.device->device(), memory_);
    return out;
  }

 private:
  static constexpr int kWidth = 320, kHeight = 200;
  static constexpr std::size_t kBytes = std::size_t{320} * 200 * 4;

  void copy(VkCommandBuffer cmd, VkImage image) const {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fns_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                              0, nullptr, 1, &b);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {kWidth, kHeight, 1};
    copyImage_(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer_, 1, &c);
    b.srcAccessMask = b.dstAccessMask = 0;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkBufferMemoryBarrier read{};
    read.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    read.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    read.srcQueueFamilyIndex = read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    read.buffer = buffer_;
    read.size = VK_WHOLE_SIZE;
    fns_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                              VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 1,
                              &read, 1, &b);
  }

  OnVulkan& g_;
  const wb::vulkan::detail::DeviceFns& fns_;
  PFN_vkUnmapMemory unmap_ = nullptr;
  PFN_vkCmdCopyImageToBuffer copyImage_ = nullptr;
  VkBuffer buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory memory_ = VK_NULL_HANDLE;
};

}  // namespace

TEST_CASE("lifecycle: low memory") {
  OnVulkan g;
  // An effect: it has a layer texture, which the trim frees.
  struct Softened : wb::Widget {
    void paintContent(wb::Painter& painter) override {
      painter.fillRect({20, 20, 80, 60}, {20, 220, 40, 255});
      painter.fillRect({60, 40, 80, 60}, {20, 40, 220, 255});
    }
  };
  g.app.window().root().add<Softened>().setEffects(wb::Effects{.isolate = true});
  Pixels pixels(g);
  const std::vector<std::byte> before = pixels.frame();
  REQUIRE(g.renderer->stats().layerTexturesLive > 0);
  REQUIRE(std::ranges::adjacent_find(before, std::not_equal_to<>()) != before.end());
  sendAppEvent(SDL_EVENT_LOW_MEMORY);
  CHECK(g.app.lastTrim().rendererBytes > 0);
  CHECK(g.renderer->stats().layerTexturesLive == 0);
  CHECK((pixels.frame() == before));
  CHECK(g.renderer->stats().layerTexturesLive > 0);
}
