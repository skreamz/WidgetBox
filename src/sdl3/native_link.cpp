// sdl3::NativeLink: SDL windows to widgetbox::native (built only with widgetbox::native).
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include <widgetbox/native.hpp>
#include <widgetbox/sdl3.hpp>

#if defined(SDL_PLATFORM_ANDROID)
#include <jni.h>
#endif

namespace wb::sdl3 {

namespace {

#if !defined(SDL_PLATFORM_ANDROID)
// The handles native::Platform::attach takes, from SDL's window properties; nullopt when SDL has
// none (the offscreen driver).
std::optional<native::NativeWindow> nativeWindowOf(SDL_Window* s) {
  const SDL_PropertiesID props = SDL_GetWindowProperties(s);
  if (!props) return std::nullopt;
#if defined(SDL_PLATFORM_WINDOWS)
  if (void* hwnd = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr))
    return native::NativeWindow{native::HandleKind::Win32, hwnd, nullptr};
#elif defined(SDL_PLATFORM_MACOS)
  if (void* view = native::viewOfWindow(native::HandleKind::Cocoa,
                                        SDL_GetPointerProperty(props, SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr)))
    return native::NativeWindow{native::HandleKind::Cocoa, view, nullptr};
#elif defined(SDL_PLATFORM_IOS)
  if (void* view = native::viewOfWindow(native::HandleKind::UIKit,
                                        SDL_GetPointerProperty(props, SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr)))
    return native::NativeWindow{native::HandleKind::UIKit, view, nullptr};
#else
  if (const Sint64 x11 = SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0))
    return native::NativeWindow{native::HandleKind::X11, reinterpret_cast<void*>(static_cast<std::uintptr_t>(x11)),
                                SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr)};
  if (void* surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr))
    return native::NativeWindow{native::HandleKind::Wayland, surface,
                                SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr)};
#endif
  return std::nullopt;
}
#endif

}  // namespace

struct NativeLink::Impl {
  Context& ctx;
  Platform& sdl;
  native::Platform& native;
  std::vector<std::pair<WindowId, SDL_Window*>> windows;  // attached, in attach order
#if defined(SDL_PLATFORM_ANDROID)
  // A global reference to the activity the windows were attached to: a re-creation is SDL's
  // activity being another object (compared in poll()).
  jobject activity = nullptr;
#endif

  Impl(Context& c, Platform& s, native::Platform& n) : ctx(c), sdl(s), native(n) {}

  ~Impl() {
#if defined(SDL_PLATFORM_ANDROID)
    if (activity)
      if (auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv())) env->DeleteGlobalRef(activity);
#endif
  }

  void attachOne(WindowId id, [[maybe_unused]] SDL_Window* s) {
#if defined(SDL_PLATFORM_ANDROID)
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env) return;
    if (!activity) {
      auto local = static_cast<jobject>(SDL_GetAndroidActivity());
      if (!local) return;
      activity = env->NewGlobalRef(local);
      env->DeleteLocalRef(local);
      if (!activity) return;
    }
    JavaVM* vm = nullptr;
    if (env->GetJavaVM(&vm) != JNI_OK) return;
    native.attach(id, {native::HandleKind::Android, activity, vm});
#else
    if (const std::optional<native::NativeWindow> nw = nativeWindowOf(s)) native.attach(id, *nw);
#endif
  }

  // Android: SDL's activity is another object (a kept re-creation): take a reference to it and
  // re-attach every window. Checked only after a poll() that applied something, since a
  // re-creation posts to the native module.
  bool followActivity() {
#if defined(SDL_PLATFORM_ANDROID)
    if (!activity) return false;
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env) return false;
    auto local = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!local) return false;
    bool moved = false;
    if (!env->IsSameObject(local, activity)) {
      if (jobject fresh = env->NewGlobalRef(local)) {
        env->DeleteGlobalRef(activity);
        activity = fresh;
        for (const auto& [id, s] : windows) attachOne(id, s);
        moved = true;
      }
    }
    env->DeleteLocalRef(local);
    return moved;
#else
    return false;
#endif
  }
};

NativeLink::NativeLink(Context& ctx, Platform& sdl, native::Platform& native)
    : impl_(std::make_unique<Impl>(ctx, sdl, native)) {}

NativeLink::~NativeLink() = default;

void NativeLink::attach(Window& w, SDL_Window* s) { attach(w.id(), s); }

void NativeLink::attach(WindowId id, SDL_Window* s) {
  if (!s) return;
  bool known = false;
  for (auto& [wid, ws] : impl_->windows)
    if (wid == id) {
      ws = s;
      known = true;
    }
  if (!known) impl_->windows.emplace_back(id, s);
  impl_->attachOne(id, s);
}

void NativeLink::detach(WindowId id) {
  std::erase_if(impl_->windows, [id](const auto& e) { return e.first == id; });
  impl_->native.detach(id);
}

NativeLink::Polled NativeLink::poll() {
  Polled r;
  r.any = impl_->native.poll();
  if (r.any) r.reattached = impl_->followActivity();
  // Android: the display's density replaces SDL's content scale, which SDL 3.4.18 sets only at
  // startup, so a display-size change (configChanges lists density: no re-creation) re-scales
  // every window at once. Nothing is reported elsewhere: the override stays unset. A repeat of
  // the same value does nothing (setDisplayScaleOverride compares).
  impl_->sdl.setDisplayScaleOverride(impl_->ctx, impl_->native.displayDensity());
  return r;
}

}  // namespace wb::sdl3
