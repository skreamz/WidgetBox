// wb::App on wb::vulkan (widgetbox/app_vulkan.hpp). SDL's offscreen driver gives each window a headless
// surface, where the device has them.
#include "app_vk_support.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <stdexcept>
#include <type_traits>

#include <SDL3/SDL_vulkan.h>

#include "alloc_counter.hpp"
#include "app_detail.hpp"
#include "app_renderer_vulkan.hpp"
#include "on_vulkan.hpp"
#include "renderer_detail.hpp"
#include "sdl_support.hpp"
#include "widgetbox/dock.hpp"
#include "widgetbox/sdl3.hpp"
#include "widgetbox/widgets.hpp"
#include "widgetbox/world_screen.hpp"

using namespace wb::vulkan::test;

using wb::App;
using wb::AppOptions;
using wb::WindowId;
using wb::vulkan::AppRendererOptions;
using wb::vulkan::Presenter;
using wb::vulkan::SceneFrame;
using wb::vulkan::Unavailable;
using wb::vulkan::detail::DeviceAccess;
using wb::vulkan::detail::PresenterAccess;
using wb::vulkan::detail::RendererAccess;
using Status = wb::vulkan::Presenter::Status;

namespace {

// An App's constructor on Vulkan: what Unavailable says, or why it was not thrown.
std::string unavailable(const AppRendererOptions& r = {}) {
  try {
    const App app(AppOptions{.size{320, 200}, .installText = false, .renderer = wb::vulkan::appRenderer(validated(r))});
    return "(no exception)";
  } catch (const Unavailable& e) {
    return e.what();
  } catch (const std::exception& e) {
    return std::string("(another exception) ") + e.what();
  }
}

}  // namespace

static_assert(std::is_base_of_v<std::runtime_error, Unavailable>);
static_assert(std::is_aggregate_v<AppRendererOptions>);

TEST_CASE("an App on Vulkan draws") {
  needWindows();
  const SdlLog log;
  {
    OnVulkan g;
    CHECK(g.app.renderer() == nullptr);
    CHECK(g.inner().windowFlags() == SDL_WINDOW_VULKAN);  // else SDL makes the window anew for its surface
    CHECK(g.presenter->windows() == std::vector{g.main});
    CHECK(g.presenter->status(g.main) == Status::Presented);
    int w = 0, h = 0;
    REQUIRE(SDL_GetWindowSizeInPixels(g.sdl(g.main), &w, &h));
    CHECK(sameExtent(g.presenter->extent(), w, h));
    const std::uint64_t presented = g.presenter->stats().framesPresented, frames = g.app.frameCount();
    g.step(10);
    CHECK(g.presenter->stats().framesPresented == presented + 10);
    CHECK(g.app.frameCount() == frames + 10);
    // A still UI draws nothing.
    for (int i = 0; i < 20; ++i) g.app.iterate(false);
    CHECK(g.presenter->stats().framesPresented == presented + 10);
    CHECK(wb::vulkan::deviceOf(g.app) == g.device);
    CHECK(wb::vulkan::rendererOf(g.app) == g.renderer);
    CHECK(wb::vulkan::presenterOf(g.app) == g.presenter);
    CHECK(g.inner().failures() == 0);
    CHECK(g.inner().frameSubmitted());
  }
  for (const SdlLog::Line& l : log.lines) FAIL_CHECK("SDL's log: " << l.text);
}

TEST_CASE("a headless App has none of its objects") {
  const auto none = [](App& app) {
    CHECK(wb::vulkan::deviceOf(app) == nullptr);
    CHECK(wb::vulkan::rendererOf(app) == nullptr);
    CHECK(wb::vulkan::presenterOf(app) == nullptr);
  };
  App app(AppOptions{.size{64, 48}, .installText = false, .headless = true});
  none(app);
  // A headless App does not call the factory.
  App second(AppOptions{.installText = false, .headless = true, .renderer = wb::vulkan::appRenderer(validated())});
  none(second);
}

TEST_CASE("an App on SDL's renderer has none of its objects") {
  App app(AppOptions{.size{64, 48}, .installText = false, .headless = true});
  auto r = wb::sdl3::Renderer::createOwning({});
  if (!r) skip(std::string("no SDL_GPU device: ") + SDL_GetError());
  wb::detail::AppAccess::setRenderer(app, wb::detail::wrapSdl3Renderer(std::move(r)));
  REQUIRE(app.renderer() != nullptr);
  CHECK(wb::vulkan::deviceOf(app) == nullptr);
  CHECK(wb::vulkan::rendererOf(app) == nullptr);
  CHECK(wb::vulkan::presenterOf(app) == nullptr);
}

TEST_CASE("no usable Vulkan") {
  // Set for the App's start only: SDL_Quit drops the hint, and the environment is put back.
  std::optional<Env> env;
  SUBCASE("no loader") {
    env.emplace("SDL_VULKAN_LIBRARY", "/nonexistent/libvulkan.so.1");
  }
  SUBCASE("no driver") {
    env.emplace("VK_DRIVER_FILES", "/nonexistent/icd.json");
  }
  SUBCASE("a video driver without Vulkan") {
    env.emplace("SDL_VIDEO_DRIVER", "dummy");
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  }
  for (const bool host : {false, true}) {
    CAPTURE(host);
    if (host) REQUIRE(SDL_InitSubSystem(SDL_INIT_EVENTS));
    const SDL_InitFlags before = SDL_WasInit(0);
    const std::string what = unavailable();
    constexpr std::string_view kStart = "wb::App on Vulkan: SDL could not load Vulkan: ";
    CHECK_MESSAGE(what.starts_with(kStart), what);
    CHECK_MESSAGE(what.size() > kStart.size(), what);  // and SDL's reason
    CHECK(SDL_WasInit(0) == before);
    if (host) SDL_QuitSubSystem(SDL_INIT_EVENTS);
  }
  // Known before there is a window.
  {
    const wb::sdl3::test::SdlVideo video;
    CHECK_THROWS_AS(wb::vulkan::appRenderer(validated())(), Unavailable);
    // Every load of the loader is undone.
    CHECK(SDL_Vulkan_GetVkGetInstanceProcAddr() == nullptr);
  }
  takeMessages();  // the loader reports a missing driver
  env.reset();
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  // An App without the option starts in the same process, and so does one on Vulkan.
  {
    App app(AppOptions{.size{320, 200}, .installText = false, .headless = true});
    app.iterate(false);
    CHECK(app.frameCount() == 1);
  }
  if (hasWindows()) {
    const OnVulkan g;
    CHECK(g.presenter->status(g.main) == Status::Presented);
  }
}

