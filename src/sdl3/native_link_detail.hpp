// Test seam of sdl3::NativeLink (native_link.cpp). Not installed, not library API.
#pragma once

#include <functional>

namespace wb::sdl3::detail {

// Tests: replaces "SDL's current activity" (on Android SDL_GetAndroidActivity, compared with
// IsSameObject) with this callable's answer, compared by pointer, on every platform. The link
// takes the activity at its first attach and reports Polled::reattached when the answer changes,
// as a kept Android re-creation does. An empty function restores the real source. Set it before
// the link attaches; host thread only.
void setActivitySourceForTesting(std::function<const void*()> source);

}  // namespace wb::sdl3::detail
