#pragma once

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "widgetbox/sdl3.hpp"
#include "widgetbox/widgetbox.hpp"

namespace wb::sdl3::test {

// Defined in gpu_main.cpp. The device is created (debug = true) once per process, just before
// doctest runs the first test, and destroyed after the run.
SDL_GPUDevice* gpuDevice();
// What the process exits with when it has no device: 77 (skip) only when no SDL_GPU backend exists
// and WB_REQUIRE_GPU is unset, otherwise 1.
int noDeviceExitCode(bool backendAvailable, bool required);
// Vulkan validation-layer messages written since `offset` bytes into the layer's log file
// (empty when there is no log). validationLogSize() is the current size.
std::uintmax_t validationLogSize();
std::string validationLogSince(std::uintmax_t offset);

// For a case that cannot run here, called with its own objects gone: under ctest (one case per
// process, WB_GPU_SKIP_EXITS set by the registration) the process ends with 77 after main's
// teardown, so the case is "Not Run", or with 1 when it logged validation messages. A direct run
// of the whole binary keeps going, with the message.
void skipCase(const std::string& why);

// Fails the test if the Vulkan validation layer logged anything while it was alive.
struct ValidationScope {
  std::uintmax_t start = validationLogSize();
  ~ValidationScope() {
    const std::string v = validationLogSince(start);
    CHECK_MESSAGE(v.empty(), "Vulkan validation:\n" << v);
  }
};

using Px = std::array<int, 4>;

inline bool pxNear(const Px& a, const Px& b, int tolerance) {
  for (std::size_t i = 0; i < 4; ++i)
    if (a[i] < b[i] - tolerance || a[i] > b[i] + tolerance) return false;
  return true;
}

// Twin of MakesTexture in tests/core/test_backend.cpp (a separate executable).
// Creates a red 1x1 texture on its first paint, then always draws it over its bounds.
struct MakesTexture : wb::Widget {
  wb::TextureId id = wb::TextureId::Invalid;
  void paintContent(wb::Painter& p) override {
    if (id == wb::TextureId::Invalid) {
      const std::byte red[4]{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
      id = context()->createTexture({1, 1, wb::PixelFormat::RGBA8}, red);
    }
    p.image(id, bounds(), {0, 0, 1, 1});
  }
};

// A MakesTexture placed on a Canvas at `edges` (left, top, right, bottom), window-relative.
inline MakesTexture& addAt(wb::Widget& canvas, wb::Insets edges) {
  auto& m = canvas.add<MakesTexture>();
  m.layout().offsets = edges;
  return m;
}

// Reads back a w x h colour target of `device`: its texels, `texelBytes` each (RGBA bytes for any
// 4-byte RGBA format).
inline std::vector<std::uint8_t> downloadTexture(SDL_GPUDevice* device, SDL_GPUTexture* t, int w, int h,
                                                 int texelBytes = 4) {
  const Uint32 size = static_cast<Uint32>(w * h * texelBytes);
  SDL_GPUTransferBufferCreateInfo bi{};
  bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
  bi.size = size;
  SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device, &bi);
  REQUIRE_MESSAGE(tb != nullptr, SDL_GetError());
  SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
  REQUIRE_MESSAGE(cmd != nullptr, SDL_GetError());
  SDL_GPUCopyPass* cp = SDL_BeginGPUCopyPass(cmd);
  SDL_GPUTextureRegion src{};
  src.texture = t;
  src.w = static_cast<Uint32>(w);
  src.h = static_cast<Uint32>(h);
  src.d = 1;
  SDL_GPUTextureTransferInfo dst{};
  dst.transfer_buffer = tb;
  SDL_DownloadFromGPUTexture(cp, &src, &dst);
  SDL_EndGPUCopyPass(cp);
  SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
  REQUIRE_MESSAGE(fence != nullptr, SDL_GetError());
  const bool signalled = SDL_WaitForGPUFences(device, true, &fence, 1);
  SDL_ReleaseGPUFence(device, fence);
  REQUIRE_MESSAGE(signalled, SDL_GetError());
  std::vector<std::uint8_t> out(size);
  const void* mapped = SDL_MapGPUTransferBuffer(device, tb, false);
  REQUIRE_MESSAGE(mapped != nullptr, SDL_GetError());
  std::memcpy(out.data(), mapped, size);
  SDL_UnmapGPUTransferBuffer(device, tb);
  SDL_ReleaseGPUTransferBuffer(device, tb);
  return out;
}

struct GpuFixture {
  SDL_GPUDevice* device = gpuDevice();
  std::unique_ptr<wb::sdl3::Renderer> renderer;
  // SDL_LOG_CATEGORY_GPU messages at WARN or above since setup.
  int gpuWarnings = 0;
  // Of those, the ones at ERROR or above: visible under SDL's default log priorities.
  int gpuErrors = 0;