TEST_CASE("a device that presents to no window is no usable Vulkan") {
  // Where the driver has headless surfaces, a window that gives none stands for one that does not.
  const wb::sdl3::test::SdlVideo video;
  if (!hasWindows()) {
    CHECK_THROWS_AS(
        [] {
          const App app(AppOptions{.installText = false, .renderer = wb::vulkan::appRenderer(validated())});
        }(),
        Unavailable);
    return;
  }
  {
    const auto r = wb::vulkan::appRenderer(validated())();
    CHECK(SDL_Vulkan_GetVkGetInstanceProcAddr() != nullptr);
    CHECK_THROWS_AS(r->open(WindowId{7}, nullptr, true), Unavailable);
  }
  CHECK(SDL_Vulkan_GetVkGetInstanceProcAddr() == nullptr);  // the loader is let go
}

TEST_CASE("a Vulkan without devices is found out before there is a window") {
  const wb::sdl3::test::SdlVideo video;
  REQUIRE(SDL_Vulkan_LoadLibrary(nullptr));
  static PFN_vkGetInstanceProcAddr real = nullptr;
  real = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
  struct NoDevices {
    static VKAPI_ATTR VkResult VKAPI_CALL enumerate(VkInstance, std::uint32_t* count, VkPhysicalDevice*) {
      *count = 0;
      return VK_SUCCESS;
    }
    static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL proc(VkInstance instance, const char* name) {
      if (std::string_view(name) == "vkEnumeratePhysicalDevices")
        return reinterpret_cast<PFN_vkVoidFunction>(&enumerate);
      return real(instance, name);
    }
  };
  wb::vulkan::DeviceCreateInfo info;
  info.getInstanceProcAddr = &NoDevices::proc;
  bool asked = false;
  info.createSurface = [&](VkInstance) {
    asked = true;
    return VkSurfaceKHR{};
  };
  std::string why;
  CHECK(DeviceAccess::begin(info, why) == nullptr);
  CHECK_MESSAGE(why.find("0 physical device(s) found") != std::string::npos, why);
  info.getInstanceProcAddr = real;
  CHECK(DeviceAccess::begin(info, why) != nullptr);
  CHECK_FALSE(asked);  // only finish needs a surface
  SDL_Vulkan_UnloadLibrary();
}

TEST_CASE("the frames in flight are 1 to 8") {
  CHECK_THROWS_AS(wb::vulkan::appRenderer({.framesInFlight = 0}), std::invalid_argument);
  CHECK_THROWS_AS(wb::vulkan::appRenderer({.framesInFlight = 9}), std::invalid_argument);
  CHECK(wb::vulkan::appRenderer({.framesInFlight = 8}));
}

TEST_CASE("several windows") {
  OnVulkan g;
  SUBCASE("opened, resized and closed in any order") {
    std::vector<WindowId> ids;
    for (const char* title : {"a", "b", "c"}) ids.push_back(g.open(title).id());
    g.step(3);
    for (const WindowId id : ids) CHECK(g.presenter->status(id) == Status::Presented);
    REQUIRE(SDL_SetWindowSize(g.sdl(ids[1]), 222, 111));
    REQUIRE(SDL_SetWindowSize(g.sdl(g.main), 400, 300));
    g.step(2);
    CHECK(sameExtent(g.presenter->extent(ids[1]), 222, 111));
    CHECK(sameExtent(g.presenter->extent(g.main), 400, 300));
    CHECK(sameExtent(g.presenter->extent(ids[0]), 160, 120));
    std::vector<std::size_t> order{0, 1, 2};
    SUBCASE("first to last") {}
    SUBCASE("last to first") { order = {2, 1, 0}; }
    SUBCASE("from the middle") { order = {1, 2, 0}; }
    for (const std::size_t i : order) {
      g.close(ids[i]);
      CHECK_FALSE(g.has(ids[i]));
      CHECK(g.sdl(ids[i]) == nullptr);
      g.step();
      CHECK(g.presenter->status(g.main) == Status::Presented);
    }
    CHECK(g.presenter->windows() == std::vector{g.main});
    // One more, after those are gone.
    const WindowId again = g.open("again").id();
    g.step(3);
    CHECK(g.presenter->status(again) == Status::Presented);
  }
  SUBCASE("a panel torn off a dock") {
    auto& space = g.app.window().root().add<wb::DockSpace>();
    space.addPanel("scene", "Scene");
    wb::DockPanel& tools = space.addPanel("tools", "Tools", {"scene", wb::DockSide::Right, 0.25f});
    tools.add<Fill>();
    tools.setDetachable(true);
    g.step(2);
    REQUIRE(space.floatPanel(tools, {20, 20, 150, 100}));
    g.step(3);
    REQUIRE(g.presenter->windows().size() == 2);
    const WindowId os = g.presenter->windows()[1];
    CHECK(tools.window()->id() == os);
    CHECK(g.presenter->status(os) == Status::Presented);
    REQUIRE(space.dockBack(tools));
    g.step(3);
    CHECK(g.presenter->windows() == std::vector{g.main});
    CHECK(g.presenter->status(g.main) == Status::Presented);
  }
  SUBCASE("closed from a scene's callback, during a frame") {
    const WindowId a = g.open("a").id(), b = g.open("b").id();
    g.step(3);
    int closed = 0;
    const auto once = [&](WindowId id) {
      if (closed++ > 0) return;
      g.close(id);
      CHECK_FALSE(g.has(id));
      CHECK(g.sdl(id) == nullptr);
    };
    SUBCASE("its own, in prepare") {
      g.presenter->setScene(a, {.prepare = [&](VkExtent2D) { once(a); }, .record = [](const SceneFrame&) {}});
    }
    SUBCASE("its own, in record") {
      g.presenter->setScene(a, {.record = [&](const SceneFrame&) { once(a); }});
    }
    SUBCASE("another, in record") {
      g.presenter->setScene(g.main, {.record = [&](const SceneFrame&) { once(a); }});
    }
    g.step(2);
    CHECK(closed > 0);
    CHECK_FALSE(g.has(a));
    CHECK(g.presenter->status(b) == Status::Presented);
    CHECK(g.presenter->status(g.main) == Status::Presented);
  }
  SUBCASE("opened from a scene's callback") {
    WindowId opened{};
    g.presenter->setScene(g.main, {.record = [&](const SceneFrame&) {
                                     if (opened == WindowId{}) opened = g.open("late").id();
                                   }});
    g.step(4);
    REQUIRE(opened != WindowId{});
    CHECK(g.presenter->status(opened) == Status::Presented);
  }
}

