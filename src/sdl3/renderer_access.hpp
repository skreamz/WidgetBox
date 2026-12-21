#pragma once

#include <cstdint>
#include <optional>

#include "widgetbox/sdl3.hpp"

namespace wb::sdl3::detail {

// Fault-injection hooks of an sdl3::Renderer for the test suite (Renderer befriends it). Not
// public API: they may change or go with any release.
struct RendererAccess {
  // The next `n` owning render() calls that would acquire a command buffer (not paused, not in
  // the failed state) behave as if SDL_AcquireGPUCommandBuffer returned null (each counts as a
  // failed frame).
  static void injectFrameFailures(Renderer& renderer, std::uint32_t n);
  // The next recreateDevice() tears the device down, then fails with SDL_SetError, leaving the
  // renderer in the failed state.
  static void injectRecreateFailure(Renderer& renderer);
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
};

}  // namespace wb::sdl3::detail
