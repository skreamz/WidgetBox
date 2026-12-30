// Effects (3c) on the SDL_GPU renderer: the offscreen texture pool, the layer cache, planning a
// frame's effect passes and recording them. Each pass is a render pass of its own on the frame's
// command buffer, before the frame's own pass, in the order wb::detail::planEffects gives.
#include <algorithm>
#include <cmath>
#include <cstdint>

#include "gpu_core.hpp"

namespace wb::sdl3::detail {

namespace {

using wb::detail::EffectPass;
using wb::detail::isBackdrop;
using wb::detail::kSlotBackdrop;
using wb::detail::kSlotLayer;
using wb::detail::kSlotSpreadA;
using wb::detail::kSlotSpreadB;

// FrameEffects::flags.
constexpr std::uint8_t kVolatile = 1;       // samples a host texture: never cached
constexpr std::uint8_t kDegraded = 2;       // drawn as plain content (no texture for it)
constexpr std::uint8_t kSpreadAFreed = 4;   // slot 1 went back to the pool after its blur

// Pool textures and cache entries unused for this many frames are released.
constexpr std::uint64_t kMaxIdleFrames = 120;

// The slot holding a layer's spread result: the dilated outline in 1, a blurred spread in 2.
std::uint8_t spreadResultSlot(const DrawLayer& l) {
  return l.fx.spread == static_cast<std::uint8_t>(SpreadKind::Outline) ? kSlotSpreadA : kSlotSpreadB;
}

}  // namespace

int GpuCore::acquire(int w, int h) {
  int freeSlot = -1;
  for (std::size_t i = 0; i < pool_.size(); ++i) {
    PoolTexture& t = pool_[i];
    if (!t.tex) {
      if (freeSlot < 0) freeSlot = static_cast<int>(i);
      continue;
    }
    if (t.inUse || t.w != w || t.h != h) continue;
    t.inUse = true;
    t.lastUsed = frame_;
    return static_cast<int>(i);
  }
  // A pool miss: growth, counted. Outside any pass, which SDL_GPU permits.
  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = kLayerFormat;
  ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
  ti.width = static_cast<Uint32>(w);
  ti.height = static_cast<Uint32>(h);
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  SDL_GPUTexture* tex = SDL_CreateGPUTexture(device_, &ti);
  if (!tex) return -1;  // SDL_GetError() says why; the layer degrades to plain content
  ++stats_.layerTexturesCreated;
  ++stats_.layerTexturesLive;
  const PoolTexture entry{tex, w, h, frame_, true};
  if (freeSlot >= 0) {
    pool_[static_cast<std::size_t>(freeSlot)] = entry;
    return freeSlot;
  }
  pool_.push_back(entry);
  return static_cast<int>(pool_.size() - 1);
}

void GpuCore::release(int index) {
  if (index < 0 || static_cast<std::size_t>(index) >= pool_.size()) return;
  pool_[static_cast<std::size_t>(index)].inUse = false;
}

int& GpuCore::slotRef(FrameEffects& fe, const DrawList& list, std::size_t layer, std::uint8_t slot) {
  if (CacheEntry* e = fe.entries[layer]) {
    if (slot == kSlotLayer) return e->layerTex;
    if (list.layers[layer].fx.spread != 0xff && slot == spreadResultSlot(list.layers[layer])) return e->spreadTex;
  }
  return fe.slots[layer][slot];
}

bool GpuCore::ensureSlot(FrameEffects& fe, const DrawList& list, std::size_t layer, std::uint8_t slot, int w, int h) {
  int& ref = slotRef(fe, list, layer, slot);
  if (ref >= 0) {
    PoolTexture& t = pool_[static_cast<std::size_t>(ref)];
    if (t.tex && t.w == w && t.h == h) {
      t.inUse = true;
      t.lastUsed = frame_;
      return true;
    }
    release(ref);
    ref = -1;
    // A cache entry's texture changes: what it held is gone.
    if (CacheEntry* e = fe.entries[layer]) {
      if (&ref == &e->layerTex) e->state = {};
      if (&ref == &e->spreadTex) e->state.spreadKind = 0xff;
    }
  }
  ref = acquire(w, h);
  return ref >= 0;
}

void GpuCore::planFrameEffects(FrameEffects& fe, const DrawList& list, WindowId window, int tw, int th) {
  const std::size_t n = list.layers.size();
  fe.active = n > 0;
  if (!fe.active) return;
  ++stamp_;
  fe.cached.assign(n, {});
  fe.entries.assign(n, nullptr);
  fe.slots.assign(n, {-1, -1, -1, -1});
  fe.flags.assign(n, 0);
  fe.compositeCmd.assign(n, UINT32_MAX);

  for (std::size_t ci = 0; ci < list.commands.size(); ++ci) {
    const DrawCmd& c = list.commands[ci];
    if ((c.effect == Effect::Layer || c.effect == Effect::Backdrop) && c.ref >= 1 && c.ref <= n &&
        fe.compositeCmd[c.ref - 1u] == UINT32_MAX)
      fe.compositeCmd[c.ref - 1u] = static_cast<std::uint32_t>(ci);
  }
  // Each layer's key over the textures it samples (nested ones included). A layer that samples a
  // host texture is never cached: the host may change it at any time. Nor is any layer enclosing
  // it (the key says so for both).
  wb::detail::layerTextureKeys(list, generations_, fe.textureKeys);
  for (std::size_t i = 0; i < n; ++i)
    if (fe.textureKeys[i] == wb::detail::kUncacheableTextures) fe.flags[i] |= kVolatile;
  // Claim each cacheable layer's entry (a new key allocates one: growth). A key seen twice in one
  // list caches only its first layer.
  for (std::size_t i = 0; i < n; ++i) {
    const DrawLayer& l = list.layers[i];
    if (isBackdrop(l) || l.key == 0 || (fe.flags[i] & kVolatile)) continue;
    CacheEntry& e = cache_.try_emplace(CacheKey{window, l.key}).first->second;
    if (e.claim == stamp_) continue;
    e.claim = stamp_;
    e.lastUsed = frame_;
    fe.entries[i] = &e;
    fe.cached[i] = e.state;
    // A spread result is valid only while its texture is.
    if (e.spreadTex < 0) fe.cached[i].spreadKind = 0xff;
    if (e.layerTex < 0) fe.cached[i] = {};
  }
  wb::detail::planEffects(list, tw, th, fe.cached, fe.textureKeys, fe.plan);

  // Acquire every texture the passes use, in pass order. A layer whose texture cannot be had (too
  // large, or creation failed) degrades to plain content.
  const auto degrade = [&](std::size_t i) {
    fe.flags[i] |= kDegraded;
    if (CacheEntry* e = fe.entries[i]) e->state = {};
  };
  using Kind = EffectPass::Kind;
  for (const EffectPass& pass : fe.plan.passes) {
    const std::size_t i = pass.layer;
    if (i >= n || (fe.flags[i] & kDegraded)) continue;
    const IRect t = pass.target;
    if (t.w > extentLimit_ || t.h > extentLimit_) {
      degrade(i);
      continue;
    }
    bool ok = true;
    switch (pass.kind) {
      case Kind::LayerContent: ok = ensureSlot(fe, list, i, kSlotLayer, t.w, t.h); break;
      case Kind::BlurH:
      case Kind::Dilate:
      case Kind::Capture: ok = ensureSlot(fe, list, i, pass.dst, t.w, t.h); break;
      case Kind::BlurV:
        ok = ensureSlot(fe, list, i, pass.dst, t.w, t.h);
        // Its source (slot 1, scratch) is done with: later passes may reuse it, which is safe
        // because they are recorded after this one.
        if (ok && pass.src == kSlotSpreadA && &slotRef(fe, list, i, kSlotSpreadA) == &fe.slots[i][kSlotSpreadA]) {
          release(fe.slots[i][kSlotSpreadA]);
          fe.flags[i] |= kSpreadAFreed;
        }
        break;
    }
    if (!ok) degrade(i);
  }
  endPlanning(fe);
}

void GpuCore::endPlanning(FrameEffects& fe) {
  // Scratch goes back to the pool; the indices stay for recording, which runs in the same order.
  for (std::size_t i = 0; i < fe.slots.size(); ++i)
    for (std::uint8_t slot = 0; slot < 4; ++slot) {
      if (slot == kSlotSpreadA && (fe.flags[i] & kSpreadAFreed)) continue;
      release(fe.slots[i][slot]);
    }
}

std::size_t GpuCore::releaseIdle(bool all) {
  for (auto it = cache_.begin(); it != cache_.end();) {
    CacheEntry& e = it->second;
    if (!all && frame_ - e.lastUsed <= kMaxIdleFrames) {
      ++it;
      continue;
    }
    release(e.layerTex);
    release(e.spreadTex);
    it = cache_.erase(it);
  }
  // No frame's plan may point at an erased entry (each planning run claims its entries again).
  if (all)
    for (FrameEffects& fe : effects_) {
      std::ranges::fill(fe.entries, nullptr);
      fe.active = false;
    }
  std::size_t bytes = 0;
  for (PoolTexture& t : pool_) {
    if (!t.tex || t.inUse || (!all && frame_ - t.lastUsed <= kMaxIdleFrames)) continue;
    SDL_ReleaseGPUTexture(device_, t.tex);  // deferred by SDL while a command buffer uses it
    bytes += static_cast<std::size_t>(t.w) * static_cast<std::size_t>(t.h) * kLayerTexelBytes;
    t = {};
    --stats_.layerTexturesLive;
  }
  return bytes;
}

void GpuCore::prepareEffects(std::span<const FrameOutput> frames) {
  if (effects_.empty()) effects_.resize(1);
  FrameEffects& fe = effects_.front();  // scratch: record() plans again
  for (const FrameOutput& frame : frames) {
    if (!frame.drawList || frame.drawList->layers.empty()) continue;
    const int w = static_cast<int>(std::lround(std::clamp(frame.pixelSize.w, 0.f, 65536.f)));
    const int h = static_cast<int>(std::lround(std::clamp(frame.pixelSize.h, 0.f, 65536.f)));
    if (w <= 0 || h <= 0) continue;
    planFrameEffects(fe, *frame.drawList, frame.window, w, h);
  }
  fe.active = false;
}

void GpuCore::routePasses(FrameEffects& fe, const DrawList& list) {
  const std::size_t n = list.layers.size();
  // The pass a layer's content draws in: its own, or, degraded, its parent's (parents come later).
  fe.passOf.assign(n, 0);
  for (std::size_t i = n; i-- > 0;) {
    const std::size_t parent = list.layers[i].parent;
    const std::uint16_t parentPass = parent > i + 1 && parent <= n ? fe.passOf[parent - 1] : 0;
    fe.passOf[i] = (fe.flags[i] & kDegraded) ? parentPass : static_cast<std::uint16_t>(i + 1);
  }
}

void GpuCore::assignDraws(FrameEffects& fe, const Pass& p) {
  const DrawList& list = *p.list;
  const std::size_t n = list.layers.size();
  routePasses(fe, list);
  // Each layer's draws, then each subtree's (contiguous by the ordering contract).
  fe.range.assign(n, {UINT32_MAX, 0});
  for (std::uint32_t k = 0; k < p.draws.size(); ++k) {
    const std::uint16_t o = p.draws[k].owner;
    if (o == 0 || o > n) continue;
    auto& r = fe.range[o - 1u];
    r[0] = std::min(r[0], k);
    r[1] = std::max(r[1], k + 1);
  }
  for (std::size_t i = 0; i < n; ++i) {
    const std::size_t parent = list.layers[i].parent;
    if (parent <= i + 1 || parent > n || fe.range[i][0] == UINT32_MAX) continue;
    auto& r = fe.range[parent - 1];
    r[0] = std::min(r[0], fe.range[i][0]);
    r[1] = std::max(r[1], fe.range[i][1]);
  }
}

void GpuCore::drawUnitQuad(SDL_GPURenderPass* rp) {
  SDL_DrawGPUIndexedPrimitives(rp, 6, 1, static_cast<Uint32>(extraIndexBase_), static_cast<Sint32>(extraVertexBase_),
                               0);
}

void GpuCore::recordEffects(SDL_GPUCommandBuffer* cmd, const Pass& p, FrameEffects& fe) {
  const DrawList& list = *p.list;
  const RenderTarget& target = *p.target;
  const SDL_GPUBufferBinding vb{vertices_.buffer, 0};
  const SDL_GPUBufferBinding ib{indices_.buffer, 0};
  const auto begin = [&](SDL_GPUTexture* tex, SDL_FColor clear, const IRect& t) -> SDL_GPURenderPass* {
    if (passFailuresAfter_ > 0) {
      --passFailuresAfter_;
    } else if (passFailures_ > 0) {
      --passFailures_;
      return nullptr;  // injectEffectPassFailures
    }
    if (!tex) return nullptr;
    SDL_GPUColorTargetInfo color{};
    color.texture = tex;
    color.clear_color = clear;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* rp = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!rp) return nullptr;
    const SDL_GPUViewport viewport{0, 0, static_cast<float>(t.w), static_cast<float>(t.h), 0, 1};
    SDL_SetGPUViewport(rp, &viewport);
    const SDL_Rect scissor{0, 0, t.w, t.h};
    SDL_SetGPUScissor(rp, &scissor);
    SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
    SDL_BindGPUIndexBuffer(rp, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    return rp;
  };
  // A capture starts transparent (R21): the host's clear colour is not WidgetBox content, and
  // the Vulkan renderer cannot know it; the scene image, then WidgetBox's content, go over it.
  constexpr SDL_FColor captureClear{0, 0, 0, 0};
  // A pass that cannot run degrades its layer, as planning does: its content draws plainly in
  // its parent's pass, and nothing samples a texture the pass did not write.
  const auto degrade = [&](std::size_t i) {
    fe.flags[i] |= kDegraded;
    if (CacheEntry* e = fe.entries[i]) e->state = {};
    routePasses(fe, list);
  };
  const auto draws = static_cast<std::uint32_t>(p.draws.size());
  using Kind = EffectPass::Kind;
  for (const EffectPass& pass : fe.plan.passes) {
    const std::size_t i = pass.layer;
    if (i >= list.layers.size() || (fe.flags[i] & kDegraded)) continue;
    const DrawLayer& l = list.layers[i];
    const IRect t = pass.target;
    const PassContext ctx{layerPipelines_, OutputMode::Encoded, 1.f, t.x, t.y, t.w, t.h};
    switch (pass.kind) {
      case Kind::LayerContent: {
        SDL_GPURenderPass* rp = begin(poolTexture(slotRef(fe, list, i, kSlotLayer)), {0, 0, 0, 0}, t);
        if (!rp) {
          degrade(i);
          continue;
        }
        drawRange(rp, cmd, ctx, p, fe, fe.range[i][0], std::min(fe.range[i][1], draws),
                  static_cast<std::uint16_t>(i + 1));
        SDL_EndGPURenderPass(rp);
        ++stats_.layerPasses;
        if (CacheEntry* e = fe.entries[i]) e->state = {l.contentHash, t.w, t.h, fe.textureKeys[i], 0xff, 0.f};
        break;
      }
      case Kind::BlurH:
      case Kind::BlurV:
      case Kind::Dilate: {
        SDL_GPUTexture* src = poolTexture(slotRef(fe, list, i, pass.src));
        if (!src) {  // nothing to blur: never the white fallback
          degrade(i);
          continue;
        }
        SDL_GPURenderPass* rp = begin(poolTexture(slotRef(fe, list, i, pass.dst)), {0, 0, 0, 0}, t);
        if (!rp) {
          degrade(i);
          continue;
        }
        SDL_BindGPUGraphicsPipeline(rp, layerPipelines_->blur);
        const wb::detail::VertexUniforms unit{.viewport = {1, 1, 0, 0}};
        SDL_PushGPUVertexUniformData(cmd, 0, &unit, sizeof unit);
        const SDL_GPUTextureSamplerBinding binding{src, sampler_};
        SDL_BindGPUFragmentSamplers(rp, 0, &binding, 1);
        wb::detail::BlurUniforms u;
        wb::detail::blurUniforms(pass, u);
        SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof u);
        drawUnitQuad(rp);
        SDL_EndGPURenderPass(rp);
        ++stats_.blurPasses;
        // A layer's spread result is complete: cache what it was made with.
        const bool result = !isBackdrop(l) && (pass.kind == Kind::BlurV ||
                                               (pass.kind == Kind::Dilate && pass.step + 1 >= pass.steps));
        if (CacheEntry* e = fe.entries[i]; e && result) {
          e->state.spreadKind = l.fx.spread;
          e->state.spreadRadiusPx = pass.radiusPx;
        }
        break;
      }
      case Kind::Capture: {
        SDL_GPURenderPass* rp = begin(poolTexture(fe.slots[i][kSlotBackdrop]), captureClear, t);
        if (!rp) {
          degrade(i);
          continue;
        }
        if (p.sceneVertex != UINT64_MAX && target.sceneTexture) {
          // The scene image, 1:1 in window pixels, under everything WidgetBox drew.
          SDL_BindGPUGraphicsPipeline(rp, layerPipelines_->ui);
          const wb::detail::VertexUniforms vu{.viewport = {static_cast<float>(t.w), static_cast<float>(t.h),
                                                           static_cast<float>(t.x), static_cast<float>(t.y)}};
          SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof vu);
          const SDL_GPUTextureSamplerBinding binding{target.sceneTexture, sampler_};
          SDL_BindGPUFragmentSamplers(rp, 0, &binding, 1);
          FragmentUniforms u{};
          u.mode = static_cast<std::int32_t>(FragMode::TextureRGBA);
          u.output = static_cast<std::int32_t>(OutputMode::Encoded);
          u.params[2] = 1.f;
          SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof u);
          SDL_DrawGPUIndexedPrimitives(rp, 6, 1, static_cast<Uint32>(extraIndexBase_),
                                       static_cast<Sint32>(extraVertexBase_ + p.sceneVertex), 0);
        }
        wb::detail::captureCommands(list, fe.compositeCmd[i], fe.capture);
        PassContext cap = ctx;
        cap.capture = true;
        cap.backdrop = i;
        drawRange(rp, cmd, cap, p, fe, 0, draws, 0);
        SDL_EndGPURenderPass(rp);
        ++stats_.backdropCaptures;
        break;
      }
    }
  }
}

