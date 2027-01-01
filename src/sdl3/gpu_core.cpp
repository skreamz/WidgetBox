#include "gpu_core.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL_log.h>

#include "scene.hpp"
#include "shaders.hpp"

namespace wb::sdl3::detail {

static_assert(sizeof(Vertex) == 20 && offsetof(Vertex, uv) == 8 && offsetof(Vertex, color) == 16,
              "the pipeline's vertex layout assumes {float2 pos, float2 uv, ubyte4 color}");

namespace {

// Every staged block (texture rows, vertices, indices) starts at a multiple of this.
constexpr std::uint64_t kTransferAlign = 16;
constexpr std::uint32_t kMinBufferBytes = 4096;

std::uint64_t alignUp(std::uint64_t v) { return (v + kTransferAlign - 1) / kTransferAlign * kTransferAlign; }

SDL_GPUShader* makeShader(SDL_GPUDevice* device, const ShaderBlob& blob, SDL_GPUShaderStage stage,
                          Uint32 samplers) {
  SDL_GPUShaderCreateInfo info{};
  info.code = blob.code.data();
  info.code_size = blob.code.size();
  info.entrypoint = blob.entry;
  info.format = blob.format;
  info.stage = stage;
  info.num_samplers = samplers;
  info.num_uniform_buffers = 1;
  return SDL_CreateGPUShader(device, &info);
}

SDL_GPUTextureFormat gpuFormat(PixelFormat f) {
  return f == PixelFormat::R8 ? SDL_GPU_TEXTUREFORMAT_R8_UNORM : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

std::uint64_t pixelBytes(const TextureDesc& d) {
  return std::uint64_t(d.width) * std::uint64_t(d.height) * std::uint64_t(bytesPerPixel(d.format));
}

// Indices past the vertex array would make the GPU read outside the vertex buffer.
bool indicesInRange(const DrawList& dl) {
  const std::size_t n = dl.vertices.size();
  return std::ranges::all_of(dl.indices, [n](std::uint32_t i) { return i < n; });
}

int toInt(std::uint32_t v) { return static_cast<int>(std::min<std::uint32_t>(v, INT_MAX)); }

// At least `needed` (<= 4 GiB), doubling the current capacity to amortize growth.
std::uint32_t grownCapacity(std::uint64_t needed, std::uint32_t current) {
  const std::uint64_t want = std::max<std::uint64_t>({needed, 2ull * current, kMinBufferBytes});
  return static_cast<std::uint32_t>(std::min<std::uint64_t>(want, UINT32_MAX));
}

}  // namespace

PixelExtent pixelExtent(Size pixels) {
  const auto side = [](float v) {
    return v > 0.f ? static_cast<std::uint32_t>(std::lround(std::min(v, 65536.f))) : 0u;  // NaN: 0
  };
  return {side(pixels.w), side(pixels.h)};
}

std::unique_ptr<GpuCore> GpuCore::create(SDL_GPUDevice* device) {
  if (!device) {
    SDL_SetError("wb::sdl3: no SDL_GPUDevice");
    return nullptr;
  }
  const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
  const auto vs = shaderBlob(ShaderStage::Vertex, formats);
  const auto fs = shaderBlob(ShaderStage::Fragment, formats);
  const auto ls = shaderBlob(ShaderStage::LayerFragment, formats);
  const auto bs = shaderBlob(ShaderStage::BlurFragment, formats);
  if (!vs || !fs || !ls || !bs) {
    SDL_SetError("wb::sdl3: the GPU device supports none of the SPIR-V, DXIL and MSL shader formats");
    return nullptr;
  }

  std::unique_ptr<GpuCore> core(new GpuCore(device));
  core->vertexShader_ = makeShader(device, *vs, SDL_GPU_SHADERSTAGE_VERTEX, 0);
  if (!core->vertexShader_) return nullptr;
  core->fragmentShader_ = makeShader(device, *fs, SDL_GPU_SHADERSTAGE_FRAGMENT, 1);
  if (!core->fragmentShader_) return nullptr;
  // layer.frag: the layer, the spread and the backdrop; blur.frag: its source.
  core->layerShader_ = makeShader(device, *ls, SDL_GPU_SHADERSTAGE_FRAGMENT, 3);
  if (!core->layerShader_) return nullptr;
  core->blurShader_ = makeShader(device, *bs, SDL_GPU_SHADERSTAGE_FRAGMENT, 1);
  if (!core->blurShader_) return nullptr;

  SDL_GPUSamplerCreateInfo si{};
  si.min_filter = SDL_GPU_FILTER_LINEAR;
  si.mag_filter = SDL_GPU_FILTER_LINEAR;
  si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
  si.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  si.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  core->sampler_ = SDL_CreateGPUSampler(device, &si);
  if (!core->sampler_) return nullptr;
  ++core->stats_.samplersCreated;
  // The nearest sampler with it (DrawCmd::filter), never inside a frame.
  si.min_filter = SDL_GPU_FILTER_NEAREST;
  si.mag_filter = SDL_GPU_FILTER_NEAREST;
  core->nearestSampler_ = SDL_CreateGPUSampler(device, &si);
  if (!core->nearestSampler_) return nullptr;
  ++core->stats_.samplersCreated;

  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
  ti.width = 1;
  ti.height = 1;
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  core->fallbackWhite_ = SDL_CreateGPUTexture(device, &ti);
  if (!core->fallbackWhite_) return nullptr;
  // The offscreen layer format's pipelines, with the renderer (never inside a frame).
  // Layer textures are float (R19): stacked translucent content is not rounded to 8 bits twice.
  if (!SDL_GPUTextureSupportsFormat(device, kLayerFormat, SDL_GPU_TEXTURETYPE_2D,
                                    SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER)) {
    SDL_SetError("wb::sdl3: the device cannot render to and sample R16G16B16A16_FLOAT (the layer format)");
    return nullptr;
  }
  core->layerPipelines_ = core->pipelinesFor(kLayerFormat);
  if (!core->layerPipelines_) return nullptr;
  return core;
}

GpuCore::~GpuCore() {
  for (auto& [id, tex] : textures_) SDL_ReleaseGPUTexture(device_, tex.gpu);
  for (PoolTexture& t : pool_)
    if (t.tex) SDL_ReleaseGPUTexture(device_, t.tex);
  for (auto& [fmt, set] : pipelines_) {
    for (SDL_GPUGraphicsPipeline* pipeline : {set.ui, set.layer, set.blur})
      if (pipeline) SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
    for (auto& [id, pipeline] : set.custom) SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
  }
  for (auto& [id, shader] : customShaders_) SDL_ReleaseGPUShader(device_, shader);
  if (vertices_.buffer) SDL_ReleaseGPUBuffer(device_, vertices_.buffer);
  if (indices_.buffer) SDL_ReleaseGPUBuffer(device_, indices_.buffer);
  if (transfer_) SDL_ReleaseGPUTransferBuffer(device_, transfer_);
  if (fallbackWhite_) SDL_ReleaseGPUTexture(device_, fallbackWhite_);
  if (sampler_) SDL_ReleaseGPUSampler(device_, sampler_);
  if (nearestSampler_) SDL_ReleaseGPUSampler(device_, nearestSampler_);
  if (blurShader_) SDL_ReleaseGPUShader(device_, blurShader_);
  if (layerShader_) SDL_ReleaseGPUShader(device_, layerShader_);
  if (fragmentShader_) SDL_ReleaseGPUShader(device_, fragmentShader_);
  if (vertexShader_) SDL_ReleaseGPUShader(device_, vertexShader_);
}

void GpuCore::createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) {
  destroyTexture(id);  // a re-create replaces the texture and drops its queued uploads
  if (id == TextureId::Invalid || desc.width <= 0 || desc.height <= 0 ||
      pixels.size() != pixelBytes(desc)) {
    SDL_SetError("wb::sdl3: invalid texture id, size or pixel data");
    return;
  }
  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = gpuFormat(desc.format);
  ti.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
  ti.width = static_cast<Uint32>(desc.width);
  ti.height = static_cast<Uint32>(desc.height);
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  SDL_GPUTexture* gpu = SDL_CreateGPUTexture(device_, &ti);
  if (!gpu) return;  // SDL_GetError() says why
  ++texturesCreated_;
  textures_.emplace(id, Texture{desc, gpu});
  uploads_.add(id, desc, 0, 0, desc.width, desc.height, pixels);
  generations_.bump(id);
}

void GpuCore::updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) {
  const auto it = textures_.find(id);
  if (it == textures_.end()) return;
  if (!uploads_.add(id, it->second.desc, x, y, w, h, pixels)) {
    SDL_SetError("wb::sdl3: texture update region or pixel data out of range");
    return;
  }
  generations_.bump(id);  // the cached layers that sample it re-render
}

