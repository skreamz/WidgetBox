#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <vulkan/vulkan_core.h>  // before SDL_vulkan.h, which otherwise declares its own handles

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include "vk_support.hpp"

// Vulkan GPU tests. Query runs (--list-test-cases, --count, ...) never touch SDL or Vulkan, so test
// discovery works without a GPU. When tests are about to run, the listener below loads the
// Vulkan loader through SDL (offscreen video driver), checks that a physical device exists and
// creates the shared validated Device. Without a loader or a physical device the process exits
// with 77 (ctest SKIP_RETURN_CODE), or 1 when WB_REQUIRE_GPU is set. When a device exists but
// Device::create fails, it exits 1: a real error is never reported as a skip.
//
// Validation is an assertion: the Device is created with validation = true, and its debug
// messenger's WARNING and ERROR messages go to a log. Every ValidationScope and VkFixture fails
// its case on new messages, and main fails the run if destroying the device logs any. Without the
// validation layer the run prints one line, and fails when WB_REQUIRE_VALIDATION is set.

namespace {

PFN_vkGetInstanceProcAddr g_getInstanceProcAddr = nullptr;
std::unique_ptr<wb::vulkan::Device> g_device;

std::vector<std::string> g_surfaceExtensions;  // see wb::vulkan::test::surfaceExtensions

std::mutex g_logMutex;
std::vector<std::string> g_log;

void logMessage(wb::vulkan::MessageSeverity severity, std::string_view text) {
  const std::lock_guard lock(g_logMutex);
  g_log.push_back(std::string(severity == wb::vulkan::MessageSeverity::Error ? "ERROR: " : "WARNING: ")
                      .append(text));
}

bool envSet(const char* name) {
  const char* value = SDL_getenv(name);
  return value && *value;
}

[[noreturn]] void exitWithoutDevice(const char* what, const std::string& detail) {
  const bool required = envSet("WB_REQUIRE_GPU");
  const int code = required ? 1 : 77;
  std::fprintf(stderr, "%s (%s): %s\n", what, required ? "failing, WB_REQUIRE_GPU is set" : "skipping",
               detail.c_str());
  std::fflush(stderr);
  SDL_Quit();
  std::exit(code);
}

// The shared device's create info: validated, logging to g_log, on `preferredDeviceName` when set.
wb::vulkan::DeviceCreateInfo validatedInfo(const std::string& preferredDeviceName) {
  wb::vulkan::DeviceCreateInfo info;
  info.getInstanceProcAddr = g_getInstanceProcAddr;
  info.instanceExtensions = g_surfaceExtensions;
  info.validation = true;
  info.onMessage = &logMessage;
  info.preferredDeviceName = preferredDeviceName;
  return info;
}

// Device::create(validatedInfo(name)). `raised` gets the validation messages logged while it was
// created ("" when none): a creation-time VUID is an error like any other, though no
// ValidationScope is open yet.
std::unique_ptr<wb::vulkan::Device> createValidated(const std::string& name, std::string& error,
                                                    std::string& raised) {
  std::size_t mark = 0;
  {
    const std::lock_guard lock(g_logMutex);
    mark = g_log.size();
  }
  auto dev = wb::vulkan::Device::create(validatedInfo(name), &error);
  const std::lock_guard lock(g_logMutex);
  raised.clear();
  for (std::size_t i = mark; i < g_log.size(); ++i) raised += g_log[i] + "\n";
  return dev;
}

[[noreturn]] void failRun(const std::string& what) {
  std::fprintf(stderr, "%s\n", what.c_str());
  std::fflush(stderr);
  g_device.reset();
  SDL_Quit();
  std::exit(1);
}

// Whether the loader reaches at least one physical device: a bare 1.1 instance, enumerated and
// destroyed. False (with `why`) when there is no driver at all (VK_ERROR_INCOMPATIBLE_DRIVER) or no
// device, which is a skip, not a failure.
bool hasPhysicalDevice(PFN_vkGetInstanceProcAddr gipa, std::string& why) {
  wb::vulkan::detail::InstanceFns fns{};
  if (!wb::vulkan::detail::loadInstance(gipa, VK_NULL_HANDLE, fns, why)) return false;
  std::uint32_t count = 0;
  fns.vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> extensions(count);
  fns.vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data());
  extensions.resize(count);
  const char* portability = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
  bool hasPortability = false;
  for (const auto& e : extensions) hasPortability = hasPortability || std::strcmp(e.extensionName, portability) == 0;

  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ci.pApplicationInfo = &app;
  if (hasPortability) {
    ci.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    ci.enabledExtensionCount = 1;
    ci.ppEnabledExtensionNames = &portability;
  }
  VkInstance instance = VK_NULL_HANDLE;
  if (const VkResult r = fns.vkCreateInstance(&ci, nullptr, &instance); r != VK_SUCCESS) {
    why = "vkCreateInstance failed (VkResult " + std::to_string(r) + ")";
    return false;
  }
  if (!wb::vulkan::detail::loadInstance(gipa, instance, fns, why)) {
    // Without vkDestroyInstance there is nothing to clean up with: a broken loader.
    return false;
  }
  count = 0;
  fns.vkEnumeratePhysicalDevices(instance, &count, nullptr);
  fns.vkDestroyInstance(instance, nullptr);
  if (count == 0) why = "the Vulkan loader reports no physical device";
  return count > 0;
}

// VK_KHR_surface and VK_EXT_headless_surface when the loader offers both.
std::vector<std::string> headlessSurfaceExtensions(PFN_vkGetInstanceProcAddr gipa) {
  wb::vulkan::detail::InstanceFns fns{};
  std::string why;
  if (!wb::vulkan::detail::loadInstance(gipa, VK_NULL_HANDLE, fns, why)) return {};
  std::uint32_t count = 0;
  fns.vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> extensions(count);
  fns.vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data());
  extensions.resize(count);
  auto has = [&](const char* name) {
    for (const auto& e : extensions)
      if (std::strcmp(e.extensionName, name) == 0) return true;
    return false;
  };
  if (!has(VK_KHR_SURFACE_EXTENSION_NAME) || !has(VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME)) return {};
  return {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME};
}

struct VkGate final : doctest::IReporter {
  explicit VkGate(const doctest::ContextOptions&) {}

