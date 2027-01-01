#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <vector>

#include <SDL3/SDL_gpu.h>

#include "draw_plan.hpp"
#include "widgetbox/detail/effect_plan.hpp"
#include "widgetbox/backend.hpp"
#include "widgetbox/sdl3.hpp"

namespace wb::sdl3::detail {

// The offscreen layer and scratch texture format (R19): premultiplied, sRGB-encoded colour in
// half floats, so a layer composited 1:1 matches the plain drawing within 1 per channel.
inline constexpr SDL_GPUTextureFormat kLayerFormat = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
inline constexpr std::size_t kLayerTexelBytes = 8;  // one kLayerFormat texel

class SceneHost;

// A window's size in whole pixels, as its offscreen textures and scene image are made; at most
// 65536 a side, 0 for a size that is not positive or not a number.
struct PixelExtent {
  std::uint32_t w, h;
};
PixelExtent pixelExtent(Size pixels);

// The device-level half of the renderer, shared by the owning and borrowing front-ends: GPU
// textures, the staged uploads, the vertex/index/transfer buffers, the pipelines (one per
// target format) and the recording of a frame into a caller's command buffer.
class GpuCore {
public:
  // Null (with SDL_SetError) if the device is null, supports no embedded shader format, or a
  // shader, either sampler (linear and nearest, counted in Stats::samplersCreated) or the
  // layer-format (kLayerFormat) pipelines cannot be created, or the device cannot render to and
  // sample kLayerFormat.
  static std::unique_ptr<GpuCore> create(SDL_GPUDevice* device);
  ~GpuCore();
  GpuCore(const GpuCore&) = delete;
  GpuCore& operator=(const GpuCore&) = delete;

  SDL_GPUDevice* device() const { return device_; }

  // Mirror RendererBackend. Uploads are staged and land in the next record(). Each call bumps the
  // id's generation (destroyTexture forgets it), so cached layers that sample it re-render.
  void createTexture(TextureId, const TextureDesc&, std::span<const std::byte> pixels);
  void updateTexture(TextureId, int x, int y, int w, int h, std::span<const std::byte> pixels);
  void destroyTexture(TextureId);
  std::size_t textureCount() const { return textures_.size(); }
  bool hasTexture(TextureId id) const { return textures_.contains(id); }
  // Binds a host texture under `id` (never released here), replacing and releasing a texture
  // this core created under `id` and dropping its queued uploads. Null unbinds. destroyTexture
  // and createTexture on the id unbind it too.
  void setExternal(TextureId id, SDL_GPUTexture* texture);
  bool hasExternal(TextureId id) const { return externals_.contains(id); }
  // Successful SDL_CreateGPUTexture calls made by createTexture (not the fallback white texture).
  std::uint64_t texturesCreated() const { return texturesCreated_; }

  // Creates the ui, layer and blur pipelines for `format` unless they exist, and each custom
  // shader's (counted in Stats::pipelinesCreated). False, with SDL_SetError, for a format that is
  // not a colour target. A custom shader whose pipeline cannot be made for a format composites
  // plainly on targets of that format.
  bool preparePipelines(SDL_GPUTextureFormat format) { return pipelinesFor(format) != nullptr; }

  // Custom shaders (Renderer::registerShader). Creates `id`'s fragment shader from `desc` in the
  // device's format and its pipeline for every format that has pipelines (the layer format
  // included). False, with the reason in `error` and nothing kept, when `id` is Invalid or
  // already registered, the format's bytes are empty or not a fragment shader, or SDL fails.
  bool registerShader(ShaderId id, const CustomShaderDesc& desc, std::string& error);
  // Releases `id`'s shader and pipelines (SDL defers that while command buffers use them).
  void releaseShader(ShaderId id);
  bool hasShader(ShaderId id) const { return customShaders_.contains(id); }
  const Renderer::Stats& stats() const { return stats_; }
  // Layers and captures wider or taller than this degrade to plain content (tests).
  void setLayerExtentLimit(int px) { extentLimit_ = px; }
  void injectPipelineFailures(std::uint32_t n, std::uint32_t after) {
    pipelineFailures_ = n;
    pipelineFailuresAfter_ = after;
  }
  void injectEffectPassFailures(std::uint32_t n, std::uint32_t after) {
    passFailures_ = n;
    passFailuresAfter_ = after;
  }

