#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dispatch.hpp"
#include "renderer_detail.hpp"
#include "widgetbox/vulkan.hpp"

namespace wb::vulkan {

namespace {

constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
// In vulkan_beta.h, which WidgetBox does not include.
constexpr const char* kPortabilitySubset = "VK_KHR_portability_subset";

// Where the debug messenger reports. Lives in Device::Impl, which outlives the messenger and the
// instance (vkDestroyInstance still reports through the messenger chained at creation).
struct MessageSink {
  std::function<void(MessageSeverity, std::string_view)> onMessage;
  std::atomic<std::uint64_t> warnings{0};
  std::atomic<std::uint64_t> errors{0};
};

VKAPI_ATTR VkBool32 VKAPI_CALL onDebugMessage(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                              VkDebugUtilsMessageTypeFlagsEXT,
                                              const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
  auto* sink = static_cast<MessageSink*>(user);
  MessageSeverity level;
  if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
    level = MessageSeverity::Error;
    sink->errors.fetch_add(1, std::memory_order_relaxed);
  } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
    level = MessageSeverity::Warning;
    sink->warnings.fetch_add(1, std::memory_order_relaxed);
  } else {
    return VK_FALSE;  // not subscribed
  }
  if (sink->onMessage) sink->onMessage(level, data && data->pMessage ? data->pMessage : "");
  return VK_FALSE;
}

VkDebugUtilsMessengerCreateInfoEXT messengerInfo(MessageSink* sink) {
  VkDebugUtilsMessengerCreateInfoEXT mi{};
  mi.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
  mi.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
  mi.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                   VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
  mi.pfnUserCallback = &onDebugMessage;
  mi.pUserData = sink;
  return mi;
}

bool hasExtension(const std::vector<VkExtensionProperties>& list, std::string_view name) {
  return std::any_of(list.begin(), list.end(),
                     [&](const VkExtensionProperties& e) { return name == e.extensionName; });
}

void addUnique(std::vector<const char*>& list, const char* name) {
  for (const char* n : list)
    if (std::strcmp(n, name) == 0) return;
  list.push_back(name);
}

std::string versionText(std::uint32_t v) {
  return std::to_string(VK_API_VERSION_MAJOR(v)) + "." + std::to_string(VK_API_VERSION_MINOR(v));
}

// major.minor, without the patch: the version WidgetBox asks for.
std::uint32_t majorMinor(std::uint32_t v) {
  return VK_MAKE_API_VERSION(0, VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), 0);
}

int typeRank(VkPhysicalDeviceType type) {
  switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 0;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 1;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2;
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return 3;
    default: return -1;  // not chosen
  }
}

// The Devices' current VkDevices and their live-child counters (detail::ChildToken).
struct DeviceRegistry {
  std::mutex mutex;
  std::vector<std::pair<VkDevice, std::shared_ptr<detail::DeviceChildren>>> devices;
};

DeviceRegistry& registry() {
  // Never destroyed: a Device in a static that outlives main still unregisters at exit.
  static DeviceRegistry& r = *new DeviceRegistry;
  return r;
}

void registerDevice(VkDevice device, std::shared_ptr<detail::DeviceChildren> children) {
  DeviceRegistry& r = registry();
  const std::scoped_lock lock(r.mutex);
  r.devices.emplace_back(device, std::move(children));
}

void unregisterDevice(VkDevice device) {
  DeviceRegistry& r = registry();
  const std::scoped_lock lock(r.mutex);
  std::erase_if(r.devices, [device](const auto& e) { return e.first == device; });
}

}  // namespace

namespace detail {

ChildToken ChildToken::of(VkDevice device) {
  DeviceRegistry& r = registry();
  const std::scoped_lock lock(r.mutex);
  ChildToken token;
  for (const auto& [d, children] : r.devices) {
    if (d != device) continue;
    children->count.fetch_add(1, std::memory_order_relaxed);
    token.children_ = children;
  }
  return token;
}

ChildToken::ChildToken(ChildToken&& other) noexcept : children_(std::move(other.children_)) {}

ChildToken& ChildToken::operator=(ChildToken&& other) noexcept {
  if (this != &other) {
    reset();
    children_ = std::move(other.children_);
  }
  return *this;
}

ChildToken::~ChildToken() { reset(); }

void ChildToken::reset() {
  if (children_) children_->count.fetch_sub(1, std::memory_order_relaxed);
  children_.reset();
}

}  // namespace detail

