#pragma once

// wb::App's renderer on wb::vulkan: one Device, Renderer and Presenter for all of the App's windows.
// The contract is wb::detail::AppRenderer's (src/sdl3/app_renderer.hpp).

#include <cstddef>
#include <cstdint>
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

// Whether a window with these flags gets frames: not a hidden or minimised one, whose swapchain may
// have no image to give for as long as that lasts. (An occluded one does: some drivers go on giving
// images, and the Presenter waits for one that does not only once.)
constexpr bool getsFrames(SDL_WindowFlags flags) {
  return (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0;
}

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
  void enterBackground() override;
  // A desktop window keeps its native window, and so its surface, for life: SDL makes another only when
  // the window's flags do not fit its renderer, which windowFlags sees to.
  void enterForeground() override {}
  std::uint32_t failures() override;
  bool frameSubmitted() override { return submitted_; }
  bool recreate() override;
  std::string error() override { return error_; }

 private:
  // What the Context draws with: the Renderer, without the windows that get no frames.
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
    VkExtent2D extent{};                    // what the Presenter was told
    bool waiting = false;                   // the Presenter does not have it yet: there was no device
  };

  Claimed* find(WindowId id);
  VkSurfaceKHR makeSurface(SDL_Window* window) const;
  bool deviceGone() const;
  // What the last present did.
  struct Outcome {
    bool reached = false, failed = false, stale = false;
  };
  Outcome settle();
  // Before a frame: the windows' sizes, and a surface or a swapchain for those without.
  void refreshWindows();
  void repair(Claimed& w);
  bool hasShownWindow(const Frame& frame) const;

  AppRendererOptions options_;
  Loader loader_;  // before the Device: its functions come from it
  DeviceCreateInfo createInfo_;  // from the constructor to open
  std::unique_ptr<Device> device_;
  std::unique_ptr<Renderer> renderer_;
  std::unique_ptr<Presenter> presenter_;
  std::vector<Claimed> windows_;  // a scene's callback changes it during present() and recreate()
  Backend backend_{*this};
  bool rendering_ = false, presenting_ = false;  // inside render(), present() or recreate()
  bool gone_ = false;       // recreate has let go of the old device and has no new one yet
  bool submitted_ = false;  // on the current device
  std::uint32_t failed_ = 0;
  std::string error_;
};

}  // namespace wb::vulkan::detail
