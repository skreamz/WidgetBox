// Memory, buffers, descriptor sets and textures: images in their own device-local memory, kept in
// SHADER_READ_ONLY_OPTIMAL, uploaded through a slot's staging ring, and host image views bound as
// externals (decisions "The two-call frame", "Slots and frames in flight", "External images").

#include <algorithm>
#include <cstring>

#include "renderer_detail.hpp"

namespace wb::vulkan::detail {

namespace {

constexpr std::uint32_t kSetsPerPool = 256;

VkDeviceSize alignDown(VkDeviceSize v, VkDeviceSize a) { return v / a * a; }
VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; }

}  // namespace

VkImageMemoryBarrier imageBarrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess,
                                  VkAccessFlags dstAccess) {
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.srcAccessMask = srcAccess;
  b.dstAccessMask = dstAccess;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return b;
}

std::uint32_t RendererState::memoryType(std::uint32_t typeBits, VkMemoryPropertyFlags required,
                                        VkMemoryPropertyFlags preferred) const {
  std::uint32_t fallback = UINT32_MAX;
  for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
    if ((typeBits & (1u << i)) == 0) continue;
    const VkMemoryPropertyFlags flags = memory.memoryTypes[i].propertyFlags;
    if ((flags & required) != required) continue;
    if ((flags & preferred) == preferred) return i;
    if (fallback == UINT32_MAX) fallback = i;
  }
  return fallback;
}

bool RendererState::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, GpuBuffer& out) {
  out = {};
  if (size == 0) return false;
  const VkDevice d = device();
  VkBufferCreateInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bi.size = size;
  bi.usage = usage;
  bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (dfn.vkCreateBuffer(d, &bi, allocator(), &out.buffer) != VK_SUCCESS) {
    out.buffer = VK_NULL_HANDLE;
    return false;
  }
  out.size = size;
  VkMemoryRequirements req{};
  dfn.vkGetBufferMemoryRequirements(d, out.buffer, &req);
  // Host-visible and coherent when the device has it; host-visible with explicit flushes otherwise.
  const std::uint32_t type = memoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = type;
  void* mapped = nullptr;
  if (type == UINT32_MAX || dfn.vkAllocateMemory(d, &ai, allocator(), &out.memory) != VK_SUCCESS) {
    out.memory = VK_NULL_HANDLE;
    destroyBuffer(out);
    return false;
  }
  out.memorySize = req.size;
  out.coherent = (memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
  if (dfn.vkBindBufferMemory(d, out.buffer, out.memory, 0) != VK_SUCCESS ||
      dfn.vkMapMemory(d, out.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
    destroyBuffer(out);
    return false;
  }
  out.mapped = static_cast<std::byte*>(mapped);
  return true;
}

void RendererState::destroyBuffer(GpuBuffer& buffer) {
  const VkDevice d = device();
  if (buffer.buffer) dfn.vkDestroyBuffer(d, buffer.buffer, allocator());
  // Freeing mapped memory unmaps it.
  if (buffer.memory) dfn.vkFreeMemory(d, buffer.memory, allocator());
  buffer = {};
}

void RendererState::flush(const GpuBuffer& buffer, VkDeviceSize offset, VkDeviceSize bytes) {
  if (buffer.coherent || bytes == 0) return;
  VkMappedMemoryRange range{};
  range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
  range.memory = buffer.memory;
  range.offset = alignDown(offset, nonCoherentAtom);
  const VkDeviceSize end = alignUp(offset + bytes, nonCoherentAtom);
  range.size = end >= buffer.memorySize ? VK_WHOLE_SIZE : end - range.offset;
  dfn.vkFlushMappedMemoryRanges(device(), 1, &range);
}

DescriptorRef RendererState::allocateSet(VkDescriptorSetLayout layout) {
  VkDescriptorSetAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  ai.descriptorSetCount = 1;
  ai.pSetLayouts = &layout;
  DescriptorRef ref;
  // The newest pool first: older ones are full or nearly so.
  for (auto it = pools.rbegin(); it != pools.rend(); ++it) {
    ai.descriptorPool = *it;
    if (dfn.vkAllocateDescriptorSets(device(), &ai, &ref.set) == VK_SUCCESS) {
      ref.pool = *it;
      return ref;
    }
  }
  const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSetsPerPool},
                                     {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kSetsPerPool}};
  VkDescriptorPoolCreateInfo pi{};
  pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
  pi.maxSets = kSetsPerPool;
  pi.poolSizeCount = 2;
  pi.pPoolSizes = sizes;
  VkDescriptorPool pool = VK_NULL_HANDLE;
  if (dfn.vkCreateDescriptorPool(device(), &pi, allocator(), &pool) != VK_SUCCESS) return {};
  pools.push_back(pool);
  ++stats.descriptorPoolsCreated;
  ai.descriptorPool = pool;
  ref.set = VK_NULL_HANDLE;
  if (dfn.vkAllocateDescriptorSets(device(), &ai, &ref.set) != VK_SUCCESS) return {};
  ref.pool = pool;
  return ref;
}