TEST_CASE("a window's surface and swapchain go before the window") {
  // SDL tells its watches of a window's end before it destroys it.
  struct Watch {
    OnVulkan* g = nullptr;
    int destroyed = 0;
    std::weak_ptr<int> scene;
    std::vector<std::string> wrong;
    static bool SDLCALL see(void* self, SDL_Event* e) {
      if (e->type != SDL_EVENT_WINDOW_DESTROYED) return true;
      auto& w = *static_cast<Watch*>(self);
      ++w.destroyed;
      if (w.g && w.g->presenter->windows().size() != 1) w.wrong.emplace_back("the presenter still has the window");
      if (!w.g && !w.scene.expired()) w.wrong.emplace_back("the presenter still lives");
      return true;
    }
  } watch;
  {
    OnVulkan g;
    auto held = std::make_shared<int>(0);
    watch.scene = held;
    g.presenter->setScene(g.main, {.record = [held](const SceneFrame&) {}});
    held.reset();
    wb::Window& a = g.open("a");
    g.step(3);
    watch.g = &g;
    REQUIRE(SDL_AddEventWatch(&Watch::see, &watch));
    g.ctx.destroyWindow(a);
    CHECK(watch.destroyed == 1);
    g.open("b");
    g.step(3);
    watch.g = nullptr;
  }
  SDL_RemoveEventWatch(&Watch::see, &watch);
  CHECK(watch.destroyed == 3);
  for (const std::string& w : watch.wrong) FAIL_CHECK(w);
}

TEST_CASE("hidden and minimised windows") {
  OnVulkan g;
  const WindowId tool = g.open("tool").id();
  g.step(3);
  REQUIRE(g.presenter->status(tool) == Status::Presented);
  double longest = 0;
  const auto timed = [&](int n) {
    for (int i = 0; i < n; ++i) {
      const double start = seconds();
      g.ctx.requestRedraw();
      g.app.iterate(true);
      longest = std::max(longest, seconds() - start);
    }
  };
  // A window that is not on the screen may never get an image: this one would not.
  constexpr std::uint32_t kNever = 1000000;
  SUBCASE("a hidden window is left out") {
    REQUIRE(SDL_HideWindow(g.sdl(tool)));
    PresenterAccess::injectAcquireTimeout(*g.presenter, kNever, tool);
    timed(5);
    CHECK(g.presenter->status(tool) == Status::Skipped);
    CHECK(g.presenter->status(g.main) == Status::Presented);
    // It was not even asked: the last acquire is the one before, which waited.
    CHECK(PresenterAccess::lastAcquireTimeout(*g.presenter, tool) > 0);
  }
  SUBCASE("with no window to show, the loop neither draws nor spins") {
    REQUIRE(SDL_HideWindow(g.sdl(tool)));
    REQUIRE(SDL_HideWindow(g.sdl(g.main)));
    const std::uint64_t presented = g.presenter->stats().framesPresented;
    g.step(5);
    CHECK_FALSE(g.inner().present());
    CHECK(g.presenter->stats().framesPresented == presented);
    CHECK(g.inner().failures() == 0);
    REQUIRE(SDL_ShowWindow(g.sdl(g.main)));
    timed(3);
    CHECK(g.presenter->status(g.main) == Status::Presented);
  }
  SUBCASE("the only window left in the presenter is hidden") {
    g.close(tool);
    REQUIRE(SDL_HideWindow(g.sdl(g.main)));
    const std::uint64_t presented = g.presenter->stats().framesPresented;
    g.step(5);
    CHECK(g.presenter->stats().framesPresented == presented);  // not cleared either
    CHECK(g.inner().failures() == 0);
  }
  SUBCASE("windows that get no image: one wait, then the App's own pace") {
    PresenterAccess::injectAcquireTimeout(*g.presenter, kNever, tool);
    PresenterAccess::injectAcquireTimeout(*g.presenter, kNever, g.main);
    g.step(1);
    const double start = seconds();
    timed(10);
    CHECK(seconds() - start >= 0.12);  // 10 x 16 ms, less what the steps themselves took
    CHECK(PresenterAccess::lastAcquireTimeout(*g.presenter, tool) == 0);
    CHECK(PresenterAccess::lastAcquireTimeout(*g.presenter, g.main) == 0);
    CHECK(g.inner().failures() == 0);
  }
  CHECK(longest < 0.2);
}

