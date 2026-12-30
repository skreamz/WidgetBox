#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <SDL3/SDL.h>

#include <widgetbox/backend.hpp>

namespace wb::sdl3 {
class Renderer;
}

namespace wb::detail {

// What wb::App asks of the renderer that draws its windows. SDL's is app_renderer_sdl3.cpp;
// AppOptions::renderer makes another. Not public API.
//
// Threads: setPaused may come from any thread, while the owner thread (the one that constructed the
// App) is anywhere in the App, also inside another function of this object: a lifecycle event raised
// elsewhere pauses at once. Every other function is called on the owner thread only.
//
// Life: AppOptions::renderer makes it once SDL is up and before any window exists. Then come
// windowFlags, the main window, open, claimWindow for that window, backend. Its destructor runs also
// when one of those threw, or was never reached: after the Context is gone, and while SDL and every
// window it still has exist. It lets go of those windows. Nothing calls it from another thread then.
class AppRenderer {
public:
  AppRenderer() = default;
  virtual ~AppRenderer() = default;
  AppRenderer(const AppRenderer&) = delete;
  AppRenderer& operator=(const AppRenderer&) = delete;

  // Which implementation this is: the address of a variable of its own (rendererOf), without RTTI.
  virtual const void* kind() const = 0;
  // Added to every window that the Platform creates. Asked once, before the first one.
  virtual SDL_WindowFlags windowFlags() const = 0;

  // Creates the device, for the main window: `window` is hidden still. Called once. Throws when it
  // cannot, and the App's constructor passes that on.
  virtual void open(WindowId main, SDL_Window* window, bool vsync) = 0;
  // What the Context draws with, and trims when memory is low (RendererBackend::trimMemory). Only
  // after open; the same object for as long as this one lives, also over recreate.
  virtual RendererBackend& backend() = 0;

  // Presents `window` under `id` from now on: the main window right after open (which may have taken
  // it already), and each OS window opened later, which is hidden still or a drag's preview. Throws
  // when it cannot, with nothing of the window kept: the window is then destroyed again.
  virtual void claimWindow(WindowId id, SDL_Window* window) = 0;
  // Lets go of the window, which is destroyed next. Ignores an id it does not have: one whose claim
  // threw comes here too.
  virtual void releaseWindow(WindowId id) = 0;

  // Right after each Context::render() of a frame, also one that threw (then there may be no new
  // frame to present). Returns whether any window got the frame. When none did, nothing (vsync, the
  // GPU) held the caller back, and the App waits before its next frame. What a scene's callback
  // throws may leave from here or from the backend's render(): either way it leaves App::iterate(),
  // the frame is not counted, and no window is shown for it. A throw from here counts as no window.
  virtual bool present() = 0;

  // App::setVsync and vsync(): what was asked for, and what is in use.
  virtual void setVsync(bool on) = 0;
  virtual bool vsync() const = 0;

  // While paused nothing is acquired, recorded or submitted. Any thread; does not wait and throws
  // nothing.
  virtual void setPaused(bool on) = 0;
  virtual bool paused() const = 0;
  // Into the background, after Context::suspend() and setPaused(true): no GPU work is left when it
  // returns. It may come again without an enterForeground between.
  virtual void enterBackground() = 0;
  // Back, before setPaused(false) and Context::resume(). It may come without an enterBackground.
  virtual void enterForeground() = 0;

  // Device loss (stepDeviceLoss): asked after every step of the loop.
  // The consecutive failed frames; 0 after a frame was submitted and after recreate.
  virtual std::uint32_t failures() = 0;
  // Whether a frame was submitted on the current device.
  virtual bool frameSubmitted() = 0;
  // Makes the device again, between Context::deviceLost() and resume(). The claimed windows stay
  // claimed: the App does not claim them again. False when it failed; it is then called again later.
  virtual bool recreate() = 0;
  // Why the last recreate failed.
  virtual std::string error() = 0;
};

// SDL's renderer (sdl3::Renderer, owning); `debug` is RendererOptions::debug.
std::unique_ptr<AppRenderer> makeSdl3AppRenderer(bool debug);
// The same round an owning renderer that exists already, for the tests: open only sets vsync.
std::unique_ptr<AppRenderer> wrapSdl3Renderer(std::unique_ptr<sdl3::Renderer> renderer);
// The sdl3::Renderer in `r`; null before open, and when `r` is another kind.
sdl3::Renderer* sdl3RendererOf(AppRenderer& r);

}  // namespace wb::detail
