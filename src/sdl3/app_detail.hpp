#pragma once

#include <SDL3/SDL.h>

namespace wb {
class Context;
}

namespace wb::detail {

// Installs wb::text as ctx's font provider when it is built (app_text.cpp); otherwise a no-op
// (app_notext.cpp). Returns whether it installed one.
bool installDefaultText(Context& ctx);

// Whether a window with these flags shows what is rendered (the loop's "visible"): not hidden,
// minimized or occluded.
inline bool countsAsVisible(SDL_WindowFlags flags) {
  return (flags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN | SDL_WINDOW_OCCLUDED)) == 0;
}

}  // namespace wb::detail