TEST_CASE("vsync, HDR where offered, a preferred device, 1 and 3 frames in flight") {
  SUBCASE("vsync") {
    AppOptions o{.size{320, 200}, .installText = false, .vsync = false};
    OnVulkan g({}, o);
    const VkPresentModeKHR off = PresenterAccess::presentMode(*g.presenter);
    CHECK(g.app.vsync() == (off == VK_PRESENT_MODE_FIFO_KHR));
    if (off == VK_PRESENT_MODE_FIFO_KHR) MESSAGE("this surface offers FIFO only");
    g.app.setVsync(true);
    g.step();
    CHECK(g.app.vsync());
    CHECK(PresenterAccess::presentMode(*g.presenter) == VK_PRESENT_MODE_FIFO_KHR);
    g.app.setVsync(false);
    g.step();
    CHECK(PresenterAccess::presentMode(*g.presenter) == off);  // what it was opened with
    g.app.setVsync(true);
    g.step();
    PresenterAccess::offerOnlyFifo(*g.presenter);
    g.app.setVsync(false);
    g.step();
    CHECK(g.app.vsync());  // what is in use
  }
  SUBCASE("HDR") {
    OnVulkan g({.hdr = true, .sdrWhiteScale = 2.5f});
    CHECK(g.presenter->hdrActive() == (g.presenter->format() == VK_FORMAT_R16G16B16A16_SFLOAT));
    if (!g.presenter->hdrActive()) MESSAGE("no HDR surface format here: SDR");
    CHECK(PresenterAccess::info(*g.presenter).hdr);
    CHECK(PresenterAccess::info(*g.presenter).sdrWhiteScale == 2.5f);
    CHECK(g.presenter->status(g.main) == Status::Presented);
  }
  SUBCASE("a preferred device") {
    std::string name;
    {
      const OnVulkan g;
      name = g.device->deviceName();
    }
    const OnVulkan same({.preferredDeviceName = name});
    CHECK(same.device->deviceName() == name);
  }
  SUBCASE("a preferred device that is not there") {
    const OnVulkan g({.preferredDeviceName = "no such device"});
    CHECK_FALSE(g.device->deviceName().empty());
  }
  for (const std::uint32_t frames : {1u, 3u}) {
    CAPTURE(frames);
    OnVulkan g({.framesInFlight = frames});
    std::vector<std::uint32_t> slots;
    g.presenter->setScene(g.main, {.record = [&](const SceneFrame& f) { slots.push_back(f.slot); }});
    g.step(6);
    REQUIRE(slots.size() == 6);
    CHECK(std::ranges::max(slots) == frames - 1);
  }
}

TEST_CASE("a turned display") {
  for (const bool preRotate : {true, false}) {
    CAPTURE(preRotate);
    OnVulkan g({.preRotate = preRotate});
    PresenterAccess::setCapabilities(*g.presenter, [](VkSurfaceCapabilitiesKHR& c) {
      c.currentTransform = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
      c.supportedTransforms |= VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
    });
    g.step(2);
    CHECK(g.presenter->status(g.main) == Status::Presented);
    CHECK(sameExtent(g.presenter->extent(), preRotate ? 200 : 320, preRotate ? 320 : 200));
  }
}

TEST_CASE("a scene through the App") {
  OnVulkan g;
  g.app.setContinuous(true);
  wb::WorldScreen screen(g.ctx, wb::WorldScreenDesc{.size{32, 24}, .pixelsPerUnit = 1});
  screen.content().add<Fill>();
  g.presenter->setWorldScreen(screen);
  int recorded = 0, withWorld = 0;
  g.presenter->setScene(g.main, {.record = [&](const SceneFrame& f) {
                                  ++recorded;
                                  if (f.presenter.worldTexture(screen.window().id()).view) ++withWorld;
                                  CHECK(f.window == g.main);
                                  CHECK(sameExtent(f.extent, 320, 200));
                                }});
  const std::uint64_t frames = g.app.frameCount();
  for (int i = 0; i < 20; ++i) g.app.iterate(true);  // nothing else asks for a frame
  CHECK(g.app.frameCount() == frames + 20);
  CHECK(recorded == 20);
  CHECK(withWorld == 20);
  // The screen is no window of the App's: it has no surface.
  CHECK(g.presenter->windows() == std::vector{g.main});
  // With no window to draw it for, a scene rests.
  REQUIRE(SDL_HideWindow(g.sdl(g.main)));
  g.app.iterate(false);
  g.app.iterate(false);
  CHECK(recorded <= 21);
}

TEST_CASE("a scene that throws, and one that runs the App's loop") {
  OnVulkan g;
  SUBCASE("throws") {
    bool fail = true;
    int drawn = 0;
    SUBCASE("in prepare") {
      g.presenter->setScene(g.main, {.prepare = [&](VkExtent2D) { if (fail) throw std::runtime_error("scene"); },
                                     .record = [&](const SceneFrame&) { ++drawn; }});
    }
    SUBCASE("in record") {
      g.presenter->setScene(g.main, {.record = [&](const SceneFrame&) {
                                       if (fail) throw std::runtime_error("scene");
                                       ++drawn;
                                     }});
    }
    for (int i = 0; i < 5; ++i) CHECK_THROWS_WITH_AS(g.step(), "scene", std::runtime_error);
    CHECK(g.inner().failures() == 0);
    fail = false;
    g.step();
    CHECK(drawn == 1);
    CHECK(g.presenter->status(g.main) == Status::Presented);
  }
  SUBCASE("runs the loop") {
    int depth = 0, recorded = 0;
    bool nested = true;
    g.presenter->setScene(g.main, {.record = [&](const SceneFrame&) {
                                     ++recorded;
                                     if (depth > 0) return;
                                     ++depth;
                                     nested = g.inner().present() || g.inner().recreate();
                                     g.ctx.requestRedraw();
                                     g.app.iterate(false);
                                     --depth;
                                   }});
    g.step(3);
    CHECK_FALSE(nested);
    CHECK(recorded == 3);
    CHECK(g.presenter->status(g.main) == Status::Presented);
    CHECK_FALSE(g.renderer->deviceLost());
  }
}

