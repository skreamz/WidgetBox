// An app's own picture under a window's UI, and the world screens it shows (Renderer::setScene,
// setWorldScreen): their textures and the calls into the app. gpu_core.cpp draws them.
#include "scene.hpp"

#include <algorithm>
#include <utility>

#include <SDL3/SDL_log.h>

#include "gpu_core.hpp"
#include "widgetbox/context.hpp"
#include "widgetbox/world_screen.hpp"

namespace wb::sdl3 {

namespace {

bool refuseBorrowing(const detail::SceneHost* scenes, const char* what) {
  if (scenes) return false;
  SDL_SetError("wb::sdl3: %s needs an owning renderer", what);
  return true;
}

}  // namespace

void Renderer::setScene(WindowId window, Scene scene) {
  if (!refuseBorrowing(scenes_.get(), "setScene")) scenes_->setScene(window, std::move(scene));
}

bool Renderer::hasScene(WindowId window) const { return scenes_ && scenes_->hasScene(window); }

void Renderer::setWorldScreen(WorldScreen& screen) {
  if (refuseBorrowing(scenes_.get(), "setWorldScreen")) return;
  scenes_->setWorldScreen(screen.window().id());
  // Now, not in the frame that first draws one; createDevice does it for a later device.
  if (core_) core_->preparePipelines(kSceneFormat);
}

void Renderer::removeWorldScreen(WindowId window) {
  if (!refuseBorrowing(scenes_.get(), "removeWorldScreen")) scenes_->removeWorldScreen(window);
}

SDL_GPUTexture* Renderer::worldTexture(WindowId window) const {
  return scenes_ ? scenes_->worldTexture(window) : nullptr;
}

}  // namespace wb::sdl3

