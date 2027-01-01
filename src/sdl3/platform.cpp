#include <widgetbox/sdl3.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "platform_access.hpp"
#include "platform_math.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace wb::sdl3 {

namespace {

// The registered window icon (setAppIcon). Heap-allocated and never freed: setAppIcon runs from
// static initializers (wb_add_app's app_icon.cpp), so the state must exist on first use and
// outlive every static destructor.
struct AppIconState {
  std::mutex mutex;
  const unsigned char* png = nullptr;
  std::size_t size = 0;
  SDL_Surface* surface = nullptr;
  bool tried = false;
  int applied = 0;
};

AppIconState& appIcon() {
  static AppIconState* state = new AppIconState;
  return *state;
}

// Decodes the registered PNG on first use and sets it as `window`'s icon.
void applyAppIcon(SDL_Window* window) {
  AppIconState& icon = appIcon();
  std::lock_guard lock(icon.mutex);
  if (!icon.png || icon.size == 0) return;
  if (!icon.tried) {
    icon.tried = true;
    SDL_IOStream* io = SDL_IOFromConstMem(icon.png, icon.size);
    icon.surface = io ? SDL_LoadPNG_IO(io, true) : nullptr;
    if (!icon.surface) SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "wb::sdl3: the app icon is not a PNG SDL can decode: %s", SDL_GetError());
  }
  if (!icon.surface) return;
  ++icon.applied;
  SDL_SetWindowIcon(window, icon.surface);  // best effort: a driver without icons answers false
}

float primaryContentScale() {
  const float s = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
  return (std::isfinite(s) && s > 0.0f) ? s : 1.0f;
}

SDL_SystemCursor systemCursor(PlatformBackend::Cursor c) {
  switch (c) {
    case PlatformBackend::Cursor::Arrow: return SDL_SYSTEM_CURSOR_DEFAULT;
    case PlatformBackend::Cursor::IBeam: return SDL_SYSTEM_CURSOR_TEXT;
    case PlatformBackend::Cursor::Hand: return SDL_SYSTEM_CURSOR_POINTER;
    case PlatformBackend::Cursor::ResizeH: return SDL_SYSTEM_CURSOR_EW_RESIZE;
    case PlatformBackend::Cursor::ResizeV: return SDL_SYSTEM_CURSOR_NS_RESIZE;
    case PlatformBackend::Cursor::Move: return SDL_SYSTEM_CURSOR_MOVE;
    case PlatformBackend::Cursor::NotAllowed: return SDL_SYSTEM_CURSOR_NOT_ALLOWED;
    case PlatformBackend::Cursor::ResizeNWSE: return SDL_SYSTEM_CURSOR_NWSE_RESIZE;
    case PlatformBackend::Cursor::ResizeNESW: return SDL_SYSTEM_CURSOR_NESW_RESIZE;
    case PlatformBackend::Cursor::Wait: return SDL_SYSTEM_CURSOR_WAIT;
    case PlatformBackend::Cursor::Progress: return SDL_SYSTEM_CURSOR_PROGRESS;
    case PlatformBackend::Cursor::Crosshair: return SDL_SYSTEM_CURSOR_CROSSHAIR;
    // SDL has no open or closed hand: the pointing hand and the move cursor stand in.
    case PlatformBackend::Cursor::Grab: return SDL_SYSTEM_CURSOR_POINTER;
    case PlatformBackend::Cursor::Grabbing: return SDL_SYSTEM_CURSOR_MOVE;
  }
  return SDL_SYSTEM_CURSOR_DEFAULT;
}

Window* findWindow(Context& ctx, WindowId id) {
  for (Window* w : ctx.windows())
    if (w->id() == id) return w;
  return nullptr;
}

}  // namespace

void setAppIcon(const unsigned char* png, std::size_t size) {
  AppIconState& icon = appIcon();
  std::lock_guard lock(icon.mutex);
  if (icon.surface) SDL_DestroySurface(icon.surface);
  icon.surface = nullptr;
  icon.tried = false;
  icon.applied = 0;
  icon.png = size == 0 ? nullptr : png;
  icon.size = png ? size : 0;
}

namespace detail {
int appIconAppliedForTesting() {
  AppIconState& icon = appIcon();
  std::lock_guard lock(icon.mutex);
  return icon.applied;
}
bool appIconDecodedForTesting() {
  AppIconState& icon = appIcon();
  std::lock_guard lock(icon.mutex);
  return icon.surface != nullptr;
}
}  // namespace detail

Appearance appearanceFromSdl(SDL_SystemTheme theme) {
  switch (theme) {
    case SDL_SYSTEM_THEME_LIGHT: return Appearance::Light;
    case SDL_SYSTEM_THEME_DARK: return Appearance::Dark;
    default: return Appearance::Unknown;
  }
}

std::vector<std::string> detail::languageTags(std::span<const LanguageAndCountry> locales) {
  std::vector<std::string> tags;
  for (const LanguageAndCountry& l : locales) {
    // "C" and "POSIX" are the C library's names for no language.
    if (l.language.empty() || l.language == "C" || l.language == "POSIX") continue;
    std::string tag(l.language);
    if (!l.country.empty()) tag.append("-").append(l.country);
    std::replace(tag.begin(), tag.end(), '_', '-');  // a script can come with either part
    if (std::find(tags.begin(), tags.end(), tag) == tags.end()) tags.push_back(std::move(tag));
  }
  return tags;
}

