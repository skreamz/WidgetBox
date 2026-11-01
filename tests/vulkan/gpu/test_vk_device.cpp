#include <cstdint>
#include <string>
#include <vector>

#include "vk_support.hpp"

using wb::vulkan::Device;
using wb::vulkan::DeviceCreateInfo;
using wb::vulkan::MessageSeverity;
namespace vt = wb::vulkan::test;

TEST_CASE("a Device comes up with Vulkan 1.1 or later and a graphics queue") {
    vt::ValidationScope scope;
    Device& dev = vt::device();
    CHECK(dev.instance() != VK_NULL_HANDLE);
    CHECK(dev.physicalDevice() != VK_NULL_HANDLE);
    CHECK(dev.device() != VK_NULL_HANDLE);
    CHECK(dev.apiVersion() >= VK_API_VERSION_1_1);
    CHECK(dev.queue() != VK_NULL_HANDLE);
    CHECK(!dev.deviceName().empty());
    CHECK(dev.surface() == VK_NULL_HANDLE);

    vt::Dispatch fns;
    std::string error;
    REQUIRE_MESSAGE(vt::loadDispatch(dev, fns, error), error);
    std::uint32_t count = 0;
    fns.instance.vkGetPhysicalDeviceQueueFamilyProperties(dev.physicalDevice(), &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    fns.instance.vkGetPhysicalDeviceQueueFamilyProperties(dev.physicalDevice(), &count, families.data());
    REQUIRE(dev.queueFamily() < count);
    CHECK((families[dev.queueFamily()].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0);

    const wb::vulkan::RendererCreateInfo info = dev.rendererInfo(3);
    CHECK(info.getInstanceProcAddr == vt::getInstanceProcAddr());
    CHECK(info.instance == dev.instance());
    CHECK(info.physicalDevice == dev.physicalDevice());
    CHECK(info.device == dev.device());
    CHECK(info.queueFamily == dev.queueFamily());
    CHECK(info.apiVersion == dev.apiVersion());
    CHECK(info.dynamicRendering == dev.dynamicRendering());
    CHECK(info.framesInFlight == 3);
    CHECK(info.targets.empty());
    CHECK(dev.waitIdle());
}

TEST_CASE("the debug messenger reports a deliberate validation error") {
    Device& dev = vt::device();
    if (!dev.validationActive()) {
        MESSAGE("no validation layer: nothing to report");
        return;
    }
    vt::ValidationScope scope;
    vt::Dispatch fns;
    std::string error;
    REQUIRE_MESSAGE(vt::loadDispatch(dev, fns, error), error);
    const std::uint64_t errorsBefore = dev.messageCount(MessageSeverity::Error);
    const std::uint64_t warningsBefore = dev.messageCount(MessageSeverity::Warning);

    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = 0;  // VUID-VkBufferCreateInfo-size-00912: size must be greater than 0
    bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buffer = VK_NULL_HANDLE;
    const VkResult result = fns.device.vkCreateBuffer(dev.device(), &bi, nullptr, &buffer);
    if (result == VK_SUCCESS && buffer != VK_NULL_HANDLE) fns.device.vkDestroyBuffer(dev.device(), buffer, nullptr);

    CHECK(dev.messageCount(MessageSeverity::Error) >= errorsBefore + 1);
    // Errors count as Warning-or-worse and as Info-or-worse.
    CHECK(dev.messageCount(MessageSeverity::Warning) >= warningsBefore + 1);
    CHECK(dev.messageCount(MessageSeverity::Info) >= dev.messageCount(MessageSeverity::Warning));
    CHECK(vt::validationMessagesSince(scope.start).find("size") != std::string::npos);
    scope.resetBaseline();
}

TEST_CASE("every device function the renderer uses resolves") {
    vt::ValidationScope scope;
    Device& dev = vt::device();
    wb::vulkan::detail::InstanceFns instance{};
    std::string error;
    REQUIRE_MESSAGE(wb::vulkan::detail::loadInstance(vt::getInstanceProcAddr(), dev.instance(), instance, error),
                    error);
    wb::vulkan::detail::DeviceFns fns{};
    CHECK_MESSAGE(wb::vulkan::detail::loadDevice(instance, dev.device(), fns, error), error);
    CHECK(fns.vkCmdDrawIndexed != nullptr);
    CHECK(fns.vkCreateGraphicsPipelines != nullptr);
    if (dev.dynamicRendering()) {
        CHECK(fns.vkCmdBeginRendering != nullptr);
        CHECK(fns.vkCmdEndRendering != nullptr);
    }
}

TEST_CASE("Device::create without a proc addr fails with a message") {
    vt::ValidationScope scope;
    std::string error;
    auto dev = Device::create(DeviceCreateInfo{}, &error);
    CHECK(dev == nullptr);
    CHECK(!error.empty());
    CHECK(Device::create(DeviceCreateInfo{}) == nullptr);  // no error out-parameter
}

TEST_CASE("a fixture image reads back what a clear wrote") {
    vt::VkFixture fx;
    const VkExtent2D extent{4, 3};
    VkImage image =
        fx.makeImage(VK_FORMAT_R8G8B8A8_UNORM, extent, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    REQUIRE(image != VK_NULL_HANDLE);
    CHECK(fx.viewOf(image, VK_FORMAT_R8G8B8A8_UNORM) != VK_NULL_HANDLE);

    VkCommandBuffer cmd = fx.begin();
    VkImageMemoryBarrier toDst{};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = image;
    toDst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fx.fns.device.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                       nullptr, 0, nullptr, 1, &toDst);
    VkClearColorValue colour{};
    colour.float32[0] = 1.0f;
    colour.float32[1] = 0.0f;
    colour.float32[2] = 1.0f;
    colour.float32[3] = 1.0f;
    const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fx.fns.device.vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colour, 1, &range);
    fx.submitAndWait(cmd);

    const auto pixels = fx.readback(image, VK_FORMAT_R8G8B8A8_UNORM, extent, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    REQUIRE(pixels.size() == 4u * 3u * 4u);
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        CHECK(pixels[i] == 255);
        CHECK(pixels[i + 1] == 0);
        CHECK(pixels[i + 2] == 255);
        CHECK(pixels[i + 3] == 255);
    }
}

TEST_CASE("an allocation device comes up without validation") {
    const vt::AllocationDevice alloc;
    const std::unique_ptr<Device>& dev = alloc.dev;
    REQUIRE(dev != nullptr);
    CHECK(!dev->validationActive());
    CHECK(dev->messageCount(MessageSeverity::Info) == 0);
    CHECK(dev->apiVersion() >= VK_API_VERSION_1_1);
}

TEST_CASE("a Device without VK_KHR_surface on its instance enables no swapchain and logs nothing") {
    // An offscreen host (no window): VK_KHR_swapchain needs VK_KHR_surface on the instance
    // (VUID-vkCreateDevice-ppEnabledExtensionNames-01387), so it is left out.
    vt::ValidationScope scope;
    vt::SoleDevice sole([](DeviceCreateInfo& info) { info.instanceExtensions.clear(); });
    REQUIRE(sole.dev != nullptr);
    Device& dev = *sole.dev;
    PFN_vkGetDeviceProcAddr getDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
        vt::getInstanceProcAddr()(dev.instance(), "vkGetDeviceProcAddr"));
    REQUIRE(getDeviceProcAddr != nullptr);
    CHECK(getDeviceProcAddr(dev.device(), "vkCreateSwapchainKHR") == nullptr);
    CHECK(dev.waitIdle());
}

