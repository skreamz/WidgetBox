#pragma once

// wb::App's renderer on wb::vulkan: one Device, Renderer and Presenter for all of the App's windows.
// The contract is wb::detail::AppRenderer's (src/sdl3/app_renderer.hpp).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <vulkan/vulkan_core.h>  // before SDL_vulkan.h, which otherwise declares its own handles

#include <SDL3/SDL.h>

#include "app_renderer.hpp"
#include "widgetbox/app_vulkan.hpp"
#include "widgetbox/backend.hpp"

namespace wb::vulkan::detail {

// SDL's Vulkan loader, which SDL counts: kept from the factory to the end of the App's renderer.
class Loader {
 public:
  Loader();  // throws Unavailable
  ~Loader();
  Loader(const Loader&) = delete;
  Loader& operator=(const Loader&) = delete;

  PFN_vkGetInstanceProcAddr getInstanceProcAddr() const { return proc_; }

 private:
  PFN_vkGetInstanceProcAddr proc_ = nullptr;
};

class VulkanAppRenderer final : public wb::detail::AppRenderer {
 public:
  // Loads the loader and makes the instance: throws Unavailable when there is none, or no device.
  explicit VulkanAppRenderer(AppRendererOptions options);
  ~VulkanAppRenderer() override;

  // Null before open.
  Device* device() const { return presenter_ ? device_.get() : nullptr; }
  Renderer* renderer() const { return renderer_.get(); }
  Presenter* presenter() const { return presenter_.get(); }
  // The surface it made for the window, null for one it does not have (or whose surface is lost).
  VkSurfaceKHR surface(WindowId id) const;

  // The native window behind an SDL window, null while it has none, is `of`'s answer from now on. On
  // Android the constructor sets it: the system takes the native windows away in the background and
  // when it makes the activity anew, and brings others. Elsewhere a window keeps its native window,
  // and so its surface, for life (SDL makes another only when the window's flags do not fit its
  // renderer, which windowFlags sees to), and only the test suite calls this.
  void followNativeWindows(std::function<void*(SDL_Window*)> of);

  // For the test suite: the log's clock (noteFrame) goes on by so many seconds.
  void skipLogTime(double seconds) { logTimeSkipped_ += seconds; }

  const void* kind() const override;
  SDL_WindowFlags windowFlags() const override { return SDL_WINDOW_VULKAN; }
  void open(WindowId main, SDL_Window* window, bool vsync) override;
  RendererBackend& backend() override { return backend_; }
  void claimWindow(WindowId id, SDL_Window* window) override;
  void releaseWindow(WindowId id) override;
  bool present() override;
  void setVsync(bool on) override { presenter_->setVsync(on); }
  bool vsync() const override { return presenter_->vsync(); }
  void setPaused(bool on) override { presenter_->setPaused(on); }
  bool paused() const override { return presenter_->paused(); }
  void waitForGpu() override;
  // Waits for the GPU, and where native windows are followed lets go of every swapchain and surface.
  void enterBackground() override;
  // New surfaces for the windows that have a native window again. It does not throw: one that cannot be
  // made is tried again before each frame, and logged like any other (noteFrame).
  void enterForeground() override;
  std::uint32_t missedFrames() override;
  std::uint32_t failures() override;
  bool frameSubmitted() override { return submitted_; }
  bool recreate() override;
  std::string error() override { return error_; }

 private:
  // What the Context draws with: the Renderer, without the windows that are not on the screen
  // (countsAsVisible). Their swapchains may have no image to give for as long as that lasts. The end
  // of an occlusion is an SDL_EVENT_WINDOW_EXPOSED on every system, which asks for a redraw; and one
  // that missed a frame meanwhile says so (missedFrames).
  // A window that shows and yet gets no image is waited for once, a quarter of a second, and then
  // only asked until it has one: the App paces itself.
  class Backend final : public RendererBackend {
   public:
    explicit Backend(VulkanAppRenderer& owner) : owner_(owner) {}
    void createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels) override;
    void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels) override;
    void destroyTexture(TextureId id) override;
    void prepareFrame(std::span<const FrameOutput> outputs) override;
    void render(std::span<const FrameOutput> outputs) override;
    std::size_t trimMemory() override;
    bool hasScene(WindowId window) const override;

   private:
    VulkanAppRenderer& owner_;
    std::vector<FrameOutput> shown_;  // empty between calls: it keeps its capacity
  };
  struct Claimed {
    WindowId id{};
    SDL_Window* window = nullptr;
    VkSurfaceKHR surface = VK_NULL_HANDLE;  // null once lost, until the next frame makes another
    void* native = nullptr;                 // where followed: the native window it had last (see above)
    VkExtent2D extent{};                    // what the Presenter was told
    bool waiting = false;                   // the Presenter does not have it yet: no device or native window
    bool stale = false;                     // it did not get the last frame
    std::uint32_t missed = 0;               // so many in a row, while it was on the screen
    bool failing = false;                   // the log has it, and it has not been well for long since
    std::uint32_t shown = 0;                // frames it got in a row, while failing
    double wellSince = 0;                   // when it got the first of them (logTime)
  };

  Claimed* find(WindowId id);
  static bool onScreen(const Claimed& w);
  // Whether the window can have a surface now. One that cannot misses nothing: it is drawn once the
  // system gives it a native window.
  bool hasNativeWindow(const Claimed& w) const { return !nativeWindowOf_ || nativeWindowOf_(w.window); }
  // Whether it has another native window than the one its surface was made for, and so shows nothing.
  bool nativeWindowMoved(const Claimed& w) const {
    return nativeWindowOf_ && hasNativeWindow(w) && nativeWindowOf_(w.window) != w.native;
  }
  // Lets go of the surface, and of the swapchain on it.
  void dropSurface(Claimed& w);
  // Drops a surface whose native window is gone or another by now.
  void followNativeWindow(Claimed& w);
  VkSurfaceKHR makeSurface(SDL_Window* window) const;
  bool deviceGone() const;
  // What the last present did.
  struct Outcome {
    bool reached = false, failed = false;
  };
  // Notes for each window whether it got the frame. `presented` is false for a frame that none of the
  // Presenter's windows was in.
  Outcome settle(bool presented);
  void noteFrame(Claimed& w, Presenter::Status status);
  double logTime() const;  // seconds
  // Destroys the window's surface if the Presenter has let go of it: the next frame makes another.
  void dropLostSurface(Claimed& w);
  // Before a frame, and on the way back from the background: the windows' sizes, and a surface or a
  // swapchain for those without.
  void refreshWindows();
  void repair(Claimed& w);
  bool hasShownWindow(const Frame& frame) const;
  // error() for a device that was lost while it drew.
  void noteLoss();

  AppRendererOptions options_;
  Loader loader_;  // before the Device: its functions come from it
  DeviceCreateInfo createInfo_;  // from the constructor to open
  std::unique_ptr<Device> device_;
  std::unique_ptr<Renderer> renderer_;
  std::unique_ptr<Presenter> presenter_;
  std::function<void*(SDL_Window*)> nativeWindowOf_;  // empty: they stay
  double logTimeSkipped_ = 0;
  std::vector<Claimed> windows_;  // a scene's callback changes it during present() and recreate()
  Backend backend_{*this};
  bool rendering_ = false, presenting_ = false;  // inside render(), present() or recreate()
  bool gone_ = false;       // recreate has let go of the old device and has no new one yet
  bool submitted_ = false;  // on the current device
  std::uint32_t failed_ = 0;
  std::string error_;
};

}  // namespace wb::vulkan::detail