TEST_CASE("a still UI: a picture that a window did not get comes later, and then nothing more") {
  OnVulkan g;
  const WindowId tool = g.open("tool").id();
  g.step(3);
  Presenter& p = *g.presenter;
  struct Row {
    const char* what;
    int frames;  // with the first
    std::function<void(WindowId)> spoil;
  };
  const std::vector<Row> rows{
      {"no image in time", 2, [&](WindowId w) { PresenterAccess::injectAcquireTimeout(p, 1, w); }},
      {"out of date at acquire", 2, [&](WindowId w) { PresenterAccess::injectOutOfDate(p, 1, w); }},
      {"out of date at acquire, twice", 3, [&](WindowId w) { PresenterAccess::injectOutOfDate(p, 2, w); }},
      {"out of date at present", 2, [&](WindowId w) { PresenterAccess::injectPresentOutOfDate(p, 1, w); }},
      {"out of date at present, twice", 3, [&](WindowId w) { PresenterAccess::injectPresentOutOfDate(p, 2, w); }},
      {"surface lost at acquire", 2, [&](WindowId w) { PresenterAccess::injectAcquireSurfaceLost(p, 1, w); }},
      {"surface lost at acquire, twice", 3, [&](WindowId w) { PresenterAccess::injectAcquireSurfaceLost(p, 2, w); }},
      {"surface lost at present, twice", 3, [&](WindowId w) { PresenterAccess::injectPresentSurfaceLost(p, 2, w); }},
      {"the next surface is lost at once", 3,
       [&](WindowId w) {
         PresenterAccess::injectAcquireSurfaceLost(p, 1, w);
         PresenterAccess::injectFormatsSurfaceLost(p, 1, w);
       }},
      {"a failed present", 2, [&](WindowId w) { PresenterAccess::injectPresentOutOfMemory(p, 1, w); }},
      {"a failed present, twice", 3, [&](WindowId w) { PresenterAccess::injectPresentOutOfMemory(p, 2, w); }},
  };
  const auto check = [&](const Row& row, WindowId hit) {
    CAPTURE(row.what);
    CAPTURE((hit == tool));
    int recorded = 0;
    p.setScene(hit, {.record = [&](const SceneFrame&) { ++recorded; }});
    row.spoil(hit);
    const std::uint64_t want = g.app.frameCount() + static_cast<std::uint64_t>(row.frames);
    g.ctx.requestRedraw();  // the only one
    g.app.iterate(false);
    CHECK(p.status(hit) != Status::Presented);
    CHECK(recorded <= 1);
    g.untilShown(hit);
    CHECK(p.status(hit) == Status::Presented);
    CHECK(g.app.frameCount() == want);
    CHECK(g.inner().failures() == 0);
    const std::uint64_t frames = g.app.frameCount();
    g.still(0.3);
    CHECK(g.app.frameCount() == frames);
    p.setScene(hit, {});
  };
  SUBCASE("one of two windows") {
    for (const Row& row : rows)
      for (const WindowId hit : {g.main, tool}) {
        check(row, hit);
        CHECK(p.status(hit == tool ? g.main : tool) == Status::Presented);
      }
  }
  SUBCASE("the only window on the screen") {
    REQUIRE(SDL_HideWindow(g.sdl(tool)));
    for (const Row& row : rows) check(row, g.main);
  }
}

TEST_CASE("a scene that throws after a miss is tried less and less often") {
  OnVulkan g;
  const SdlLog log;
  bool fail = false;
  g.presenter->setScene(g.main, {.prepare = [&](VkExtent2D) { if (fail) throw std::runtime_error("scene"); },
                                 .record = [](const SceneFrame&) {}});
  PresenterAccess::injectOutOfDate(*g.presenter, 1);
  g.step();
  REQUIRE(g.presenter->status(g.main) != Status::Presented);
  fail = true;
  int thrown = 0;
  bool over = false;
  g.ctx.addTimer(1, [&] { over = true; });
  while (!over) {
    try {
      g.app.iterate(true);
    } catch (const std::runtime_error&) {
      ++thrown;
    }
  }
  CHECK(thrown >= 3);
  CHECK(thrown <= 10);
  CHECK(log.lines.empty());
  fail = false;
  g.untilShown(g.main);
  CHECK(g.presenter->status(g.main) == Status::Presented);
}

