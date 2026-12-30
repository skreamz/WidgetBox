#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "vk_support.hpp"

namespace wb::vulkan::test {

// A host-visible buffer that a frame's swapchain image is copied to (PresenterAccess::onDrawn).
struct ImageCopy {
    VkFixture& vk;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize bytes;

    // For images of up to `largest`, of `texel` bytes each.
    explicit ImageCopy(VkFixture& fixture, VkExtent2D largest, VkDeviceSize texel = 4)
        : vk(fixture), bytes(VkDeviceSize{largest.width} * largest.height * texel) {
        const VkDevice d = vk.dev.device();
        VkBufferCreateInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size = bytes;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        REQUIRE(vk.fns.device.vkCreateBuffer(d, &bi, nullptr, &buffer) == VK_SUCCESS);
        VkMemoryRequirements needs{};
        vk.fns.device.vkGetBufferMemoryRequirements(d, buffer, &needs);
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = needs.size;
        ai.memoryTypeIndex = vk.memoryType(
            needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        REQUIRE(vk.fns.device.vkAllocateMemory(d, &ai, nullptr, &memory) == VK_SUCCESS);
        REQUIRE(vk.fns.device.vkBindBufferMemory(d, buffer, memory, 0) == VK_SUCCESS);
    }
    ~ImageCopy() {
        vk.fns.device.vkDestroyBuffer(vk.dev.device(), buffer, nullptr);
        vk.fns.device.vkFreeMemory(vk.dev.device(), memory, nullptr);
    }
    ImageCopy(const ImageCopy&) = delete;
    ImageCopy& operator=(const ImageCopy&) = delete;

    // Records the copy of a swapchain image of `extent`, ready to be presented before and after.
    void record(VkCommandBuffer cmd, VkImage image, VkExtent2D extent) const {
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        // The buffer: after an earlier frame's copy into it.
        VkBufferMemoryBarrier buffered{};
        buffered.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        buffered.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        buffered.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        buffered.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        buffered.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        buffered.buffer = buffer;
        buffered.size = VK_WHOLE_SIZE;
        vk.fns.device.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                           0, nullptr, 1, &buffered, 1, &barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        vk.fns.device.vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &copy);
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = 0;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        buffered.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vk.fns.device.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                           VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                                           nullptr, 1, &buffered, 1, &barrier);
    }
    // What the last copy holds, once its frame is done.
    std::vector<std::uint8_t> read() const {
        void* mapped = nullptr;
        REQUIRE(vk.fns.device.vkMapMemory(vk.dev.device(), memory, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS);
        std::vector<std::uint8_t> out(static_cast<std::size_t>(bytes));
        std::memcpy(out.data(), mapped, out.size());
        vk.fns.device.vkUnmapMemory(vk.dev.device(), memory);
        return out;
    }
};

}  // namespace wb::vulkan::test
