// The scenes and world screens of a Presenter (Presenter::setScene, setWorldScreen): who has one,
// their images, and the calls into the app. Internal, not installed. Render-thread state.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "renderer_detail.hpp"

namespace wb::vulkan::detail {

// One present is a FrameScope:
//   FrameScope -> beginFrame -> prepare -> (command buffer) -> drawWorldScreens -> record ->
//   sceneImage for each window's pass -> submitted -> the scope ends -> rethrow.
// The callbacks may change the registrations at any point of it, so the frame holds its scenes
// itself (frame_). The images are the renderer's: made and destroyed through its RendererState, and
// one given up goes when the slot recorded with last retires (RendererState::retireImage).
class SceneHost {
 public:
  explicit SceneHost(Renderer& renderer);
  SceneHost(const SceneHost&) = delete;
  SceneHost& operator=(const SceneHost&) = delete;

  // For SceneFrame.
  void setPresenter(Presenter& presenter) { presenter_ = &presenter; }

  void setScene(WindowId window, Scene scene);
  bool hasScene(WindowId window) const { return scenes_.contains(window); }
  bool empty() const { return scenes_.empty(); }
  void setWorldScreen(WindowId window);
  void removeWorldScreen(WindowId window);
  std::size_t worldScreens() const { return worlds_.size(); }
  WorldImage worldTexture(WindowId window) const;
  VkImage worldImage(WindowId window) const;

  // Tells every scene that the device goes, then destroys the images. The queue must be idle.
  void loseDevice();
  // Destroys every image now: the device is idle and goes, or the presenter does.
  void dropImages();
  // The presenter is destroyed: dropImages, forgets everything, the callbacks included, and retires
  // the world screens' target.
  void clear();
  // Makes the pipelines the world screens need, when there are any (a target of kSceneFormat, one
  // for all; Renderer::recreate rebuilds it). Says it when that fails; not for a frame to call,
  // which would try again every time.
  void ensureWorldTarget();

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
  // Within a FrameScope or loseDevice.
  bool busy() const { return busy_; }
  // A callback is running: what is called now, the app calls.
  bool calling() const { return calling_; }
  // Within loseDevice: what is asked of the presenter is for the next device.
  bool losing() const { return losing_; }

  // Forgets the world screens whose window is no longer in the frames, and gives every world
  // screen, and every scene whose window `shows`, an image of its window's size.
  template <class Shows>
  void beginFrame(const FrameData& data, Shows&& shows) {
    forgetGoneWorldScreens(data);
    for (const WindowSnapshot& w : data.captured()) {
      if (worlds_.contains(w.window)) sizeWorldScreen(w);
      else if (hasScene(w.window) && shows(w.window)) addScene(w);
    }
  }
  // Calls the frame's scenes' `prepare`. Throws what they throw.
  void prepare();
  // Records the world screens that must be drawn, their effects first (between beginEffects and
  // endEffects).
  void drawWorldScreens(const Frame& frame, const FrameData& data, VkCommandBuffer cmd, std::uint32_t slot);
  // Calls `record` of the scenes whose window `shows`, and leaves every image that will be shown in
  // SHADER_READ_ONLY_OPTIMAL. An exception waits for rethrow().
  template <class Shows>
  void record(VkCommandBuffer cmd, std::uint32_t slot, Shows&& shows) {
    // A scene removed in `prepare` is not shown; one replaced there is, with its last picture, for
    // the new one starts in the next frame. What a `record` removes is still shown.
    for (const std::shared_ptr<SceneEntry>& entry : frame_)
      entry->shown = shows(entry->window) && (!entry->removed || hasScene(entry->window));
    for (const std::shared_ptr<SceneEntry>& entry : frame_)
      if (entry->shown && shows(entry->window)) recordScene(cmd, slot, *entry);
  }
  // What to show under a window, once `record` is done with it: also the last picture of a scene
  // that its frame's `prepare` replaced. nullopt for none.
  std::optional<UnderImage> sceneImage(WindowId window) const;
  // The window has a scene, or had one when the frame began: it is cleared to opaque black.
  bool covers(WindowId window) const { return hasScene(window) || inFrame(window); }
  // Whether the frame reached the queue. If not, its images hold nothing.
  void submitted(bool ok);
  // Throws the first exception of the frame's `record` calls.
  void rethrow();

 private:
  struct SceneEntry {
    WindowId window{};
    Scene scene;
    PoolImage image;
    bool fresh = false;    // the image holds nothing yet, and is in no layout
    bool removed = false;  // its callbacks are not called again
    bool shown = false;    // the image is ready to be shown in this frame
  };
  struct WorldEntry {
    PoolImage image;
    std::uint64_t hash = 0;  // WindowSnapshot::contentHash of this frame
    std::uint64_t drawnHash = 0;
    // The frames that may still come without its window: one until the window has been in a frame,
    // because a screen set while a frame is painted is in the next one's list.
    int grace = 1;
    bool drawn = false;       // the image holds drawnHash's content
    bool incomplete = false;  // but without an effect that failed
    bool inFrame = false;     // drawn by this frame, not submitted yet
  };

  void forgetGoneWorldScreens(const FrameData& data);
  void sizeWorldScreen(const WindowSnapshot& window);
  void addScene(const WindowSnapshot& window);
  // Makes `image` the window's size, with `usage`. False when it is no longer the same image.
  bool resize(PoolImage& image, const WindowSnapshot& window, VkImageUsageFlags usage);
  // The window's image could not be made: says so, once until it could.
  void noImage(WindowId window, int w, int h);
  void retire(PoolImage& image);
  void recordScene(VkCommandBuffer cmd, std::uint32_t slot, SceneEntry& entry);
  void clearImage(VkCommandBuffer cmd, VkImage image, VkImageLayout next);
  // Calls into the app.
  template <class Call>
  void call(Call&& callback);
  void endFrame();
  SceneEntry* inFrame(WindowId window) const;
  void publishSceneWindows();  // what Renderer::hasScene reads

  Renderer& renderer_;
  RendererState& rs_;
  Presenter* presenter_ = nullptr;
  std::map<WindowId, std::shared_ptr<SceneEntry>> scenes_;
  std::map<WindowId, WorldEntry> worlds_;
  std::set<WindowId> failing_;  // the windows whose image could not be made the last time
  std::optional<TargetId> worldTarget_;
  std::uint64_t lastFrame_ = 0;                      // the newest frame seen: one presented again is no other
  std::vector<std::shared_ptr<SceneEntry>> frame_;   // this frame's scenes; keeps its capacity
  std::vector<std::shared_ptr<SceneEntry>> ending_;  // endFrame's scratch, the same
  std::exception_ptr error_;
  bool busy_ = false;
  bool calling_ = false;
  bool losing_ = false;
};

}  // namespace wb::vulkan::detail
