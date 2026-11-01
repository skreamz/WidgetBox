#include "gpu_core.hpp"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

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

std::unique_ptr<GpuCore> GpuCore::create(SDL_GPUDevice* device) {
  if (!device) {
    SDL_SetError("wb::sdl3: no SDL_GPUDevice");
    return nullptr;
  }
  const SDL_GPUShaderFormat formats = SDL_GetGPUShaderFormats(device);
  const auto vs = shaderBlob(ShaderStage::Vertex, formats);
  const auto fs = shaderBlob(ShaderStage::Fragment, formats);
  if (!vs || !fs) {
    SDL_SetError("wb::sdl3: the GPU device supports none of the SPIR-V, DXIL and MSL shader formats");
    return nullptr;
  }

  std::unique_ptr<GpuCore> core(new GpuCore(device));
  core->vertexShader_ = makeShader(device, *vs, SDL_GPU_SHADERSTAGE_VERTEX, 0);
  if (!core->vertexShader_) return nullptr;
  core->fragmentShader_ = makeShader(device, *fs, SDL_GPU_SHADERSTAGE_FRAGMENT, 1);
  if (!core->fragmentShader_) return nullptr;

  SDL_GPUSamplerCreateInfo si{};
  si.min_filter = SDL_GPU_FILTER_LINEAR;
  si.mag_filter = SDL_GPU_FILTER_LINEAR;
  si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
  si.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  si.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  core->sampler_ = SDL_CreateGPUSampler(device, &si);
  if (!core->sampler_) return nullptr;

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
  return core;
}

GpuCore::~GpuCore() {
  for (auto& [id, tex] : textures_) SDL_ReleaseGPUTexture(device_, tex.gpu);
  for (auto& [fmt, pipeline] : pipelines_) SDL_ReleaseGPUGraphicsPipeline(device_, pipeline);
  if (vertices_.buffer) SDL_ReleaseGPUBuffer(device_, vertices_.buffer);
  if (indices_.buffer) SDL_ReleaseGPUBuffer(device_, indices_.buffer);
  if (transfer_) SDL_ReleaseGPUTransferBuffer(device_, transfer_);
  if (fallbackWhite_) SDL_ReleaseGPUTexture(device_, fallbackWhite_);
  if (sampler_) SDL_ReleaseGPUSampler(device_, sampler_);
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
}

void GpuCore::updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) {
  const auto it = textures_.find(id);
  if (it == textures_.end()) return;
  if (!uploads_.add(id, it->second.desc, x, y, w, h, pixels))
    SDL_SetError("wb::sdl3: texture update region or pixel data out of range");
}

void GpuCore::destroyTexture(TextureId id) {
  externals_.erase(id);
  uploads_.forget(id);
  const auto it = textures_.find(id);
  if (it == textures_.end()) return;
  SDL_ReleaseGPUTexture(device_, it->second.gpu);  // deferred by SDL while a command buffer uses it
  textures_.erase(it);
}

void GpuCore::setExternal(TextureId id, SDL_GPUTexture* texture) {
  if (!texture) {
    externals_.erase(id);
    return;
  }
  destroyTexture(id);
  externals_[id] = texture;
}

SDL_GPUTexture* GpuCore::textureFor(TextureId id) const {
  if (const auto it = textures_.find(id); it != textures_.end()) return it->second.gpu;
  const auto ext = externals_.find(id);
  return ext == externals_.end() ? nullptr : ext->second;
}