  // Releases every layer-cache entry and every pool texture no frame being planned holds, whatever
  // its age (Renderer::trimMemory; host thread, between frames), and returns their bytes. SDL
  // defers each release while a submitted command buffer still uses the texture. The next frame
  // renders its layers again.
  std::size_t trimMemory() { return releaseIdle(true); }

  // Plans the frames' effects and creates the offscreen textures they need in the pool, as the
  // next record() of the same frames will (each frame's size is its pixelSize). Nothing is
  // recorded.
  void prepareEffects(std::span<const FrameOutput> frames);

  // Records the staged uploads and every frame that has a target into `cmd`: one copy pass,
  // then, per frame, its offscreen effect passes (layers, spreads, backdrop captures) and one
  // render pass into its target. Frames whose target is null or has no texture are skipped.
  // A clearing target is always cleared, even when its geometry cannot be recorded (zero size,
  // no pipeline, buffer or vertex-count failure). No pass may be open on `cmd`.
  // With `scenes` (an owning Renderer's) the order is: the copy pass, the world screens
  // with their effects, the scenes' `record` calls, then the other frames, each over its scene
  // image. A `record` may call back into this object (Scene in sdl3.hpp says what it may do).
  void record(SDL_GPUCommandBuffer* cmd, std::span<const FrameOutput> frames,
              const std::function<const RenderTarget*(WindowId)>& targetOf, SceneHost* scenes = nullptr);

private:
  struct Texture {
    TextureDesc desc;
    SDL_GPUTexture* gpu;
    bool uploaded = false;  // its first pixels were recorded: not drawn before
  };
  struct Buffer {
    SDL_GPUBuffer* buffer = nullptr;
    std::uint32_t capacity = 0;
  };
  // The pipelines of one target format: ui.frag, layer.frag and blur.frag, all with ui.vert, and
  // each custom shader's.
  struct Pipelines {
    SDL_GPUGraphicsPipeline* ui = nullptr;
    SDL_GPUGraphicsPipeline* layer = nullptr;
    SDL_GPUGraphicsPipeline* blur = nullptr;
    std::map<ShaderId, SDL_GPUGraphicsPipeline*> custom;
  };

  // --- Effects (effects.cpp) ---
  // A pooled kLayerFormat colour-target-and-sampled texture of an exact size. `tex` is null for a
  // released slot (reused by the next creation, so indices into pool_ stay valid).
  struct PoolTexture {
    SDL_GPUTexture* tex = nullptr;
    int w = 0, h = 0;
    std::uint64_t lastUsed = 0;  // frame_ when last used
    bool inUse = false;          // held by a cache entry or by the frame being planned
  };
  // A cached layer: its texture (slot 0) and spread result (pool indices, -1 for none) and what
  // they hold (`state`: default when nothing valid).
  struct CacheEntry {
    int layerTex = -1, spreadTex = -1;
    wb::detail::LayerCacheState state{};
    std::uint64_t lastUsed = 0;  // frame_
    std::uint64_t claim = 0;     // the planning run (stamp_) that claimed it
  };
  struct CacheKey {
    WindowId window;
    std::uint64_t key;
    friend auto operator<=>(const CacheKey&, const CacheKey&) = default;
  };
  // One frame's (window's) effects for one record() or prepareEffects(), per DrawList::layers
  // index. Reused from frame to frame so planning allocates only to grow.
  struct FrameEffects {
    wb::detail::EffectPlan plan;
    std::vector<wb::detail::LayerCacheState> cached;
    std::vector<std::uint64_t> textureKeys;     // per layer, wb::detail::layerTextureKeys
    std::vector<CacheEntry*> entries;           // the claimed cache entry, or null (not cached)
    std::vector<std::array<int, 4>> slots;      // per-frame pool textures by slot, -1 for none
    std::vector<std::uint8_t> flags;            // kVolatile, kDegraded
    std::vector<std::uint32_t> compositeCmd;    // the command index of each entry's composite
    std::vector<std::uint16_t> passOf;          // the pass each layer's content draws in
    std::vector<std::array<std::uint32_t, 2>> range;  // [first, last) planned draws of a subtree
    std::vector<std::uint32_t> capture;         // captureCommands scratch
    bool active = false;                        // the list has layers and they are planned
    // A layer is degraded because a texture or a pass could not be had, which may work the next
    // time (not because it is too large).
    bool failed = false;
  };
  // How one render pass draws: its format's pipelines, output, and the target's rect in the
  // draw list's (window) pixels.
  struct PassContext {
    const Pipelines* pipelines;
    OutputMode output;
    float whiteScale;  // what white is written as with LinearScaled
    int x, y, w, h;
    // A capture: the backdrop entry it captures for (its draws come from FrameEffects::capture).
    bool capture = false;
    std::size_t backdrop = 0;
  };