void GpuCore::destroyTexture(TextureId id) {
  // Generation 0, which no bump gives: a cached layer that sampled the id re-renders.
  generations_.forget(id);
  externals_.erase(id);
  uploads_.forget(id);
  const auto it = textures_.find(id);
  if (it == textures_.end()) return;
  SDL_ReleaseGPUTexture(device_, it->second.gpu);  // deferred by SDL while a command buffer uses it
  textures_.erase(it);
}

void GpuCore::setExternal(TextureId id, SDL_GPUTexture* texture) {
  if (!texture) {
    // Only unbinds (a texture created under the id stays); the id's samplers re-render.
    if (externals_.erase(id)) generations_.forget(id);
    return;
  }
  destroyTexture(id);  // replaces a texture or binding under the id, and forgets its generation
  externals_[id] = texture;
  // A layer sampling it is never cached (R18); the bump re-renders any that sampled the id before.
  generations_.bump(id);
  generations_.setExternal(id, true);
}

SDL_GPUTexture* GpuCore::textureFor(TextureId id) const {
  if (const auto it = textures_.find(id); it != textures_.end())
    return it->second.uploaded ? it->second.gpu : nullptr;
  const auto ext = externals_.find(id);
  return ext == externals_.end() ? nullptr : ext->second;
}

