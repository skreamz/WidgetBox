// Render to image: a window drawn into a host image outside any pass (its effect composites from
// the passes the frame's prepare recorded), with dynamic rendering or
// the target's own LOAD_OP_LOAD render pass (cleared with vkCmdClearAttachments) and a framebuffer
// cached per (view, extent) (decisions "Render to image", "Targets and pipelines").

#include <vector>

#include "renderer_detail.hpp"

namespace wb::vulkan::detail {

namespace {

VkImageMemoryBarrier layoutBarrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess,
                                   VkAccessFlags dstAccess) {
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.srcAccessMask = srcAccess;
  b.dstAccessMask = dstAccess;
  b.oldLayout = from;
  b.newLayout = to;
  // The image's queue-family ownership is the host's.
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return b;
}

}  // namespace

VkFramebuffer RendererState::framebufferFor(VkRenderPass renderPass, VkImageView view, VkExtent2D extent,
                                            std::uint32_t slot) {
  for (CachedFramebuffer& fb : framebuffers) {
    if (fb.renderPass == renderPass && fb.view == view && fb.extent.width == extent.width &&
        fb.extent.height == extent.height) {
      fb.lastSlot = slot;
      return fb.framebuffer;
    }
  }
  VkFramebufferCreateInfo fi{};
  fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  fi.renderPass = renderPass;
  fi.attachmentCount = 1;
  fi.pAttachments = &view;
  fi.width = extent.width;
  fi.height = extent.height;
  fi.layers = 1;
  VkFramebuffer framebuffer = VK_NULL_HANDLE;
  if (dfn.vkCreateFramebuffer(device(), &fi, allocator(), &framebuffer) != VK_SUCCESS) return VK_NULL_HANDLE;
  framebuffers.push_back({renderPass, view, extent, framebuffer, slot});
  ++stats.framebuffersCreated;
  return framebuffer;
}

void RendererState::forgetView(VkImageView view) {
  // The slot that last recorded with a framebuffer releases it once that work has completed.
  std::erase_if(framebuffers, [&](const CachedFramebuffer& fb) {
    if (fb.view != view) return false;
    slots[fb.lastSlot].framebufferReleases.push_back(fb.framebuffer);
    return true;
  });
}

}  // namespace wb::vulkan::detail

namespace wb::vulkan {

bool Renderer::renderToImage(const Frame& frame, WindowId window, VkCommandBuffer cmd, const ImageTarget& target) {
  detail::RendererState& s = impl_->state;
  if (deviceLost()) return false;
  const detail::FrameData* data = impl_->frameOf(frame);
  if (!data || cmd == VK_NULL_HANDLE || target.slot >= s.slots.size()) return false;
  const auto targetIndex = static_cast<std::size_t>(target.target);
  if (targetIndex >= s.targets.size()) return false;
  const detail::Target& t = s.targets[targetIndex];
  if (!t.pipeline) return false;  // retired
  // A host render pass belongs inside the host's pass (draw); the host resolves multisampling.
  if (t.desc.renderPass != VK_NULL_HANDLE || t.desc.samples != VK_SAMPLE_COUNT_1_BIT) return false;
  const bool dynamic = t.ownRenderPass == VK_NULL_HANDLE;
  // Under dynamic rendering the pass begun here has exactly the one colour attachment, which the
  // pipeline must have been declared with.
  if (dynamic && (t.desc.colorAttachmentCount != 1 || t.desc.depthFormat != VK_FORMAT_UNDEFINED ||
                  t.desc.stencilFormat != VK_FORMAT_UNDEFINED || !s.dfn.vkCmdBeginRendering))
    return false;
  if (target.image == VK_NULL_HANDLE || target.view == VK_NULL_HANDLE) return false;
  if (target.extent.width == 0 || target.extent.height == 0) return false;
  if (target.newLayout == VK_IMAGE_LAYOUT_UNDEFINED || target.newLayout == VK_IMAGE_LAYOUT_PREINITIALIZED) return false;
  // The fallback white texture is uploaded by the first prepare; never preparing is unsupported.
  if (!s.fallbackUploaded) return false;
  // Everything that can fail happens before the first command is recorded.
  // The window's effects, recorded by this slot's prepare of the frame (outside any pass, before
  // this one); none, and plain content, when the frame was not prepared with this slot or a
  // later prepare ran.
  const detail::WindowEffects* fx = impl_->effectsForDraw(target.slot, data->number, window);
  detail::StagedWindow staged;
  if (!impl_->stageWindow(*data, window, t, target.extent, target.slot, staged, fx)) return false;
  const VkFramebuffer framebuffer =
      dynamic ? VK_NULL_HANDLE : s.framebufferFor(t.ownRenderPass, target.view, target.extent, target.slot);
  if (!dynamic && framebuffer == VK_NULL_HANDLE) return false;

  const detail::DeviceFns& f = s.dfn;
  const VkImageMemoryBarrier toAttachment = detail::layoutBarrier(
      target.image, target.oldLayout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT,
      VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  f.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &toAttachment);
  const VkRect2D area{{0, 0}, target.extent};
  VkClearValue clearValue{};
  clearValue.color = target.clearColor;
  if (dynamic) {
    VkRenderingAttachmentInfo color{};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color.imageView = target.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = target.clear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue = clearValue;
    VkRenderingInfo ri{};
    ri.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    ri.renderArea = area;
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &color;
    f.vkCmdBeginRendering(cmd, &ri);
  } else {
    // One LOAD_OP_LOAD pass serves both: a clear is recorded inside it.
    VkRenderPassBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    bi.renderPass = t.ownRenderPass;
    bi.framebuffer = framebuffer;
    bi.renderArea = area;
    f.vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    if (target.clear) {
      const VkClearAttachment attachment{VK_IMAGE_ASPECT_COLOR_BIT, 0, clearValue};
      const VkClearRect rect{area, 0, 1};
      f.vkCmdClearAttachments(cmd, 1, &attachment, 1, &rect);
    }
  }
  if (fx) impl_->recordEffectDraws(cmd, t, staged, *staged.list, *fx, target.slot);
  else impl_->recordDraws(cmd, t, staged);
  if (dynamic) f.vkCmdEndRendering(cmd);
  else f.vkCmdEndRenderPass(cmd);
  const VkImageMemoryBarrier toFinal = detail::layoutBarrier(
      target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, target.newLayout, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
      VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
  f.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &toFinal);
  return true;
}

void Renderer::forgetImageView(VkImageView view) {
  if (view != VK_NULL_HANDLE) impl_->state.forgetView(view);
}

}  // namespace wb::vulkan
