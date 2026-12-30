// Effects (3c) on the Vulkan renderer: the offscreen image pool, the layer cache, planning a
// frame's effect passes and recording them in prepare (each its own render pass of
// RendererState::effectRenderPass, outside the host's pass, in the order wb::detail::planEffects
// gives), and the composites draw and renderToImage record (decisions "Renderer execution").
// Mirrors src/sdl3/effects.cpp so both renderers draw the same pixels.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "renderer_detail.hpp"

namespace wb::vulkan::detail {

namespace {

using wb::detail::EffectPass;
using wb::detail::FragMode;
using wb::detail::isBackdrop;
using wb::detail::kSlotBackdrop;
using wb::detail::kSlotLayer;
using wb::detail::kSlotSpreadA;
using wb::detail::kSlotSpreadB;
using wb::detail::OutputMode;
using wb::detail::PlannedDraw;

// WindowEffects::flags.
constexpr std::uint8_t kVolatile = 1;      // samples a host image: never cached
constexpr std::uint8_t kDegraded = 2;      // drawn as plain content (no image for it)
constexpr std::uint8_t kSpreadAFreed = 4;  // slot 1 went back to the pool after its blur

// Pool images and cache entries unused for this many prepares are released.
constexpr std::uint64_t kMaxIdleFrames = 120;

VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; }

bool indicesInRange(const DrawList& list) {
  const std::size_t n = list.vertices.size();
  return std::ranges::all_of(list.indices, [n](std::uint32_t i) { return i < n; });
}

// The slot holding a layer's spread result: the dilated outline in 1, a blurred spread in 2.
std::uint8_t spreadResultSlot(const DrawLayer& l) {
  return l.fx.spread == static_cast<std::uint8_t>(SpreadKind::Outline) ? kSlotSpreadA : kSlotSpreadB;
}

bool isComposite(const PlannedDraw& d) {
  return d.uniforms.mode == static_cast<std::int32_t>(FragMode::Layer) ||
         d.uniforms.mode == static_cast<std::int32_t>(FragMode::Backdrop);
}

// The pass a draw owned by `owner` (DrawCmd::layer) is drawn in: 0 for the window, otherwise
// layer index + 1; a degraded layer's content draws in its parent's pass (parents come later).
std::uint16_t passFor(const WindowEffects& fx, const DrawList& list, std::uint16_t owner) {
  const std::size_t n = std::min(list.layers.size(), fx.flags.size());
  if (owner == 0 || owner > n) return 0;
  std::size_t i = owner - 1u;
  for (std::size_t steps = 0; steps <= n; ++steps) {
    if (!(fx.flags[i] & kDegraded)) return static_cast<std::uint16_t>(i + 1);
    const std::size_t parent = list.layers[i].parent;
    if (parent <= i + 1 || parent > n) return 0;
    i = parent - 1;
  }
  return 0;
}

// The per-pass state of drawRange: the pipelines, the target rect in window pixels, the uniform
// records, and for a capture the backdrop entry it captures for.
struct DrawContext {
  VkPipeline ui = VK_NULL_HANDLE, layer = VK_NULL_HANDLE;
  const Target* target = nullptr;  // custom shaders' pipelines: the target's, or offscreen when null
  int x = 0, y = 0, w = 0, h = 0;
  VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;  // the attachment's
  const Reservation* uniforms = nullptr;
  VkDeviceSize stride = 0;
  std::uint32_t vertexRecord = 0;     // the record holding the pass's VertexUniforms
  std::uint32_t firstDrawRecord = 0;  // draws[k]'s record is firstDrawRecord + k
  std::uint16_t passId = 0;
  bool capture = false;
  std::size_t backdrop = 0;
};

}  // namespace

// --- The pool ---

int RendererState::acquireLayerImage(int w, int h) {
  int freeSlot = -1;
  for (std::size_t i = 0; i < layerPool.size(); ++i) {
    PoolImage& p = layerPool[i];
    if (!p.texture.image) {
      if (freeSlot < 0) freeSlot = static_cast<int>(i);
      continue;
    }
    if (p.inUse || p.w != w || p.h != h) continue;
    p.inUse = true;
    p.lastUsed = effectFrame;
    return static_cast<int>(i);
  }
  // A pool miss: growth, counted. Outside any pass (prepare).
  if (injectedImageFailures > 0) {
    --injectedImageFailures;
    return -1;
  }
  PoolImage p;
  p.w = w;
  p.h = h;
  if (!createTexture({w, h, PixelFormat::RGBA8}, p.texture,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                     kLayerFormat))
    return -1;  // the layer degrades to plain content
  VkFramebufferCreateInfo fi{};
  fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  fi.renderPass = effectRenderPass;
  fi.attachmentCount = 1;
  fi.pAttachments = &p.texture.view;
  fi.width = static_cast<std::uint32_t>(w);
  fi.height = static_cast<std::uint32_t>(h);
  fi.layers = 1;
  if (dfn.vkCreateFramebuffer(device(), &fi, allocator(), &p.framebuffer) != VK_SUCCESS) {
    p.framebuffer = VK_NULL_HANDLE;
    destroyPoolImage(p);
    return -1;
  }
  ++stats.layerTexturesCreated;
  ++stats.layerTexturesLive;
  p.inUse = true;
  p.lastUsed = effectFrame;
  if (freeSlot >= 0) {
    layerPool[static_cast<std::size_t>(freeSlot)] = p;
    return freeSlot;
  }
  layerPool.push_back(p);
  return static_cast<int>(layerPool.size() - 1);
}

void RendererState::releaseLayerImage(int index) {
  if (index < 0 || static_cast<std::size_t>(index) >= layerPool.size()) return;
  layerPool[static_cast<std::size_t>(index)].inUse = false;
}

