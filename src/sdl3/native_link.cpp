// sdl3::NativeLink: SDL windows to widgetbox::native (built only with widgetbox::native).
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

#include <widgetbox/native.hpp>
#include <widgetbox/sdl3.hpp>

#include "app_detail.hpp"  // refreshesSettings: wb::App's rule
#include "native_link_detail.hpp"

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

std::function<const void*()>& activitySource() {
  static std::function<const void*()> source;
  return source;
}

}  // namespace

void detail::setActivitySourceForTesting(std::function<const void*()> source) {
  activitySource() = std::move(source);
}

struct NativeLink::Impl {
  Context& ctx;
  Platform& sdl;
  native::Platform& native;
  std::vector<WindowId> windows;  // attached, in attach order
  std::optional<float> density;   // the last displayDensity() poll() saw (I2: applied on change)
#if defined(SDL_PLATFORM_ANDROID)
  // A global reference to the activity the windows were attached to: a re-creation is SDL's
  // activity being another object (compared in poll()).
  jobject activity = nullptr;
#endif
  const void* testActivity = nullptr;  // detail::setActivitySourceForTesting's, at the first attach
  // SDL raises its lifecycle events only to event watchers (SDL_SendAppEvent queues none), so the
  // link has a watch of its own. It may run on another thread: atomics, read in poll().
  std::atomic<bool> backgroundSeen{false};  // a DID_ENTER_BACKGROUND since the last re-attach
  std::atomic<bool> refreshWanted{false};   // a DID_ENTER_FOREGROUND: refresh() at the next poll
  bool awaitingPause = false;               // the last poll re-attached; the next one decides
  bool watching = false;

  static bool SDLCALL watch(void* self, SDL_Event* e) {
    auto* impl = static_cast<Impl*>(self);
    if (e->type == SDL_EVENT_DID_ENTER_BACKGROUND) impl->backgroundSeen.store(true);
    if (e->type == SDL_EVENT_DID_ENTER_FOREGROUND) impl->refreshWanted.store(true);
    return true;
  }

  Impl(Context& c, Platform& s, native::Platform& n) : ctx(c), sdl(s), native(n) {}

  ~Impl() {
    for (WindowId id : windows) native.detach(id);
#if defined(SDL_PLATFORM_ANDROID)
    if (activity)
      if (auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv())) env->DeleteGlobalRef(activity);
#endif
  }

  void attachOne(WindowId id, [[maybe_unused]] SDL_Window* s) {
    if (activitySource() && !testActivity) testActivity = activitySource()();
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
  // re-attach every window that is still mapped (a window destroyed without detach is dropped,
  // so it cannot take the listeners from a live one). Checked at every poll().
  bool followActivity() {
    if (activitySource()) {  // tests (native_link_detail.hpp)
      const void* now = activitySource()();
      if (!testActivity || !now || now == testActivity) return false;
      testActivity = now;
      dropGone();
      for (WindowId id : windows) attachOne(id, sdl.sdlWindow(id));
      return true;
    }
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
        dropGone();
        for (WindowId id : windows) attachOne(id, sdl.sdlWindow(id));
        moved = true;
      }
    }
    env->DeleteLocalRef(local);
    return moved;
#else
    return false;
#endif
  }

  void dropGone() {
    std::erase_if(windows, [this](WindowId id) {
      if (sdl.sdlWindow(id)) return false;
      native.detach(id);
      return true;
    });
  }
};

NativeLink::NativeLink(Context& ctx, Platform& sdl, native::Platform& native)
    : impl_(std::make_unique<Impl>(ctx, sdl, native)) {
  impl_->watching = SDL_AddEventWatch(&Impl::watch, impl_.get());
#if defined(SDL_PLATFORM_ANDROID)
  // The new activity's SDLActivity.onCreate ends the process without it (SDL 3.4.18's
  // nativeAllowRecreateActivity); WidgetBoxActivity parks the host only when it is set. A value
  // the host set (any value, including "0" for SDL's quit) stands: SDL 3.4.18 flips its Android
  // flag on every SDL_SetHint of this hint, even one its priority check refuses, so the link does
  // not call it at all then.
  if (!SDL_GetHint(SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY))
    SDL_SetHint(SDL_HINT_ANDROID_ALLOW_RECREATE_ACTIVITY, "1");
#endif
}

NativeLink::~NativeLink() {
  if (impl_->watching) SDL_RemoveEventWatch(&Impl::watch, impl_.get());
}

void NativeLink::attach(Window& w) { attach(w.id()); }

void NativeLink::attach(WindowId id) {
  SDL_Window* s = impl_->sdl.sdlWindow(id);
  if (!s) return;
  if (std::find(impl_->windows.begin(), impl_->windows.end(), id) == impl_->windows.end())
    impl_->windows.push_back(id);
  impl_->attachOne(id, s);
}

void NativeLink::detach(WindowId id) {
  std::erase(impl_->windows, id);
  impl_->native.detach(id);
}

void NativeLink::processEvent(const SDL_Event& e) {
  // wb::App's rule (app_detail.hpp). The foreground's refresh is the watch's: SDL raises the
  // lifecycle events only to event watchers, so they never come through the host's drain.
  if (wb::detail::refreshesSettings(e.type)) impl_->native.refresh();
}

NativeLink::Polled NativeLink::poll() {
  Polled r;
  // The poll after a re-attach: the host has pumped SDL's events since. A kept re-creation queues
  // a pause for the host (WidgetBoxActivity.onCreate), which SDL turns into the background events
  // at that pump and then blocks until the new surface's resume (the foreground events). But
  // when a resume reached SDL's lifecycle queue before the host's next event pump (the new
  // surface's, or the next re-creation's in its onPause), the queue cancelled the pause with it
  // (Android_SendLifecycleEvent): no background, no foreground, while the window already has its
  // new surface. Then the host is told to do both now.
  if (std::exchange(impl_->awaitingPause, false)) r.lifecycleMissed = !impl_->backgroundSeen.exchange(false);
  if (impl_->refreshWanted.exchange(false)) impl_->native.refresh();  // after the foreground
  r.any = impl_->native.poll();
  // Every poll, not only one that applied something: a host that also polls the native::Platform
  // itself may have taken the re-creation's post (one SDL_GetAndroidActivity and IsSameObject on
  // Android, nothing elsewhere).
  r.reattached = impl_->followActivity();
  if (r.reattached) {
    // A further re-creation parked and released the host inside this poll: the earlier one's
    // missed pair is dropped (its surface is gone too, and the new one's does not exist yet); the
    // new re-creation's pause, or its own lifecycleMissed at the next poll, drives the rebuild.
    // So the two flags never come together.
    r.lifecycleMissed = false;
    impl_->backgroundSeen.store(false);
    impl_->awaitingPause = true;
  }
  // Android: the display's density replaces SDL's content scale, which SDL 3.4.18 sets only at
  // startup, so a display-size change (configChanges lists density: no re-creation) re-scales
  // every window at once. Only a change is applied, so a host's own override lasts until the next
  // report, and off Android (no density, ever) the override is never touched.
  const std::optional<float> d = impl_->native.displayDensity();
  if (d != impl_->density) {
    impl_->density = d;
    impl_->sdl.setDisplayScaleOverride(impl_->ctx, d);
  }
  return r;
}

}  // namespace wb::sdl3