TEST_CASE("a window that keeps failing: the others at full speed, tries far apart, one line in the log") {
  OnVulkan g;
  const WindowId tool = g.open("tool").id();
  g.step(3);
  const SdlLog log;
  int recorded = 0;
  g.presenter->setScene(g.main, {.record = [&](const SceneFrame&) { ++recorded; }});
  PresenterAccess::injectPresentOutOfMemory(*g.presenter, 1000000, tool);
  const std::uint64_t presented = g.presenter->stats().framesPresented;
  g.step(50);
  CHECK(recorded == 50);
  CHECK(g.presenter->stats().framesPresented == presented + 50);
  CHECK(g.presenter->status(tool) == Status::Failed);
  CHECK(g.inner().failures() == 0);
  // One that has just missed its first is not held up by it. (A third is shown, or the frame would
  // count as failed, for which the App asks for another by itself.)
  const WindowId third = g.open("third").id();
  g.step(3);
  PresenterAccess::injectOutOfDate(*g.presenter, 1);
  g.step();
  REQUIRE(g.presenter->status(third) == Status::Presented);
  REQUIRE(g.presenter->status(g.main) != Status::Presented);
  const double start = seconds();
  g.untilShown(g.main);
  CHECK(seconds() - start < 0.15);
  g.close(third);
  g.step();
  // The UI is still now.
  std::uint64_t before = g.app.frameCount();
  g.still(1.1);
  const std::uint64_t tries = g.app.frameCount() - before;
  CHECK(tries >= 3);
  CHECK(tries <= 5);
  // A new size starts over: a try at once, and the next ones soon.
  REQUIRE(SDL_SetWindowSize(g.sdl(tool), 200, 150));
  before = g.app.frameCount();
  g.still(0.4);
  CHECK(g.app.frameCount() - before >= 3);
  // Hidden, it lacks nothing.
  REQUIRE(SDL_HideWindow(g.sdl(tool)));
  g.still(0.05);
  before = g.app.frameCount();
  g.still(0.6);
  CHECK(g.app.frameCount() == before);
  REQUIRE(SDL_ShowWindow(g.sdl(tool)));
  g.still(0.4);
  CHECK(g.app.frameCount() - before >= 3);
  REQUIRE(log.lines.size() == 1);
  CHECK_MESSAGE(log.lines[0].text.find("tool") != std::string::npos, log.lines[0].text);
}

TEST_CASE("a window that fails now and then: one line in the log until it has been well for long") {
  OnVulkan g;
  const WindowId tool = g.open("tool").id();
  g.step(3);
  const SdlLog log;
  const auto failOnce = [&] {
    PresenterAccess::injectPresentOutOfMemory(*g.presenter, 1, tool);
    g.step();
    REQUIRE(g.presenter->status(tool) == Status::Failed);
  };
  for (int i = 0; i < 40; ++i) {
    failOnce();
    g.step();
    REQUIRE(g.presenter->status(tool) == Status::Presented);
  }
  CHECK(log.lines.size() == 1);
  g.step(150);
  failOnce();
  CHECK(log.lines.size() == 1);
  g.step(310);
  failOnce();
  CHECK(log.lines.size() == 2);
}

TEST_CASE("a window that fails now and then: some seconds of being well end it for the log too") {
  OnVulkan g;
  auto& r = static_cast<wb::vulkan::detail::VulkanAppRenderer&>(g.inner());
  const SdlLog log;
  const auto failOnce = [&] {
    PresenterAccess::injectPresentOutOfMemory(*g.presenter, 1, g.main);
    g.step();
    REQUIRE(g.presenter->status(g.main) == Status::Failed);
  };
  failOnce();
  CHECK(log.lines.size() == 1);
  // Failing all the while is no being well, however long.
  r.skipLogTime(60);
  failOnce();
  CHECK(log.lines.size() == 1);
  g.step();
  r.skipLogTime(5);
  failOnce();
  CHECK(log.lines.size() == 1);
  // A still UI: one good frame, and then nothing for a while.
  g.step();
  r.skipLogTime(11);
  failOnce();
  CHECK(log.lines.size() == 2);
}

TEST_CASE("a window that only lacks an image is not logged") {
  OnVulkan g;
  const SdlLog log;
  PresenterAccess::injectAcquireTimeout(*g.presenter, 20);
  g.step(20);
  CHECK(g.presenter->status(g.main) == Status::Skipped);
  CHECK(log.lines.empty());
}

TEST_CASE("the only window gets no image: one wait, then it is only asked") {
  OnVulkan g;
  g.app.setContinuous(true);
  PresenterAccess::injectAcquireTimeout(*g.presenter, 6);
  std::vector<std::uint64_t> asked;
  for (int i = 0; i < 6; ++i) {
    g.app.iterate(false);
    asked.push_back(PresenterAccess::lastAcquireTimeout(*g.presenter));
  }
  CHECK(asked == std::vector<std::uint64_t>{250'000'000, 0, 0, 0, 0, 0});
  const double start = seconds();
  while (g.presenter->status(g.main) != Status::Presented && seconds() - start < 2) g.app.iterate(false);
  CHECK(g.presenter->status(g.main) == Status::Presented);
  g.app.iterate(false);
  CHECK(PresenterAccess::lastAcquireTimeout(*g.presenter) == 250'000'000);  // as any other window again
}

