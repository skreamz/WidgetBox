#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

#include "widgetbox/sdl3.hpp"

namespace wb::sdl3::detail {

// What wb::App's renderer asks an sdl3::Renderer beyond its public API (what the last frame reached),
// and fault-injection hooks for the test suite (Renderer befriends it). Not public API: they may change
// or go with any release.
struct RendererAccess {
  // The next `n` owning render() calls that would acquire a command buffer (not paused, not in
  // the failed state) behave as if SDL_AcquireGPUCommandBuffer returned null (each counts as a
  // failed frame).
  static void injectFrameFailures(Renderer& renderer, std::uint32_t n);
  // The next recreateDevice() tears the device down, then fails with SDL_SetError, leaving the
  // renderer in the failed state.
  static void injectRecreateFailure(Renderer& renderer);
  // Owning mode: `window` counts as claimed, and its frames go into `target` instead of a
  // swapchain image (the offscreen video driver has none on every GPU). A target without a
  // texture is a window that gets no image. The device's current one only: recreateDevice drops it.
  static void standIn(Renderer& renderer, WindowId window, const RenderTarget& target);
  // `window` is drawn into its own swapchain again.
  static void dropStandIn(Renderer& renderer, WindowId window) { renderer.standIns_.erase(window); }
  // Layers (and backdrop captures) wider or taller than `px` pixels degrade to plain content, as
  // one whose texture cannot be created does. The default is kMaxLayerExtent; kept across
  // device re-creation.
  static void injectLayerExtentLimit(Renderer& renderer, int px);
  // How the window claimed under `id` presents; nullopt when none is.
  static std::optional<SDL_GPUPresentMode> presentMode(const Renderer& renderer, WindowId id) {
    const auto it = renderer.presentModes_.find(id);
    if (it == renderer.presentModes_.end()) return std::nullopt;
    return it->second;
  }
  // Of the offscreen effect passes render() records from now on, the `n` after the next `after`
  // behave as if SDL_BeginGPURenderPass failed (their layers draw as plain content). The
  // device's current core only: recreateDevice clears it.
  static void injectEffectPassFailures(Renderer& renderer, std::uint32_t n, std::uint32_t after = 0);
  // Of the graphics pipelines the renderer creates from now on, the `n` after the next `after`
  // fail as if SDL_CreateGPUGraphicsPipeline returned null. The device's current core only:
  // recreateDevice clears it.
  static void injectPipelineFailures(Renderer& renderer, std::uint32_t n, std::uint32_t after = 0);
  // Owning mode, inside a Scene's callback: the scene and world screen textures given up in this
  // frame, which its end releases. 0 between frames.
  static std::size_t retiredTextures(const Renderer& renderer);
  // Owning mode: whether the last render() submitted a picture for at least one window; a world
  // screen is none. False when no window had a swapchain image, and when the frame failed, threw
  // before anything was drawn, was paused or had no device: then nothing (vsync, the GPU) held the
  // caller back, and wb::App waits before its next frame.
  static bool reachedWindow(const Renderer& renderer) { return renderer.reachedWindow_; }
  // Owning mode: what a claimed window got in the last render(). None: it was not in the frame, or
  // that render() was paused, failed or had no device. Missing: no image, and SDL calls it no error.
  // Refused: refusal() says why.
  using Image = Renderer::Image;
  static Image image(const Renderer& renderer, WindowId id) {
    const auto it = renderer.notes_.find(id);
    return it == renderer.notes_.end() ? Image::None : it->second.image;
  }
  static const std::string& refusal(const Renderer& renderer) { return renderer.refusal_; }
  // The claimed windows, without a copy.
  static const std::map<WindowId, SDL_Window*>& windows(const Renderer& renderer) { return renderer.windows_; }
  // Inside a Scene's callback.
  static bool busy(const Renderer& renderer);
  // Android: whether the window can have a swapchain now (it has an ANativeWindow), and whether that
  // is another than the one its swapchain was made for, which the next frame claims. Elsewhere true
  // and false.
  static bool hasSurface(const Renderer& renderer, SDL_Window* window) {
    return !renderer.surfaceOf_ || renderer.surfaceNow(window);
  }
  static bool surfaceMoved(const Renderer& renderer, WindowId id, SDL_Window* window);
  // Whether the claim of the window's new surface failed, which the log has.
  static bool reclaimFailed(const Renderer& renderer, WindowId id) {
    const auto it = renderer.notes_.find(id);
    return it != renderer.notes_.end() && it->second.failedSurface;
  }
  // Elsewhere than on Android, for the test suite: windows have the surfaces that `of` gives them, as
  // there. Those they have now count as claimed.
  static void followSurfaces(Renderer& renderer, std::function<void*(SDL_Window*)> of);
  // What becomes of the claim of a window's new surface, once SDL has let go of the window: it fails, or SDL
  // says that it went well and does not keep the window (as while the surface is 0x0).
  using Reclaim = Renderer::Reclaim;
  static void injectReclaim(Renderer& renderer, Reclaim how) { renderer.reclaim_ = how; }
  // How many world screens are registered, drawn or not.
  static std::size_t worldScreens(const Renderer& renderer);
  // Owning mode: `window` counts as claimed under `id`, though SDL's device has not claimed it (the
  // offscreen video driver's windows cannot be on every GPU). recreateDevice claims it for real.
  static void recordWindow(Renderer& renderer, WindowId id, SDL_Window* window) { renderer.windows_[id] = window; }
};

}  // namespace wb::sdl3::detail
