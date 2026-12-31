// wb::App on SDL's renderer.
#include "app_renderer.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

#include <widgetbox/sdl3.hpp>

#include "app_detail.hpp"
#include "renderer_access.hpp"

namespace wb::detail {

namespace {

char sdl3Kind = 0;  // not const: a linker may fold equal constants

[[noreturn]] void throwSdlError() { throw std::runtime_error(SDL_GetError()); }

using Access = sdl3::detail::RendererAccess;

class Sdl3AppRenderer final : public AppRenderer {
public:
  explicit Sdl3AppRenderer(bool debug) : debug_(debug) {}
  explicit Sdl3AppRenderer(std::unique_ptr<sdl3::Renderer> renderer) : renderer_(std::move(renderer)) {}

  sdl3::Renderer* renderer() const { return renderer_.get(); }

  const void* kind() const override { return &sdl3Kind; }
  SDL_WindowFlags windowFlags() const override { return 0; }  // SDL_GPU needs none
  void open(WindowId, SDL_Window*, bool vsync) override {
    if (!renderer_) renderer_ = sdl3::Renderer::createOwning({.debug = debug_});
    if (!renderer_) throwSdlError();
    renderer_->setVsync(vsync);
  }
  RendererBackend& backend() override { return *renderer_; }
  void claimWindow(WindowId id, SDL_Window* window) override {
    if (!renderer_->claimWindow(id, window)) throwSdlError();
  }
  void releaseWindow(WindowId id) override {
    renderer_->releaseWindow(id);
    std::erase_if(windows_, [id](const Window& w) { return w.id == id; });
  }
  // Context::render() has presented it.
  bool present() override {
    if (!Access::busy(*renderer_)) noteFrame();
    return Access::reachedWindow(*renderer_);
  }
  void setVsync(bool on) override { renderer_->setVsync(on); }
  bool vsync() const override { return renderer_->vsync(); }
  void setPaused(bool on) override { renderer_->setPaused(on); }
  bool paused() const override { return renderer_->paused(); }
  void waitForGpu() override { renderer_->waitIdle(); }
  void enterBackground() override { waitForGpu(); }
  void enterForeground() override {}  // a new surface is claimed at the next frame (reclaimMovedSurfaces)
  // A frame that failed as a whole counts in failures(), and the App asks for the next one then.
  // SDL does not tell when a frame that had an image was not presented after all (from Vulkan's present
  // VK_ERROR_OUT_OF_DATE_KHR or VK_ERROR_SURFACE_LOST_KHR): when neither a new size nor (Android) another
  // surface comes with it, the older picture stays until something else asks for a frame.
  // The tries may meet two defects of SDL 3.4.22, after a driver failure that is rare: D3D12 frees the
  // swapchain's texture containers before ResizeBuffers, and when that fails the next acquire frees them
  // again (SDL_gpu_d3d12.c:6931-6954); Vulkan destroys a lost surface, and when it cannot make another
  // the next acquire destroys the old handle again (SDL_gpu_vulkan.c:10139-10153). To let go of the window
  // instead destroys the same objects, so nothing here can avoid it.
  std::uint32_t missedFrames() override {
    if (renderer_->paused() || !renderer_->device() || Access::busy(*renderer_)) return 0;
    std::uint32_t fewest = 0;
    for (const auto& [id, window] : Access::windows(*renderer_)) {
      Window& w = of(id);
      fewest = WindowMisses::fewest(
          fewest, w.misses.count(onScreen(w, window), Access::surfaceMoved(*renderer_, id, window)));
    }
    return fewest;
  }
  std::uint32_t failures() override { return renderer_->consecutiveFrameFailures(); }
  bool frameSubmitted() override { return renderer_->submittedFrames() > 0; }
  bool recreate() override {
    if (!renderer_->recreateDevice()) return false;
    for (Window& w : windows_) w.misses.restart();
    return true;
  }
  std::string error() override { return SDL_GetError(); }

private:
  struct Window {
    WindowId id{};
    int width = 0, height = 0;  // in pixels, in the last frame
    WindowMisses misses{};
  };
  Window& of(WindowId id) {
    const auto it = std::ranges::find(windows_, id, &Window::id);
    return it != windows_.end() ? *it : windows_.emplace_back(Window{.id = id});
  }

  // Whether the window is on the screen, with an area (that of the last frame) and a surface to draw in.
  bool onScreen(const Window& w, SDL_Window* window) const {
    return w.width > 0 && w.height > 0 && countsAsVisible(SDL_GetWindowFlags(window)) &&
           Access::hasSurface(*renderer_, window);
  }

  // Which windows got the frame that Context::render() has just drawn. The renderer has no image noted
  // for any of them when it was paused, had no device, failed, or a scene's `prepare` threw. That makes
  // no window lack the picture (Scene: no frame comes by itself then); one that lacks it already is tried
  // later each time, but for the first two, where nothing was tried.
  void noteFrame() {
    using Image = Access::Image;
    using Got = WindowMisses::Frame;
    for (const auto& [id, window] : Access::windows(*renderer_)) {
      const Image image = Access::image(*renderer_, id);
      Window& w = of(id);
      int width = 0, height = 0;
      SDL_GetWindowSizeInPixels(window, &width, &height);
      if (width != w.width || height != w.height) {
        w.width = width;
        w.height = height;
        w.misses.restart();
      }
      if (image == Image::None) {
        if (!renderer_->paused() && renderer_->device()) w.misses.onNoFrame(onScreen(w, window));
        continue;
      }
      Got got = Got::Missed;
      if (image == Image::Got) got = Got::Shown;
      // One whose new surface could not be claimed is in the log already.
      else if (image == Image::Refused && !Access::reclaimFailed(*renderer_, id)) got = Got::Broken;
      if (w.misses.onFrame(got, onScreen(w, window), static_cast<double>(SDL_GetTicksNS()) / 1e9))
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION,
                    "wb::App: the window \"%s\" cannot be drawn; the App keeps trying (%s)",
                    SDL_GetWindowTitle(window), Access::refusal(*renderer_).c_str());
    }
  }

  bool debug_ = false;
  std::unique_ptr<sdl3::Renderer> renderer_;  // null until open
  std::vector<Window> windows_;               // those that were in a frame
};

}  // namespace

std::unique_ptr<AppRenderer> makeSdl3AppRenderer(bool debug) { return std::make_unique<Sdl3AppRenderer>(debug); }

std::unique_ptr<AppRenderer> wrapSdl3Renderer(std::unique_ptr<sdl3::Renderer> renderer) {
  return std::make_unique<Sdl3AppRenderer>(std::move(renderer));
}

sdl3::Renderer* sdl3RendererOf(AppRenderer& r) {
  return r.kind() == &sdl3Kind ? static_cast<Sdl3AppRenderer&>(r).renderer() : nullptr;
}

}  // namespace wb::detail