  // Called only when doctest is about to run tests, never for query runs.
  void test_run_start() override {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) exitWithoutDevice("No video driver", SDL_GetError());
    if (!SDL_Vulkan_LoadLibrary(nullptr)) exitWithoutDevice("No Vulkan loader", SDL_GetError());
    g_getInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
    if (!g_getInstanceProcAddr) exitWithoutDevice("No Vulkan loader", SDL_GetError());
    std::string why;
    if (!hasPhysicalDevice(g_getInstanceProcAddr, why)) exitWithoutDevice("No Vulkan device", why);

    g_surfaceExtensions = headlessSurfaceExtensions(g_getInstanceProcAddr);
    std::string raised;
    g_device = createValidated("", why, raised);
    if (!g_device) failRun("A Vulkan device exists, but Device::create failed: " + why);
    if (!raised.empty()) failRun("Vulkan validation while creating the shared device:\n" + raised);
    if (!g_device->validationActive()) {
      std::fprintf(stderr, "Note: no Vulkan validation layer is active (is VK_LAYER_KHRONOS_validation "
                           "installed?); Vulkan GPU tests run without validation.\n");
      if (envSet("WB_REQUIRE_VALIDATION")) failRun("WB_REQUIRE_VALIDATION is set: failing the run.");
    }
    std::fprintf(stderr, "Vulkan device: %.*s, API %u.%u%s\n", static_cast<int>(g_device->deviceName().size()),
                 g_device->deviceName().data(), VK_API_VERSION_MAJOR(g_device->apiVersion()),
                 VK_API_VERSION_MINOR(g_device->apiVersion()),
                 g_device->dynamicRendering() ? ", dynamic rendering" : "");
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

}  // namespace

DOCTEST_REGISTER_LISTENER("widgetbox_vulkan_gpu_gate", 0, VkGate);

#if defined(__GNUC__)
// LeakSanitizer builds: third-party leaks these tests cannot fix (as tests/sdl3/gpu/gpu_main.cpp).
// libdbus keeps allocations made during SDL video init, and Vulkan driver threads allocate
// per-thread state under pthread_once in modules that are unloaded (so nameless) before
// LeakSanitizer runs. WidgetBox never calls pthread_once; a future std::call_once in WidgetBox
// (built on pthread_once) would be exempt from this check too.
extern "C" __attribute__((used)) const char* __lsan_default_suppressions() {
  return "leak:libdbus-1.so\nleak:pthread_once\n";
}
#endif

namespace wb::vulkan::test {

// Destroys `dev` after the GPU is idle; the validation messages its teardown logs, or "".
std::string destroyChecked(std::unique_ptr<Device>& dev);

}  // namespace wb::vulkan::test

namespace {

// The end of every run: destroys the shared device (1 when that logs validation messages, else
// `result`), unloads the loader and quits SDL.
int teardown(int result) {
  if (const std::string late = wb::vulkan::test::destroyChecked(g_device); !late.empty()) {
    std::fprintf(stderr, "Vulkan validation while destroying the device:\n%s\n", late.c_str());
    result = 1;
  }
  if (g_getInstanceProcAddr) SDL_Vulkan_UnloadLibrary();
  SDL_Quit();
  return result;
}

// Ends the process as skipped (ctest SKIP_RETURN_CODE 77) after main's teardown, or with 1 when
// the teardown logged validation messages.
[[noreturn]] void exitSkipped(const std::string& why) {
  std::fprintf(stderr, "%s\n", why.c_str());
  std::fflush(stderr);
  std::exit(teardown(77) == 77 ? 77 : 1);
}

}  // namespace

