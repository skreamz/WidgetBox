#pragma once

// The GPU-free half of the render-thread handoff: frame snapshots and the sequenced texture-op
// queue (decisions "Snapshots and threads").
//
// The UI thread calls capture, the texture calls, bindExternal and take; the render thread (any
// one thread at a time) calls drainOps and markPrepared and drops frames; framesAllocated and
// queuedBytes may be called from either. One mutex (in the shared FramePool) guards the frame
// pool and the queue the UI thread appends to; the render thread swaps that queue for its own
// drained one, so both sides keep their vectors' capacity in steady state.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

#include <vulkan/vulkan_core.h>

#include "widgetbox/backend.hpp"
#include "widgetbox/draw.hpp"
#include "widgetbox/vulkan.hpp"

namespace wb::vulkan::detail {

// One queued texture call. `sequence` numbers every op from 1 in call order. `desc` is the
// texture's (Create, Update). `pixels` is valid only during drainOps' visit; RGBA8 pixels are
// premultiplied (wb::detail::premultiplyRgba8). `view` and `layout` belong to Bind.
struct TextureOp {
  enum Kind : std::uint8_t { Create, Update, Destroy, Bind } kind = Create;
  TextureId id = TextureId::Invalid;
  TextureDesc desc{0, 0, PixelFormat::RGBA8};
  int x = 0, y = 0, w = 0, h = 0;
  std::span<const std::byte> pixels{};
  VkImageView view = VK_NULL_HANDLE;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  std::uint64_t sequence = 0;
};

// One window of a frame: a copy of its FrameOutput, the draw list included.
struct WindowSnapshot {
  WindowId window{};
  Size pixelSize{};
  float scale = 1.0f;
  DrawList list;
};

// The pooled storage behind a Frame.
struct FrameData {
  std::uint64_t number = 0;
  std::uint64_t opSequence = 0;
  std::vector<WindowId> windows;
  // The first windows.size() entries are this frame's; the rest only keep their capacity.
  std::vector<WindowSnapshot> snapshots;

  std::span<const WindowSnapshot> captured() const { return {snapshots.data(), windows.size()}; }
};

// Frames not handed out, shared by the exchange and every Frame. `mutex` also guards the
// exchange's pending op queue (one mutex for both).
struct FramePool {
  explicit FramePool(std::size_t keepFrames);

  // A free frame, or a new one (counted in `allocated`).
  std::unique_ptr<FrameData> acquire();
  // Keeps the frame while fewer than `keep` are free; frees it otherwise.
  void release(std::unique_ptr<FrameData> frame);

  std::mutex mutex;
  const std::size_t keep;
  std::vector<std::unique_ptr<FrameData>> free;  // guarded by mutex
  std::uint64_t allocated = 0;                    // guarded by mutex
};

// The renderer's view of a Frame's internals.
struct FrameAccess {
  static Frame make(std::shared_ptr<FramePool> pool, std::unique_ptr<FrameData> data);
  // Null for an empty frame.
  static const FrameData* data(const Frame& frame) { return frame.data_; }
};

class FrameExchange {
 public:
  // The pool keeps up to framesInFlight + 2 frames (framesInFlight is at least 1).
  explicit FrameExchange(std::uint32_t framesInFlight);
  ~FrameExchange();
  FrameExchange(const FrameExchange&) = delete;
  FrameExchange& operator=(const FrameExchange&) = delete;