void RendererState::freeSet(DescriptorRef& ref) {
  if (ref.set) dfn.vkFreeDescriptorSets(device(), ref.pool, 1, &ref.set);
  ref = {};
}

void RendererState::writeUniformSet(const DescriptorRef& ref, VkBuffer buffer, VkDeviceSize range) {
  const VkDescriptorBufferInfo bufferInfo{buffer, 0, range};
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = ref.set;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
  write.pBufferInfo = &bufferInfo;
  dfn.vkUpdateDescriptorSets(device(), 1, &write, 0, nullptr);
}

bool RendererState::createTexture(const TextureDesc& desc, GpuTexture& out, VkImageUsageFlags usage,
                                  VkFormat formatOverride) {
  out = {};
  out.desc = desc;
  const VkDevice d = device();
  const VkFormat format = formatOverride != VK_FORMAT_UNDEFINED ? formatOverride
                          : desc.format == PixelFormat::R8   ? VK_FORMAT_R8_UNORM
                                                              : VK_FORMAT_R8G8B8A8_UNORM;
  VkImageCreateInfo ii{};
  ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ii.imageType = VK_IMAGE_TYPE_2D;
  ii.format = format;
  ii.extent = {static_cast<std::uint32_t>(desc.width), static_cast<std::uint32_t>(desc.height), 1};
  ii.mipLevels = 1;
  ii.arrayLayers = 1;
  ii.samples = VK_SAMPLE_COUNT_1_BIT;
  ii.tiling = VK_IMAGE_TILING_OPTIMAL;
  ii.usage = usage;
  ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (dfn.vkCreateImage(d, &ii, allocator(), &out.image) != VK_SUCCESS) {
    out.image = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements req{};
  dfn.vkGetImageMemoryRequirements(d, out.image, &req);
  const std::uint32_t type = memoryType(req.memoryTypeBits, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VkMemoryDedicatedAllocateInfo dedicated{};
  dedicated.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
  dedicated.image = out.image;
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.pNext = &dedicated;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = type;
  if (type == UINT32_MAX || dfn.vkAllocateMemory(d, &ai, allocator(), &out.memory) != VK_SUCCESS) {
    out.memory = VK_NULL_HANDLE;
    destroyTexture(out);
    return false;
  }
  if (dfn.vkBindImageMemory(d, out.image, out.memory, 0) != VK_SUCCESS) {
    destroyTexture(out);
    return false;
  }
  VkImageViewCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vi.image = out.image;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (dfn.vkCreateImageView(d, &vi, allocator(), &out.view) != VK_SUCCESS) {
    out.view = VK_NULL_HANDLE;
    destroyTexture(out);
    return false;
  }
  out.set = allocateSet(textureLayout);
  if (!out.set.set) {
    destroyTexture(out);
    return false;
  }
  writeImageSet(out.set, out.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  return true;
}

void RendererState::writeImageSet(const DescriptorRef& ref, VkImageView view, VkImageLayout layout, VkSampler with) {
  const VkDescriptorImageInfo imageInfo{with ? with : sampler, view, layout};
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = ref.set;
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &imageInfo;
  dfn.vkUpdateDescriptorSets(device(), 1, &write, 0, nullptr);
}

void RendererState::destroyTexture(GpuTexture& texture) {
  const VkDevice d = device();
  freeSet(texture.set);
  freeSet(texture.nearestSet);
  for (VkImageView view : {texture.view, texture.opaqueView})
    if (view) dfn.vkDestroyImageView(d, view, allocator());
  if (texture.image) dfn.vkDestroyImage(d, texture.image, allocator());
  if (texture.memory) dfn.vkFreeMemory(d, texture.memory, allocator());
  texture = {};
}

bool RendererState::upload(Slot& slot, VkCommandBuffer cmd, const GpuTexture& texture, int x, int y, int w, int h,
                           std::span<const std::byte> pixels, bool fresh, std::span<const std::byte>* stagedCopy) {
  Reservation staged;
  if (!reserve(slot, slot.staging, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, pixels.size(), copyAlign, false, staged))
    return false;
  std::memcpy(staged.buffer.mapped + staged.offset, pixels.data(), pixels.size());
  flush(staged.buffer, staged.offset, pixels.size());
  if (stagedCopy) *stagedCopy = {staged.buffer.mapped + staged.offset, pixels.size()};

  const VkImageMemoryBarrier toDst =
      fresh ? imageBarrier(texture.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                           VK_ACCESS_TRANSFER_WRITE_BIT)
            : imageBarrier(texture.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
  // Earlier frames' fragment shaders (submitted before this command buffer) finish reading the
  // image before the copy writes it.
  dfn.vkCmdPipelineBarrier(cmd, fresh ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toDst);
  VkBufferImageCopy copy{};
  copy.bufferOffset = staged.offset;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageOffset = {x, y, 0};
  copy.imageExtent = {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), 1};
  dfn.vkCmdCopyBufferToImage(cmd, staged.buffer.buffer, texture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  const VkImageMemoryBarrier toRead =
      imageBarrier(texture.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
  dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                           0, nullptr, 1, &toRead);
  stats.uploadBytes += pixels.size();
  return true;
}

void RendererState::apply(Slot& slot, VkCommandBuffer cmd, const TextureOp& op) {
  const auto release = [&](std::unordered_map<TextureId, GpuTexture>::iterator it) {
    slot.releases.push_back(it->second);
    textures.erase(it);
  };
  // What unapplySlot replays: the op, with its pixels at their staged copy.
  const auto journal = [&](std::span<const std::byte> staged) {
    TextureOp entry = op;
    entry.pixels = staged;
    slot.journal.push_back(entry);
  };
  // A cached layer that sampled the id must render again: Create, Destroy and Bind forget its
  // generation, and the ops that leave something to sample under it bump it (planWindow keys
  // layers on them).
  if (op.kind != TextureOp::Update) textureGenerations.forget(op.id);
  switch (op.kind) {
    case TextureOp::Create: {
      if (const auto it = textures.find(op.id); it != textures.end()) release(it);
      unbindExternal(slot, op.id);
      journal({});  // the release and unbinding above, even when the creation below fails
      GpuTexture texture;
      if (!createTexture(op.desc, texture)) return;
      // Its nearest set, here with its linear one (never in draw).
      texture.nearestSet = allocateSet(textureLayout);
      if (!texture.nearestSet.set) {
        destroyTexture(texture);  // never recorded: nothing uses it yet
        return;
      }
      writeImageSet(texture.nearestSet, texture.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, nearestSampler);
      ++stats.imagesCreated;
      ++stats.imagesLive;
      std::span<const std::byte> staged;
      if (!upload(slot, cmd, texture, 0, 0, op.desc.width, op.desc.height, op.pixels, true, &staged)) {
        slot.releases.push_back(texture);  // never sampled; released with the slot
        return;
      }
      textures.emplace(op.id, texture);
      textureGenerations.bump(op.id);
      slot.journal.back().pixels = staged;
      return;
    }
    case TextureOp::Update: {
      const auto it = textures.find(op.id);
      if (it == textures.end()) return;
      textureGenerations.bump(op.id);
      std::span<const std::byte> staged;
      if (upload(slot, cmd, it->second, op.x, op.y, op.w, op.h, op.pixels, false, &staged)) journal(staged);
      return;
    }
    case TextureOp::Destroy: {
      // An unknown id (never created, or its creation failed) is ignored.
      if (const auto it = textures.find(op.id); it != textures.end()) release(it);
      unbindExternal(slot, op.id);
      journal({});
      return;
    }
    case TextureOp::Bind: {
      // Replaces a texture created under the id, or an earlier binding; a null view only unbinds.
      // Frames in flight may still sample what is replaced: it is released at the slot's reset.
      if (const auto it = textures.find(op.id); it != textures.end()) release(it);
      unbindExternal(slot, op.id);
      journal({});
      if (op.view == VK_NULL_HANDLE) return;
      // Both sets here (never in draw). Without descriptor memory the id is skipped like an
      // unbound one.
      External external{op.view, op.layout, allocateSet(textureLayout), {}};
      if (!external.set.set) return;
      external.nearestSet = allocateSet(textureLayout);
      if (!external.nearestSet.set) {
        freeSet(external.set);  // never written into a command buffer
        return;
      }
      writeImageSet(external.set, op.view, op.layout);
      writeImageSet(external.nearestSet, op.view, op.layout, nearestSampler);
      externals.emplace(op.id, external);
      textureGenerations.bump(op.id);
      textureGenerations.setExternal(op.id, true);  // a layer sampling it is never cached (R18)
      return;
    }
  }
}

void RendererState::unbindExternal(Slot& slot, TextureId id) {
  const auto it = externals.find(id);
  if (it == externals.end()) return;
  slot.setReleases.push_back(it->second.set);
  slot.setReleases.push_back(it->second.nearestSet);
  externals.erase(it);
}

VkDescriptorSet RendererState::textureSet(TextureId id, TextureFilter filter) const {
  const bool nearest = filter == TextureFilter::Nearest;
  if (const auto it = textures.find(id); it != textures.end())
    return nearest && it->second.nearestSet.set ? it->second.nearestSet.set : it->second.set.set;
  if (const auto it = externals.find(id); it != externals.end())
    return nearest ? it->second.nearestSet.set : it->second.set.set;
  return VK_NULL_HANDLE;
}

}  // namespace wb::vulkan::detail