void GpuCore::drawRange(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const PassContext& ctx, const Pass& p,
                        FrameEffects& fe, std::uint32_t first, std::uint32_t last, std::uint16_t passId) {
  const DrawList& list = *p.list;
  const std::size_t n = fe.active ? list.layers.size() : 0;
  // The pass a draw owned by `owner` (DrawCmd::layer) is drawn in.
  const auto passFor = [&](std::uint16_t owner) -> std::uint16_t {
    return owner == 0 || owner > n ? 0 : fe.passOf[owner - 1u];
  };
  // A capture also replays the plain content of degraded layers drawn into the backdrop's
  // ancestors (captureCommands lists only commands of the window and those ancestors).
  const std::uint32_t backdropCmd = ctx.capture ? fe.compositeCmd[ctx.backdrop] : 0;
  const auto ancestorPass = [&](std::uint16_t pass) {
    if (pass == 0) return true;
    std::uint16_t at = list.layers[ctx.backdrop].parent;
    for (std::size_t steps = 0; at != 0 && at <= n && steps <= n; ++steps) {
      if (at == pass) return true;
      at = list.layers[at - 1u].parent;
    }
    return false;
  };
  const wb::detail::VertexUniforms vu{.viewport = {static_cast<float>(ctx.w), static_cast<float>(ctx.h),
                                                   static_cast<float>(ctx.x), static_cast<float>(ctx.y)}};
  SDL_GPUGraphicsPipeline* bound = nullptr;
  SDL_GPUTexture* boundTex = nullptr;
  SDL_GPUSampler* boundSampler = nullptr;
  const auto bind = [&](SDL_GPUGraphicsPipeline* pipeline) {
    if (bound == pipeline) return;
    SDL_BindGPUGraphicsPipeline(rp, pipeline);
    SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof vu);
    bound = pipeline;
    boundTex = nullptr;
  };
  std::size_t at = 0;  // the capture list's cursor (both are in command order)
  for (std::uint32_t k = first; k < last && k < p.draws.size(); ++k) {
    const PlannedDraw& d = p.draws[k];
    const bool composite = d.uniforms.mode == static_cast<std::int32_t>(FragMode::Layer) ||
                           d.uniforms.mode == static_cast<std::int32_t>(FragMode::Backdrop);
    if (ctx.capture) {
      while (at < fe.capture.size() && fe.capture[at] < d.command) ++at;
      const bool listed = at < fe.capture.size() && fe.capture[at] == d.command;
      const bool degradedContent = !listed && d.command < backdropCmd && d.owner != 0 && d.owner <= n &&
                                   (fe.flags[d.owner - 1u] & kDegraded) && !composite &&
                                   ancestorPass(passFor(d.owner));
      if (!listed && !degradedContent) continue;
    } else if (passFor(d.owner) != passId) {
      continue;
    }
    // The scissor in this pass's pixels, clamped to its target.
    const int x0 = std::max(d.scissor.x, ctx.x), y0 = std::max(d.scissor.y, ctx.y);
    const int x1 = std::min(d.scissor.x + d.scissor.w, ctx.x + ctx.w);
    const int y1 = std::min(d.scissor.y + d.scissor.h, ctx.y + ctx.h);
    if (x1 <= x0 || y1 <= y0) continue;
    const SDL_Rect scissor{x0 - ctx.x, y0 - ctx.y, x1 - x0, y1 - y0};

    if (composite) {
      const std::size_t i = d.layer;
      if (i >= n || (fe.flags[i] & kDegraded)) continue;
      const DrawLayer& l = list.layers[i];
      // A registered custom shader replaces the built-in composite (an unknown id: layer.frag).
      if (!isBackdrop(l) && l.fx.shader != ShaderId::Invalid) {
        const auto custom = ctx.pipelines->custom.find(l.fx.shader);
        SDL_GPUTexture* layer = poolTexture(slotRef(fe, list, i, kSlotLayer));
        if (custom != ctx.pipelines->custom.end() && layer) {
          const auto texture = [&](TextureId id) {
            SDL_GPUTexture* tex = id == TextureId::Invalid ? nullptr : textureFor(id);
            return tex ? tex : fallbackWhite_;
          };
          const SDL_GPUTextureSamplerBinding bindings[3]{{layer, sampler_},
                                                         {texture(l.fx.shaderTextures[0]), sampler_},
                                                         {texture(l.fx.shaderTextures[1]), sampler_}};
          wb::detail::CustomUniforms cu;
          wb::detail::customUniforms(l, ctx.output, ctx.whiteScale, cu);
          bind(custom->second);
          SDL_SetGPUScissor(rp, &scissor);
          SDL_BindGPUFragmentSamplers(rp, 0, bindings, 3);
          boundTex = nullptr;
          SDL_PushGPUFragmentUniformData(cmd, 0, &cu, sizeof cu);
          SDL_DrawGPUIndexedPrimitives(rp, d.indexCount, 1, static_cast<Uint32>(p.firstIndex + d.indexOffset),
                                       static_cast<Sint32>(p.firstVertex), 0);
          if (!ctx.capture && !fe.plan.layerNeedsRender[i]) ++stats_.layerCacheHits;
          continue;
        }
      }
      wb::detail::LayerUniforms u;
      wb::detail::layerUniforms(l, ctx.output, ctx.whiteScale, u);
      SDL_GPUTextureSamplerBinding bindings[3]{{fallbackWhite_, sampler_}, {fallbackWhite_, sampler_},
                                               {fallbackWhite_, sampler_}};
      if (isBackdrop(l)) {
        SDL_GPUTexture* backdrop = poolTexture(fe.slots[i][kSlotBackdrop]);
        if (!backdrop) continue;
        bindings[2].texture = backdrop;
      } else {
        SDL_GPUTexture* layer = poolTexture(slotRef(fe, list, i, kSlotLayer));
        if (!layer) continue;
        bindings[0].texture = layer;
        SDL_GPUTexture* spread = l.fx.spread == 0xff ? nullptr : poolTexture(slotRef(fe, list, i, spreadResultSlot(l)));
        if (spread) bindings[1].texture = spread;
        else u.spreadKind = -1;  // no spread result: draw the content alone
      }
      bind(ctx.pipelines->layer);
      SDL_SetGPUScissor(rp, &scissor);
      SDL_BindGPUFragmentSamplers(rp, 0, bindings, 3);
      boundTex = nullptr;
      SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof u);
      SDL_DrawGPUIndexedPrimitives(rp, d.indexCount, 1, static_cast<Uint32>(p.firstIndex + d.indexOffset),
                                   static_cast<Sint32>(p.firstVertex), 0);
      if (!ctx.capture && !isBackdrop(l) && !fe.plan.layerNeedsRender[i]) ++stats_.layerCacheHits;
      continue;
    }

    bind(ctx.pipelines->ui);
    SDL_SetGPUScissor(rp, &scissor);
    SDL_GPUTexture* tex = textureFor(d.texture);
    if (!tex) tex = fallbackWhite_;  // planDraws only names unregistered textures for kWhiteTexture
    SDL_GPUSampler* smp = samplerFor(d.filter);
    if (tex != boundTex || smp != boundSampler) {
      const SDL_GPUTextureSamplerBinding binding{tex, smp};
      SDL_BindGPUFragmentSamplers(rp, 0, &binding, 1);
      boundTex = tex;
      boundSampler = smp;
    }
    if (ctx.output == static_cast<OutputMode>(d.uniforms.output)) {
      SDL_PushGPUFragmentUniformData(cmd, 0, &d.uniforms, sizeof d.uniforms);
    } else {
      FragmentUniforms u = d.uniforms;  // offscreen: layer textures hold encoded colour
      u.output = static_cast<std::int32_t>(ctx.output);
      SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof u);
    }
    SDL_DrawGPUIndexedPrimitives(rp, d.indexCount, 1, static_cast<Uint32>(p.firstIndex + d.indexOffset),
                                 static_cast<Sint32>(p.firstVertex), 0);
  }
}

}  // namespace wb::sdl3::detail