SDL_GPUGraphicsPipeline* GpuCore::pipelineFor(SDL_GPUTextureFormat format) {
  if (const auto it = pipelines_.find(format); it != pipelines_.end()) return it->second;
  if (format == SDL_GPU_TEXTUREFORMAT_INVALID ||
      !SDL_GPUTextureSupportsFormat(device_, format, SDL_GPU_TEXTURETYPE_2D,
                                    SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)) {
    SDL_SetError("wb::sdl3: render target format %d is not a supported colour target",
                 static_cast<int>(format));
    return nullptr;
  }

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
  info.fragment_shader = fragmentShader_;
  info.vertex_input_state.vertex_buffer_descriptions = &buffer;
  info.vertex_input_state.num_vertex_buffers = 1;
  info.vertex_input_state.vertex_attributes = attributes;
  info.vertex_input_state.num_vertex_attributes = 3;
  info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
  info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
  info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
  info.target_info.color_target_descriptions = &color;
  info.target_info.num_color_targets = 1;
  SDL_GPUGraphicsPipeline* pipeline = SDL_CreateGPUGraphicsPipeline(device_, &info);
  if (pipeline) pipelines_.emplace(format, pipeline);
  return pipeline;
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
                        const std::function<const RenderTarget*(WindowId)>& targetOf) {
  for (const FrameOutput& frame : frames) {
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
                     const std::function<const RenderTarget*(WindowId)>& targetOf) {
  if (!cmd) return;

  // 1. Plan every targeted frame and lay its geometry out in one vertex and one index stream.
  struct Pass {
    const RenderTarget* target;
    const DrawList* list;
    SDL_GPUGraphicsPipeline* pipeline;
    std::span<const PlannedDraw> draws;  // into plans_[index in passes]
    std::uint64_t firstIndex, firstVertex;
  };
  const auto formatOf = [this](TextureId id) -> std::optional<PixelFormat> {
    if (const auto it = textures_.find(id); it != textures_.end()) return it->second.desc.format;
    if (externals_.contains(id)) return PixelFormat::RGBA8;  // drawn in TextureRGBA mode
    return std::nullopt;
  };
  std::vector<Pass> passes;
  std::uint64_t vertexCount = 0, indexCount = 0;
  for (const FrameOutput& frame : frames) {
    const RenderTarget* target = targetOf ? targetOf(frame.window) : nullptr;
    if (!target || !target->texture) continue;
    Pass pass{target, frame.drawList, nullptr, {}, indexCount, vertexCount};
    // A zero-size target draws nothing, but a clearing target is still cleared: a swapchain image
    // that was acquired must not be presented without a render pass.
    if (pass.list && target->width != 0 && target->height != 0 && indicesInRange(*pass.list)) {
      // A pass skipped below leaves its slot to the next one, which replans into it.
      if (plans_.size() <= passes.size()) plans_.resize(passes.size() + 1);
      std::vector<PlannedDraw>& plan = plans_[passes.size()];
      planDraws(*pass.list, toInt(target->width), toInt(target->height),
                isSrgbFormat(target->format) ? OutputMode::Linear : OutputMode::Encoded, 1.f, formatOf, plan);
      pass.draws = plan;
    }
    if (pass.draws.empty() && !target->clear) continue;
    if (!pass.draws.empty()) {
      pass.pipeline = pipelineFor(target->format);
      if (!pass.pipeline) pass.draws = {};  // not a usable colour target: no geometry, clear only
    }
    if (pass.draws.empty() && !target->clear) continue;
    if (!pass.draws.empty()) {
      vertexCount += pass.list->vertices.size();
      indexCount += pass.list->indices.size();
      if (vertexCount > INT32_MAX) {  // SDL_DrawGPUIndexedPrimitives takes a signed vertex offset
        SDL_SetError("wb::sdl3: too many vertices in one frame");
        clearOnly(cmd, frames, targetOf);
        return;
      }
    }
    passes.push_back(std::move(pass));
  }

  // 2. Stage uploads first, then the geometry, in one transfer buffer.
  const auto pending = uploads_.pending();
  const bool uploadWhite = !fallbackUploaded_;
  std::vector<std::uint64_t> uploadOffsets;
  uploadOffsets.reserve(pending.size());
  std::uint64_t size = 0;
  for (const PendingUpload& u : pending) {
    uploadOffsets.push_back(size);
    size = alignUp(size + u.pixels.size());
  }
  const std::uint64_t whiteOffset = size;
  if (uploadWhite) size = alignUp(size + 4);
  const std::uint64_t vertexOffset = size, vertexBytes = vertexCount * sizeof(Vertex);
  size = alignUp(size + vertexBytes);
  const std::uint64_t indexOffset = size, indexBytes = indexCount * sizeof(std::uint32_t);
  size += indexBytes;

  if (size > 0) {
    if (!reserveTransfer(size) ||
        (vertexBytes && !reserve(vertices_, SDL_GPU_BUFFERUSAGE_VERTEX, vertexBytes)) ||
        (indexBytes && !reserve(indices_, SDL_GPU_BUFFERUSAGE_INDEX, indexBytes)))
    {
      clearOnly(cmd, frames, targetOf);  // no geometry; the uploads stay queued
      return;
    }
    auto* mapped = static_cast<std::byte*>(SDL_MapGPUTransferBuffer(device_, transfer_, true));
    if (!mapped) {
      clearOnly(cmd, frames, targetOf);
      return;
    }
    for (std::size_t i = 0; i < pending.size(); ++i)
      std::memcpy(mapped + uploadOffsets[i], pending[i].pixels.data(), pending[i].pixels.size());
    if (uploadWhite) std::memset(mapped + whiteOffset, 0xff, 4);
    for (const Pass& p : passes) {
      if (p.draws.empty()) continue;
      std::memcpy(mapped + vertexOffset + p.firstVertex * sizeof(Vertex), p.list->vertices.data(),
                  p.list->vertices.size() * sizeof(Vertex));
      std::memcpy(mapped + indexOffset + p.firstIndex * sizeof(std::uint32_t), p.list->indices.data(),
                  p.list->indices.size() * sizeof(std::uint32_t));
    }
    SDL_UnmapGPUTransferBuffer(device_, transfer_);

    // 3. One copy pass: texture uploads (cycling full replacements), then the buffers (cycled).
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    if (!copy) {
      clearOnly(cmd, frames, targetOf);
      return;
    }
    for (std::size_t i = 0; i < pending.size(); ++i) {
      const PendingUpload& u = pending[i];
      SDL_GPUTextureTransferInfo src{};
      src.transfer_buffer = transfer_;
      src.offset = static_cast<Uint32>(uploadOffsets[i]);
      src.pixels_per_row = static_cast<Uint32>(u.w);
      src.rows_per_layer = static_cast<Uint32>(u.h);
      SDL_GPUTextureRegion dst{};
      dst.texture = textureFor(u.id);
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

  // 4. One render pass per targeted frame.
  for (const Pass& p : passes) {
    const RenderTarget& t = *p.target;
    SDL_GPUColorTargetInfo color{};
    color.texture = t.texture;
    color.clear_color = t.clearColor;
    color.load_op = t.clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
    color.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr);
    if (!pass) continue;
    if (!p.draws.empty()) {
      const float w = static_cast<float>(t.width), h = static_cast<float>(t.height);
      const SDL_GPUViewport viewport{0, 0, w, h, 0, 1};
      SDL_BindGPUGraphicsPipeline(pass, p.pipeline);
      SDL_SetGPUViewport(pass, &viewport);
      const float viewportUniform[4]{w, h, 0, 0};
      SDL_PushGPUVertexUniformData(cmd, 0, viewportUniform, sizeof viewportUniform);
      const SDL_GPUBufferBinding vb{vertices_.buffer, 0};
      SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
      const SDL_GPUBufferBinding ib{indices_.buffer, 0};
      SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_32BIT);
      SDL_GPUTexture* bound = nullptr;
      for (const PlannedDraw& d : p.draws) {
        const SDL_Rect scissor{d.scissor.x, d.scissor.y, d.scissor.w, d.scissor.h};
        SDL_SetGPUScissor(pass, &scissor);
        SDL_GPUTexture* tex = textureFor(d.texture);
        if (!tex) tex = fallbackWhite_;  // planDraws only names unregistered textures for kWhiteTexture
        if (tex != bound) {
          const SDL_GPUTextureSamplerBinding binding{tex, sampler_};
          SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
          bound = tex;
        }
        SDL_PushGPUFragmentUniformData(cmd, 0, &d.uniforms, sizeof d.uniforms);
        SDL_DrawGPUIndexedPrimitives(pass, d.indexCount, 1, static_cast<Uint32>(p.firstIndex + d.indexOffset),
                                     static_cast<Sint32>(p.firstVertex), 0);
      }
    }
    SDL_EndGPURenderPass(pass);
  }
}

}  // namespace wb::sdl3::detail