TEST_CASE("failed frames") {
  // A failed frame's texture work is submitted once more on its own.
  constexpr std::uint32_t kSubmitsPerFrame = 2;
  OnVulkan g;
  const WindowId tool = g.open("tool").id();
  g.step(3);
  SUBCASE("a window that fails while another shows the frame is no failed frame") {
    PresenterAccess::injectPresentOutOfMemory(*g.presenter, 1000, tool);
    g.step(6);
    CHECK(g.presenter->status(tool) == Status::Failed);
    CHECK(g.presenter->status(g.main) == Status::Presented);
    CHECK(g.inner().failures() == 0);
    CHECK(g.inner().frameSubmitted());
  }
  SUBCASE("frames that no window shows are counted, and one that is shown ends the count") {
    PresenterAccess::injectSubmitFailure(*g.presenter, 2 * kSubmitsPerFrame);
    g.step(1);
    CHECK(g.inner().failures() == 1);
    CHECK_FALSE(g.inner().error().empty());
    g.step(1);
    CHECK(g.inner().failures() == 2);
    g.step(1);
    CHECK(g.inner().failures() == 0);
  }
  SUBCASE("a frame that was shown ends the count, also when its scene threw") {
    PresenterAccess::injectSubmitFailure(*g.presenter, kSubmitsPerFrame);
    g.step(1);
    CHECK(g.inner().failures() == 1);
    g.presenter->setScene(tool, {.record = [](const SceneFrame&) { throw std::runtime_error("scene"); }});
    CHECK_THROWS_WITH_AS(g.step(1), "scene", std::runtime_error);
    CHECK(g.presenter->status(g.main) == Status::Presented);
    CHECK(g.inner().failures() == 0);
  }
  SUBCASE("three in a row make the device again") {
    int resets = 0;
    g.app.setLifecycleHandler([&](wb::Lifecycle l) { resets += l == wb::Lifecycle::DeviceReset; });
    const VkDevice old = g.device->device();
    PresenterAccess::injectSubmitFailure(*g.presenter, 3 * kSubmitsPerFrame);
    g.step(3);
    CHECK(resets == 1);
    CHECK(g.inner().failures() == 0);
    CHECK_FALSE(g.inner().frameSubmitted());
    g.step(2);
    CHECK(g.inner().frameSubmitted());
    CHECK(g.presenter->status(tool) == Status::Presented);
    static_cast<void>(old);  // a driver may give the new device the old handle
  }
  SUBCASE("three in a row make the device again, also when their work was submitted") {
    // The device is not lost, and still has the last of them.
    bool scenes = false;
    SUBCASE("without a scene") {}
    SUBCASE("with a scene in each window") { scenes = true; }
    int resets = 0, scenesLost = 0;
    g.app.setLifecycleHandler([&](wb::Lifecycle l) { resets += l == wb::Lifecycle::DeviceReset; });
    if (scenes)
      for (const WindowId w : {g.main, tool})
        g.presenter->setScene(w, {.record = [](const SceneFrame&) {}, .deviceLost = [&] { ++scenesLost; }});
    g.step();
    for (int round = 1; round <= 3; ++round) {
      CAPTURE(round);
      for (const WindowId w : {g.main, tool}) PresenterAccess::injectPresentOutOfMemory(*g.presenter, 3, w);
      g.step(3);
      CHECK(resets == round);
      CHECK(scenesLost == (scenes ? 2 * round : 0));
      g.step(2);
      CHECK(g.presenter->status(g.main) == Status::Presented);
      CHECK(g.presenter->status(tool) == Status::Presented);
      CHECK(g.inner().failures() == 0);
    }
  }
}

TEST_CASE("a lost device is made again at once") {
  OnVulkan g;
  const WindowId tool = g.open("tool").id();
  int recorded = 0, scenesLost = 0, resets = 0;
  g.presenter->setScene(tool, {.record = [&](const SceneFrame&) { ++recorded; }, .deviceLost = [&] { ++scenesLost; }});
  g.app.setLifecycleHandler([&](wb::Lifecycle l) { resets += l == wb::Lifecycle::DeviceReset; });
  const auto target = g.device->dynamicRendering()
                          ? g.renderer->addTarget({.format = VK_FORMAT_R8G8B8A8_UNORM})
                          : std::nullopt;
  g.step(3);
  const auto lose = [&] {
    DeviceAccess::injectDeviceLost(*g.device);
    g.ctx.requestRedraw();
    g.app.iterate(false);
  };
  SUBCASE("in one iterate") {
    lose();
    CHECK(resets == 1);
    CHECK(scenesLost == 1);
    CHECK_FALSE(g.inner().frameSubmitted());
    recorded = 0;
    g.app.iterate(false);  // the App asks for the frame itself
    CHECK(recorded == 1);
    CHECK(g.inner().frameSubmitted());
    CHECK(g.inner().failures() == 0);
    CHECK(g.presenter->status(g.main) == Status::Presented);
    CHECK(g.presenter->status(tool) == Status::Presented);
    if (target) CHECK_FALSE(RendererAccess::state(*g.renderer).targets[static_cast<std::size_t>(*target)].retired);
    // And once more.
    lose();
    CHECK(resets == 2);
    g.step();
    CHECK(g.presenter->status(tool) == Status::Presented);
  }
  SUBCASE("windows opened and closed while there is no device") {
    RendererAccess::injectRecreateFailure(*g.renderer);
    lose();
    CHECK(resets == 0);
    CHECK_FALSE(g.inner().error().empty());
    const WindowId late = g.open("late").id(), gone = g.open("gone").id();
    g.close(gone);
    g.step(2);
    CHECK_FALSE(g.has(late));
    const double start = seconds();
    while (resets == 0 && seconds() - start < 5) g.app.iterate(true);  // the App tries again in a second
    CHECK(resets == 1);
    g.step(3);
    CHECK(g.has(late));
    CHECK_FALSE(g.has(gone));
    CHECK(g.presenter->status(late) == Status::Presented);
    CHECK(g.presenter->status(g.main) == Status::Presented);
  }
  SUBCASE("a window whose surface is lost while the device is made") {
    PresenterAccess::injectFormatsSurfaceLost(*g.presenter, 1, tool);
    lose();
    CHECK(resets == 1);
    g.step();
    CHECK(g.presenter->status(g.main) == Status::Presented);
    CHECK(g.presenter->status(tool) == Status::Presented);
  }
  SUBCASE("a window whose surface is lost while the device is made, after failed frames") {
    PresenterAccess::injectSubmitFailure(*g.presenter, 6);  // two for each frame
    // Not before: a failed frame makes the swapchains anew too.
    const auto loseSurface = [&] { PresenterAccess::injectFormatsSurfaceLost(*g.presenter, 1, tool); };
    g.presenter->setScene(g.main, {.record = [](const SceneFrame&) {}, .deviceLost = loseSurface});
    g.step(3);
    CHECK(resets == 1);
    CHECK(g.presenter->status(g.main) == Status::Skipped);  // no frame yet, not Failed as before
    CHECK(g.presenter->status(tool) == Status::SurfaceLost);
    g.untilShown(tool);
    CHECK(g.presenter->status(tool) == Status::Presented);
  }
  SUBCASE("a window whose surface is lost while the device is not made") {
    PresenterAccess::injectImagesFailure(*g.presenter, 1);
    PresenterAccess::injectFormatsSurfaceLost(*g.presenter, 1, tool);
    lose();
    CHECK(resets == 0);
    g.untilShown(tool);
    CHECK(resets == 1);
    CHECK(g.presenter->status(tool) == Status::Presented);
    CHECK(g.presenter->status(g.main) == Status::Presented);
  }
  SUBCASE("a window opened in Scene::deviceLost") {
    WindowId late{};
    const auto openOne = [&] { late = g.open("late").id(); };
    g.presenter->setScene(tool, {.record = [](const SceneFrame&) {}, .deviceLost = openOne});
    g.step();
    lose();
    g.step(3);
    REQUIRE(late != WindowId{});
    CHECK(g.presenter->status(late) == Status::Presented);
  }
  CHECK(wb::vulkan::deviceOf(g.app) == g.device);
  CHECK(wb::vulkan::rendererOf(g.app) == g.renderer);
  CHECK(wb::vulkan::presenterOf(g.app) == g.presenter);
}

