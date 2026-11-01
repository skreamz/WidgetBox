#include "dispatch.hpp"

namespace wb::vulkan::detail {

namespace {

void missing(std::string& error, const char* name) {
  error = "the required Vulkan function ";
  error += name;
  error += " is not available";
}

}  // namespace

bool loadInstance(PFN_vkGetInstanceProcAddr getInstanceProcAddr, VkInstance instance, InstanceFns& fns,
                  std::string& error) {
  fns = InstanceFns{};
  if (!getInstanceProcAddr) {
    error = "vkGetInstanceProcAddr is null: the host must pass the loader's entry point";
    return false;
  }
  fns.vkGetInstanceProcAddr = getInstanceProcAddr;

  // Global commands are queried with a null instance, whatever `instance` is.
#define WB_VK_LOAD_GLOBAL(name)                                                        \
  fns.name = reinterpret_cast<PFN_##name>(getInstanceProcAddr(VK_NULL_HANDLE, #name)); \
  if (!fns.name) {                                                                     \
    missing(error, #name);                                                             \
    return false;                                                                      \
  }
  WB_VK_GLOBAL_FNS(WB_VK_LOAD_GLOBAL)
#undef WB_VK_LOAD_GLOBAL
  fns.vkEnumerateInstanceVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
      getInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
  if (instance == VK_NULL_HANDLE) return true;

#define WB_VK_LOAD_INSTANCE(name)                                                \
  fns.name = reinterpret_cast<PFN_##name>(getInstanceProcAddr(instance, #name)); \
  if (!fns.name) {                                                               \
    missing(error, #name);                                                       \
    return false;                                                                \
  }
  WB_VK_INSTANCE_FNS(WB_VK_LOAD_INSTANCE)
#undef WB_VK_LOAD_INSTANCE

#define WB_VK_LOAD_OPTIONAL(name) fns.name = reinterpret_cast<PFN_##name>(getInstanceProcAddr(instance, #name));
  WB_VK_INSTANCE_OPTIONAL_FNS(WB_VK_LOAD_OPTIONAL)
#undef WB_VK_LOAD_OPTIONAL
  return true;
}

bool loadDevice(const InstanceFns& instance, VkDevice device, DeviceFns& fns, std::string& error) {
  fns = DeviceFns{};
  const PFN_vkGetDeviceProcAddr get = instance.vkGetDeviceProcAddr;
  if (!get) {
    missing(error, "vkGetDeviceProcAddr");
    return false;
  }
  if (device == VK_NULL_HANDLE) {
    error = "loadDevice: the VkDevice is null";
    return false;
  }

#define WB_VK_LOAD_DEVICE(name)                                \
  fns.name = reinterpret_cast<PFN_##name>(get(device, #name)); \
  if (!fns.name) {                                             \
    missing(error, #name);                                     \
    return false;                                              \
  }
  WB_VK_DEVICE_FNS(WB_VK_LOAD_DEVICE)
#undef WB_VK_LOAD_DEVICE

#define WB_VK_LOAD_OPTIONAL(name) fns.name = reinterpret_cast<PFN_##name>(get(device, #name));
  WB_VK_DEVICE_OPTIONAL_FNS(WB_VK_LOAD_OPTIONAL)
#undef WB_VK_LOAD_OPTIONAL

  // The KHR alias has the same signature as the core command.
#define WB_VK_LOAD_PROMOTED(name, khr)                                     \
  fns.name = reinterpret_cast<PFN_##name>(get(device, #name));             \
  if (!fns.name) fns.name = reinterpret_cast<PFN_##name>(get(device, #khr));
  WB_VK_DEVICE_PROMOTED_FNS(WB_VK_LOAD_PROMOTED)
#undef WB_VK_LOAD_PROMOTED
  return true;
}

}  // namespace wb::vulkan::detail