  GpuFixture() {
    REQUIRE(device != nullptr);
    validationStart_ = validationLogSize();
    SDL_GetLogOutputFunction(&prevLog_, &prevLogData_);
    SDL_SetLogOutputFunction(&GpuFixture::log, this);
    renderer = wb::sdl3::Renderer::createBorrowing(device);
    REQUIRE(renderer != nullptr);
    gpuWarnings = 0;
    gpuErrors = 0;
  }

  ~GpuFixture() {
    SDL_WaitForGPUIdle(device);
    renderer.reset();
    for (SDL_GPUTexture* t : targets_) SDL_ReleaseGPUTexture(device, t);
    SDL_SetLogOutputFunction(prevLog_, prevLogData_);
    const std::string validation = validationLogSince(validationStart_);
    CHECK_MESSAGE(validation.empty(), "Vulkan validation:\n" << validation);
  }

  GpuFixture(const GpuFixture&) = delete;
  GpuFixture& operator=(const GpuFixture&) = delete;

  // A colour-target texture released with the fixture.
  SDL_GPUTexture* makeTarget(SDL_GPUTextureFormat fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, int w = 64,
                             int h = 64) {
    SDL_GPUTextureCreateInfo ti{};
    ti.type = SDL_GPU_TEXTURETYPE_2D;
    ti.format = fmt;
    ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    ti.width = static_cast<Uint32>(w);
    ti.height = static_cast<Uint32>(h);
    ti.layer_count_or_depth = 1;
    ti.num_levels = 1;
    SDL_GPUTexture* t = SDL_CreateGPUTexture(device, &ti);
    REQUIRE_MESSAGE(t != nullptr, SDL_GetError());
    targets_.push_back(t);
    return t;
  }

  static wb::sdl3::RenderTarget target(SDL_GPUTexture* t, SDL_GPUTextureFormat fmt, int w, int h, bool clear,
                                       SDL_FColor clearColor = {0, 0, 0, 1}) {
    return {t, fmt, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), clear, clearColor};
  }

  static wb::FrameOutput frame(const wb::DrawList& dl, wb::WindowId id = wb::WindowId{1}, int w = 64,
                               int h = 64) {
    return {id, {static_cast<float>(w), static_cast<float>(h)}, 1, &dl};
  }

  SDL_GPUCommandBuffer* acquire() {
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
    REQUIRE_MESSAGE(cmd != nullptr, SDL_GetError());
    return cmd;
  }

  SDL_GPUFence* submit(SDL_GPUCommandBuffer* cmd) {
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    REQUIRE_MESSAGE(fence != nullptr, SDL_GetError());
    return fence;
  }

  void wait(SDL_GPUFence* fence) {
    const bool signalled = SDL_WaitForGPUFences(device, true, &fence, 1);
    SDL_ReleaseGPUFence(device, fence);
    REQUIRE_MESSAGE(signalled, SDL_GetError());
  }

  // Reads back a w x h colour target as RGBA bytes (any 4-byte RGBA format).
  std::vector<std::uint8_t> download(SDL_GPUTexture* t, int w = 64, int h = 64) {
    width_ = w;
    return downloadTexture(device, t, w, h);
  }