std::vector<std::string> preferredLanguages() {
  int count = 0;
  const std::unique_ptr<SDL_Locale*, decltype(&SDL_free)> locales(SDL_GetPreferredLocales(&count), &SDL_free);
  if (!locales) return {};
  std::vector<detail::LanguageAndCountry> list;
  for (int i = 0; i < count; ++i) {
    const SDL_Locale* l = locales.get()[i];
    list.push_back({l->language ? l->language : "", l->country ? l->country : ""});
  }
  return detail::languageTags(list);
}

Insets safeInsetsFromRect(int windowW, int windowH, const SDL_Rect& safe, float toLogical) {
  if (safe.w <= 0 || safe.h <= 0 || !std::isfinite(toLogical)) return {};
  const auto side = [toLogical](int coords) { return std::max(0.0f, static_cast<float>(coords) * toLogical); };
  return {side(safe.x), side(safe.y), side(windowW - (safe.x + safe.w)), side(windowH - (safe.y + safe.h))};
}

namespace {

std::optional<std::string> readFileAt(const std::string& path, std::size_t maxBytes);

// A rooted path ("/x", "\\x") or one with a drive ("C:x"): never retried under the base path.
[[maybe_unused]] bool isAbsolutePath(const std::string& p) {
  return p[0] == '/' || p[0] == '\\' || (p.size() > 1 && p[1] == ':');
}

}  // namespace

std::optional<std::string> readFile(const std::string& path, std::size_t maxBytes) {
  auto out = readFileAt(path, maxBytes);
#if !defined(SDL_PLATFORM_ANDROID) && !defined(SDL_PLATFORM_IOS)
  // A relative path that the working directory does not hold: next to the executable, where
  // wb_add_app's ASSETS are copied.
  if (!out && !path.empty() && !isAbsolutePath(path)) {
    if (const char* base = SDL_GetBasePath()) out = readFileAt(std::string(base) + path, maxBytes);
  }
#endif
  return out;
}

namespace {

std::optional<std::string> readFileAt(const std::string& path, std::size_t maxBytes) {
  // Only regular files: a FIFO's open blocks until a writer comes, and a device such as
  // /dev/zero never ends. Checked before opening.
  SDL_PathInfo info{};
  const bool known = SDL_GetPathInfo(path.c_str(), &info);
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
  // A relative path may be an APK asset or a bundle resource, which SDL_GetPathInfo need not know.
  if (known && info.type != SDL_PATHTYPE_FILE) return std::nullopt;
#else
  if (!known || info.type != SDL_PATHTYPE_FILE) return std::nullopt;
#endif
  SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "rb");
  if (!io) return std::nullopt;
  std::optional<std::string> out;
  const Sint64 size = SDL_GetIOSize(io);
  if (size >= 0 && static_cast<Uint64>(size) <= maxBytes) {
    // The size only screens the file: it is read to its real end in chunks, still capped. The
    // reserve is capped too (a sparse file can claim far more than memory holds); past it the
    // string grows as usual.
    constexpr Uint64 kMaxReserve = 1024 * 1024;
    std::string bytes;
    bytes.reserve(static_cast<std::size_t>(std::min(static_cast<Uint64>(size), kMaxReserve)));
    char buffer[64 * 1024];
    bool over = false;
    for (;;) {
      const std::size_t n = SDL_ReadIO(io, buffer, sizeof buffer);
      if (n > maxBytes - bytes.size()) {
        over = true;
        break;
      }
      bytes.append(buffer, n);
      if (n == 0) break;
    }
    if (!over && SDL_GetIOStatus(io) == SDL_IO_STATUS_EOF) out = std::move(bytes);
  }
  SDL_CloseIO(io);
  return out;
}

}  // namespace

bool writeFile(const std::string& path, std::span<const std::byte> data) {
  SDL_IOStream* io = SDL_IOFromFile(path.c_str(), "wb");
  if (!io) return false;
  const bool wrote = data.empty() || SDL_WriteIO(io, data.data(), data.size()) == data.size();
  // Closing flushes: its failure is a failed write too.
  const bool closed = SDL_CloseIO(io);
  return wrote && closed;
}

Platform::Platform() : wake_(std::make_shared<WakeState>()) {
  wake_->type = SDL_RegisterEvents(1);
  // Without the watch, background/foreground still arrive through processEvent, only later.
  if (!SDL_AddEventWatch(&Platform::lifecycleWatch, this))
    SDL_LogWarn(SDL_LOG_CATEGORY_VIDEO, "wb::sdl3: SDL_AddEventWatch failed: %s", SDL_GetError());
}

// May run on any thread, inside SDL_PushEvent or SDL_SendAppEvent (the wake hook pushes from
// posting threads, with no Context lock held): it only records the state and pushes the wake
// event, so the host's loop calls processEvent, which applies it. It never calls a Context
// method. The wake push re-enters the watch list (SDL's watch lock is recursive) before SDL
// queues the event being watched, so the wake event is queued ahead of a pushed copy.
bool SDLCALL Platform::lifecycleWatch(void* userdata, SDL_Event* e) {
  auto* self = static_cast<Platform*>(userdata);
  if (!self->manageLifecycle_) return true;
  if (e->type == SDL_EVENT_DID_ENTER_BACKGROUND)
    self->lifecycle_ = kBackground;
  else if (e->type == SDL_EVENT_WILL_ENTER_FOREGROUND)
    self->lifecycle_ = kForeground;
  else
    return true;
  self->wake_->push();
  return true;
}

Platform::~Platform() {
  SDL_RemoveEventWatch(&Platform::lifecycleWatch, this);
  while (!windows_.empty()) forget(windows_.begin(), true);
  for (auto& [id, g] : gamepads_) SDL_CloseGamepad(g);
  for (auto& [c, cur] : cursors_)
    if (cur) SDL_DestroyCursor(cur);
}