void RendererState::destroyPoolImage(PoolImage& image) {
  if (image.framebuffer) dfn.vkDestroyFramebuffer(device(), image.framebuffer, allocator());
  destroyTexture(image.texture);
  image = {};
}

void RendererState::retireImage(PoolImage& image) {
  if (lastSlot < slots.size()) slots[lastSlot].poolReleases.push_back(image);
  else destroyPoolImage(image);
  image = {};
}

void RendererState::invalidateLayerCache() {
  for (auto& [key, entry] : layerCache) entry.state = {};
}

void RendererState::releaseEffects() {
  for (PoolImage& image : layerPool)
    if (image.texture.image) destroyPoolImage(image);
  layerPool.clear();
  layerCache.clear();
  stats.layerTexturesLive = 0;
}

std::size_t RendererState::trimEffects() {
  for (auto& [key, entry] : layerCache) {
    releaseLayerImage(entry.layerTex);
    releaseLayerImage(entry.spreadTex);
  }
  layerCache.clear();
  // No prepared window may point at an erased entry (each planning run claims its entries again).
  for (Slot& slot : slots)
    for (WindowEffects& fx : slot.effects.windows) std::ranges::fill(fx.entries, nullptr);
  std::size_t bytes = 0;
  for (PoolImage& image : layerPool) {
    if (!image.texture.image || image.inUse) continue;
    bytes += static_cast<std::size_t>(image.w) * static_cast<std::size_t>(image.h) * kLayerTexelBytes;
    retireImage(image);  // a frame in flight may still sample it
    --stats.layerTexturesLive;
  }
  // The prepared frames' effects name released images: no later draw composites from them.
  if (bytes > 0) ++effectFrame;
  return bytes;
}

VkDescriptorSet RendererState::layerSet(Slot& slot, VkImageView layer, VkImageView spread, VkImageView backdrop) {
  constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  return compositeSet(slot, {layer, spread, backdrop}, {kRead, kRead, kRead});
}

VkDescriptorSet RendererState::compositeSet(Slot& slot, const std::array<VkImageView, 3>& views,
                                            const std::array<VkImageLayout, 3>& layouts) {
  SlotEffects& e = slot.effects;
  if (e.layerSetsUsed == e.layerSets.size()) {
    const DescriptorRef ref = allocateSet(layerTextureLayout);
    if (!ref.set) return VK_NULL_HANDLE;
    e.layerSets.push_back(ref);
  }
  const VkDescriptorSet set = e.layerSets[e.layerSetsUsed++].set;
  writeLayerSet(set, views, layouts);
  return set;
}

void RendererState::writeLayerSet(VkDescriptorSet set, const std::array<VkImageView, 3>& views,
                                  const std::array<VkImageLayout, 3>& layouts) const {
  const VkDescriptorImageInfo images[3]{{sampler, views[0], layouts[0]},
                                        {sampler, views[1], layouts[1]},
                                        {sampler, views[2], layouts[2]}};
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = set;
  write.dstBinding = 0;
  write.descriptorCount = 3;  // bindings 0, 1 and 2
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = images;
  dfn.vkUpdateDescriptorSets(device(), 1, &write, 0, nullptr);
}

wb::detail::LayerUniforms opaqueUniforms(VkExtent2D extent, wb::detail::OutputMode output, float whiteScale) {
  const float w = static_cast<float>(extent.width), h = static_cast<float>(extent.height);
  wb::detail::LayerUniforms u{};
  u.rect[2] = u.frame[2] = w;
  u.rect[3] = u.frame[3] = h;
  u.mode = static_cast<std::int32_t>(wb::detail::LayerMode::Layer);  // texel for texel
  u.output = static_cast<std::int32_t>(output);
  u.colorKind = -1;
  u.params2[0] = whiteScale;
  u.params3[0] = 1.f;
  // Under the layer goes a drop shadow of opaque black: (rgb, a) + (1 - a) (0, 0, 0, 1) = (rgb, 1),
  // before the output conversion, which divides by alpha. Its shape is the white texture, one texel
  // that covers everything. The offset, less than the half texel from a pixel's centre to its
  // edge, has it sampled with the clamping sampler: without one it is fetched, by pixel.
  u.spreadKind = static_cast<std::int32_t>(SpreadKind::DropShadow);
  u.spreadColor[3] = 1.f;
  u.params2[2] = u.params2[3] = 0.25f;
  return u;
}