TEST_CASE("a target with a render pass of the old device is retired") {
  OnVulkan g;
  // Any handle does: nothing is drawn with it.
  const auto fns = RendererAccess::state(*g.renderer).dfn;
  VkAttachmentDescription a{};
  a.format = VK_FORMAT_R8G8B8A8_UNORM;
  a.samples = VK_SAMPLE_COUNT_1_BIT;
  a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription sub{};
  sub.colorAttachmentCount = 1;
  sub.pColorAttachments = &ref;
  VkRenderPassCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  ci.attachmentCount = 1;
  ci.pAttachments = &a;
  ci.subpassCount = 1;
  ci.pSubpasses = &sub;
  VkRenderPass pass = VK_NULL_HANDLE;
  REQUIRE(fns.vkCreateRenderPass(g.device->device(), &ci, nullptr, &pass) == VK_SUCCESS);
  const auto target = g.renderer->addTarget({.format = VK_FORMAT_R8G8B8A8_UNORM, .renderPass = pass});
  REQUIRE(target.has_value());
  g.step();
  bool destroyed = false;
  g.presenter->setScene(g.main, {.record = [](const SceneFrame&) {},
                                 .deviceLost =
                                     [&] {
                                       fns.vkDestroyRenderPass(g.device->device(), pass, nullptr);
                                       destroyed = true;
                                     }});
  DeviceAccess::injectDeviceLost(*g.device);
  g.step(3);
  CHECK(destroyed);
  CHECK(g.presenter->status(g.main) == Status::Presented);
  CHECK(RendererAccess::state(*g.renderer).targets[static_cast<std::size_t>(*target)].retired);
}

TEST_CASE("the background and back") {
  OnVulkan g;
  const std::uint64_t presented = g.presenter->stats().framesPresented;
  wb::sdl3::test::sendAppEvent(SDL_EVENT_DID_ENTER_BACKGROUND);
  CHECK(g.app.suspended());
  CHECK(g.presenter->paused());
  g.step(3);
  CHECK_FALSE(g.inner().present());
  CHECK(g.presenter->stats().framesPresented == presented);
  wb::sdl3::test::sendAppEvent(SDL_EVENT_WILL_ENTER_FOREGROUND);
  CHECK_FALSE(g.presenter->paused());
  g.app.iterate(false);
  CHECK(g.presenter->stats().framesPresented == presented + 1);
}

TEST_CASE("Vulkan's messages go to SDL's log by default") {
  needWindows();
  const SdlLog log;
  App app(AppOptions{.size{64, 48}, .installText = false, .renderer = wb::vulkan::appRenderer({.validation = true})});
  app.iterate(false);
  if (!wb::vulkan::deviceOf(app)->validationActive()) {
    REQUIRE(log.lines.size() == 1);  // it was asked for
    CHECK(log.lines[0].priority == SDL_LOG_PRIORITY_WARN);
    return;
  }
  CHECK(log.lines.empty());
  // As the layer reports. (A real report of the layer's leaks a few bytes in it.)
  const VkInstance instance = wb::vulkan::deviceOf(app)->instance();
  const auto proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
  const auto submit =
      reinterpret_cast<PFN_vkSubmitDebugUtilsMessageEXT>(proc(instance, "vkSubmitDebugUtilsMessageEXT"));
  REQUIRE(submit != nullptr);
  VkDebugUtilsMessengerCallbackDataEXT data{};
  data.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT;
  data.pMessage = "50% wrong";
  submit(instance, VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT, VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
         &data);
  submit(instance, VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT, VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
         &data);
  REQUIRE(log.lines.size() == 2);
  CHECK(log.lines[0].category == SDL_LOG_CATEGORY_APPLICATION);
  CHECK(log.lines[0].priority == SDL_LOG_PRIORITY_ERROR);
  CHECK(log.lines[0].text == "50% wrong");
  CHECK(log.lines[1].priority == SDL_LOG_PRIORITY_WARN);
}

TEST_CASE("a steady frame allocates nothing") {
  needWindows();
  App app(AppOptions{.size{320, 200}, .installText = false, .renderer = wb::vulkan::appRenderer()});
  wb::detail::AppRenderer& r = *wb::detail::AppAccess::renderer(app);
  wb::Context& ctx = app.context();
  app.window().root().add<Fill>();
  ctx.createWindow({.title = "tool", .size{160, 120}, .detached = true}).root().add<Fill>();
  const auto frame = [&] {
    ctx.update(0.01);
    ctx.requestRedraw();
    ctx.render();
    return r.present();
  };
  for (int i = 0; i < 5; ++i) app.iterate(false);
  bool shown = true;
  for (int i = 0; i < 30; ++i) shown = frame() && shown;
  const std::size_t before = wb::test::allocations();
  for (int i = 0; i < 100; ++i) shown = frame() && shown;
  const std::size_t after = wb::test::allocations();
  CHECK(after == before);
  CHECK(shown);
}