SDL_Window* Platform::makeWindow(const WindowDesc& desc, bool shown, float& factor) {
  const float scale = primaryContentScale();
  const bool preview = desc.kind == WindowKind::Preview;
  const bool limited = !preview && capabilities().windowLimits;
  const Size logical = limited ? detail::withinLimits(desc.size, desc.limits) : desc.size;
  const SDL_PropertiesID props = SDL_CreateProperties();
  if (!props) return nullptr;
  if (windowFlags_ != 0)  // SDL adds the properties below to them
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, static_cast<Sint64>(windowFlags_));
  SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, desc.title.c_str());
  SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, detail::sdlCoord(logical.w, 1.0f / scale));
  SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, detail::sdlCoord(logical.h, 1.0f / scale));
  SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_RESIZABLE_BOOLEAN, !preview && (!limited || desc.limits.resizable));
  SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIGH_PIXEL_DENSITY_BOOLEAN, true);
  SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_HIDDEN_BOOLEAN, !shown);
  if (desc.desktopPos && std::isfinite(desc.desktopPos->x) && std::isfinite(desc.desktopPos->y)) {
    // SDL's global window coordinates, as windowOrigin answers them.
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, detail::roundToInt(desc.desktopPos->x));
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, detail::roundToInt(desc.desktopPos->y));
  }
  if (preview) {
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_BORDERLESS_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_ALWAYS_ON_TOP_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_UTILITY_BOOLEAN, true);
    SDL_SetBooleanProperty(props, SDL_PROP_WINDOW_CREATE_FOCUSABLE_BOOLEAN, false);
  }
  SDL_Window* s = SDL_CreateWindowWithProperties(props);
  SDL_DestroyProperties(props);
  if (!s) return nullptr;
  applyAppIcon(s);
  // The pixel density is only known once the window exists: correct the size if the first guess
  // (density 1) was off, so that coords x factor = the requested logical size.
  factor = factorOf(s);
  const int cw = detail::sdlCoord(logical.w, factor), ch = detail::sdlCoord(logical.h, factor);
  int gw = 0, gh = 0;
  SDL_GetWindowSize(s, &gw, &gh);
  if (gw != cw || gh != ch) SDL_SetWindowSize(s, cw, ch);
  return s;
}

SDL_Window* Platform::openWindow(Window& w) {
  float factor = 1.0f;
  const WindowLimits limits{w.minSize(), w.maxSize(), w.resizable()};
  SDL_Window* s = makeWindow(WindowDesc{.title = w.title(), .size = w.size(), .limits = limits}, false, factor);
  if (!s) return nullptr;
  if (windows_.count(w.id())) detachWindow(w.id());
  map(w.id(), Entry{s, SDL_GetWindowID(s), true, factor, false, WindowKind::Normal, 0, std::nullopt});
  windows_[w.id()].limits.resizable = limits.resizable;  // created so
  setWindowLimits(w.id(), limits);
  w.applyState(WindowState::Normal);  // last: user code
  return s;
}

void Platform::attachWindow(Window& w, SDL_Window* host) {
  if (!host) return;
  if (windows_.count(w.id())) detachWindow(w.id());
  map(w.id(), Entry{host, SDL_GetWindowID(host), false, factorOf(host), false, WindowKind::Normal, 0, std::nullopt});
  setWindowLimits(w.id(), {w.minSize(), w.maxSize(), w.resizable()});
  w.applyState(detail::stateFromFlags(windows_[w.id()].stateFlags));  // last: user code
}

void Platform::map(WindowId id, const Entry& e) {
  Entry& mapped = windows_[id] = e;
  raise(mapped);  // a new window is on top
  // A hidden window's flags also hold the requests it applies at its show: its events tell then.
  const SDL_WindowFlags flags = SDL_GetWindowFlags(e.window);
  mapped.stateFlags = (flags & SDL_WINDOW_HIDDEN) ? 0 : flags & detail::kStateFlags;
  bySdlId_[e.sdlId] = id;
}

void Platform::forget(std::map<WindowId, Entry>::iterator it, bool swallow) {
  const WindowId id = it->first;
  const Entry e = it->second;
  bySdlId_.erase(e.sdlId);
  windows_.erase(it);
  // The renderer must release the window while SDL still owns it.
  // A throwing callback still gets the SDL window destroyed: rethrown, or swallowed when
  // swallow is set (destructor).
  try {
    if (windowDestroying_) windowDestroying_(id, e.window);
  } catch (...) {
    if (e.owned) SDL_DestroyWindow(e.window);
    if (swallow) return;
    throw;
  }
  if (e.owned) SDL_DestroyWindow(e.window);
}

void Platform::detachWindow(WindowId id) {
  auto it = windows_.find(id);
  if (it != windows_.end()) forget(it);
}

SDL_Window* Platform::sdlWindow(WindowId id) const {
  auto it = windows_.find(id);
  return it == windows_.end() ? nullptr : it->second.window;
}

std::optional<WindowId> Platform::windowId(SDL_WindowID id) const {
  auto it = bySdlId_.find(id);
  if (it == bySdlId_.end()) return std::nullopt;
  return it->second;
}

float Platform::displayScaleOf(SDL_Window* w) const {
  return displayScale_ ? *displayScale_ : SDL_GetWindowDisplayScale(w);
}

float Platform::factorOf(SDL_Window* w) const {
  return toLogicalFactor(SDL_GetWindowPixelDensity(w), displayScaleOf(w));
}