std::pair<VkImageView, VkImageLayout> RendererState::sampledView(TextureId id) const {
  if (id != TextureId::Invalid) {
    if (const auto it = textures.find(id); it != textures.end())
      return {it->second.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    if (const auto it = externals.find(id); it != externals.end()) return {it->second.view, it->second.layout};
  }
  return {fallbackWhite.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
}

bool RendererState::reserveEffectSets(Slot& slot, std::size_t layerSets, std::size_t sceneSets) {
  SlotEffects& e = slot.effects;
  while (e.layerSets.size() < e.layerSetsUsed + layerSets) {
    const DescriptorRef ref = allocateSet(layerTextureLayout);
    if (!ref.set) return false;
    e.layerSets.push_back(ref);
  }
  while (e.sceneSets.size() < e.sceneSetsUsed + sceneSets) {
    const DescriptorRef ref = allocateSet(textureLayout);
    if (!ref.set) return false;
    e.sceneSets.push_back(ref);
  }
  return true;
}

VkDescriptorSet RendererState::sceneSet(Slot& slot, VkImageView view) {
  SlotEffects& e = slot.effects;
  if (e.sceneSetsUsed == e.sceneSets.size()) {
    const DescriptorRef ref = allocateSet(textureLayout);
    if (!ref.set) return VK_NULL_HANDLE;
    e.sceneSets.push_back(ref);
  }
  const DescriptorRef& ref = e.sceneSets[e.sceneSetsUsed++];
  writeImageSet(ref, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  return ref.set;
}

namespace {

// --- Planning ---

int& slotRef(WindowEffects& fx, const DrawList& list, std::size_t layer, std::uint8_t slot) {
  if (LayerCacheEntry* e = fx.entries[layer]) {
    if (slot == kSlotLayer) return e->layerTex;
    if (list.layers[layer].fx.spread != 0xff && slot == spreadResultSlot(list.layers[layer])) return e->spreadTex;
  }
  return fx.slots[layer][slot];
}

bool ensureSlot(RendererState& s, WindowEffects& fx, const DrawList& list, std::size_t layer, std::uint8_t slot,
                int w, int h) {
  int& ref = slotRef(fx, list, layer, slot);
  if (ref >= 0) {
    PoolImage& p = s.layerPool[static_cast<std::size_t>(ref)];
    if (p.texture.image && p.w == w && p.h == h) {
      p.inUse = true;
      p.lastUsed = s.effectFrame;
      return true;
    }
    s.releaseLayerImage(ref);
    ref = -1;
    // A cache entry's image changes: what it held is gone.
    if (LayerCacheEntry* e = fx.entries[layer]) {
      if (&ref == &e->layerTex) e->state = {};
      if (&ref == &e->spreadTex) e->state.spreadKind = 0xff;
    }
  }
  ref = s.acquireLayerImage(w, h);
  return ref >= 0;
}

void degrade(WindowEffects& fx, std::size_t i) {
  fx.flags[i] |= kDegraded;
  if (LayerCacheEntry* e = fx.entries[i]) e->state = {};
}

// Plans `list`'s effects for `fx` (its width and height set) and acquires every image its passes
// need (creating pool images on a miss); degrades layers whose image cannot be had.
void planWindow(RendererState& s, WindowEffects& fx, const DrawList& list,
                const std::function<std::optional<PixelFormat>(TextureId)>& formatOf) {
  const std::size_t n = list.layers.size();
  ++s.effectStamp;
  fx.cached.assign(n, {});
  fx.entries.assign(n, nullptr);
  fx.slots.assign(n, {-1, -1, -1, -1});
  fx.images.assign(n, {-1, -1, -1});
  fx.flags.assign(n, 0);
  fx.compositeCmd.assign(n, UINT32_MAX);
  fx.failed = false;
  wb::detail::planDraws(list, fx.width, fx.height, OutputMode::Encoded, 1.f, formatOf, fx.draws, true);

  for (std::size_t ci = 0; ci < list.commands.size(); ++ci) {
    const DrawCmd& c = list.commands[ci];
    if ((c.effect == Effect::Layer || c.effect == Effect::Backdrop) && c.ref >= 1 && c.ref <= n &&
        fx.compositeCmd[c.ref - 1u] == UINT32_MAX)
      fx.compositeCmd[c.ref - 1u] = static_cast<std::uint32_t>(ci);
  }
  // Each layer's key over the textures it samples (nested ones included). A layer that samples a
  // host image is never cached: the host may change it at any time. Nor is any layer enclosing it
  // (the key says so for both).
  wb::detail::layerTextureKeys(list, s.textureGenerations, fx.textureKeys);
  for (std::size_t i = 0; i < n; ++i)
    if (fx.textureKeys[i] == wb::detail::kUncacheableTextures) fx.flags[i] |= kVolatile;
  // Claim each cacheable layer's entry (a new key allocates one: growth). A key seen twice in one
  // list caches only its first layer.
  for (std::size_t i = 0; i < n; ++i) {
    const DrawLayer& l = list.layers[i];
    if (isBackdrop(l) || l.key == 0 || (fx.flags[i] & kVolatile)) continue;
    LayerCacheEntry& e = s.layerCache.try_emplace(LayerCacheKey{fx.window, l.key}).first->second;
    if (e.claim == s.effectStamp) continue;
    e.claim = s.effectStamp;
    e.lastUsed = s.effectFrame;
    fx.entries[i] = &e;
    fx.cached[i] = e.state;
    // A spread result is valid only while its image is.
    if (e.spreadTex < 0) fx.cached[i].spreadKind = 0xff;
    if (e.layerTex < 0) fx.cached[i] = {};
  }
  wb::detail::planEffects(list, fx.width, fx.height, fx.cached, fx.textureKeys, fx.plan);

  // Acquire every image the passes use, in pass order. A layer whose image cannot be had (too
  // large, or creation failed) degrades to plain content.
  const int limit = s.injectedExtentLimit > 0 ? std::min(s.injectedExtentLimit, s.layerExtentLimit)
                                              : s.layerExtentLimit;
  using Kind = EffectPass::Kind;
  for (const EffectPass& pass : fx.plan.passes) {
    const std::size_t i = pass.layer;
    if (i >= n || (fx.flags[i] & kDegraded)) continue;
    const IRect t = pass.target;
    if (t.w > limit || t.h > limit) {
      degrade(fx, i);
      continue;
    }
    bool ok = true;
    switch (pass.kind) {
      case Kind::LayerContent: ok = ensureSlot(s, fx, list, i, kSlotLayer, t.w, t.h); break;
      case Kind::BlurH:
      case Kind::Dilate:
      case Kind::Capture: ok = ensureSlot(s, fx, list, i, pass.dst, t.w, t.h); break;
      case Kind::BlurV:
        ok = ensureSlot(s, fx, list, i, pass.dst, t.w, t.h);
        // Its source (slot 1, scratch) is done with: later passes may reuse it, which is safe
        // because they are recorded after this one.
        if (ok && pass.src == kSlotSpreadA &&
            &slotRef(fx, list, i, kSlotSpreadA) == &fx.slots[i][kSlotSpreadA]) {
          s.releaseLayerImage(fx.slots[i][kSlotSpreadA]);
          fx.flags[i] |= kSpreadAFreed;
        }
        break;
    }
    if (!ok) {
      degrade(fx, i);
      fx.failed = true;
    }
  }

  // Each layer's planned draws, then each subtree's (contiguous by the ordering contract).
  fx.range.assign(n, {UINT32_MAX, 0});
  for (std::uint32_t k = 0; k < fx.draws.size(); ++k) {
    const std::uint16_t o = fx.draws[k].owner;
    if (o == 0 || o > n) continue;
    auto& r = fx.range[o - 1u];
    r[0] = std::min(r[0], k);
    r[1] = std::max(r[1], k + 1);
  }
  for (std::size_t i = 0; i < n; ++i) {
    const std::size_t parent = list.layers[i].parent;
    if (parent <= i + 1 || parent > n || fx.range[i][0] == UINT32_MAX) continue;
    auto& r = fx.range[parent - 1];
    r[0] = std::min(r[0], fx.range[i][0]);
    r[1] = std::max(r[1], fx.range[i][1]);
  }
}

// --- Recording ---

// Draws draws[k] for k in [first, last) that belong to ctx.passId, or with ctx.capture those the
// capture replays, into the open pass (viewport, scissor bounds, vertex and index buffers set).
void drawRange(RendererState& s, Slot& slot, VkCommandBuffer cmd, const DrawContext& ctx, const DrawList& list,
               const WindowEffects& fx, std::span<const PlannedDraw> draws, std::uint32_t first,
               std::uint32_t last) {
  const DeviceFns& f = s.dfn;
  const std::size_t n = std::min(list.layers.size(), fx.flags.size());
  // A capture also replays the plain content of degraded layers drawn into the backdrop's
  // ancestors (captureCommands lists only commands of the window and those ancestors).
  const std::uint32_t backdropCmd = ctx.capture ? fx.compositeCmd[ctx.backdrop] : 0;
  const auto ancestorPass = [&](std::uint16_t pass) {
    if (pass == 0) return true;
    std::uint16_t at = list.layers[ctx.backdrop].parent;
    for (std::size_t steps = 0; at != 0 && at <= n && steps <= n; ++steps) {
      if (at == pass) return true;
      at = list.layers[at - 1u].parent;
    }
    return false;
  };
  const Reservation& u = *ctx.uniforms;
  const auto record = [&](std::uint32_t index) { return static_cast<std::uint32_t>(u.offset + ctx.stride * index); };
  const std::uint32_t vertexOffset = record(ctx.vertexRecord);
  f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 1, 1, &u.vertexSet.set, 1,
                            &vertexOffset);
  VkPipeline bound = VK_NULL_HANDLE;
  const VkImageView white = s.fallbackWhite.view;
  std::size_t at = 0;  // the capture list's cursor (both are in command order)
  for (std::uint32_t k = first; k < last && k < draws.size(); ++k) {
    const PlannedDraw& d = draws[k];
    const bool composite = isComposite(d);
    if (ctx.capture) {
      while (at < fx.capture.size() && fx.capture[at] < d.command) ++at;
      const bool listed = at < fx.capture.size() && fx.capture[at] == d.command;
      const bool degradedContent = !listed && d.command < backdropCmd && d.owner != 0 && d.owner <= n &&
                                   (fx.flags[d.owner - 1u] & kDegraded) && !composite &&
                                   ancestorPass(passFor(fx, list, d.owner));
      if (!listed && !degradedContent) continue;
    } else if (passFor(fx, list, d.owner) != ctx.passId) {
      continue;
    }
    // The scissor in this pass's pixels, clamped to its target.
    const int x0 = std::max(d.scissor.x, ctx.x), y0 = std::max(d.scissor.y, ctx.y);
    const int x1 = std::min(d.scissor.x + d.scissor.w, ctx.x + ctx.w);
    const int y1 = std::min(d.scissor.y + d.scissor.h, ctx.y + ctx.h);
    if (x1 <= x0 || y1 <= y0) continue;
    const VkRect2D scissor =
        turnedRect({{x0 - ctx.x, y0 - ctx.y},
                    {static_cast<std::uint32_t>(x1 - x0), static_cast<std::uint32_t>(y1 - y0)}},
                   {static_cast<std::uint32_t>(ctx.w), static_cast<std::uint32_t>(ctx.h)}, ctx.transform);
    const std::uint32_t fragmentOffset = record(ctx.firstDrawRecord + k);

    if (composite) {
      const std::size_t i = d.layer;
      if (i >= n || (fx.flags[i] & kDegraded)) continue;
      const DrawLayer& l = list.layers[i];
      // A registered custom shader replaces layer.frag (its record holds CustomUniforms).
      if (const VkPipeline custom = s.customPipeline(ctx.target, l)) {
        const VkImageView layerView = s.poolView(fx.images[i][0]);
        if (!layerView) continue;
        const auto [view0, layout0] = s.sampledView(l.fx.shaderTextures[0]);
        const auto [view1, layout1] = s.sampledView(l.fx.shaderTextures[1]);
        const VkDescriptorSet set = s.compositeSet(slot, {layerView, view0, view1},
                                                   {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, layout0, layout1});
        if (!set) continue;
        if (bound != custom) {
          f.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, custom);
          bound = custom;
        }
        // The frames in flight with this slot use the shader: a release waits for the slot.
        if (const auto entry = s.customShaders.find(l.fx.shader); entry != s.customShaders.end())
          entry->second.slotsUsed |= 1u << static_cast<std::uint32_t>(&slot - s.slots.data());
        f.vkCmdSetScissor(cmd, 0, 1, &scissor);
        const VkDescriptorSet sets[2]{set, u.fragmentSet.set};
        f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.layerPipelineLayout, 2, 2, sets, 1,
                                  &fragmentOffset);
        f.vkCmdDrawIndexed(cmd, d.indexCount, 1, d.indexOffset, 0, 0);
        ++s.stats.drawCalls;
        if (!ctx.capture && i < fx.plan.layerNeedsRender.size() && !fx.plan.layerNeedsRender[i])
          ++s.stats.layerCacheHits;
        continue;
      }
      VkImageView views[3]{white, white, white};
      if (isBackdrop(l)) {
        views[2] = s.poolView(fx.images[i][2]);
        if (!views[2]) continue;
      } else {
        views[0] = s.poolView(fx.images[i][0]);
        if (!views[0]) continue;
        if (const VkImageView spread = s.poolView(fx.images[i][1])) views[1] = spread;
      }
      // Reserved before recording (prepare) or before drawing (draw), so never null here.
      const VkDescriptorSet set = s.layerSet(slot, views[0], views[1], views[2]);
      if (!set) continue;
      if (bound != ctx.layer) {
        f.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx.layer);
        bound = ctx.layer;
      }
      f.vkCmdSetScissor(cmd, 0, 1, &scissor);
      const VkDescriptorSet sets[2]{set, u.fragmentSet.set};
      f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.layerPipelineLayout, 2, 2, sets, 1,
                                &fragmentOffset);
      f.vkCmdDrawIndexed(cmd, d.indexCount, 1, d.indexOffset, 0, 0);
      ++s.stats.drawCalls;
      if (!ctx.capture && !isBackdrop(l) && i < fx.plan.layerNeedsRender.size() && !fx.plan.layerNeedsRender[i])
        ++s.stats.layerCacheHits;
      continue;
    }

    if (bound != ctx.ui) {
      f.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx.ui);
      bound = ctx.ui;
    }
    f.vkCmdSetScissor(cmd, 0, 1, &scissor);
    // planDraws names an unregistered texture only for kWhiteTexture.
    const VkDescriptorSet texture = s.textureSet(d.texture, d.filter);
    const VkDescriptorSet sets[2]{texture ? texture : s.fallbackWhite.set.set, u.fragmentSet.set};
    f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 2, 2, sets, 1,
                              &fragmentOffset);
    f.vkCmdDrawIndexed(cmd, d.indexCount, 1, d.indexOffset, 0, 0);
    ++s.stats.drawCalls;
  }
}