SDL_GPUGraphicsPipeline* GpuCore::makePipeline(SDL_GPUTextureFormat format, SDL_GPUShader* fragment) {
  // Premultiplied source-over for every stage: offscreen passes clear their target first, so a
  // blur's single full-target quad writes its result unchanged.
  SDL_GPUColorTargetDescription color{};
  color.format = format;
  color.blend_state.enable_blend = true;
  color.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
  color.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
  color.blend_state.color_blend_op = SDL_GPU_BLENDOP_ADD;
  color.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
  color.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
  color.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;

  const SDL_GPUVertexBufferDescription buffer{0, sizeof(Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
  const SDL_GPUVertexAttribute attributes[]{
      {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, pos)},
      {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, uv)},
      {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, offsetof(Vertex, color)},
  };

  SDL_GPUGraphicsPipelineCreateInfo info{};
  info.vertex_shader = vertexShader_;
  info.fragment_shader = fragment;
  info.vertex_input_state.vertex_buffer_descriptions = &buffer;
  info.vertex_input_state.num_vertex_buffers = 1;
  info.vertex_input_state.vertex_attributes = attributes;
  info.vertex_input_state.num_vertex_attributes = 3;
  info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
  info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
  info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
  // Depth clipping on, the GPU's usual behaviour: the device is created without depth clamping
  // (gpuDeviceProperties), and SDL then requires it. The 2D draws have no depth to clip.
  info.rasterizer_state.enable_depth_clip = true;
  info.target_info.color_target_descriptions = &color;
  info.target_info.num_color_targets = 1;
  if (pipelineFailuresAfter_ > 0) {
    --pipelineFailuresAfter_;
  } else if (pipelineFailures_ > 0) {
    --pipelineFailures_;
    SDL_SetError("wb::sdl3: injected pipeline failure");
    return nullptr;
  }
  SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
  if (pipeline) ++stats_.pipelinesCreated;
  return pipeline;
}

const GpuCore::Pipelines* GpuCore::pipelinesFor(SDL_GPUTextureFormat format) {
  if (const auto it = pipelines_.find(format); it != pipelines_.end()) return &it->second;
  if (failedFormats_.contains(format)) {
    SDL_SetError("wb::sdl3: render target format %d has no pipelines (creating them failed)",
                 static_cast<int>(format));
    return nullptr;
  }
  if (format == SDL_GPU_TEXTUREFORMAT_INVALID ||
      !SDL_GPUTextureSupportsFormat(device_, format, SDL_GPU_TEXTURETYPE_2D,
                                    SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)) {
    SDL_SetError("wb::sdl3: render target format %d is not a supported colour target",
                 static_cast<int>(format));
    failedFormats_.insert(format);
    return nullptr;
  }
  Pipelines set;
  for (auto [slot, shader] : {std::pair{&set.ui, fragmentShader_}, std::pair{&set.layer, layerShader_},
                              std::pair{&set.blur, blurShader_}}) {
    *slot = makePipeline(format, shader);
    if (!*slot) {
      for (SDL_GPUGraphicsPipeline* p : {set.ui, set.layer, set.blur})
        if (p) SDL_ReleaseGPUGraphicsPipeline(device_, p);
      failedFormats_.insert(format);  // refused from now on, not tried again every frame
      return nullptr;  // SDL_GetError() says why
    }
  }
  // The custom shaders' too; one that fails composites plainly on this format, said once here
  // (the format's pipelines are made once).
  for (const auto& [id, shader] : customShaders_) {
    if (SDL_GPUGraphicsPipeline* p = makePipeline(format, shader)) {
      set.custom.emplace(id, p);
      continue;
    }
    SDL_LogError(SDL_LOG_CATEGORY_GPU,
                 "wb::sdl3: custom shader %u: creating its pipeline for texture format %d failed, so its "
                 "layers composite plainly on that format: %s",
                 static_cast<unsigned>(id), static_cast<int>(format), SDL_GetError());
  }
  return &pipelines_.emplace(format, std::move(set)).first->second;
}