bool Platform::setDisplayScaleOverride(Context& ctx, std::optional<float> scale) {
  if (scale && (!std::isfinite(*scale) || !(*scale > 0.0f))) scale.reset();
  if (scale == displayScale_) return false;
  displayScale_ = scale;
  const bool changed = syncWindows(ctx);
  if (changed) ctx.requestRedraw();
  return changed;
}

bool Platform::syncWindows(Context& ctx) {
  std::vector<WindowId> gone;
  bool changed = false;
  for (auto& [id, e] : windows_) {
    Window* w = findWindow(ctx, id);
    if (!w) {
      gone.push_back(id);
      continue;
    }
    const float scale = displayScaleOf(e.window);
    if (std::isfinite(scale) && scale > 0.0f) {
      const float dpi = w->dpiScale();
      const Size size = w->size();
      if (dpi != scale) w->setDpiScale(scale);
      int pw = 0, ph = 0;
      if (SDL_GetWindowSizeInPixels(e.window, &pw, &ph)) detail::resizeToPixels(*w, pw, ph);
      changed |= w->dpiScale() != dpi || w->size().w != size.w || w->size().h != size.h;
    }
    e.factor = factorOf(e.window);
    if (e.factor != e.limitsFactor) convertLimits(e);  // another display or scale: the same logical limits
    int ww = 0, wh = 0;
    SDL_Rect safe{};
    if (SDL_GetWindowSize(e.window, &ww, &wh) && SDL_GetWindowSafeArea(e.window, &safe)) {
      const Insets before = w->safeInsets();
      w->setSafeInsets(safeInsetsFromRect(ww, wh, safe, e.factor));
      const Insets after = w->safeInsets();
      changed |= after.left != before.left || after.top != before.top || after.right != before.right ||
                 after.bottom != before.bottom;
    }
  }
  for (WindowId id : gone) detachWindow(id);
  return changed;
}

void Platform::setTextInput(WindowId id, const std::optional<TextInputOptions>& options) {
  auto it = windows_.find(id);
  if (it == windows_.end() || !it->second.window) return;
  SDL_Window* s = it->second.window;
  std::optional<TextInputOptions>& last = it->second.textInput;
  if (!options) {
    SDL_StopTextInput(s);
    last.reset();
    return;
  }
  // Changed hints while it runs: restart, so the keyboard is shown again with them.
  if (detail::sdlTextInputNeedsRestart(SDL_TextInputActive(s), last, *options)) SDL_StopTextInput(s);
  last = *options;
  const SDL_PropertiesID props = SDL_CreateProperties();
  if (!props) {
    SDL_StartTextInput(s);  // out of memory: text input without the hints
    return;
  }
  const detail::SdlTextInputProps p = detail::sdlTextInputProps(*options);
  SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_TYPE_NUMBER, p.type);
  SDL_SetBooleanProperty(props, SDL_PROP_TEXTINPUT_AUTOCORRECT_BOOLEAN, p.autocorrect);
  if (p.androidInputType != 0)
    SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_ANDROID_INPUTTYPE_NUMBER, p.androidInputType);
  if (p.capitalization >= 0) SDL_SetNumberProperty(props, SDL_PROP_TEXTINPUT_CAPITALIZATION_NUMBER, p.capitalization);
  SDL_StartTextInputWithProperties(s, props);
  SDL_DestroyProperties(props);
}

void Platform::setTextInputArea(WindowId id, const TextInputArea& area) {
  auto it = windows_.find(id);
  if (it == windows_.end()) return;
#if defined(SDL_PLATFORM_IOS)
  // A zero height turns off SDL's view shift on iOS; the Context's keyboard avoidance moves the
  // content instead (from the keyboard rectangle widgetbox::native reports).
  constexpr bool zeroHeight = true;
#else
  constexpr bool zeroHeight = false;
#endif
  const detail::SdlTextInputArea a =
      detail::sdlTextInputArea(area.rect, area.cursorX, it->second.factor, zeroHeight);
  const SDL_Rect r{a.rect.x, a.rect.y, a.rect.w, a.rect.h};
  SDL_SetTextInputArea(it->second.window, &r, a.cursor);
}

void Platform::clearComposition(WindowId id) {
  if (SDL_Window* s = sdlWindow(id)) SDL_ClearComposition(s);
}

void Platform::WakeState::push() {
  const Uint32 t = type.load();
  if (t == 0) return;
  if (pending.exchange(true)) return;
  SDL_Event ev;
  SDL_zero(ev);
  ev.type = t;
  if (!SDL_PushEvent(&ev)) pending = false;
}

std::function<void()> Platform::wakeHook() {
  return [st = wake_] { st->push(); };
}

Uint32 Platform::wakeEventType() const { return wake_->type; }

std::optional<WindowInfo> Platform::lookupWindow(Context& ctx, SDL_WindowID id) const {
  std::optional<WindowId> wid;
  if (id == 0) {
    // Gamepad events go to the focused window, else the first mapped one.
    if (SDL_Window* focus = SDL_GetKeyboardFocus()) wid = windowId(SDL_GetWindowID(focus));
    if (!wid && !windows_.empty()) wid = windows_.begin()->first;
  } else {
    wid = windowId(id);
  }
  if (!wid) return std::nullopt;
  const Window* w = findWindow(ctx, *wid);
  if (!w) return std::nullopt;
  return WindowInfo{*wid, windows_.at(*wid).factor, w->size()};
}

void Platform::applyLifecycle(Context& ctx, int state) {
  if (state == kBackground)
    ctx.suspend();
  else if (state == kForeground)
    ctx.resume();
}