namespace wb::sdl3::detail {

SceneHost::~SceneHost() {
  for (auto& [window, entry] : scenes_) retire(entry->image);
  for (auto& [window, world] : worlds_) retire(world.image);
}

void SceneHost::retire(Image& image) {
  SDL_GPUTexture* texture = std::exchange(image, {}).texture;
  if (!texture) return;
  // Inside a frame the handle must stay valid: a `record` that fetched it before may still use it,
  // and so may a later pass. SDL defers only the GPU memory; it frees the handle at once.
  if (busy_) retired_.push_back(texture);
  else SDL_ReleaseGPUTexture(device_, texture);
}

bool SceneHost::resize(Image& image, const FrameOutput& frame) {
  const auto [w, h] = pixelExtent(frame.pixelSize);
  if (image.texture && image.width == w && image.height == h) return true;
  retire(image);
  if (w == 0 || h == 0) return false;
  // A limit of our own: what the common devices can do at least. SDL_GPU has none for a 2D texture, and
  // what a driver does with a larger one is not known here.
  constexpr std::uint32_t kMaxExtent = 16384;
  const bool fits = w <= kMaxExtent && h <= kMaxExtent;
  SDL_GPUTextureCreateInfo ti{};
  ti.type = SDL_GPU_TEXTURETYPE_2D;
  ti.format = Renderer::kSceneFormat;
  ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
  ti.width = w;
  ti.height = h;
  ti.layer_count_or_depth = 1;
  ti.num_levels = 1;
  // Null when it fails: tried again in the next frame, and said once until it works.
  if (SDL_GPUTexture* texture = fits ? SDL_CreateGPUTexture(device_, &ti) : nullptr) {
    image = {texture, w, h};
    failing_.erase(frame.window);
  } else if (failing_.insert(frame.window).second) {
    SDL_LogError(SDL_LOG_CATEGORY_GPU,
                 "wb::sdl3: the texture of a scene or world screen cannot be made (window %u, %u x %u): %s",
                 static_cast<unsigned>(frame.window), w, h, fits ? SDL_GetError() : "too large");
  }
  return false;
}

void SceneHost::setScene(WindowId window, Scene scene) {
  // Out of the map before its callbacks are destroyed: what they hold may call back here.
  std::shared_ptr<SceneEntry> old;
  if (const auto it = scenes_.find(window); it != scenes_.end()) {
    old = std::move(it->second);
    scenes_.erase(it);
    old->removed = true;
    // The frame may still show its image (see sceneImage): endFrame releases it.
    if (inFrame(window) != old.get()) retire(old->image);
  }
  if (!scene.record) return;
  auto entry = std::make_shared<SceneEntry>();
  entry->window = window;
  entry->scene = std::move(scene);
  scenes_[window] = std::move(entry);
}

void SceneHost::removeWorldScreen(WindowId window) {
  const auto it = worlds_.find(window);
  if (it == worlds_.end()) return;
  retire(it->second.image);
  worlds_.erase(it);
}

SDL_GPUTexture* SceneHost::worldTexture(WindowId window) const {
  const auto it = worlds_.find(window);
  return it != worlds_.end() && it->second.drawn ? it->second.image.texture : nullptr;
}

void SceneHost::loseDevice() {
  if (!device_) return;
  {
    const FrameScope scope(*this);
    losing_ = true;
    frame_.clear();
    for (const auto& [window, entry] : scenes_) frame_.push_back(entry);
    for (const auto& entry : frame_) {
      if (entry->removed || !entry->scene.deviceLost) continue;
      try {
        entry->scene.deviceLost();
      } catch (const std::exception& e) {
        SDL_LogError(SDL_LOG_CATEGORY_GPU, "wb::sdl3: Scene::deviceLost threw: %s", e.what());
      } catch (...) {
        SDL_LogError(SDL_LOG_CATEGORY_GPU, "wb::sdl3: Scene::deviceLost threw");
      }
    }
    for (auto& [window, entry] : scenes_) retire(entry->image);
    for (auto& [window, world] : worlds_) {
      retire(world.image);
      world.drawn = false;
    }
  }
  device_ = nullptr;
}

void SceneHost::forgetGoneWorldScreens(std::span<const FrameOutput> frames) {
  for (auto it = worlds_.begin(); it != worlds_.end();) {
    const bool there = std::ranges::any_of(frames, [&](const FrameOutput& f) { return f.window == it->first; });
    if (there || it->second.grace-- > 0) {
      ++it;
      continue;
    }
    retire(it->second.image);
    it = worlds_.erase(it);
  }
}

void SceneHost::sizeWorldScreen(const FrameOutput& frame) {
  WorldEntry& world = worlds_.at(frame.window);
  world.grace = 0;
  world.hash = frame.contentHash;
  world.inFrame = false;
  if (!resize(world.image, frame)) world.drawn = false;
}

void SceneHost::addScene(const FrameOutput& frame) {
  if (inFrame(frame.window)) return;
  const std::shared_ptr<SceneEntry>& entry = scenes_.at(frame.window);
  if (!resize(entry->image, frame)) entry->fresh = true;
  if (entry->image.texture) frame_.push_back(entry);
}

SceneHost::SceneEntry* SceneHost::inFrame(WindowId window) const {
  for (const auto& entry : frame_)
    if (entry->window == window) return entry.get();
  return nullptr;
}

void SceneHost::prepare() {
  // A callback may remove any scene, its own too: frame_ keeps them all to the frame's end.
  for (const auto& entry : frame_)
    if (!entry->removed && entry->scene.prepare) entry->scene.prepare(entry->image.width, entry->image.height);
}

std::optional<RenderTarget> SceneHost::worldTarget(WindowId window) const {
  const auto it = worlds_.find(window);
  if (it == worlds_.end()) return std::nullopt;
  const WorldEntry& world = it->second;
  if (!world.image.texture || (world.drawn && !world.incomplete && world.drawnHash == world.hash)) return std::nullopt;
  return RenderTarget{world.image.texture, Renderer::kSceneFormat, world.image.width, world.image.height, true,
                      {0, 0, 0, 0}};
}

const SceneHost::Image* SceneHost::sceneImage(WindowId window) const {
  const SceneEntry* entry = inFrame(window);
  if (!entry) return nullptr;
  // Replaced in `prepare`: the new scene starts in the next frame, and this one shows the last
  // picture (recordScene makes a fresh image black).
  if (entry->removed && !hasScene(window)) return nullptr;
  return &entry->image;
}

void SceneHost::worldScreenDrawn(WindowId window, bool complete) {
  const auto it = worlds_.find(window);
  if (it == worlds_.end()) return;
  WorldEntry& world = it->second;
  world.drawn = world.inFrame = true;
  world.incomplete = !complete;
  world.drawnHash = world.hash;
}

void SceneHost::recordScene(SDL_GPUCommandBuffer* cmd, WindowId window) {
  SceneEntry* entry = inFrame(window);
  if (!entry) return;
  if (entry->fresh) {
    // Never the memory's old content, when `record` draws nothing or not everywhere.
    SDL_GPUColorTargetInfo color{};
    color.texture = entry->image.texture;
    color.clear_color = {0, 0, 0, 1};
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color, 1, nullptr)) SDL_EndGPURenderPass(pass);
    entry->fresh = false;
  }
  if (entry->removed) return;
  recording_ = true;
  try {
    entry->scene.record({cmd, entry->image.texture, entry->image.width, entry->image.height, window, renderer_});
  } catch (...) {
    if (!error_) error_ = std::current_exception();
  }
  recording_ = false;
}

void SceneHost::submitted(bool ok) {
  if (ok) return;
  for (const auto& entry : frame_) entry->fresh = true;
  for (auto& [window, world] : worlds_)
    if (world.inFrame) world.drawn = false;
}

void SceneHost::rethrow() {
  if (std::exception_ptr error = std::exchange(error_, nullptr)) std::rethrow_exception(error);
}

void SceneHost::endFrame() {
  // A removed scene's callbacks are destroyed here, and what they hold may call back: not while
  // frame_ is being cleared.
  std::swap(frame_, ending_);
  for (const auto& entry : ending_)
    if (entry->removed) retire(entry->image);
  ending_.clear();
  for (SDL_GPUTexture* texture : retired_) SDL_ReleaseGPUTexture(device_, texture);
  retired_.clear();
  busy_ = losing_ = false;
}

}  // namespace wb::sdl3::detail