struct Device::Impl {
  detail::InstanceFns ifn{};
  detail::DeviceFns dfn{};
  MessageSink sink;
  VkInstance instance = VK_NULL_HANDLE;
  VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  std::uint32_t queueFamily = 0;
  std::uint32_t apiVersion = 0;
  bool dynamicRendering = false;
  bool validation = false;
  bool surfaceExtension = false;  // VK_KHR_surface is enabled on the instance (VK_KHR_swapchain needs it)
  std::string name;
  std::function<VkSurfaceKHR(VkInstance)> surfaceFactory;
  // Renderers and Presenters holding objects on `device` (detail::ChildToken).
  std::shared_ptr<detail::DeviceChildren> children = std::make_shared<detail::DeviceChildren>();
  std::atomic<bool> lost{false};
  bool lossAtNextWait = false;  // DeviceAccess

  Impl() = default;
  Impl(const Impl&) = delete;
  Impl& operator=(const Impl&) = delete;

  // Also undoes a partly finished create.
  ~Impl() {
    destroyDevice();
    if (surface && ifn.vkDestroySurfaceKHR) ifn.vkDestroySurfaceKHR(instance, surface, nullptr);
    if (messenger) ifn.vkDestroyDebugUtilsMessengerEXT(instance, messenger, nullptr);
    if (instance && ifn.vkDestroyInstance) ifn.vkDestroyInstance(instance, nullptr);
  }

  bool createInstance(const DeviceCreateInfo& info, std::string& error);
  bool start(const DeviceCreateInfo& info, std::string& error);  // what needs no surface: the instance
  bool createSurface(const DeviceCreateInfo& info, std::string& error);
  bool pickPhysicalDevice(const DeviceCreateInfo& info, std::string& error);
  bool createDevice(std::string& error);
  // Waits for the device to be idle (a lost one returns at once) and destroys it.
  void destroyDevice();
};

void Device::Impl::destroyDevice() {
  if (!device) return;
  unregisterDevice(device);
  dfn.vkDeviceWaitIdle(device);
  dfn.vkDestroyDevice(device, nullptr);
  device = VK_NULL_HANDLE;
  queue = VK_NULL_HANDLE;
  dfn = {};
}