namespace wb::vulkan::test {

PFN_vkGetInstanceProcAddr getInstanceProcAddr() { return g_getInstanceProcAddr; }

Device& device() {
  REQUIRE(g_device != nullptr);
  return *g_device;
}

const std::vector<std::string>& surfaceExtensions() { return g_surfaceExtensions; }

HeadlessSurface::HeadlessSurface(Device& d) : dev(d) {
  if (g_surfaceExtensions.empty()) {
    skipped = "skipped: the Vulkan loader offers no VK_EXT_headless_surface";
    return;
  }
  detail::InstanceFns fns{};
  std::string error;
  REQUIRE_MESSAGE(detail::loadInstance(g_getInstanceProcAddr, dev.instance(), fns, error), error);
  const auto create = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(
      g_getInstanceProcAddr(dev.instance(), "vkCreateHeadlessSurfaceEXT"));
  REQUIRE(create != nullptr);
  REQUIRE(fns.vkGetPhysicalDeviceSurfaceSupportKHR != nullptr);
  VkHeadlessSurfaceCreateInfoEXT ci{};
  ci.sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT;
  REQUIRE(create(dev.instance(), &ci, nullptr, &surface) == VK_SUCCESS);
  VkBool32 presents = VK_FALSE;
  const VkResult r =
      fns.vkGetPhysicalDeviceSurfaceSupportKHR(dev.physicalDevice(), dev.queueFamily(), surface, &presents);
  if (r != VK_SUCCESS || !presents) {
    fns.vkDestroySurfaceKHR(dev.instance(), surface, nullptr);
    surface = VK_NULL_HANDLE;
    skipped = "skipped: \"" + std::string(dev.deviceName()) +
              "\" cannot present to a headless surface (the NVIDIA proprietary driver has no "
              "VK_EXT_headless_surface; VK_DRIVER_FILES=/usr/share/vulkan/icd.d/radeon_icd.json runs it on RADV)";
  }
}

HeadlessSurface::~HeadlessSurface() {
  if (!surface) return;
  detail::InstanceFns fns{};
  std::string error;
  if (detail::loadInstance(g_getInstanceProcAddr, dev.instance(), fns, error))
    fns.vkDestroySurfaceKHR(dev.instance(), surface, nullptr);
}

bool HeadlessSurface::run() const {
  if (skipped.empty()) return true;
  if (envSet("WB_REQUIRE_GPU")) FAIL(skipped << " (failing: WB_REQUIRE_GPU is set)");
  if (envSet("WB_VK_SKIP_EXITS")) exitSkipped(skipped);
  MESSAGE(skipped);
  return false;
}

VkSurfaceKHR createHeadlessSurface(VkInstance instance) {
  const auto create = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(
      g_getInstanceProcAddr(instance, "vkCreateHeadlessSurfaceEXT"));
  if (!create) return VK_NULL_HANDLE;
  VkHeadlessSurfaceCreateInfoEXT ci{};
  ci.sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  return create(instance, &ci, nullptr, &surface) == VK_SUCCESS ? surface : VK_NULL_HANDLE;
}

SoleDevice::SoleDevice(const std::function<void(DeviceCreateInfo&)>& tweak) {
  const std::string name(device().deviceName());
  const std::string late = destroyChecked(g_device);
  CHECK_MESSAGE(late.empty(), "Vulkan validation while destroying the shared device:\n" << late);
  DeviceCreateInfo info = validatedInfo(name);
  if (tweak) tweak(info);
  std::string error;
  dev = Device::create(info, &error);
  if (!dev) FAIL_CHECK("SoleDevice: " << error);
}

SoleDevice::~SoleDevice() {
  const std::string name = dev ? std::string(dev->deviceName()) : std::string();
  const std::string late = destroyChecked(dev);
  CHECK_MESSAGE(late.empty(), "Vulkan validation while destroying the sole device:\n" << late);
  std::string error, raised;
  g_device = createValidated(name, error, raised);
  CHECK_MESSAGE(g_device != nullptr, "re-creating the shared device: " << error);
  CHECK_MESSAGE(raised.empty(), "Vulkan validation while re-creating the shared device:\n" << raised);
}

AllocationDevice::AllocationDevice(std::vector<std::string> instanceExtensions) {
  const std::string name(device().deviceName());
  const std::string late = destroyChecked(g_device);
  CHECK_MESSAGE(late.empty(), "Vulkan validation while destroying the shared device:\n" << late);
  DeviceCreateInfo info;
  info.getInstanceProcAddr = g_getInstanceProcAddr;
  info.instanceExtensions = std::move(instanceExtensions);
  info.validation = false;
  info.preferredDeviceName = name;
  std::string error;
  dev = Device::create(info, &error);
  if (!dev) FAIL_CHECK("AllocationDevice: " << error);
}

AllocationDevice::~AllocationDevice() {
  // The shared device comes back on the physical device it was on.
  const std::string name = dev ? std::string(dev->deviceName()) : std::string();
  if (dev) dev->waitIdle();
  dev.reset();
  std::string error, raised;
  g_device = createValidated(name, error, raised);
  CHECK_MESSAGE(g_device != nullptr, "re-creating the shared device: " << error);
  CHECK_MESSAGE(raised.empty(), "Vulkan validation while re-creating the shared device:\n" << raised);
}

std::size_t validationMessageCount() {
  const std::lock_guard lock(g_logMutex);
  return g_log.size();
}

std::string validationMessagesSince(std::size_t index) {
  const std::lock_guard lock(g_logMutex);
  std::string out;
  for (std::size_t i = index; i < g_log.size(); ++i) out.append(g_log[i]).append("\n");
  return out;
}

bool loadDispatch(const Device& dev, Dispatch& out, std::string& error) {
  out.device = {};
  if (!detail::loadInstance(g_getInstanceProcAddr, dev.instance(), out.instance, error)) return false;
  const PFN_vkGetDeviceProcAddr get = out.instance.vkGetDeviceProcAddr;
  const VkDevice d = dev.device();
#define WB_VK_TEST_LOAD(name)                                    \
  out.device.name = reinterpret_cast<PFN_##name>(get(d, #name)); \
  if (!out.device.name) {                                        \
    error = "the Vulkan function " #name " is not available";    \
    return false;                                                \
  }
  WB_VK_TEST_DEVICE_FNS(WB_VK_TEST_LOAD)
#undef WB_VK_TEST_LOAD
  // The core name on a 1.3 device, else the VK_KHR_dynamic_rendering one.
  out.device.vkCmdBeginRendering = reinterpret_cast<PFN_vkCmdBeginRendering>(get(d, "vkCmdBeginRendering"));
  if (!out.device.vkCmdBeginRendering)
    out.device.vkCmdBeginRendering = reinterpret_cast<PFN_vkCmdBeginRendering>(get(d, "vkCmdBeginRenderingKHR"));
  out.device.vkCmdEndRendering = reinterpret_cast<PFN_vkCmdEndRendering>(get(d, "vkCmdEndRendering"));
  if (!out.device.vkCmdEndRendering)
    out.device.vkCmdEndRendering = reinterpret_cast<PFN_vkCmdEndRendering>(get(d, "vkCmdEndRenderingKHR"));
  return true;
}

std::uint32_t texelBytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32:
    case VK_FORMAT_A8B8G8R8_SRGB_PACK32:
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_D32_SFLOAT: return 4;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT: return 16;
    default: return 0;
  }
}

VkFixture::VkFixture(Device& d) : dev(d) {
  std::string error;
  REQUIRE_MESSAGE(loadDispatch(dev, fns, error), error);
  VkCommandPoolCreateInfo pi{};
  pi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pi.queueFamilyIndex = dev.queueFamily();
  REQUIRE(fns.device.vkCreateCommandPool(dev.device(), &pi, nullptr, &pool) == VK_SUCCESS);
}

VkFixture::~VkFixture() {
  const VkDevice d = dev.device();
  fns.device.vkDeviceWaitIdle(d);
  for (VkImageView v : views_) fns.device.vkDestroyImageView(d, v, nullptr);
  for (VkImage i : images_) fns.device.vkDestroyImage(d, i, nullptr);
  for (VkDeviceMemory m : memories_) fns.device.vkFreeMemory(d, m, nullptr);
  fns.device.vkDestroyCommandPool(d, pool, nullptr);
  const std::string v = validationMessagesSince(validationStart_);
  CHECK_MESSAGE(v.empty(), "Vulkan validation:\n" << v);
}

std::uint32_t VkFixture::memoryType(std::uint32_t typeBits, VkMemoryPropertyFlags required) const {
  VkPhysicalDeviceMemoryProperties props{};
  fns.instance.vkGetPhysicalDeviceMemoryProperties(dev.physicalDevice(), &props);
  for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i)
    if ((typeBits & (1u << i)) && (props.memoryTypes[i].propertyFlags & required) == required) return i;
  return UINT32_MAX;
}