  // One render pass of record() (a targeted frame), reused frame to frame.
  struct Pass {
    const RenderTarget* target;
    const DrawList* list;
    const Pipelines* pipelines;
    std::span<const PlannedDraw> draws;  // into plans_[index in passes_]
    std::uint64_t firstIndex, firstVertex;
    WindowId window{};
    // What lies behind the window's content (null for none), for its backdrop captures, and the
    // quad that shows it 1:1 in window pixels (extra geometry).
    SDL_GPUTexture* scene = nullptr;
    std::uint64_t sceneVertex = 0;
    bool ownScene = false;  // the renderer's scene image: drawn into the window too, over black
  };

  explicit GpuCore(SDL_GPUDevice* device) : device_(device) {}
  void clearOnly(SDL_GPUCommandBuffer*, std::span<const FrameOutput>,
                 const std::function<const RenderTarget*(WindowId)>&, const SceneHost* scenes);
  // Records passes_[k]: its effect passes, then its render pass. False when that cannot begin.
  bool recordPass(SDL_GPUCommandBuffer* cmd, std::size_t k);
  // Draws `p`'s scene image into the open pass `rp`, whose format's ui pipeline is `ui` and whose
  // target shows the window pixels `view` (x, y, w, h).
  void drawScene(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const Pass& p, SDL_GPUGraphicsPipeline* ui,
                 const IRect& view, OutputMode output, float whiteScale);
  const Pipelines* pipelinesFor(SDL_GPUTextureFormat);
  // A graphics pipeline of ui.vert and `fragment` for `format` (premultiplied source-over), or
  // null (SDL_GetError() says why). Counted in Stats::pipelinesCreated.
  SDL_GPUGraphicsPipeline* makePipeline(SDL_GPUTextureFormat format, SDL_GPUShader* fragment);
  bool reserve(Buffer&, SDL_GPUBufferUsageFlags, std::uint64_t bytes);
  bool reserveTransfer(std::uint64_t bytes);
  // The texture to draw for an id: null when it is unknown or has no pixels yet.
  SDL_GPUTexture* textureFor(TextureId) const;
  SDL_GPUSampler* samplerFor(TextureFilter f) const {
    return f == TextureFilter::Nearest ? nearestSampler_ : sampler_;
  }

