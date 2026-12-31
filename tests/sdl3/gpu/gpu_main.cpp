#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <string_view>
#include <system_error>

#include <SDL3/SDL.h>

#include "gpu_support.hpp"
#include "shaders.hpp"

// GPU pixel tests. Query runs (--list-test-cases, --count, ...) never touch SDL, so test
// discovery works without a GPU. When tests are about to run, the listener below initializes
// the offscreen video driver and creates the shared debug device. Without a device the process
// exits with 77 (ctest SKIP_RETURN_CODE) only when no SDL_GPU backend exists at all (or video
// cannot start), and 1 when WB_REQUIRE_GPU is set. If a backend exists but device creation fails,
// it retries once after 200 ms and then exits 1: a real error is never reported as a skip.
//
// Vulkan validation layers (enabled by SDL in debug mode when installed) log to a per-process
// file; every GpuFixture fails its test if new messages appeared, and main fails the run if
// destroying the device logs any (such as leaked objects).

namespace {

SDL_GPUDevice* g_device = nullptr;
std::filesystem::path g_validationLog;
bool g_ownsValidationLog = false;
std::uintmax_t g_validationStart = 0;  // the log's size when the tests start

constexpr const char* kValidationLogVar = "VK_KHRONOS_VALIDATION_LOG_FILENAME";

void setUpValidationLog() {
  if (const char* existing = SDL_getenv(kValidationLogVar); existing && *existing) {
    g_validationLog = existing;
    return;
  }
  std::error_code ec;
  const auto dir = std::filesystem::temp_directory_path(ec);
  if (ec) return;
  g_validationLog = dir / ("widgetbox_gpu_validation_" + std::to_string(std::random_device{}()) + ".log");
  g_ownsValidationLog = SDL_setenv_unsafe(kValidationLogVar, g_validationLog.string().c_str(), 1);
}

bool gpuRequired() {
  const char* require = SDL_getenv("WB_REQUIRE_GPU");
  return require && *require;
}

[[noreturn]] void exitWithoutDevice(int code, const char* what) {
  std::fprintf(stderr, "%s (%s): %s\n", what, code == 77 ? "skipping" : "failing", SDL_GetError());
  std::fflush(stderr);
  SDL_Quit();
  std::exit(code);
}

// Prints one line when no validation layer wrote the log, so a clean run without validation
// does not look validated.
void noteValidationState() {
  std::error_code ec;
  if (g_validationLog.empty() || !std::filesystem::exists(g_validationLog, ec))
    std::fprintf(stderr, "Note: no Vulkan validation layer is active (is VK_LAYER_KHRONOS_validation "
                         "installed?); GPU tests run without validation.\n");
}

struct GpuGate final : doctest::IReporter {
  explicit GpuGate(const doctest::ContextOptions&) {}

  // Called only when doctest is about to run tests, never for query runs.
  void test_run_start() override {
    const bool required = gpuRequired();
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    using wb::sdl3::test::noDeviceExitCode;
    if (!SDL_Init(SDL_INIT_VIDEO)) exitWithoutDevice(noDeviceExitCode(false, required), "No video driver");
    if (!SDL_GPUSupportsShaderFormats(wb::sdl3::detail::kShaderFormats, nullptr))
      exitWithoutDevice(noDeviceExitCode(false, required), "No SDL_GPU backend");
    SDL_SetLogPriority(SDL_LOG_CATEGORY_GPU, SDL_LOG_PRIORITY_WARN);
    setUpValidationLog();
    // A backend exists, so a failure here is a real error (for example VK_ERROR_DEVICE_LOST while
    // another process resets the GPU). Retry once, then fail rather than skip.
    for (int attempt = 0; attempt < 2 && !g_device; ++attempt) {
      if (attempt > 0) {
        std::fprintf(stderr, "SDL_CreateGPUDevice failed (%s), retrying in 200 ms\n", SDL_GetError());
        SDL_Delay(200);
      }
      g_device = SDL_CreateGPUDevice(wb::sdl3::detail::kShaderFormats, true, nullptr);
    }
    if (!g_device) exitWithoutDevice(noDeviceExitCode(true, required), "SDL_CreateGPUDevice failed");
    if (std::string_view(SDL_GetGPUDeviceDriver(g_device)) == "vulkan") noteValidationState();
    g_validationStart = wb::sdl3::test::validationLogSize();
  }

