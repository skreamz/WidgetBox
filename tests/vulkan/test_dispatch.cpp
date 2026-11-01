#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <string>

#include "dispatch.hpp"

namespace {

void VKAPI_PTR dummyFunction() {}

// A proc addr that resolves every name, except "vkCreateDevice" when gMissing says so.
const char* gMissing = nullptr;
PFN_vkVoidFunction VKAPI_PTR fakeGetInstanceProcAddr(VkInstance, const char* name) {
  if (gMissing && std::strcmp(name, gMissing) == 0) return nullptr;
  return &dummyFunction;
}

// Any non-null handle: the fake never dereferences it.
VkInstance fakeInstance() { return reinterpret_cast<VkInstance>(std::uintptr_t{0x1000}); }

}  // namespace

using wb::vulkan::detail::InstanceFns;
using wb::vulkan::detail::loadInstance;

TEST_CASE("loading instance functions from a null vkGetInstanceProcAddr fails with a message") {
  InstanceFns fns{};
  std::string error;
  CHECK(!loadInstance(nullptr, VK_NULL_HANDLE, fns, error));
  CHECK(error.find("vkGetInstanceProcAddr") != std::string::npos);
  error.clear();
  CHECK(!loadInstance(nullptr, fakeInstance(), fns, error));
  CHECK(error.find("vkGetInstanceProcAddr") != std::string::npos);
}

TEST_CASE("a missing required function is named") {
  gMissing = "vkCreateDevice";
  InstanceFns fns{};
  std::string error;
  CHECK(!loadInstance(&fakeGetInstanceProcAddr, fakeInstance(), fns, error));
  CHECK(error.find("vkCreateDevice") != std::string::npos);
  gMissing = nullptr;
}

TEST_CASE("a missing global function is named before any instance exists") {
  gMissing = "vkCreateInstance";
  InstanceFns fns{};
  std::string error;
  CHECK(!loadInstance(&fakeGetInstanceProcAddr, VK_NULL_HANDLE, fns, error));
  CHECK(error.find("vkCreateInstance") != std::string::npos);
  gMissing = nullptr;
}

TEST_CASE("every listed function loads from a proc addr that resolves them all") {
  InstanceFns fns{};
  std::string error;
  REQUIRE_MESSAGE(loadInstance(&fakeGetInstanceProcAddr, fakeInstance(), fns, error), error);
  CHECK(error.empty());
  CHECK(fns.vkCreateInstance != nullptr);
  CHECK(fns.vkCreateDevice != nullptr);
  CHECK(fns.vkGetDeviceProcAddr != nullptr);
  CHECK(fns.vkDestroyInstance != nullptr);
}