bool GpuCore::registerShader(ShaderId id, const CustomShaderDesc& desc, std::string& error) {
  if (id == ShaderId::Invalid) {
    error = "wb::sdl3: registerShader: ShaderId::Invalid";
    return false;
  }
  if (customShaders_.contains(id)) {
    error = "wb::sdl3: registerShader: shader id " + std::to_string(static_cast<std::uint32_t>(id)) +
            " is already registered";
    return false;
  }
  // The format the built-in shaders use: SPIR-V, else DXIL, else MSL.
  const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device_);
  std::span<const std::byte> code;
  const char* entry = "main";
  const char* name = "";
  SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_INVALID;
  if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
    code = desc.spirv;
    name = "SPIR-V";
    format = SDL_GPU_SHADERFORMAT_SPIRV;
  } else if (formats & SDL_GPU_SHADERFORMAT_DXIL) {
    code = desc.dxil;
    name = "DXIL";
    format = SDL_GPU_SHADERFORMAT_DXIL;
  } else if (formats & SDL_GPU_SHADERFORMAT_MSL) {
    code = desc.msl;
    entry = desc.mslEntry ? desc.mslEntry : "main0";
    name = "MSL";
    format = SDL_GPU_SHADERFORMAT_MSL;
  }
  if (format == SDL_GPU_SHADERFORMAT_INVALID) {
    error = "wb::sdl3: registerShader: the device takes none of SPIR-V, DXIL and MSL";
    return false;
  }
  if (code.empty()) {
    error = std::string("wb::sdl3: registerShader: the device takes ") + name + ", and the shader's " + name +
            " bytes are empty";
    return false;
  }
  std::vector<std::byte> text;  // MSL with a NUL terminator, as for the built-in blobs
  if (format == SDL_GPU_SHADERFORMAT_SPIRV) {
    // Whole words only (code is not empty here), checked before copying them.
    std::vector<std::uint32_t> words;
    if (code.size() % 4 == 0) {
      words.resize(code.size() / 4);
      std::memcpy(words.data(), code.data(), code.size());
    }
    if (words.empty() || !wb::detail::isFragmentSpirv(words)) {
      error = "wb::sdl3: registerShader: the SPIR-V is not a fragment shader with an entry point \"main\"";
      return false;
    }
  } else if (format == SDL_GPU_SHADERFORMAT_MSL) {
    text.assign(code.begin(), code.end());
    text.push_back(std::byte{0});
    code = std::span<const std::byte>(text.data(), text.size() - 1);
  }
  SDL_GPUShaderCreateInfo info{};
  info.code = reinterpret_cast<const Uint8*>(code.data());
  info.code_size = code.size();
  info.entrypoint = entry;
  info.format = format;
  info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
  info.num_samplers = 3;  // the layer, textures[0] and textures[1]
  info.num_uniform_buffers = 1;
  SDL_GPUShader* shader = SDL_CreateGPUShader(device_, &info);
  if (!shader) {
    error = std::string("wb::sdl3: registerShader: creating the ") + name + " shader failed: " + SDL_GetError();
    return false;
  }
  // Every format's pipeline now, never inside a frame.
  std::vector<std::pair<Pipelines*, SDL_GPUGraphicsPipeline*>> made;
  for (auto& [fmt, set] : pipelines_) {
    SDL_GPUGraphicsPipeline* p = makePipeline(fmt, shader);
    if (!p) {
      error = "wb::sdl3: registerShader: creating its pipeline for texture format " +
              std::to_string(static_cast<int>(fmt)) + " failed: " + SDL_GetError();
      for (auto& [owner, pipeline] : made) SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
      SDL_ReleaseGPUShader(device_, shader);
      return false;
    }
    made.emplace_back(&set, p);
  }
  for (auto& [owner, pipeline] : made) owner->custom.emplace(id, pipeline);
  customShaders_.emplace(id, shader);
  stats_.customShadersLive = customShaders_.size();
  return true;
}

