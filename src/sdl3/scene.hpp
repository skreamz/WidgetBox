#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include <SDL3/SDL_gpu.h>

#include "widgetbox/backend.hpp"
#include "widgetbox/sdl3.hpp"

namespace wb::sdl3::detail {

// The scenes and world screens of an owning Renderer: who has one, the renderer's textures for
// them, and the calls into the app. GpuCore::record draws with it. One frame is a FrameScope:
//   FrameScope -> beginFrame -> prepare -> (command buffer) -> GpuCore::record -> submitted ->
//   the scope ends -> rethrow.
// The callbacks may change the registrations at any point of it, so the frame holds its scenes
// itself (frame_), and textures given up during it are released at its end (retired_).
class SceneHost {
public:
  struct Image {
    SDL_GPUTexture* texture = nullptr;
    std::uint32_t width = 0, height = 0;
  };

  explicit SceneHost(Renderer& renderer) : renderer_(renderer) {}
  ~SceneHost();  // the callbacks and textures go: the device must still exist
  SceneHost(const SceneHost&) = delete;
  SceneHost& operator=(const SceneHost&) = delete;

  // The device whose textures it makes, null for none.
  void setDevice(SDL_GPUDevice* device) { device_ = device; }
  // Tells every scene that the device goes, then releases every texture made on it. The device
  // must be idle.
  void loseDevice();

  void setScene(WindowId window, Scene scene);
  bool hasScene(WindowId window) const { return scenes_.contains(window); }
  void setWorldScreen(WindowId window) { worlds_.try_emplace(window); }
  void removeWorldScreen(WindowId window);
  bool isWorldScreen(WindowId window) const { return worlds_.contains(window); }
  std::size_t worldScreens() const { return worlds_.size(); }
  SDL_GPUTexture* worldTexture(WindowId window) const;

  class FrameScope {
  public:
    explicit FrameScope(SceneHost& host) : host_(host) {
      host_.busy_ = true;
      host_.error_ = nullptr;
    }
    ~FrameScope() { host_.endFrame(); }
    FrameScope(const FrameScope&) = delete;
    FrameScope& operator=(const FrameScope&) = delete;

  private:
    SceneHost& host_;
  };
  // Within a FrameScope or loseDevice: a callback may be running.
  bool busy() const { return busy_; }
  // Within loseDevice: outside a frame, with the old device idle. What is asked of the renderer
  // there is for the next device.
  bool losing() const { return losing_; }

  // Forgets the world screens whose window is no longer in the frames, and gives every world
  // screen, and every scene whose window `shows`, a texture of its frame's size. No command buffer
  // may be open.
  template <class Shows>
  void beginFrame(std::span<const FrameOutput> frames, Shows&& shows) {
    forgetGoneWorldScreens(frames);
    for (const FrameOutput& frame : frames) {
      if (isWorldScreen(frame.window)) sizeWorldScreen(frame);
      else if (hasScene(frame.window) && shows(frame.window)) addScene(frame);
    }
  }
  // Calls the frame's scenes' `prepare`. Throws what they throw.
  void prepare();
  // Where a world screen that must be drawn in this frame is drawn; nullopt for any other window.
  std::optional<RenderTarget> worldTarget(WindowId window) const;

  // For GpuCore::record. The image to show under a window, null for none: also the last picture of
  // a scene that its frame's `prepare` replaced.
  const Image* sceneImage(WindowId window) const;
  // The world screen's pass was recorded. Not `complete`: without an effect that may work the next
  // time, so the next frame draws it again.
  void worldScreenDrawn(WindowId window, bool complete);
  // Calls the window's `record`; an exception waits for rethrow().
  void recordScene(SDL_GPUCommandBuffer* cmd, WindowId window);
  // `record` is being called: the command buffer is open.
  bool recording() const { return recording_; }

  // Whether the frame reached the GPU. If not, its textures hold nothing.
  void submitted(bool ok);
  // The textures given up in this frame, which its end releases.
  std::size_t retiredTextures() const { return retired_.size(); }
  // Throws the first exception of the frame's `record` calls.
  void rethrow();

private:
  struct SceneEntry {
    WindowId window{};
    Scene scene;
    Image image;
    bool fresh = false;    // the image holds nothing yet
    bool removed = false;  // its callbacks are not called again
  };
  struct WorldEntry {
    Image image;
    std::uint64_t hash = 0;  // FrameOutput::contentHash of this frame
    std::uint64_t drawnHash = 0;
    // The frames that may still come without its window: one until the window has been in a frame,
    // because a screen set while a frame is painted is in the next one's list.
    int grace = 1;
    bool drawn = false;       // the texture holds drawnHash's content
    bool incomplete = false;  // but without an effect that failed
    bool inFrame = false;     // drawn by this frame, not submitted yet
  };

  void forgetGoneWorldScreens(std::span<const FrameOutput> frames);
  void sizeWorldScreen(const FrameOutput& frame);
  void addScene(const FrameOutput& frame);
  // Makes `image` the frame's size. False when it is no longer the same texture.
  bool resize(Image& image, const FrameOutput& frame);
  void retire(Image& image);
  void endFrame();
  SceneEntry* inFrame(WindowId window) const;

  Renderer& renderer_;  // for SceneFrame
  SDL_GPUDevice* device_ = nullptr;
  std::map<WindowId, std::shared_ptr<SceneEntry>> scenes_;
  std::map<WindowId, WorldEntry> worlds_;
  std::set<WindowId> failing_;  // the windows whose texture could not be made the last time
  std::vector<std::shared_ptr<SceneEntry>> frame_;   // this frame's scenes; keeps its capacity
  std::vector<std::shared_ptr<SceneEntry>> ending_;  // endFrame's scratch, the same
  std::vector<SDL_GPUTexture*> retired_;             // released at the end of the frame
  std::exception_ptr error_;
  bool busy_ = false;
  bool losing_ = false;
  bool recording_ = false;
};

}  // namespace wb::sdl3::detail