VkCommandBuffer VkFixture::begin() {
  VkCommandBufferAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  ai.commandPool = pool;
  ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  ai.commandBufferCount = 1;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  REQUIRE(fns.device.vkAllocateCommandBuffers(dev.device(), &ai, &cmd) == VK_SUCCESS);
  VkCommandBufferBeginInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  REQUIRE(fns.device.vkBeginCommandBuffer(cmd, &bi) == VK_SUCCESS);
  return cmd;
}

void VkFixture::submitAndWait(VkCommandBuffer cmd) {
  const VkDevice d = dev.device();
  REQUIRE(fns.device.vkEndCommandBuffer(cmd) == VK_SUCCESS);
  VkFenceCreateInfo fi{};
  fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  VkFence fence = VK_NULL_HANDLE;
  REQUIRE(fns.device.vkCreateFence(d, &fi, nullptr, &fence) == VK_SUCCESS);
  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.commandBufferCount = 1;
  si.pCommandBuffers = &cmd;
  const VkResult submitted = fns.device.vkQueueSubmit(dev.queue(), 1, &si, fence);
  const VkResult waited =
      submitted == VK_SUCCESS ? fns.device.vkWaitForFences(d, 1, &fence, VK_TRUE, UINT64_MAX) : submitted;
  fns.device.vkDestroyFence(d, fence, nullptr);
  fns.device.vkFreeCommandBuffers(d, pool, 1, &cmd);
  REQUIRE(submitted == VK_SUCCESS);
  REQUIRE(waited == VK_SUCCESS);
}

VkImage VkFixture::makeImage(VkFormat format, VkExtent2D extent, VkImageUsageFlags usage,
                             VkSampleCountFlagBits samples) {
  const VkDevice d = dev.device();
  VkImageCreateInfo ii{};
  ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ii.imageType = VK_IMAGE_TYPE_2D;
  ii.format = format;
  ii.extent = {extent.width, extent.height, 1};
  ii.mipLevels = 1;
  ii.arrayLayers = 1;
  ii.samples = samples;
  ii.tiling = VK_IMAGE_TILING_OPTIMAL;
  ii.usage = usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkImage image = VK_NULL_HANDLE;
  REQUIRE(fns.device.vkCreateImage(d, &ii, nullptr, &image) == VK_SUCCESS);
  images_.push_back(image);

  VkMemoryRequirements req{};
  fns.device.vkGetImageMemoryRequirements(d, image, &req);
  std::uint32_t type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (type == UINT32_MAX) type = memoryType(req.memoryTypeBits, 0);
  REQUIRE(type != UINT32_MAX);
  VkMemoryDedicatedAllocateInfo dedicated{};
  dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
  dedicated.image = image;
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.pNext = &dedicated;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = type;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  REQUIRE(fns.device.vkAllocateMemory(d, &ai, nullptr, &memory) == VK_SUCCESS);
  memories_.push_back(memory);
  REQUIRE(fns.device.vkBindImageMemory(d, image, memory, 0) == VK_SUCCESS);
  return image;
}

VkImageView VkFixture::viewOf(VkImage image, VkFormat format, VkImageAspectFlags aspect) {
  VkImageViewCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vi.image = image;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = format;
  vi.subresourceRange = {aspect, 0, 1, 0, 1};
  VkImageView view = VK_NULL_HANDLE;
  REQUIRE(fns.device.vkCreateImageView(dev.device(), &vi, nullptr, &view) == VK_SUCCESS);
  views_.push_back(view);
  return view;
}

std::vector<std::uint8_t> VkFixture::readback(VkImage image, VkFormat format, VkExtent2D extent,
                                              VkImageLayout current, VkImageAspectFlags aspect) {
  const VkDevice d = dev.device();
  const std::uint32_t texel = texelBytes(format);
  REQUIRE_MESSAGE(texel != 0, "readback: unsupported format " << static_cast<int>(format));
  const VkDeviceSize size = VkDeviceSize{extent.width} * extent.height * texel;

  VkBufferCreateInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bi.size = size;
  bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkBuffer buffer = VK_NULL_HANDLE;
  REQUIRE(fns.device.vkCreateBuffer(d, &bi, nullptr, &buffer) == VK_SUCCESS);
  VkMemoryRequirements req{};
  fns.device.vkGetBufferMemoryRequirements(d, buffer, &req);
  // Every implementation has a host-visible, host-coherent type.
  const std::uint32_t type =
      memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = type;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  const bool allocated = type != UINT32_MAX && fns.device.vkAllocateMemory(d, &ai, nullptr, &memory) == VK_SUCCESS;
  if (!allocated) fns.device.vkDestroyBuffer(d, buffer, nullptr);
  REQUIRE(allocated);
  struct Release {
    VkFixture& fx;
    VkBuffer buffer;
    VkDeviceMemory memory;
    ~Release() {
      fx.fns.device.vkDestroyBuffer(fx.dev.device(), buffer, nullptr);
      fx.fns.device.vkFreeMemory(fx.dev.device(), memory, nullptr);
    }
  } release{*this, buffer, memory};
  REQUIRE(fns.device.vkBindBufferMemory(d, buffer, memory, 0) == VK_SUCCESS);

  VkCommandBuffer cmd = begin();
  VkImageMemoryBarrier toSrc{};
  toSrc.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  toSrc.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  toSrc.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  toSrc.oldLayout = current;
  toSrc.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  toSrc.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toSrc.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toSrc.image = image;
  toSrc.subresourceRange = {aspect, 0, 1, 0, 1};
  fns.device.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                  nullptr, 0, nullptr, 1, &toSrc);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {aspect, 0, 0, 1};
  copy.imageExtent = {extent.width, extent.height, 1};
  fns.device.vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);

  VkBufferMemoryBarrier toHost{};
  toHost.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
  toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  toHost.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toHost.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toHost.buffer = buffer;
  toHost.size = VK_WHOLE_SIZE;
  VkImageMemoryBarrier back = toSrc;
  back.srcAccessMask = 0;
  back.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
  back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  back.newLayout = current;
  const bool restore = current != VK_IMAGE_LAYOUT_UNDEFINED && current != VK_IMAGE_LAYOUT_PREINITIALIZED;
  fns.device.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 1,
                                  &toHost, restore ? 1u : 0u, &back);
  submitAndWait(cmd);

  void* mapped = nullptr;
  REQUIRE(fns.device.vkMapMemory(d, memory, 0, size, 0, &mapped) == VK_SUCCESS);
  std::vector<std::uint8_t> out(static_cast<std::size_t>(size));
  std::memcpy(out.data(), mapped, out.size());
  fns.device.vkUnmapMemory(d, memory);
  return out;
}

