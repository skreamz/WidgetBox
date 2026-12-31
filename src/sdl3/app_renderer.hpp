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
// From inside: what a scene's callback does during the backend's render() or present() comes in at
// once, before that call goes on, and so does all that a nested App::iterate() does. The Context puts
// off closing a window until its render() has returned, but not during present(). See each function.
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
  // when it cannot, with nothing of the window kept: the window is then destroyed again. With no
  // device (after a recreate that failed) it does not throw for that: it records the window, and the
  // recreate that succeeds claims it. From inside render() or present() it either takes the window,
  // for the next frame, or throws (SDL's does, from a scene's `prepare` and `record`).
  virtual void claimWindow(WindowId id, SDL_Window* window) = 0;
  // Lets go of the window, which is destroyed as soon as this returns: nothing may use it or its
  // surface afterwards. That holds from inside present() too, where the frame may have an image of the
  // window: present() goes on without it. Ignores an id it does not have: one whose claim threw comes
  // here too. Must not throw.
  virtual void releaseWindow(WindowId id) = 0;

  // Right after each Context::render() of a frame, also one that threw or that came while the device
  // was gone (then there may be no new frame to present). Returns whether any window got the frame.
  // When none did, nothing (vsync, the GPU) held the caller back, and the App waits before its next
  // frame. What a scene's callback throws may leave from here or from the backend's render(): either
  // way it leaves App::iterate(), the frame is not counted, and no window is shown for it. A throw
  // from here counts as no window.
  // A nested one (a callback that runs App::iterate) finds the frame half recorded: like a nested
  // render() it draws and presents nothing, and returns false.
  virtual bool present() = 0;

  // App::setVsync and vsync(): what was asked for, and what is in use. From inside render() or
  // present() it applies from the next frame on, or is refused (SDL's, from a scene's callback):
  // vsync() tells.
  virtual void setVsync(bool on) = 0;
  virtual bool vsync() const = 0;

  // While paused no new frame is acquired, recorded or submitted. Any thread; does not wait and
  // throws nothing. When it comes during render() or present(), that frame may still be finished. The
  // App's duty is to call enterBackground after it, never from inside it, also when a callback of the
  // frame runs App::iterate(); enterBackground then waits for the frame. (The App holds every lifecycle
  // event back during render(), present() and recreate(), so trimMemory and enterForeground never come
  // from inside them either.)
  virtual void setPaused(bool on) = 0;
  virtual bool paused() const = 0;
  // Waits until the GPU has done all that was submitted. Only on the owner thread, outside render(),
  // present() and recreate(), also while paused and before enterBackground: for a background event that
  // comes while the App is busy, whose watch must not return with a frame on the GPU. A device found
  // lost counts in failures(). Must not throw.
  virtual void waitForGpu() = 0;
  // Into the background, after Context::suspend() and setPaused(true): no GPU work is left when it
  // returns. It may come again without an enterForeground between. Must not throw.
  virtual void enterBackground() = 0;
  // Back, before setPaused(false) and Context::resume(). It may come without an enterBackground.
  // When it throws the App goes on all the same: it unpauses, resumes and tells the lifecycle handler,
  // and the error leaves the next App::iterate(). What is missing is then made at a later frame, or
  // counts as failures().
  virtual void enterForeground() = 0;

  // How many frames in a row a window on the screen did not get, so that it still shows an older
  // picture (or nothing): of the window with the fewest where there are several, 0 when each has the
  // last frame. A hidden, minimised or occluded window, one without an area or (Android) a native
  // window, a paused renderer, a lost device and a call from inside render() or present() count as 0;
  // a window that missed frames only while it was off the screen counts as 1 once it is back, and one
  // whose native window is another since the last frame as 1 too. A new size starts a window's count
  // again. The App asks before each wait and each frame. While it is not 0 the App asks for frames by
  // itself, at once after the first and then further and further apart (FramePacer::retryDelay): the
  // UI may be still, and nothing else would bring the picture.
  virtual std::uint32_t missedFrames() = 0;

  // Device loss (stepDeviceLoss): asked at the end of each App::iterate(), also after a frame that
  // threw, unless suspended or paused. Not by an iterate inside a frame.
  // The consecutive failed frames (one whose callback threw before anything was submitted counts when
  // the device turns out to be lost); 0 after a frame was submitted and after recreate. One that knows
  // that its device is lost may return DeviceLossPolicy::kFailedFrames (app_detail.hpp) or more, and
  // the device is made again at once.
  virtual std::uint32_t failures() = 0;
  // Whether a frame was submitted on the current device.
  virtual bool frameSubmitted() = 0;
  // Makes the device again, between Context::deviceLost() and resume(). The claimed windows stay
  // claimed: the App does not claim them again. False when it failed; it is then called again later.
  // Also false, with nothing done, from inside render() or present() (a nested App::iterate).
  virtual bool recreate() = 0;
  // Why the last recreate or the last frame failed. It ends the message with which the App gives up,
  // which also comes after re-creations that succeeded but never submitted a frame.
  virtual std::string error() = 0;
};

// SDL's renderer (sdl3::Renderer, owning); `debug` is RendererOptions::debug.
std::unique_ptr<AppRenderer> makeSdl3AppRenderer(bool debug);
// The same round an owning renderer that exists already, for the tests: open only sets vsync.
std::unique_ptr<AppRenderer> wrapSdl3Renderer(std::unique_ptr<sdl3::Renderer> renderer);
// The sdl3::Renderer in `r`; null before open, and when `r` is another kind.
sdl3::Renderer* sdl3RendererOf(AppRenderer& r);

}  // namespace wb::detail