void GpuCore::releaseShader(ShaderId id) {
  const auto it = customShaders_.find(id);
  if (it == customShaders_.end()) return;
  // Deferred by SDL while a command buffer uses them.
  for (auto& [fmt, set] : pipelines_) {
    if (const auto p = set.custom.find(id); p != set.custom.end()) {
      SDL_ReleaseGPUGraphicsPipeline(device_, p->second);
      set.custom.erase(p);
    }
  }
  SDL_ReleaseGPUShader(device_, it->second);
  customShaders_.erase(it);
  stats_.customShadersLive = customShaders_.size();
}

bool GpuCore::reserve(Buffer& b, SDL_GPUBufferUsageFlags usage, std::uint64_t bytes) {
  if (bytes <= b.capacity) return true;
  if (bytes > UINT32_MAX) return SDL_SetError("wb::sdl3: frame geometry exceeds 4 GiB");
  const std::uint32_t capacity = grownCapacity(bytes, b.capacity);
  if (b.buffer) SDL_ReleaseGPUBuffer(device_, b.buffer);  // stays alive for command buffers in flight
  b = {};
  SDL_GPUBufferCreateInfo info{};
  info.usage = usage;
  info.size = capacity;
  b.buffer = SDL_CreateGPUBuffer(device_, &info);
  if (!b.buffer) return false;
  b.capacity = capacity;
  return true;
}

bool GpuCore::reserveTransfer(std::uint64_t bytes) {
  if (bytes <= transferCapacity_) return true;
  if (bytes > UINT32_MAX) return SDL_SetError("wb::sdl3: frame uploads exceed 4 GiB");
  const std::uint32_t capacity = grownCapacity(bytes, transferCapacity_);
  if (transfer_) SDL_ReleaseGPUTransferBuffer(device_, transfer_);
  transferCapacity_ = 0;
  SDL_GPUTransferBufferCreateInfo info{};
  info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  info.size = capacity;
  transfer_ = SDL_CreateGPUTransferBuffer(device_, &info);
  if (!transfer_) return false;
  transferCapacity_ = capacity;
  return true;
}

// Fallback when geometry cannot be recorded: a bare clear pass for every clearing target, so an
// acquired swapchain image is never presented without a render pass.
void GpuCore::clearOnly(SDL_GPUCommandBuffer* cmd, std::span<const FrameOutput> frames,
                        const std::function<const RenderTarget*(WindowId)>& targetOf, const SceneHost* scenes) {
  for (const FrameOutput& frame : frames) {
    if (scenes && scenes->isWorldScreen(frame.window)) continue;  // it keeps its picture, drawn again next frame
    const RenderTarget* t = targetOf ? targetOf(frame.window) : nullptr;
    if (!t || !t->texture || !t->clear) continue;
    SDL_GPUColorTargetInfo color{};
    color.texture = t->texture;
    color.clear_color = t->clearColor;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr)) SDL_EndGPURenderPass(pass);
  }
}

