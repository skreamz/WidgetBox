#define DOCTEST_CONFIG_IMPLEMENT
#include "app_vk_support.hpp"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>

#include <SDL3/SDL_vulkan.h>

// wb::App on Vulkan. Query runs (--list-test-cases, ...) never touch SDL or Vulkan. When tests are
// about to run, the listener below asks, without the library under test's App renderer, whether there
// is a loader and a device (none: the process exits with 77, ctest's SKIP_RETURN_CODE, or 1 when
// WB_REQUIRE_GPU is set) and whether a device presents to the offscreen driver's windows (needWindows).
//
// Validation is an assertion: every App made with validated() logs its messages here, and a case that
// leaves one, its App's end included, fails the run. WB_REQUIRE_VALIDATION fails a run without the layer.

namespace {

std::mutex g_mutex;
std::vector<std::string> g_messages;
bool g_failed = false;         // a case failed or left a message
std::string g_noWindows;       // why no device presents to a window, or empty

bool envSet(const char* name) {
  const char* value = SDL_getenv_unsafe(name);
  return value && *value;
}

// Prints the messages nobody took: a failure.
void reportMessages() {
  for (const std::string& m : wb::vulkan::test::takeMessages()) {
    std::fprintf(stderr, "Vulkan validation:\n%s\n", m.c_str());
    g_failed = true;
  }
}

[[noreturn]] void exitSkipped(const std::string& why) {
  // The process ends here for the cases before too: a failure among them is not skipped.
  reportMessages();
  if (g_failed) {
    std::fprintf(stderr, "failing (an earlier case failed), not skipping: %s\n", why.c_str());
    std::fflush(stderr);
    std::exit(1);
  }
  const bool required = envSet("WB_REQUIRE_GPU");
  std::fprintf(stderr, "%s: %s\n", required ? "failing (WB_REQUIRE_GPU is set)" : "skipping", why.c_str());
  std::fflush(stderr);
  std::exit(required ? 1 : 77);
}

struct Gate final : doctest::IReporter {
  explicit Gate(const doctest::ContextOptions&) {}

  // Called only when doctest is about to run tests, never for query runs.
  void test_run_start() override {
    if (!SDL_Init(SDL_INIT_VIDEO)) exitSkipped(std::string("no video driver: ") + SDL_GetError());
    if (!SDL_Vulkan_LoadLibrary(nullptr)) exitSkipped(std::string("no Vulkan loader: ") + SDL_GetError());
    wb::vulkan::DeviceCreateInfo info;
    info.getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    info.validation = true;
    std::string why;
    std::unique_ptr<wb::vulkan::Device> device = wb::vulkan::Device::create(info, &why);
    if (!device) exitSkipped("no Vulkan device: " + why);
    if (!device->validationActive()) {
      std::fprintf(stderr, "Note: no Vulkan validation layer is active; the cases run without validation.\n");
      if (envSet("WB_REQUIRE_VALIDATION")) std::exit(1);
    }
    device.reset();
    Uint32 count = 0;
    if (const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count))
      for (Uint32 i = 0; i < count; ++i) info.instanceExtensions.emplace_back(names[i]);
    SDL_Window* window = SDL_CreateWindow("gate", 64, 48, SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
    if (!window) {
      g_noWindows = std::string("the offscreen driver has no Vulkan window: ") + SDL_GetError();
    } else {
      info.createSurface = [window](VkInstance instance) {
        VkSurfaceKHR surface = VK_NULL_HANDLE;
        return SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface) ? surface : VK_NULL_HANDLE;
      };
      device = wb::vulkan::Device::create(info, &why);
      if (!device)
        g_noWindows = why + " (NVIDIA's driver has no VK_EXT_headless_surface; "
                            "VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json runs it on RADV)";
      else std::fprintf(stderr, "Vulkan device: %s\n", std::string(device->deviceName()).c_str());
      device.reset();
      SDL_DestroyWindow(window);
    }
    SDL_Vulkan_UnloadLibrary();
    SDL_Quit();
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  }

  void test_case_end(const doctest::CurrentTestCaseStats& st) override {
    if (!st.testCaseSuccess) g_failed = true;
    reportMessages();
  }

  void report_query(const doctest::QueryData&) override {}
  void test_run_end(const doctest::TestRunStats&) override {}
  void test_case_start(const doctest::TestCaseData&) override {}
  void test_case_reenter(const doctest::TestCaseData&) override {}
  void test_case_exception(const doctest::TestCaseException&) override {}
  void subcase_start(const doctest::SubcaseSignature&) override {}
  void subcase_end() override {}
  void log_assert(const doctest::AssertData& a) override {
    if (a.m_failed && (a.m_at & doctest::assertType::is_warn) == 0) g_failed = true;
  }
  void log_message(const doctest::MessageData&) override {}
  void test_case_skipped(const doctest::TestCaseData&) override {}
};

}  // namespace

DOCTEST_REGISTER_LISTENER("widgetbox_app_vulkan_gate", 0, Gate);

#if defined(__GNUC__)
// LeakSanitizer builds: leaks of third parties, as in tests/vulkan/gpu/vk_main.cpp.
extern "C" __attribute__((used)) const char* __lsan_default_suppressions() {
  return "leak:libdbus-1.so\nleak:pthread_once\n";
}
#endif

namespace wb::vulkan::test {

bool hasWindows() { return g_noWindows.empty(); }

void skip(const std::string& why) { exitSkipped(why); }

void needWindows() {
  if (!hasWindows()) exitSkipped(g_noWindows);
}

AppRendererOptions validated(AppRendererOptions r) {
  r.validation = true;
  r.onMessage = [](MessageSeverity severity, std::string_view text) {
    const std::lock_guard lock(g_mutex);
    g_messages.push_back((severity == MessageSeverity::Error ? "ERROR: " : "WARNING: ") + std::string(text));
  };
  return r;
}

AppOptions onVulkan(AppOptions o, AppRendererOptions r) {
  needWindows();
  o.headless = false;
  o.renderer = appRenderer(validated(std::move(r)));
  return o;
}

std::vector<std::string> takeMessages() {
  const std::lock_guard lock(g_mutex);
  return std::exchange(g_messages, {});
}

}  // namespace wb::vulkan::test

int main(int argc, char** argv) {
#if !defined(_WIN32)
  // Every App on Linux has an AT-SPI bridge: keep it off the developer's real session and
  // accessibility D-Bus, also when this binary runs outside ctest.
  ::unsetenv("DBUS_SESSION_BUS_ADDRESS");
  ::unsetenv("AT_SPI_BUS_ADDRESS");
#endif
  // As in tests/sdl3/test_main.cpp: SDL_Quit (each ~App) resets hints but not the environment.
  SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  const int result = doctest::Context(argc, argv).run();
  return g_failed ? 1 : result;
}