bool Platform::processEvent(Context& ctx, const SDL_Event& e) {
  // Apply what the event watch recorded since the last call.
  applyLifecycle(ctx, lifecycle_.exchange(0));
  if (e.type == wake_->type.load()) {
    wake_->pending = false;
    return true;
  }
  if (detail::isStateEvent(e.type)) {
    if (auto id = windowId(e.window.windowID)) {
      SDL_WindowFlags& flags = windows_.at(*id).stateFlags;
      flags = detail::stateFlagsAfter(flags, e.type);
      const WindowState state = detail::stateFromFlags(flags);
      if (Window* w = findWindow(ctx, *id)) w->applyState(state);  // user code: the entry may go
    }
    // A shown window is also raised, below.
    if (e.type != SDL_EVENT_WINDOW_SHOWN) return true;
  }
  switch (e.type) {
    case SDL_EVENT_DID_ENTER_BACKGROUND:
      if (!manageLifecycle_) return false;
      applyLifecycle(ctx, kBackground);
      return true;
    case SDL_EVENT_WILL_ENTER_FOREGROUND:
      if (!manageLifecycle_) return false;
      applyLifecycle(ctx, kForeground);
      return true;
    case SDL_EVENT_WINDOW_DESTROYED:
      // Only a window destroyed behind the Platform's back is still mapped (a host window
      // destroyed without detachWindow). Its handle is gone, so drop the mapping without
      // the window-destroying handler.
      if (auto it = bySdlId_.find(e.window.windowID); it != bySdlId_.end()) {
        windows_.erase(it->second);
        bySdlId_.erase(it);
      }
      return true;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
    case SDL_EVENT_WINDOW_RESIZED:
    case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
    case SDL_EVENT_DISPLAY_ORIENTATION:
    case SDL_EVENT_DISPLAY_CONTENT_SCALE_CHANGED: syncWindows(ctx); return true;
    case SDL_EVENT_WINDOW_EXPOSED: ctx.requestRedraw(); return true;
    case SDL_EVENT_SYSTEM_THEME_CHANGED: ctx.setSystemAppearance(appearanceFromSdl(SDL_GetSystemTheme())); return true;
    case SDL_EVENT_WINDOW_SHOWN:
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
      // The stacking order windowAt follows; then handled as any other event.
      if (auto id = windowId(e.window.windowID))
        if (auto it = windows_.find(*id); it != windows_.end()) {
          raise(it->second);
          // On X11 and Wayland SDL sends a press next for each modifier that is already held.
          if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) ctx.keyboardFocusGained();
        }
      break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
      // SDL has just sent the ups of the keys still held: no input capture takes a modifier's.
      if (windowId(e.window.windowID)) ctx.keyboardFocusLost();
      // A sticky drag (the pick mode) whose app lost focus never gets its click: cancelled,
      // after the events already queued (a dropping click there wins), unless the focus went
      // to another of our windows. Then handled as any other event.
      if (ctx.dragSticky())
        ctx.post([this, &ctx, alive = std::weak_ptr<char>(alive_)] {
          if (!alive.expired() && ctx.dragSticky() && !ownsKeyboardFocus()) ctx.cancelDrag();
        });
      break;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
      if (auto id = windowId(e.window.windowID); id && closeRequested_) closeRequested_(*id);
      return true;
    case SDL_EVENT_GAMEPAD_ADDED:
      if (!gamepads_.count(e.gdevice.which))
        if (SDL_Gamepad* g = SDL_OpenGamepad(e.gdevice.which)) {
          gamepads_[e.gdevice.which] = g;
          const char* name = SDL_GetGamepadName(g);
          ctx.queueGamepadDevice({static_cast<int>(e.gdevice.which), true, gamepadTypeFromSdl(SDL_GetGamepadType(g)),
                                  name ? name : ""});
        }
      return true;
    case SDL_EVENT_GAMEPAD_REMOVED:
      if (auto it = gamepads_.find(e.gdevice.which); it != gamepads_.end()) {
        SDL_CloseGamepad(it->second);
        gamepads_.erase(it);
        ctx.queueGamepadDevice({static_cast<int>(e.gdevice.which), false, GamepadType::Generic, {}});
      }
      return true;
    default: break;
  }
  auto t = translateEvent(e, [&](SDL_WindowID id) { return lookupWindow(ctx, id); });
  if (!t) return false;
  ctx.queueEvent(t->window, std::move(t->event));
  return true;
}

void Platform::noteKeptInput(Context& ctx, const SDL_Event& e) {
  if (auto t = translateEvent(e, [&](SDL_WindowID id) { return lookupWindow(ctx, id); }))
    ctx.queueKeptInput(t->window, std::move(t->event));
}

namespace {

// What the layout gives at a place; SDLK_UNKNOWN when no key is there.
SDL_Keycode keycodeAt(Key position, SDL_Keycode (*layout)(SDL_Scancode)) {
    if (position == Key::Unknown) return SDLK_UNKNOWN;
    for (int i = 0; i < SDL_SCANCODE_COUNT; ++i)
        if (const auto code = static_cast<SDL_Scancode>(i); positionFromSdl(code) == position) return layout(code);
    return SDLK_UNKNOWN;
}

// As key events report it (SDL's key options applied).
SDL_Keycode currentLayout(SDL_Scancode s) { return SDL_GetKeyFromScancode(s, SDL_KMOD_NONE, true); }

}  // namespace