  // Plans `list`'s effects for a target of tw x th in `fe` and acquires every texture its passes
  // need (creating pool textures on a miss); degrades layers whose texture cannot be had.
  void planFrameEffects(FrameEffects& fe, const DrawList& list, WindowId window, int tw, int th);
  int acquire(int w, int h);  // a free pool texture of w x h (created on a miss), or -1
  void release(int index);
  int& slotRef(FrameEffects&, const DrawList&, std::size_t layer, std::uint8_t slot);
  bool ensureSlot(FrameEffects&, const DrawList&, std::size_t layer, std::uint8_t slot, int w, int h);
  void endPlanning(FrameEffects&);  // releases the frame's scratch textures to the pool
  void evict() { releaseIdle(false); }  // ages out cache entries and pool textures unused for 120 frames
  // Releases the cache entries and free pool textures unused for more than 120 frames, or every
  // one when `all`; returns the released textures' bytes.
  std::size_t releaseIdle(bool all);
  // Records `p`'s effect passes in plan order (before its own render pass).
  void recordEffects(SDL_GPUCommandBuffer* cmd, const Pass& p, FrameEffects& fe);
  // Computes fe.passOf and fe.range for p's planned draws (after planning, before recording).
  void assignDraws(FrameEffects& fe, const Pass& p);
  // Computes fe.passOf from the layers' kDegraded flags (again when recording degrades one).
  static void routePasses(FrameEffects& fe, const DrawList& list);
  // Draws p.draws[i] for i in [first, last) that belong to pass `passId` (0: the window,
  // otherwise layer index + 1), or with ctx.capture those the capture replays, into the open
  // render pass `rp`.
  void drawRange(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const PassContext& ctx, const Pass& p,
                 FrameEffects& fe, std::uint32_t first, std::uint32_t last, std::uint16_t passId);
  // Draws the unit quad (the first extra vertices) with whatever pipeline is bound.
  void drawUnitQuad(SDL_GPURenderPass* rp);
  SDL_GPUTexture* poolTexture(int index) const {
    return index >= 0 && static_cast<std::size_t>(index) < pool_.size() ? pool_[static_cast<std::size_t>(index)].tex
                                                                         : nullptr;
  }

  SDL_GPUDevice* device_;
  SDL_GPUShader* vertexShader_ = nullptr;
  SDL_GPUShader* fragmentShader_ = nullptr;
  SDL_GPUShader* layerShader_ = nullptr;
  SDL_GPUShader* blurShader_ = nullptr;
  SDL_GPUSampler* sampler_ = nullptr;         // linear, clamp to edge
  SDL_GPUSampler* nearestSampler_ = nullptr;  // nearest, clamp to edge (DrawCmd::filter)
  // Bound when a draw names kWhiteTexture and the host never registered it, and for the unused
  // samplers of layer.frag.
  SDL_GPUTexture* fallbackWhite_ = nullptr;
  bool fallbackUploaded_ = false;
  std::map<SDL_GPUTextureFormat, Pipelines> pipelines_;
  // Formats whose built-in pipelines could not be made (or that are no colour target): refused
  // from then on, never tried again every frame.
  std::set<SDL_GPUTextureFormat> failedFormats_;
  std::map<ShaderId, SDL_GPUShader*> customShaders_;  // registered custom fragment shaders
  std::map<TextureId, Texture> textures_;
  std::map<TextureId, SDL_GPUTexture*> externals_;  // host textures, sampled as RGBA8, never released
  UploadQueue uploads_;
  // One plan per render pass of record(), reused frame to frame so planning does not allocate
  // once the vectors have grown. Inner vectors move with their buffers when this one grows.
  std::vector<std::vector<PlannedDraw>> plans_;
  std::vector<FrameEffects> effects_;  // parallel to plans_
  std::vector<Pass> passes_;
  std::vector<std::uint64_t> uploadOffsets_;
  std::vector<Vertex> extraVertices_;  // the unit quad, then one scene quad per pass that has one
  std::uint64_t extraVertexBase_ = 0, extraIndexBase_ = 0;  // where they start in this record()
  const Pipelines* layerPipelines_ = nullptr;  // kLayerFormat's: offscreen passes
  Buffer vertices_, indices_;
  SDL_GPUTransferBuffer* transfer_ = nullptr;
  std::uint32_t transferCapacity_ = 0;
  std::uint64_t texturesCreated_ = 0;

  std::vector<PoolTexture> pool_;
  std::map<CacheKey, CacheEntry> cache_;
  // Per texture id: bumped by create, update and external binds, forgotten by destroy and unbind
  // (planFrameEffects keys each cached layer on the textures it samples).
  wb::detail::TextureGenerations generations_;
  std::uint64_t frame_ = 0;       // record() calls
  std::uint64_t stamp_ = 0;       // planning runs
  int extentLimit_ = kMaxLayerExtent;
  std::uint32_t passFailures_ = 0, passFailuresAfter_ = 0;  // injectEffectPassFailures
  std::uint32_t pipelineFailures_ = 0, pipelineFailuresAfter_ = 0;  // injectPipelineFailures
  Renderer::Stats stats_{};
};

}  // namespace wb::sdl3::detail