  // Renders `dl` as window 1 into a fresh cleared target and reads it back.
  std::vector<std::uint8_t> renderList(const wb::DrawList& dl,
                                       SDL_GPUTextureFormat fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                       SDL_FColor clear = {0, 0, 0, 1}, int w = 64, int h = 64) {
    ensureWhite();
    SDL_GPUTexture* t = makeTarget(fmt, w, h);
    SDL_GPUCommandBuffer* cmd = acquire();
    renderer->beginFrame(cmd);
    renderer->setTarget(wb::WindowId{1}, target(t, fmt, w, h, true, clear));
    const wb::FrameOutput fo = frame(dl, wb::WindowId{1}, w, h);
    renderer->render({&fo, 1});
    wait(submit(cmd));
    return download(t, w, h);
  }

  // Renders `dl` as window 1 into a fresh target of `fmt` whose white is `white`, over `scene` (the
  // target's scene image) if given, and returns its texels, in the format's own layout.
  std::vector<std::uint8_t> renderScaled(const wb::DrawList& dl, SDL_GPUTextureFormat fmt, float white,
                                         SDL_FColor clear = {0, 0, 0, 1}, int w = 64, int h = 64,
                                         SDL_GPUTexture* scene = nullptr) {
    ensureWhite();
    SDL_GPUTexture* t = makeTarget(fmt, w, h);
    SDL_GPUCommandBuffer* cmd = acquire();
    renderer->beginFrame(cmd);
    wb::sdl3::RenderTarget rt = target(t, fmt, w, h, true, clear);
    rt.sceneTexture = scene;
    rt.sdrWhiteScale = white;
    renderer->setTarget(wb::WindowId{1}, rt);
    const wb::FrameOutput fo = frame(dl, wb::WindowId{1}, w, h);
    renderer->render({&fo, 1});
    wait(submit(cmd));
    width_ = w;
    return downloadTexture(device, t, w, h, static_cast<int>(SDL_GPUTextureFormatTexelBlockSize(fmt)));
  }

  // {r, g, b, a} at (x, y) of the most recent download.
  Px px(const std::vector<std::uint8_t>& img, int x, int y) const {
    const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
                           static_cast<std::size_t>(x)) * 4;
    return {img[i], img[i + 1], img[i + 2], img[i + 3]};
  }

  // The built-in white texture a Context would register as id 1.
  void ensureWhite() {
    if (renderer->hasTexture(wb::TextureId{1})) return;
    const std::byte white[4]{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
    renderer->createTexture(wb::TextureId{1}, {1, 1, wb::PixelFormat::RGBA8}, white);
  }

private:
  static void log(void* self, int category, SDL_LogPriority priority, const char* message) {
    auto* f = static_cast<GpuFixture*>(self);
    if (category == SDL_LOG_CATEGORY_GPU && priority >= SDL_LOG_PRIORITY_WARN) ++f->gpuWarnings;
    if (category == SDL_LOG_CATEGORY_GPU && priority >= SDL_LOG_PRIORITY_ERROR) ++f->gpuErrors;
    if (f->prevLog_) f->prevLog_(f->prevLogData_, category, priority, message);
  }

  std::vector<SDL_GPUTexture*> targets_;
  SDL_LogOutputFunction prevLog_ = nullptr;
  void* prevLogData_ = nullptr;
  std::uintmax_t validationStart_ = 0;
  int width_ = 64;
};

}  // namespace wb::sdl3::test

namespace doctest {
template <>
struct StringMaker<std::array<int, 4>> {
  static String convert(const std::array<int, 4>& p) {
    return ("{" + std::to_string(p[0]) + ", " + std::to_string(p[1]) + ", " + std::to_string(p[2]) + ", " +
            std::to_string(p[3]) + "}")
        .c_str();
  }
};
}  // namespace doctest