void GpuCore::record(SDL_GPUCommandBuffer* cmd, std::span<const FrameOutput> frames,
                     const std::function<const RenderTarget*(WindowId)>& targetOf, SceneHost* scenes) {
  if (!cmd) return;
  ++frame_;
  // The uploads below land before any pass; the texture calls that queued them bumped their ids'
  // generations, so a cached layer that samples one renders again.

  // 1. Plan every targeted frame (its draws, then its effect passes and their textures) and lay
  // its geometry out in one vertex and one index stream, followed by the extra quads.
  const auto formatOf = [this](TextureId id) -> std::optional<PixelFormat> {
    if (const auto it = textures_.find(id); it != textures_.end()) return it->second.desc.format;
    if (externals_.contains(id)) return PixelFormat::RGBA8;  // drawn in TextureRGBA mode
    return std::nullopt;
  };
  passes_.clear();
  extraVertices_.clear();
  // The unit quad: with VertexUniforms::viewport (1, 1, 0, 0) it covers the whole viewport.
  for (const Vec2 c : {Vec2{0, 0}, Vec2{1, 0}, Vec2{0, 1}, Vec2{1, 1}}) extraVertices_.push_back({c, c, 0xffffffffu});
  bool anyQuads = false;
  std::uint64_t vertexCount = 0, indexCount = 0;
  const auto addPass = [&](const FrameOutput& frame) {
    const RenderTarget* target = targetOf ? targetOf(frame.window) : nullptr;
    if (!target || !target->texture) return;
    Pass pass{target, frame.drawList, nullptr, {}, indexCount, vertexCount, frame.window};
    const std::size_t slot = passes_.size();
    // A pass skipped below leaves its slot to the next one, which replans into it.
    if (plans_.size() <= slot) plans_.resize(slot + 1);
    if (effects_.size() <= slot) effects_.resize(slot + 1);
    FrameEffects& fe = effects_[slot];
    fe.active = false;
    // A zero-size target draws nothing, but a clearing target is still cleared: a swapchain image
    // that was acquired must not be presented without a render pass.
    const bool area = target->width != 0 && target->height != 0;
    if (pass.list && area && indicesInRange(*pass.list)) {
      std::vector<PlannedDraw>& plan = plans_[slot];
      planDraws(*pass.list, toInt(target->width), toInt(target->height),
                outputModeOf(target->format), target->sdrWhiteScale, formatOf, plan,
                !pass.list->layers.empty());
      pass.draws = plan;
    }
    const SceneHost::Image* own = scenes && area ? scenes->sceneImage(frame.window) : nullptr;
    if (!pass.draws.empty() || own) {
      pass.pipelines = pipelinesFor(target->format);  // a format first seen here: counted
      if (!pass.pipelines) {  // not a usable colour target: no geometry, clear only
        pass.draws = {};
        own = nullptr;
      }
    }
    if (pass.draws.empty() && !target->clear) return;
    bool captures = false;
    if (!pass.draws.empty()) {
      vertexCount += pass.list->vertices.size();
      indexCount += pass.list->indices.size();
      if (!pass.list->layers.empty()) {
        planFrameEffects(fe, *pass.list, frame.window, toInt(target->width), toInt(target->height));
        anyQuads = anyQuads || fe.active;
        captures = std::ranges::any_of(fe.plan.passes, [](const wb::detail::EffectPass& e) {
          return e.kind == wb::detail::EffectPass::Kind::Capture;
        });
      }
    }
    if (own || (target->sceneTexture && captures)) {
      // A host's scene image covers the whole target; the renderer's own has the window's size,
      // which a swapchain may not have yet.
      pass.scene = own ? own->texture : target->sceneTexture;
      pass.ownScene = own != nullptr;
      pass.sceneVertex = extraVertices_.size();
      anyQuads = true;
      const float w = static_cast<float>(own ? own->width : target->width);
      const float h = static_cast<float>(own ? own->height : target->height);
      for (const Vec2 c : {Vec2{0, 0}, Vec2{1, 0}, Vec2{0, 1}, Vec2{1, 1}})
        extraVertices_.push_back({{c.x * w, c.y * h}, c, 0xffffffffu});
    }
    passes_.push_back(pass);
  };
  // In the order they are recorded in, which the pooled textures are planned for: a texture that
  // one pass gives back may be the next one's.
  const auto isWorldScreen = [&](const FrameOutput& f) { return scenes && scenes->isWorldScreen(f.window); };
  if (scenes)
    for (const FrameOutput& frame : frames)
      if (isWorldScreen(frame)) addPass(frame);
  const std::size_t worldPasses = passes_.size();
  for (const FrameOutput& frame : frames)
    if (!isWorldScreen(frame)) addPass(frame);
  // The extra quads only when an effect pass, a composite or a scene may draw them.
  if (!anyQuads) extraVertices_.clear();
  extraVertexBase_ = vertexCount;
  extraIndexBase_ = indexCount;
  vertexCount += extraVertices_.size();
  if (anyQuads) indexCount += 6;
  if (vertexCount > INT32_MAX) {  // SDL_DrawGPUIndexedPrimitives takes a signed vertex offset
    SDL_SetError("wb::sdl3: too many vertices in one frame");
    clearOnly(cmd, frames, targetOf, scenes);
    return;
  }

  // 2. Stage uploads first, then the geometry, in one transfer buffer.
  const auto pending = uploads_.pending();
  const bool uploadWhite = !fallbackUploaded_;
  uploadOffsets_.clear();
  std::uint64_t size = 0;
  for (const PendingUpload& u : pending) {
    uploadOffsets_.push_back(size);
    size = alignUp(size + u.pixels.size());
  }
  const std::uint64_t whiteOffset = size;
  if (uploadWhite) size = alignUp(size + 4);
  const std::uint64_t vertexOffset = size, vertexBytes = vertexCount * sizeof(Vertex);
  size = alignUp(size + vertexBytes);
  const std::uint64_t indexOffset = size, indexBytes = indexCount * sizeof(std::uint32_t);
  size += indexBytes;

  if (size > 0) {
    if (!reserveTransfer(size) || (vertexBytes && !reserve(vertices_, SDL_GPU_BUFFERUSAGE_VERTEX, vertexBytes)) ||
        (indexBytes && !reserve(indices_, SDL_GPU_BUFFERUSAGE_INDEX, indexBytes))) {
      clearOnly(cmd, frames, targetOf, scenes);  // no geometry; the uploads stay queued
      return;
    }
    auto* mapped = static_cast<std::byte*>(SDL_MapGPUTransferBuffer(device_, transfer_, true));
    if (!mapped) {
      clearOnly(cmd, frames, targetOf, scenes);
      return;
    }
    for (std::size_t i = 0; i < pending.size(); ++i)
      std::memcpy(mapped + uploadOffsets_[i], pending[i].pixels.data(), pending[i].pixels.size());
    if (uploadWhite) std::memset(mapped + whiteOffset, 0xff, 4);
    for (const Pass& p : passes_) {
      if (p.draws.empty()) continue;
      std::memcpy(mapped + vertexOffset + p.firstVertex * sizeof(Vertex), p.list->vertices.data(),
                  p.list->vertices.size() * sizeof(Vertex));
      std::memcpy(mapped + indexOffset + p.firstIndex * sizeof(std::uint32_t), p.list->indices.data(),
                  p.list->indices.size() * sizeof(std::uint32_t));
    }
    if (anyQuads) {
      std::memcpy(mapped + vertexOffset + extraVertexBase_ * sizeof(Vertex), extraVertices_.data(),
                  extraVertices_.size() * sizeof(Vertex));
      const std::uint32_t quadIndices[6]{0, 1, 2, 2, 1, 3};
      std::memcpy(mapped + indexOffset + extraIndexBase_ * sizeof(std::uint32_t), quadIndices, sizeof quadIndices);
    }
    SDL_UnmapGPUTransferBuffer(device_, transfer_);

    // 3. One copy pass: texture uploads (cycling full replacements), then the buffers (cycled).
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (!copy) {
      clearOnly(cmd, frames, targetOf, scenes);
      return;
    }
    for (std::size_t i = 0; i < pending.size(); ++i) {
      const PendingUpload& u = pending[i];
      SDL_GPUTextureTransferInfo src{};
      src.transfer_buffer = transfer_;
      src.offset = static_cast<Uint32>(uploadOffsets_[i]);
      src.pixels_per_row = static_cast<Uint32>(u.w);
      src.rows_per_layer = static_cast<Uint32>(u.h);
      SDL_GPUTextureRegion dst{};
      if (const auto it = textures_.find(u.id); it != textures_.end()) {
        dst.texture = it->second.gpu;
        it->second.uploaded = true;
      }
      dst.x = static_cast<Uint32>(u.x);
      dst.y = static_cast<Uint32>(u.y);
      dst.w = static_cast<Uint32>(u.w);
      dst.h = static_cast<Uint32>(u.h);
      dst.d = 1;
      if (dst.texture) SDL_UploadToGPUTexture(copy, &src, &dst, u.cycle);
    }
    if (uploadWhite) {
      const SDL_GPUTextureTransferInfo src{transfer_, static_cast<Uint32>(whiteOffset), 1, 1};
      SDL_GPUTextureRegion dst{};
      dst.texture = fallbackWhite_;
      dst.w = dst.h = dst.d = 1;
      SDL_UploadToGPUTexture(copy, &src, &dst, false);
      fallbackUploaded_ = true;
    }
    if (vertexBytes) {
      const SDL_GPUTransferBufferLocation src{transfer_, static_cast<Uint32>(vertexOffset)};
      const SDL_GPUBufferRegion dst{vertices_.buffer, 0, static_cast<Uint32>(vertexBytes)};
      SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    }
    if (indexBytes) {
      const SDL_GPUTransferBufferLocation src{transfer_, static_cast<Uint32>(indexOffset)};
      const SDL_GPUBufferRegion dst{indices_.buffer, 0, static_cast<Uint32>(indexBytes)};
      SDL_UploadToGPUBuffer(copy, &src, &dst, true);
    }
    SDL_EndGPUCopyPass(copy);
    uploads_.clear();
  }

  // 4. The world screens, the scenes that show them, then the windows over their scenes.
  for (std::size_t k = 0; k < worldPasses; ++k)
    if (recordPass(cmd, k))
      scenes->worldScreenDrawn(passes_[k].window, !effects_[k].active || !effects_[k].failed);
  for (std::size_t k = worldPasses; k < passes_.size(); ++k)
    if (passes_[k].ownScene) scenes->recordScene(cmd, passes_[k].window);
  for (std::size_t k = worldPasses; k < passes_.size(); ++k) recordPass(cmd, k);
  evict();
}