std::vector<float> VkFixture::readbackDepth(VkImage image, VkExtent2D extent, VkImageLayout current) {
  const std::vector<std::uint8_t> bytes =
      readback(image, VK_FORMAT_D32_SFLOAT, extent, current, VK_IMAGE_ASPECT_DEPTH_BIT);
  std::vector<float> out(bytes.size() / sizeof(float));
  std::memcpy(out.data(), bytes.data(), out.size() * sizeof(float));
  return out;
}

PixelDiff maxDiff(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, std::uint32_t width) {
  PixelDiff worst;
  REQUIRE(a.size() == b.size());
  for (std::size_t i = 0; i + 3 < a.size(); i += 4) {
    for (std::size_t c = 0; c < 4; ++c) {
      const int d = std::abs(int{a[i + c]} - int{b[i + c]});
      if (d <= worst.diff) continue;
      const std::size_t texel = i / 4;
      worst.diff = d;
      worst.x = static_cast<int>(texel % width);
      worst.y = static_cast<int>(texel / width);
      worst.a = {a[i], a[i + 1], a[i + 2], a[i + 3]};
      worst.b = {b[i], b[i + 1], b[i + 2], b[i + 3]};
    }
  }
  return worst;
}

std::string str(const Px& p) {
  return "{" + std::to_string(p[0]) + ", " + std::to_string(p[1]) + ", " + std::to_string(p[2]) + ", " +
         std::to_string(p[3]) + "}";
}

std::string str(const PixelDiff& d) {
  return "max diff " + std::to_string(d.diff) + " at (" + std::to_string(d.x) + ", " + std::to_string(d.y) +
         "): " + str(d.a) + " vs " + str(d.b);
}

std::string str(const Renderer::Stats& s) {
  std::string out;
  auto line = [&](const char* name, std::uint64_t v) { out.append(name).append(" ").append(std::to_string(v)).append("\n"); };
  line("pipelinesCreated", s.pipelinesCreated);
  line("imagesCreated", s.imagesCreated);
  line("imagesLive", s.imagesLive);
  line("buffersGrown", s.buffersGrown);
  line("descriptorPoolsCreated", s.descriptorPoolsCreated);
  line("renderPassesCreated", s.renderPassesCreated);
  line("framebuffersCreated", s.framebuffersCreated);
  line("uploadBytes", s.uploadBytes);
  line("framesPrepared", s.framesPrepared);
  line("drawCalls", s.drawCalls);
  line("framesAllocated", s.framesAllocated);
  line("queuedOpBytes", s.queuedOpBytes);
  return out;
}

std::size_t nonZeroTexels(const std::vector<std::uint8_t>& img) {
  std::size_t n = 0;
  for (std::size_t i = 0; i + 3 < img.size(); i += 4) n += (img[i] | img[i + 1] | img[i + 2] | img[i + 3]) != 0;
  return n;
}

std::string dumpFailure(std::string_view tag, const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b,
                        VkExtent2D extent, bool bgra, const std::string& info) {
  static const unsigned run = std::random_device{}();
  std::string base = std::string(WB_TEST_TMP_DIR) + "/vkparity_" + std::to_string(run) + "_";
  for (const char c : tag) base += (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ? c : '_';
  auto writePam = [&](const std::string& path, const std::vector<std::uint8_t>& img) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fprintf(f, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", extent.width,
                 extent.height);
    for (std::size_t i = 0; i + 3 < img.size(); i += 4) {
      const std::uint8_t px[4]{img[i + (bgra ? 2 : 0)], img[i + 1], img[i + (bgra ? 0 : 2)], img[i + 3]};
      std::fwrite(px, 1, 4, f);
    }
    return std::fclose(f) == 0;
  };
  const std::string pa = base + "_a.pam", pb = base + "_b.pam", pt = base + ".txt";
  bool ok = writePam(pa, a) && writePam(pb, b);
  if (std::FILE* f = std::fopen(pt.c_str(), "wb")) {
    std::fputs(info.c_str(), f);
    ok = std::fclose(f) == 0 && ok;
  } else {
    ok = false;
  }
  return ok ? "wrote " + pa + ", " + pb + " and " + pt : "could not write the failure dump under " WB_TEST_TMP_DIR;
}

namespace {

struct PhysicalInfo {
  std::string name;
  VkPhysicalDeviceType type = VK_PHYSICAL_DEVICE_TYPE_OTHER;
  bool nvidiaProprietary = false;
};

// Every physical device of `dev`'s instance, with its driver: driverID when the device reports
// VkPhysicalDeviceDriverProperties (1.2 or VK_KHR_driver_properties), otherwise vendorID 0x10DE.
std::vector<PhysicalInfo> physicalDevices(const Device& dev) {
  Dispatch fns;
  std::string error;
  REQUIRE_MESSAGE(loadDispatch(dev, fns, error), error);
  const auto props2 = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
      g_getInstanceProcAddr(dev.instance(), "vkGetPhysicalDeviceProperties2"));
  std::uint32_t count = 0;
  fns.instance.vkEnumeratePhysicalDevices(dev.instance(), &count, nullptr);
  std::vector<VkPhysicalDevice> handles(count);
  fns.instance.vkEnumeratePhysicalDevices(dev.instance(), &count, handles.data());
  handles.resize(count);
  std::vector<PhysicalInfo> out;
  for (const VkPhysicalDevice pd : handles) {
    VkPhysicalDeviceProperties props{};
    fns.instance.vkGetPhysicalDeviceProperties(pd, &props);
    bool driverProps = props.apiVersion >= VK_API_VERSION_1_2;
    if (!driverProps) {
      std::uint32_t n = 0;
      fns.instance.vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, nullptr);
      std::vector<VkExtensionProperties> exts(n);
      fns.instance.vkEnumerateDeviceExtensionProperties(pd, nullptr, &n, exts.data());
      for (std::uint32_t k = 0; k < n; ++k)
        driverProps = driverProps || std::strcmp(exts[k].extensionName, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME) == 0;
    }
    PhysicalInfo info{props.deviceName, props.deviceType, props.vendorID == 0x10DE};
    if (driverProps && props2) {
      VkPhysicalDeviceDriverProperties driver{};
      driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
      VkPhysicalDeviceProperties2 p2{};
      p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
      p2.pNext = &driver;
      props2(pd, &p2);
      info.nvidiaProprietary = driver.driverID == VK_DRIVER_ID_NVIDIA_PROPRIETARY;
    }
    out.push_back(std::move(info));
  }
  return out;
}