bool Device::Impl::createInstance(const DeviceCreateInfo& info, std::string& error) {
  if (!detail::loadInstance(info.getInstanceProcAddr, VK_NULL_HANDLE, ifn, error)) return false;

  std::uint32_t loaderVersion = VK_API_VERSION_1_0;
  if (ifn.vkEnumerateInstanceVersion && ifn.vkEnumerateInstanceVersion(&loaderVersion) != VK_SUCCESS)
    loaderVersion = VK_API_VERSION_1_0;
  if (loaderVersion < VK_API_VERSION_1_1) {
    error = "the Vulkan loader supports Vulkan " + versionText(loaderVersion) + ", and WidgetBox needs 1.1";
    return false;
  }
  const std::uint32_t instanceVersion = std::min(majorMinor(loaderVersion), VK_API_VERSION_1_3);

  std::uint32_t count = 0;
  ifn.vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> available(count);
  ifn.vkEnumerateInstanceExtensionProperties(nullptr, &count, available.data());
  available.resize(count);

  std::vector<const char*> layers;
  std::vector<const char*> extensions;
  for (const std::string& e : info.instanceExtensions) {
    if (!hasExtension(available, e)) {
      error = "the Vulkan instance extension " + e + " is not available";
      return false;
    }
    addUnique(extensions, e.c_str());
  }

  if (info.validation) {
    count = 0;
    ifn.vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> installed(count);
    ifn.vkEnumerateInstanceLayerProperties(&count, installed.data());
    installed.resize(count);
    const bool hasLayer = std::any_of(installed.begin(), installed.end(), [](const VkLayerProperties& l) {
      return std::string_view(kValidationLayer) == l.layerName;
    });
    if (hasLayer) {
      count = 0;
      ifn.vkEnumerateInstanceExtensionProperties(kValidationLayer, &count, nullptr);
      std::vector<VkExtensionProperties> layerExtensions(count);
      ifn.vkEnumerateInstanceExtensionProperties(kValidationLayer, &count, layerExtensions.data());
      layerExtensions.resize(count);
      if (hasExtension(available, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) ||
          hasExtension(layerExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
        layers.push_back(kValidationLayer);
        addUnique(extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        validation = true;
      }
    }
  }

  VkInstanceCreateFlags flags = 0;
  if (hasExtension(available, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
    addUnique(extensions, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
    flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
  }
  const bool surfaceRequested = std::any_of(extensions.begin(), extensions.end(), [](const char* e) {
    return std::string_view(e) == VK_KHR_SURFACE_EXTENSION_NAME;
  });
  surfaceExtension = surfaceRequested;
  if (surfaceRequested && hasExtension(available, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME))
    addUnique(extensions, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);

  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.pApplicationName = "WidgetBox";
  app.pEngineName = "WidgetBox";
  app.apiVersion = instanceVersion;

  // Chained, so instance creation and destruction report to the sink too.
  const VkDebugUtilsMessengerCreateInfoEXT mi = messengerInfo(&sink);
  VkInstanceCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ci.pNext = validation ? &mi : nullptr;
  ci.flags = flags;
  ci.pApplicationInfo = &app;
  ci.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
  ci.ppEnabledLayerNames = layers.data();
  ci.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
  ci.ppEnabledExtensionNames = extensions.data();
  if (const VkResult r = ifn.vkCreateInstance(&ci, nullptr, &instance); r != VK_SUCCESS) {
    instance = VK_NULL_HANDLE;
    error = "vkCreateInstance failed (VkResult " + std::to_string(r) + ")";
    return false;
  }
  if (!detail::loadInstance(info.getInstanceProcAddr, instance, ifn, error)) return false;

  if (validation) {
    if (!ifn.vkCreateDebugUtilsMessengerEXT || !ifn.vkDestroyDebugUtilsMessengerEXT ||
        ifn.vkCreateDebugUtilsMessengerEXT(instance, &mi, nullptr, &messenger) != VK_SUCCESS) {
      messenger = VK_NULL_HANDLE;
      validation = false;
    }
  }

  apiVersion = instanceVersion;
  return true;
}

bool Device::Impl::createSurface(const DeviceCreateInfo& info, std::string& error) {
  if (!info.createSurface) return true;
  if (!ifn.vkGetPhysicalDeviceSurfaceSupportKHR || !ifn.vkDestroySurfaceKHR) {
    error = "DeviceCreateInfo::createSurface is set, but VK_KHR_surface is not in instanceExtensions";
    return false;
  }
  surface = info.createSurface(instance);
  if (surface == VK_NULL_HANDLE) {
    error = "DeviceCreateInfo::createSurface returned VK_NULL_HANDLE";
    return false;
  }
  return true;
}

bool Device::Impl::pickPhysicalDevice(const DeviceCreateInfo& info, std::string& error) {
  std::uint32_t count = 0;
  ifn.vkEnumeratePhysicalDevices(instance, &count, nullptr);
  std::vector<VkPhysicalDevice> devices(count);
  ifn.vkEnumeratePhysicalDevices(instance, &count, devices.data());
  devices.resize(count);

  // The best-ranked usable device, among those named `wanted` when it is not empty.
  std::uint32_t chosenVersion = 0;
  const auto pick = [&](const std::string& wanted) {
    int bestRank = 4;
    for (VkPhysicalDevice pd : devices) {
      VkPhysicalDeviceProperties props{};
      ifn.vkGetPhysicalDeviceProperties(pd, &props);
      const int rank = typeRank(props.deviceType);
      if (rank < 0 || rank >= bestRank || props.apiVersion < VK_API_VERSION_1_1) continue;
      if (!wanted.empty() && wanted != props.deviceName) continue;

      std::uint32_t familyCount = 0;
      ifn.vkGetPhysicalDeviceQueueFamilyProperties(pd, &familyCount, nullptr);
      std::vector<VkQueueFamilyProperties> families(familyCount);
      ifn.vkGetPhysicalDeviceQueueFamilyProperties(pd, &familyCount, families.data());
      for (std::uint32_t f = 0; f < familyCount; ++f) {
        if (!(families[f].queueFlags & VK_QUEUE_GRAPHICS_BIT) || families[f].queueCount == 0) continue;
        if (surface) {
          VkBool32 presents = VK_FALSE;
          if (ifn.vkGetPhysicalDeviceSurfaceSupportKHR(pd, f, surface, &presents) != VK_SUCCESS || !presents)
            continue;
        }
        bestRank = rank;
        physicalDevice = pd;
        queueFamily = f;
        chosenVersion = props.apiVersion;
        name = props.deviceName;
        break;
      }
    }
    return physicalDevice != VK_NULL_HANDLE;
  };
  // A preference: when no usable device has the name, the usual pick.
  if ((!info.preferredDeviceName.empty() && pick(info.preferredDeviceName)) || pick({})) {
    apiVersion = std::min(apiVersion, majorMinor(chosenVersion));
    return true;
  }

  error = "no Vulkan 1.1 physical device with a graphics queue";
  if (surface) error += " that presents to the surface";
  error += " (" + std::to_string(count) + " physical device(s) found)";
  return false;
}

bool Device::Impl::createDevice(std::string& error) {
  std::uint32_t count = 0;
  ifn.vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> available(count);
  ifn.vkEnumerateDeviceExtensionProperties(physicalDevice, nullptr, &count, available.data());
  available.resize(count);

  std::vector<const char*> extensions;
  // VK_KHR_swapchain requires VK_KHR_surface on the instance: an offscreen host has neither.
  if (surfaceExtension && hasExtension(available, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
    extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
  // A portability (MoltenVK) device must have it enabled.
  if (hasExtension(available, kPortabilitySubset)) extensions.push_back(kPortabilitySubset);

  // Dynamic rendering: core in 1.3; below, VK_KHR_dynamic_rendering, which on 1.1 also needs
  // VK_KHR_depth_stencil_resolve and VK_KHR_create_renderpass2 (core in 1.2).
  bool dynamicRenderingAvailable = apiVersion >= VK_API_VERSION_1_3;
  if (!dynamicRenderingAvailable && hasExtension(available, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME)) {
    if (apiVersion >= VK_API_VERSION_1_2) {
      dynamicRenderingAvailable = true;
      extensions.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    } else if (hasExtension(available, VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME) &&
               hasExtension(available, VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME)) {
      dynamicRenderingAvailable = true;
      extensions.push_back(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
      extensions.push_back(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME);
      extensions.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    }
  }
  VkPhysicalDeviceDynamicRenderingFeatures dynamicFeatures{};
  dynamicFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
  if (dynamicRenderingAvailable) {
    VkPhysicalDeviceFeatures2 features{};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext = &dynamicFeatures;
    ifn.vkGetPhysicalDeviceFeatures2(physicalDevice, &features);
    dynamicFeatures.pNext = nullptr;
  }
  const bool enableDynamicRendering = dynamicRenderingAvailable && dynamicFeatures.dynamicRendering == VK_TRUE;
  if (!enableDynamicRendering) {
    // The extension is not enabled without its feature.
    std::erase_if(extensions,
                  [](const char* e) { return std::string_view(e) == VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME; });
  }

  const float priority = 1.0f;
  VkDeviceQueueCreateInfo qi{};
  qi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  qi.queueFamilyIndex = queueFamily;
  qi.queueCount = 1;
  qi.pQueuePriorities = &priority;

  VkDeviceCreateInfo ci{};
  ci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  ci.pNext = enableDynamicRendering ? &dynamicFeatures : nullptr;
  ci.queueCreateInfoCount = 1;
  ci.pQueueCreateInfos = &qi;
  ci.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
  ci.ppEnabledExtensionNames = extensions.data();
  if (const VkResult r = ifn.vkCreateDevice(physicalDevice, &ci, nullptr, &device); r != VK_SUCCESS) {
    device = VK_NULL_HANDLE;
    error = "vkCreateDevice failed on " + name + " (VkResult " + std::to_string(r) + ")";
    return false;
  }
  if (!detail::loadDevice(ifn, device, dfn, error)) {
    // Destroy it here: ~Impl needs the loaded vkDestroyDevice.
    if (auto destroy = reinterpret_cast<PFN_vkDestroyDevice>(ifn.vkGetDeviceProcAddr(device, "vkDestroyDevice")))
      destroy(device, nullptr);
    device = VK_NULL_HANDLE;
    return false;
  }
  dfn.vkGetDeviceQueue(device, queueFamily, 0, &queue);
  dynamicRendering = enableDynamicRendering && dfn.vkCmdBeginRendering && dfn.vkCmdEndRendering;
  registerDevice(device, children);
  return true;
}

bool Device::Impl::start(const DeviceCreateInfo& info, std::string& error) {
  sink.onMessage = info.onMessage;
  surfaceFactory = info.createSurface;
  if (info.getInstanceProcAddr) return createInstance(info, error);
  error = "DeviceCreateInfo::getInstanceProcAddr is null: pass the loader's vkGetInstanceProcAddr";
  return false;
}

Device::Device(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Device::~Device() = default;

std::unique_ptr<Device> Device::create(const DeviceCreateInfo& info, std::string* error) {
  std::string why;
  auto device = std::unique_ptr<Device>(new Device(std::make_unique<Impl>()));
  if (device->impl_->start(info, why) && detail::DeviceAccess::finish(*device, info, why)) return device;
  if (error) *error = why;
  return nullptr;
}

VkInstance Device::instance() const { return impl_->instance; }
VkPhysicalDevice Device::physicalDevice() const { return impl_->physicalDevice; }
VkDevice Device::device() const { return impl_->device; }
std::uint32_t Device::queueFamily() const { return impl_->queueFamily; }
VkQueue Device::queue() const { return impl_->queue; }
std::uint32_t Device::apiVersion() const { return impl_->apiVersion; }
bool Device::dynamicRendering() const { return impl_->dynamicRendering; }
std::string_view Device::deviceName() const { return impl_->name; }
VkSurfaceKHR Device::surface() const { return impl_->surface; }
bool Device::validationActive() const { return impl_->validation; }

std::uint64_t Device::messageCount(MessageSeverity atLeast) const {
  const std::uint64_t errors = impl_->sink.errors.load(std::memory_order_relaxed);
  if (atLeast == MessageSeverity::Error) return errors;
  // Info is never reported, so Info-or-worse is Warning-or-worse.
  return errors + impl_->sink.warnings.load(std::memory_order_relaxed);
}

RendererCreateInfo Device::rendererInfo(std::uint32_t framesInFlight) const {
  RendererCreateInfo info;
  info.getInstanceProcAddr = impl_->ifn.vkGetInstanceProcAddr;
  info.instance = impl_->instance;
  info.physicalDevice = impl_->physicalDevice;
  info.device = impl_->device;
  info.queueFamily = impl_->queueFamily;
  info.apiVersion = impl_->apiVersion;
  info.dynamicRendering = impl_->dynamicRendering;
  info.framesInFlight = framesInFlight;
  return info;
}

bool Device::waitIdle() {
  if (!impl_->device) return false;
  VkResult r = impl_->dfn.vkDeviceWaitIdle(impl_->device);
  if (std::exchange(impl_->lossAtNextWait, false)) r = VK_ERROR_DEVICE_LOST;
  if (r == VK_ERROR_DEVICE_LOST) impl_->lost.store(true, std::memory_order_relaxed);
  return r == VK_SUCCESS && !lost();
}

VkSurfaceKHR Device::createSurface() {
  if (!impl_->surfaceFactory) return VK_NULL_HANDLE;
  const VkSurfaceKHR s = impl_->surfaceFactory(impl_->instance);
  if (!impl_->surface) impl_->surface = s;
  return s;
}

void Device::destroySurface(VkSurfaceKHR surface) {
  if (surface == VK_NULL_HANDLE || !impl_->ifn.vkDestroySurfaceKHR) return;
  impl_->ifn.vkDestroySurfaceKHR(impl_->instance, surface, nullptr);
  if (surface == impl_->surface) impl_->surface = VK_NULL_HANDLE;
}

bool Device::recreateDevice(std::string* error) {
  if (const std::uint32_t live = impl_->children->count.load(std::memory_order_relaxed); live > 0) {
    if (error)
      *error = "wb::vulkan: recreateDevice: " + std::to_string(live) +
               " Renderer or Presenter object(s) still hold objects on the device; call their releaseDevice() first";
    return false;
  }
  impl_->destroyDevice();
  impl_->lost.store(false, std::memory_order_relaxed);
  std::string why;
  if (!impl_->createDevice(why)) {
    if (error) *error = "wb::vulkan: recreateDevice: " + why;
    return false;
  }
  return true;
}

bool Device::lost() const { return impl_->lost.load(std::memory_order_relaxed); }

}  // namespace wb::vulkan

namespace wb::vulkan::detail {

std::unique_ptr<Device> DeviceAccess::begin(const DeviceCreateInfo& info, std::string& error) {
  auto device = std::unique_ptr<Device>(new Device(std::make_unique<Device::Impl>()));
  Device::Impl& d = *device->impl_;
  if (!d.start(info, error)) return nullptr;
  const std::uint32_t instanceVersion = d.apiVersion;
  if (!d.pickPhysicalDevice(info, error)) return nullptr;
  // finish picks again, for the surface.
  d.physicalDevice = VK_NULL_HANDLE;
  d.apiVersion = instanceVersion;
  return device;
}

bool DeviceAccess::finish(Device& device, const DeviceCreateInfo& info, std::string& error) {
  Device::Impl& d = *device.impl_;
  return d.createSurface(info, error) && d.pickPhysicalDevice(info, error) && d.createDevice(error);
}

void DeviceAccess::injectDeviceLost(Device& device) {
  Device::Impl& d = *device.impl_;
  if (d.device) d.dfn.vkDeviceWaitIdle(d.device);
  d.lost.store(true, std::memory_order_relaxed);
}

void DeviceAccess::injectLossAtNextWait(Device& device) { device.impl_->lossAtNextWait = true; }

}  // namespace wb::vulkan::detail
