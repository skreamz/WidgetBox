// wb::App on SDL's renderer.
#include "app_renderer.hpp"

#include <stdexcept>
#include <utility>

#include <widgetbox/sdl3.hpp>

#include "renderer_access.hpp"  // reachedWindow

namespace wb::detail {

namespace {

char sdl3Kind = 0;  // not const: a linker may fold equal constants

[[noreturn]] void throwSdlError() { throw std::runtime_error(SDL_GetError()); }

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
  void releaseWindow(WindowId id) override { renderer_->releaseWindow(id); }
  // Context::render() has presented it.
  bool present() override { return sdl3::detail::RendererAccess::reachedWindow(*renderer_); }
  void setVsync(bool on) override { renderer_->setVsync(on); }
  bool vsync() const override { return renderer_->vsync(); }
  void setPaused(bool on) override { renderer_->setPaused(on); }
  bool paused() const override { return renderer_->paused(); }
  void waitForGpu() override { renderer_->waitIdle(); }
  void enterBackground() override { waitForGpu(); }
  void enterForeground() override {}  // a new surface is claimed at the next frame (reclaimMovedSurfaces)
  std::uint32_t missedFrames() override { return 0; }  // it does not tell which window went without
  std::uint32_t failures() override { return renderer_->consecutiveFrameFailures(); }
  bool frameSubmitted() override { return renderer_->submittedFrames() > 0; }
  bool recreate() override { return renderer_->recreateDevice(); }
  std::string error() override { return SDL_GetError(); }

private:
  bool debug_ = false;
  std::unique_ptr<sdl3::Renderer> renderer_;  // null until open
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