// Stages `list`'s geometry and the passes' uniforms in `slot`'s rings and records every pass of
// fx.plan in order. Degrades every layer when the rings cannot hold them.
void recordWindow(RendererState& s, Slot& slot, VkCommandBuffer cmd, WindowEffects& fx, const DrawList& list,
                  const UnderImage* under) {
  const std::size_t n = list.layers.size();
  const auto degradeAll = [&] {
    for (std::size_t i = 0; i < n; ++i) degrade(fx, i);
    fx.failed = true;
  };
  if (fx.plan.passes.empty()) return;
  // Every descriptor set the passes may use, up front: a composite is drawn in its parent's pass
  // and replayed by each capture at most. Without them the window's layers draw plainly.
  std::size_t composites = 0, captures = 0;
  for (const PlannedDraw& d : fx.draws) composites += isComposite(d) ? 1 : 0;
  for (const EffectPass& pass : fx.plan.passes) captures += pass.kind == EffectPass::Kind::Capture ? 1 : 0;
  if (!s.reserveEffectSets(slot, composites * (1 + captures), under && !under->set ? captures : 0)) {
    degradeAll();
    return;
  }

  // Geometry: the list's, then the unit quad and the scene quad; the quads' six indices.
  constexpr VkDeviceSize kGeometryAlign = 16;
  const std::size_t quadBase = list.vertices.size();
  const VkDeviceSize vertexBytes = (list.vertices.size() + 8) * sizeof(Vertex);
  const VkDeviceSize indexBytes = (list.indices.size() + 6) * sizeof(std::uint32_t);
  // Uniform records: [0] the unit viewport, [1] the scene draw's FragmentUniforms (LayerUniforms for
  // the Presenter's own scene), then one per pass (its VertexUniforms, or a blur's BlurUniforms),
  // then one per planned draw.
  const auto passCount = static_cast<std::uint32_t>(fx.plan.passes.size());
  const auto records = static_cast<VkDeviceSize>(2 + passCount + fx.draws.size());
  const VkDeviceSize stride = alignUp(kFragmentUniformRange, s.uniformAlign);
  const VkDeviceSize uniformBytes = stride * records + kFragmentUniformRange;
  Reservation v, ix, u;
  if (!s.reserve(slot, slot.vertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertexBytes, kGeometryAlign, false, v) ||
      !s.reserve(slot, slot.indices, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indexBytes, kGeometryAlign, false, ix) ||
      !s.reserve(slot, slot.uniforms, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, uniformBytes, s.uniformAlign, true, u) ||
      u.offset + uniformBytes > UINT32_MAX) {
    degradeAll();
    return;
  }
  slot.used = true;  // a later prepare with this slot begins its next use

  std::memcpy(v.buffer.mapped + v.offset, list.vertices.data(), list.vertices.size() * sizeof(Vertex));
  const float sw = under ? static_cast<float>(under->extent.width) : 0.f;
  const float sh = under ? static_cast<float>(under->extent.height) : 0.f;
  const Vertex quads[8]{{{0, 0}, {0, 0}, 0xffffffffu},  {{1, 0}, {1, 0}, 0xffffffffu},
                        {{0, 1}, {0, 1}, 0xffffffffu},  {{1, 1}, {1, 1}, 0xffffffffu},
                        {{0, 0}, {0, 0}, 0xffffffffu},  {{sw, 0}, {1, 0}, 0xffffffffu},
                        {{0, sh}, {0, 1}, 0xffffffffu}, {{sw, sh}, {1, 1}, 0xffffffffu}};
  std::memcpy(v.buffer.mapped + v.offset + quadBase * sizeof(Vertex), quads, sizeof quads);
  std::memcpy(ix.buffer.mapped + ix.offset, list.indices.data(), list.indices.size() * sizeof(std::uint32_t));
  const std::uint32_t quadIndices[6]{0, 1, 2, 2, 1, 3};
  std::memcpy(ix.buffer.mapped + ix.offset + list.indices.size() * sizeof(std::uint32_t), quadIndices,
              sizeof quadIndices);

  std::byte* const base = u.buffer.mapped + u.offset;
  const wb::detail::VertexUniforms unit{.viewport = {1, 1, 0, 0}};
  std::memcpy(base, &unit, sizeof unit);
  wb::detail::FragmentUniforms sceneUniforms{};
  sceneUniforms.mode = static_cast<std::int32_t>(FragMode::TextureRGBA);
  sceneUniforms.output = static_cast<std::int32_t>(OutputMode::Encoded);
  sceneUniforms.params[2] = 1.f;
  if (under && under->set) {
    const wb::detail::LayerUniforms opaque = opaqueUniforms(under->extent, OutputMode::Encoded, 1.f);
    std::memcpy(base + stride, &opaque, sizeof opaque);
  } else {
    std::memcpy(base + stride, &sceneUniforms, sizeof sceneUniforms);
  }
  using Kind = EffectPass::Kind;
  for (std::uint32_t p = 0; p < passCount; ++p) {
    const EffectPass& pass = fx.plan.passes[p];
    std::byte* rec = base + stride * (2 + p);
    if (pass.kind == Kind::LayerContent || pass.kind == Kind::Capture) {
      const wb::detail::VertexUniforms vu{
          .viewport = {static_cast<float>(pass.target.w), static_cast<float>(pass.target.h),
                       static_cast<float>(pass.target.x), static_cast<float>(pass.target.y)}};
      std::memcpy(rec, &vu, sizeof vu);
    } else {
      wb::detail::BlurUniforms bu;
      wb::detail::blurUniforms(pass, bu);
      std::memcpy(rec, &bu, sizeof bu);
    }
  }
  for (std::size_t k = 0; k < fx.draws.size(); ++k) {
    std::byte* rec = base + stride * (2 + passCount + k);
    const PlannedDraw& d = fx.draws[k];
    if (!isComposite(d) || d.layer >= n) {
      std::memcpy(rec, &d.uniforms, sizeof d.uniforms);  // planned with Encoded output
      continue;
    }
    // A composite inside a layer pass or a capture: layer images hold encoded colour.
    const DrawLayer& l = list.layers[d.layer];
    if (s.customPipeline(nullptr, l)) {
      wb::detail::CustomUniforms cu;
      wb::detail::customUniforms(l, OutputMode::Encoded, 1.f, cu);
      std::memcpy(rec, &cu, sizeof cu);
      continue;
    }
    wb::detail::LayerUniforms lu;
    wb::detail::layerUniforms(l, OutputMode::Encoded, 1.f, lu);
    if (!isBackdrop(l) && (l.fx.spread == 0xff || slotRef(fx, list, d.layer, spreadResultSlot(l)) < 0))
      lu.spreadKind = -1;  // no spread result: the content alone
    std::memcpy(rec, &lu, sizeof lu);
  }
  s.flush(v.buffer, v.offset, vertexBytes);
  s.flush(ix.buffer, ix.offset, indexBytes);
  s.flush(u.buffer, u.offset, uniformBytes);

  const DeviceFns& f = s.dfn;
  const auto begin = [&](int poolIndex, const IRect& t) {
    const PoolImage& image = s.layerPool[static_cast<std::size_t>(poolIndex)];
    VkClearValue clear{};  // transparent
    VkRenderPassBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    bi.renderPass = s.effectRenderPass;
    bi.framebuffer = image.framebuffer;
    bi.renderArea = {{0, 0}, {static_cast<std::uint32_t>(t.w), static_cast<std::uint32_t>(t.h)}};
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    f.vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    // Flipped, as the window's pass: ui.vert writes D3D-style NDC.
    const VkViewport vp{0.0f, static_cast<float>(t.h), static_cast<float>(t.w), -static_cast<float>(t.h), 0.0f, 1.0f};
    f.vkCmdSetViewport(cmd, 0, 1, &vp);
    const VkRect2D scissor{{0, 0}, {static_cast<std::uint32_t>(t.w), static_cast<std::uint32_t>(t.h)}};
    f.vkCmdSetScissor(cmd, 0, 1, &scissor);
    f.vkCmdBindVertexBuffers(cmd, 0, 1, &v.buffer.buffer, &v.offset);
    f.vkCmdBindIndexBuffer(cmd, ix.buffer.buffer, ix.offset, VK_INDEX_TYPE_UINT32);
  };
  const auto record = [&](std::uint32_t index) { return static_cast<std::uint32_t>(u.offset + stride * index); };
  const auto quadIndex = static_cast<std::uint32_t>(list.indices.size());
  const auto draws = static_cast<std::uint32_t>(fx.draws.size());
  for (std::uint32_t p = 0; p < passCount; ++p) {
    const EffectPass& pass = fx.plan.passes[p];
    const std::size_t li = pass.layer;
    if (li >= n || (fx.flags[li] & kDegraded)) continue;
    const DrawLayer& l = list.layers[li];
    const IRect t = pass.target;
    DrawContext ctx;
    ctx.ui = s.offscreenUi;
    ctx.layer = s.offscreenLayer;
    ctx.x = t.x;
    ctx.y = t.y;
    ctx.w = t.w;
    ctx.h = t.h;
    ctx.uniforms = &u;
    ctx.stride = stride;
    ctx.vertexRecord = 2 + p;
    ctx.firstDrawRecord = 2 + passCount;
    switch (pass.kind) {
      case Kind::LayerContent: {
        const int dst = slotRef(fx, list, li, kSlotLayer);
        if (dst < 0) {  // never sample an image no pass wrote
          degrade(fx, li);
          continue;
        }
        begin(dst, t);
        ctx.passId = static_cast<std::uint16_t>(li + 1);
        drawRange(s, slot, cmd, ctx, list, fx, fx.draws, fx.range[li][0], std::min(fx.range[li][1], draws));
        f.vkCmdEndRenderPass(cmd);
        ++s.stats.layerPasses;
        if (LayerCacheEntry* e = fx.entries[li]) e->state = {l.contentHash, t.w, t.h, fx.textureKeys[li], 0xff, 0.f};
        break;
      }
      case Kind::BlurH:
      case Kind::BlurV:
      case Kind::Dilate: {
        const int src = slotRef(fx, list, li, pass.src);
        const int dst = slotRef(fx, list, li, pass.dst);
        if (src < 0 || dst < 0) {  // no source to blur: skip, and draw the layer plainly
          degrade(fx, li);
          continue;
        }
        begin(dst, t);
        f.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.offscreenBlur);
        const std::uint32_t vertexOffset = record(0);
        f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 1, 1, &u.vertexSet.set, 1,
                                  &vertexOffset);
        const VkDescriptorSet sets[2]{s.layerPool[static_cast<std::size_t>(src)].texture.set.set, u.fragmentSet.set};
        const std::uint32_t fragmentOffset = record(2 + p);
        f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pipelineLayout, 2, 2, sets, 1,
                                  &fragmentOffset);
        f.vkCmdDrawIndexed(cmd, 6, 1, quadIndex, static_cast<std::int32_t>(quadBase), 0);
        ++s.stats.drawCalls;
        f.vkCmdEndRenderPass(cmd);
        ++s.stats.blurPasses;
        // A layer's spread result is complete: cache what it was made with.
        const bool result = !isBackdrop(l) && (pass.kind == Kind::BlurV ||
                                               (pass.kind == Kind::Dilate && pass.step + 1 >= pass.steps));
        if (LayerCacheEntry* e = fx.entries[li]; e && result) {
          e->state.spreadKind = l.fx.spread;
          e->state.spreadRadiusPx = pass.radiusPx;
        }
        break;
      }
      case Kind::Capture: {
        const int dst = fx.slots[li][kSlotBackdrop];
        if (dst < 0) {
          degrade(fx, li);
          continue;
        }
        begin(dst, t);
        if (under) {
          // The scene image, 1:1 in window pixels, under everything WidgetBox drew.
          const VkDescriptorSet set = under->set ? under->set : s.sceneSet(slot, under->view);
          if (set) {
            const VkPipelineLayout layout = under->set ? s.layerPipelineLayout : s.pipelineLayout;
            f.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, under->set ? s.offscreenLayer : s.offscreenUi);
            const std::uint32_t vertexOffset = record(2 + p);
            f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 1, 1, &u.vertexSet.set, 1,
                                      &vertexOffset);
            const VkDescriptorSet sets[2]{set, u.fragmentSet.set};
            const std::uint32_t fragmentOffset = record(1);
            f.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 2, 2, sets, 1, &fragmentOffset);
            f.vkCmdDrawIndexed(cmd, 6, 1, quadIndex, static_cast<std::int32_t>(quadBase + 4), 0);
            ++s.stats.drawCalls;
          }
        }
        wb::detail::captureCommands(list, fx.compositeCmd[li], fx.capture);
        ctx.capture = true;
        ctx.backdrop = li;
        drawRange(s, slot, cmd, ctx, list, fx, fx.draws, 0, draws);
        f.vkCmdEndRenderPass(cmd);
        ++s.stats.backdropCaptures;
        break;
      }
    }
  }
}

}  // namespace

}  // namespace wb::vulkan::detail