  // UI thread. Copies each output's draw list into the open frame (opening one from the pool if
  // needed), replacing what an earlier capture since the last take put there.
  void capture(std::span<const FrameOutput> outputs);
  // UI thread. Queue texture ops. Create needs a valid id and size and exactly
  // width * height * bytesPerPixel pixel bytes, and replaces the texture; Update needs a created
  // texture and a non-empty region inside it with exactly matching pixel bytes. Calls that fail
  // these checks queue nothing. An Update covering the whole texture drops the earlier Updates of
  // that id still in the UI side of the queue.
  void createTexture(TextureId id, const TextureDesc& desc, std::span<const std::byte> pixels);
  void updateTexture(TextureId id, int x, int y, int w, int h, std::span<const std::byte> pixels);
  void destroyTexture(TextureId id);
  // UI thread. Binds a host image view under `id` (a null view unbinds). The id takes no updates
  // until it is created again.
  void bindExternal(TextureId id, VkImageView view, VkImageLayout layout);
  // UI thread. Closes the open frame (number = previous + 1, opSequence = the last queued op's)
  // and returns it, or an empty Frame when capture was not called since the last take.
  Frame take();

  // Render thread. Calls visit(const TextureOp&) for every queued op with a sequence up to
  // `upToOpSequence` not visited yet, in sequence order.
  template <class F>
  void drainOps(std::uint64_t upToOpSequence, F&& visit) {
    while (const TextureOp* op = nextOp(upToOpSequence)) {
      visit(*op);
      opVisited();
    }
  }
  // Render thread. True when `frameNumber` is not older than the last one marked (marking the
  // same number again is true); false for an older number.
  bool markPrepared(std::uint64_t frameNumber);

  // Either thread. Frames allocated so far (growth past the pool).
  std::uint64_t framesAllocated() const;
  // Either thread. Pixel bytes of the queued, not yet visited ops.
  std::uint64_t queuedBytes() const;

 private:
  struct QueuedOp {
    TextureOp op;  // pixels empty while queued
    std::size_t pixelOffset = 0;
    std::size_t pixelBytes = 0;
  };
  struct OpQueue {
    std::vector<QueuedOp> ops;
    std::vector<std::byte> arena;
    std::size_t liveBytes = 0;  // arena bytes the ops still reference
    void clear();
    // Drops dead arena bytes when they outnumber the live ones (ops keep their order).
    void compact();
  };

  // UI thread: assigns the next sequence and appends under the mutex.
  void enqueue(TextureOp op, std::span<const std::byte> pixels);
  // Render thread.
  const TextureOp* nextOp(std::uint64_t upToOpSequence);
  void opVisited();

  std::shared_ptr<FramePool> pool_;

  // UI thread only.
  std::unordered_map<TextureId, TextureDesc> textures_;
  std::unique_ptr<FrameData> open_;
  std::uint64_t lastNumber_ = 0;
  std::uint64_t lastSequence_ = 0;

  // Guarded by pool_->mutex: the ops the UI thread queued since the render thread last swapped.
  OpQueue pending_;

  // Render thread only.
  OpQueue draining_;
  std::size_t cursor_ = 0;
  TextureOp current_{};
  std::uint64_t lastPrepared_ = 0;

  std::atomic<std::uint64_t> queuedBytes_{0};
};

// A per-slot ring of byte offsets (staging, vertex, index or uniform buffer). allocate returns
// UINT64_MAX past capacity and records the power-of-two size the ring needs; reset starts the
// ring over at that size, so the owner replaces its buffer when overflowNeeded() is non-zero.
class SlotRing {
 public:
  explicit SlotRing(std::uint64_t capacity) : capacity_(capacity) {}

  // The offset of `bytes` aligned to `alignment` (0 counts as 1), or UINT64_MAX when they do not
  // fit; the overflowing call's bytes still count towards overflowNeeded.
  std::uint64_t allocate(std::uint64_t bytes, std::uint64_t alignment);
  // Starts over, at overflowNeeded() bytes when the ring overflowed since the last reset.
  void reset();
  std::uint64_t capacity() const { return capacity_; }
  // The power-of-two capacity the next reset grows to, or 0 when nothing overflowed.
  std::uint64_t overflowNeeded() const { return overflowNeeded_; }

 private:
  std::uint64_t capacity_;
  std::uint64_t used_ = 0;    // bytes handed out
  std::uint64_t demand_ = 0;  // bytes asked for, overflowing calls included
  std::uint64_t overflowNeeded_ = 0;
};

}  // namespace wb::vulkan::detail
