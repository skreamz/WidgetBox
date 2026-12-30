// An app's own picture under a window's UI, and the world screens it shows (Presenter::setScene,
// setWorldScreen): their images, the barriers around them and the calls into the app. presenter.cpp
// puts them into its frame.
#include "scene.hpp"

#include <cmath>
#include <utility>

namespace wb::vulkan::detail {

namespace {

constexpr VkImageLayout kAttachment = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr VkImageLayout kCopyDst = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
constexpr VkImageUsageFlags kWorldUsage =
    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
constexpr VkImageUsageFlags kSceneUsage = kWorldUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

VkExtent2D extentOf(const PoolImage& image) {
  return {static_cast<std::uint32_t>(image.w), static_cast<std::uint32_t>(image.h)};
}

}  // namespace

SceneHost::SceneHost(Renderer& renderer) : renderer_(renderer), rs_(RendererAccess::state(renderer)) {}

void SceneHost::publishSceneWindows() {
  const std::lock_guard lock(rs_.sceneWindowsMutex);
  rs_.sceneWindows.clear();
  for (const auto& [window, entry] : scenes_) rs_.sceneWindows.push_back(window);
}

template <class Call>
void SceneHost::call(Call&& callback) {
  struct Calling {
    bool& flag;
    explicit Calling(bool& f) : flag(f) { flag = true; }
    ~Calling() { flag = false; }
  } const calling(calling_);
  callback();
}

void SceneHost::retire(PoolImage& image) {
  if (!image.texture.image) return;
  rs_.forgetView(image.texture.view);
  rs_.retireImage(image);
}

void SceneHost::noImage(WindowId window, int w, int h) {
  if (!failing_.insert(window).second) return;
  rs_.warn("wb::vulkan: the image of a scene or world screen cannot be made (window " +
           std::to_string(static_cast<std::uint32_t>(window)) + ", " + std::to_string(w) + " x " + std::to_string(h) +
           (w > rs_.imageExtentLimit || h > rs_.imageExtentLimit ? ": larger than the device's images)"
                                                                 : ": out of memory)"));
}

bool SceneHost::resize(PoolImage& image, const WindowSnapshot& window, VkImageUsageFlags usage) {
  const int w = static_cast<int>(std::lround(std::clamp(window.pixelSize.w, 0.f, 65536.f)));
  const int h = static_cast<int>(std::lround(std::clamp(window.pixelSize.h, 0.f, 65536.f)));
  if (image.texture.image && image.w == w && image.h == h) return true;
  retire(image);
  if (w <= 0 || h <= 0) return false;
  // No image when this fails: tried again in the next frame.
  if (w <= rs_.imageExtentLimit && h <= rs_.imageExtentLimit &&
      rs_.createTexture({w, h, PixelFormat::RGBA8}, image.texture, usage, Presenter::kSceneFormat)) {
    image.w = w;
    image.h = h;
  } else {
    noImage(window.window, w, h);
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
    // The frame may still show its image (see sceneImage): endFrame retires it.
    if (inFrame(window) != old.get()) retire(old->image);
  }
  if (scene.record) {
    auto entry = std::make_shared<SceneEntry>();
    entry->window = window;
    entry->scene = std::move(scene);
    scenes_[window] = std::move(entry);
  }
  publishSceneWindows();
}

void SceneHost::setWorldScreen(WindowId window) {
  // Now, not in the frame that first draws one. Not again for a screen it has: a host may set it in
  // every frame.
  if (worlds_.try_emplace(window).second) ensureWorldTarget();
}

void SceneHost::removeWorldScreen(WindowId window) {
  const auto it = worlds_.find(window);
  if (it == worlds_.end()) return;
  retire(it->second.image);
  worlds_.erase(it);
}

WorldImage SceneHost::worldTexture(WindowId window) const {
  const auto it = worlds_.find(window);
  if (it == worlds_.end() || !it->second.drawn) return {};
  return {it->second.image.texture.view, kRead, extentOf(it->second.image)};
}

VkImage SceneHost::worldImage(WindowId window) const {
  const auto it = worlds_.find(window);
  return it == worlds_.end() ? VK_NULL_HANDLE : it->second.image.texture.image;
}

void SceneHost::ensureWorldTarget() {
  if (worlds_.empty() || worldTarget_ || renderer_.deviceLost()) return;
  TargetDesc desc;
  desc.format = Presenter::kSceneFormat;
  std::string error;
  worldTarget_ = renderer_.addTarget(desc, &error);
  if (!worldTarget_) rs_.warn("wb::vulkan: world screens cannot be drawn: " + error);
  if (worldTarget_) rs_.targets[static_cast<std::size_t>(*worldTarget_)].presenterOwned = true;
}

void SceneHost::loseDevice() {
  const FrameScope scope(*this);
  losing_ = true;
  frame_.clear();
  for (const auto& [window, entry] : scenes_) frame_.push_back(entry);
  for (const auto& entry : frame_) {
    if (entry->removed || !entry->scene.deviceLost) continue;
    try {
      call(entry->scene.deviceLost);
    } catch (const std::exception& e) {
      rs_.warn(std::string("wb::vulkan: Scene::deviceLost threw: ") + e.what());
    } catch (...) {
      rs_.warn("wb::vulkan: Scene::deviceLost threw");
    }
  }
  dropImages();
}

void SceneHost::dropImages() {
  const auto drop = [this](PoolImage& image) {
    if (!image.texture.image) return;
    rs_.forgetView(image.texture.view);
    rs_.destroyPoolImage(image);
  };
  for (const auto& entry : frame_) drop(entry->image);  // also one removed in deviceLost
  for (const auto& [window, entry] : scenes_) drop(entry->image);
  for (auto& [window, world] : worlds_) {
    drop(world.image);
    world.drawn = false;
  }
  lastFrame_ = 0;
}

void SceneHost::clear() {
  dropImages();
  worlds_.clear();
  if (worldTarget_) rs_.retireTarget(*worldTarget_);
  worldTarget_.reset();
  const auto going = std::exchange(scenes_, {});
  publishSceneWindows();
}

void SceneHost::forgetGoneWorldScreens(const FrameData& data) {
  if (data.number == lastFrame_) return;
  lastFrame_ = data.number;
  for (auto it = worlds_.begin(); it != worlds_.end();) {
    const bool there =
        std::ranges::any_of(data.captured(), [&](const WindowSnapshot& w) { return w.window == it->first; });
    if (there || it->second.grace-- > 0) {
      ++it;
      continue;
    }
    retire(it->second.image);
    it = worlds_.erase(it);
  }
}

void SceneHost::sizeWorldScreen(const WindowSnapshot& window) {
  WorldEntry& world = worlds_.at(window.window);
  world.grace = 0;
  world.hash = window.contentHash;
  world.inFrame = false;
  if (!resize(world.image, window, kWorldUsage)) world.drawn = false;
  if (world.image.texture.image) failing_.erase(window.window);
}

void SceneHost::addScene(const WindowSnapshot& window) {
  if (inFrame(window.window)) return;
  const std::shared_ptr<SceneEntry>& entry = scenes_.at(window.window);
  entry->shown = false;
  if (!resize(entry->image, window, kSceneUsage)) entry->fresh = true;
  GpuTexture& texture = entry->image.texture;
  if (!texture.image) return;
  if (!texture.layerSet.set) {
    texture.layerSet = rs_.allocateSet(rs_.layerTextureLayout);
    if (!texture.layerSet.set) {
      noImage(window.window, entry->image.w, entry->image.h);
      rs_.destroyPoolImage(entry->image);  // never used: tried again in the next frame
      return;
    }
    const VkImageView white = rs_.fallbackWhite.view;
    rs_.writeLayerSet(texture.layerSet.set, {texture.view, white, white}, {kRead, kRead, kRead});
  }
  failing_.erase(window.window);
  frame_.push_back(entry);
}

SceneHost::SceneEntry* SceneHost::inFrame(WindowId window) const {
  for (const auto& entry : frame_)
    if (entry->window == window) return entry.get();
  return nullptr;
}

void SceneHost::prepare() {
  // A callback may remove any scene, its own too: frame_ keeps them all to the frame's end.
  for (const auto& entry : frame_)
    if (!entry->removed && entry->scene.prepare) call([&] { entry->scene.prepare(extentOf(entry->image)); });
}

void SceneHost::drawWorldScreens(const Frame& frame, const FrameData& data, VkCommandBuffer cmd,
                                 std::uint32_t slot) {
  if (!worldTarget_) return;  // none, or its pipelines failed (see ensureWorldTarget)
  auto& renderer = RendererAccess::impl(renderer_);
  for (const WindowSnapshot& w : data.captured()) {
    const auto it = worlds_.find(w.window);
    if (it == worlds_.end()) continue;
    WorldEntry& world = it->second;
    if (!world.image.texture.image || (world.drawn && !world.incomplete && world.drawnHash == world.hash)) continue;
    // Its layers draw plainly when an image or a descriptor set of theirs cannot be had.
    const bool complete = renderer.prepareWindowEffects(w, cmd, slot, nullptr) &&
                          (w.list.layers.empty() || renderer.effectsForDraw(slot, data.number, w.window));
    ImageTarget target;
    target.target = *worldTarget_;
    target.image = world.image.texture.image;
    target.view = world.image.texture.view;
    target.extent = extentOf(world.image);
    target.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    target.newLayout = kRead;
    target.clear = true;
    target.clearColor = {{0, 0, 0, 0}};
    target.slot = slot;
    if (!renderer_.renderToImage(frame, w.window, cmd, target)) continue;  // tried again in the next frame
    world.drawn = world.inFrame = true;
    world.incomplete = !complete;
    world.drawnHash = world.hash;
  }
}

void SceneHost::clearImage(VkCommandBuffer cmd, VkImage image, VkImageLayout next) {
  const VkImageMemoryBarrier before =
      imageBarrier(image, VK_IMAGE_LAYOUT_UNDEFINED, kCopyDst, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
  rs_.dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                               nullptr, 0, nullptr, 1, &before);
  const VkClearColorValue black{{0, 0, 0, 1}};
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  rs_.dfn.vkCmdClearColorImage(cmd, image, kCopyDst, &black, 1, &range);
  const bool draws = next == kAttachment;
  const VkImageMemoryBarrier after = imageBarrier(
      image, kCopyDst, next, VK_ACCESS_TRANSFER_WRITE_BIT,
      draws ? VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT);
  rs_.dfn.vkCmdPipelineBarrier(
      cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
      draws ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
      nullptr, 1, &after);
}

void SceneHost::recordScene(VkCommandBuffer cmd, std::uint32_t slot, SceneEntry& entry) {
  const bool runs = !entry.removed;  // if not, the last picture is shown
  const VkImage image = entry.image.texture.image;
  if (entry.fresh) {
    // Never the memory's old content, when `record` draws nothing or not everywhere.
    clearImage(cmd, image, runs ? kAttachment : kRead);
    entry.fresh = false;
  } else if (runs) {
    // After the earlier frames that showed it.
    const VkImageMemoryBarrier b = imageBarrier(image, kRead, kAttachment, 0,
                                                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    rs_.dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
  }
  if (!runs) return;
  const SceneFrame frame{cmd,  image,        entry.image.texture.view, extentOf(entry.image),
                         slot, entry.window, *presenter_};
  try {
    call([&] { entry.scene.record(frame); });
  } catch (...) {
    if (!error_) error_ = std::current_exception();
  }
  // Whatever stage wrote it.
  const VkImageMemoryBarrier b =
      imageBarrier(image, kAttachment, kRead, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
  rs_.dfn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                               nullptr, 0, nullptr, 1, &b);
}

std::optional<UnderImage> SceneHost::sceneImage(WindowId window) const {
  const SceneEntry* entry = inFrame(window);
  if (!entry || !entry->shown) return std::nullopt;
  return UnderImage{VK_NULL_HANDLE, entry->image.texture.layerSet.set, extentOf(entry->image)};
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
  busy_ = losing_ = false;
}

}  // namespace wb::vulkan::detail