Key detail::keyAt(Key position, SDL_Keycode (*layout)(SDL_Scancode)) {
    const Key printed = keyFromSdl(keycodeAt(position, layout));
    return printed == Key::Unknown ? position : printed;
}

char32_t detail::upperLetter(char32_t c) {
    const auto in = [c](char32_t first, char32_t last) { return c >= first && c <= last; };
    const auto odd = [&](char32_t first, char32_t last) { return in(first, last) && c % 2 == 1; };
    const auto even = [&](char32_t first, char32_t last) { return in(first, last) && c % 2 == 0; };
    if (in('a', 'z') || (in(0xE0, 0xFE) && c != 0xF7)) return c - 0x20;
    if (c == 0xFF) return 0x178;
    // Pairs side by side, the capital first.
    if (odd(0x100, 0x12F) || odd(0x132, 0x137) || even(0x139, 0x148) || odd(0x14A, 0x177) || even(0x179, 0x17E) ||
        odd(0x1A0, 0x1A5) || c == 0x1B0 || even(0x1CD, 0x1DC) || odd(0x1DE, 0x1EF) || odd(0x1F8, 0x21F) ||
        odd(0x222, 0x233) || odd(0x460, 0x481) || odd(0x48A, 0x4BF) || even(0x4C1, 0x4CE) || odd(0x4D0, 0x52F) ||
        odd(0x1E00, 0x1E95) || odd(0x1EA0, 0x1EFF))
        return c - 1;
    if (c == 0x254) return 0x186;  // the open o and e of African keyboards, and the schwa
    if (c == 0x25B) return 0x190;
    if (c == 0x259) return 0x18F;
    // Greek, but for the sigma that ends a word.
    if (c == 0x3AC) return 0x386;
    if (in(0x3AD, 0x3AF)) return c - 0x25;
    if (in(0x3B1, 0x3CB) && c != 0x3C2) return c - 0x20;
    if (c == 0x3CC) return 0x38C;
    if (in(0x3CD, 0x3CE)) return c - 0x3F;
    // Cyrillic and Armenian.
    if (in(0x430, 0x44F)) return c - 0x20;
    if (in(0x450, 0x45F)) return c - 0x50;
    if (c == 0x4CF) return 0x4C0;
    if (in(0x561, 0x586)) return c - 0x30;
    return c;
}

std::string detail::keyLabel(Key position, SDL_Keycode (*layout)(SDL_Scancode)) {
    const SDL_Keycode c = keycodeAt(position, layout);
    // A space, control characters, and SDL's codes for keys without a character (above Unicode) have
    // names instead. An accent alone, of a dead key, can't be shown.
    if (c <= 0x20 || (c >= 0x7F && c <= 0xA0) || (c >= 0x300 && c <= 0x36F) || (c >= 0xD800 && c <= 0xDFFF) ||
        c > 0x10FFFF)
        return {};
    char utf8[5] = {};
    return std::string(utf8, SDL_UCS4ToUTF8(upperLetter(c), utf8));
}

Key Platform::keyAt(Key position) {
    return detail::keyAt(position, currentLayout);
}

std::string Platform::keyLabel(Key position) { return detail::keyLabel(position, currentLayout); }

bool Platform::supportsMultipleWindows() const {
  const char* p = SDL_GetPlatform();
  return !(p && (std::strcmp(p, "Android") == 0 || std::strcmp(p, "iOS") == 0));
}

namespace {

// Wayland gives clients no global window positions (2c's degraded Wayland mode).
bool positionsKnown() {
  const char* d = SDL_GetCurrentVideoDriver();
  return !(d && std::strcmp(d, "wayland") == 0);
}

// A hidden or minimized window is no drag destination.
bool onScreen(SDL_Window* w) { return (SDL_GetWindowFlags(w) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0; }

}  // namespace

std::optional<GestureSettings> Platform::gestureDefaults() const {
#if defined(__ANDROID__)
  return GestureSettings{.longPressSeconds = 0.4, .doubleTapSeconds = 0.3, .touchSlop = 8, .doubleTapSlop = 100,
                         .overscroll = Overscroll::Stretch, .haptics = true,
                         .selectionHandles = SelectionHandles::Teardrop};
#elif defined(__APPLE__) && TARGET_OS_IOS
  return GestureSettings{.longPressSeconds = 0.5, .doubleTapSeconds = 0.35, .touchSlop = 10, .doubleTapSlop = 32,
                         .overscroll = Overscroll::Bounce, .haptics = true,
                         .selectionHandles = SelectionHandles::Lollipop};
#else
  return GestureSettings{.longPressSeconds = 0.5, .doubleTapSeconds = 0.5, .touchSlop = 8, .doubleTapSlop = 16,
                         .overscroll = Overscroll::Bounce, .haptics = true,
                         .selectionHandles = SelectionHandles::Teardrop};
#endif
}

// Android and iOS follow the system text size (spec section 6); elsewhere the app opts in.
std::optional<TextScaleSettings> Platform::textScaleDefaults() const {
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IOS)
  return TextScaleSettings{.followSystem = true};
#else
  return std::nullopt;
#endif
}

PlatformCapabilities Platform::capabilities() const {
  return detail::platformCapabilities(!supportsMultipleWindows(), positionsKnown());
}

bool Platform::setWindowState(WindowId id, WindowState s) {
  if (s == WindowState::Fullscreen) return setWindowFullscreen(id, true);
  auto it = windows_.find(id);
  if (it == windows_.end() || it->second.kind == WindowKind::Preview) return false;
  if (!detail::windowStateOffered(s, !supportsMultipleWindows())) return false;
  // SDL keeps a hidden window's request for its show.
  switch (s) {
    case WindowState::Maximized: return SDL_MaximizeWindow(it->second.window);
    case WindowState::Minimized: return SDL_MinimizeWindow(it->second.window);
    default: return SDL_RestoreWindow(it->second.window);
  }
}

