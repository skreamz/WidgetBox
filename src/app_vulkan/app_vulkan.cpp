#include "widgetbox/app_vulkan.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "app_renderer_vulkan.hpp"

#include <SDL3/SDL_vulkan.h>

#include "app_detail.hpp"
#include "renderer_detail.hpp"

namespace wb::vulkan {

namespace detail {

namespace {

char vulkanKind = 0;  // not const: a linker may fold equal constants

[[noreturn]] void throwUnavailable(const std::string& why) { throw Unavailable("wb::App on Vulkan: " + why); }

void logMessage(MessageSeverity severity, std::string_view text) {
  SDL_LogMessage(SDL_LOG_CATEGORY_GPU,
                 severity == MessageSeverity::Error ? SDL_LOG_PRIORITY_ERROR : SDL_LOG_PRIORITY_WARN, "%.*s",
                 static_cast<int>(text.size()), text.data());
}

// Zero for a window without an area (a minimised one on some systems).
VkExtent2D pixelSize(SDL_Window* window) {
  int w = 0, h = 0;
  if (!SDL_GetWindowSizeInPixels(window, &w, &h) || w <= 0 || h <= 0) return {};
  return {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
}

bool sameExtent(VkExtent2D a, VkExtent2D b) { return a.width == b.width && a.height == b.height; }

// `flag` is true for the scope.
class Inside {
 public:
  explicit Inside(bool& flag) : flag_(flag), before_(std::exchange(flag, true)) {}
  ~Inside() { flag_ = before_; }
  Inside(const Inside&) = delete;
  Inside& operator=(const Inside&) = delete;

 private:
  bool& flag_;
  bool before_;
};

}  // namespace

Loader::Loader() {
  if (!SDL_Vulkan_LoadLibrary(nullptr)) throwUnavailable(std::string("SDL could not load Vulkan: ") + SDL_GetError());
  proc_ = reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
}

Loader::~Loader() { SDL_Vulkan_UnloadLibrary(); }

VulkanAppRenderer::VulkanAppRenderer(AppRendererOptions options) : options_(std::move(options)) {
  createInfo_.getInstanceProcAddr = loader_.getInstanceProcAddr();
  Uint32 count = 0;
  if (const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count))
    createInfo_.instanceExtensions.assign(names, names + count);
  createInfo_.validation = options_.validation;
  if (options_.onMessage) createInfo_.onMessage = options_.onMessage;
  else createInfo_.onMessage = logMessage;
  createInfo_.preferredDeviceName = options_.preferredDeviceName;
  std::string why;
  device_ = DeviceAccess::begin(createInfo_, why);
  if (!device_) throwUnavailable(why);
  if (options_.validation && !device_->validationActive())
    SDL_LogWarn(SDL_LOG_CATEGORY_GPU, "wb::App on Vulkan: the validation layer is not installed; running without it");
}

VulkanAppRenderer::~VulkanAppRenderer() {
  // The swapchains, then their surfaces; the windows, the instance and the loader still exist.
  presenter_.reset();
  renderer_.reset();
  for (const Claimed& w : windows_) device_->destroySurface(w.surface);
}

VkSurfaceKHR VulkanAppRenderer::surface(WindowId id) const {
  const auto it = std::ranges::find(windows_, id, &Claimed::id);
  return it == windows_.end() ? VK_NULL_HANDLE : it->surface;
}

const void* VulkanAppRenderer::kind() const { return &vulkanKind; }

VulkanAppRenderer::Claimed* VulkanAppRenderer::find(WindowId id) {
  const auto it = std::ranges::find(windows_, id, &Claimed::id);
  return it == windows_.end() ? nullptr : &*it;
}

VkSurfaceKHR VulkanAppRenderer::makeSurface(SDL_Window* window) const {
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  return SDL_Vulkan_CreateSurface(window, device_->instance(), nullptr, &surface) ? surface : VK_NULL_HANDLE;
}

bool VulkanAppRenderer::deviceGone() const { return gone_ || device_->lost() || renderer_->deviceLost(); }

void VulkanAppRenderer::open(WindowId main, SDL_Window* window, bool vsync) {
  Claimed w{.id = main, .window = window, .extent = pixelSize(window)};
  createInfo_.createSurface = [&](VkInstance instance) {
    return SDL_Vulkan_CreateSurface(window, instance, nullptr, &w.surface) ? w.surface : VK_NULL_HANDLE;
  };
  std::string why;
  SDL_ClearError();
  const bool made = DeviceAccess::finish(*device_, createInfo_, why);
  createInfo_ = {};
  if (w.surface) windows_.push_back(w);
  if (!made) throwUnavailable(w.surface ? why : why + ": " + SDL_GetError());
  renderer_ = Renderer::create(device_->rendererInfo(options_.framesInFlight), &why);
  if (!renderer_) throwUnavailable(why);
  PresenterCreateInfo info;
  info.surface = w.surface;
  info.window = main;
  info.extent = w.extent;
  info.vsync = vsync;
  info.hdr = options_.hdr;
  info.sdrWhiteScale = options_.sdrWhiteScale;
  info.preRotate = options_.preRotate;
  presenter_ = Presenter::create(*device_, *renderer_, info, &why);
  if (!presenter_) throwUnavailable(why);
}

void VulkanAppRenderer::claimWindow(WindowId id, SDL_Window* window) {
  if (find(id)) return;  // the main window: open took it
  Claimed w{.id = id, .window = window, .surface = makeSurface(window), .extent = pixelSize(window)};
  if (!w.surface) throw std::runtime_error(SDL_GetError());
  std::string why;
  if (!presenter_->addWindow({.surface = w.surface, .window = id, .extent = w.extent}, &why)) {
    // Without a device it waits for the next one (recreate).
    w.waiting = deviceGone();
    if (!w.waiting) {
      device_->destroySurface(w.surface);
      throw std::runtime_error(why);
    }
  }
  windows_.push_back(w);
}

void VulkanAppRenderer::releaseWindow(WindowId id) {
  const auto it = std::ranges::find(windows_, id, &Claimed::id);
  if (it == windows_.end()) return;
  const VkSurfaceKHR surface = it->surface;
  windows_.erase(it);
  presenter_->removeWindow(id);  // its scene's callbacks end here: they may come back into this object
  device_->destroySurface(surface);
}

void VulkanAppRenderer::repair(Claimed& w) {
  if (!w.waiting && w.surface) return;
  if (!w.surface) w.surface = makeSurface(w.window);
  if (!w.surface) return;  // tried again with the next frame
  if (w.waiting) w.waiting = !presenter_->addWindow({.surface = w.surface, .window = w.id, .extent = w.extent});
  else static_cast<void>(presenter_->setSurface(w.id, w.surface));  // present tries a swapchain that failed again
}

void VulkanAppRenderer::refreshWindows() {
  for (Claimed& w : windows_) {
    // Where the surface leaves its size to the app (Wayland), and also elsewhere: it is checked again.
    if (const VkExtent2D now = pixelSize(w.window); !sameExtent(now, w.extent)) {
      w.extent = now;
      presenter_->resize(w.id, now);
    }
    repair(w);
  }
}

VulkanAppRenderer::Outcome VulkanAppRenderer::settle() {
  Outcome o;
  for (Claimed& w : windows_) {
    if (w.waiting) continue;
    switch (presenter_->status(w.id)) {
      case Presenter::Status::Presented: o.reached = true; break;
      case Presenter::Status::Skipped: break;
      case Presenter::Status::OutOfDate: o.stale = true; break;
      case Presenter::Status::SurfaceLost:
        // The Presenter has let go of it.
        device_->destroySurface(std::exchange(w.surface, VK_NULL_HANDLE));
        o.stale = true;
        break;
      case Presenter::Status::Failed: o.failed = true; break;
      case Presenter::Status::DeviceLost: break;  // deviceGone
    }
  }
  if (o.reached) submitted_ = true;
  return o;
}

bool VulkanAppRenderer::hasShownWindow(const Frame& frame) const {
  return std::ranges::any_of(windows_, [&](const Claimed& w) {
    return !w.waiting && std::ranges::find(frame.windows(), w.id) != frame.windows().end();
  });
}

bool VulkanAppRenderer::present() {
  if (presenting_ || rendering_ || presenter_->paused() || deviceGone()) return false;
  const Inside inside(presenting_);
  Frame frame = renderer_->takeFrame();
  refreshWindows();
  // The Presenter would clear a window that is its only one and not in the frame: a hidden one, here.
  if (frame.empty() || !hasShownWindow(frame)) return false;
  Outcome o;
  try {
    presenter_->present(frame);
    o = settle();
    // The UI may not draw again for long, so a window whose swapchain or surface went gets the same
    // frame once more, and so does one that failed while others were shown. (One that failed alone
    // counts, and the App asks for a frame then.)
    if (!deviceGone() && (o.stale || (o.failed && o.reached))) {
      refreshWindows();
      const bool reached = o.reached;
      presenter_->present(frame);
      o = settle();
      o.reached = o.reached || reached;
    }
  } catch (...) {  // from a scene's callback: what the frame did besides counts all the same
    if (settle().reached) failed_ = 0;
    throw;
  }
  if (o.reached) {
    failed_ = 0;
  } else if (deviceGone()) {
    error_ = "the device was lost while a frame was drawn (VK_ERROR_DEVICE_LOST)";
  } else if (o.failed) {
    ++failed_;
    error_ = "Vulkan failed to draw or to present a frame";
  }
  return o.reached;
}

void VulkanAppRenderer::enterBackground() { static_cast<void>(device_->waitIdle()); }

std::uint32_t VulkanAppRenderer::failures() {
  // A lost device draws nothing more: enough of them for the App to make it again now.
  return deviceGone() ? std::max(failed_, wb::detail::DeviceLossPolicy::kFailedFrames) : failed_;
}

bool VulkanAppRenderer::recreate() {
  if (presenting_ || rendering_) return false;
  const Inside inside(presenting_);  // Scene::deviceLost may run the App's loop
  gone_ = true;
  presenter_->releaseDevice();
  renderer_->releaseDevice();
  if (!device_->recreateDevice(&error_)) return false;
  // The app's own targets come back as they were declared. A render pass went with the old device,
  // and with it the target.
  RendererCreateInfo info = device_->rendererInfo(options_.framesInFlight);
  for (Target& t : RendererAccess::state(*renderer_).targets) {
    if (t.presenterOwned || t.retired) continue;
    if (t.declared.renderPass) t.retired = true;
    else info.targets.push_back(t.declared);
  }
  if (!renderer_->recreate(info, &error_)) return false;
  if (!presenter_->recreate(*device_, *renderer_)) {
    error_ = "the swapchains could not be made on the new device";
    return false;
  }
  gone_ = false;
  submitted_ = false;
  failed_ = 0;
  for (Claimed& w : windows_) {
    // The Presenter forgets a surface that was lost meanwhile, and does not say so.
    if (!w.waiting && w.extent.width > 0 && !presenter_->target(w.id) &&
        presenter_->status(w.id) != Presenter::Status::Failed) {
      presenter_->surfaceLost(w.id);
      device_->destroySurface(std::exchange(w.surface, VK_NULL_HANDLE));
    }
    repair(w);
  }
  return true;
}

void VulkanAppRenderer::Backend::createTexture(TextureId id, const TextureDesc& desc,
                                               std::span<const std::byte> pixels) {
  owner_.renderer_->createTexture(id, desc, pixels);
}
void VulkanAppRenderer::Backend::updateTexture(TextureId id, int x, int y, int w, int h,
                                               std::span<const std::byte> pixels) {
  owner_.renderer_->updateTexture(id, x, y, w, h, pixels);
}
void VulkanAppRenderer::Backend::destroyTexture(TextureId id) { owner_.renderer_->destroyTexture(id); }
void VulkanAppRenderer::Backend::prepareFrame(std::span<const FrameOutput> outputs) {
  owner_.renderer_->prepareFrame(outputs);
}

void VulkanAppRenderer::Backend::render(std::span<const FrameOutput> outputs) {
  const Inside inside(owner_.rendering_);
  shown_.clear();
  for (const FrameOutput& o : outputs) {
    // One that is not claimed is a world screen's: always drawn.
    const Claimed* w = owner_.find(o.window);
    if (!w || getsFrames(SDL_GetWindowFlags(w->window))) shown_.push_back(o);
  }
  owner_.renderer_->render(shown_);
  shown_.clear();
}

std::size_t VulkanAppRenderer::Backend::trimMemory() { return owner_.renderer_->trimMemory(); }
bool VulkanAppRenderer::Backend::hasScene(WindowId window) const { return owner_.renderer_->hasScene(window); }

}  // namespace detail

namespace {

detail::VulkanAppRenderer* vulkanOf(App& app) {
  wb::detail::AppRenderer* r = wb::detail::AppAccess::renderer(app);
  return r && r->kind() == &detail::vulkanKind ? static_cast<detail::VulkanAppRenderer*>(r) : nullptr;
}

}  // namespace

std::function<std::unique_ptr<wb::detail::AppRenderer>()> appRenderer(AppRendererOptions options) {
  if (options.framesInFlight < 1 || options.framesInFlight > 8)
    throw std::invalid_argument("wb::vulkan::appRenderer: framesInFlight must be 1 to 8, not " +
                                std::to_string(options.framesInFlight));
  return [made = std::move(options)]() -> std::unique_ptr<wb::detail::AppRenderer> {
    return std::make_unique<detail::VulkanAppRenderer>(made);
  };
}

Renderer* rendererOf(App& app) {
  const auto* r = vulkanOf(app);
  return r ? r->renderer() : nullptr;
}
Presenter* presenterOf(App& app) {
  const auto* r = vulkanOf(app);
  return r ? r->presenter() : nullptr;
}
Device* deviceOf(App& app) {
  const auto* r = vulkanOf(app);
  return r ? r->device() : nullptr;
}

}  // namespace wb::vulkan
