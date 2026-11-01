#pragma once

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "dispatch.hpp"
#include "widgetbox/vulkan.hpp"

namespace wb::vulkan::test {

// Defined in vk_main.cpp. The loader comes from SDL (SDL_Vulkan_LoadLibrary) once per process,
// just before doctest runs the first test.
PFN_vkGetInstanceProcAddr getInstanceProcAddr();

// The process's validated Device (validation = true when VK_LAYER_KHRONOS_validation is
// installed), created before the first test and destroyed after the run. Its WARNING and ERROR
// messages are appended to a log that ValidationScope and VkFixture read.
Device& device();

// An unvalidated Device for allocation-counting cases (Decisions "Allocation tests"): the
// validation layer would allocate through the counter. Null (and the case fails) on error.
std::unique_ptr<Device> allocationDevice(std::vector<std::string> instanceExtensions = {});

// The validated device's WARNING and ERROR messages so far, and the text of those after `index`.
std::size_t validationMessageCount();
std::string validationMessagesSince(std::size_t index);

// Fails the case if the validated device logged a WARNING or ERROR while the scope was alive.
// resetBaseline() forgets what was logged so far (a case that provokes an error on purpose).
struct ValidationScope {
    std::size_t start = validationMessageCount();
    ValidationScope() = default;
    ValidationScope(const ValidationScope&) = delete;
    ValidationScope& operator=(const ValidationScope&) = delete;
    ~ValidationScope() {
        const std::string v = validationMessagesSince(start);
        CHECK_MESSAGE(v.empty(), "Vulkan validation:\n" << v);
    }
    void resetBaseline() { start = validationMessageCount(); }
};

// The instance and device function tables for `dev`, resolved through the process's loader.
struct Dispatch {
    detail::InstanceFns instance{};
    detail::DeviceFns device{};
};
bool loadDispatch(const Device& dev, Dispatch& out, std::string& error);

// Bytes per texel of the formats the tests read back (0 for any other).
std::uint32_t texelBytes(VkFormat format);

// A command pool on the device's queue family, images and views released with the fixture, and
// one-shot submission. Fails the case on any validation message logged while it is alive.
struct VkFixture {
    Device& dev;
    Dispatch fns{};
    VkCommandPool pool = VK_NULL_HANDLE;

    explicit VkFixture(Device& d = device());
    ~VkFixture();
    VkFixture(const VkFixture&) = delete;
    VkFixture& operator=(const VkFixture&) = delete;

    // A primary command buffer, begun for one submission.
    VkCommandBuffer begin();
    // Ends, submits and waits for `cmd`, then frees it.
    void submitAndWait(VkCommandBuffer cmd);
    // A 2D, 1-sample, optimal-tiling image in dedicated device-local memory, in UNDEFINED layout.
    // TRANSFER_SRC is always added to `usage`, so readback works.
    VkImage makeImage(VkFormat format, VkExtent2D extent, VkImageUsageFlags usage);
    VkImageView viewOf(VkImage image, VkFormat format);
    // The image's texels, tightly packed rows. The image goes back to `current` afterwards (or
    // stays TRANSFER_SRC_OPTIMAL when `current` is UNDEFINED).
    std::vector<std::uint8_t> readback(VkImage image, VkFormat format, VkExtent2D extent, VkImageLayout current);

    // A memory type index with `required` among `typeBits`, or UINT32_MAX.
    std::uint32_t memoryType(std::uint32_t typeBits, VkMemoryPropertyFlags required) const;

   private:
    std::size_t validationStart_ = validationMessageCount();
    std::vector<VkImage> images_;
    std::vector<VkDeviceMemory> memories_;
    std::vector<VkImageView> views_;
};

}  // namespace wb::vulkan::test