bool Platform::setWindowFullscreen(WindowId id, bool on) {
  auto it = windows_.find(id);
  if (it == windows_.end() || it->second.kind == WindowKind::Preview) return false;
  return SDL_SetWindowFullscreen(it->second.window, on);
}

void Platform::setManageLifecycle(bool on) { manageLifecycle_ = on; }
bool Platform::manageLifecycle() const { return manageLifecycle_; }

void Platform::setWindowCreatedHandler(std::function<void(WindowId, SDL_Window*)> handler) {
  windowCreated_ = std::move(handler);
}
void Platform::setWindowDestroyingHandler(std::function<void(WindowId, SDL_Window*)> handler) {
  windowDestroying_ = std::move(handler);
}
void Platform::setCloseRequestHandler(std::function<void(WindowId)> handler) { closeRequested_ = std::move(handler); }

void Platform::createWindow(WindowId id, const WindowDesc& desc) {
  float factor = 1.0f;
  // A Preview window follows the pointer from its first Move: never pending.
  const bool hidden = createHidden_ && desc.kind != WindowKind::Preview;
  SDL_Window* s = makeWindow(desc, !hidden, factor);
  if (!s) throw std::runtime_error(SDL_GetError());
  if (windows_.count(id)) detachWindow(id);
  map(id, Entry{s, SDL_GetWindowID(s), true, factor, hidden, desc.kind, 0, std::nullopt});
  windows_[id].limits.resizable = desc.limits.resizable;  // created so
  setWindowLimits(id, desc.limits);
  try {
    if (windowCreated_) windowCreated_(id, s);
  } catch (...) {
    // Context rolls the window back, so the SDL window must not outlive the throw.
    forget(windows_.find(id), true);
    throw;
  }
}

bool Platform::isPendingShow(WindowId id) const {
  auto it = windows_.find(id);
  return it != windows_.end() && it->second.pendingShow;
}

bool Platform::showPendingWindows() {
  bool any = false;
  for (auto& [id, e] : windows_) {
    if (!e.pendingShow) continue;
    e.pendingShow = false;
    SDL_ShowWindow(e.window);
    any = true;
  }
  return any;
}

void Platform::destroyWindow(WindowId id) { detachWindow(id); }

bool Platform::ownsKeyboardFocus() const {
  SDL_Window* focus = SDL_GetKeyboardFocus();
  return focus && windowId(SDL_GetWindowID(focus)).has_value();
}

void Platform::setWindowRect(WindowId id, Rect r) {
  auto it = windows_.find(id);
  if (it == windows_.end()) return;
  const float f = it->second.factor;
  SDL_SetWindowPosition(it->second.window, detail::roundToInt(static_cast<double>(r.x) / f),
                        detail::roundToInt(static_cast<double>(r.y) / f));
  SDL_SetWindowSize(it->second.window, detail::sdlCoord(r.w, f), detail::sdlCoord(r.h, f));
}

void Platform::setWindowLimits(WindowId id, const WindowLimits& limits) {
  auto it = windows_.find(id);
  if (it == windows_.end() || it->second.kind == WindowKind::Preview || !capabilities().windowLimits) return;
  Entry& e = it->second;
  const bool resizable = e.limits.resizable;
  e.limits = limits;
  // Only what was ever set here is applied: an attached window keeps the host's own rest.
  e.minSet = e.minSet || limits.min.w > 0.f || limits.min.h > 0.f;
  e.maxSet = e.maxSet || limits.max.w > 0.f || limits.max.h > 0.f;
  if (limits.resizable != resizable) SDL_SetWindowResizable(e.window, limits.resizable);
  convertLimits(e);
}

void Platform::convertLimits(Entry& e) {
  e.limitsFactor = e.factor;
  if (!e.minSet && !e.maxSet) return;
  const detail::SdlLimits asked = detail::sdlLimits(e.limits, e.factor);
  detail::SdlLimits now{};
  SDL_GetWindowMinimumSize(e.window, &now.minW, &now.minH);
  SDL_GetWindowMaximumSize(e.window, &now.maxW, &now.maxH);
  detail::SdlLimits next = now;
  if (e.minSet) next.minW = asked.minW, next.minH = asked.minH;
  if (e.maxSet) next.maxW = asked.maxW, next.maxH = asked.maxH;
  if (next.maxW > 0) next.maxW = std::max(next.maxW, next.minW);
  if (next.maxH > 0) next.maxH = std::max(next.maxH, next.minH);
  // SDL refuses a minimum above the current maximum and the reverse, so the maximum goes first
  // when the new minimum passes it. SDL resizes the window into the limits itself.
  if ((now.maxW > 0 && next.minW > now.maxW) || (now.maxH > 0 && next.minH > now.maxH)) {
    SDL_SetWindowMaximumSize(e.window, 0, 0);
    now.maxW = now.maxH = 0;
  }
  if (next.minW != now.minW || next.minH != now.minH) SDL_SetWindowMinimumSize(e.window, next.minW, next.minH);
  if (next.maxW != now.maxW || next.maxH != now.maxH) SDL_SetWindowMaximumSize(e.window, next.maxW, next.maxH);
}

bool Platform::setWindowSize(WindowId id, Size logical) {
  auto it = windows_.find(id);
  if (it == windows_.end() || it->second.kind == WindowKind::Preview || !capabilities().windowLimits) return false;
  const float f = it->second.factor;
  return SDL_SetWindowSize(it->second.window, detail::sdlCoord(logical.w, f), detail::sdlCoord(logical.h, f));
}

