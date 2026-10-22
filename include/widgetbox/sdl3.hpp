// SDL3 backend for WidgetBox. Includes <SDL3/SDL.h>.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>

#include <SDL3/SDL.h>

#include "widgetbox/backend.hpp"

namespace wb::sdl3 {

// Factor that converts SDL window coordinates to platform logical units
// (physical pixels / dpiScale): pixelDensity / displayScale. Returns 1 if either value is
// not finite and > 0.
float toLogicalFactor(float pixelDensity, float displayScale);

namespace detail {
class GpuCore;
}

// Where one window's frame is drawn. `width` and `height` are the texture's size in pixels; they
// (not FrameOutput::pixelSize) set the viewport and clamp the scissor. A null texture or a zero
// size skips the window. `clear` clears to `clearColor` (even for an empty draw list); otherwise
// the existing contents are loaded and drawn over.
// A format ending in _SRGB is supported, but it blends in linear space: opaque colours match a
// non-sRGB target, translucent ones do not (50% white over black reads 188, not 128).
struct RenderTarget {
    SDL_GPUTexture* texture = nullptr;
    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    std::uint32_t width = 0, height = 0;
    bool clear = false;
    SDL_FColor clearColor{0, 0, 0, 0};
};

struct RendererOptions {
    bool debug = false;
    const char* driver = nullptr;
};

// SDL_GPU renderer. Vertex colours and RGBA8 textures follow the alpha contract in backend.hpp;
// RGBA8 textures are premultiplied on upload and blended with ONE, ONE_MINUS_SRC_ALPHA.
//
// Borrowing mode (createBorrowing): the host owns the device, the command buffer and the frame.
// Per frame the host calls beginFrame(cmd) and setTarget() for each window to draw, then
// Context::render(), which calls render(). render() records one copy pass (texture uploads and
// geometry) and one render pass per targeted window into `cmd`; it never acquires a swapchain
// texture or submits. No pass may be open on `cmd` when render() runs. Afterwards the command
// buffer and the targets are forgotten, so every frame needs a new beginFrame() and setTarget().
// render() without beginFrame() records nothing and drops the targets, but keeps the texture
// uploads queued for the next frame. The host submits `cmd`; textures and buffers stay alive
// for command buffers in flight.
//
// Errors (a failed GPU allocation, an unsupported target format) skip the affected work and set
// SDL_GetError(); render() never throws on them.
class Renderer final : public RendererBackend {
public:
    // Null (with SDL_SetError) if `device` is null or supports none of the embedded shader
    // formats (SPIR-V, DXIL, MSL).
    static std::unique_ptr<Renderer> createBorrowing(SDL_GPUDevice* device);

    // Releases every GPU object the renderer created; never the host's device or targets.
    ~Renderer() override;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    SDL_GPUDevice* device() const;
    bool owning() const { return owning_; }

    // Borrowing mode: the command buffer and the targets for the next render().
    void beginFrame(SDL_GPUCommandBuffer* cmd);
    void setTarget(WindowId window, const RenderTarget& target);

    std::size_t textureCount() const;
    bool hasTexture(TextureId id) const;

    void createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) override;
    void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) override;
    void destroyTexture(TextureId id) override;
    void render(std::span<const FrameOutput> frames) override;

private:
    explicit Renderer(std::unique_ptr<detail::GpuCore> core);

    std::unique_ptr<detail::GpuCore> core_;
    bool owning_ = false;
    SDL_GPUCommandBuffer* cmd_ = nullptr;
    std::map<WindowId, RenderTarget> targets_;
};

}  // namespace wb::sdl3
