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

// The system action for a Back nothing handled: on Android SDL_SendAndroidBackButton() (the
// activity's default handling: it finishes); a no-op elsewhere.
inline void systemBack() {
#ifdef SDL_PLATFORM_ANDROID
  SDL_SendAndroidBackButton();
#endif
}

// A live-resize expose: Windows and macOS send SDL_EVENT_WINDOW_EXPOSED with data1 == 1 from
// inside their modal resize loop, where wb::App's own loop is stalled. Never the wake event.
inline bool isLiveResizeExpose(const SDL_Event& e) {
  return e.type == SDL_EVENT_WINDOW_EXPOSED && e.window.data1 == 1;
}

}  // namespace wb::detail