void Platform::setWindowTitle(WindowId id, std::string_view title) {
  if (SDL_Window* s = sdlWindow(id)) SDL_SetWindowTitle(s, std::string(title).c_str());
}

void Platform::setClipboardText(std::string_view text) { SDL_SetClipboardText(std::string(text).c_str()); }

std::string Platform::clipboardText() {
  char* t = SDL_GetClipboardText();
  if (!t) return {};
  std::string s(t);
  SDL_free(t);
  return s;
}

bool Platform::hasClipboardText() { return SDL_HasClipboardText(); }

// The global desktop space is SDL's global window coordinates (backend.hpp): positions and
// sizes as SDL reports them, never scaled per window.
std::optional<Vec2> Platform::windowOrigin(WindowId id) {
  auto it = windows_.find(id);
  if (it == windows_.end() || !positionsKnown() || !onScreen(it->second.window)) return std::nullopt;
  int x = 0, y = 0;
  if (!SDL_GetWindowPosition(it->second.window, &x, &y)) return std::nullopt;
  return Vec2{static_cast<float>(x), static_cast<float>(y)};
}

float Platform::windowScale(WindowId id) {
  auto it = windows_.find(id);
  if (it == windows_.end()) return 1.0f;
  return detail::desktopScale(it->second.factor);
}

// Cross-window drags also rely on SDL's mouse auto-capture (SDL_HINT_MOUSE_AUTO_CAPTURE, on by
// default and never changed here): the held button's Moves and Up keep arriving at the window
// the press began in, with coordinates outside it, which the drag session maps through these.
std::optional<WindowId> Platform::windowAt(Vec2 p) {
  if (!positionsKnown()) return std::nullopt;
  std::optional<WindowId> found;
  std::uint64_t foundSeq = 0;
  for (const auto& [id, e] : windows_) {
    if (e.kind == WindowKind::Preview || !onScreen(e.window)) continue;
    if (found && e.raiseSeq < foundSeq) continue;
    int x = 0, y = 0, w = 0, h = 0;
    if (!SDL_GetWindowPosition(e.window, &x, &y) || !SDL_GetWindowSize(e.window, &w, &h)) continue;
    const Rect r{static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h)};
    if (!r.contains(p)) continue;
    found = id;  // the most recently raised wins where windows overlap
    foundSeq = e.raiseSeq;
  }
  return found;
}

bool Platform::moveWindow(WindowId id, Vec2 d) {
  auto it = windows_.find(id);
  if (it == windows_.end() || !capabilities().moveWindows) return false;
  if (!std::isfinite(d.x) || !std::isfinite(d.y)) return false;
  return SDL_SetWindowPosition(it->second.window, detail::roundToInt(d.x), detail::roundToInt(d.y));
}

void Platform::raiseWindow(WindowId id) {
  auto it = windows_.find(id);
  if (it == windows_.end() || it->second.kind == WindowKind::Preview || !capabilities().raiseWindows) return;
  raise(it->second);
  SDL_RaiseWindow(it->second.window);
}

std::optional<Vec2> Platform::globalPointerPos() {
  if (!capabilities().globalPointer) return std::nullopt;
  float x = 0, y = 0;
  SDL_GetGlobalMouseState(&x, &y);
  if (!std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
  return Vec2{x, y};
}

bool Platform::setPointerCapture(WindowId id, bool on) {
  auto it = windows_.find(id);
  if (it == windows_.end() || !capabilities().pointerCapture) return false;
  if (on && SDL_GetMouseFocus() != it->second.window) return false;
  return SDL_CaptureMouse(on);
}

std::vector<Rect> Platform::displays() {
  std::vector<Rect> out;
  if (!capabilities().displays) return out;
  int n = 0;
  SDL_DisplayID* ids = SDL_GetDisplays(&n);
  if (!ids) return out;
  for (int i = 0; i < n; ++i) {
    SDL_Rect r{};
    if (!SDL_GetDisplayUsableBounds(ids[i], &r) || r.w <= 0 || r.h <= 0) continue;
    out.push_back({static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.w), static_cast<float>(r.h)});
  }
  SDL_free(ids);
  return out;
}

bool Platform::rumbleGamepad(int id, float low, float high, std::uint32_t ms) {
  if (id < 0) return false;
  auto it = gamepads_.find(static_cast<SDL_JoystickID>(id));
  if (it == gamepads_.end()) return false;
  // Context::rumble clamps to [0, 1]; clamped again for a direct caller.
  const auto strength = [](float v) {
    return static_cast<Uint16>(std::lround(std::clamp(std::isnan(v) ? 0.0f : v, 0.0f, 1.0f) * 65535.0f));
  };
  return SDL_RumbleGamepad(it->second, strength(low), strength(high), static_cast<Uint32>(ms));
}

void Platform::setGamepadPlayer(int id, int player) {
  if (id < 0) return;
  auto it = gamepads_.find(static_cast<SDL_JoystickID>(id));
  if (it == gamepads_.end()) return;
  SDL_SetGamepadPlayerIndex(it->second, player < 0 ? -1 : player);
}

void Platform::setCursor(Cursor c) {
  auto it = cursors_.find(c);
  if (it == cursors_.end()) it = cursors_.emplace(c, SDL_CreateSystemCursor(systemCursor(c))).first;
  if (it->second) SDL_SetCursor(it->second);
}

}  // namespace wb::sdl3
