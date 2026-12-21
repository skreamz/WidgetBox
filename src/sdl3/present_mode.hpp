#pragma once

#include <SDL3/SDL_gpu.h>

namespace wb::sdl3::detail {

// How an owning Renderer presents: VSYNC, or without vsync the lowest-latency mode that
// `supports(mode)` accepts (MAILBOX does not tear, then IMMEDIATE), else VSYNC after all, which
// every device has.
template <class Supports>
SDL_GPUPresentMode presentModeFor(bool vsync, Supports&& supports) {
  if (!vsync)
    for (const SDL_GPUPresentMode mode : {SDL_GPU_PRESENTMODE_MAILBOX, SDL_GPU_PRESENTMODE_IMMEDIATE})
      if (supports(mode)) return mode;
  return SDL_GPU_PRESENTMODE_VSYNC;
}

}  // namespace wb::sdl3::detail