std::string sdlDeviceName(SDL_GPUDevice* sdl) {
#if defined(SDL_PROP_GPU_DEVICE_NAME_STRING)  // SDL 3.4
  const char* name = SDL_GetStringProperty(SDL_GetGPUDeviceProperties(sdl), SDL_PROP_GPU_DEVICE_NAME_STRING, "");
  return name ? name : "";
#else
  (void)sdl;
  return {};
#endif
}

SDL_GPUDevice* createSdlDevice(bool lowPower) {
  const SDL_PropertiesID props = SDL_CreateProperties();
  if (!props) return nullptr;
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
  SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan");
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);
  SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_PREFERLOWPOWER_BOOLEAN, lowPower);
  SDL_GPUDevice* sdl = SDL_CreateGPUDeviceWithProperties(props);
  SDL_DestroyProperties(props);
  return sdl;
}

}  // namespace

std::string destroyChecked(std::unique_ptr<Device>& dev) {
  if (!dev) return {};
  dev->waitIdle();
  const std::size_t before = validationMessageCount();
  dev.reset();
  return validationMessagesSince(before);
}

void ParitySession::SdlDeleter::operator()(SDL_GPUDevice* d) const { SDL_DestroyGPUDevice(d); }

ParitySession::ParitySession() {
  const std::vector<PhysicalInfo> devices = physicalDevices(device());
  const bool allowNvidia = envSet("WB_PARITY_ALLOW_NVIDIA");
  // Every device parity may use, device()'s own first (then no second wb::vulkan Device is needed).
  std::vector<const PhysicalInfo*> qualifying;
  for (const PhysicalInfo& d : devices) {
    if (d.nvidiaProprietary && !allowNvidia) continue;
    if (d.name == device().deviceName()) qualifying.insert(qualifying.begin(), &d);
    else qualifying.push_back(&d);
  }
  if (qualifying.empty()) {
    skipped = "skipped: NVIDIA multi-device driver issue (see docs/superpowers/notes/2026-10-21-layer1a-followups.md); "
              "every Vulkan device here uses the NVIDIA proprietary driver. WB_PARITY_ALLOW_NVIDIA=1 runs it.";
    return;
  }

  // SDL chooses by its own ranking, so it can only land where its low-power or its default ranking
  // puts it. Each ranking is probed at most once (its name is remembered); the first qualifying
  // device one of them reaches is used.
  std::optional<std::string> probed[2];  // SDL's device name per ranking ([1]: low power)
  std::string failures;
  bool unnamed = false;  // SDL older than 3.4: it cannot name its device
  auto place = [&](bool lowPower, const std::string& want) {
    const std::size_t k = lowPower ? 1 : 0;
    if (probed[k] && *probed[k] != want) return false;
    SdlDevice candidate(createSdlDevice(lowPower));
    if (!candidate) {
      probed[k] = std::string();
      failures += std::string(failures.empty() ? "" : "; ") + "SDL_CreateGPUDevice failed: " + SDL_GetError();
      return false;
    }
    std::string got = sdlDeviceName(candidate.get());
    if (got.empty()) {
      unnamed = true;
      if (devices.size() == 1) got = want;  // one device: SDL's is that one
    }
    probed[k] = got;
    if (got != want) return false;
    sdlOwned_ = std::move(candidate);
    return true;
  };
  for (const PhysicalInfo* q : qualifying) {
    const bool integrated = q->type == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    if (place(integrated, q->name) || place(!integrated, q->name)) {
      name = q->name;
      break;
    }
  }
  if (!sdlOwned_) {
    std::string wanted, chose;
    for (const PhysicalInfo* q : qualifying) wanted += std::string(wanted.empty() ? "" : ", ") + "\"" + q->name + "\"";
    for (const auto& n : probed)
      if (n && !n->empty()) chose += std::string(chose.empty() ? "" : ", ") + "\"" + *n + "\"";
    if (unnamed)
      FAIL("SDL does not report its GPU device's name (older than 3.4) and there are " << devices.size()
                                                                                       << " physical devices: the parity reference cannot be matched");
    FAIL("SDL_GPU could not be placed on any parity device (" << wanted << "); it chose "
                                                              << (chose.empty() ? "nothing" : chose)
                                                              << (failures.empty() ? "" : "; " + failures));
  }
  sdl = sdlOwned_.get();
  if (device().deviceName() == name) {
    dev = &device();
    return;
  }
  std::string error, raised;
  own_ = createValidated(name, error, raised);
  REQUIRE_MESSAGE(own_ != nullptr, "a Device on \"" << name << "\": " << error);
  CHECK_MESSAGE(raised.empty(), "Vulkan validation while creating the parity Device:\n" << raised);
  REQUIRE_MESSAGE(own_->deviceName() == name, "wb::vulkan found \"" << own_->deviceName() << "\", not \"" << name << "\"");
  dev = own_.get();
}

ParitySession::~ParitySession() {
  sdlOwned_.reset();
  sdl = nullptr;
  const std::string late = destroyChecked(own_);
  CHECK_MESSAGE(late.empty(), "Vulkan validation while destroying the parity device:\n" << late);
}

void skipCase(const std::string& why) {
  if (envSet("WB_VK_SKIP_EXITS")) exitSkipped(why);
  MESSAGE(why);
}