TEST_CASE("preferredDeviceName picks that device and falls back to the usual pick when none has it") {
    // The shared device was picked without a preference (and re-created on the same device).
    const std::string usual(vt::device().deviceName());
    std::vector<std::string> others;  // other Vulkan 1.1 devices (usable or not)
    {
        const PFN_vkGetInstanceProcAddr gipa = vt::getInstanceProcAddr();
        const VkInstance instance = vt::device().instance();
        const auto enumerate =
            reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa(instance, "vkEnumeratePhysicalDevices"));
        const auto properties =
            reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(gipa(instance, "vkGetPhysicalDeviceProperties"));
        REQUIRE(enumerate != nullptr);
        REQUIRE(properties != nullptr);
        std::uint32_t count = 0;
        enumerate(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        enumerate(instance, &count, devices.data());
        for (VkPhysicalDevice pd : devices) {
            VkPhysicalDeviceProperties props{};
            properties(pd, &props);
            if (props.apiVersion >= VK_API_VERSION_1_1 && props.deviceName != usual)
                others.push_back(props.deviceName);
        }
    }
    std::string want, expect;
    SUBCASE("a name no device has") {
        want = "no such Vulkan device";
        expect = usual;
    }
    SUBCASE("another device's name") {
        // Only a device Device::create can use (a graphics queue, a ranked type) can be preferred:
        // take the first one that a preference for its name actually creates.
        for (const std::string& name : others) {
            vt::ValidationScope probeScope;
            vt::SoleDevice probe([&](DeviceCreateInfo& info) { info.preferredDeviceName = name; });
            if (probe.dev && probe.dev->deviceName() == name) {
                want = name;
                break;
            }
        }
        if (want.empty()) {
            MESSAGE("no other usable Vulkan device here: nothing else to prefer");
            return;
        }
        expect = want;
    }
    vt::ValidationScope scope;
    vt::SoleDevice sole([&](DeviceCreateInfo& info) { info.preferredDeviceName = want; });
    REQUIRE(sole.dev != nullptr);
    CHECK(sole.dev->deviceName() == expect);
}