bool GpuCore::recordPass(SDL_GPUCommandBuffer* cmd, std::size_t k) {
  const Pass& p = passes_[k];
  FrameEffects& fe = effects_[k];
  if (fe.active) {
    assignDraws(fe, p);
    recordEffects(cmd, p, fe);
  }
  const RenderTarget& t = *p.target;
  SDL_GPUColorTargetInfo color{};
  color.texture = t.texture;
  color.clear_color = t.clearColor;
  color.load_op = t.clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
  color.store_op = SDL_GPU_STOREOP_STORE;
  SDL_GPURenderPass* rp = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
  if (!rp) return false;
  if (!p.draws.empty() || p.ownScene) {
    const SDL_GPUViewport viewport{0, 0, static_cast<float>(t.width), static_cast<float>(t.height), 0, 1};
    SDL_SetGPUViewport(rp, &viewport);
    const SDL_GPUBufferBinding vb{vertices_.buffer, 0};
    SDL_BindGPUVertexBuffers(rp, 0, &vb, 1);
    const SDL_GPUBufferBinding ib{indices_.buffer, 0};
    SDL_BindGPUIndexBuffer(rp, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    const PassContext ctx{p.pipelines, outputModeOf(t.format), wb::detail::usableWhiteScale(t.sdrWhiteScale),
                          0, 0, toInt(t.width), toInt(t.height)};
    if (p.ownScene) drawScene(rp, cmd, p, p.pipelines->ui, {0, 0, ctx.w, ctx.h}, ctx.output, ctx.whiteScale);
    drawRange(rp, cmd, ctx, p, fe, 0, static_cast<std::uint32_t>(p.draws.size()), 0);
  }
  SDL_EndGPURenderPass(rp);
  return true;
}

// On an _SRGB or a float target an own scene with alpha below 1 would come out too dark: ui.frag
// divides by alpha, converts and multiplies by it again, while the scene is to be shown whatever its
// alpha. No window has such a target yet (owning swapchains are SDR and not _SRGB). Once one has, draw
// the scene opaque first, as wb::vulkan does (opaqueUniforms).
void GpuCore::drawScene(SDL_GPURenderPass* rp, SDL_GPUCommandBuffer* cmd, const Pass& p, SDL_GPUGraphicsPipeline* ui,
                        const IRect& view, OutputMode output, float whiteScale) {
  SDL_BindGPUGraphicsPipeline(rp, ui);
  const wb::detail::VertexUniforms vu{.viewport = {static_cast<float>(view.w), static_cast<float>(view.h),
                                                   static_cast<float>(view.x), static_cast<float>(view.y)}};
  SDL_PushGPUVertexUniformData(cmd, 0, &vu, sizeof vu);
  // Texel for pixel: the nearest sampler is exact, also where the rasterizer's uv is not quite.
  const SDL_GPUTextureSamplerBinding binding{p.scene, p.ownScene ? nearestSampler_ : sampler_};
  SDL_BindGPUFragmentSamplers(rp, 0, &binding, 1);
  FragmentUniforms u{};
  u.mode = static_cast<std::int32_t>(FragMode::TextureRGBA);
  u.output = static_cast<std::int32_t>(output);
  u.params[2] = whiteScale;
  SDL_PushGPUFragmentUniformData(cmd, 0, &u, sizeof u);
  SDL_DrawGPUIndexedPrimitives(rp, 6, 1, static_cast<Uint32>(extraIndexBase_),
                               static_cast<Sint32>(extraVertexBase_ + p.sceneVertex), 0);
}

}  // namespace wb::sdl3::detail