bool ParitySession::run() const {
  // Under ctest (one case per process, WB_VK_SKIP_EXITS set by the registration) a skip is a real
  // "Not Run": the process ends with 77 after main's teardown. A direct run of the whole binary
  // keeps going, with the message.
  if (!skipped.empty() && envSet("WB_VK_SKIP_EXITS")) exitSkipped(skipped);
  if (!skipped.empty()) MESSAGE(skipped);
  else MESSAGE("parity on \"" << name << "\"" << std::string(own_ ? " (a second wb::vulkan Device)" : ""));
  return skipped.empty();
}

SdlReference::SdlReference(SDL_GPUDevice* sdlDevice) : device(sdlDevice) {
  REQUIRE(device != nullptr);
  SDL_GetLogOutputFunction(&prevLog_, &prevLogData_);
  SDL_SetLogOutputFunction(&SdlReference::log, this);
  renderer = sdl3::Renderer::createBorrowing(device);
  REQUIRE(renderer != nullptr);
}

SdlReference::~SdlReference() {
  SDL_WaitForGPUIdle(device);
  renderer.reset();
  for (SDL_GPUTexture* t : targets_) SDL_ReleaseGPUTexture(device, t);
  SDL_SetLogOutputFunction(prevLog_, prevLogData_);
  CHECK_MESSAGE(warnings_.empty(), "SDL_GPU:\n" << warnings_);
}

void SdlReference::log(void* self, int category, SDL_LogPriority priority, const char* message) {
  auto* f = static_cast<SdlReference*>(self);
  if (category == SDL_LOG_CATEGORY_GPU && priority >= SDL_LOG_PRIORITY_WARN) f->warnings_.append(message).append("\n");
  if (f->prevLog_) f->prevLog_(f->prevLogData_, category, priority, message);
}

SDL_GPUTexture* SdlReference::makeTarget(SDL_GPUTextureFormat format, VkExtent2D extent,
                                         SDL_GPUTextureUsageFlags usage) {
  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = format;
  ti.usage = usage;
  ti.width = extent.width;
  ti.height = extent.height;
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  SDL_GPUTexture* t = SDL_CreateGPUTexture(device, &ti);
  REQUIRE_MESSAGE(t != nullptr, SDL_GetError());
  targets_.push_back(t);
  return t;
}

SDL_GPUCommandBuffer* SdlReference::acquire() {
  SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
  REQUIRE_MESSAGE(cmd != nullptr, SDL_GetError());
  return cmd;
}

void SdlReference::submitAndWait(SDL_GPUCommandBuffer* cmd) {
  SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
  REQUIRE_MESSAGE(fence != nullptr, SDL_GetError());
  const bool signalled = SDL_WaitForGPUFences(device, true, &fence, 1);
  SDL_ReleaseGPUFence(device, fence);
  REQUIRE_MESSAGE(signalled, SDL_GetError());
}

std::vector<std::uint8_t> SdlReference::download(SDL_GPUTexture* t, VkExtent2D extent, std::uint32_t texelBytes) {
  const Uint32 size = extent.width * extent.height * texelBytes;
  SDL_GPUTransferBufferCreateInfo bi{};
  bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
  bi.size = size;
  SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device, &bi);
  REQUIRE_MESSAGE(tb != nullptr, SDL_GetError());
  SDL_GPUCommandBuffer* cmd = acquire();
  SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
  SDL_GPUTextureRegion src{};
  src.texture = t;
  src.w = extent.width;
  src.h = extent.height;
  src.d = 1;
  SDL_GPUTextureTransferInfo dst{};
  dst.transfer_buffer = tb;
  SDL_DownloadFromGPUTexture(cp, &src, &dst);
  SDL_EndGPUCopyPass(cp);
  submitAndWait(cmd);
  std::vector<std::uint8_t> out(size);
  const void* mapped = SDL_MapGPUTransferBuffer(device, tb, false);
  if (mapped) std::memcpy(out.data(), mapped, size);
  if (mapped) SDL_UnmapGPUTransferBuffer(device, tb);
  SDL_ReleaseGPUTransferBuffer(device, tb);
  REQUIRE_MESSAGE(mapped != nullptr, SDL_GetError());
  return out;
}

std::vector<std::uint8_t> SdlReference::renderList(const DrawList& dl, SDL_GPUTextureFormat format,
                                                   VkExtent2D extent, SDL_FColor clear, float white) {
  SDL_GPUTexture* t = makeTarget(format, extent);
  SDL_GPUCommandBuffer* cmd = acquire();
  renderer->beginFrame(cmd);
  renderer->setTarget(WindowId{1}, {t, format, extent.width, extent.height, true, clear, nullptr, white});
  const FrameOutput fo{WindowId{1}, {static_cast<float>(extent.width), static_cast<float>(extent.height)}, 1, &dl};
  renderer->render({&fo, 1});
  submitAndWait(cmd);
  return download(t, extent, SDL_GPUTextureFormatTexelBlockSize(format));
}

RenderFixture::RenderFixture(Device& d, const std::function<void(RendererCreateInfo&)>& tweak) : VkFixture(d) {
  makeRenderer(tweak);
}

RenderFixture::~RenderFixture() {
  const VkDevice d = dev.device();
  fns.device.vkDeviceWaitIdle(d);
  renderer.reset();
  for (auto& [view, fb] : framebuffers_) fns.device.vkDestroyFramebuffer(d, fb, nullptr);
  for (auto& [format, rp] : renderPasses_) fns.device.vkDestroyRenderPass(d, rp, nullptr);
}

void RenderFixture::makeRenderer(const std::function<void(RendererCreateInfo&)>& tweak) {
  fns.device.vkDeviceWaitIdle(dev.device());
  renderer.reset();
  targets_.clear();
  RendererCreateInfo info = dev.rendererInfo(2);
  if (tweak) tweak(info);
  std::string error;
  renderer = Renderer::create(info, &error);
  REQUIRE_MESSAGE(renderer != nullptr, error);
}

bool RenderFixture::supports(Mode mode) const { return mode == Mode::RenderPass || dev.dynamicRendering(); }