namespace wb::vulkan {

void Renderer::Impl::beginEffects(const detail::FrameData& data, std::uint32_t slotIndex) {
  detail::RendererState& s = state;
  detail::SlotEffects& se = s.slots[slotIndex].effects;
  ++s.effectFrame;
  se.frameNumber = data.number;
  se.prepareSerial = s.effectFrame;
  se.windowCount = 0;
}

bool Renderer::Impl::prepareWindowEffects(const detail::WindowSnapshot& w, VkCommandBuffer cmd,
                                          std::uint32_t slotIndex, const detail::UnderImage* under) {
  detail::RendererState& s = state;
  detail::Slot& slot = s.slots[slotIndex];
  detail::SlotEffects& se = slot.effects;
  const DrawList& list = w.list;
  if (list.layers.empty() || !detail::indicesInRange(list)) return true;
  // Planned at the window's pixel size (the size the host draws it at, normally).
  const int width = static_cast<int>(std::lround(std::clamp(w.pixelSize.w, 0.f, 65536.f)));
  const int height = static_cast<int>(std::lround(std::clamp(w.pixelSize.h, 0.f, 65536.f)));
  if (width <= 0 || height <= 0) return true;
  if (se.windows.size() <= se.windowCount) se.windows.emplace_back();  // growth
  detail::WindowEffects& fx = se.windows[se.windowCount++];
  fx.window = w.window;
  fx.width = width;
  fx.height = height;
  detail::planWindow(s, fx, list, formatOf);
  // What the composites sample (the layer image, its spread result and the blurred backdrop),
  // known before any pass is recorded: sub-layer composites and captures' replays use it.
  for (std::size_t i = 0; i < list.layers.size(); ++i) {
    const DrawLayer& l = list.layers[i];
    fx.images[i][0] = detail::slotRef(fx, list, i, wb::detail::kSlotLayer);
    fx.images[i][1] = l.fx.spread == 0xff ? -1 : detail::slotRef(fx, list, i, detail::spreadResultSlot(l));
    fx.images[i][2] = fx.slots[i][wb::detail::kSlotBackdrop];
  }
  detail::recordWindow(s, slot, cmd, fx, list, under);
  return !fx.failed;
}

void Renderer::Impl::endEffects(std::uint32_t slotIndex) {
  detail::RendererState& s = state;
  detail::Slot& slot = s.slots[slotIndex];
  detail::SlotEffects& se = slot.effects;
  // Scratch goes back to the pool once every window is recorded (their composites run in the
  // draws that follow, so no later pass of this prepare may reuse it). A later prepare reuses it
  // after these commands in submission order.
  for (std::size_t k = 0; k < se.windowCount; ++k) {
    detail::WindowEffects& fx = se.windows[k];
    for (std::size_t i = 0; i < fx.slots.size(); ++i)
      for (std::uint8_t sl = 0; sl < 4; ++sl) {
        if (sl == wb::detail::kSlotSpreadA && (fx.flags[i] & detail::kSpreadAFreed)) continue;
        s.releaseLayerImage(fx.slots[i][sl]);
      }
  }
  // Age out cache entries and pool images unused for kMaxIdleFrames prepares; an image is
  // destroyed when this slot retires (a frame in flight may still sample it).
  for (auto it = s.layerCache.begin(); it != s.layerCache.end();) {
    detail::LayerCacheEntry& e = it->second;
    if (s.effectFrame - e.lastUsed <= detail::kMaxIdleFrames) {
      ++it;
      continue;
    }
    s.releaseLayerImage(e.layerTex);
    s.releaseLayerImage(e.spreadTex);
    it = s.layerCache.erase(it);
  }
  for (detail::PoolImage& image : s.layerPool) {
    if (!image.texture.image || image.inUse || s.effectFrame - image.lastUsed <= detail::kMaxIdleFrames) continue;
    slot.poolReleases.push_back(image);
    image = {};
    --s.stats.layerTexturesLive;
  }
}

const detail::WindowEffects* Renderer::Impl::effectsFor(std::uint32_t slot, std::uint64_t frameNumber,
                                                        WindowId window) const {
  if (slot >= state.slots.size()) return nullptr;
  const detail::SlotEffects& se = state.slots[slot].effects;
  if (se.frameNumber == 0 || se.frameNumber != frameNumber) return nullptr;
  // A later prepare (another frame, or this one again with another slot) may have re-rendered or
  // reused the images this one recorded: the draw gets plain content.
  if (se.prepareSerial != state.effectFrame) return nullptr;
  for (std::size_t k = 0; k < se.windowCount; ++k)
    if (se.windows[k].window == window) return &se.windows[k];
  return nullptr;
}

const detail::WindowEffects* Renderer::Impl::effectsForDraw(std::uint32_t slot, std::uint64_t frameNumber,
                                                            WindowId window) {
  const detail::WindowEffects* fx = effectsFor(slot, frameNumber, window);
  if (!fx) return nullptr;
  // One composite set per entry with a composite command (each is drawn at most once).
  const auto composites = static_cast<std::size_t>(
      std::ranges::count_if(fx->compositeCmd, [](std::uint32_t c) { return c != UINT32_MAX; }));
  return state.reserveEffectSets(state.slots[slot], composites, 0) ? fx : nullptr;
}

void Renderer::Impl::recordEffectDraws(VkCommandBuffer cmd, const detail::Target& target,
                                       const detail::StagedWindow& staged, const DrawList& list,
                                       const detail::WindowEffects& fx, std::uint32_t slotIndex) {
  if (staged.empty) return;
  detail::RendererState& s = state;
  const detail::DeviceFns& f = s.dfn;
  const VkViewport vp = detail::flippedViewport(staged.attachment);
  f.vkCmdSetViewport(cmd, 0, 1, &vp);
  f.vkCmdBindVertexBuffers(cmd, 0, 1, &staged.vertices.buffer.buffer, &staged.vertices.offset);
  f.vkCmdBindIndexBuffer(cmd, staged.indices.buffer.buffer, staged.indices.offset, VK_INDEX_TYPE_UINT32);
  detail::DrawContext ctx;
  ctx.ui = target.pipeline;
  ctx.layer = target.layerPipeline;
  ctx.target = &target;
  ctx.w = staged.width;
  ctx.h = staged.height;
  ctx.transform = staged.transform;
  ctx.uniforms = &staged.uniforms;
  ctx.stride = staged.uniformStride;
  ctx.vertexRecord = 0;
  ctx.firstDrawRecord = 1;
  ctx.passId = 0;
  detail::drawRange(s, s.slots[slotIndex], cmd, ctx, list, fx, plan, 0, static_cast<std::uint32_t>(plan.size()));
}

}  // namespace wb::vulkan
