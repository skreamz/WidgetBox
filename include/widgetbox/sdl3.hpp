// SDL3 backend for WidgetBox. Includes <SDL3/SDL.h>.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <vector>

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
// (not FrameOutput::pixelSize) set the viewport and clamp the scissor. A null texture skips the window;
// a zero size draws nothing, but a `clear` target is still cleared. `clear` clears to `clearColor` (even for an empty draw list); otherwise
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
// Owning mode (createOwning): the renderer creates the SDL_GPUDevice and owns the whole frame.
// The host registers each SDL window with claimWindow(); render() then acquires one command
// buffer, acquires the swapchain texture of every claimed window named by a FrameOutput (a null
// texture, such as a minimized window, skips that window), clears it to opaque black, records the
// frame and submits (also when no window was acquired, so queued uploads still land). Presentation
// is SDR with VSYNC through a non-sRGB swapchain. beginFrame() and setTarget() are ignored.
// Textures are created when Context calls createTexture(), before render(); render() itself never
// creates a texture between acquiring the command buffer and submitting it, because on Vulkan
// SDL_CreateGPUTexture submits an internal command buffer that can trigger memory defragmentation.
//
// Errors (a failed GPU allocation, an unsupported target format) skip the affected work and set
// SDL_GetError(); render() never throws on them.
class Renderer final : public RendererBackend {
public:
    // Null (with SDL_SetError) if `device` is null or supports none of the embedded shader
    // formats (SPIR-V, DXIL, MSL).
    static std::unique_ptr<Renderer> createBorrowing(SDL_GPUDevice* device);

    // Creates its own device (debug layers if options.debug, a specific backend if options.driver).
    // Null (with SDL_SetError) if no device can be created or it supports no embedded shader format.
    static std::unique_ptr<Renderer> createOwning(const RendererOptions& options = {});

    // Releases every GPU object the renderer created; never a borrowed device or targets. An owning
    // renderer also waits for the GPU to go idle, releases the claimed windows and destroys its device.
    ~Renderer() override;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    SDL_GPUDevice* device() const;
    bool owning() const { return owning_; }

    // Owning mode: claims `window` for presentation under `id` (SDR, VSYNC). False, with the SDL
    // error kept, if claiming fails or in borrowing mode. Claiming an id again replaces its window:
    // the old window is released first, so if the new claim fails the id is left unclaimed.
    // The window must stay alive until releaseWindow() or the renderer's destruction.
    bool claimWindow(WindowId id, SDL_Window* window);
    // Releases the window claimed under `id` from the device; ignores unknown ids. Call before
    // destroying the SDL window.
    void releaseWindow(WindowId id);
    std::vector<WindowId> claimedWindows() const;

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
    Renderer(std::unique_ptr<detail::GpuCore> core, bool owning);

    void renderOwning(std::span<const FrameOutput> frames);

    std::unique_ptr<detail::GpuCore> core_;
    bool owning_ = false;
    SDL_GPUCommandBuffer* cmd_ = nullptr;
    std::map<WindowId, RenderTarget> targets_;
    std::map<WindowId, SDL_Window*> windows_;  // owning mode
};

}  // namespace wb::sdl3