VkRenderPass RenderFixture::renderPass(VkFormat format) {
  if (const auto it = renderPasses_.find(format); it != renderPasses_.end()) return it->second;
  VkAttachmentDescription attachment{};
  attachment.format = format;
  attachment.samples = VK_SAMPLE_COUNT_1_BIT;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &ref;
  VkSubpassDependency deps[2]{};
  deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
  deps[0].dstSubpass = 0;
  deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  deps[1].srcSubpass = 0;
  deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
  deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  deps[1].dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  deps[1].dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
  VkRenderPassCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  ci.attachmentCount = 1;
  ci.pAttachments = &attachment;
  ci.subpassCount = 1;
  ci.pSubpasses = &subpass;
  ci.dependencyCount = 2;
  ci.pDependencies = deps;
  VkRenderPass rp = VK_NULL_HANDLE;
  REQUIRE(fns.device.vkCreateRenderPass(dev.device(), &ci, nullptr, &rp) == VK_SUCCESS);
  renderPasses_.emplace(format, rp);
  return rp;
}

TargetId RenderFixture::target(VkFormat format, Mode mode, float white) {
  if (const auto it = targets_.find({format, mode, white}); it != targets_.end()) return it->second;
  TargetDesc desc;
  desc.format = format;
  desc.sdrWhiteScale = white;
  if (mode == Mode::RenderPass) desc.renderPass = renderPass(format);
  std::string error;
  const std::optional<TargetId> id = renderer->addTarget(desc, &error);
  REQUIRE_MESSAGE(id.has_value(), error);
  targets_.emplace(std::tuple{format, mode, white}, *id);
  return *id;
}

HostTarget RenderFixture::makeTarget(VkFormat format, VkExtent2D extent) {
  HostTarget t;
  t.image = makeImage(format, extent, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
  t.view = viewOf(t.image, format);
  t.format = format;
  t.extent = extent;
  return t;
}

void RenderFixture::beginPass(VkCommandBuffer cmd, const HostTarget& t, Mode mode, VkClearColorValue clear) {
  VkClearValue clearValue{};
  clearValue.color = clear;
  if (mode == Mode::RenderPass) {
    const VkRenderPass rp = renderPass(t.format);
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (const auto it = framebuffers_.find(t.view); it != framebuffers_.end()) {
      fb = it->second;
    } else {
      VkFramebufferCreateInfo fi{};
      fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
      fi.renderPass = rp;
      fi.attachmentCount = 1;
      fi.pAttachments = &t.view;
      fi.width = t.extent.width;
      fi.height = t.extent.height;
      fi.layers = 1;
      REQUIRE(fns.device.vkCreateFramebuffer(dev.device(), &fi, nullptr, &fb) == VK_SUCCESS);
      framebuffers_.emplace(t.view, fb);
    }
    VkRenderPassBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    bi.renderPass = rp;
    bi.framebuffer = fb;
    bi.renderArea = {{0, 0}, t.extent};
    bi.clearValueCount = 1;
    bi.pClearValues = &clearValue;
    fns.device.vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    return;
  }
  REQUIRE(fns.device.vkCmdBeginRendering != nullptr);
  VkImageMemoryBarrier toAttachment{};
  toAttachment.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  toAttachment.srcAccessMask = 0;
  toAttachment.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  toAttachment.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  toAttachment.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  toAttachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toAttachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toAttachment.image = t.image;
  toAttachment.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  fns.device.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1,
                                  &toAttachment);
  VkRenderingAttachmentInfo color{};
  color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  color.imageView = t.view;
  color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  color.clearValue = clearValue;
  VkRenderingInfo ri{};
  ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  ri.renderArea = {{0, 0}, t.extent};
  ri.layerCount = 1;
  ri.colorAttachmentCount = 1;
  ri.pColorAttachments = &color;
  fns.device.vkCmdBeginRendering(cmd, &ri);
}

void RenderFixture::endPass(VkCommandBuffer cmd, Mode mode) {
  if (mode == Mode::RenderPass) fns.device.vkCmdEndRenderPass(cmd);
  else fns.device.vkCmdEndRendering(cmd);
}

Submitted RenderFixture::submit(VkCommandBuffer cmd) {
  const VkDevice d = dev.device();
  REQUIRE(fns.device.vkEndCommandBuffer(cmd) == VK_SUCCESS);
  VkFenceCreateInfo fi{};
  fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  Submitted s{cmd, VK_NULL_HANDLE};
  REQUIRE(fns.device.vkCreateFence(d, &fi, nullptr, &s.fence) == VK_SUCCESS);
  VkSubmitInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  si.commandBufferCount = 1;
  si.pCommandBuffers = &cmd;
  REQUIRE(fns.device.vkQueueSubmit(dev.queue(), 1, &si, s.fence) == VK_SUCCESS);
  return s;
}

void RenderFixture::wait(Submitted& s) {
  const VkDevice d = dev.device();
  const VkResult waited = fns.device.vkWaitForFences(d, 1, &s.fence, VK_TRUE, UINT64_MAX);
  fns.device.vkDestroyFence(d, s.fence, nullptr);
  fns.device.vkFreeCommandBuffers(d, pool, 1, &s.cmd);
  s = {};
  REQUIRE(waited == VK_SUCCESS);
}

std::vector<std::uint8_t> RenderFixture::read(const HostTarget& t) {
  readWidth_ = t.extent.width;
  return readback(t.image, t.format, t.extent, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
}

std::vector<std::uint8_t> RenderFixture::renderList(const DrawList& dl, VkFormat format, Mode mode,
                                                    VkClearColorValue clear, VkExtent2D extent, float white) {
  const TargetId id = target(format, mode, white);
  const HostTarget t = makeTarget(format, extent);
  const FrameOutput fo = frame(dl, WindowId{1}, static_cast<int>(extent.width), static_cast<int>(extent.height));
  renderer->render({&fo, 1});
  Frame frame = renderer->takeFrame();
  VkCommandBuffer cmd = begin();
  CHECK(renderer->prepare(frame, cmd, 0));
  beginPass(cmd, t, mode, clear);
  CHECK(renderer->draw(frame, WindowId{1}, cmd, {id, extent, 0}));
  endPass(cmd, mode);
  submitAndWait(cmd);
  return read(t);
}

}  // namespace wb::vulkan::test

int main(int argc, char** argv) {
  const int result = doctest::Context(argc, argv).run();
  return teardown(result);
}