  void report_query(const doctest::QueryData&) override {}
  void test_run_end(const doctest::TestRunStats&) override {}
  void test_case_start(const doctest::TestCaseData&) override {}
  void test_case_reenter(const doctest::TestCaseData&) override {}
  void test_case_end(const doctest::CurrentTestCaseStats&) override {}
  void test_case_exception(const doctest::TestCaseException&) override {}
  void subcase_start(const doctest::SubcaseSignature&) override {}
  void subcase_end() override {}
  void log_assert(const doctest::AssertData&) override {}
  void log_message(const doctest::MessageData&) override {}
  void test_case_skipped(const doctest::TestCaseData&) override {}
};

// The end of every run: destroys the shared device (1 when that logs validation messages, else
// `result`), quits SDL and removes the log.
int teardown(int result) {
  if (g_device) {
    const auto before = wb::sdl3::test::validationLogSize();
    SDL_DestroyGPUDevice(g_device);
    const std::string late = wb::sdl3::test::validationLogSince(before);
    if (!late.empty()) {
      std::fprintf(stderr, "Vulkan validation while destroying the device:\n%s\n", late.c_str());
      result = 1;
    }
    SDL_Quit();
  }
  if (g_ownsValidationLog) {
    std::error_code ec;
    std::filesystem::remove(g_validationLog, ec);
  }
  return result;
}

}  // namespace

DOCTEST_REGISTER_LISTENER("widgetbox_gpu_gate", 0, GpuGate);

#if defined(__GNUC__)
// LeakSanitizer builds: third-party leaks these tests cannot fix. libdbus keeps allocations made
// during SDL video init, and Vulkan driver threads allocate per-thread state under pthread_once
// in modules that are unloaded (so nameless) before LeakSanitizer runs. WidgetBox never calls
// pthread_once; a future std::call_once in WidgetBox (built on pthread_once) would be exempt from
// this check too.
extern "C" __attribute__((used)) const char* __lsan_default_suppressions() {
  return "leak:libdbus-1.so\nleak:pthread_once\n";
}
#endif

namespace wb::sdl3::test {

int noDeviceExitCode(bool backendAvailable, bool required) { return !backendAvailable && !required ? 77 : 1; }

SDL_GPUDevice* gpuDevice() { return g_device; }

std::uintmax_t validationLogSize() {
  std::error_code ec;
  const auto size = g_validationLog.empty() ? 0 : std::filesystem::file_size(g_validationLog, ec);
  return ec ? 0 : size;
}

std::string validationLogSince(std::uintmax_t offset) {
  if (g_validationLog.empty()) return {};
  std::ifstream in(g_validationLog, std::ios::binary);
  if (!in) return {};
  in.seekg(static_cast<std::streamoff>(offset));
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void skipCase(const std::string& why) {
  if (const char* exits = SDL_getenv("WB_GPU_SKIP_EXITS"); !exits || !*exits) {
    MESSAGE(why);
    return;
  }
  const std::string validation = validationLogSince(g_validationStart);
  std::fprintf(stderr, "%s\n%s", why.c_str(), validation.c_str());
  std::fflush(stderr);
  std::exit(teardown(validation.empty() ? 77 : 1));
}

}  // namespace wb::sdl3::test

TEST_CASE("the no-device exit code skips only when no backend exists and no GPU is required") {
  using wb::sdl3::test::noDeviceExitCode;
  CHECK(noDeviceExitCode(false, false) == 77);
  CHECK(noDeviceExitCode(false, true) == 1);
  CHECK(noDeviceExitCode(true, false) == 1);  // a backend exists: device creation failed for real
  CHECK(noDeviceExitCode(true, true) == 1);
}

int main(int argc, char** argv) { return teardown(doctest::Context(argc, argv).run()); }
